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
#include "wine/acl_normalize.h"
#include "wine/appx_file_plan.h"
#include "wine/appx_loose.h"
#include "wine/appx_recovery.h"
#include "wine/debug.h"
#include "wine/file_dacl.h"
#include "wine/rbtree.h"
#include "private.h"
#include "localstate.h"

#undef FileAttributes /* WinRT enum collides with FILE_DIRECTORY_INFORMATION. */

WINE_DEFAULT_DEBUG_CHANNEL(appx);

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
                                  PSECURITY_DESCRIPTOR raw, PSECURITY_DESCRIPTOR parent,
                                  PACL *replacement, BOOL *change )
{
    PSECURITY_DESCRIPTOR converted = NULL;
    PACL acl, updated = NULL;
    BOOL changed = FALSE;
    NTSTATUS status;
    HRESULT hr;

    if (action != PACKAGE_FILE_ACL_OBSERVE)
    {
        /* Only the package edit consumes the Win32 DACL view. The setter and
         * server witness still use the held raw descriptor. */
        if (action == PACKAGE_FILE_ACL_ADD || action == PACKAGE_FILE_ACL_REMOVE)
        {
            status = __wine_convert_file_dacl_for_query( parent, raw, TRUE, &converted );
            if (status) return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
        }
        status = get_plan_dacl( converted ? converted : raw, &acl );
        if (status) hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
        else hr = package_registration_acl( data, action != PACKAGE_FILE_ACL_REMOVE, acl, &updated, &changed );
        if (converted) RtlDeleteSecurityObject( &converted );
        if (FAILED(hr)) return hr;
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

    if (!status && (status = query_plan_security( plan->outside, &plan->outside_sd, NULL )))
    {
        NtClose( plan->outside );
        plan->outside = NULL;
    }
    return status;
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
    NTSTATUS status, update_status = STATUS_SUCCESS, parent_status = STATUS_SUCCESS;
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
    /* The Win32 query tolerates an unreadable parent. A changed
     * assignment still needs the normal held parent witness. */
    if (edit && __wine_file_dacl_needs_query_conversion( root.original ))
    {
        parent_status = acquire_outside_parent( plan, path );
        if (parent_status == STATUS_NO_MEMORY)
        {
            status = parent_status;
            goto failed;
        }
    }
    if (FAILED(hr = get_plan_root_acl( data, action, root.original, plan->outside_sd, &replacement, &change )))
        goto failed;
    if (change)
    {
        if ((status = update_status)) goto failed;
        root.flags |= APPX_FILE_PLAN_ENUMERATED;
        if ((status = get_plan_dacl_protection( root.original, &protected ))) goto failed;
        if (replacement && !protected)
        {
            if ((status = parent_status)) goto failed;
            if (!plan->outside && (status = acquire_outside_parent( plan, path ))) goto failed;
        }
        if ((status = __wine_derive_file_dacl( plan->outside_sd, root.original, replacement, TRUE, &root.projected )))
            goto failed;
    }
    /* Keep the parent witness even when the query view needs no ACL edit. */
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

static NTSTATUS query_localstate_provenance( HKEY user, BOOL *supported )
{
    NTSTATUS status;

    *supported = FALSE;
    SERVER_START_REQ( execute_appx_file_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->plan_size = APPX_LOCALSTATE_QUERY;
        status = wine_server_call( req );
        if (reply->cookie == APPX_REGISTRY_REPLY_COOKIE && reply->publication == APPX_REGISTRY_UNPUBLISHED)
        {
            if (!status && reply->state == APPX_LOCALSTATE_AVAILABLE) *supported = TRUE;
            /* Older servers reject the empty request prior to executing a plan. */
            else if (status == STATUS_INVALID_PARAMETER && !reply->state) status = STATUS_SUCCESS;
            else if (!status) status = STATUS_UNSUCCESSFUL;
        }
        else if (!status) status = STATUS_UNSUCCESSFUL;
    }
    SERVER_END_REQ;
    return status;
}

static NTSTATUS submit_package_file_plan( HKEY user, const struct plan_buffer *plan, const void *catalog,
                                          UINT32 catalog_size, const struct package_local_state *local_state,
                                          BOOL *declined )
{
    struct appx_localstate_plan offer = {.version = APPX_LOCALSTATE_PLAN};
    NTSTATUS status;

    *declined = FALSE;
    SERVER_START_REQ( execute_appx_file_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->plan_size = plan->size;
        if (local_state)
        {
            unsigned int i;

            for (i = 0; i < ARRAY_SIZE(offer.handles); ++i)
                offer.handles[i] = wine_server_obj_handle( local_state->directories[i] );
            req->plan_size += sizeof(offer);
            wine_server_add_data( req, &offer, sizeof(offer) );
        }
        wine_server_add_data( req, plan->data, plan->size );
        wine_server_add_data( req, catalog, catalog_size );
        status = wine_server_call( req );
        if (reply->cookie == APPX_REGISTRY_REPLY_COOKIE && local_state &&
            status == STATUS_NOT_SUPPORTED && reply->state == APPX_LOCALSTATE_DECLINED &&
            reply->publication == APPX_REGISTRY_UNPUBLISHED)
            *declined = TRUE;
        if (!status && (reply->cookie != APPX_REGISTRY_REPLY_COOKIE ||
                        reply->publication != APPX_REGISTRY_PUBLISHED_SYNCED || reply->state))
            status = STATUS_UNSUCCESSFUL;
    }
    SERVER_END_REQ;
    return status;
}

HRESULT execute_package_file_plan( HKEY user, const struct wine_package_data *data, HANDLE directory,
                                   enum package_file_acl action, const void *catalog, UINT32 catalog_size,
                                   struct package_local_state *local_state, BOOL *submitted )
{
    struct package_plan plan = {.max_entries = APPX_FILE_PLAN_MAX_ENTRIES,
                                .max_retained_bytes = APPX_RECOVERY_MAX_BYTES};
    struct plan_buffer buffer = {0};
    BOOL declined, supported = FALSE;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = collect_package_plan( data, directory, action, &plan )))
    {
        release_plan( &plan );
        return hr;
    }
    status = write_package_plan( &plan, &buffer );
    if (status) goto done;
    if (catalog_size > APPX_RECOVERY_MAX_BYTES - buffer.size)
    {
        status = STATUS_BUFFER_OVERFLOW;
        goto done;
    }
    if (local_state && local_state->leaf_pending)
    {
        if (sizeof(struct appx_localstate_plan) <= APPX_RECOVERY_MAX_BYTES - buffer.size - catalog_size &&
            (status = query_localstate_provenance( user, &supported ))) goto done;
    }
    if (local_state && !supported && FAILED(hr = package_local_state_create_folders( local_state, directory )))
        goto cleanup;
    status = submit_package_file_plan( user, &buffer, catalog, catalog_size, supported ? local_state : NULL, &declined );
    if (declined)
    {
        if (FAILED(hr = package_local_state_create_folders( local_state, directory ))) goto cleanup;
        status = submit_package_file_plan( user, &buffer, catalog, catalog_size, NULL, &declined );
    }
    if (submitted) *submitted = TRUE;

done:
    hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
cleanup:
    free( buffer.data );
    release_plan( &plan );
    return hr;
}

