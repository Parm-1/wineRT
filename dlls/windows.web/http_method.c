/* Windows.Web.Http.HttpMethod
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"

struct http_method
{
    IHttpMethod IHttpMethod_iface;
    IStringable IStringable_iface;
    LONG ref;
    HSTRING value;
};

static inline struct http_method *impl_from_IHttpMethod( IHttpMethod *iface )
{
    return CONTAINING_RECORD( iface, struct http_method, IHttpMethod_iface );
}

static HRESULT WINAPI method_QueryInterface( IHttpMethod *iface, REFIID iid, void **out )
{
    struct http_method *impl = impl_from_IHttpMethod( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IHttpMethod ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else return E_NOINTERFACE;

    IHttpMethod_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI method_AddRef( IHttpMethod *iface )
{
    return InterlockedIncrement( &impl_from_IHttpMethod( iface )->ref );
}

static ULONG WINAPI method_Release( IHttpMethod *iface )
{
    struct http_method *impl = impl_from_IHttpMethod( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->value );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI method_GetIids( IHttpMethod *iface, ULONG *count, IID **iids )
{
    static const IID *const interfaces[] = {&IID_IHttpMethod, &IID_IStringable};
    unsigned int i;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) * ARRAY_SIZE(interfaces) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(interfaces); ++i) (*iids)[i] = *interfaces[i];
    *count = ARRAY_SIZE(interfaces);
    return S_OK;
}

static HRESULT WINAPI method_GetRuntimeClassName( IHttpMethod *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpMethod,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpMethod) - 1, name );
}

static HRESULT WINAPI method_GetTrustLevel( IHttpMethod *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI method_get_Method( IHttpMethod *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpMethod( iface )->value, value );
}

static const IHttpMethodVtbl method_vtbl =
{
    method_QueryInterface,
    method_AddRef,
    method_Release,
    method_GetIids,
    method_GetRuntimeClassName,
    method_GetTrustLevel,
    method_get_Method,
};

DEFINE_IINSPECTABLE( method_stringable, IStringable, struct http_method, IHttpMethod_iface )

static HRESULT WINAPI method_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct http_method *impl = impl_from_IStringable( iface );
    return method_get_Method( &impl->IHttpMethod_iface, value );
}

static const IStringableVtbl method_stringable_vtbl =
{
    method_stringable_QueryInterface,
    method_stringable_AddRef,
    method_stringable_Release,
    method_stringable_GetIids,
    method_stringable_GetRuntimeClassName,
    method_stringable_GetTrustLevel,
    method_stringable_ToString,
};

HRESULT http_method_create( HSTRING value, IHttpMethod **out )
{
    struct http_method *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!value || !WindowsGetStringLen( value )) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IHttpMethod_iface.lpVtbl = &method_vtbl;
    impl->IStringable_iface.lpVtbl = &method_stringable_vtbl;
    impl->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( value, &impl->value )))
    {
        free( impl );
        return hr;
    }
    *out = &impl->IHttpMethod_iface;
    return S_OK;
}

struct method_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpMethodFactory IHttpMethodFactory_iface;
    IHttpMethodStatics IHttpMethodStatics_iface;
    LONG ref;
};

static inline struct method_factory *factory_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct method_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct method_factory *impl = factory_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHttpMethodFactory ))
        *out = &impl->IHttpMethodFactory_iface;
    else if (IsEqualGUID( iid, &IID_IHttpMethodStatics ))
        *out = &impl->IHttpMethodStatics_iface;
    else return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &factory_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &factory_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    static const IID *const interfaces[] =
    {
        &IID_IActivationFactory, &IID_IHttpMethodFactory, &IID_IHttpMethodStatics,
    };
    unsigned int i;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) * ARRAY_SIZE(interfaces) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(interfaces); ++i) (*iids)[i] = *interfaces[i];
    *count = ARRAY_SIZE(interfaces);
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return method_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    return method_GetTrustLevel( NULL, trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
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

DEFINE_IINSPECTABLE( factory_constructor, IHttpMethodFactory, struct method_factory,
                     IActivationFactory_iface )

static HRESULT WINAPI factory_constructor_Create( IHttpMethodFactory *iface, HSTRING value,
                                                   IHttpMethod **out )
{
    return http_method_create( value, out );
}

static const IHttpMethodFactoryVtbl factory_constructor_vtbl =
{
    factory_constructor_QueryInterface,
    factory_constructor_AddRef,
    factory_constructor_Release,
    factory_constructor_GetIids,
    factory_constructor_GetRuntimeClassName,
    factory_constructor_GetTrustLevel,
    factory_constructor_Create,
};

DEFINE_IINSPECTABLE( factory_statics, IHttpMethodStatics, struct method_factory,
                     IActivationFactory_iface )

static HRESULT method_from_literal( const WCHAR *text, unsigned int length, IHttpMethod **out )
{
    HSTRING_HEADER header;
    HSTRING value;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = WindowsCreateStringReference( text, length, &header, &value ))) return hr;
    return http_method_create( value, out );
}

#define DEFINE_STATIC_METHOD(name, text) \
    static HRESULT WINAPI factory_statics_get_##name( IHttpMethodStatics *iface, IHttpMethod **out ) \
    { \
        static const WCHAR value[] = L##text; \
        return method_from_literal( value, ARRAY_SIZE(value) - 1, out ); \
    }

DEFINE_STATIC_METHOD( Delete, "DELETE" )
DEFINE_STATIC_METHOD( Get, "GET" )
DEFINE_STATIC_METHOD( Head, "HEAD" )
DEFINE_STATIC_METHOD( Options, "OPTIONS" )
DEFINE_STATIC_METHOD( Patch, "PATCH" )
DEFINE_STATIC_METHOD( Post, "POST" )
DEFINE_STATIC_METHOD( Put, "PUT" )

#undef DEFINE_STATIC_METHOD

static const IHttpMethodStaticsVtbl factory_statics_vtbl =
{
    factory_statics_QueryInterface,
    factory_statics_AddRef,
    factory_statics_Release,
    factory_statics_GetIids,
    factory_statics_GetRuntimeClassName,
    factory_statics_GetTrustLevel,
    factory_statics_get_Delete,
    factory_statics_get_Get,
    factory_statics_get_Head,
    factory_statics_get_Options,
    factory_statics_get_Patch,
    factory_statics_get_Post,
    factory_statics_get_Put,
};

static struct method_factory singleton =
{
    { &factory_vtbl },
    { &factory_constructor_vtbl },
    { &factory_statics_vtbl },
    1,
};

IActivationFactory *http_method_factory = &singleton.IActivationFactory_iface;
