/* Windows.Web.Http.Filters.HttpBaseProtocolFilter
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"

struct http_base_protocol_filter
{
    IHttpBaseProtocolFilter IHttpBaseProtocolFilter_iface;
    IHttpBaseProtocolFilter2 IHttpBaseProtocolFilter2_iface;
    IHttpBaseProtocolFilter3 IHttpBaseProtocolFilter3_iface;
    IHttpBaseProtocolFilter4 IHttpBaseProtocolFilter4_iface;
    IHttpBaseProtocolFilter5 IHttpBaseProtocolFilter5_iface;
    IHttpFilter IHttpFilter_iface;
    IClosable IClosable_iface;
    LONG ref;

    SRWLOCK lock;
    IHttpCacheControl *cache;
    boolean allow_auto_redirect;
    boolean allow_ui;
    boolean automatic_decompression;
    boolean use_proxy;
    UINT32 max_connections;
    HttpVersion max_version;
    HttpCookieUsageBehavior cookie_usage;
};

static inline struct http_base_protocol_filter *impl_from_IHttpBaseProtocolFilter( IHttpBaseProtocolFilter *iface )
{
    return CONTAINING_RECORD( iface, struct http_base_protocol_filter, IHttpBaseProtocolFilter_iface );
}

static HRESULT WINAPI filter_QueryInterface( IHttpBaseProtocolFilter *iface, REFIID iid, void **out )
{
    struct http_base_protocol_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter ))
        *out = &impl->IHttpBaseProtocolFilter_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter2 ))
        *out = &impl->IHttpBaseProtocolFilter2_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter3 ))
        *out = &impl->IHttpBaseProtocolFilter3_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter4 ))
        *out = &impl->IHttpBaseProtocolFilter4_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter5 ))
        *out = &impl->IHttpBaseProtocolFilter5_iface;
    else if (IsEqualGUID( iid, &IID_IHttpFilter ))
        *out = &impl->IHttpFilter_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;

    if (!*out) return E_NOINTERFACE;
    IHttpBaseProtocolFilter_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI filter_AddRef( IHttpBaseProtocolFilter *iface )
{
    struct http_base_protocol_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );

    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI filter_Release( IHttpBaseProtocolFilter *iface )
{
    struct http_base_protocol_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->cache) IHttpCacheControl_Release( impl->cache );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI filter_GetIids( IHttpBaseProtocolFilter *iface, ULONG *count, IID **iids )
{
    static const IID *const interfaces[] =
    {
        &IID_IHttpBaseProtocolFilter, &IID_IHttpBaseProtocolFilter2, &IID_IHttpBaseProtocolFilter3,
        &IID_IHttpBaseProtocolFilter4, &IID_IHttpBaseProtocolFilter5, &IID_IHttpFilter, &IID_IClosable,
    };
    unsigned int i;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( ARRAY_SIZE(interfaces) * sizeof(**iids) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(interfaces); ++i) (*iids)[i] = *interfaces[i];
    *count = ARRAY_SIZE(interfaces);
    return S_OK;
}

static HRESULT WINAPI filter_GetRuntimeClassName( IHttpBaseProtocolFilter *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter) - 1, name );
}

static HRESULT WINAPI filter_GetTrustLevel( IHttpBaseProtocolFilter *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

DEFINE_IINSPECTABLE( filter2, IHttpBaseProtocolFilter2, struct http_base_protocol_filter, IHttpBaseProtocolFilter_iface )
DEFINE_IINSPECTABLE( filter3, IHttpBaseProtocolFilter3, struct http_base_protocol_filter, IHttpBaseProtocolFilter_iface )
DEFINE_IINSPECTABLE( filter4, IHttpBaseProtocolFilter4, struct http_base_protocol_filter, IHttpBaseProtocolFilter_iface )
DEFINE_IINSPECTABLE( filter5, IHttpBaseProtocolFilter5, struct http_base_protocol_filter, IHttpBaseProtocolFilter_iface )
DEFINE_IINSPECTABLE( http_filter, IHttpFilter, struct http_base_protocol_filter, IHttpBaseProtocolFilter_iface )
DEFINE_IINSPECTABLE( filter_closable, IClosable, struct http_base_protocol_filter, IHttpBaseProtocolFilter_iface )

/* The cache pointer also records whether Close has released the filter's
 * resources. Keep the state check and property access in the same lock. */
