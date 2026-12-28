/* Windows.Web.Http.HttpClient
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"
#include "weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

/* The filter pointer is immutable and owned until the last strong reference. */
struct http_client
{
    IHttpClient IHttpClient_iface;
    IHttpClient2 IHttpClient2_iface;
    IHttpClient3 IHttpClient3_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    struct weak_reference_source weak_reference_source;
    IHttpFilter *filter;
    BOOL agile;
    LONG closed;
};

static inline struct http_client *impl_from_IHttpClient( IHttpClient *iface )
{
    return CONTAINING_RECORD( iface, struct http_client, IHttpClient_iface );
}

static HRESULT WINAPI client_QueryInterface( IHttpClient *iface, REFIID iid, void **out )
{
    struct http_client *impl = impl_from_IHttpClient( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IHttpClient ) || (impl->agile && IsEqualGUID( iid, &IID_IAgileObject )))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHttpClient2 ))
        *out = &impl->IHttpClient2_iface;
    else if (IsEqualGUID( iid, &IID_IHttpClient3 ))
        *out = &impl->IHttpClient3_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;

    IHttpClient_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI client_AddRef( IHttpClient *iface )
{
    struct http_client *impl = impl_from_IHttpClient( iface );
    return weak_reference_strong_add_ref( &impl->weak_reference_source );
}

static ULONG WINAPI client_Release( IHttpClient *iface )
{
    struct http_client *impl = impl_from_IHttpClient( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        IHttpFilter_Release( impl->filter );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI client_GetIids( IHttpClient *iface, ULONG *count, IID **iids )
{
    static const IID *const interfaces[] =
    {
        &IID_IHttpClient, &IID_IHttpClient2, &IID_IHttpClient3, &IID_IClosable, &IID_IStringable,
    };
    unsigned int i;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) * ARRAY_SIZE(interfaces) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(interfaces); ++i) (*iids)[i] = *interfaces[i];
    *count = ARRAY_SIZE(interfaces);
    return S_OK;
}

static HRESULT WINAPI client_GetRuntimeClassName( IHttpClient *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpClient,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpClient) - 1, name );
}

static HRESULT WINAPI client_GetTrustLevel( IHttpClient *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

DEFINE_IINSPECTABLE( client2, IHttpClient2, struct http_client, IHttpClient_iface )
DEFINE_IINSPECTABLE( client3, IHttpClient3, struct http_client, IHttpClient_iface )
DEFINE_IINSPECTABLE( client_closable, IClosable, struct http_client, IHttpClient_iface )
DEFINE_IINSPECTABLE( client_stringable, IStringable, struct http_client, IHttpClient_iface )

static HRESULT WINAPI client_closable_Close( IClosable *iface )
{
    struct http_client *impl = impl_from_IClosable( iface );
    IClosable *closable;
    HRESULT hr;

    /* Claim the close before calling the supplied object, which may reenter. */
    if (InterlockedExchange( &impl->closed, TRUE )) return S_OK;

    if (FAILED(hr = IHttpFilter_QueryInterface( impl->filter, &IID_IClosable, (void **)&closable ))) return hr;
    hr = IClosable_Close( closable );
    IClosable_Release( closable );
    return hr;
}

static HRESULT WINAPI client_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct http_client *impl = impl_from_IStringable( iface );
    return client_GetRuntimeClassName( &impl->IHttpClient_iface, value );
}

typedef __FIAsyncOperationWithProgress_2_Windows__CWeb__CHttp__CHttpResponseMessage_HttpProgress response_operation;
typedef __FIAsyncOperationWithProgress_2_Windows__CWeb__CHttp__CHttpRequestResult_HttpProgress request_result_operation;

typedef __x_ABI_CWindows_CWeb_CHttp_CIHttpContent http_content;
typedef __x_ABI_CWindows_CWeb_CHttp_CHeaders_CIHttpRequestHeaderCollection request_headers;