static NTSTATUS query_loose_package_plan( HKEY user )
{
    const struct appx_loose_request header = {.tag = APPX_LOOSE_REQUEST_TAG, .version = APPX_LOOSE_VERSION,
                                             .operation = APPX_LOOSE_QUERY};
    NTSTATUS status;

    SERVER_START_REQ( execute_appx_file_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->plan_size = 0;
        wine_server_add_data( req, &header, sizeof(header) );
        status = wine_server_call( req );
        if (reply->cookie != APPX_LOOSE_REPLY_COOKIE || reply->publication != APPX_REGISTRY_UNPUBLISHED ||
            reply->state != APPX_LOOSE_AVAILABLE) status = STATUS_NOT_SUPPORTED;
    }
    SERVER_END_REQ;
    return status;
}

static NTSTATUS submit_loose_package_plan( HKEY user, unsigned int operation, const struct plan_buffer *plan,
                                           const HANDLE *files, unsigned int count, const void *data,
                                           data_size_t size, BOOL *rollback )
{
    const struct appx_loose_request header = {APPX_LOOSE_REQUEST_TAG, APPX_LOOSE_VERSION, operation, size, count, 0};
    obj_handle_t members[APPX_LOOSE_MAX_MEMBERS];
    const data_size_t prefix = sizeof(header) + count * sizeof(*members);
    const unsigned int publication = operation == APPX_LOOSE_PREFLIGHT ?
                                     APPX_REGISTRY_UNPUBLISHED : APPX_REGISTRY_PUBLISHED_SYNCED;
    unsigned int i;
    NTSTATUS status;

    if (plan->size > APPX_RECOVERY_MAX_BYTES - prefix || size > APPX_RECOVERY_MAX_BYTES - prefix - plan->size)
        return STATUS_BUFFER_OVERFLOW;
    for (i = 0; i < count; ++i) members[i] = wine_server_obj_handle( files[i] );
    SERVER_START_REQ( execute_appx_file_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->plan_size = prefix + plan->size;
        wine_server_add_data( req, &header, sizeof(header) );
        if (count) wine_server_add_data( req, members, count * sizeof(*members) );
        if (plan->size) wine_server_add_data( req, plan->data, plan->size );
        wine_server_add_data( req, data, size );
        status = wine_server_call( req );
        if (rollback)
            *rollback = status && reply->cookie == APPX_LOOSE_REPLY_COOKIE &&
                        reply->publication == APPX_REGISTRY_UNPUBLISHED && !reply->state;
        if (!status && (reply->cookie != APPX_LOOSE_REPLY_COOKIE ||
                        reply->publication != publication || reply->state))
            status = STATUS_UNSUCCESSFUL;
    }
    SERVER_END_REQ;
    return status;
}

static int compare_loose_member_paths( const WCHAR *left, const WCHAR *right, data_size_t bytes )
{
    return RtlCompareUnicodeStrings( left, bytes / sizeof(WCHAR), right, bytes / sizeof(WCHAR), TRUE );
}

HRESULT register_loose_package_receipt_locked( HKEY user, const struct wine_package_data *data, HANDLE directory )
{
    struct package_plan plan = {.max_entries = APPX_FILE_PLAN_MAX_ENTRIES,
                                .max_retained_bytes = APPX_RECOVERY_MAX_BYTES};
    struct package_local_state state = {0};
    struct appx_loose_members members;
    struct plan_buffer buffer = {0};
    HANDLE files[APPX_LOOSE_MAX_MEMBERS] = {0};
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], *profile = NULL;
    unsigned int i;
    UNICODE_STRING name;
    BOOL rollback = TRUE;
    NTSTATUS status;
    PACKAGE_ID id;
    HRESULT hr;

    if (!directory || !data || !wine_package_validate_record( data, data->size ) ||
        data->format != WINE_PACKAGE_DATA_VERSION_5 ||
        data->architecture != PROCESSOR_ARCHITECTURE_AMD64) return E_INVALIDARG;
    if ((status = query_loose_package_plan( user ))) return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    status = submit_loose_package_plan( user, APPX_LOOSE_PREFLIGHT, &buffer, NULL, 0, data, data->size, NULL );
    if (status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_DUPLICATE_NAME)
        return HRESULT_FROM_WIN32( ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED );
    if (status) return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    appx_loose_collect_members( data, &members, compare_loose_member_paths );
    if (FAILED(hr = collect_package_plan( data, directory, PACKAGE_FILE_ACL_ADD, &plan ))) goto done;
    if ((status = write_package_plan( &plan, &buffer ))) goto failed;
    for (i = 0; i < members.member_count; ++i)
    {
        RtlInitUnicodeString( &name, wine_package_string( data, members.paths[i] ) );
        status = open_package_entry( directory, &name, FALSE, FILE_READ_DATA | FILE_READ_ATTRIBUTES | FILE_EXECUTE,
                                     FALSE, &files[i] );
        if (status) goto failed;
    }
    wine_package_fill_id( data, &id );
    if (!package_local_state_family( &id, family ))
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        goto done;
    }
    if (FAILED(hr = package_local_state_get_profile( user, &profile )) ||
        FAILED(hr = package_local_state_open( profile, family, directory, &state )) ||
        FAILED(hr = package_local_state_create_folders( &state, directory ))) goto done;
    status = submit_loose_package_plan( user, APPX_LOOSE_REGISTER, &buffer, files, members.member_count,
                                        data, data->size, &rollback );
    if (status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_DUPLICATE_NAME)
    {
        hr = HRESULT_FROM_WIN32( ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED );
        goto done;
    }

