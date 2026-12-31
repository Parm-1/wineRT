/* Windows.Web.Http activation and response tests
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#define COBJMACROS
#include <stdarg.h>
#include "winsock2.h"
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Headers
#define WIDL_using_Windows_Web_Http_Filters
#include "windows.web.http.h"
#include "initguid.h"
#include "robuffer.h"
#include "weakreference.h"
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

static HSTRING make_string( const WCHAR *str )
{
    HSTRING value = NULL;
    HRESULT hr;

    if (!str) return NULL;
    hr = WindowsCreateString( str, wcslen(str), &value );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    return value;
}

static void check_cookie_string( IHttpCookie *cookie, const WCHAR *expected )
{
    IStringable *stringable;
    HSTRING text = NULL;
    HRESULT hr;

    hr = IHttpCookie_QueryInterface( cookie, &IID_IStringable, (void **)&stringable );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IStringable_ToString( stringable, &text );
    ok( hr == S_OK, "ToString returned %#lx.\n", hr );
    ok( WindowsGetStringLen( text ) == wcslen(expected) &&
        !wcscmp( WindowsGetStringRawBuffer( text, NULL ), expected ),
        "Got %s, expected %s.\n", wine_dbgstr_w(WindowsGetStringRawBuffer( text, NULL )), wine_dbgstr_w(expected) );
    WindowsDeleteString( text );
    IStringable_Release( stringable );
}

static void test_cookie_expiration( IHttpCookie *cookie )
{
    DateTime date = {132537600001234567LL};
    IReference_DateTime *expires, *actual = NULL;
    IPropertyValueStatics *factory;
    IInspectable *property;
    HSTRING name;
    HRESULT hr;

    name = make_string( RuntimeClass_Windows_Foundation_PropertyValue );
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&factory );
    WindowsDeleteString( name );
    ok( hr == S_OK, "RoGetActivationFactory returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IPropertyValueStatics_CreateDateTime( factory, date, &property );
    IPropertyValueStatics_Release( factory );
    ok( hr == S_OK, "CreateDateTime returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IInspectable_QueryInterface( property, &IID_IReference_DateTime, (void **)&expires );
    IInspectable_Release( property );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IHttpCookie_put_Expires( cookie, expires );
    ok( hr == S_OK, "put_Expires returned %#lx.\n", hr );
    hr = IHttpCookie_get_Expires( cookie, &actual );
    ok( hr == S_OK && actual == expires, "get_Expires returned %#lx, %p, expected %p.\n", hr, actual, expires );
    if (actual) IReference_DateTime_Release( actual );
    IReference_DateTime_Release( expires );
    check_cookie_string( cookie, L"Test=sample; Path=/path; Domain=Example.invalid; Secure; HttpOnly; "
                                 L"Expires=Wed, 30 Dec 2020 00:00:00 GMT" );
    hr = IHttpCookie_put_Expires( cookie, NULL );
    ok( hr == S_OK, "put_Expires returned %#lx.\n", hr );
    check_cookie_string( cookie, L"Test=sample; Path=/path; Domain=Example.invalid; Secure; HttpOnly" );
}

static void test_cookie_properties( IHttpCookie *cookie )
{
    IReference_DateTime *expires = NULL;
    boolean flag = TRUE;
    HSTRING value;
    HRESULT hr;

    hr = IHttpCookie_get_Name( cookie, &value );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( value, NULL ), L"Test" ),
        "Unexpected Name, hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) WindowsDeleteString( value );
    hr = IHttpCookie_get_Domain( cookie, &value );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( value, NULL ), L"Example.invalid" ),
        "Unexpected Domain, hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) WindowsDeleteString( value );
    hr = IHttpCookie_get_Path( cookie, &value );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( value, NULL ), L"/path" ),
        "Unexpected Path, hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) WindowsDeleteString( value );
    hr = IHttpCookie_get_Expires( cookie, &expires );
    ok( hr == S_OK && !expires, "get_Expires returned %#lx, %p.\n", hr, expires );
    if (expires) IReference_DateTime_Release( expires );
    hr = IHttpCookie_get_HttpOnly( cookie, &flag );
    ok( hr == S_OK && !flag, "get_HttpOnly returned %#lx, %u.\n", hr, flag );
    flag = TRUE;
    hr = IHttpCookie_get_Secure( cookie, &flag );
    ok( hr == S_OK && !flag, "get_Secure returned %#lx, %u.\n", hr, flag );
    value = make_string( L"sample" );
    hr = IHttpCookie_put_Value( cookie, value );
    WindowsDeleteString( value );
    ok( hr == S_OK, "put_Value returned %#lx.\n", hr );
    hr = IHttpCookie_put_HttpOnly( cookie, TRUE );
    ok( hr == S_OK, "put_HttpOnly returned %#lx.\n", hr );
    check_cookie_string( cookie, L"Test=sample; Path=/path; Domain=Example.invalid; HttpOnly" );
    hr = IHttpCookie_put_Secure( cookie, TRUE );
    ok( hr == S_OK, "put_Secure returned %#lx.\n", hr );
    hr = IHttpCookie_get_HttpOnly( cookie, &flag );
    ok( hr == S_OK && flag, "get_HttpOnly returned %#lx, %u.\n", hr, flag );
    flag = FALSE;
    hr = IHttpCookie_get_Secure( cookie, &flag );
    ok( hr == S_OK && flag, "get_Secure returned %#lx, %u.\n", hr, flag );
    hr = IHttpCookie_get_Value( cookie, &value );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( value, NULL ), L"sample" ),
        "Unexpected Value, hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) WindowsDeleteString( value );
    test_cookie_expiration( cookie );
    hr = IHttpCookie_put_Value( cookie, NULL );
    ok( hr == S_OK, "put_Value returned %#lx.\n", hr );
    hr = IHttpCookie_get_Value( cookie, &value );
    ok( hr == S_OK && !value, "get_Value returned %#lx, %p.\n", hr, value );
    if (SUCCEEDED(hr)) WindowsDeleteString( value );
}

static void test_cookie(void)
{
    static const struct
    {
        const WCHAR *name, *domain, *path, *text;
    } cases[] =
    {
        { L"Test", L"Example.invalid", L"/path", L"Test=; Path=/path; Domain=Example.invalid" },
        { L"x", L".example.invalid", L"/", L"x=; Path=/; Domain=.example.invalid" },
        { L"x", L"example.invalid", NULL, L"x=; Domain=example.invalid" },
        { L"x", L"example.invalid", L"/a b", L"x=; Path=/a b; Domain=example.invalid" },
        { NULL, L"example.invalid", L"/" },
        { L"bad name", L"example.invalid", L"/" },
        { L"bad;name", L"example.invalid", L"/" },
        { L"x=y", L"example.invalid", L"/" },
        { L"x", NULL, L"/" },
        { L"x", L"example.invalid", L"relative" },
        { L"x", L"example.invalid", L"/a;b" },
    };
    IHttpCookieFactory *factory;
    HSTRING name, domain, path;
    IHttpCookie *cookie;
    unsigned int i;
    HRESULT hr;

    name = make_string( RuntimeClass_Windows_Web_Http_HttpCookie );
    hr = RoGetActivationFactory( name, &IID_IHttpCookieFactory, (void **)&factory );
    WindowsDeleteString( name );
    ok( hr == S_OK, "HttpCookie factory returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    for (i = 0; i < ARRAY_SIZE(cases); i++)
    {
        winetest_push_context( "cookie %u", i );
        name = make_string( cases[i].name );
        domain = make_string( cases[i].domain );
        path = make_string( cases[i].path );
        cookie = NULL;
        hr = IHttpCookieFactory_Create( factory, name, domain, path, &cookie );
        WindowsDeleteString( name );
        WindowsDeleteString( domain );
        WindowsDeleteString( path );
        if (cases[i].text)
        {
            ok( hr == S_OK && cookie, "Create returned %#lx, %p.\n", hr, cookie );
            if (cookie)
            {
                check_cookie_string( cookie, cases[i].text );
                if (!i) test_cookie_properties( cookie );
            }
        }
        else ok( hr == E_INVALIDARG && !cookie, "Create returned %#lx, %p.\n", hr, cookie );
        if (cookie) IHttpCookie_Release( cookie );
        winetest_pop_context();
    }
    IHttpCookieFactory_Release( factory );
}

static HRESULT activate( const WCHAR *name, REFIID iid, void **out )
{
    IInspectable *instance;
    HSTRING str;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( name, wcslen(name), &str ))) return hr;
    hr = RoActivateInstance( str, &instance );
    WindowsDeleteString( str );
    if (SUCCEEDED(hr))
    {
        hr = IInspectable_QueryInterface( instance, iid, out );
        IInspectable_Release( instance );
    }
    return hr;
}

static HRESULT create_uri( const WCHAR *url, IUriRuntimeClass **uri )
{
    static const WCHAR name[] = L"Windows.Foundation.Uri";
    IUriRuntimeClassFactory *factory;
    HSTRING str;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( name, ARRAY_SIZE(name) - 1, &str ))) return hr;
    hr = RoGetActivationFactory( str, &IID_IUriRuntimeClassFactory, (void **)&factory );
    WindowsDeleteString( str );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = WindowsCreateString( url, wcslen(url), &str )))
    {
        hr = IUriRuntimeClassFactory_CreateUri( factory, str, uri );
        WindowsDeleteString( str );
    }
    IUriRuntimeClassFactory_Release( factory );
    return hr;
}

static void test_cookie_iterator( IVectorView_HttpCookie *view, IHttpCookie *item )
{
    IIterable_HttpCookie *iterable;
    IIterator_HttpCookie *iter;
    IHttpCookie *current;
    UINT32 index, count;
    boolean found;
    HRESULT hr;

    hr = IVectorView_HttpCookie_IndexOf( view, item, &index, &found );
    ok( hr == S_OK && found && !index, "IndexOf returned %#lx, %u, %u.\n", hr, found, index );
    hr = IVectorView_HttpCookie_GetMany( view, 1, 1, &current, &count );
    ok( hr == S_OK && !count, "GetMany returned %#lx, %u.\n", hr, count );
    hr = IVectorView_HttpCookie_GetMany( view, 2, 1, &current, &count );
    ok( hr == E_BOUNDS && !count, "GetMany returned %#lx, %u.\n", hr, count );

    hr = IVectorView_HttpCookie_QueryInterface( view, &IID_IIterable_HttpCookie, (void **)&iterable );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IIterable_HttpCookie_First( iterable, &iter );
    IIterable_HttpCookie_Release( iterable );
    ok( hr == S_OK, "First returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IIterator_HttpCookie_get_Current( iter, &current );
    ok( hr == S_OK && current == item, "Current returned %#lx, %p.\n", hr, current );
    if (SUCCEEDED(hr)) IHttpCookie_Release( current );
    hr = IIterator_HttpCookie_MoveNext( iter, &found );
    ok( hr == S_OK && !found, "MoveNext returned %#lx, %u.\n", hr, found );
    hr = IIterator_HttpCookie_MoveNext( iter, &found );
    ok( hr == E_BOUNDS && !found, "MoveNext returned %#lx, %u.\n", hr, found );
    hr = IIterator_HttpCookie_get_Current( iter, &current );
    ok( hr == E_BOUNDS, "Current returned %#lx.\n", hr );
    IIterator_HttpCookie_Release( iter );
}

static void check_cookie_count( IHttpCookieManager *manager, const WCHAR *url, UINT32 expected )
{
    IVectorView_HttpCookie *view;
    IUriRuntimeClass *uri;
    UINT32 size;
    HRESULT hr;

    hr = create_uri( url, &uri );
    ok( hr == S_OK, "CreateUri returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IHttpCookieManager_GetCookies( manager, uri, &view );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK, "GetCookies returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IVectorView_HttpCookie_get_Size( view, &size );
    ok( hr == S_OK && size == expected, "Size for %s returned %#lx, %u.\n", wine_dbgstr_w(url), hr, size );
    IVectorView_HttpCookie_Release( view );
}

static void test_cookie_collection( IHttpCookieManager *manager )
{
    IVectorView_HttpCookie *view = NULL, *empty = NULL;
    IHttpCookie *cookie = NULL, *item = NULL;
    HSTRING name, domain, path, value;
    IHttpCookieFactory *factory;
    IUriRuntimeClass *uri;
    boolean replaced;
    UINT32 size;
    HRESULT hr;

    hr = IHttpCookieManager_GetCookies( manager, NULL, &view );
    ok( hr == E_POINTER && !view, "GetCookies returned %#lx, %p.\n", hr, view );

    hr = create_uri( L"https://palette.example.invalid/art/one", &uri );
    ok( hr == S_OK, "CreateUri returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IHttpCookieManager_GetCookies( manager, uri, &empty );
    ok( hr == S_OK && empty, "GetCookies returned %#lx, %p.\n", hr, empty );
    if (!empty) goto done;
    hr = IVectorView_HttpCookie_get_Size( empty, &size );
    ok( hr == S_OK, "Size returned %#lx.\n", hr );
    if (FAILED(hr) || size)
    {
        skip( "Fixture domain is already in use.\n" );
        goto done;
    }
    hr = IVectorView_HttpCookie_GetAt( empty, 0, &item );
    ok( hr == E_BOUNDS, "GetAt returned %#lx.\n", hr );

    name = make_string( RuntimeClass_Windows_Web_Http_HttpCookie );
    hr = RoGetActivationFactory( name, &IID_IHttpCookieFactory, (void **)&factory );
    WindowsDeleteString( name );
    ok( hr == S_OK, "RoGetActivationFactory returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    name = make_string( L"palette" );
    domain = make_string( L"palette.example.invalid" );
    path = make_string( L"/art" );
    hr = IHttpCookieFactory_Create( factory, name, domain, path, &cookie );
    WindowsDeleteString( path );
    WindowsDeleteString( domain );
    WindowsDeleteString( name );
    IHttpCookieFactory_Release( factory );
    ok( hr == S_OK, "Create returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    value = make_string( L"blue" );
    hr = IHttpCookie_put_Value( cookie, value );
    WindowsDeleteString( value );
    ok( hr == S_OK, "put_Value returned %#lx.\n", hr );
    replaced = TRUE;
    hr = IHttpCookieManager_SetCookie( manager, cookie, &replaced );
    ok( hr == S_OK && !replaced, "SetCookie returned %#lx, %u.\n", hr, replaced );
    if (FAILED(hr)) goto done;
    value = make_string( L"red" );
    hr = IHttpCookie_put_Value( cookie, value );
    WindowsDeleteString( value );
    ok( hr == S_OK, "put_Value returned %#lx.\n", hr );
    hr = IVectorView_HttpCookie_get_Size( empty, &size );
    ok( hr == S_OK && !size, "Size returned %#lx, %u.\n", hr, size );
    hr = IHttpCookieManager_GetCookies( manager, uri, &view );
    ok( hr == S_OK && view, "GetCookies returned %#lx, %p.\n", hr, view );
    check_cookie_count( manager, L"https://palette.example.invalid/art", 0 );
    check_cookie_count( manager, L"https://palette.example.invalid/artist/leaf", 1 );
    check_cookie_count( manager, L"https://sub.palette.example.invalid/art/leaf", 1 );
    check_cookie_count( manager, L"https://notpalette.example.invalid/art/leaf", 0 );
    hr = IHttpCookie_put_Secure( cookie, TRUE );
    ok( hr == S_OK, "put_Secure returned %#lx.\n", hr );
    hr = IHttpCookieManager_SetCookieWithThirdParty( manager, cookie, FALSE, &replaced );
    ok( hr == S_OK && replaced, "SetCookieWithThirdParty returned %#lx, %u.\n", hr, replaced );
    check_cookie_count( manager, L"http://palette.example.invalid/art/one", 0 );
    check_cookie_count( manager, L"https://palette.example.invalid/art/one", 1 );
    hr = IHttpCookieManager_DeleteCookie( manager, cookie );
    ok( hr == S_OK, "DeleteCookie returned %#lx.\n", hr );
    hr = IHttpCookieManager_DeleteCookie( manager, cookie );
    ok( hr == S_OK, "DeleteCookie returned %#lx.\n", hr );
    check_cookie_count( manager, L"https://palette.example.invalid/art/one", 0 );
    if (!view) goto done;

    hr = IVectorView_HttpCookie_get_Size( view, &size );
    ok( hr == S_OK && size == 1, "Size returned %#lx, %u.\n", hr, size );
    hr = IVectorView_HttpCookie_GetAt( view, 0, &item );
    ok( hr == S_OK && item && item != cookie, "GetAt returned %#lx, %p.\n", hr, item );
    if (SUCCEEDED(hr) && item)
    {
        test_cookie_iterator( view, item );
        hr = IHttpCookie_get_Value( item, &value );
        ok( hr == S_OK, "Value returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            ok( !wcscmp( WindowsGetStringRawBuffer( value, NULL ), L"blue" ), "Unexpected value.\n" );
            WindowsDeleteString( value );
        }
        IHttpCookie_Release( item );
    }

done:
    if (cookie) IHttpCookie_Release( cookie );
    if (view) IVectorView_HttpCookie_Release( view );
    if (empty) IVectorView_HttpCookie_Release( empty );
    IUriRuntimeClass_Release( uri );
}

static void test_cookie_manager( void )
{
    IHttpCookieManager *manager = NULL, *other = NULL;
    IHttpBaseProtocolFilter *filter;
    IInspectable *instance;
    IClosable *closable;
    boolean replaced;
    HSTRING name;
    HRESULT hr;

    name = make_string( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
    hr = RoActivateInstance( name, &instance );
    WindowsDeleteString( name );
    ok( hr == S_OK, "RoActivateInstance returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter, (void **)&filter );
    IInspectable_Release( instance );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IHttpBaseProtocolFilter_get_CookieManager( filter, &manager );
    ok( hr == S_OK && manager, "CookieManager returned %#lx, %p.\n", hr, manager );
    if (!manager) goto done;
    hr = IHttpBaseProtocolFilter_get_CookieManager( filter, &other );
    ok( hr == S_OK && manager == other, "CookieManager returned %#lx, %p.\n", hr, other );
    if (other) IHttpCookieManager_Release( other );

    replaced = TRUE;
    hr = IHttpCookieManager_SetCookie( manager, NULL, &replaced );
    ok( hr == E_POINTER && !replaced, "SetCookie returned %#lx, %u.\n", hr, replaced );
    replaced = TRUE;
    hr = IHttpCookieManager_SetCookieWithThirdParty( manager, NULL, TRUE, &replaced );
    ok( hr == E_POINTER && !replaced, "SetCookieWithThirdParty returned %#lx, %u.\n", hr, replaced );
    hr = IHttpCookieManager_DeleteCookie( manager, NULL );
    ok( hr == E_INVALIDARG, "DeleteCookie returned %#lx.\n", hr );

    hr = IHttpBaseProtocolFilter_QueryInterface( filter, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "Close returned %#lx.\n", hr );
        IClosable_Release( closable );
        other = (void *)0xdeadbeef;
        hr = IHttpBaseProtocolFilter_get_CookieManager( filter, &other );
        ok( hr == RO_E_CLOSED && !other, "CookieManager returned %#lx, %p.\n", hr, other );
    }
    test_cookie_collection( manager );
    IHttpCookieManager_Release( manager );
done:
    IHttpBaseProtocolFilter_Release( filter );
}

static HRESULT set_request_uri( IHttpRequestMessage *request, unsigned short port )
{
    IUriRuntimeClass *uri;
    WCHAR url[80];
    HRESULT hr;

    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%u/body", port );
    if (FAILED(hr = create_uri( url, &uri ))) return hr;
    hr = IHttpRequestMessage_put_RequestUri( request, uri );
    IUriRuntimeClass_Release( uri );
    return hr;
}

static BOOL check_status( void *operation, AsyncStatus expected )
{
    ULONGLONG end = GetTickCount64() + 5000;
    AsyncStatus status = Started;
    IAsyncInfo *info;
    HRESULT hr;

    hr = IUnknown_QueryInterface( (IUnknown *)operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "IAsyncInfo returned %#lx.\n", hr );
    if (FAILED(hr)) return FALSE;
    for (;;)
    {
        hr = IAsyncInfo_get_Status( info, &status );
        if (FAILED(hr) || status != Started || expected == Started || GetTickCount64() >= end) break;
        Sleep( 1 );
    }
    IAsyncInfo_Release( info );
    ok( hr == S_OK && status == expected, "Status %d, expected %d, hr %#lx.\n", status, expected, hr );
    return SUCCEEDED(hr) && status == expected;
}

static void check_cancel( void *operation )
{
    IAsyncInfo *info;
    HRESULT hr;

    check_status( operation, Started );
    hr = IUnknown_QueryInterface( (IUnknown *)operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "IAsyncInfo returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IAsyncInfo_Cancel( info );
    ok( hr == S_OK, "Cancel returned %#lx.\n", hr );
    IAsyncInfo_Release( info );
    check_status( operation, Canceled );
}

enum reply_type
{
    REPLY_NO_HEADERS,
    REPLY_HEADERS,
    REPLY_SHORT_BODY,
    REPLY_CHUNKED,
};

static SOCKET send_response( SOCKET listener, enum reply_type reply )
{
    static const char headers[] = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n";
    static const char chunked[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n";
    static const char short_reply[] = "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n"
                                      "Cache-Control: no-store\r\nConnection: close\r\n\r\na\0c";
    const char *response = reply == REPLY_SHORT_BODY ? short_reply : headers;
    int length = reply == REPLY_SHORT_BODY ? sizeof(short_reply) - 1 : sizeof(headers) - 1;
    struct timeval timeout = {5, 0};
    char request[4096];
    DWORD wait = 5000;
    int size = 0, len;
    fd_set readable;
    SOCKET client;

    FD_ZERO( &readable );
    FD_SET( listener, &readable );
    if (select( 0, &readable, NULL, NULL, &timeout ) != 1) return INVALID_SOCKET;
    if ((client = accept( listener, NULL, NULL )) == INVALID_SOCKET) return INVALID_SOCKET;
    setsockopt( client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&wait, sizeof(wait) );
    while (size < sizeof(request) - 1)
    {
        len = recv( client, request + size, sizeof(request) - size - 1, 0 );
        if (len <= 0) break;
        size += len;
        request[size] = 0;
        if (!strstr( request, "\r\n\r\n" )) continue;
        if (reply == REPLY_NO_HEADERS) return client;
        if (reply == REPLY_CHUNKED)
        {
            response = chunked;
            length = sizeof(chunked) - 1;
        }
        if (send( client, response, length, 0 ) != length) break;
        /* With headers alone the test controls when the body is sent. */
        if (reply != REPLY_SHORT_BODY || !shutdown( client, SD_SEND )) return client;
        break;
    }
    closesocket( client );
    return INVALID_SOCKET;
}

