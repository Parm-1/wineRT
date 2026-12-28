/* Windows.Web.Http activation tests
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#define COBJMACROS
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Web_Http_Headers
#define WIDL_using_Windows_Web_Http_Filters
#include "windows.web.http.h"
#include "wine/test.h"

static void test_activation( const WCHAR *class_name, REFIID iid )
{
    IInspectable *first, *second, *instance;
    IActivationFactory *factory;
    HSTRING name, actual;
    IUnknown *iface;
    HRESULT hr;

    winetest_push_context( "%s", wine_dbgstr_w(class_name) );
    hr = WindowsCreateString( class_name, wcslen(class_name), &name );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    hr = RoGetActivationFactory( name, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "RoGetActivationFactory returned %#lx.\n", hr );
    if (FAILED(hr)) goto activate;

    hr = IActivationFactory_ActivateInstance( factory, &first );
    ok( hr == S_OK, "ActivateInstance returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IInspectable_QueryInterface( first, iid, (void **)&iface );
        ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) IUnknown_Release( iface );

        hr = IInspectable_GetRuntimeClassName( first, &actual );
        ok( hr == S_OK, "GetRuntimeClassName returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            ok( !wcscmp( WindowsGetStringRawBuffer( actual, NULL ), class_name ),
                "Unexpected class %s.\n", wine_dbgstr_w(WindowsGetStringRawBuffer( actual, NULL )) );
            WindowsDeleteString( actual );
        }

        hr = IActivationFactory_ActivateInstance( factory, &second );
        ok( hr == S_OK, "Second activation returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            ok( first != second, "Returned the same instance twice.\n" );
            IInspectable_Release( second );
        }
        IInspectable_Release( first );
    }
    IActivationFactory_Release( factory );

activate:
    instance = NULL;
    hr = RoActivateInstance( name, &instance );
    ok( hr == S_OK, "RoActivateInstance returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        ok( !!instance, "RoActivateInstance returned no instance.\n" );
        if (instance) IInspectable_Release( instance );
    }
    WindowsDeleteString( name );

done:
    winetest_pop_context();
}

START_TEST(http)
{
    HRESULT hr = RoInitialize( RO_INIT_MULTITHREADED );

    ok( hr == S_OK, "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    test_activation( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter, &IID_IHttpBaseProtocolFilter );
    test_activation( RuntimeClass_Windows_Web_Http_Headers_HttpContentHeaderCollection, &IID_IHttpContentHeaderCollection );
    RoUninitialize();
}
