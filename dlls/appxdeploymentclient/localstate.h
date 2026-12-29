/* Wine package local state directories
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
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_PACKAGE_LOCALSTATE_H
#define __WINE_PACKAGE_LOCALSTATE_H

#include "windef.h"
#include "appmodel.h"

struct package_local_state
{
    WCHAR *path;
    HANDLE directories[5]; /* profile, Packages, family, LocalState or LocalCache, RoamingState */
    unsigned int created;
    BOOL leaf_pending;
};

HRESULT package_local_state_get_profile( HKEY user, WCHAR **path );
BOOL package_local_state_family( const PACKAGE_ID *id, WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1] );
HRESULT package_local_state_open( const WCHAR *profile, const WCHAR *family, HANDLE install,
                                  struct package_local_state *state );
HRESULT package_local_cache_open( const WCHAR *profile, const WCHAR *family, struct package_local_state *state );
HRESULT package_local_state_create_folders( struct package_local_state *state, HANDLE install );
void package_local_state_close( struct package_local_state *state, BOOL rollback );

#endif