static void test_buffer_body( IHttpContent *content, SOCKET client )
{
    IAsyncOperationWithProgress_UINT64_UINT64 *operation;
    IAsyncOperationWithProgress_HSTRING_UINT64 *text;
    UINT64 size = 0xdeadbeef;
    boolean known = TRUE;
    HSTRING value;
    HRESULT hr;

    hr = IHttpContent_BufferAllAsync( content, &operation );
    ok( hr == S_OK, "BufferAllAsync returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    check_status( operation, Started );
    hr = IHttpContent_TryComputeLength( content, &size, &known );
    ok( hr == S_OK && !known && !size, "Got %#lx, known %u, size %I64u.\n", hr, known, size );
    ok( send( client, "data", 4, 0 ) == 4, "Failed to send body.\n" );
    shutdown( client, SD_SEND );
    if (check_status( operation, Completed ))
    {
        hr = operation->lpVtbl->GetResults( operation, &size );
        ok( hr == S_OK && size == 4, "Got %#lx, size %I64u.\n", hr, size );
        hr = IHttpContent_TryComputeLength( content, &size, &known );
        ok( hr == S_OK && known && size == 4, "Got %#lx, known %u, size %I64u.\n", hr, known, size );
        hr = IHttpContent_ReadAsStringAsync( content, &text );
        ok( hr == S_OK, "ReadAsStringAsync returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            if (check_status( text, Completed ))
            {
                hr = text->lpVtbl->GetResults( text, &value );
                ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( value, NULL ), L"data" ),
                    "Unexpected cached text, hr %#lx.\n", hr );
                if (SUCCEEDED(hr)) WindowsDeleteString( value );
            }
            text->lpVtbl->Release( text );
        }
    }
    operation->lpVtbl->Release( operation );
}

