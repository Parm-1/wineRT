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
#include "winuser.h"
#include "winternl.h"
#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#include "wine/inputhost.h"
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
            ok( count > 1, "Got only %lu factory interfaces.\n", count );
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

struct test_host
{
    IInspectable host, provider;
    HANDLE sink;
    LONG ref;
    unsigned int object_calls, sink_calls;
};

static const struct input_host_vtbl host_vtbl;

static struct test_host *host_from_iface( IInspectable *iface )
{
    if (iface->lpVtbl == &host_vtbl.base)
        return CONTAINING_RECORD( iface, struct test_host, host );
    return CONTAINING_RECORD( iface, struct test_host, provider );
}

static HRESULT WINAPI host_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct test_host *host = host_from_iface( iface );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable )
            || IsEqualGUID( iid, &IID_input_host ))
        *out = &host->host;
    else if (IsEqualGUID( iid, &IID_input_sink_provider ))
        *out = &host->provider;
    else
        return E_NOINTERFACE;
    IInspectable_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI host_AddRef( IInspectable *iface )
{
    return InterlockedIncrement( &host_from_iface( iface )->ref );
}

static ULONG WINAPI host_Release( IInspectable *iface )
{
    return InterlockedDecrement( &host_from_iface( iface )->ref );
}

static HRESULT WINAPI host_GetObject( IInspectable *iface, IInspectable **out )
{
    host_from_iface( iface )->object_calls++;
    IInspectable_AddRef( iface );
    *out = iface;
    return S_OK;
}

static HRESULT WINAPI host_GetSink( IInspectable *iface, HANDLE *out )
{
    struct test_host *host = host_from_iface( iface );

    host->sink_calls++;
    *out = host->sink;
    return S_OK;
}

static const struct input_host_vtbl host_vtbl =
{
    {host_QueryInterface, host_AddRef, host_Release},
    {0},
    host_GetObject,
};

static const struct input_sink_provider_vtbl provider_vtbl =
{
    {host_QueryInterface, host_AddRef, host_Release},
    {0},
    host_GetSink,
};

static HRESULT get_factory( const WCHAR *name, REFIID iid, IInspectable **out )
{
    HSTRING id;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( name, wcslen( name ), &id ))) return hr;
    hr = RoGetActivationFactory( id, iid, (void **)out );
    WindowsDeleteString( id );
    return hr;
}

static IInspectable *get_object( IInspectable *factory, IInspectable *arg )
{
    const struct input_statics_vtbl *vtbl = (const struct input_statics_vtbl *)factory->lpVtbl;
    IInspectable *obj = NULL;
    HRESULT hr;

    hr = vtbl->GetForObject( factory, arg, &obj );
    ok( hr == S_OK && obj, "GetForObject returned %#lx, object %p.\n", hr, obj );
    return obj;
}

static void check_object( IInspectable *obj, REFIID iid, const WCHAR *expected )
{
    IInspectable *typed;
    HSTRING name = NULL;
    TrustLevel trust = -1;
    HRESULT hr;

    hr = IInspectable_QueryInterface( obj, iid, (void **)&typed );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        ok( typed == obj, "Got %p instead of %p.\n", typed, obj );
        IInspectable_Release( typed );
    }
    hr = IInspectable_GetRuntimeClassName( obj, &name );
    ok( hr == S_OK, "GetRuntimeClassName returned %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), expected ), "Got %s.\n", wine_dbgstr_hstring(name) );
    WindowsDeleteString( name );
    hr = IInspectable_GetTrustLevel( obj, &trust );
    ok( hr == S_OK && trust == BaseTrust, "GetTrustLevel returned %#lx, level %d.\n", hr, trust );
}

static void check_values( IInspectable *config, INT32 first, INT32 second )
{
    const struct input_configuration_vtbl *vtbl = (const struct input_configuration_vtbl *)config->lpVtbl;
    INT32 value[2] = {-1, 0x12345678};
    HRESULT hr;

    hr = vtbl->get_First( config, value );
    ok( hr == S_OK && value[0] == first, "get_First returned %#lx, value %d.\n", hr, value[0] );
    value[0] = -1;
    hr = vtbl->get_Second( config, value );
    ok( hr == S_OK && value[0] == second, "get_Second returned %#lx, value %d.\n", hr, value[0] );
    ok( value[1] == 0x12345678, "Unexpected write %#x.\n", value[1] );
}