failed:
    hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
done:
    package_local_state_close( &state, FAILED(hr) && rollback );
    for (i = 0; i < members.member_count; ++i)
        if (files[i]) NtClose( files[i] );
    free( profile );
    free( buffer.data );
    release_plan( &plan );
    return hr;
}

HRESULT register_loose_package_receipt( HKEY user, const struct wine_package_data *data, HANDLE directory )
{
    HANDLE mutex;
    LONG error;
    HRESULT hr;

    if ((error = wine_appx_lock_catalog( &mutex ))) return HRESULT_FROM_WIN32( error );
    hr = register_loose_package_receipt_locked( user, data, directory );
    wine_appx_unlock_catalog( mutex );
    return hr;
}

HRESULT remove_loose_package_generation( HKEY user, const WCHAR *name, UINT64 generation )
{
    BYTE selector[sizeof(generation) + PACKAGE_FULL_NAME_MAX_LENGTH * sizeof(WCHAR)];
    size_t length = wcslen( name ) * sizeof(WCHAR);
    struct plan_buffer buffer = {0};
    NTSTATUS status;

    if (!length || length > sizeof(selector) - sizeof(generation)) return E_INVALIDARG;
    memcpy( selector, &generation, sizeof(generation) );
    memcpy( selector + sizeof(generation), name, length );
    status = submit_loose_package_plan( user, APPX_LOOSE_REMOVE_GENERATION, &buffer, NULL, 0, selector,
                                        sizeof(generation) + length, NULL );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

HRESULT remove_loose_package_receipt( HKEY user, const void *receipt, UINT32 size,
                                      const struct wine_package_data *acl_data, HANDLE directory )
{
    struct package_plan plan = {.max_entries = APPX_FILE_PLAN_MAX_ENTRIES,
                                .max_retained_bytes = APPX_RECOVERY_MAX_BYTES};
    struct plan_buffer buffer = {0};
    NTSTATUS status;
    HRESULT hr = S_OK;
    HANDLE mutex;
    LONG error;

    if (!receipt || !size || !!acl_data != !!directory) return E_INVALIDARG;
    if ((error = wine_appx_lock_catalog( &mutex ))) return HRESULT_FROM_WIN32( error );
    if (acl_data)
    {
        if (FAILED(hr = collect_package_plan( acl_data, directory, PACKAGE_FILE_ACL_REMOVE, &plan ))) goto done;
        if ((status = write_package_plan( &plan, &buffer ))) goto failed;
    }
    status = submit_loose_package_plan( user, APPX_LOOSE_REMOVE, &buffer, NULL, 0, receipt, size, NULL );

failed:
    hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
done:
    free( buffer.data );
    release_plan( &plan );
    wine_appx_unlock_catalog( mutex );
    return hr;
}

struct package_install_plan
{
    struct package_plan files;
    struct plan_buffer buffer;
};

void release_package_install_plan( struct package_install_plan *plan )
{
    if (!plan) return;
    release_plan( &plan->files );
    free( plan->buffer.data );
    free( plan );
}

HRESULT create_package_install_plan( const struct wine_package_data *data, HANDLE directory,
                                     struct package_install_plan **out )
{
    struct package_install_plan *plan;
    unsigned int i;
    NTSTATUS status;
    HRESULT hr;

    *out = NULL;
    if (!(plan = calloc( 1, sizeof(*plan) ))) return E_OUTOFMEMORY;
    plan->files.max_entries = APPX_FILE_PLAN_MAX_ENTRIES;
    plan->files.max_retained_bytes = APPX_RECOVERY_MAX_BYTES;
    if (FAILED(hr = collect_package_plan( data, directory, PACKAGE_FILE_ACL_ADD, &plan->files ))) goto failed;
    if (plan->files.outside || !plan->files.count || !plan->files.entries[0].projected)
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
        goto failed;
    }
    for (i = 0; i < plan->files.count; ++i)
    {
        unsigned int flags = plan->files.entries[i].flags;

        if ((flags & APPX_FILE_PLAN_DIRECTORY) && !(flags & APPX_FILE_PLAN_ENUMERATED))
        {
            hr = HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            goto failed;
        }
    }
    if ((status = write_package_plan( &plan->files, &plan->buffer )))
    {
        hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
        goto failed;
    }
    *out = plan;
    return S_OK;

failed:
    release_package_install_plan( plan );
    return hr;
}

HRESULT submit_package_install( HKEY user, unsigned int operation, HANDLE target, HANDLE staging,
                                const struct package_install_plan *plan, const void *catalog,
                                UINT32 catalog_size, struct wine_appx_registry_result *result )
{
    NTSTATUS status;

    *result = (struct wine_appx_registry_result){APPX_REGISTRY_UNPUBLISHED};
    if (plan && catalog_size > APPX_RECOVERY_MAX_BYTES - plan->buffer.size)
        return HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW );
    result->publication = WINE_APPX_PUBLICATION_UNKNOWN;
    SERVER_START_REQ( execute_appx_install_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->operation = operation;
        req->target = wine_server_obj_handle( target );
        req->stage = wine_server_obj_handle( staging );
        req->plan_size = plan ? plan->buffer.size : 0;
        if (plan) wine_server_add_data( req, plan->buffer.data, plan->buffer.size );
        if (catalog_size) wine_server_add_data( req, catalog, catalog_size );
        status = wine_server_call( req );
        if (reply->cookie == APPX_REGISTRY_REPLY_COOKIE &&
            reply->publication <= APPX_REGISTRY_PUBLISHED_SYNCED &&
            !(reply->state & ~(APPX_REGISTRY_HAS_INTENT | APPX_REGISTRY_NEEDS_SYNC)))
        {
            result->publication = reply->publication;
            result->state = reply->state;
        }
    }
    SERVER_END_REQ;
    if (result->publication == WINE_APPX_PUBLICATION_UNKNOWN)
        return HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

