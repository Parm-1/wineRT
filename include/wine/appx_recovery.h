/*
 * Wine AppX recovery record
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

#ifndef __WINE_APPX_RECOVERY_H
#define __WINE_APPX_RECOVERY_H

#include <string.h>
#include <windef.h>
#include <appmodel.h>
#include <wine/server_protocol.h>

#define WINE_APPX_RECOVERY_VERSION      1
#define WINE_APPX_RECOVERY_BEFORE_KEY   0x01
#define WINE_APPX_RECOVERY_BEFORE_VALUE 0x02
#define WINE_APPX_RECOVERY_AFTER_VALUE  0x04

/* The exact record persisted at PREPARE travels back to the server for COMMIT
 * or RETIRE. The requested package edit is therefore bound to the prepared
 * bytes. Byte ranges follow this header in the order below, with no padding.
 * The name is UTF-16 without a terminator. The prior value is an opaque raw
 * registry value. The desired value, if present, is a binary package record. */
struct wine_appx_recovery_header
{
    UINT32 version, flags;
    UINT32 name_size;
    UINT32 before_type, before_size;
    UINT32 after_size;
    UINT32 plan_size;
};
C_ASSERT( sizeof(struct wine_appx_recovery_header) == 28 );

struct wine_appx_recovery_view
{
    struct wine_appx_recovery_header header;
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    const BYTE *before, *after, *plan;
};

static inline BOOL wine_appx_recovery_decode( const void *data, SIZE_T size, struct wine_appx_recovery_view *view )
{
    const UINT32 known_flags = WINE_APPX_RECOVERY_BEFORE_KEY | WINE_APPX_RECOVERY_BEFORE_VALUE |
                               WINE_APPX_RECOVERY_AFTER_VALUE;
    struct wine_appx_recovery_view decoded = {0};
    struct wine_appx_recovery_header *header = &decoded.header;
    const BYTE *p = data;
    unsigned int i, name_length;

    if (size < sizeof(*header) || size > APPX_RECOVERY_MAX_BYTES || !data) return FALSE;
    memcpy( header, p, sizeof(*header) );
    p += sizeof(*header);
    size -= sizeof(*header);

    if (header->version != WINE_APPX_RECOVERY_VERSION || (header->flags & ~known_flags)) return FALSE;
    if (header->flags & WINE_APPX_RECOVERY_BEFORE_VALUE)
    {
        if (!(header->flags & WINE_APPX_RECOVERY_BEFORE_KEY)) return FALSE;
    }
    else if (header->before_type || header->before_size) return FALSE;
    if (!!(header->flags & WINE_APPX_RECOVERY_AFTER_VALUE) != !!header->after_size) return FALSE;

    if (!header->name_size || header->name_size % sizeof(WCHAR) || header->name_size > size ||
        header->name_size > PACKAGE_FULL_NAME_MAX_LENGTH * sizeof(WCHAR)) return FALSE;
    name_length = header->name_size / sizeof(WCHAR);
    memcpy( decoded.name, p, header->name_size );
    for (i = 0; i < name_length; ++i) if (!decoded.name[i]) return FALSE;
    decoded.name[name_length] = 0;
    p += header->name_size;
    size -= header->name_size;

    if (header->before_size > size) return FALSE;
    decoded.before = p;
    p += header->before_size;
    size -= header->before_size;

    if (header->after_size > size) return FALSE;
    decoded.after = p;
    p += header->after_size;
    size -= header->after_size;

    if (header->plan_size != size) return FALSE;
    decoded.plan = p;
    *view = decoded;
    return TRUE;
}

#ifndef WINE_UNIX_LIB

#include <wine/appmodel.h>
#include <wine/server.h>

static inline LONG wine_appx_lock_catalog( HANDLE *mutex )
{
    HANDLE handle;
    DWORD wait;
    LONG status;

    *mutex = NULL;
    if (!(handle = CreateMutexW( NULL, FALSE, WINE_PACKAGE_DEPLOYMENT_MUTEX ))) return GetLastError();
    wait = WaitForSingleObject( handle, INFINITE );
    if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
    {
        *mutex = handle;
        return ERROR_SUCCESS;
    }
    status = wait == WAIT_FAILED ? GetLastError() : ERROR_GEN_FAILURE;
    CloseHandle( handle );
    return status;
}

