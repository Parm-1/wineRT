/*
 * Asynchronous development package registration
 *
 * Copyright 2026 Parminder Sandhal
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wine/appx_file_plan.h"
#include "wine/appx_recovery.h"
#include "wine/file_dacl.h"
#include "private.h"

#undef FileAttributes /* WinRT enum collides with FILE_DIRECTORY_INFORMATION. */

struct package_plan_entry
{
    HANDLE handle;
    PSECURITY_DESCRIPTOR original, projected;
    char *path;
    unsigned int parent, flags;
};

struct package_plan
{
    struct package_plan_entry *entries;
    unsigned int count, capacity, max_entries;
    size_t retained_bytes, max_retained_bytes;
    HANDLE outside;
    PSECURITY_DESCRIPTOR outside_sd;
};

static void release_plan_entry( struct package_plan_entry *entry )
{
    if (entry->handle) NtClose( entry->handle );
    if (entry->projected) RtlDeleteSecurityObject( &entry->projected );
    free( entry->original );
    free( entry->path );
}

static void release_plan( struct package_plan *plan )
{
    while (plan->count) release_plan_entry( &plan->entries[--plan->count] );
    free( plan->entries );
    if (plan->outside) NtClose( plan->outside );
    free( plan->outside_sd );
}

static NTSTATUS open_package_entry( HANDLE parent, UNICODE_STRING *name, BOOL directory, ACCESS_MASK access,
                                    BOOL synchronous, HANDLE *handle )
{
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    ULONG options = FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT;

    options |= directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE;
    if (synchronous && directory && (access & FILE_LIST_DIRECTORY))
    {
        access |= SYNCHRONIZE;
        options |= FILE_SYNCHRONOUS_IO_NONALERT;
    }
    InitializeObjectAttributes( &attr, name, OBJ_CASE_INSENSITIVE, parent, NULL );
    return NtOpenFile( handle, access, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE |
                       FILE_SHARE_DELETE, options );
}

static NTSTATUS open_package_directory_path( const WCHAR *path, ACCESS_MASK access, BOOL synchronous, HANDLE *handle )
{
    UNICODE_STRING name;
    NTSTATUS status;

    if (!RtlDosPathNameToNtPathName_U( path, &name, NULL, NULL )) return STATUS_OBJECT_PATH_SYNTAX_BAD;
    status = open_package_entry( NULL, &name, TRUE, access, synchronous, handle );
    RtlFreeUnicodeString( &name );
    return status;
}

static NTSTATUS open_plan_root( const WCHAR *path, HANDLE retained, ACCESS_MASK access, HANDLE *handle )
{
    UNICODE_STRING empty = RTL_CONSTANT_STRING(L"");

    if (retained) return open_package_entry( retained, &empty, TRUE, access, TRUE, handle );
    return open_package_directory_path( path, access, TRUE, handle );
}

static NTSTATUS get_plan_dacl( PSECURITY_DESCRIPTOR sd, PACL *acl )
{
    BOOL present, defaulted;

    if (!GetSecurityDescriptorDacl( sd, &present, acl, &defaulted )) return STATUS_INVALID_SECURITY_DESCR;
    if (!present) *acl = NULL;
    return STATUS_SUCCESS;
}

static NTSTATUS get_plan_dacl_protection( PSECURITY_DESCRIPTOR sd, BOOL *protected )
{
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision;

    if (!GetSecurityDescriptorControl( sd, &control, &revision )) return STATUS_INVALID_SECURITY_DESCR;
    *protected = !!(control & SE_DACL_PROTECTED);
    return STATUS_SUCCESS;
}

static NTSTATUS get_plan_dacl_cut( PSECURITY_DESCRIPTOR sd, BOOL *cut )
{
    BOOL protected;
    NTSTATUS status;
    PACL acl;

    if ((status = get_plan_dacl_protection( sd, &protected )) || (status = get_plan_dacl( sd, &acl )))
        return status;
    *cut = protected || !acl;
    return STATUS_SUCCESS;
}

static HRESULT get_plan_root_acl( const struct wine_package_data *data, enum package_file_acl action,
                                  PSECURITY_DESCRIPTOR sd, PACL *replacement, BOOL *change )
{
    PACL acl, updated = NULL;
    BOOL changed = FALSE;
    HRESULT hr;

    if (action != PACKAGE_FILE_ACL_OBSERVE)
    {
        if (get_plan_dacl( sd, &acl )) return HRESULT_FROM_WIN32( ERROR_INVALID_SECURITY_DESCR );
        if (FAILED(hr = package_registration_acl( data, action != PACKAGE_FILE_ACL_REMOVE, acl,
                                                 &updated, &changed ))) return hr;
        if (action == PACKAGE_FILE_ACL_RETAIN && changed)
        {
            /* Require the ACE on the descriptor sent as the server witness. */
            free( updated );
            return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
        }
    }
    *replacement = updated;
    *change = changed;
    return S_OK;
}

