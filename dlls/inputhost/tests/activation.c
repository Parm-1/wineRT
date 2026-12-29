/*
 * Tests for Windows.UI.Internal.Input activation
 *
 * Copyright 2026 Parm-1
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <stdarg.h>

#define COBJMACROS
#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#include "wine/test.h"

static void check_identity( IActivationFactory *factory, REFIID iid )
{
    IUnknown *iface, *identity, *expected;
    HRESULT hr;

    hr = IActivationFactory_QueryInterface( factory, iid, (void **)&iface );
    ok( hr == S_OK, "QueryInterface(%s) returned %#lx.\n", wine_dbgstr_guid(iid), hr );
    if (FAILED(hr)) return;

    hr = IActivationFactory_QueryInterface( factory, &IID_IUnknown, (void **)&expected );
    ok( hr == S_OK, "QueryInterface(IUnknown) returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IUnknown_QueryInterface( iface, &IID_IUnknown, (void **)&identity );
        ok( hr == S_OK, "QueryInterface(IUnknown) returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            ok( identity == expected, "Got identity %p, expected %p.\n", identity, expected );
            IUnknown_Release( identity );
        }
        IUnknown_Release( expected );
    }
    IUnknown_Release( iface );
}

static void test_factory( const WCHAR *class_name )
{
    IActivationFactory *factory;
    IInspectable *instance = NULL;
    HSTRING classid, name = NULL;
    TrustLevel trust = -1;
    ULONG count = 0, i;
    IID *iids = NULL;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &classid );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = RoGetActivationFactory( classid, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( classid );
    if (broken(hr == REGDB_E_CLASSNOTREG))
    {
        win_skip( "Class not registered.\n" );
        return;
    }
    ok( hr == S_OK, "RoGetActivationFactory returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    check_identity( factory, &IID_IInspectable );
    check_identity( factory, &IID_IAgileObject );

    hr = IActivationFactory_GetRuntimeClassName( factory, &name );
    ok( hr == E_ILLEGAL_METHOD_CALL, "GetRuntimeClassName returned %#lx.\n", hr );
    ok( !name, "Got name %p.\n", name );
    WindowsDeleteString( name );

    hr = IActivationFactory_GetTrustLevel( factory, &trust );
    ok( hr == S_OK, "GetTrustLevel returned %#lx.\n", hr );
    ok( trust == BaseTrust, "Got trust level %d.\n", trust );

    hr = IActivationFactory_GetIids( factory, &count, &iids );
    ok( hr == S_OK, "GetIids returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        ok( count && iids, "Got %lu interfaces, iids %p.\n", count, iids );
        if (count && iids)
        {
            ok( IsEqualGUID( &iids[0], &IID_IActivationFactory ), "First IID %s.\n", wine_dbgstr_guid(&iids[0]) );
            /* Windows also exposes class-specific factory interfaces. */
            todo_wine ok( count > 1, "Got only %lu factory interfaces.\n", count );
            for (i = 0; i < count; ++i) check_identity( factory, &iids[i] );
        }
        CoTaskMemFree( iids );
    }

    hr = IActivationFactory_ActivateInstance( factory, &instance );
    ok( hr == E_NOTIMPL, "ActivateInstance returned %#lx.\n", hr );
    ok( !instance, "Got instance %p.\n", instance );
    if (instance) IInspectable_Release( instance );
    IActivationFactory_Release( factory );
}

START_TEST(activation)
{
    static const WCHAR *const classes[] =
    {
        L"Windows.UI.Internal.Input.ActivationConfigurationInputObject",
        L"Windows.UI.Internal.Input.InputSite",
    };
    unsigned int i;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    for (i = 0; i < ARRAY_SIZE(classes); ++i)
    {
        winetest_push_context( "%s", wine_dbgstr_w(classes[i]) );
        test_factory( classes[i] );
        winetest_pop_context();
    }
    RoUninitialize();
}