HRESULT submit_package_stage_move( HKEY user, unsigned int operation, HANDLE target, HANDLE staging,
                                   LONGLONG file_id, const BYTE *nonce, const void *catalog,
                                   UINT32 catalog_size, unsigned int *movement )
{
    NTSTATUS status;

    *movement = ~0u;
    SERVER_START_REQ( move_appx_stage )
    {
        req->user = wine_server_obj_handle( user );
        req->operation = operation;
        req->target = wine_server_obj_handle( target );
        req->stage = wine_server_obj_handle( staging );
        req->file_id = file_id;
        memcpy( &req->nonce_lo, nonce, sizeof(req->nonce_lo) );
        memcpy( &req->nonce_hi, nonce + sizeof(req->nonce_lo), sizeof(req->nonce_hi) );
        wine_server_add_data( req, catalog, catalog_size );
        status = wine_server_call( req );
        if (reply->cookie == APPX_STAGE_REPLY_COOKIE && reply->movement <= APPX_STAGE_MOVED_SYNCED)
            *movement = reply->movement;
    }
    SERVER_END_REQ;
    TRACE( "stage move %u, status %#lx, movement %u.\n", operation, status, *movement );
    if ((status && *movement == APPX_STAGE_NO_MOVE) || (!status && *movement == APPX_STAGE_MOVED_SYNCED))
        return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    if (!status || *movement != APPX_STAGE_MOVED_UNSYNCED) *movement = ~0u;
    return HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
}

HRESULT submit_package_remove( HKEY user, unsigned int operation, HANDLE target, HANDLE staging,
                               const BYTE *nonce, const void *catalog, UINT32 catalog_size,
                               unsigned int *ownership )
{
    unsigned int cookie, publication, state, phase, movement, owned;
    NTSTATUS status;

    SERVER_START_REQ( execute_appx_remove_transaction )
    {
        req->user = wine_server_obj_handle( user );
        req->operation = operation;
        req->target = wine_server_obj_handle( target );
        req->stage = wine_server_obj_handle( staging );
        if (operation != APPX_REMOVE_QUERY)
        {
            memcpy( &req->nonce_lo, nonce, sizeof(req->nonce_lo) );
            memcpy( &req->nonce_hi, nonce + sizeof(req->nonce_lo), sizeof(req->nonce_hi) );
            wine_server_add_data( req, catalog, catalog_size );
        }
        status = wine_server_call( req );
        cookie = reply->cookie;
        publication = reply->publication;
        state = reply->state;
        phase = reply->phase;
        movement = reply->movement;
        owned = reply->witnessed;
    }
    SERVER_END_REQ;

    TRACE( "remove %s, status %#lx, publication %u, state %#x, phase %u, movement %u, witnessed %u.\n",
           operation == APPX_REMOVE_QUERY ? "query" : operation == APPX_REMOVE_RECLAIM ? "reclaim" : "execute",
           status, publication, state, phase, movement, owned );
    if (cookie != APPX_REMOVE_REPLY_COOKIE || publication > APPX_REGISTRY_PUBLISHED_SYNCED ||
        (state & ~(APPX_REGISTRY_HAS_INTENT | APPX_REGISTRY_NEEDS_SYNC)) || phase > APPX_REMOVE_RECLAIM_PREPARED ||
        movement > APPX_STAGE_MOVED_SYNCED || owned > APPX_OWNERSHIP_RETAINED)
        return HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
    if (status) return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    if (phase || state) return HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
    if (operation == APPX_REMOVE_QUERY)
    {
        if (publication != APPX_REGISTRY_UNPUBLISHED || movement != APPX_STAGE_NO_MOVE)
            return HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
    }
    else if (publication != APPX_REGISTRY_PUBLISHED_SYNCED ||
             !((owned == APPX_OWNERSHIP_NONE && movement == APPX_STAGE_MOVED_SYNCED) ||
               (operation == APPX_REMOVE_EXECUTE && owned == APPX_OWNERSHIP_RETAINED && movement == APPX_STAGE_NO_MOVE)))
        return HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
    if (ownership) *ownership = owned;
    return S_OK;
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

struct staged_plan_node
{
    struct rb_entry identity_entry;
    FILE_OBJECTID_BUFFER identity;
    struct staged_plan_node *next, *parent, *children, *sibling;
    struct package_plan_entry entry;
    PSECURITY_DESCRIPTOR stored;
    size_t stored_size;
    NTSTATUS update_status, edge_update_status;
    unsigned int tree_index, node_index;
    BOOL included;
};

struct staged_plan_phase
{
    struct staged_plan_node *node;
    PSECURITY_DESCRIPTOR raw, stored;
    size_t raw_size, stored_size;
};

struct staged_plan_binding
{
    struct staged_plan_node *root, *outside;
};

struct staged_plan
{
    struct rb_tree identities;
    struct staged_plan_node *nodes;
    struct staged_plan_binding *bindings;
    struct staged_plan_phase *phases;
    struct staged_plan_node **children;
    FILE_DIRECTORY_INFORMATION *directory_info;
    unsigned int node_count, identity_count;
    size_t retained_size, transient_size;
};

static HRESULT plan_status_result( NTSTATUS status )
{
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

static int compare_staged_identity( const void *key, const struct rb_entry *entry )
{
    const struct staged_plan_node *node = RB_ENTRY_VALUE( entry, const struct staged_plan_node, identity_entry );

    return memcmp( key, node->identity.ObjectId, sizeof(node->identity.ObjectId) );
}

static int __cdecl compare_staged_children( const void *left, const void *right )
{
    const struct staged_plan_node *const *a = left, *const *b = right;

    return strcmp( (*a)->entry.path, (*b)->entry.path );
}

static PSECURITY_DESCRIPTOR staged_plan_current( const struct staged_plan_node *node )
{
    return node->stored ? node->stored : node->entry.original;
}

static NTSTATUS charge_staged_bytes( struct staged_plan *plan, size_t size )
{
    if (size > APPX_RECOVERY_MAX_BYTES - plan->retained_size - plan->transient_size) return STATUS_BUFFER_OVERFLOW;
    plan->retained_size += size;
    return STATUS_SUCCESS;
}

/* Nodes and their first witnesses stay live for the entire request. An
 * outside witness does not become a physical tree entry until observed as
 * a catalog root or through an enumerated edge. */
static HRESULT intern_staged_node( struct staged_plan *plan, struct package_plan_entry *entry,
                                   NTSTATUS update_status, BOOL included, struct staged_plan_node **result )
{
    const size_t original_size = GetSecurityDescriptorLength( entry->original );
    struct staged_plan_node *node;
    FILE_OBJECTID_BUFFER id;
    struct rb_entry *match;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = query_package_file_id( entry->handle, &id ))) return hr;
    match = rb_get( &plan->identities, id.ObjectId );
    if (match)
    {
        node = RB_ENTRY_VALUE( match, struct staged_plan_node, identity_entry );
        if ((node->entry.flags & APPX_FILE_PLAN_DIRECTORY) != (entry->flags & APPX_FILE_PLAN_DIRECTORY) ||
            original_size != GetSecurityDescriptorLength( node->entry.original ) ||
            memcmp( node->entry.original, entry->original, original_size ))
            return plan_status_result( STATUS_FILE_LOCK_CONFLICT );
    }
    else
    {
        if (plan->identity_count == APPX_FILE_PLAN_MAX_ENTRIES + APPX_FILE_CONTAINED_MAX_COUNT)
            return plan_status_result( STATUS_BUFFER_OVERFLOW );
        if ((status = charge_staged_bytes( plan, original_size ))) return plan_status_result( status );
        if (!(node = calloc( 1, sizeof(*node) ))) return E_OUTOFMEMORY;
        node->entry = *entry;
        node->identity = id;
        node->update_status = update_status;
        node->tree_index = ~0u;
        memset( entry, 0, sizeof(*entry) );
        node->next = plan->nodes;
        plan->nodes = node;
        rb_put( &plan->identities, id.ObjectId, &node->identity_entry );
        ++plan->identity_count;
    }

    if (included && !node->included)
    {
        if (plan->node_count == APPX_FILE_PLAN_MAX_ENTRIES) return plan_status_result( STATUS_BUFFER_OVERFLOW );
        node->included = TRUE;
        ++plan->node_count;
    }

    if (node->update_status && !update_status && entry->handle)
    {
        NtClose( node->entry.handle );
        node->entry.handle = entry->handle;
        node->update_status = STATUS_SUCCESS;
        entry->handle = NULL;
    }
    *result = node;
    return S_OK;
}