#define DEFINE_FILTER_PROPERTY( prefix, iface_type, name, type, field, valid )                    \
    static HRESULT WINAPI prefix##_get_##name( iface_type *iface, type *value )                    \
    {                                                                                             \
        struct http_base_protocol_filter *impl = impl_from_##iface_type( iface );                 \
        HRESULT hr = RO_E_CLOSED;                                                                 \
                                                                                                  \
        if (!value) return E_POINTER;                                                             \
        AcquireSRWLockShared( &impl->lock );                                                       \
        if (impl->cache)                                                                          \
        {                                                                                         \
            *value = impl->field;                                                                 \
            hr = S_OK;                                                                            \
        }                                                                                         \
        ReleaseSRWLockShared( &impl->lock );                                                       \
        return hr;                                                                                \
    }                                                                                             \
    static HRESULT WINAPI prefix##_put_##name( iface_type *iface, type value )                     \
    {                                                                                             \
        struct http_base_protocol_filter *impl = impl_from_##iface_type( iface );                 \
        HRESULT hr = RO_E_CLOSED;                                                                 \
                                                                                                  \
        if (!(valid)) return E_INVALIDARG;                                                        \
        AcquireSRWLockExclusive( &impl->lock );                                                    \
        if (impl->cache)                                                                          \
        {                                                                                         \
            impl->field = value;                                                                  \
            hr = S_OK;                                                                            \
        }                                                                                         \
        ReleaseSRWLockExclusive( &impl->lock );                                                    \
        return hr;                                                                                \
    }

DEFINE_FILTER_PROPERTY( filter, IHttpBaseProtocolFilter, AllowAutoRedirect, boolean, allow_auto_redirect, TRUE )
DEFINE_FILTER_PROPERTY( filter, IHttpBaseProtocolFilter, AllowUI, boolean, allow_ui, TRUE )
DEFINE_FILTER_PROPERTY( filter, IHttpBaseProtocolFilter, AutomaticDecompression, boolean, automatic_decompression, TRUE )
DEFINE_FILTER_PROPERTY( filter, IHttpBaseProtocolFilter, UseProxy, boolean, use_proxy, TRUE )
DEFINE_FILTER_PROPERTY( filter, IHttpBaseProtocolFilter, MaxConnectionsPerServer, UINT32, max_connections, value != 0 )
DEFINE_FILTER_PROPERTY( filter2, IHttpBaseProtocolFilter2, MaxVersion, HttpVersion, max_version,
                        value >= HttpVersion_Http10 && value <= HttpVersion_Http20 )
DEFINE_FILTER_PROPERTY( filter3, IHttpBaseProtocolFilter3, CookieUsageBehavior, HttpCookieUsageBehavior, cookie_usage,
                        value == HttpCookieUsageBehavior_Default || value == HttpCookieUsageBehavior_NoCookies )

#undef DEFINE_FILTER_PROPERTY