#define CLIENT_UNSUPPORTED( prefix, method, type, ... )                            \
    static HRESULT WINAPI prefix##_##method( type *iface, __VA_ARGS__ )            \
    {                                                                              \
        FIXME( "iface %p, value %p " #method " stub!\n", iface, value );           \
        if (!value) return E_POINTER;                                              \
        *value = NULL;                                                             \
        return E_NOTIMPL;                                                          \
    }

CLIENT_UNSUPPORTED( client, DeleteAsync, IHttpClient,
                    IUriRuntimeClass *uri, response_operation **value )
CLIENT_UNSUPPORTED( client, GetAsync, IHttpClient,
                    IUriRuntimeClass *uri, response_operation **value )
CLIENT_UNSUPPORTED( client, GetWithOptionAsync, IHttpClient,
                    IUriRuntimeClass *uri, HttpCompletionOption option, response_operation **value )
CLIENT_UNSUPPORTED( client, GetBufferAsync, IHttpClient,
                    IUriRuntimeClass *uri, __FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_HttpProgress **value )
CLIENT_UNSUPPORTED( client, GetInputStreamAsync, IHttpClient,
                    IUriRuntimeClass *uri, __FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIInputStream_HttpProgress **value )
CLIENT_UNSUPPORTED( client, GetStringAsync, IHttpClient,
                    IUriRuntimeClass *uri, __FIAsyncOperationWithProgress_2_HSTRING_HttpProgress **value )
CLIENT_UNSUPPORTED( client, PostAsync, IHttpClient,
                    IUriRuntimeClass *uri, http_content *content, response_operation **value )
CLIENT_UNSUPPORTED( client, PutAsync, IHttpClient,
                    IUriRuntimeClass *uri, http_content *content, response_operation **value )
CLIENT_UNSUPPORTED( client, SendRequestWithOptionAsync, IHttpClient,
                    IHttpRequestMessage *request, HttpCompletionOption option, response_operation **value )
CLIENT_UNSUPPORTED( client, get_DefaultRequestHeaders, IHttpClient,
                    request_headers **value )

CLIENT_UNSUPPORTED( client2, TryDeleteAsync, IHttpClient2,
                    IUriRuntimeClass *uri, request_result_operation **value )
CLIENT_UNSUPPORTED( client2, TryGetAsync, IHttpClient2,
                    IUriRuntimeClass *uri, request_result_operation **value )
CLIENT_UNSUPPORTED( client2, TryGetAsync2, IHttpClient2,
                    IUriRuntimeClass *uri, HttpCompletionOption option, request_result_operation **value )
CLIENT_UNSUPPORTED( client2, TryGetBufferAsync, IHttpClient2,
                    IUriRuntimeClass *uri, __FIAsyncOperationWithProgress_2_Windows__CWeb__CHttp__CHttpGetBufferResult_HttpProgress **value )
CLIENT_UNSUPPORTED( client2, TryGetInputStreamAsync, IHttpClient2,
                    IUriRuntimeClass *uri, __FIAsyncOperationWithProgress_2_Windows__CWeb__CHttp__CHttpGetInputStreamResult_HttpProgress **value )
CLIENT_UNSUPPORTED( client2, TryGetStringAsync, IHttpClient2,
                    IUriRuntimeClass *uri, __FIAsyncOperationWithProgress_2_Windows__CWeb__CHttp__CHttpGetStringResult_HttpProgress **value )
CLIENT_UNSUPPORTED( client2, TryPostAsync, IHttpClient2,
                    IUriRuntimeClass *uri, http_content *content, request_result_operation **value )
CLIENT_UNSUPPORTED( client2, TryPutAsync, IHttpClient2,
                    IUriRuntimeClass *uri, http_content *content, request_result_operation **value )

CLIENT_UNSUPPORTED( client3, get_DefaultPrivacyAnnotation, IHttpClient3,
                    HSTRING *value )

#undef CLIENT_UNSUPPORTED

static HRESULT WINAPI client_SendRequestAsync( IHttpClient *iface, IHttpRequestMessage *request, response_operation **out )
{
    struct http_client *impl = impl_from_IHttpClient( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!request) return E_INVALIDARG;
    if (InterlockedCompareExchange( &impl->closed, 0, 0 )) return RO_E_CLOSED;
    return IHttpFilter_SendRequestAsync( impl->filter, request, out );
}

static HRESULT WINAPI client2_TrySendRequestAsync( IHttpClient2 *iface, IHttpRequestMessage *request,
        request_result_operation **value )
{
    struct http_client *impl = impl_from_IHttpClient2( iface );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!request) return E_INVALIDARG;
    if (InterlockedCompareExchange( &impl->closed, 0, 0 )) return RO_E_CLOSED;
    return http_try_send( impl->filter, request, value );
}

