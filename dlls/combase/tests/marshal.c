/*
 * Standard marshaling for Windows Runtime interfaces
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#define WIDL_using_Windows_Foundation
#include "objbase.h"
#include "roapi.h"
#include "initguid.h"
#include "windows.foundation.h"
#include "wine/test.h"

static void test_proxy( REFIID iid )
{
    IPSFactoryBuffer *factory;
    IRpcProxyBuffer *proxy;
    IUnknown *iface;
    CLSID clsid;
    HRESULT hr;

    hr = CoGetPSClsid( iid, &clsid );
    ok( hr == S_OK, "CoGetPSClsid returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = CoGetClassObject( &clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer, (void **)&factory );
    ok( hr == S_OK, "CoGetClassObject returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IPSFactoryBuffer_CreateProxy( factory, NULL, iid, &proxy, (void **)&iface );
    ok( hr == S_OK, "CreateProxy returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        IUnknown_Release( iface );
        IRpcProxyBuffer_Release( proxy );
    }
    IPSFactoryBuffer_Release( factory );
}

START_TEST(marshal)
{
    static const IID * const iids[] =
    {
        &IID_IInspectable,
        &IID_IAsyncInfo,
        &IID_IAsyncOperation_HSTRING,
        &IID_IAsyncOperationCompletedHandler_HSTRING,
    };
    unsigned int i;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    for (i = 0; i < ARRAY_SIZE(iids); ++i)
    {
        winetest_push_context( "%s", wine_dbgstr_guid( iids[i] ) );
        test_proxy( iids[i] );
        winetest_pop_context();
    }
    RoUninitialize();
}