static NTSTATUS query_plan_security( HANDLE handle, PSECURITY_DESCRIPTOR *result, BOOL *cut )
{
    const SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    PSECURITY_DESCRIPTOR sd;
    DWORD size;
    NTSTATUS status;

    status = NtQuerySecurityObject( handle, info, NULL, 0, &size );
    if (status != STATUS_BUFFER_TOO_SMALL) return status ? status : STATUS_INVALID_SECURITY_DESCR;
    if (!(sd = malloc( size ))) return STATUS_NO_MEMORY;
    status = NtQuerySecurityObject( handle, info, sd, size, &size );
    if (!status && cut) status = get_plan_dacl_cut( sd, cut );
    if (status) free( sd );
    else *result = sd;
    return status;
}

static NTSTATUS open_outside_parent( const WCHAR *path, HANDLE *handle )
{
    const WCHAR *end = wcsrchr( path, '\\' );
    WCHAR *copy;
    size_t length;
    NTSTATUS status;

    /* The normal producer supplies a DOS drive path. Include the trailing
     * separator for a package whose parent is the drive root. */
    if (!end || end - path < 2 || path[1] != ':') return STATUS_OBJECT_PATH_SYNTAX_BAD;
    length = end - path + (end == path + 2);
    if (!(copy = malloc( (length + 1) * sizeof(*copy) ))) return STATUS_NO_MEMORY;
    memcpy( copy, path, length * sizeof(*copy) );
    copy[length] = 0;
    status = open_package_directory_path( copy, READ_CONTROL, FALSE, handle );
    free( copy );
    return status;
}

static NTSTATUS acquire_outside_parent( struct package_plan *plan, const WCHAR *path )
{
    NTSTATUS status = open_outside_parent( path, &plan->outside );

    return status ? status : query_plan_security( plan->outside, &plan->outside_sd, NULL );
}

