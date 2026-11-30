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

/* Both sides derive the order from the validated record. Keep separate
 * logical routes even when two selectors name the same literal path. */
static inline void appx_loose_collect_members( const struct wine_package_data *data,
                                               struct appx_loose_members *members )
{
    struct wine_package_extension com = {0};
    unsigned int i, j, offset;
    BOOL has_com = wine_package_get_com_extension( data, &com );
    const WCHAR *path, *existing;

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
        for (j = 0; j < members->member_count; ++j)
        {
            existing = wine_package_string( data, members->paths[j] );
            for (; *path && *path == *existing; ++path, ++existing) {}
            if (*path == *existing) break;
            path = wine_package_string( data, offset );
        }
        if (j == members->member_count) members->paths[members->member_count++] = offset;
        selector.member = j;
        members->selectors[i] = selector;
    }
}

#endif /* __WINE_APPX_LOOSE_H */
