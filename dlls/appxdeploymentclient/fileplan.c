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
    unsigned int count, capacity;
    size_t retained_bytes;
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

static NTSTATUS open_plan_entry( HANDLE parent, UNICODE_STRING *name, BOOL directory, ACCESS_MASK access,
                                 HANDLE *handle )
{
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    ULONG options = FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT;

    options |= directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE;
    if (directory && (access & FILE_LIST_DIRECTORY))
    {
        access |= SYNCHRONIZE;
        options |= FILE_SYNCHRONOUS_IO_NONALERT;
    }
    InitializeObjectAttributes( &attr, name, OBJ_CASE_INSENSITIVE, parent, NULL );
    return NtOpenFile( handle, access, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE |
                       FILE_SHARE_DELETE, options );
}

static NTSTATUS open_plan_directory( const WCHAR *path, ACCESS_MASK access, HANDLE *handle )
{
    UNICODE_STRING name;
    NTSTATUS status;

    if (!RtlDosPathNameToNtPathName_U( path, &name, NULL, NULL )) return STATUS_OBJECT_PATH_SYNTAX_BAD;
    status = open_plan_entry( NULL, &name, TRUE, access, handle );
    RtlFreeUnicodeString( &name );
    return status;
}

static NTSTATUS open_plan_root( const WCHAR *path, HANDLE retained, ACCESS_MASK access, HANDLE *handle )
{
    UNICODE_STRING empty = RTL_CONSTANT_STRING(L"");

    if (retained) return open_plan_entry( retained, &empty, TRUE, access, handle );
    return open_plan_directory( path, access, handle );
}

static NTSTATUS query_plan_security( HANDLE handle, PSECURITY_DESCRIPTOR *result, BOOL *cut )
{
    const SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    PSECURITY_DESCRIPTOR sd;
    SECURITY_DESCRIPTOR_CONTROL control;
    BOOL present, defaulted;
    DWORD size, revision;
    NTSTATUS status;
    PACL acl;

    status = NtQuerySecurityObject( handle, info, NULL, 0, &size );
    if (status != STATUS_BUFFER_TOO_SMALL) return status ? status : STATUS_INVALID_SECURITY_DESCR;
    if (!(sd = malloc( size ))) return STATUS_NO_MEMORY;
    status = NtQuerySecurityObject( handle, info, sd, size, &size );
    if (!status && cut)
    {
        if (!GetSecurityDescriptorControl( sd, &control, &revision ) ||
            !GetSecurityDescriptorDacl( sd, &present, &acl, &defaulted )) status = STATUS_INVALID_SECURITY_DESCR;
        else *cut = (control & SE_DACL_PROTECTED) || !present || !acl;
    }
    if (status) free( sd );
    else *result = sd;
    return status;
}

static NTSTATUS acquire_outside_parent( struct package_plan *plan, const WCHAR *path )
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
    status = open_plan_directory( copy, READ_CONTROL, &plan->outside );
    free( copy );
    if (status) return status;
    return query_plan_security( plan->outside, &plan->outside_sd, NULL );
}