static HRESULT stage_plan_root( struct staged_plan *plan, const struct package_file_edit *edit,
                                ACCESS_MASK access, struct staged_plan_node **result, NTSTATUS *open_status )
{
    const WCHAR *path = wine_package_string( edit->data, edit->data->path );
    struct package_plan_entry entry = {.flags = APPX_FILE_PLAN_DIRECTORY};
    NTSTATUS status;
    HRESULT hr;

    if (!path) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    status = open_plan_root( path, edit->directory, access, &entry.handle );
    if (open_status) *open_status = status;
    if (!status) status = query_plan_security( entry.handle, &entry.original, NULL );
    if (status) hr = plan_status_result( status );
    else hr = intern_staged_node( plan, &entry, access & WRITE_DAC ? STATUS_SUCCESS : STATUS_ACCESS_DENIED,
                                  TRUE, result );
    release_plan_entry( &entry );
    return hr;
}

static HRESULT stage_outside_parent( struct staged_plan *plan, const struct package_file_edit *edit,
                                     struct staged_plan_node *root, struct staged_plan_node **result,
                                     NTSTATUS *query_status )
{
    const WCHAR *path = wine_package_string( edit->data, edit->data->path );
    struct package_plan_entry entry = {.flags = APPX_FILE_PLAN_DIRECTORY};
    HRESULT hr = S_OK;

    *query_status = STATUS_SUCCESS;
    if (root->parent)
    {
        *result = root->parent;
        return S_OK;
    }
    if (!(*query_status = open_outside_parent( path, &entry.handle )))
        *query_status = query_plan_security( entry.handle, &entry.original, NULL );
    if (*query_status == STATUS_NO_MEMORY) hr = plan_status_result( *query_status );
    else if (!*query_status)
    {
        hr = intern_staged_node( plan, &entry, STATUS_ACCESS_DENIED, FALSE, result );
        if (SUCCEEDED(hr) && *result == root) hr = plan_status_result( STATUS_FILE_LOCK_CONFLICT );
    }
    release_plan_entry( &entry );
    return hr;
}

static HRESULT stage_plan_child( struct staged_plan *plan, HANDLE scan, struct staged_plan_node *parent,
                                 struct staged_plan_node **result )
{
    struct package_plan_entry entry;
    struct staged_plan_node *child, *ancestor;
    NTSTATUS status, update_status;
    char *name = NULL;
    BOOL cut;
    HRESULT hr;

    if ((status = capture_plan_child( scan, plan->directory_info, &entry, &update_status, &cut )))
        return plan_status_result( status );
    if ((status = query_plan_path( entry.handle, NULL, &name ))) hr = plan_status_result( status );
    else if (SUCCEEDED(hr = intern_staged_node( plan, &entry, update_status, TRUE, &child )))
    {
        /* A second observed name for this object is outside the tree contract. */
        for (ancestor = parent; ancestor && ancestor != child; ancestor = ancestor->parent) ;
        if (ancestor || child->parent) hr = plan_status_result( STATUS_FILE_LOCK_CONFLICT );
        else if ((status = charge_staged_bytes( plan, strlen( name ) + 1 ))) hr = plan_status_result( status );
        else
        {
            child->parent = parent;
            child->edge_update_status = update_status;
            child->entry.path = name;
            *result = child;
            name = NULL;
        }
    }