static void check_buffer( IBuffer *result, const char *part, UINT32 expected )
{
    IBufferByteAccess *access;
    UINT32 size = 0;
    HRESULT hr;
    BYTE *data;

    hr = IBuffer_get_Length( result, &size );
    ok( hr == S_OK && size == expected, "Got %#lx, size %u, expected %u.\n", hr, size, expected );
    if (FAILED(hr) || !expected || size != expected) return;
    hr = IBuffer_QueryInterface( result, &IID_IBufferByteAccess, (void **)&access );
    ok( hr == S_OK, "IBufferByteAccess returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IBufferByteAccess_Buffer( access, &data );
    ok( hr == S_OK && data && !memcmp( data, part, size ), "Unexpected bytes, hr %#lx.\n", hr );
    IBufferByteAccess_Release( access );
}

static void check_read( IInputStream *stream, IBuffer *buffer, SOCKET client, const char *wire, const char *part,
                        InputStreamOptions options )
{
    IAsyncOperationWithProgress_IBuffer_UINT32 *read;
    IBuffer *result = NULL;
    HRESULT hr;

    hr = IInputStream_ReadAsync( stream, buffer, 4, options, &read );
    ok( hr == S_OK, "ReadAsync returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    if (wire)
    {
        int length = strlen( wire );

        check_status( read, Started );
        ok( send( client, wire, length, 0 ) == length, "Failed to send body.\n" );
        if (options == InputStreamOptions_None) shutdown( client, SD_SEND );
    }
    if (!check_status( read, Completed )) goto done;
    hr = read->lpVtbl->GetResults( read, &result );
    ok( hr == S_OK && result, "GetResults returned %#lx.\n", hr );
    if (FAILED(hr) || !result) goto done;
    check_buffer( result, part, strlen( part ) );

done:
    if (result) IBuffer_Release( result );
    read->lpVtbl->Release( read );
}

static HRESULT create_stream_content( IInputStream *input, IHttpContent **out )
{
    IHttpStreamContentFactory *factory;
    HSTRING name;
    HRESULT hr;

    WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpStreamContent,
                         ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpStreamContent) - 1, &name );
    hr = RoGetActivationFactory( name, &IID_IHttpStreamContentFactory, (void **)&factory );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;
    hr = IHttpStreamContentFactory_CreateFromInputStream( factory, input, out );
    IHttpStreamContentFactory_Release( factory );
    return hr;
}

