/*
 * Web Authentication API implementation
 *
 * Copyright 2026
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL( webauthn );

HRESULT WINAPI WebAuthNAuthenticatorGetAssertion( HWND hwnd, LPCWSTR rp_id,
        const void *client_data, const void *options, void **assertion )
{
    TRACE( "hwnd %p, rp_id %s, client_data %p, options %p, assertion %p.\n",
            hwnd, debugstr_w( rp_id ), client_data, options, assertion );

    if (assertion) *assertion = NULL;
    if (!rp_id || !client_data || !assertion) return NTE_INVALID_PARAMETER;

    FIXME( "WebAuthN assertion operations are not implemented.\n" );
    return E_NOTIMPL;
}

void WINAPI WebAuthNFreeAssertion( void *assertion )
{
    if (assertion)
        FIXME( "assertion %p was not allocated by this implementation.\n", assertion );
    else
        TRACE( "null assertion.\n" );
}