    free( name );
    release_plan_entry( &entry );
    return hr;
}

#define STAGED_DIRECTORY_INFO_SIZE (offsetof(FILE_DIRECTORY_INFORMATION, FileName) + USHRT_MAX)

static HRESULT enumerate_staged_children( struct staged_plan *plan, struct staged_plan_node *parent )
{
    const ACCESS_MASK access = READ_CONTROL | FILE_LIST_DIRECTORY | FILE_TRAVERSE;
    unsigned int i, count = 0;
    NTSTATUS status;
    HANDLE scan;
    HRESULT hr;

    if (!(parent->entry.flags & APPX_FILE_PLAN_DIRECTORY) || (parent->entry.flags & APPX_FILE_PLAN_ENUMERATED))
        return S_OK;
    if ((status = open_plan_root( NULL, parent->entry.handle, access, &scan ))) return plan_status_result( status );
    while (!(status = read_plan_child( scan, plan->directory_info, STAGED_DIRECTORY_INFO_SIZE )))
    {
        if (count == APPX_FILE_PLAN_MAX_ENTRIES)
        {
            NtClose( scan );
            return plan_status_result( STATUS_BUFFER_OVERFLOW );
        }
        if (FAILED(hr = stage_plan_child( plan, scan, parent, &plan->children[count] )))
        {
            NtClose( scan );
            return hr;
        }
        ++count;
    }
    NtClose( scan );
    if (status != STATUS_NO_MORE_FILES) return plan_status_result( status );
    qsort( plan->children, count, sizeof(*plan->children), compare_staged_children );
    for (i = 1; i < count; ++i)
        if (!compare_staged_children( &plan->children[i - 1], &plan->children[i] ))
            return plan_status_result( STATUS_FILE_LOCK_CONFLICT );
    while (count)
    {
        struct staged_plan_node *child = plan->children[--count];

        child->sibling = parent->children;
        parent->children = child;
    }
    parent->entry.flags |= APPX_FILE_PLAN_ENUMERATED;
    return S_OK;
}

/* Apply the storage rules to a raw projected assignment using the raw
 * phase-start descriptor for owner and group. The witness stays immutable. */
static NTSTATUS store_phase_dacl( PSECURITY_DESCRIPTOR before, PSECURITY_DESCRIPTOR projected,
                                   PSECURITY_DESCRIPTOR *result, size_t *allocated )
{
    const SECURITY_DESCRIPTOR_CONTROL dacl_bits = SE_DACL_PRESENT | SE_DACL_DEFAULTED |
        SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED;
    SECURITY_DESCRIPTOR_CONTROL before_control, after_control;
    SECURITY_DESCRIPTOR_RELATIVE *stored;
    ACL_SIZE_INFORMATION info;
    DWORD revision, owner_size, group_size, acl_size = 0;
    BOOL present, defaulted;
    PSID owner, group;
    PACL dacl;
    unsigned int status;
    size_t size;

    if (!GetSecurityDescriptorControl( before, &before_control, &revision ) ||
        !GetSecurityDescriptorControl( projected, &after_control, &revision ) ||
        !GetSecurityDescriptorOwner( before, &owner, &defaulted ) || !owner ||
        !GetSecurityDescriptorGroup( before, &group, &defaulted ) || !group ||
        !GetSecurityDescriptorDacl( projected, &present, &dacl, &defaulted ) || !present)
        return STATUS_INVALID_SECURITY_DESCR;
    owner_size = GetLengthSid( owner );
    group_size = GetLengthSid( group );
    if (dacl)
    {
        if (!GetAclInformation( dacl, &info, sizeof(info), AclSizeInformation ))
            return STATUS_INVALID_ACL;
        acl_size = info.AclBytesInUse;
    }

    size = sizeof(*stored) + owner_size + group_size + acl_size;
    if (!(stored = calloc( 1, size ))) return STATUS_NO_MEMORY;
    stored->Revision = SECURITY_DESCRIPTOR_REVISION;
    stored->Control = (before_control & ~dacl_bits) | SE_SELF_RELATIVE |
                      (after_control & dacl_bits & ~SE_DACL_AUTO_INHERIT_REQ);
    stored->Owner = sizeof(*stored);
    stored->Group = stored->Owner + owner_size;
    memcpy( (BYTE *)stored + stored->Owner, owner, owner_size );
    memcpy( (BYTE *)stored + stored->Group, group, group_size );
    if (dacl)
    {
        PACL copy;

        stored->Dacl = stored->Group + group_size;
        copy = (PACL)((BYTE *)stored + stored->Dacl);
        memcpy( copy, dacl, acl_size );
        copy->AclSize = acl_size;
        if ((stored->Control & SE_DACL_AUTO_INHERITED) && (status = wine_normalize_file_dacl( copy )))
        {
            free( stored );
            return status;
        }
    }
    *allocated = size;
    *result = stored;
    return STATUS_SUCCESS;
}

static NTSTATUS hold_phase_bytes( struct staged_plan *plan, size_t size )
{
    if (size > APPX_RECOVERY_MAX_BYTES - plan->retained_size - plan->transient_size)
        return STATUS_BUFFER_OVERFLOW;
    plan->transient_size += size;
    return STATUS_SUCCESS;
}

/* Do not replace a phase-start descriptor until every child has consumed
 * its parent's raw projection and all stored images have been built. */
static HRESULT project_staged_phase( struct staged_plan *plan, struct staged_plan_node *root,
                                     struct staged_plan_node *parent, PACL acl )
{
    struct staged_plan_phase *queue = plan->phases;
    NTSTATUS status;
    unsigned int i, used = 1;
    HRESULT hr;

    queue[0] = (struct staged_plan_phase){.node = root};
    status = __wine_derive_file_dacl( parent ? staged_plan_current( parent ) : NULL,
                                     staged_plan_current( root ), acl, TRUE, &queue[0].raw );
    if (status) goto failed;
    queue[0].raw_size = GetSecurityDescriptorLength( queue[0].raw );
    if ((status = hold_phase_bytes( plan, queue[0].raw_size ))) goto failed;