static NTSTATUS query_plan_path( HANDLE handle, const char *parent, char **path )
{
    union
    {
        WINE_FILE_UNIX_NAME_INFORMATION info;
        char storage[sizeof(ULONG) + APPX_FILE_PLAN_MAX_PATH + 1];
    } name;
    IO_STATUS_BLOCK io;
    size_t prefix = parent ? strlen( parent ) + 1 : 0, size;
    const char *start, *end;
    NTSTATUS status;

    status = NtQueryInformationFile( handle, &io, &name, sizeof(name), WineFileUnixNameInformation );
    if (status) return status;
    if (!name.info.Length || name.info.Length > sizeof(name.storage) - offsetof(WINE_FILE_UNIX_NAME_INFORMATION, Name))
        return STATUS_OBJECT_NAME_INVALID;
    end = start = name.info.Name + name.info.Length;
    while (start > name.info.Name && start[-1] != '/') --start;
    if (!(size = end - start) || size + prefix > APPX_FILE_PLAN_MAX_PATH || memchr( start, 0, size ))
        return STATUS_OBJECT_NAME_INVALID;
    if (!(*path = malloc( prefix + size + 1 ))) return STATUS_NO_MEMORY;
    if (prefix)
    {
        memcpy( *path, parent, prefix - 1 );
        (*path)[prefix - 1] = '/';
    }
    memcpy( *path + prefix, start, size );
    (*path)[prefix + size] = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS append_plan_entry( struct package_plan *plan, const struct package_plan_entry *entry )
{
    size_t size = GetSecurityDescriptorLength( entry->original );

    if (entry->projected) size += GetSecurityDescriptorLength( entry->projected );
    if (entry->path) size += strlen( entry->path ) + 1;
    if (size > plan->max_retained_bytes - plan->retained_bytes) return STATUS_BUFFER_OVERFLOW;
    if (plan->count == plan->capacity)
    {
        unsigned int capacity = min( plan->max_entries, plan->capacity ? 2 * plan->capacity : 16 );
        struct package_plan_entry *entries;

        if (plan->count == capacity) return STATUS_BUFFER_OVERFLOW;
        if (!(entries = realloc( plan->entries, capacity * sizeof(*entries) ))) return STATUS_NO_MEMORY;
        plan->entries = entries;
        plan->capacity = capacity;
    }
    plan->entries[plan->count++] = *entry;
    plan->retained_bytes += size;
    return STATUS_SUCCESS;
}

/* The caller owns the returned handle and witness on success. A successful
 * read-only retry preserves the original update-open result for projection. */
static NTSTATUS capture_plan_child( HANDLE parent, const FILE_DIRECTORY_INFORMATION *info,
                                    struct package_plan_entry *result, NTSTATUS *update_status, BOOL *cut )
{
    struct package_plan_entry entry = {0};
    UNICODE_STRING name = {info->FileNameLength, info->FileNameLength, (WCHAR *)info->FileName};
    ACCESS_MASK access = READ_CONTROL | WRITE_DAC;
    BOOL directory = !!(info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    NTSTATUS status;

    if (info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return STATUS_NOT_SUPPORTED;
    if (directory)
    {
        entry.flags = APPX_FILE_PLAN_DIRECTORY;
        access |= FILE_LIST_DIRECTORY | FILE_TRAVERSE;
    }
    *update_status = open_package_entry( parent, &name, directory, access, TRUE, &entry.handle );
    if (*update_status == STATUS_ACCESS_DENIED)
        status = open_package_entry( parent, &name, directory, READ_CONTROL, FALSE, &entry.handle );
    else status = *update_status;
    if (status) return status;
    if ((status = query_plan_security( entry.handle, &entry.original, cut )))
    {
        release_plan_entry( &entry );
        return status;
    }

    *result = entry;
    return STATUS_SUCCESS;
}

static NTSTATUS collect_plan_child( struct package_plan *plan, unsigned int parent,
                                    const FILE_DIRECTORY_INFORMATION *info )
{
    const struct package_plan_entry *directory = &plan->entries[parent];
    struct package_plan_entry entry;
    NTSTATUS status, update_status;
    BOOL cut;

    if ((status = capture_plan_child( directory->handle, info, &entry, &update_status, &cut ))) return status;
    entry.parent = parent;
    if (!cut)
    {
        BOOL is_directory = !!(entry.flags & APPX_FILE_PLAN_DIRECTORY);

        if ((status = update_status)) goto failed;
        if ((status = __wine_inherit_file_dacl( directory->original, directory->projected, entry.original,
                                               is_directory, &entry.projected ))) goto failed;
        if (is_directory) entry.flags |= APPX_FILE_PLAN_ENUMERATED;
    }
    if ((status = query_plan_path( entry.handle, directory->path, &entry.path )) ||
        (status = append_plan_entry( plan, &entry ))) goto failed;
    return STATUS_SUCCESS;

failed:
    release_plan_entry( &entry );
    return status;
}

static int compare_plan_path( const void *left, const void *right )
{
    const struct package_plan_entry *a = left, *b = right;

    return strcmp( a->path, b->path );
}

static NTSTATUS read_plan_child( HANDLE directory, FILE_DIRECTORY_INFORMATION *info, ULONG size )
{
    const size_t name_offset = offsetof(FILE_DIRECTORY_INFORMATION, FileName);
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    for (;;)
    {
        status = NtQueryDirectoryFile( directory, NULL, NULL, NULL, &io, info, size,
                                       FileDirectoryInformation, TRUE, NULL, FALSE );
        if (status) return status == STATUS_PENDING ? STATUS_UNSUCCESSFUL : status;
        if (io.Information < name_offset || io.Information > size ||
            !info->FileNameLength || info->FileNameLength > io.Information - name_offset ||
            info->FileNameLength % sizeof(WCHAR)) return STATUS_DATA_ERROR;
        if ((info->FileNameLength == sizeof(WCHAR) && info->FileName[0] == '.') ||
            (info->FileNameLength == 2 * sizeof(WCHAR) && info->FileName[0] == '.' && info->FileName[1] == '.'))
            continue;
        return STATUS_SUCCESS;
    }
}

static HRESULT collect_package_plan( const struct wine_package_data *data, HANDLE directory, enum package_file_acl action,
                                     struct package_plan *plan )
{
    const size_t name_offset = offsetof(FILE_DIRECTORY_INFORMATION, FileName);
    const size_t info_size = name_offset + USHRT_MAX;
    const WCHAR *path = wine_package_string( data, data->path );
    struct package_plan_entry root = {.parent = APPX_FILE_PLAN_NO_PARENT, .flags = APPX_FILE_PLAN_DIRECTORY};
    FILE_DIRECTORY_INFORMATION *info;
    PACL replacement = NULL;
    BOOL change, protected;
    BOOL edit = action == PACKAGE_FILE_ACL_ADD || action == PACKAGE_FILE_ACL_REMOVE;
    unsigned int i, first;
    NTSTATUS status, update_status = STATUS_SUCCESS;
    HRESULT hr = S_OK;
    HANDLE handle;

    if (!path) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (edit)
    {
        update_status = open_plan_root( path, directory, READ_CONTROL | WRITE_DAC | FILE_LIST_DIRECTORY |
                                                          FILE_TRAVERSE, &root.handle );
        if (update_status && update_status != STATUS_ACCESS_DENIED)
            return HRESULT_FROM_WIN32( RtlNtStatusToDosError( update_status ) );
    }
    if (!root.handle && (status = open_plan_root( path, directory, READ_CONTROL, &root.handle )))
        return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    if ((status = query_plan_security( root.handle, &root.original, NULL ))) goto failed;
    if (FAILED(hr = get_plan_root_acl( data, action, root.original, &replacement, &change ))) goto failed;
    if (change)
    {
        if ((status = update_status)) goto failed;
        root.flags |= APPX_FILE_PLAN_ENUMERATED;
        if ((status = get_plan_dacl_protection( root.original, &protected ))) goto failed;
        if (replacement && !protected && (status = acquire_outside_parent( plan, path )))
            goto failed;
        if ((status = __wine_derive_file_dacl( plan->outside_sd, root.original, replacement, TRUE, &root.projected )))
            goto failed;
    }
    if ((status = append_plan_entry( plan, &root ))) goto failed;
    free( replacement );
    if (!change) return S_OK;
    if (!(info = malloc( info_size ))) return E_OUTOFMEMORY;
    for (i = 0; i < plan->count; ++i)
    {
        if (!(plan->entries[i].flags & APPX_FILE_PLAN_ENUMERATED)) continue;
        handle = plan->entries[i].handle;
        first = plan->count;
        for (;;)
        {
            if ((status = read_plan_child( handle, info, info_size ))) break;
            if ((status = collect_plan_child( plan, i, info ))) break;
        }
        if (status != STATUS_NO_MORE_FILES)
        {
            free( info );
            return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
        }
        qsort( plan->entries + first, plan->count - first, sizeof(*plan->entries), compare_plan_path );
    }
    free( info );
    return S_OK;

failed:
    free( replacement );
    release_plan_entry( &root );
    return FAILED(hr) ? hr : HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

struct plan_buffer
{
    BYTE *data;
    data_size_t size, capacity;
};

struct plan_descriptor
{
    struct security_descriptor header;
    PSID owner, group;
    PACL acl;
};

static DWORD plan_descriptor_size( const struct plan_descriptor *sd )
{
    return sizeof(sd->header) + sd->header.owner_len + sd->header.group_len + sd->header.dacl_len;
}

static BOOL describe_plan_descriptor( PSECURITY_DESCRIPTOR sd, BOOL assignment, struct plan_descriptor *out )
{
    SECURITY_DESCRIPTOR_CONTROL control;
    BOOL present, defaulted;
    DWORD revision;

    memset( out, 0, sizeof(*out) );
    if (!GetSecurityDescriptorControl( sd, &control, &revision ) ||
        !GetSecurityDescriptorDacl( sd, &present, &out->acl, &defaulted )) return FALSE;
    if (assignment)
    {
        out->header.control = (control & (SE_DACL_PRESENT | SE_DACL_DEFAULTED | SE_DACL_AUTO_INHERITED |
                                         SE_DACL_PROTECTED)) | SE_DACL_AUTO_INHERIT_REQ;
    }
    else
    {
        out->header.control = control & ~SE_SELF_RELATIVE;
        if (!GetSecurityDescriptorOwner( sd, &out->owner, &defaulted ) ||
            !GetSecurityDescriptorGroup( sd, &out->group, &defaulted )) return FALSE;
        if (out->owner) out->header.owner_len = GetLengthSid( out->owner );
        if (out->group) out->header.group_len = GetLengthSid( out->group );
    }
    if (present && out->acl) out->header.dacl_len = out->acl->AclSize;
    return TRUE;
}

static NTSTATUS append_plan_data( struct plan_buffer *buffer, const void *data, data_size_t size )
{
    if (size > APPX_RECOVERY_MAX_BYTES - buffer->size) return STATUS_BUFFER_OVERFLOW;
    if (size > buffer->capacity - buffer->size)
    {
        data_size_t capacity = max( buffer->size + size, max( 1024u, buffer->capacity * 2 ) );
        BYTE *bytes;

        capacity = min( capacity, APPX_RECOVERY_MAX_BYTES );
        if (!(bytes = realloc( buffer->data, capacity ))) return STATUS_NO_MEMORY;
        buffer->data = bytes;
        buffer->capacity = capacity;
    }
    if (!size) return STATUS_SUCCESS;
    if (data) memcpy( buffer->data + buffer->size, data, size );
    else memset( buffer->data + buffer->size, 0, size );
    buffer->size += size;
    return STATUS_SUCCESS;
}

static NTSTATUS append_plan_padding( struct plan_buffer *buffer )
{
    return append_plan_data( buffer, NULL, (4 - buffer->size % 4) % 4 );
}

static NTSTATUS write_plan_descriptor( struct plan_buffer *buffer, const struct plan_descriptor *sd )
{
    NTSTATUS status;

    if ((status = append_plan_data( buffer, &sd->header, sizeof(sd->header) )) ||
        (status = append_plan_data( buffer, sd->owner, sd->header.owner_len )) ||
        (status = append_plan_data( buffer, sd->group, sd->header.group_len )) ||
        (status = append_plan_data( buffer, sd->acl, sd->header.dacl_len ))) return status;
    return append_plan_padding( buffer );
}

static NTSTATUS write_package_plan( const struct package_plan *plan, struct plan_buffer *buffer )
{
    struct appx_file_plan_header header = {.version = APPX_FILE_PLAN_VERSION, .count = plan->count};
    struct plan_descriptor witness, assignment;
    unsigned int i;
    NTSTATUS status;

    if (plan->outside)
    {
        if (!describe_plan_descriptor( plan->outside_sd, FALSE, &witness )) return STATUS_INVALID_SECURITY_DESCR;
        header.outside_parent = wine_server_obj_handle( plan->outside );
        header.outside_witness_size = plan_descriptor_size( &witness );
    }
    if ((status = append_plan_data( buffer, &header, sizeof(header) ))) return status;
    if (plan->outside && (status = write_plan_descriptor( buffer, &witness ))) return status;
    for (i = 0; i < plan->count; ++i)
    {
        const struct package_plan_entry *entry = &plan->entries[i];
        struct appx_file_plan_entry_header item = {.file = wine_server_obj_handle( entry->handle ),
                                                   .parent = entry->parent, .flags = entry->flags};
        if (!describe_plan_descriptor( entry->original, FALSE, &witness )) return STATUS_INVALID_SECURITY_DESCR;
        item.witness_size = plan_descriptor_size( &witness );
        if (entry->projected)
        {
            if (!describe_plan_descriptor( entry->projected, TRUE, &assignment )) return STATUS_INVALID_SECURITY_DESCR;
            item.assignment_size = plan_descriptor_size( &assignment );
        }
        item.path_size = entry->path ? strlen( entry->path ) : 0;
        if ((status = append_plan_data( buffer, &item, sizeof(item) )) ||
            (status = append_plan_data( buffer, entry->path, item.path_size )) ||
            (status = append_plan_padding( buffer )) ||
            (status = write_plan_descriptor( buffer, &witness ))) return status;
        if (entry->projected && (status = write_plan_descriptor( buffer, &assignment ))) return status;
    }
    return STATUS_SUCCESS;
}

HRESULT execute_package_file_plan( HKEY user, const struct wine_package_data *data, HANDLE directory,
                                   enum package_file_acl action, const void *catalog, UINT32 catalog_size )
{
    struct package_plan plan = {.max_entries = APPX_FILE_PLAN_MAX_ENTRIES,
                                .max_retained_bytes = APPX_RECOVERY_MAX_BYTES};
    struct plan_buffer buffer = {0};
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = collect_package_plan( data, directory, action, &plan )))
    {
        release_plan( &plan );
        return hr;
    }
    status = write_package_plan( &plan, &buffer );
    if (!status && catalog_size > APPX_RECOVERY_MAX_BYTES - buffer.size) status = STATUS_BUFFER_OVERFLOW;
    if (!status)
    {
        SERVER_START_REQ( execute_appx_file_transaction )
        {
            req->user = wine_server_obj_handle( user );
            req->plan_size = buffer.size;
            wine_server_add_data( req, buffer.data, buffer.size );
            wine_server_add_data( req, catalog, catalog_size );
            status = wine_server_call( req );
            if (!status && (reply->cookie != APPX_REGISTRY_REPLY_COOKIE ||
                            reply->publication != APPX_REGISTRY_PUBLISHED_SYNCED || reply->state))
                status = STATUS_UNSUCCESSFUL;
        }
        SERVER_END_REQ;
    }
    free( buffer.data );
    release_plan( &plan );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

static NTSTATUS write_contained_plan_tree( struct plan_buffer *buffer, const struct package_plan *plan,
                                          unsigned int root_binding )
{
    struct appx_file_contained_tree_header frame = {.root_binding = root_binding};
    data_size_t offset = buffer->size;
    NTSTATUS status;

    if ((status = append_plan_data( buffer, NULL, sizeof(frame) )) ||
        (status = write_package_plan( plan, buffer ))) return status;
    frame.file_size = buffer->size - offset - sizeof(frame);
    memcpy( buffer->data + offset, &frame, sizeof(frame) );
    return STATUS_SUCCESS;
}

static NTSTATUS write_contained_plan_binding( struct plan_buffer *buffer, const struct package_file_edit *edit,
                                             unsigned int tree, unsigned int node )
{
    const struct appx_file_contained_binding_header binding = {edit->catalog_size, tree, node, 0};
    NTSTATUS status;

    if ((status = append_plan_data( buffer, &binding, sizeof(binding) )) ||
        (status = append_plan_data( buffer, edit->catalog, edit->catalog_size ))) return status;
    return append_plan_padding( buffer );
}

HRESULT execute_package_file_batch( HKEY user, const struct package_file_edit *edits, unsigned int count )
{
    const struct appx_file_contained_intent_header header = {APPX_FILE_CONTAINED_INTENT_VERSION, count, count, 0};
    unsigned int i, entries_left = APPX_FILE_PLAN_MAX_ENTRIES;
    size_t retained_left = APPX_RECOVERY_MAX_BYTES, outside_size;
    struct plan_buffer buffer = {0};
    struct package_plan *plans;
    NTSTATUS status;
    HRESULT hr;

    if (!edits || count < 2 || count > APPX_FILE_CONTAINED_MAX_COUNT || count > APPX_FILE_PLAN_MAX_ENTRIES)
        return E_INVALIDARG;
    if (!(plans = calloc( count, sizeof(*plans) ))) return E_OUTOFMEMORY;
    if ((status = append_plan_data( &buffer, &header, sizeof(header) ))) goto from_status;
    for (i = 0; i < count; ++i)
    {
        const struct package_file_edit *edit = &edits[i];
        struct package_plan *plan = &plans[i];

        if (!edit->data || !edit->catalog || !edit->catalog_size)
        {
            hr = E_INVALIDARG;
            goto done;
        }
        /* Every remaining tree needs at least its root entry. */
        if (entries_left < count - i)
        {
            status = STATUS_BUFFER_OVERFLOW;
            goto from_status;
        }
        plan->max_entries = entries_left;
        plan->max_retained_bytes = retained_left;
        if (FAILED(hr = collect_package_plan( edit->data, edit->directory, edit->action, plan )))
            goto done;
        entries_left -= plan->count;
        retained_left -= plan->retained_bytes;
        outside_size = plan->outside_sd ? GetSecurityDescriptorLength( plan->outside_sd ) : 0;
        if (outside_size > retained_left)
        {
            status = STATUS_BUFFER_OVERFLOW;
            goto from_status;
        }
        retained_left -= outside_size;

        if ((status = write_contained_plan_tree( &buffer, plan, i ))) goto from_status;
    }
    for (i = 0; i < count; ++i)
        if ((status = write_contained_plan_binding( &buffer, &edits[i], i, 0 ))) goto from_status;

    SERVER_START_REQ( execute_appx_file_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->plan_size = 0;
        wine_server_add_data( req, buffer.data, buffer.size );
        status = wine_server_call( req );
        if (!status && (reply->cookie != APPX_REGISTRY_REPLY_COOKIE ||
                        reply->publication != APPX_REGISTRY_PUBLISHED_SYNCED || reply->state))
            status = STATUS_UNSUCCESSFUL;
    }
    SERVER_END_REQ;

from_status:
    hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
done:
    free( buffer.data );
    for (i = 0; i < count; ++i) release_plan( &plans[i] );
    free( plans );
    return hr;
}

#define PACKAGE_RECOVERY_PATH_BYTES ((APPX_FILE_PLAN_MAX_PATH + 3) * sizeof(WCHAR))

struct package_recovery_description
{
    unsigned int state, tree_count, count, has_outside, root_access;
    data_size_t path_size;
};

struct package_recovery_tree
{
    HANDLE *handles, outside;
    unsigned int count;
};

static NTSTATUS describe_package_recovery( HKEY user, unsigned int tree_index, HANDLE root, void *data,
                                           data_size_t capacity, struct package_recovery_description *description )
{
    struct package_recovery_description value;
    data_size_t size, expected;
    unsigned int cookie;
    NTSTATUS status;

    SERVER_START_REQ( describe_appx_file_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->root = wine_server_obj_handle( root );
        req->tree_index = tree_index;
        wine_server_set_reply( req, data, capacity );
        status = wine_server_call( req );
        cookie = reply->cookie;
        size = wine_server_reply_size( reply );
        value.state = reply->state;
        value.tree_count = reply->tree_count;
        value.count = reply->count;
        value.has_outside = reply->has_outside;
        value.root_access = reply->root_access;
        value.path_size = reply->path_size;
    }
    SERVER_END_REQ;

    if (status) return status;
    if (cookie != APPX_REGISTRY_REPLY_COOKIE || (value.state & ~(APPX_REGISTRY_HAS_INTENT | APPX_REGISTRY_NEEDS_SYNC)) ||
        value.count > APPX_FILE_PLAN_MAX_ENTRIES || value.has_outside > 1 || value.path_size > PACKAGE_RECOVERY_PATH_BYTES ||
        value.path_size % sizeof(WCHAR)) return STATUS_DATA_ERROR;
    if (value.state & APPX_REGISTRY_HAS_INTENT)
    {
        if (tree_index >= value.tree_count || value.tree_count > APPX_FILE_PLAN_MAX_ENTRIES ||
            !value.count || !value.path_size || !(value.root_access & READ_CONTROL) ||
            (value.root_access & ~(READ_CONTROL | WRITE_DAC | FILE_LIST_DIRECTORY | FILE_TRAVERSE)))
            return STATUS_DATA_ERROR;
        expected = value.path_size;
        if (root) expected = ((expected + 3) & ~3u) + value.count * sizeof(struct appx_reopen_entry);
        if (size != expected) return STATUS_DATA_ERROR;
    }
    else if (size || value.path_size || value.tree_count || value.count || value.has_outside || value.root_access)
        return STATUS_DATA_ERROR;
    *description = value;
    return STATUS_SUCCESS;
}

static NTSTATUS restore_package_recovery( HKEY user, const struct package_recovery_tree *trees,
                                          unsigned int tree_count, unsigned int count )
{
    data_size_t size = tree_count * sizeof(struct appx_reopen_group) + count * sizeof(obj_handle_t);
    BYTE *wire = NULL, *next;
    unsigned int i, j;
    NTSTATUS status;

    if (size && !(wire = malloc( size ))) return STATUS_NO_MEMORY;
    next = wire;
    for (i = 0; i < tree_count; ++i)
    {
        const struct package_recovery_tree *tree = &trees[i];
        const struct appx_reopen_group group = {wine_server_obj_handle( tree->outside ), tree->count};

        memcpy( next, &group, sizeof(group) );
        next += sizeof(group);
        for (j = 0; j < tree->count; ++j)
        {
            obj_handle_t handle = wine_server_obj_handle( tree->handles[j] );

            memcpy( next, &handle, sizeof(handle) );
            next += sizeof(handle);
        }
    }
    SERVER_START_REQ( rollback_appx_file_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->tree_count = tree_count;
        if (size) wine_server_add_data( req, wire, size );
        status = wine_server_call( req );
        if (!status && (reply->cookie != APPX_REGISTRY_REPLY_COOKIE || reply->state ||
                        reply->publication != (tree_count ? APPX_REGISTRY_PUBLISHED_SYNCED : APPX_REGISTRY_UNPUBLISHED)))
            status = STATUS_UNSUCCESSFUL;
    }
    SERVER_END_REQ;
    free( wire );
    return status;
}

struct package_recovery_child
{
    HANDLE handle;
    WCHAR *name;
    USHORT length;
    BOOL directory;
    char *path;
};

static int compare_recovery_children( const void *left, const void *right )
{
    const struct package_recovery_child *a = left, *b = right;

    return strcmp( a->path, b->path );
}

static NTSTATUS reopen_package_children( HANDLE parent, const struct appx_reopen_entry *entries, unsigned int count,
                                          HANDLE *handles, FILE_DIRECTORY_INFORMATION *info, ULONG capacity )
{
    struct package_recovery_child *children, *child;
    UNICODE_STRING name;
    unsigned int i;
    NTSTATUS status;

    if (!(children = calloc( count, sizeof(*children) ))) return STATUS_NO_MEMORY;
    for (i = 0; i < count; ++i)
    {
        child = &children[i];
        status = read_plan_child( parent, info, capacity );
        if (status == STATUS_NO_MORE_FILES) status = STATUS_FILE_LOCK_CONFLICT;
        if (status) goto done;
        if (info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        {
            status = STATUS_NOT_SUPPORTED;
            goto done;
        }
        child->directory = !!(info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        child->length = info->FileNameLength;
        if (!(child->name = malloc( child->length )))
        {
            status = STATUS_NO_MEMORY;
            goto done;
        }
        memcpy( child->name, info->FileName, child->length );
        name = (UNICODE_STRING){child->length, child->length, child->name};
        if ((status = open_package_entry( parent, &name, child->directory, READ_CONTROL, FALSE, &child->handle )) ||
            (status = query_plan_path( child->handle, NULL, &child->path ))) goto done;
    }
    status = read_plan_child( parent, info, capacity );
    if (status != STATUS_NO_MORE_FILES)
    {
        if (!status) status = STATUS_FILE_LOCK_CONFLICT;
        goto done;
    }
    qsort( children, count, sizeof(*children), compare_recovery_children );
    for (i = 0; i < count; ++i)
    {
        child = &children[i];
        if (child->directory != !!(entries[i].flags & APPX_FILE_PLAN_DIRECTORY) ||
            (i && !strcmp( children[i - 1].path, child->path )))
        {
            status = STATUS_FILE_LOCK_CONFLICT;
            goto done;
        }
        if (entries[i].access == READ_CONTROL)
        {
            handles[entries[i].index] = child->handle;
            child->handle = NULL;
        }
        else
        {
            name = (UNICODE_STRING){child->length, child->length, child->name};
            status = open_package_entry( parent, &name, child->directory, entries[i].access, FALSE,
                                         &handles[entries[i].index] );
            if (status) goto done;
        }
    }
    status = STATUS_SUCCESS;

done:
    for (i = 0; i < count; ++i)
    {
        child = &children[i];
        if (child->handle) NtClose( child->handle );
        free( child->name );
        free( child->path );
    }
    free( children );
    return status;
}

static NTSTATUS reopen_package_tree( const struct appx_reopen_entry *entries, unsigned int count,
                                     ACCESS_MASK root_access, HANDLE *handles )
{
    const ULONG capacity = offsetof(FILE_DIRECTORY_INFORMATION, FileName) + USHRT_MAX;
    const struct appx_reopen_entry **index, *entry;
    FILE_DIRECTORY_INFORMATION *info = NULL;
    unsigned int i, end, parent;
    NTSTATUS status = STATUS_DATA_ERROR;

    if (!(index = calloc( count, sizeof(*index) ))) return STATUS_NO_MEMORY;
    if (entries[0].index || entries[0].parent != APPX_FILE_PLAN_NO_PARENT ||
        !(entries[0].flags & APPX_FILE_PLAN_DIRECTORY) || entries[0].access != root_access) goto done;
    for (i = 0; i < count; ++i)
    {
        ACCESS_MASK expected = READ_CONTROL;

        entry = &entries[i];
        if (entry->index >= count || index[entry->index] ||
            (entry->flags & ~(APPX_FILE_PLAN_DIRECTORY | APPX_FILE_PLAN_ENUMERATED))) goto done;
        if ((entry->flags & APPX_FILE_PLAN_ENUMERATED) && !(entry->flags & APPX_FILE_PLAN_DIRECTORY)) goto done;
        if (entry->access & WRITE_DAC) expected |= WRITE_DAC;
        if ((entry->flags & APPX_FILE_PLAN_ENUMERATED) ||
            ((entry->flags & APPX_FILE_PLAN_DIRECTORY) && (expected & WRITE_DAC)))
            expected |= FILE_LIST_DIRECTORY | FILE_TRAVERSE;
        if (entry->access != expected ||
            (i && (entry->parent >= entry->index || (i > 1 && entry->parent < entries[i - 1].parent)))) goto done;
        index[entry->index] = entry;
    }
    for (i = 1; i < count; ++i)
        if (!(index[entries[i].parent]->flags & APPX_FILE_PLAN_ENUMERATED)) goto done;
    if (count > 1 && !(info = malloc( capacity )))
    {
        status = STATUS_NO_MEMORY;
        goto done;
    }
    for (i = 1; i < count; i = end)
    {
        parent = entries[i].parent;
        for (end = i + 1; end < count && entries[end].parent == parent; ++end) {}
        if (!handles[parent])
        {
            status = STATUS_DATA_ERROR;
            goto done;
        }
        status = reopen_package_children( handles[parent], &entries[i], end - i, handles, info, capacity );
        if (status) goto done;
    }
    status = STATUS_SUCCESS;

done:
    free( info );
    free( index );
    return status;
}

static NTSTATUS reopen_package_recovery_tree( HKEY user, unsigned int tree_index, WCHAR *path,
                                              const struct package_recovery_description *initial,
                                              struct package_recovery_tree *tree )
{
    struct package_recovery_description topology;
    data_size_t offset, size;
    NTSTATUS status;
    unsigned int i;
    BYTE *bytes;

    for (i = 0; i < initial->path_size / sizeof(WCHAR); ++i)
        if (!path[i]) return STATUS_DATA_ERROR;
    path[i] = 0;
    offset = (initial->path_size + 3) & ~3u;
    size = offset + initial->count * sizeof(struct appx_reopen_entry);
    if (!(bytes = malloc( size ))) return STATUS_NO_MEMORY;
    tree->count = initial->count;
    if (!(tree->handles = calloc( tree->count, sizeof(*tree->handles) )))
    {
        status = STATUS_NO_MEMORY;
        goto done;
    }
    if ((status = open_package_directory_path( path, initial->root_access, FALSE, &tree->handles[0] )) ||
        (status = describe_package_recovery( user, tree_index, tree->handles[0], bytes, size, &topology ))) goto done;
    if (!(topology.state & APPX_REGISTRY_HAS_INTENT) || topology.tree_count != initial->tree_count ||
        topology.count != initial->count || topology.path_size != initial->path_size ||
        topology.root_access != initial->root_access || topology.has_outside != initial->has_outside ||
        memcmp( bytes, path, initial->path_size ))
    {
        status = STATUS_TRANSACTIONAL_CONFLICT;
        goto done;
    }
    for (i = initial->path_size; i < offset; ++i)
        if (bytes[i])
        {
            status = STATUS_DATA_ERROR;
            goto done;
        }
    if (initial->has_outside && (status = open_outside_parent( path, &tree->outside ))) goto done;
    status = reopen_package_tree( (const struct appx_reopen_entry *)(bytes + offset), tree->count,
                                  initial->root_access, tree->handles );

done:
    free( bytes );
    return status;
}

HRESULT recover_package_files( HKEY user )
{
    struct package_recovery_description initial, description;
    WCHAR path[PACKAGE_RECOVERY_PATH_BYTES / sizeof(WCHAR) + 1];
    struct package_recovery_tree *trees = NULL;
    unsigned int i, j, count = 0;
    NTSTATUS status;

    status = describe_package_recovery( user, 0, NULL, path, PACKAGE_RECOVERY_PATH_BYTES, &initial );
    if (status) goto done;
    if (!(initial.state & APPX_REGISTRY_HAS_INTENT))
    {
        if (initial.state & APPX_REGISTRY_NEEDS_SYNC) status = restore_package_recovery( user, NULL, 0, 0 );
        goto done;
    }
    if (!(trees = calloc( initial.tree_count, sizeof(*trees) )))
    {
        status = STATUS_NO_MEMORY;
        goto done;
    }
    description = initial;
    for (i = 0; i < initial.tree_count; ++i)
    {
        if (i && (status = describe_package_recovery( user, i, NULL, path, PACKAGE_RECOVERY_PATH_BYTES,
                                                      &description ))) goto done;
        /* Registry directory sync can settle independently of the pending intent. */
        if (!(description.state & APPX_REGISTRY_HAS_INTENT) || description.tree_count != initial.tree_count)
        {
            status = STATUS_TRANSACTIONAL_CONFLICT;
            goto done;
        }
        if (description.count > APPX_FILE_PLAN_MAX_ENTRIES - count)
        {
            status = STATUS_DATA_ERROR;
            goto done;
        }
        count += description.count;
        if ((status = reopen_package_recovery_tree( user, i, path, &description, &trees[i] ))) goto done;
    }
    status = restore_package_recovery( user, trees, initial.tree_count, count );

done:
    if (trees)
        for (i = 0; i < initial.tree_count; ++i)
        {
            struct package_recovery_tree *tree = &trees[i];

            if (tree->outside) NtClose( tree->outside );
            if (tree->handles)
                for (j = 0; j < tree->count; ++j)
                    if (tree->handles[j]) NtClose( tree->handles[j] );
            free( tree->handles );
        }
    free( trees );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}
