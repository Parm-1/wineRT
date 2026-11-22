/*
 * Web Authentication API tests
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

#include "wine/test.h"

typedef HRESULT (WINAPI *get_assertion_fn)( HWND, LPCWSTR, const void *,
        const void *, void ** );
typedef void (WINAPI *free_assertion_fn)( void * );

START_TEST( webauthn )
{
    void *assertion = (void *)(UINT_PTR)0xdeadbeef;
    get_assertion_fn get_assertion;
    free_assertion_fn free_assertion;
    HMODULE module;
    HRESULT hr;

    module = LoadLibraryA( "webauthn.dll" );
    ok( !!module, "LoadLibraryA failed, error %lu.\n", GetLastError() );
    if (!module) return;

    get_assertion = (get_assertion_fn)GetProcAddress( module,
            "WebAuthNAuthenticatorGetAssertion" );
    free_assertion = (free_assertion_fn)GetProcAddress( module,
            "WebAuthNFreeAssertion" );
    ok( !!get_assertion, "GetAssertion export is missing, error %lu.\n",
            GetLastError() );
    ok( !!free_assertion, "FreeAssertion export is missing, error %lu.\n",
            GetLastError() );
    if (!get_assertion || !free_assertion)
    {
        FreeLibrary( module );
        return;
    }

    hr = get_assertion( NULL, NULL, NULL, NULL, &assertion );
    ok( hr == NTE_INVALID_PARAMETER, "got hr %#lx.\n", hr );
    ok( !assertion, "got assertion %p.\n", assertion );

    assertion = (void *)(UINT_PTR)0xdeadbeef;
    hr = get_assertion( NULL, L"example.com", (void *)(UINT_PTR)1, NULL, &assertion );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    ok( !assertion, "got assertion %p.\n", assertion );

    hr = get_assertion( NULL, L"example.com", (void *)(UINT_PTR)1, NULL, NULL );
    ok( hr == NTE_INVALID_PARAMETER, "got hr %#lx.\n", hr );

    free_assertion( NULL );

    FreeLibrary( module );
}
