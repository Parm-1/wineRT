/*
 * Windows.Security.DataProtection tests
 *
 * Copyright 2026 W4AM contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#include <stdarg.h>

#include "initguid.h"
#include "objbase.h"
#include "roapi.h"
#include "winstring.h"

#define WIDL_using_Windows_Security_DataProtection
#include "windows.security.dataprotection.h"

#include "wine/test.h"

static void test_user_data_protection_manager(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_Security_DataProtection_UserDataProtectionManager;
    IUserDataProtectionManagerStatics *statics;
    IUserDataProtectionManager *manager;
    IUnknown *agile;
    HSTRING name, runtime_name = NULL;
    TrustLevel trust_level = -1;
    ULONG count = 0;
    IID *iids = NULL;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = RoGetActivationFactory( name, &IID_IUserDataProtectionManagerStatics, (void **)&statics );
    WindowsDeleteString( name );
    if (broken(hr == REGDB_E_CLASSNOTREG))
    {
        win_skip( "UserDataProtectionManager is unavailable.\n" );
        return;
    }
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IUserDataProtectionManagerStatics_QueryInterface( statics, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IUnknown_Release( agile );

    hr = IUserDataProtectionManagerStatics_GetIids( statics, &count, &iids );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( count == 2, "got %lu interfaces.\n", count );
    ok( !!iids, "got no interface array.\n" );
    if (iids && count == 2)
    {
        ok( IsEqualGUID( &iids[0], &IID_IActivationFactory ), "got interface %s.\n", wine_dbgstr_guid( &iids[0] ) );
        ok( IsEqualGUID( &iids[1], &IID_IUserDataProtectionManagerStatics ),
            "got interface %s.\n", wine_dbgstr_guid( &iids[1] ) );
    }
    CoTaskMemFree( iids );

    hr = IUserDataProtectionManagerStatics_GetTrustLevel( statics, &trust_level );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( trust_level == BaseTrust, "got trust level %d.\n", trust_level );

    hr = IUserDataProtectionManagerStatics_GetRuntimeClassName( statics, &runtime_name );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    WindowsDeleteString( runtime_name );

    manager = (void *)0xdeadbeef;
    hr = IUserDataProtectionManagerStatics_TryGetDefault( statics, &manager );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( manager != (void *)0xdeadbeef, "output was not written.\n" );
    if (winetest_platform_is_wine) ok( !manager, "got manager %p.\n", manager );
    if (SUCCEEDED(hr) && manager && manager != (void *)0xdeadbeef) IUnknown_Release( (IUnknown *)manager );

    manager = (void *)0xdeadbeef;
    hr = IUserDataProtectionManagerStatics_TryGetForUser( statics, NULL, &manager );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( !manager, "got manager %p.\n", manager );

    IUserDataProtectionManagerStatics_Release( statics );
}

START_TEST(dataprotection)
{
    HRESULT hr = RoInitialize( RO_INIT_MULTITHREADED );

    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    test_user_data_protection_manager();
    RoUninitialize();
}