static HRESULT WINAPI client2_TrySendRequestAsync2( IHttpClient2 *iface, IHttpRequestMessage *request,
        HttpCompletionOption option, request_result_operation **value )
{
    if (option == HttpCompletionOption_ResponseContentRead)
        return client2_TrySendRequestAsync( iface, request, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (option != HttpCompletionOption_ResponseHeadersRead) return E_INVALIDARG;
    FIXME( "ResponseHeadersRead is not supported.\n" );
    return E_NOTIMPL;
}

static HRESULT WINAPI client3_put_DefaultPrivacyAnnotation( IHttpClient3 *iface, HSTRING value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static const IHttpClientVtbl client_vtbl =
{
    client_QueryInterface,
    client_AddRef,
    client_Release,
    client_GetIids,
    client_GetRuntimeClassName,
    client_GetTrustLevel,
    client_DeleteAsync,
    client_GetAsync,
    client_GetWithOptionAsync,
    client_GetBufferAsync,
    client_GetInputStreamAsync,
    client_GetStringAsync,
    client_PostAsync,
    client_PutAsync,
    client_SendRequestAsync,
    client_SendRequestWithOptionAsync,
    client_get_DefaultRequestHeaders,
};

static const IHttpClient2Vtbl client2_vtbl =
{
    client2_QueryInterface,
    client2_AddRef,
    client2_Release,
    client2_GetIids,
    client2_GetRuntimeClassName,
    client2_GetTrustLevel,
    client2_TryDeleteAsync,
    client2_TryGetAsync,
    client2_TryGetAsync2,
    client2_TryGetBufferAsync,
    client2_TryGetInputStreamAsync,
    client2_TryGetStringAsync,
    client2_TryPostAsync,
    client2_TryPutAsync,
    client2_TrySendRequestAsync,
    client2_TrySendRequestAsync2,
};

static const IHttpClient3Vtbl client3_vtbl =
{
    client3_QueryInterface,
    client3_AddRef,
    client3_Release,
    client3_GetIids,
    client3_GetRuntimeClassName,
    client3_GetTrustLevel,
    client3_get_DefaultPrivacyAnnotation,
    client3_put_DefaultPrivacyAnnotation,
};

static const IClosableVtbl client_closable_vtbl =
{
    client_closable_QueryInterface,
    client_closable_AddRef,
    client_closable_Release,
    client_closable_GetIids,
    client_closable_GetRuntimeClassName,
    client_closable_GetTrustLevel,
    client_closable_Close,
};

static const IStringableVtbl client_stringable_vtbl =
{
    client_stringable_QueryInterface,
    client_stringable_AddRef,
    client_stringable_Release,
    client_stringable_GetIids,
    client_stringable_GetRuntimeClassName,
    client_stringable_GetTrustLevel,
    client_stringable_ToString,
};

static HRESULT client_create( IHttpFilter *filter, IHttpClient **out )
{
    struct http_client *impl;
    IUnknown *agile;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!filter) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpClient_iface.lpVtbl = &client_vtbl;
    impl->IHttpClient2_iface.lpVtbl = &client2_vtbl;
    impl->IHttpClient3_iface.lpVtbl = &client3_vtbl;
    impl->IClosable_iface.lpVtbl = &client_closable_vtbl;
    impl->IStringable_iface.lpVtbl = &client_stringable_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IHttpClient_iface )))
    {
        free( impl );
        return hr;
    }
    IHttpFilter_AddRef( filter );
    impl->filter = filter;
    /* An agile client must be able to call its filter from another apartment. */
    if (SUCCEEDED(IHttpFilter_QueryInterface( filter, &IID_IAgileObject, (void **)&agile )))
    {
        impl->agile = TRUE;
        IUnknown_Release( agile );
    }
    *out = &impl->IHttpClient_iface;
    return S_OK;
}

struct client_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpClientFactory IHttpClientFactory_iface;
    LONG ref;
};

static inline struct client_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct client_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct client_factory *impl = impl_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHttpClientFactory ))
        *out = &impl->IHttpClientFactory_iface;
    else return E_NOINTERFACE;
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct client_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct client_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IHttpClientFactory;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return client_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    return client_GetTrustLevel( NULL, trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    IHttpBaseProtocolFilter *base;
    IHttpClient *client;
    IHttpFilter *filter;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = http_base_protocol_filter_create( &base ))) return hr;
    hr = IHttpBaseProtocolFilter_QueryInterface( base, &IID_IHttpFilter, (void **)&filter );
    IHttpBaseProtocolFilter_Release( base );
    if (FAILED(hr)) return hr;
    hr = client_create( filter, &client );
    IHttpFilter_Release( filter );
    if (SUCCEEDED(hr)) *out = (IInspectable *)client;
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

DEFINE_IINSPECTABLE( factory2, IHttpClientFactory, struct client_factory, IActivationFactory_iface )

static HRESULT WINAPI factory2_Create( IHttpClientFactory *iface, IHttpFilter *filter, IHttpClient **out )
{
    return client_create( filter, out );
}

static const IHttpClientFactoryVtbl factory2_vtbl =
{
    factory2_QueryInterface,
    factory2_AddRef,
    factory2_Release,
    factory2_GetIids,
    factory2_GetRuntimeClassName,
    factory2_GetTrustLevel,
    factory2_Create,
};

static struct client_factory singleton =
{
    { &factory_vtbl },
    { &factory2_vtbl },
    1,
};

IActivationFactory *http_client_factory = &singleton.IActivationFactory_iface;