static HRESULT WINAPI filter_get_CacheControl( IHttpBaseProtocolFilter *iface, IHttpCacheControl **value )
{
    struct http_base_protocol_filter *impl = impl_from_IHttpBaseProtocolFilter( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->cache;
    if (*value) IHttpCacheControl_AddRef( *value );
    ReleaseSRWLockShared( &impl->lock );

    return *value ? S_OK : RO_E_CLOSED;
}

#define DEFINE_UNSUPPORTED_GETTER( prefix, iface_type, method, type, empty )                       \
    static HRESULT WINAPI prefix##_get_##method( iface_type *iface, type *value )                  \
    {                                                                                             \
        if (!value) return E_POINTER;                                                             \
        *value = empty;                                                                           \
        return E_NOTIMPL;                                                                         \
    }

DEFINE_UNSUPPORTED_GETTER( filter, IHttpBaseProtocolFilter, CookieManager, __x_ABI_CWindows_CWeb_CHttp_CIHttpCookieManager *, NULL )
DEFINE_UNSUPPORTED_GETTER( filter, IHttpBaseProtocolFilter, ClientCertificate,
                           __x_ABI_CWindows_CSecurity_CCryptography_CCertificates_CICertificate *, NULL )
DEFINE_UNSUPPORTED_GETTER( filter, IHttpBaseProtocolFilter, IgnorableServerCertificateErrors, __FIVector_1_ChainValidationResult *, NULL )
DEFINE_UNSUPPORTED_GETTER( filter, IHttpBaseProtocolFilter, ProxyCredential,
                           __x_ABI_CWindows_CSecurity_CCredentials_CIPasswordCredential *, NULL )
DEFINE_UNSUPPORTED_GETTER( filter, IHttpBaseProtocolFilter, ServerCredential,
                           __x_ABI_CWindows_CSecurity_CCredentials_CIPasswordCredential *, NULL )
DEFINE_UNSUPPORTED_GETTER( filter5, IHttpBaseProtocolFilter5, User, __x_ABI_CWindows_CSystem_CIUser *, NULL )

#undef DEFINE_UNSUPPORTED_GETTER

static HRESULT WINAPI filter_put_ClientCertificate( IHttpBaseProtocolFilter *iface,
        __x_ABI_CWindows_CSecurity_CCryptography_CCertificates_CICertificate *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI filter_put_ProxyCredential( IHttpBaseProtocolFilter *iface,
        __x_ABI_CWindows_CSecurity_CCredentials_CIPasswordCredential *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI filter_put_ServerCredential( IHttpBaseProtocolFilter *iface,
        __x_ABI_CWindows_CSecurity_CCredentials_CIPasswordCredential *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI filter4_add_ServerCustomValidationRequested( IHttpBaseProtocolFilter4 *iface,
        __FITypedEventHandler_2_Windows__CWeb__CHttp__CFilters__CHttpBaseProtocolFilter_Windows__CWeb__CHttp__CFilters__CHttpServerCustomValidationRequestedEventArgs *handler,
        EventRegistrationToken *token )
{
    if (!token) return E_POINTER;
    token->value = 0;
    return E_NOTIMPL;
}

static HRESULT WINAPI filter4_remove_ServerCustomValidationRequested( IHttpBaseProtocolFilter4 *iface,
        EventRegistrationToken token )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI filter4_ClearAuthenticationCache( IHttpBaseProtocolFilter4 *iface )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI http_filter_SendRequestAsync( IHttpFilter *iface, IHttpRequestMessage *request,
        __FIAsyncOperationWithProgress_2_Windows__CWeb__CHttp__CHttpResponseMessage_HttpProgress **operation )
{
    if (!operation) return E_POINTER;
    *operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI filter_closable_Close( IClosable *iface )
{
    struct http_base_protocol_filter *impl = impl_from_IClosable( iface );
    IHttpCacheControl *cache;

    AcquireSRWLockExclusive( &impl->lock );
    cache = impl->cache;
    impl->cache = NULL;
    ReleaseSRWLockExclusive( &impl->lock );
    if (cache) IHttpCacheControl_Release( cache );
    return S_OK;
}

static const IHttpBaseProtocolFilterVtbl filter_vtbl =
{
    filter_QueryInterface,
    filter_AddRef,
    filter_Release,
    filter_GetIids,
    filter_GetRuntimeClassName,
    filter_GetTrustLevel,
    filter_get_AllowAutoRedirect,
    filter_put_AllowAutoRedirect,
    filter_get_AllowUI,
    filter_put_AllowUI,
    filter_get_AutomaticDecompression,
    filter_put_AutomaticDecompression,
    filter_get_CacheControl,
    filter_get_CookieManager,
    filter_get_ClientCertificate,
    filter_put_ClientCertificate,
    filter_get_IgnorableServerCertificateErrors,
    filter_get_MaxConnectionsPerServer,
    filter_put_MaxConnectionsPerServer,
    filter_get_ProxyCredential,
    filter_put_ProxyCredential,
    filter_get_ServerCredential,
    filter_put_ServerCredential,
    filter_get_UseProxy,
    filter_put_UseProxy,
};

static const IHttpBaseProtocolFilter2Vtbl filter2_vtbl =
{
    filter2_QueryInterface,
    filter2_AddRef,
    filter2_Release,
    filter2_GetIids,
    filter2_GetRuntimeClassName,
    filter2_GetTrustLevel,
    filter2_get_MaxVersion,
    filter2_put_MaxVersion,
};

static const IHttpBaseProtocolFilter3Vtbl filter3_vtbl =
{
    filter3_QueryInterface,
    filter3_AddRef,
    filter3_Release,
    filter3_GetIids,
    filter3_GetRuntimeClassName,
    filter3_GetTrustLevel,
    filter3_get_CookieUsageBehavior,
    filter3_put_CookieUsageBehavior,
};

static const IHttpBaseProtocolFilter4Vtbl filter4_vtbl =
{
    filter4_QueryInterface,
    filter4_AddRef,
    filter4_Release,
    filter4_GetIids,
    filter4_GetRuntimeClassName,
    filter4_GetTrustLevel,
    filter4_add_ServerCustomValidationRequested,
    filter4_remove_ServerCustomValidationRequested,
    filter4_ClearAuthenticationCache,
};

static const IHttpBaseProtocolFilter5Vtbl filter5_vtbl =
{
    filter5_QueryInterface,
    filter5_AddRef,
    filter5_Release,
    filter5_GetIids,
    filter5_GetRuntimeClassName,
    filter5_GetTrustLevel,
    filter5_get_User,
};

static const IHttpFilterVtbl http_filter_vtbl =
{
    http_filter_QueryInterface,
    http_filter_AddRef,
    http_filter_Release,
    http_filter_GetIids,
    http_filter_GetRuntimeClassName,
    http_filter_GetTrustLevel,
    http_filter_SendRequestAsync,
};

static const IClosableVtbl filter_closable_vtbl =
{
    filter_closable_QueryInterface,
    filter_closable_AddRef,
    filter_closable_Release,
    filter_closable_GetIids,
    filter_closable_GetRuntimeClassName,
    filter_closable_GetTrustLevel,
    filter_closable_Close,
};

HRESULT http_base_protocol_filter_create( IHttpBaseProtocolFilter **out )
{
    struct http_base_protocol_filter *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = http_cache_control_create( &impl->cache )))
    {
        free( impl );
        return hr;
    }

    impl->IHttpBaseProtocolFilter_iface.lpVtbl = &filter_vtbl;
    impl->IHttpBaseProtocolFilter2_iface.lpVtbl = &filter2_vtbl;
    impl->IHttpBaseProtocolFilter3_iface.lpVtbl = &filter3_vtbl;
    impl->IHttpBaseProtocolFilter4_iface.lpVtbl = &filter4_vtbl;
    impl->IHttpBaseProtocolFilter5_iface.lpVtbl = &filter5_vtbl;
    impl->IHttpFilter_iface.lpVtbl = &http_filter_vtbl;
    impl->IClosable_iface.lpVtbl = &filter_closable_vtbl;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    impl->allow_auto_redirect = TRUE;
    impl->allow_ui = TRUE;
    impl->automatic_decompression = TRUE;
    impl->use_proxy = TRUE;
    impl->max_connections = 6;
    impl->max_version = HttpVersion_Http20;
    impl->cookie_usage = HttpCookieUsageBehavior_Default;
    *out = &impl->IHttpBaseProtocolFilter_iface;
    return S_OK;
}

static LONG factory_ref = 1;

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
    return InterlockedIncrement( &factory_ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &factory_ref );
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
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter) - 1, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    IHttpBaseProtocolFilter *filter;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (SUCCEEDED(hr = http_base_protocol_filter_create( &filter ))) *out = (IInspectable *)filter;
    return hr;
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

static IActivationFactory factory = { &factory_vtbl };
IActivationFactory *http_base_protocol_filter_factory = &factory;