static inline void wine_appx_unlock_catalog( HANDLE mutex )
{
    ReleaseMutex( mutex );
    CloseHandle( mutex );
}

/* Match the registry path to the effective user without creating a hive
 * or taking the predefined HKCU fallback. */
static inline LONG wine_appx_open_user( REGSAM access, HKEY *user )
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING path;
    HANDLE handle;
    NTSTATUS status;

    *user = NULL;
    if ((status = RtlFormatCurrentUserKeyPath( &path ))) return RtlNtStatusToDosError( status );
    InitializeObjectAttributes( &attr, &path, OBJ_CASE_INSENSITIVE, NULL, NULL );
    status = NtOpenKey( &handle, access, &attr );
    RtlFreeUnicodeString( &path );
    if (!status) *user = (HKEY)handle;
    return RtlNtStatusToDosError( status );
}

#define WINE_APPX_PUBLICATION_UNKNOWN (~0u)

struct wine_appx_registry_result
{
    unsigned int publication, state;
};

/* An IPC failure without the handler's cookie cannot establish whether a
 * mutation reached its publication point. Preserve the two result channels. */
static inline LONG wine_appx_registry_call( HKEY user, unsigned int operation, const void *record,
                                           SIZE_T size, struct wine_appx_registry_result *result )
{
    LONG error;

    result->publication = APPX_REGISTRY_UNPUBLISHED;
    result->state = 0;
    if (operation > APPX_REGISTRY_RETIRE || size > APPX_RECOVERY_MAX_BYTES ||
        (operation == APPX_REGISTRY_QUERY ? size != 0 : !record || !size)) return ERROR_INVALID_PARAMETER;

    result->publication = WINE_APPX_PUBLICATION_UNKNOWN;
    SERVER_START_REQ( package_registry_transaction )
    {
        NTSTATUS status;

        req->user = wine_server_obj_handle( user );
        req->operation = operation;
        if (size) wine_server_add_data( req, record, size );
        status = wine_server_call( req );
        error = RtlNtStatusToDosError( status );
        if (reply->cookie == APPX_REGISTRY_REPLY_COOKIE &&
            reply->publication <= APPX_REGISTRY_PUBLISHED_SYNCED &&
            !(reply->state & ~(APPX_REGISTRY_HAS_INTENT | APPX_REGISTRY_NEEDS_SYNC)))
        {
            result->publication = reply->publication;
            result->state = reply->state;
        }
        else if (!status) error = ERROR_RECOVERY_FAILURE;
    }
    SERVER_END_REQ;
    return error;
}

/* Hold the catalog mutex from the query through the final registry access.
 * WAIT_ABANDONED alone says nothing about an intent surviving a restart. */
static inline LONG wine_appx_check_catalog_recovery( HKEY user )
{
    struct wine_appx_registry_result result;
    LONG error;

    if ((error = wine_appx_registry_call( user, APPX_REGISTRY_QUERY, NULL, 0, &result ))) return error;
    if (result.publication != APPX_REGISTRY_UNPUBLISHED) return ERROR_RECOVERY_FAILURE;
    return result.state ? ERROR_RETRY : ERROR_SUCCESS;
}

static inline LONG wine_appx_open_catalog_key( HKEY user, HKEY *key )
{
    LONG error = wine_appx_check_catalog_recovery( user );

    if (error) return error;
    return RegOpenKeyExW( user, WINE_PACKAGE_REGISTRY_KEY, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, key );
}

static inline LONG wine_appx_open_catalog( HKEY *key )
{
    HKEY user;
    LONG error;

    if ((error = wine_appx_open_user( KEY_QUERY_VALUE, &user ))) return error;
    error = wine_appx_open_catalog_key( user, key );
    RegCloseKey( user );
    return error;
}

#endif /* WINE_UNIX_LIB */
#endif /* __WINE_APPX_RECOVERY_H */