static void test_configuration( IInspectable *factory, IInspectable *site )
{
    const struct input_configuration_vtbl *vtbl;
    IInspectable *config, *other;
    IClosable *closable;
    INT32 value = -1;
    HRESULT hr;

    if (!(config = get_object( factory, site ))) return;
    check_object( config, &IID_input_configuration, L"Windows.UI.Internal.Input.ActivationConfigurationInputObject" );
    check_values( config, 0, 0 );
    vtbl = (const struct input_configuration_vtbl *)config->lpVtbl;
    hr = vtbl->put_First( config, 2 );
    ok( hr == S_OK, "put_First returned %#lx.\n", hr );
    check_values( config, 2, 0 );
    hr = vtbl->put_Second( config, 3 );
    ok( hr == S_OK, "put_Second returned %#lx.\n", hr );
    if ((other = get_object( factory, site )))
    {
        ok( other == config, "Got another configuration %p, expected %p.\n", other, config );
        check_values( other, 2, 3 );
        IInspectable_Release( other );
    }
    IInspectable_Release( config );
    if (!(config = get_object( factory, site ))) return;
    check_values( config, 2, 3 );
    vtbl = (const struct input_configuration_vtbl *)config->lpVtbl;

    hr = IInspectable_QueryInterface( config, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "QueryInterface(IClosable) returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "Close returned %#lx.\n", hr );
        hr = vtbl->get_First( config, &value );
        ok( hr == RO_E_CLOSED && value == -1, "get_First returned %#lx, value %d.\n", hr, value );
        hr = vtbl->put_Second( config, 1 );
        ok( hr == RO_E_CLOSED, "put_Second returned %#lx.\n", hr );
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "Second Close returned %#lx.\n", hr );
        IClosable_Release( closable );
        if ((other = get_object( factory, site )))
        {
            ok( other != config, "Got the closed configuration.\n" );
            check_values( other, 0, 0 );
            IInspectable_Release( other );
        }
    }
    IInspectable_Release( config );
}

static void test_input_site(void)
{
    struct test_host host = {{&host_vtbl.base}, {&provider_vtbl.base}, NULL, 1}, second = host;
    struct
    {
        UINT64 size;
        struct { UINT type, reserved; UINT64 hwnd; BYTE padding[40]; } records[4];
    } desc = {0};
    NTSTATUS (WINAPI *create_sink)( const void *, HANDLE * );
    NTSTATUS (WINAPI *close_sink)( HANDLE );
    IInspectable *factory, *config_factory, *site, *other;
    HMODULE win32u;
    NTSTATUS status;
    HWND window;
    HRESULT hr;
    unsigned int i;

    hr = get_factory( L"Windows.UI.Internal.Input.InputSite", &IID_input_site_factory, &factory );
    if (broken(hr == REGDB_E_CLASSNOTREG || hr == E_NOINTERFACE))
    {
        win_skip( "Windows 11 input site factory unavailable.\n" );
        return;
    }
    ok( hr == S_OK, "Input site factory returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = get_factory( L"Windows.UI.Internal.Input.ActivationConfigurationInputObject",
                      &IID_input_configuration_factory, &config_factory );
    ok( hr == S_OK, "Configuration factory returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    window = CreateWindowW( L"static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL );
    ok( !!window, "CreateWindow failed, error %lu.\n", GetLastError() );
    if (!window) goto release;
    win32u = GetModuleHandleW( L"win32u.dll" );
    create_sink = (void *)GetProcAddress( win32u, "NtCreateCompositionInputSink" );
    close_sink = (void *)GetProcAddress( win32u, "NtCloseCompositionInputSink" );
    if (!create_sink || !close_sink)
    {
        win_skip( "Composition input sinks unavailable.\n" );
        goto destroy;
    }
    desc.size = sizeof(desc);
    for (i = 0; i < ARRAY_SIZE(desc.records); ++i)
    {
        desc.records[i].type = 2;
        desc.records[i].hwnd = (UINT_PTR)window;
    }
    status = create_sink( &desc, &host.sink );
    ok( !status, "Failed to create input sink, status %#lx.\n", status );
    if (status) goto destroy;

    if ((site = get_object( factory, &host.host )))
    {
        ok( host.object_calls == 1 && host.sink_calls == 1, "Got %u object and %u sink requests.\n",
            host.object_calls, host.sink_calls );
        ok( host.ref == 1, "Got %ld host references.\n", host.ref );
        check_object( site, &IID_input_site, L"Windows.UI.Internal.Input.InputSite" );
        test_configuration( config_factory, site );

        /* Identity follows the sink even when another host supplies it. */
        second.sink = host.sink;
        if ((other = get_object( factory, &second.host )))
        {
            ok( other == site, "Got another site %p, expected %p.\n", other, site );
            IInspectable_Release( other );
        }
        status = create_sink( &desc, &second.sink );
        ok( !status, "Failed to create second input sink, status %#lx.\n", status );
        if (!status)
        {
            if ((other = get_object( factory, &second.host )))
            {
                ok( other != site, "Got the same site for different sinks.\n" );
                test_configuration( config_factory, other );
                IInspectable_Release( other );
            }
            status = close_sink( second.sink );
            ok( !status, "Closing second input sink returned %#lx.\n", status );
        }
        ok( second.ref == 1, "Got %ld references on the second host.\n", second.ref );
        IInspectable_Release( site );
    }
    ok( host.ref == 1, "Got %ld host references.\n", host.ref );
    status = close_sink( host.sink );
    ok( !status, "Closing the host sink returned %#lx.\n", status );
destroy:
    DestroyWindow( window );
release:
    IInspectable_Release( config_factory );
done:
    IInspectable_Release( factory );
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
    test_input_site();
    RoUninitialize();
}
