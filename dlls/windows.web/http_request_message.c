/* Windows.Web.Http.HttpRequestMessage
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"

typedef __x_ABI_CWindows_CWeb_CHttp_CIHttpContent http_content;

struct transport_information
{
    IHttpTransportInformation IHttpTransportInformation_iface;
    IStringable IStringable_iface;
    LONG ref;
};

static inline struct transport_information *transport_from_IHttpTransportInformation(
        IHttpTransportInformation *iface )
{
    return CONTAINING_RECORD( iface, struct transport_information, IHttpTransportInformation_iface );
}

static HRESULT WINAPI transport_QueryInterface( IHttpTransportInformation *iface, REFIID iid, void **out )
{
    struct transport_information *impl = transport_from_IHttpTransportInformation( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IHttpTransportInformation ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else return E_NOINTERFACE;

    IHttpTransportInformation_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI transport_AddRef( IHttpTransportInformation *iface )
{
    return InterlockedIncrement( &transport_from_IHttpTransportInformation( iface )->ref );
}

static ULONG WINAPI transport_Release( IHttpTransportInformation *iface )
{
    struct transport_information *impl = transport_from_IHttpTransportInformation( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI transport_GetIids( IHttpTransportInformation *iface, ULONG *count, IID **iids )
{
    static const IID *const interfaces[] = {&IID_IHttpTransportInformation, &IID_IStringable};
    unsigned int i;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) * ARRAY_SIZE(interfaces) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(interfaces); ++i) (*iids)[i] = *interfaces[i];
    *count = ARRAY_SIZE(interfaces);
    return S_OK;
}

static HRESULT WINAPI transport_GetRuntimeClassName( IHttpTransportInformation *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpTransportInformation,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpTransportInformation) - 1,
                                name );
}

static HRESULT WINAPI transport_GetTrustLevel( IHttpTransportInformation *iface,
                                                TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI transport_get_ServerCertificate( IHttpTransportInformation *iface,
        ICertificate **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI transport_get_ServerCertificateErrorSeverity( IHttpTransportInformation *iface,
        SocketSslErrorSeverity *value )
{
    if (!value) return E_POINTER;
    *value = SocketSslErrorSeverity_None;
    return S_OK;
}

static HRESULT WINAPI transport_get_ServerCertificateErrors( IHttpTransportInformation *iface,
        __FIVectorView_1_ChainValidationResult **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI transport_get_ServerIntermediateCertificates( IHttpTransportInformation *iface,
        __FIVectorView_1_Windows__CSecurity__CCryptography__CCertificates__CCertificate **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static const IHttpTransportInformationVtbl transport_vtbl =
{
    transport_QueryInterface,
    transport_AddRef,
    transport_Release,
    transport_GetIids,
    transport_GetRuntimeClassName,
    transport_GetTrustLevel,
    transport_get_ServerCertificate,
    transport_get_ServerCertificateErrorSeverity,
    transport_get_ServerCertificateErrors,
    transport_get_ServerIntermediateCertificates,
};

DEFINE_IINSPECTABLE_( transport_stringable, IStringable, struct transport_information,
                      impl_from_transport_stringable, IStringable_iface,
                      &impl->IHttpTransportInformation_iface )

static HRESULT WINAPI transport_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct transport_information *impl = impl_from_transport_stringable( iface );
    return transport_GetRuntimeClassName( &impl->IHttpTransportInformation_iface, value );
}

static const IStringableVtbl transport_stringable_vtbl =
{
    transport_stringable_QueryInterface,
    transport_stringable_AddRef,
    transport_stringable_Release,
    transport_stringable_GetIids,
    transport_stringable_GetRuntimeClassName,
    transport_stringable_GetTrustLevel,
    transport_stringable_ToString,
};

static HRESULT transport_information_create( IHttpTransportInformation **out )
{
    struct transport_information *impl;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpTransportInformation_iface.lpVtbl = &transport_vtbl;
    impl->IStringable_iface.lpVtbl = &transport_stringable_vtbl;
    impl->ref = 1;
    *out = &impl->IHttpTransportInformation_iface;
    return S_OK;
}

struct http_request_message
{
    IHttpRequestMessage IHttpRequestMessage_iface;
    IHttpRequestMessage2 IHttpRequestMessage2_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    SRWLOCK lock;
    http_content *content;
    IHttpRequestHeaderCollection *headers;
    IHttpMethod *method;
    IMap_HSTRING_IInspectable *properties;
    IUriRuntimeClass *uri;
    IHttpTransportInformation *transport;
    HSTRING privacy_annotation;
};

static inline struct http_request_message *impl_from_IHttpRequestMessage( IHttpRequestMessage *iface )
{
    return CONTAINING_RECORD( iface, struct http_request_message, IHttpRequestMessage_iface );
}

static HRESULT WINAPI request_QueryInterface( IHttpRequestMessage *iface, REFIID iid, void **out )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IHttpRequestMessage ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHttpRequestMessage2 ))
        *out = &impl->IHttpRequestMessage2_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else return E_NOINTERFACE;

    IHttpRequestMessage_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI request_AddRef( IHttpRequestMessage *iface )
{
    return InterlockedIncrement( &impl_from_IHttpRequestMessage( iface )->ref );
}

static ULONG WINAPI request_Release( IHttpRequestMessage *iface )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->content) IInspectable_Release( (IInspectable *)impl->content );
        if (impl->headers) IHttpRequestHeaderCollection_Release( impl->headers );
        if (impl->method) IHttpMethod_Release( impl->method );
        if (impl->properties) IMap_HSTRING_IInspectable_Release( impl->properties );
        if (impl->uri) IUriRuntimeClass_Release( impl->uri );
        if (impl->transport) IHttpTransportInformation_Release( impl->transport );
        WindowsDeleteString( impl->privacy_annotation );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI request_GetIids( IHttpRequestMessage *iface, ULONG *count, IID **iids )
{
    static const IID *const interfaces[] =
    {
        &IID_IHttpRequestMessage, &IID_IHttpRequestMessage2, &IID_IClosable, &IID_IStringable,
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

static HRESULT WINAPI request_GetRuntimeClassName( IHttpRequestMessage *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpRequestMessage,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpRequestMessage) - 1,
                                name );
}

static HRESULT WINAPI request_GetTrustLevel( IHttpRequestMessage *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI request_get_Content( IHttpRequestMessage *iface, http_content **value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->content;
    if (*value) IInspectable_AddRef( (IInspectable *)*value );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI request_put_Content( IHttpRequestMessage *iface, http_content *value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );
    http_content *old;

    if (value) IInspectable_AddRef( (IInspectable *)value );
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->content;
    impl->content = value;
    ReleaseSRWLockExclusive( &impl->lock );
    if (old) IInspectable_Release( (IInspectable *)old );
    return S_OK;
}

static HRESULT WINAPI request_get_Headers( IHttpRequestMessage *iface,
        IHttpRequestHeaderCollection **value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );

    if (!value) return E_POINTER;
    *value = impl->headers;
    IHttpRequestHeaderCollection_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI request_get_Method( IHttpRequestMessage *iface, IHttpMethod **value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->method;
    IHttpMethod_AddRef( *value );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI request_put_Method( IHttpRequestMessage *iface, IHttpMethod *value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );
    IHttpMethod *old;

    if (!value) return E_POINTER;
    IHttpMethod_AddRef( value );
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->method;
    impl->method = value;
    ReleaseSRWLockExclusive( &impl->lock );
    IHttpMethod_Release( old );
    return S_OK;
}

static HRESULT WINAPI request_get_Properties( IHttpRequestMessage *iface,
        IMap_HSTRING_IInspectable **value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );

    if (!value) return E_POINTER;
    *value = impl->properties;
    IMap_HSTRING_IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI request_get_RequestUri( IHttpRequestMessage *iface, IUriRuntimeClass **value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->uri;
    if (*value) IUriRuntimeClass_AddRef( *value );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI request_put_RequestUri( IHttpRequestMessage *iface, IUriRuntimeClass *value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );
    IUriRuntimeClass *old;

    if (!value) return E_POINTER;
    IUriRuntimeClass_AddRef( value );
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->uri;
    impl->uri = value;
    ReleaseSRWLockExclusive( &impl->lock );
    if (old) IUriRuntimeClass_Release( old );
    return S_OK;
}

static HRESULT WINAPI request_get_TransportInformation( IHttpRequestMessage *iface,
        IHttpTransportInformation **value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage( iface );

    if (!value) return E_POINTER;
    *value = impl->transport;
    IHttpTransportInformation_AddRef( *value );
    return S_OK;
}

static const IHttpRequestMessageVtbl request_vtbl =
{
    request_QueryInterface,
    request_AddRef,
    request_Release,
    request_GetIids,
    request_GetRuntimeClassName,
    request_GetTrustLevel,
    request_get_Content,
    request_put_Content,
    request_get_Headers,
    request_get_Method,
    request_put_Method,
    request_get_Properties,
    request_get_RequestUri,
    request_put_RequestUri,
    request_get_TransportInformation,
};

DEFINE_IINSPECTABLE( request2, IHttpRequestMessage2, struct http_request_message,
                     IHttpRequestMessage_iface )
DEFINE_IINSPECTABLE( request_closable, IClosable, struct http_request_message,
                     IHttpRequestMessage_iface )
DEFINE_IINSPECTABLE_( request_stringable, IStringable, struct http_request_message,
                      impl_from_request_stringable, IStringable_iface,
                      &impl->IHttpRequestMessage_iface )

static HRESULT WINAPI request2_get_PrivacyAnnotation( IHttpRequestMessage2 *iface, HSTRING *value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage2( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = WindowsDuplicateString( impl->privacy_annotation, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI request2_put_PrivacyAnnotation( IHttpRequestMessage2 *iface, HSTRING value )
{
    struct http_request_message *impl = impl_from_IHttpRequestMessage2( iface );
    HSTRING copy, old;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->privacy_annotation;
    impl->privacy_annotation = copy;
    ReleaseSRWLockExclusive( &impl->lock );
    WindowsDeleteString( old );
    return S_OK;
}

static const IHttpRequestMessage2Vtbl request2_vtbl =
{
    request2_QueryInterface,
    request2_AddRef,
    request2_Release,
    request2_GetIids,
    request2_GetRuntimeClassName,
    request2_GetTrustLevel,
    request2_get_PrivacyAnnotation,
    request2_put_PrivacyAnnotation,
};

static HRESULT WINAPI request_closable_Close( IClosable *iface )
{
    return S_OK;
}

static const IClosableVtbl request_closable_vtbl =
{
    request_closable_QueryInterface,
    request_closable_AddRef,
    request_closable_Release,
    request_closable_GetIids,
    request_closable_GetRuntimeClassName,
    request_closable_GetTrustLevel,
    request_closable_Close,
};

static HRESULT WINAPI request_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct http_request_message *impl = impl_from_request_stringable( iface );
    return request_GetRuntimeClassName( &impl->IHttpRequestMessage_iface, value );
}

static const IStringableVtbl request_stringable_vtbl =
{
    request_stringable_QueryInterface,
    request_stringable_AddRef,
    request_stringable_Release,
    request_stringable_GetIids,
    request_stringable_GetRuntimeClassName,
    request_stringable_GetTrustLevel,
    request_stringable_ToString,
};

static HRESULT create_property_map( IMap_HSTRING_IInspectable **out )
{
    IInspectable *inspectable = NULL;
    HSTRING_HEADER header;
    HSTRING class_name;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = WindowsCreateStringReference( RuntimeClass_Windows_Foundation_Collections_PropertySet,
            ARRAY_SIZE(RuntimeClass_Windows_Foundation_Collections_PropertySet) - 1, &header, &class_name )))
        return hr;
    if (FAILED(hr = RoActivateInstance( class_name, &inspectable ))) return hr;
    hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)out );
    IInspectable_Release( inspectable );
    return hr;
}

static HRESULT request_create( IHttpMethod *method, IUriRuntimeClass *uri,
                               IHttpRequestMessage **out )
{
    struct http_request_message *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!method) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IHttpRequestMessage_iface.lpVtbl = &request_vtbl;
    impl->IHttpRequestMessage2_iface.lpVtbl = &request2_vtbl;
    impl->IClosable_iface.lpVtbl = &request_closable_vtbl;
    impl->IStringable_iface.lpVtbl = &request_stringable_vtbl;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    IHttpMethod_AddRef( method );
    impl->method = method;
    if (uri)
    {
        IUriRuntimeClass_AddRef( uri );
        impl->uri = uri;
    }

    if (FAILED(hr = http_request_headers_create( &impl->headers )) ||
        FAILED(hr = create_property_map( &impl->properties )) ||
        FAILED(hr = transport_information_create( &impl->transport )))
    {
        IHttpRequestMessage_Release( &impl->IHttpRequestMessage_iface );
        return hr;
    }

    *out = &impl->IHttpRequestMessage_iface;
    return S_OK;
}

struct request_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpRequestMessageFactory IHttpRequestMessageFactory_iface;
    LONG ref;
};

static inline struct request_factory *factory_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct request_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct request_factory *impl = factory_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHttpRequestMessageFactory ))
        *out = &impl->IHttpRequestMessageFactory_iface;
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
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IHttpRequestMessageFactory;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return request_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    return request_GetTrustLevel( NULL, trust_level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    IHttpRequestMessage *request;
    IHttpMethod *method;
    HSTRING_HEADER header;
    HSTRING get;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = WindowsCreateStringReference( L"GET", 3, &header, &get ))) return hr;
    if (FAILED(hr = http_method_create( get, &method ))) return hr;
    hr = request_create( method, NULL, &request );
    IHttpMethod_Release( method );
    if (SUCCEEDED(hr)) *out = (IInspectable *)request;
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

DEFINE_IINSPECTABLE( factory_constructor, IHttpRequestMessageFactory, struct request_factory,
                     IActivationFactory_iface )

static HRESULT WINAPI factory_constructor_Create( IHttpRequestMessageFactory *iface,
        IHttpMethod *method, IUriRuntimeClass *uri, IHttpRequestMessage **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!method || !uri) return E_POINTER;
    return request_create( method, uri, out );
}

static const IHttpRequestMessageFactoryVtbl factory_constructor_vtbl =
{
    factory_constructor_QueryInterface,
    factory_constructor_AddRef,
    factory_constructor_Release,
    factory_constructor_GetIids,
    factory_constructor_GetRuntimeClassName,
    factory_constructor_GetTrustLevel,
    factory_constructor_Create,
};

static struct request_factory singleton =
{
    { &factory_vtbl },
    { &factory_constructor_vtbl },
    1,
};

IActivationFactory *http_request_message_factory = &singleton.IActivationFactory_iface;