static NTSTATUS set_plan_path( struct package_plan_entry *entry, const char *parent )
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

    status = NtQueryInformationFile( entry->handle, &io, &name, sizeof(name), WineFileUnixNameInformation );
    if (status) return status;
    if (!name.info.Length || name.info.Length > sizeof(name.storage) - offsetof(WINE_FILE_UNIX_NAME_INFORMATION, Name))
        return STATUS_OBJECT_NAME_INVALID;
    end = start = name.info.Name + name.info.Length;
    while (start > name.info.Name && start[-1] != '/') --start;
    if (!(size = end - start) || size + prefix > APPX_FILE_PLAN_MAX_PATH || memchr( start, 0, size ))
        return STATUS_OBJECT_NAME_INVALID;
    if (!(entry->path = malloc( prefix + size + 1 ))) return STATUS_NO_MEMORY;
    if (prefix)
    {
        memcpy( entry->path, parent, prefix - 1 );
        entry->path[prefix - 1] = '/';
    }
    memcpy( entry->path + prefix, start, size );
    entry->path[prefix + size] = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS append_plan_entry( struct package_plan *plan, const struct package_plan_entry *entry )
{
    size_t size = GetSecurityDescriptorLength( entry->original );

    if (entry->projected) size += GetSecurityDescriptorLength( entry->projected );
    if (entry->path) size += strlen( entry->path ) + 1;
    if (size > APPX_RECOVERY_MAX_BYTES - plan->retained_bytes) return STATUS_BUFFER_OVERFLOW;
    if (plan->count == plan->capacity)
    {
        unsigned int capacity = min( APPX_FILE_PLAN_MAX_ENTRIES, plan->capacity ? 2 * plan->capacity : 16 );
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

static NTSTATUS collect_plan_child( struct package_plan *plan, unsigned int parent,
                                    const FILE_DIRECTORY_INFORMATION *info )
{
    struct package_plan_entry entry = {.parent = parent};
    const struct package_plan_entry *directory = &plan->entries[parent];
    UNICODE_STRING name = {info->FileNameLength, info->FileNameLength, (WCHAR *)info->FileName};
    ACCESS_MASK access = READ_CONTROL | WRITE_DAC;
    BOOL is_directory = !!(info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY), cut;
    NTSTATUS status, update_status;

    if (info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return STATUS_NOT_SUPPORTED;
    if (is_directory)
    {
        entry.flags = APPX_FILE_PLAN_DIRECTORY;
        access |= FILE_LIST_DIRECTORY | FILE_TRAVERSE;
    }
    update_status = open_plan_entry( directory->handle, &name, is_directory, access, &entry.handle );
    if (update_status == STATUS_ACCESS_DENIED)
        status = open_plan_entry( directory->handle, &name, is_directory, READ_CONTROL, &entry.handle );
    else status = update_status;
    if (status) return status;
    if ((status = query_plan_security( entry.handle, &entry.original, &cut ))) goto failed;
    if (!cut)
    {
        if ((status = update_status)) goto failed;
        if ((status = __wine_inherit_file_dacl( directory->original, directory->projected, entry.original,
                                               is_directory, &entry.projected ))) goto failed;
        if (is_directory) entry.flags |= APPX_FILE_PLAN_ENUMERATED;
    }
    if ((status = set_plan_path( &entry, directory->path )) ||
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

static HRESULT collect_package_plan( const struct wine_package_data *data, HANDLE directory, BOOL add, BOOL edit_acl,
                                     struct package_plan *plan )
{
    const size_t name_offset = offsetof(FILE_DIRECTORY_INFORMATION, FileName);
    const size_t info_size = name_offset + USHRT_MAX;
    const WCHAR *path = wine_package_string( data, data->path );
    struct package_plan_entry root = {.parent = APPX_FILE_PLAN_NO_PARENT, .flags = APPX_FILE_PLAN_DIRECTORY};
    FILE_DIRECTORY_INFORMATION *info;
    SECURITY_DESCRIPTOR_CONTROL control;
    PACL original, replacement = NULL;
    BOOL change = FALSE, present, defaulted;
    unsigned int i, first;
    IO_STATUS_BLOCK io;
    NTSTATUS status, update_status = STATUS_SUCCESS;
    HRESULT hr = S_OK;
    DWORD revision;
    HANDLE handle;

    if (!path) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (edit_acl)
    {
        update_status = open_plan_root( path, directory, READ_CONTROL | WRITE_DAC | FILE_LIST_DIRECTORY |
                                                          FILE_TRAVERSE, &root.handle );
        if (update_status && update_status != STATUS_ACCESS_DENIED)
            return HRESULT_FROM_WIN32( RtlNtStatusToDosError( update_status ) );
    }
    if (!root.handle && (status = open_plan_root( path, directory, READ_CONTROL, &root.handle )))
        return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    if ((status = query_plan_security( root.handle, &root.original, NULL ))) goto failed;
    if (edit_acl)
    {
        if (!GetSecurityDescriptorDacl( root.original, &present, &original, &defaulted ))
        {
            status = STATUS_INVALID_SECURITY_DESCR;
            goto failed;
        }
        if (FAILED(hr = package_registration_acl( data, add, original, &replacement, &change ))) goto failed;
    }
    if (change)
    {
        if ((status = update_status)) goto failed;
        root.flags |= APPX_FILE_PLAN_ENUMERATED;
        if (!GetSecurityDescriptorControl( root.original, &control, &revision ))
        {
            status = STATUS_INVALID_SECURITY_DESCR;
            goto failed;
        }
        if (replacement && !(control & SE_DACL_PROTECTED) && (status = acquire_outside_parent( plan, path )))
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
            status = NtQueryDirectoryFile( handle, NULL, NULL, NULL, &io, info, info_size,
                                           FileDirectoryInformation, TRUE, NULL, FALSE );
            if (status) break;
            if (io.Information < name_offset || io.Information > info_size ||
                !info->FileNameLength || info->FileNameLength > io.Information - name_offset ||
                info->FileNameLength % sizeof(WCHAR))
            {
                status = STATUS_DATA_ERROR;
                break;
            }
            if ((info->FileNameLength == sizeof(WCHAR) && info->FileName[0] == '.') ||
                (info->FileNameLength == 2 * sizeof(WCHAR) && info->FileName[0] == '.' && info->FileName[1] == '.'))
                continue;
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
                                   BOOL add, BOOL edit_acl,
                                   const void *catalog, UINT32 catalog_size )
{
    struct package_plan plan = {0};
    struct plan_buffer buffer = {0};
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = collect_package_plan( data, directory, add, edit_acl, &plan )))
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
