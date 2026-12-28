/*
 * Private loose package file transaction
 *
 * Copyright (C) 2026 the Wine project authors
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
 */

#ifndef __WINE_APPX_LOOSE_H
#define __WINE_APPX_LOOSE_H

#include "wine/appmodel.h"
#include "wine/server_protocol.h"

#define APPX_LOOSE_REQUEST_TAG 0x514c4641u /* AFLQ */
#define APPX_LOOSE_VERSION 1u
#define APPX_LOOSE_REPLY_COOKIE 0x524c4641u /* AFLR */
#define APPX_LOOSE_AVAILABLE 0x10u
#define APPX_LOOSE_MAX_MEMBERS (WINE_PACKAGE_V4_MAX_APPLICATIONS + 1u)

enum appx_loose_operation
{
    APPX_LOOSE_QUERY, APPX_LOOSE_REGISTER, APPX_LOOSE_READ, APPX_LOOSE_REMOVE,
    APPX_LOOSE_PREFLIGHT, APPX_LOOSE_REMOVE_GENERATION,
};

/* Register: member handles, an unchanged ACL plan, and a V5 metadata image.
 * Remove: optional ACL plan, followed by the exact receipt from Read.
 * plan_size covers the header, handles, and plan, and must be aligned. */
struct appx_loose_request
{
    UINT32 tag, version, operation, data_size, member_count, reserved;
};
C_ASSERT( sizeof(struct appx_loose_request) == 24 );

enum appx_loose_route { APPX_LOOSE_APPLICATION, APPX_LOOSE_COM };

struct appx_loose_selector
{
    UINT32 route, application, member, reserved;
    GUID clsid;
};
C_ASSERT( sizeof(struct appx_loose_selector) == 32 );

struct appx_loose_members
{
    UINT32 selector_count, member_count;
    UINT32 paths[APPX_LOOSE_MAX_MEMBERS];
    struct appx_loose_selector selectors[APPX_LOOSE_MAX_MEMBERS];
};

/* Both sides use the upcase table from the invariant Wine NLS data. Keep
 * separate logical routes when Windows compares two member paths equal. */
static inline void appx_loose_collect_members( const struct wine_package_data *data,
                                               struct appx_loose_members *members,
                                               int (*compare)(const WCHAR *, const WCHAR *, data_size_t) )
{
    struct wine_package_extension com = {0};
    unsigned int i, j, offset;
    BOOL has_com = wine_package_get_com_extension( data, &com );
    const WCHAR *path, *existing;
    data_size_t length;

    members->member_count = 0;
    members->selector_count = data->application_count + has_com;
    for (i = 0; i < members->selector_count; ++i)
    {
        const BOOL is_com = i == data->application_count;
        struct appx_loose_selector selector = {.route = APPX_LOOSE_APPLICATION, .application = i};

        if (is_com)
            selector = (struct appx_loose_selector){APPX_LOOSE_COM, com.application_index, 0, 0, com.clsid};
        offset = is_com ? com.executable : data->applications[i].executable;
        path = wine_package_string( data, offset );
        length = wine_package_strlen( path ) * sizeof(WCHAR);
        for (j = 0; j < members->member_count; ++j)
        {
            existing = wine_package_string( data, members->paths[j] );
            if (wine_package_strlen( existing ) * sizeof(WCHAR) == length && !compare( path, existing, length ))
                break;
        }
        if (j == members->member_count) members->paths[members->member_count++] = offset;
        selector.member = j;
        members->selectors[i] = selector;
    }
}

#ifndef WINE_UNIX_LIB

#include "wine/appx_recovery.h"

struct wine_loose_package
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    UINT64 generation;
    struct wine_package_data *data;
};

/* Read access is independent of the checked mutation request. The reply
 * contains only identity and metadata, with one server generation. */
