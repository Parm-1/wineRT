/* WinRT Windows.Web Implementation
 *
 * Copyright (C) 2024 Mohamad Al-Jaf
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

#include "initguid.h"
#include "http_private.h"
#include "weakreference.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

/* HTTP classes with a default constructor and no factory interfaces. */
struct http_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
    const WCHAR *class_name;
    HRESULT (*create)( IInspectable **out );
};

static inline struct http_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct http_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = iface;
        IActivationFactory_AddRef( iface );
        return S_OK;
    }

    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    const WCHAR *class_name = impl_from_IActivationFactory( iface )->class_name;

    return WindowsCreateString( class_name, wcslen( class_name ), name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return impl_from_IActivationFactory( iface )->create( out );
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

static HRESULT create_filter( IInspectable **out )
{
    IHttpBaseProtocolFilter *filter;
    HRESULT hr;

    if (SUCCEEDED(hr = http_base_protocol_filter_create( &filter ))) *out = (IInspectable *)filter;
    return hr;
}

static HRESULT create_content_headers( IInspectable **out )
{
    IHttpContentHeaderCollection *headers;
    HRESULT hr;

    if (SUCCEEDED(hr = http_content_headers_create( &headers ))) *out = (IInspectable *)headers;
    return hr;
}

static struct http_factory http_factories[] =
{
    { { &factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter, create_filter },
    { { &factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpContentHeaderCollection, create_content_headers },
};

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *buffer = WindowsGetStringRawBuffer( classid, NULL );
    unsigned int i;

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;

    if (!wcscmp( buffer, RuntimeClass_Windows_Data_Json_JsonArray ))
        IActivationFactory_QueryInterface( json_array_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( buffer, RuntimeClass_Windows_Data_Json_JsonObject ))
        IActivationFactory_QueryInterface( json_object_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( buffer, RuntimeClass_Windows_Data_Json_JsonValue ))
        IActivationFactory_QueryInterface( json_value_factory, &IID_IActivationFactory, (void **)factory );

    for (i = 0; i < ARRAY_SIZE(http_factories); ++i)
        if (!wcscmp( buffer, http_factories[i].class_name ))
        {
            *factory = &http_factories[i].IActivationFactory_iface;
            IActivationFactory_AddRef( *factory );
            return S_OK;
        }

    if (!wcscmp( buffer, RuntimeClass_Windows_Web_Http_HttpBufferContent ))
        IActivationFactory_QueryInterface( http_buffer_content_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( buffer, RuntimeClass_Windows_Web_Http_HttpClient ))
        IActivationFactory_QueryInterface( http_client_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( buffer, RuntimeClass_Windows_Web_Http_HttpCookie ))
        IActivationFactory_QueryInterface( http_cookie_factory, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( buffer, RuntimeClass_Windows_Web_Http_HttpMethod ))
        IActivationFactory_QueryInterface( http_method_factory, &IID_IActivationFactory,
                                           (void **)factory );
    if (!wcscmp( buffer, RuntimeClass_Windows_Web_Http_HttpRequestMessage ))
        IActivationFactory_QueryInterface( http_request_message_factory, &IID_IActivationFactory,
                                           (void **)factory );

    if (WindowsGetStringLen( classid ) == ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpResponseMessage) - 1 &&
        !wcscmp( buffer, RuntimeClass_Windows_Web_Http_HttpResponseMessage ))
        IActivationFactory_QueryInterface( http_response_message_factory, &IID_IActivationFactory,
                                           (void **)factory );

    if (WindowsGetStringLen( classid ) == ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpStreamContent) - 1 &&
        !wcscmp( buffer, RuntimeClass_Windows_Web_Http_HttpStreamContent ))
        IActivationFactory_QueryInterface( http_stream_content_factory, &IID_IActivationFactory,
                                           (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}