    for (i = 0; i < used; ++i)
    {
        struct staged_plan_phase *phase = &queue[i];
        struct staged_plan_node *node = phase->node, *child;
        PSECURITY_DESCRIPTOR before = staged_plan_current( node );

        if (FAILED(hr = enumerate_staged_children( plan, node ))) goto done;
        for (child = node->children; child; child = child->sibling)
        {
            struct staged_plan_phase *next;
            BOOL cut;

            if ((status = get_plan_dacl_cut( staged_plan_current( child ), &cut ))) goto failed;
            if (cut) continue;
            if ((status = child->edge_update_status)) goto failed;
            if (used == APPX_FILE_PLAN_MAX_ENTRIES)
            {
                status = STATUS_BUFFER_OVERFLOW;
                goto failed;
            }
            next = &queue[used++];
            *next = (struct staged_plan_phase){.node = child};
            if ((status = __wine_inherit_file_dacl( before, phase->raw, staged_plan_current( child ),
                                                    !!(child->entry.flags & APPX_FILE_PLAN_DIRECTORY), &next->raw )))
                goto failed;
            next->raw_size = GetSecurityDescriptorLength( next->raw );
            if ((status = hold_phase_bytes( plan, next->raw_size ))) goto failed;
        }
        if ((status = store_phase_dacl( before, phase->raw, &phase->stored, &phase->stored_size )) ||
            (status = hold_phase_bytes( plan, phase->stored_size ))) goto failed;
        RtlDeleteSecurityObject( &phase->raw );
        phase->raw = NULL;
        plan->transient_size -= phase->raw_size;
    }

    for (i = 0; i < used; ++i)
    {
        struct staged_plan_node *node = queue[i].node;

        plan->retained_size -= node->stored_size;
        free( node->stored );
        node->stored = queue[i].stored;
        node->stored_size = queue[i].stored_size;
        plan->retained_size += node->stored_size;
        queue[i].stored = NULL;
    }
    hr = S_OK;
    goto done;

failed:
    hr = plan_status_result( status );
done:
    for (i = 0; i < used; ++i)
    {
        if (queue[i].raw) RtlDeleteSecurityObject( &queue[i].raw );
        free( queue[i].stored );
    }
    plan->transient_size = 0;
    return hr;
}

static HRESULT stage_retirement( struct staged_plan *plan, const struct package_file_edit *edit,
                                 struct staged_plan_binding *binding )
{
    const ACCESS_MASK update_access = READ_CONTROL | WRITE_DAC | FILE_LIST_DIRECTORY | FILE_TRAVERSE;
    struct staged_plan_node *root = binding->root, *opened = NULL, *parent = NULL;
    PSECURITY_DESCRIPTOR before = staged_plan_current( root );
    PACL replacement = NULL;
    BOOL change, protected;
    NTSTATUS status, open_status = STATUS_SUCCESS, parent_status = STATUS_SUCCESS;
    HRESULT hr, update = S_OK;

    if (edit->action == PACKAGE_FILE_ACL_REMOVE)
    {
        update = stage_plan_root( plan, edit, update_access, &opened, &open_status );
        /* Allow a denied update open only if the ACL already needs no change. */
        if (FAILED(update) && open_status != STATUS_ACCESS_DENIED) return update;
        if (opened && opened != root) return plan_status_result( STATUS_FILE_LOCK_CONFLICT );
        /* Query conversion uses the simulated phase-start parent,
         * including changes projected by a preceding retirement. */
        if (__wine_file_dacl_needs_query_conversion( before ) &&
            FAILED(hr = stage_outside_parent( plan, edit, root, &parent, &parent_status ))) return hr;
    }
    hr = get_plan_root_acl( edit->data, edit->action, before, parent ? staged_plan_current( parent ) : NULL,
                            &replacement, &change );
    if (FAILED(hr)) return hr;
    if (!change) goto keep_parent;
    if (FAILED(update))
    {
        hr = update;
        goto done;
    }
    if ((status = get_plan_dacl_protection( before, &protected )))
    {
        hr = plan_status_result( status );
        goto done;
    }
    if (replacement && !protected)
    {
        if (!parent && !parent_status &&
            FAILED(hr = stage_outside_parent( plan, edit, root, &parent, &parent_status ))) goto done;
        if (parent_status)
        {
            hr = plan_status_result( parent_status );
            goto done;
        }
    }
    if (FAILED(hr = project_staged_phase( plan, root, parent, replacement ))) goto done;

keep_parent:
    /* An enumerated parent already has its own witness in the tree. */
    if (parent && !root->parent) binding->outside = parent;

done:
    free( replacement );
    return hr;
}

static NTSTATUS join_staged_path( struct staged_plan *staged, const char *parent, const char *basename, char **result )
{
    size_t prefix = parent ? strlen( parent ) + 1 : 0, length = strlen( basename );
    char *path;
    size_t size;

    if (prefix + length > APPX_FILE_PLAN_MAX_PATH) return STATUS_OBJECT_NAME_INVALID;
    size = prefix + length + 1;
    if (size > APPX_RECOVERY_MAX_BYTES - staged->retained_size - staged->transient_size)
        return STATUS_BUFFER_OVERFLOW;
    if (!(path = malloc( size ))) return STATUS_NO_MEMORY;
    if (prefix)
    {
        memcpy( path, parent, prefix - 1 );
        path[prefix - 1] = '/';
    }
    memcpy( path + prefix, basename, length + 1 );
    staged->transient_size += size;
    *result = path;
    return STATUS_SUCCESS;
}