static inline LONG wine_appx_query_loose( HKEY user, unsigned int match, const WCHAR *name,
                                          struct wine_loose_package *package )
{
    SIZE_T length = name ? wine_package_strlen( name ) : 0, offset, size;
    data_size_t received, name_size, record_size;
    unsigned int attempt, i;
    BYTE *data = NULL, *next;
    UINT64 generation;
    LONG error = ERROR_RETRY;
    DWORD capacity = 0;

    *package = (struct wine_loose_package){0};
    if ((match == APPX_LOOSE_MATCH_FULL_NAME && length > PACKAGE_FULL_NAME_MAX_LENGTH) ||
        (match == APPX_LOOSE_MATCH_FAMILY && length > PACKAGE_FAMILY_NAME_MAX_LENGTH) ||
        (!length && match != APPX_LOOSE_MATCH_SNAPSHOT)) return ERROR_FILE_NOT_FOUND;
    for (attempt = 0; attempt < 3; ++attempt)
    {
        SERVER_START_REQ( query_loose_package )
        {
            req->user = wine_server_obj_handle( user );
            req->match = match;
            if (length) wine_server_add_data( req, name, length * sizeof(WCHAR) );
            if (capacity) wine_server_set_reply( req, data, capacity );
            error = RtlNtStatusToDosError( wine_server_call( req ) );
            received = wine_server_reply_size( reply );
            name_size = reply->name_size;
            record_size = reply->record_size;
            generation = reply->generation;
        }
        SERVER_END_REQ;
        if (error && error != ERROR_INSUFFICIENT_BUFFER) break;
        if (!generation || name_size < 2 * sizeof(WCHAR) || name_size > sizeof(package->name) ||
            name_size % sizeof(WCHAR) || record_size > WINE_PACKAGE_V5_MAX_SIZE ||
            record_size < offsetof(struct wine_package_data, applications))
        {
            error = ERROR_INVALID_DATA;
            break;
        }
        offset = wine_package_graph_align( name_size );
        size = offset + record_size;
        if (!error)
        {
            const struct wine_package_data *record = (const void *)(data + offset);
            const WCHAR *canonical = (const void *)data;

            if (received != size || received > capacity || canonical[name_size / sizeof(WCHAR) - 1] ||
                wine_package_strlen( canonical ) != name_size / sizeof(WCHAR) - 1 ||
                !wine_package_validate_record( record, record_size ) || record->format != WINE_PACKAGE_DATA_VERSION_5 ||
                !wine_package_value_identity( canonical, record ))
            {
                error = ERROR_INVALID_DATA;
                break;
            }
            for (i = name_size; i < offset; ++i)
                if (data[i]) break;
            if (i != offset)
            {
                error = ERROR_INVALID_DATA;
                break;
            }
            memcpy( package->name, canonical, name_size );
            memmove( data, record, record_size );
            package->data = (void *)data;
            package->generation = generation;
            return ERROR_SUCCESS;
        }
        if (size <= capacity)
        {
            error = ERROR_INVALID_DATA;
            break;
        }
        next = data ? HeapReAlloc( GetProcessHeap(), 0, data, size ) : HeapAlloc( GetProcessHeap(), 0, size );
        if (!next)
        {
            error = ERROR_OUTOFMEMORY;
            break;
        }
        data = next;
        capacity = size;
    }
    HeapFree( GetProcessHeap(), 0, data );
    return attempt == 3 ? ERROR_RETRY : error;
}

static inline LONG wine_appx_query_current_loose( unsigned int match, const WCHAR *name,
                                                  struct wine_loose_package *package )
{
    HKEY user;
    LONG error;

    *package = (struct wine_loose_package){0};
    if ((error = wine_appx_open_user( KEY_QUERY_VALUE, &user ))) return error;
    error = wine_appx_query_loose( user, match, name, package );
    RegCloseKey( user );
    return error;
}

static inline BOOL wine_appx_loose_unavailable( LONG error )
{
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_NOT_SUPPORTED;
}

#endif /* WINE_UNIX_LIB */

#endif /* __WINE_APPX_LOOSE_H */