static IInputStream *read_input( IHttpContent *content )
{
    IAsyncOperationWithProgress_IInputStream_UINT64 *operation;
    IInputStream *stream = NULL;
    HRESULT hr;

    hr = IHttpContent_ReadAsInputStreamAsync( content, &operation );
    ok( hr == S_OK, "ReadAsInputStreamAsync returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    if (check_status( operation, Completed ))
    {
        hr = operation->lpVtbl->GetResults( operation, &stream );
        ok( hr == S_OK && stream, "GetResults returned %#lx.\n", hr );
    }
    operation->lpVtbl->Release( operation );
    return stream;
}

static void test_stream_cancel( IHttpContent *body, SOCKET client )
{
    IAsyncOperationWithProgress_IBuffer_UINT64 *operation;
    IInputStream *input = read_input( body );
    IHttpContent *content;
    boolean known;
    UINT64 size;
    HRESULT hr;

    if (!input) return;
    hr = create_stream_content( input, &content );
    IInputStream_Release( input );
    ok( hr == S_OK, "Creating stream content returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IHttpContent_TryComputeLength( content, &size, &known );
    ok( hr == S_OK && !known, "Length returned %#lx, known %u.\n", hr, known );
    /* No response body will arrive before cancellation. */
    hr = IHttpContent_ReadAsBufferAsync( content, &operation );
    ok( hr == S_OK, "ReadAsBufferAsync returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        check_cancel( operation );
        operation->lpVtbl->Release( operation );
    }
    IHttpContent_Release( content );
}

static IBuffer *create_buffer( UINT32 capacity )
{
    IBufferFactory *factory;
    IBuffer *buffer = NULL;
    HSTRING name;
    HRESULT hr;

    hr = WindowsCreateString( RuntimeClass_Windows_Storage_Streams_Buffer,
                              ARRAY_SIZE(RuntimeClass_Windows_Storage_Streams_Buffer) - 1, &name );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    hr = RoGetActivationFactory( name, &IID_IBufferFactory, (void **)&factory );
    WindowsDeleteString( name );
    ok( hr == S_OK, "Buffer factory returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    hr = IBufferFactory_Create( factory, capacity, &buffer );
    IBufferFactory_Release( factory );
    ok( hr == S_OK && buffer, "Creating buffer returned %#lx, %p.\n", hr, buffer );
    return buffer;
}

/* Put a non-uniform sequence across several read boundaries. */
static void write_pattern( IRandomAccessStream *memory, UINT32 count )
{
    IAsyncOperationWithProgress_UINT32_UINT32 *op;
    IBufferByteAccess *access;
    IOutputStream *output;
    UINT32 i, written;
    IBuffer *buffer;
    BYTE *bytes;
    HRESULT hr;

    if (!(buffer = create_buffer( count ))) return;
    hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access );
    ok( hr == S_OK, "IBufferByteAccess returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IBufferByteAccess_Buffer( access, &bytes );
    ok( hr == S_OK, "Buffer returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) for (i = 0; i < count; ++i) bytes[i] = i % 251;
    IBufferByteAccess_Release( access );
    if (FAILED(hr)) goto done;
    hr = IBuffer_put_Length( buffer, count );
    ok( hr == S_OK, "Setting length returned %#lx.\n", hr );
    hr = IRandomAccessStream_QueryInterface( memory, &IID_IOutputStream, (void **)&output );
    ok( hr == S_OK, "IOutputStream returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IOutputStream_WriteAsync( output, buffer, &op );
    IOutputStream_Release( output );
    ok( hr == S_OK, "WriteAsync returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        if (check_status( op, Completed ))
        {
            hr = op->lpVtbl->GetResults( op, &written );
            ok( hr == S_OK && written == count, "Wrote %u bytes, hr %#lx.\n", written, hr );
        }
        op->lpVtbl->Release( op );
    }
done:
    IBuffer_Release( buffer );
}

static void check_pattern( IBuffer *buffer, UINT32 expected )
{
    IBufferByteAccess *access;
    UINT32 i, length = 0;
    BYTE *bytes;
    HRESULT hr;

    hr = IBuffer_get_Length( buffer, &length );
    ok( hr == S_OK && length == expected, "Read %u bytes, expected %u, hr %#lx.\n", length, expected, hr );
    if (FAILED(hr) || length != expected) return;
    hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access );
    ok( hr == S_OK, "IBufferByteAccess returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IBufferByteAccess_Buffer( access, &bytes );
    ok( hr == S_OK, "Buffer returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        for (i = 0; i < length; ++i)
            if (bytes[i] != i % 251) break;
        ok( i == length, "Unexpected byte at offset %u.\n", i );
    }
    IBufferByteAccess_Release( access );
}

/* Request one byte past the end to check both the contents and the short final read. */
static void check_stream_pattern( IInputStream *stream, UINT32 expected )
{
    IAsyncOperationWithProgress_IBuffer_UINT32 *read;
    IBuffer *buffer, *result = NULL;
    HRESULT hr;

    if (!(buffer = create_buffer( expected + 1 ))) return;
    hr = IInputStream_ReadAsync( stream, buffer, expected + 1, InputStreamOptions_None, &read );
    ok( hr == S_OK, "ReadAsync returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        if (check_status( read, Completed ))
        {
            hr = read->lpVtbl->GetResults( read, &result );
            ok( hr == S_OK && result, "GetResults returned %#lx, %p.\n", hr, result );
            if (result)
            {
                check_pattern( result, expected );
                IBuffer_Release( result );
            }
        }
        read->lpVtbl->Release( read );
    }
    IBuffer_Release( buffer );
}

static void test_stream_content(void)
{
    IAsyncOperationWithProgress_IBuffer_UINT64 *read;
    IAsyncOperationWithProgress_UINT64_UINT64 *write;
    IRandomAccessStream *memory, *dest;
    IInputStream *input, *other;
    IOutputStream *output;
    IHttpContent *content = (void *)0xdeadbeef;
    IClosable *closable;
    IBuffer *buffer;
    boolean known;
    UINT64 size;
    HRESULT hr;
    int i;

    hr = create_stream_content( NULL, &content );
    ok( hr == E_POINTER && !content, "NULL input returned %#lx, %p.\n", hr, content );
    hr = activate( RuntimeClass_Windows_Storage_Streams_InMemoryRandomAccessStream,
                   &IID_IRandomAccessStream, (void **)&memory );
    ok( hr == S_OK, "Activating memory stream returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IRandomAccessStream_QueryInterface( memory, &IID_IInputStream, (void **)&input );
    ok( hr == S_OK, "IInputStream returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IRandomAccessStream_put_Size( memory, 17 );
    ok( hr == S_OK, "put_Size returned %#lx.\n", hr );
    hr = IRandomAccessStream_Seek( memory, 3 );
    ok( hr == S_OK, "Seek returned %#lx.\n", hr );
    hr = create_stream_content( input, &content );
    ok( hr == S_OK, "Creating stream content returned %#lx.\n", hr );
    if (FAILED(hr)) goto release;

    hr = IHttpContent_TryComputeLength( content, &size, &known );
    ok( hr == S_OK && known && size == 17, "Length returned %#lx, %u, %I64u.\n", hr, known, size );
    other = read_input( content );
    ok( other == input, "Expected the original input stream.\n" );
    if (other) IInputStream_Release( other );

    write_pattern( memory, 65537 );
    hr = IRandomAccessStream_Seek( memory, 3 );
    ok( hr == S_OK, "Seek returned %#lx.\n", hr );
    hr = IHttpContent_TryComputeLength( content, &size, &known );
    ok( hr == S_OK && known && size == 65540, "Length returned %#lx, %u, %I64u.\n", hr, known, size );
    for (i = 0; i < 2; ++i)
    {
        hr = IHttpContent_ReadAsBufferAsync( content, &read );
        ok( hr == S_OK, "Reading buffer returned %#lx.\n", hr );
        if (FAILED(hr)) break;
        if (check_status( read, Completed ))
        {
            buffer = NULL;
            hr = read->lpVtbl->GetResults( read, &buffer );
            ok( hr == S_OK && buffer, "GetResults returned %#lx, %p.\n", hr, buffer );
            if (hr == S_OK && buffer)
            {
                check_pattern( buffer, 65537 );
                IBuffer_Release( buffer );
            }
        }
        read->lpVtbl->Release( read );
    }
    hr = IRandomAccessStream_get_Size( memory, &size );
    ok( hr == RO_E_CLOSED, "Source size returned %#lx after buffering.\n", hr );
    hr = IHttpContent_TryComputeLength( content, &size, &known );
    ok( hr == S_OK && known && size == 65537, "Length returned %#lx, %u, %I64u.\n", hr, known, size );
    other = read_input( content );
    ok( other && other != input, "Expected a view of the buffered content.\n" );
    if (other)
    {
        winetest_push_context( "buffered input" );
        check_stream_pattern( other, 65537 );
        winetest_pop_context();
        IInputStream_Release( other );
    }

    hr = activate( RuntimeClass_Windows_Storage_Streams_InMemoryRandomAccessStream,
                   &IID_IRandomAccessStream, (void **)&dest );
    ok( hr == S_OK, "Activating destination returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IRandomAccessStream_QueryInterface( dest, &IID_IOutputStream, (void **)&output );
        ok( hr == S_OK, "IOutputStream returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IHttpContent_WriteToStreamAsync( content, output, &write );
            ok( hr == S_OK, "WriteToStreamAsync returned %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                if (check_status( write, Completed ))
                {
                    hr = write->lpVtbl->GetResults( write, &size );
                    ok( hr == S_OK && size == 65537, "Wrote %I64u bytes, hr %#lx.\n", size, hr );
                }
                write->lpVtbl->Release( write );
            }
            IOutputStream_Release( output );
            hr = IRandomAccessStream_get_Size( dest, &size );
            ok( hr == S_OK && size == 65537, "Destination size %I64u, hr %#lx.\n", size, hr );
            hr = IRandomAccessStream_Seek( dest, 0 );
            ok( hr == S_OK, "Seek returned %#lx.\n", hr );
            hr = IRandomAccessStream_QueryInterface( dest, &IID_IInputStream, (void **)&other );
            ok( hr == S_OK, "IInputStream returned %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                winetest_push_context( "output stream" );
                check_stream_pattern( other, 65537 );
                winetest_pop_context();
                IInputStream_Release( other );
            }
        }
        IRandomAccessStream_Release( dest );
    }
    hr = IHttpContent_QueryInterface( content, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "IClosable returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "Close returned %#lx.\n", hr );
        IClosable_Release( closable );
        hr = IHttpContent_TryComputeLength( content, &size, &known );
        ok( hr == RO_E_CLOSED, "Length after Close returned %#lx.\n", hr );
    }
    IHttpContent_Release( content );
release:
    IInputStream_Release( input );
done:
    IRandomAccessStream_Release( memory );
}

static void check_input_stream( IHttpContent *content, SOCKET client, const char *first, const char *rest )
{
    IInputStream *stream = read_input( content );
    IBuffer *buffer;

    if (!stream) return;
    if (!(buffer = create_buffer( 4 ))) goto done;

    /* A partial read must not wait for the remaining three bytes. */
    check_read( stream, buffer, client, first, "a", InputStreamOptions_Partial );
    check_read( stream, buffer, client, rest, "bcd", InputStreamOptions_None );
    check_read( stream, buffer, client, NULL, "", InputStreamOptions_Partial );
    IBuffer_Release( buffer );

done:
    IInputStream_Release( stream );
}

static void test_input_stream( IHttpContent *content, SOCKET client )
{
    check_input_stream( content, client, "a", "bcd" );
}

static void test_chunked_input_stream( IHttpContent *content, SOCKET client )
{
    /* Split the payload of a single chunk across two reads. */
    check_input_stream( content, client, "4\r\na", "bcd\r\n0\r\n\r\n" );
}

static void test_buffered_content( IHttpContent *content, SOCKET client )
{
    IAsyncOperationWithProgress_IBuffer_UINT64 *operation;
    IBuffer *buffer = NULL;
    HRESULT hr;

    hr = IHttpContent_ReadAsBufferAsync( content, &operation );
    ok( hr == S_OK, "ReadAsBufferAsync returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    if (check_status( operation, Completed ))
    {
        hr = operation->lpVtbl->GetResults( operation, &buffer );
        ok( hr == S_OK && buffer, "GetResults returned %#lx.\n", hr );
        if (buffer)
        {
            check_buffer( buffer, "a\0c", 3 );
            IBuffer_Release( buffer );
        }
    }
    operation->lpVtbl->Release( operation );
}

static void test_chunked_body( IHttpContent *content, SOCKET client )
{
    static const char body[] = "3\r\na\0c\r\n0\r\n\r\n";

    /* The first chunk arrives only after the response headers were delivered. */
    ok( send( client, body, sizeof(body) - 1, 0 ) == sizeof(body) - 1, "Failed to send chunk.\n" );
    shutdown( client, SD_SEND );
    test_buffered_content( content, client );
}

static void test_response_close( IHttpResponseMessage *response, IHttpContent *content )
{
    IHttpContentHeaderCollection *headers;
    IHttpContent *other;
    IClosable *closable;
    HRESULT hr;

    hr = IHttpResponseMessage_QueryInterface( response, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "IClosable returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "Close returned %#lx.\n", hr );
    IClosable_Release( closable );
    hr = IHttpResponseMessage_get_Content( response, &other );
    ok( hr == S_OK && other == content, "Content after Close returned %#lx, %p.\n", hr, other );
    if (SUCCEEDED(hr) && other) IHttpContent_Release( other );
    hr = IHttpContent_get_Headers( content, &headers );
    ok( hr == S_OK && headers, "Content headers after Close returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && headers) IHttpContentHeaderCollection_Release( headers );
    hr = IHttpResponseMessage_put_Content( response, NULL );
    ok( hr == S_OK, "put_Content after Close returned %#lx.\n", hr );
}

static void test_response( HttpCompletionOption option, enum reply_type reply, void (*test)(IHttpContent *, SOCKET) )
{
    IAsyncOperationWithProgress_HttpRequestResult_HttpProgress *operation = NULL;
    SOCKET listener = INVALID_SOCKET, client = INVALID_SOCKET;
    struct sockaddr_in addr = {0};
    IHttpResponseMessage *response = NULL;
    IHttpRequestMessage *request = NULL;
    IHttpRequestResult *result = NULL;
    IHttpClient2 *http = NULL;
    IHttpContent *content = NULL;
    boolean succeeded = FALSE;
    int len = sizeof(addr);
    WSADATA data;
    HRESULT hr;

    if (WSAStartup( MAKEWORD(2, 2), &data )) return;
    listener = socket( AF_INET, SOCK_STREAM, 0 );
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    if (listener == INVALID_SOCKET || bind( listener, (struct sockaddr *)&addr, sizeof(addr) ) ||
        getsockname( listener, (struct sockaddr *)&addr, &len ) || listen( listener, 1 ))
    {
        skip( "Could not create loopback server, error %d.\n", WSAGetLastError() );
        goto done;
    }
    hr = activate( RuntimeClass_Windows_Web_Http_HttpClient, &IID_IHttpClient2, (void **)&http );
    if (hr == E_NOINTERFACE)
    {
        win_skip( "IHttpClient2 is unavailable.\n" );
        goto done;
    }
    ok( hr == S_OK, "HttpClient returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = activate( RuntimeClass_Windows_Web_Http_HttpRequestMessage, &IID_IHttpRequestMessage, (void **)&request );
    ok( hr == S_OK, "HttpRequestMessage returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = set_request_uri( request, ntohs(addr.sin_port) );
    ok( hr == S_OK, "Setting URI returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IHttpClient2_TrySendRequestAsync2( http, request, option, &operation );
    ok( hr == S_OK, "TrySendRequestAsync2 returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    client = send_response( listener, reply );
    ok( client != INVALID_SOCKET, "Failed to handle request.\n" );
    if (client == INVALID_SOCKET) goto done;
    if (!test)
    {
        /* Keep the connection open until cancellation completes, without
         * sending the headers or body needed by the selected option. */
        winetest_push_context( "cancel waiting for %s", reply == REPLY_NO_HEADERS ? "headers" : "body" );
        check_cancel( operation );
        winetest_pop_context();
        goto done;
    }
    if (!check_status( operation, Completed )) goto done;
    hr = operation->lpVtbl->GetResults( operation, &result );
    ok( hr == S_OK && result, "GetResults returned %#lx.\n", hr );
    if (FAILED(hr) || !result) goto done;
    hr = IHttpRequestResult_get_Succeeded( result, &succeeded );
    ok( hr == S_OK && succeeded, "Succeeded returned %#lx, value %u.\n", hr, succeeded );
    hr = IHttpRequestResult_get_ResponseMessage( result, &response );
    ok( hr == S_OK && response, "ResponseMessage returned %#lx.\n", hr );
    if (FAILED(hr) || !response) goto done;
    hr = IHttpResponseMessage_get_Content( response, &content );
    ok( hr == S_OK && content, "Content returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && content)
    {
        test( content, client );
        if (reply == REPLY_HEADERS) test_response_close( response, content );
    }

done:
    if (client != INVALID_SOCKET) closesocket( client );
    if (listener != INVALID_SOCKET) closesocket( listener );
    if (content) IHttpContent_Release( content );
    if (response) IHttpResponseMessage_Release( response );
    if (result) IHttpRequestResult_Release( result );
    if (operation) operation->lpVtbl->Release( operation );
    if (request) IHttpRequestMessage_Release( request );
    if (http) IHttpClient2_Release( http );
    WSACleanup();
}

static void test_response_message(void)
{
    static const WCHAR description[] = L"StatusCode: 200, ReasonPhrase: '', Version: 0, Content: <null>, Headers:\r\n{\r\n}";
    static const int codes[] = {0, 99, 199, 200, 299, 300, 404, 600, 1000, -1};
    IHttpResponseMessageFactory *factory;
    IHttpResponseHeaderCollection *headers = NULL, *other;
    IHttpResponseMessage *response, *result, *created;
    HttpResponseMessageSource source;
    IWeakReferenceSource *weak_source;
    IWeakReference *weak = NULL;
    IHttpRequestMessage *request;
    IInspectable *instance;
    IHttpContent *content;
    IStringable *stringable;
    HttpStatusCode status;
    HttpVersion version;
    IClosable *closable;
    HSTRING name, str;
    boolean success;
    unsigned int i;
    HRESULT hr;

    WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpResponseMessage,
                         ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpResponseMessage) - 1, &name );
    hr = RoGetActivationFactory( name, &IID_IHttpResponseMessageFactory, (void **)&factory );
    ok( hr == S_OK, "Response factory returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = RoActivateInstance( name, &instance );
    ok( hr == S_OK, "Activation returned %#lx.\n", hr );
    if (FAILED(hr)) goto release;
    hr = IInspectable_QueryInterface( instance, &IID_IHttpResponseMessage, (void **)&response );
    IInspectable_Release( instance );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) goto release;

    hr = IHttpResponseMessage_get_StatusCode( response, &status );
    ok( hr == S_OK && status == HttpStatusCode_Ok, "StatusCode returned %#lx, %d.\n", hr, status );
    hr = IHttpResponseMessage_get_Source( response, &source );
    ok( hr == S_OK && !source, "Source returned %#lx, %d.\n", hr, source );
    hr = IHttpResponseMessage_get_Version( response, &version );
    ok( hr == S_OK && !version, "Version returned %#lx, %d.\n", hr, version );
    hr = IHttpResponseMessage_get_Content( response, &content );
    ok( hr == S_OK && !content, "Content returned %#lx, %p.\n", hr, content );
    hr = IHttpResponseMessage_get_RequestMessage( response, &request );
    ok( hr == S_OK && !request, "RequestMessage returned %#lx, %p.\n", hr, request );
    hr = IHttpResponseMessage_get_Headers( response, &headers );
    ok( hr == S_OK && headers, "Headers returned %#lx, %p.\n", hr, headers );
    hr = IHttpResponseMessage_QueryInterface( response, &IID_IStringable, (void **)&stringable );
    ok( hr == S_OK, "IStringable returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IStringable_ToString( stringable, &str );
        ok( hr == S_OK, "ToString returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), description ),
                "Unexpected response %s.\n", wine_dbgstr_w(WindowsGetStringRawBuffer( str, NULL )) );
            WindowsDeleteString( str );
        }
        IStringable_Release( stringable );
    }

    for (i = 0; i < ARRAY_SIZE(codes); ++i)
    {
        BOOL expected = codes[i] >= 200 && codes[i] < 300;
        HRESULT error = MAKE_HRESULT( SEVERITY_ERROR, FACILITY_HTTP, codes[i] );

        winetest_push_context( "status %d", codes[i] );
        hr = IHttpResponseMessageFactory_Create( factory, codes[i], &created );
        ok( hr == S_OK, "Create returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IHttpResponseMessage_get_Headers( created, &other );
            ok( hr == S_OK && other && other != headers, "Headers returned %#lx, %p.\n", hr, other );
            if (SUCCEEDED(hr) && other) IHttpResponseHeaderCollection_Release( other );
            hr = IHttpResponseMessage_get_StatusCode( created, &status );
            ok( hr == S_OK && (int)status == codes[i], "StatusCode returned %#lx, %d.\n", hr, status );
            hr = IHttpResponseMessage_get_IsSuccessStatusCode( created, &success );
            ok( hr == S_OK && success == expected, "IsSuccessStatusCode returned %#lx, %u.\n", hr, success );
            result = (void *)0xdeadbeef;
            hr = IHttpResponseMessage_EnsureSuccessStatusCode( created, &result );
            ok( hr == (expected ? S_OK : error) && result == (expected ? created : NULL),
                "EnsureSuccessStatusCode returned %#lx, %p.\n", hr, result );
            if (SUCCEEDED(hr) && result) IHttpResponseMessage_Release( result );
            IHttpResponseMessage_Release( created );
        }
        winetest_pop_context();
    }

    hr = IHttpResponseMessage_put_ReasonPhrase( response, name );
    ok( hr == S_OK, "put_ReasonPhrase returned %#lx.\n", hr );
    hr = IHttpResponseMessage_put_Source( response, 3 );
    ok( hr == E_INVALIDARG, "put_Source returned %#lx.\n", hr );
    hr = IHttpResponseMessage_put_Version( response, HttpVersion_None );
    ok( hr == S_OK, "put_Version returned %#lx.\n", hr );
    hr = IHttpResponseMessage_put_Version( response, 4 );
    ok( hr == E_INVALIDARG, "put_Version returned %#lx.\n", hr );
    hr = IHttpResponseMessage_put_StatusCode( response, 600 );
    ok( hr == S_OK, "put_StatusCode returned %#lx.\n", hr );
    hr = IHttpResponseMessage_QueryInterface( response, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "IClosable returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "Close returned %#lx.\n", hr );
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "Repeated Close returned %#lx.\n", hr );
        IClosable_Release( closable );
        hr = IHttpResponseMessage_get_StatusCode( response, &status );
        ok( hr == S_OK && status == 600, "StatusCode after Close returned %#lx, %d.\n", hr, status );
        hr = IHttpResponseMessage_get_ReasonPhrase( response, &str );
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( str, NULL ),
            RuntimeClass_Windows_Web_Http_HttpResponseMessage ), "ReasonPhrase after Close returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) WindowsDeleteString( str );
        hr = IHttpResponseMessage_get_Headers( response, &other );
        ok( hr == S_OK && other == headers, "Headers after Close returned %#lx, %p.\n", hr, other );
        if (SUCCEEDED(hr) && other) IHttpResponseHeaderCollection_Release( other );
    }
    if (headers) IHttpResponseHeaderCollection_Release( headers );
    hr = IHttpResponseMessage_QueryInterface( response, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK, "IWeakReferenceSource returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak );
        ok( hr == S_OK, "GetWeakReference returned %#lx.\n", hr );
        IWeakReferenceSource_Release( weak_source );
    }
    IHttpResponseMessage_Release( response );
    if (weak)
    {
        hr = IWeakReference_Resolve( weak, &IID_IHttpResponseMessage, &instance );
        ok( hr == S_OK && !instance, "Resolve returned %#lx, %p.\n", hr, instance );
        if (SUCCEEDED(hr) && instance) IInspectable_Release( instance );
        IWeakReference_Release( weak );
    }

release:
    IHttpResponseMessageFactory_Release( factory );
done:
    WindowsDeleteString( name );
}

START_TEST(http)
{
    HRESULT hr = RoInitialize( RO_INIT_MULTITHREADED );

    ok( hr == S_OK, "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    test_activation( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter, &IID_IHttpBaseProtocolFilter );
    test_activation( RuntimeClass_Windows_Web_Http_Headers_HttpContentHeaderCollection, &IID_IHttpContentHeaderCollection );
    test_activation( RuntimeClass_Windows_Web_Http_HttpResponseMessage, &IID_IHttpResponseMessage );
    test_response_message();
    test_stream_content();
    test_cookie();
    test_cookie_manager();
    test_response( HttpCompletionOption_ResponseHeadersRead, REPLY_HEADERS, test_buffer_body );
    test_response( HttpCompletionOption_ResponseHeadersRead, REPLY_HEADERS, test_input_stream );
    test_response( HttpCompletionOption_ResponseHeadersRead, REPLY_HEADERS, test_stream_cancel );
    test_response( HttpCompletionOption_ResponseContentRead, REPLY_SHORT_BODY, test_buffered_content );
    test_response( HttpCompletionOption_ResponseHeadersRead, REPLY_SHORT_BODY, test_buffered_content );
    test_response( HttpCompletionOption_ResponseHeadersRead, REPLY_CHUNKED, test_chunked_body );
    test_response( HttpCompletionOption_ResponseHeadersRead, REPLY_CHUNKED, test_chunked_input_stream );
    test_response( HttpCompletionOption_ResponseHeadersRead, REPLY_NO_HEADERS, NULL );
    test_response( HttpCompletionOption_ResponseContentRead, REPLY_HEADERS, NULL );
    RoUninitialize();
}