static NTSTATUS write_staged_tree( struct staged_plan *staged, struct plan_buffer *buffer,
                                  struct package_plan_entry *entries, unsigned int binding_index,
                                  unsigned int *written )
{
    const struct staged_plan_binding *binding = &staged->bindings[binding_index];
    struct staged_plan_node **queue = staged->children;
    struct package_plan plan = {.entries = entries};
    unsigned int tree = binding->root->tree_index, used = 1, i;
    NTSTATUS status;

    if (binding->outside)
    {
        plan.outside = binding->outside->entry.handle;
        plan.outside_sd = binding->outside->entry.original;
    }
    queue[0] = binding->root;
    binding->root->node_index = 0;
    for (i = 0; i < used; ++i)
    {
        struct staged_plan_node *node = queue[i], *child;
        struct package_plan_entry *entry = &entries[i];

        *entry = node->entry;
        entry->projected = node->stored;
        entry->parent = node->parent ? node->parent->node_index : APPX_FILE_PLAN_NO_PARENT;
        entry->path = NULL;
        if (node->parent && (status = join_staged_path( staged, entries[entry->parent].path,
                                                       node->entry.path, &entry->path ))) goto done;
        ++plan.count;
        for (child = node->children; child; child = child->sibling)
        {
            if (used == staged->node_count || child->tree_index != ~0u)
            {
                status = STATUS_FILE_LOCK_CONFLICT;
                goto done;
            }
            child->tree_index = tree;
            child->node_index = used;
            queue[used++] = child;
        }
    }
    status = write_contained_plan_tree( buffer, &plan, binding_index );
    if (!status) *written += plan.count;

done:
    while (plan.count) free( entries[--plan.count].path );
    staged->transient_size = 0;
    return status;
}

static NTSTATUS write_staged_request( struct staged_plan *staged, struct plan_buffer *buffer,
                                      const struct package_file_edit *edits, unsigned int count )
{
    struct appx_file_contained_intent_header header = {APPX_FILE_CONTAINED_INTENT_VERSION, 0, count, 0};
    struct package_plan_entry *entries = NULL;
    unsigned int *roots, i, written = 0;
    NTSTATUS status;

    if (!(roots = malloc( count * sizeof(*roots) ))) return STATUS_NO_MEMORY;
    /* Only enumerated edges join components. An outside witness alone does
     * not prove membership in any serialized tree. */
    for (i = 0; i < count; ++i)
    {
        const struct staged_plan_binding *binding = &staged->bindings[i];
        struct staged_plan_node *root = binding->root;

        if (root->parent)
        {
            if (binding->outside && binding->outside != root->parent) goto conflict;
        }
        else if (root->tree_index == ~0u)
        {
            root->tree_index = header.tree_count;
            roots[header.tree_count++] = i;
        }
        else if (binding->outside)
        {
            const struct staged_plan_binding *designated = &staged->bindings[roots[root->tree_index]];

            if (designated->outside && designated->outside != binding->outside) goto conflict;
            if (!designated->outside) roots[root->tree_index] = i;
        }
    }
    if (!header.tree_count) goto conflict;
    status = STATUS_NO_MEMORY;
    if (!(entries = malloc( staged->node_count * sizeof(*entries) ))) goto done;
    if ((status = append_plan_data( buffer, &header, sizeof(header) ))) goto done;
    for (i = 0; i < header.tree_count; ++i)
        if ((status = write_staged_tree( staged, buffer, entries, roots[i], &written ))) goto done;
    if (written != staged->node_count) goto conflict;
    for (i = 0; i < count; ++i)
    {
        const struct staged_plan_node *node = staged->bindings[i].root;

        if ((status = write_contained_plan_binding( buffer, &edits[i], node->tree_index, node->node_index ))) goto done;
    }
    goto done;

conflict:
    status = STATUS_FILE_LOCK_CONFLICT;
done:
    free( entries );
    free( roots );
    return status;
}

static void release_staged_plan( struct staged_plan *plan )
{
    while (plan->nodes)
    {
        struct staged_plan_node *node = plan->nodes;

        plan->nodes = node->next;
        release_plan_entry( &node->entry );
        free( node->stored );
        free( node );
    }
    free( plan->directory_info );
    free( plan->children );
    free( plan->phases );
    free( plan->bindings );
}

HRESULT execute_package_file_batch( HKEY user, const struct package_file_edit *edits, unsigned int count )
{
    struct staged_plan plan = {0};
    struct plan_buffer buffer = {0};
    unsigned int i;
    NTSTATUS status;
    HRESULT hr = E_OUTOFMEMORY;

    if (!edits || count < 2 || count > APPX_FILE_CONTAINED_MAX_COUNT || count > APPX_FILE_PLAN_MAX_ENTRIES)
        return E_INVALIDARG;
    rb_init( &plan.identities, compare_staged_identity );
    if (!(plan.bindings = calloc( count, sizeof(*plan.bindings) )) ||
        !(plan.phases = malloc( APPX_FILE_PLAN_MAX_ENTRIES * sizeof(*plan.phases) )) ||
        !(plan.children = malloc( APPX_FILE_PLAN_MAX_ENTRIES * sizeof(*plan.children) )) ||
        !(plan.directory_info = malloc( STAGED_DIRECTORY_INFO_SIZE ))) goto done;
    for (i = 0; i < count; ++i)
    {
        const struct package_file_edit *edit = &edits[i];

        if (!edit->data || !edit->catalog || !edit->catalog_size ||
            (edit->action != PACKAGE_FILE_ACL_REMOVE && edit->action != PACKAGE_FILE_ACL_OBSERVE))
        {
            hr = E_INVALIDARG;
            goto done;
        }
        if (FAILED(hr = stage_plan_root( &plan, edit, READ_CONTROL, &plan.bindings[i].root, NULL ))) goto done;
    }
    for (i = 0; i < count; ++i)
        if (FAILED(hr = stage_retirement( &plan, &edits[i], &plan.bindings[i] ))) goto done;
    if (!(status = write_staged_request( &plan, &buffer, edits, count )))
    {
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
    }
    hr = plan_status_result( status );

done:
    free( buffer.data );
    release_staged_plan( &plan );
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
    if (cookie != APPX_REGISTRY_REPLY_COOKIE ||
        (value.state & ~(APPX_REGISTRY_HAS_INTENT | APPX_REGISTRY_NEEDS_SYNC | APPX_REGISTRY_SERVER_RECOVERY)) ||
        ((value.state & APPX_REGISTRY_SERVER_RECOVERY) && (root || tree_index || value.state & APPX_REGISTRY_HAS_INTENT)) ||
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
    if (initial.state & APPX_REGISTRY_SERVER_RECOVERY)
    {
        status = restore_package_recovery( user, NULL, 0, 0 );
        goto done;
    }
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
