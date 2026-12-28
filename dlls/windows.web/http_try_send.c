/*
 * WinRT HTTP request results and filter operation adapter
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"
#include "winhttp.h"

typedef IAsyncOperationWithProgress_HttpRequestResult_HttpProgress try_op;
typedef IAsyncOperationWithProgressCompletedHandler_HttpRequestResult_HttpProgress try_completed;
typedef IAsyncOperationProgressHandler_HttpRequestResult_HttpProgress try_progress;
typedef IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress response_op;
typedef IAsyncOperationWithProgressCompletedHandler_HttpResponseMessage_HttpProgress response_completed;
typedef IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress response_progress;

static HRESULT copy_iids( const IID *const *src, ULONG size, ULONG *count, IID **out )
{
    ULONG i;

    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( size * sizeof(**out) ))) return E_OUTOFMEMORY;
    for (i = 0; i < size; ++i) (*out)[i] = *src[i];
    *count = size;
    return S_OK;
}

static HRESULT make_reference( IUnknown *object, const IID *iid, IAgileReference **out )
{
    *out = NULL;
    return object ? RoGetAgileReference( AGILEREFERENCE_DEFAULT, iid, object, out ) : S_OK;
}

static IAgileReference *retain_reference( IAgileReference *reference )
{
    if (reference) IAgileReference_AddRef( reference );
    return reference;
}

static void release_reference( IAgileReference *reference )
{
    if (reference) IAgileReference_Release( reference );
}

static HRESULT inspectable_name( const WCHAR *name, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( name, wcslen( name ), out );
}

struct http_result
{
    IHttpRequestResult IHttpRequestResult_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    SRWLOCK lock;
    LONG refs;
    BOOL closed;
    HRESULT error;
    IAgileReference *request, *response;
};

static struct http_result *result_from_iface( IHttpRequestResult *iface )
{
    return CONTAINING_RECORD( iface, struct http_result, IHttpRequestResult_iface );
}

static HRESULT WINAPI result_QueryInterface( IHttpRequestResult *iface, REFIID iid, void **out )
{
    struct http_result *impl = result_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpRequestResult ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IClosable )) *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable )) *out = &impl->IStringable_iface;
    else return E_NOINTERFACE;
    InterlockedIncrement( &impl->refs );
    return S_OK;
}

static ULONG WINAPI result_AddRef( IHttpRequestResult *iface )
{
    return InterlockedIncrement( &result_from_iface( iface )->refs );
}

static ULONG WINAPI result_Release( IHttpRequestResult *iface )
{
    struct http_result *impl = result_from_iface( iface );
    ULONG refs = InterlockedDecrement( &impl->refs );

    if (!refs)
    {
        release_reference( impl->response );
        release_reference( impl->request );
        free( impl );
    }
    return refs;
}

static HRESULT WINAPI result_GetIids( IHttpRequestResult *iface, ULONG *count, IID **out )
{
    static const IID *const iids[] = {&IID_IHttpRequestResult, &IID_IClosable, &IID_IStringable};
    return copy_iids( iids, ARRAY_SIZE(iids), count, out );
}

static HRESULT WINAPI result_GetRuntimeClassName( IHttpRequestResult *iface, HSTRING *out )
{
    return inspectable_name( RuntimeClass_Windows_Web_Http_HttpRequestResult, out );
}

static HRESULT WINAPI result_GetTrustLevel( IHttpRequestResult *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT result_get_message( struct http_result *impl, BOOL response, const IID *iid, void **out )
{
    HRESULT hr = S_OK;
    IAgileReference *reference = NULL;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &impl->lock );
    if (impl->closed) hr = RO_E_CLOSED;
    else reference = retain_reference( response ? impl->response : impl->request );
    ReleaseSRWLockShared( &impl->lock );
    if (reference) hr = IAgileReference_Resolve( reference, iid, out );
    release_reference( reference );
    return hr;
}

static HRESULT WINAPI result_get_RequestMessage( IHttpRequestResult *iface, IHttpRequestMessage **out )
{
    return result_get_message( result_from_iface( iface ), FALSE, &IID_IHttpRequestMessage, (void **)out );
}

static HRESULT WINAPI result_get_ResponseMessage( IHttpRequestResult *iface, IHttpResponseMessage **out )
{
    return result_get_message( result_from_iface( iface ), TRUE, &IID_IHttpResponseMessage, (void **)out );
}

static HRESULT WINAPI result_get_ExtendedError( IHttpRequestResult *iface, HRESULT *out )
{
    struct http_result *impl = result_from_iface( iface );
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if (impl->closed) hr = RO_E_CLOSED;
    else *out = impl->error;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI result_get_Succeeded( IHttpRequestResult *iface, boolean *out )
{
    HRESULT hr, error;

    if (!out) return E_POINTER;
    if (SUCCEEDED(hr = result_get_ExtendedError( iface, &error ))) *out = SUCCEEDED(error);
    return hr;
}

DEFINE_IINSPECTABLE( result_close, IClosable, struct http_result, IHttpRequestResult_iface )
DEFINE_IINSPECTABLE( result_string, IStringable, struct http_result, IHttpRequestResult_iface )

static HRESULT WINAPI result_close_Close( IClosable *iface )
{
    struct http_result *impl = impl_from_IClosable( iface );
    IAgileReference *request, *response;

    AcquireSRWLockExclusive( &impl->lock );
    impl->closed = TRUE;
    request = impl->request;
    response = impl->response;
    impl->request = impl->response = NULL;
    ReleaseSRWLockExclusive( &impl->lock );
    release_reference( response );
    release_reference( request );
    return S_OK;
}

static HRESULT WINAPI result_string_ToString( IStringable *iface, HSTRING *out )
{
    return result_GetRuntimeClassName( &impl_from_IStringable( iface )->IHttpRequestResult_iface, out );
}

static const IHttpRequestResultVtbl result_vtbl =
{
    result_QueryInterface, result_AddRef, result_Release, result_GetIids, result_GetRuntimeClassName,
    result_GetTrustLevel, result_get_ExtendedError, result_get_RequestMessage,
    result_get_ResponseMessage, result_get_Succeeded,
};

static const IClosableVtbl result_close_vtbl =
{
    result_close_QueryInterface, result_close_AddRef, result_close_Release, result_close_GetIids,
    result_close_GetRuntimeClassName, result_close_GetTrustLevel, result_close_Close,
};

static const IStringableVtbl result_string_vtbl =
{
    result_string_QueryInterface, result_string_AddRef, result_string_Release, result_string_GetIids,
    result_string_GetRuntimeClassName, result_string_GetTrustLevel, result_string_ToString,
};

static HRESULT result_create( IAgileReference *request, IHttpResponseMessage *response, HRESULT error,
        IHttpRequestResult **out )
{
    struct http_result *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpRequestResult_iface.lpVtbl = &result_vtbl;
    impl->IClosable_iface.lpVtbl = &result_close_vtbl;
    impl->IStringable_iface.lpVtbl = &result_string_vtbl;
    impl->refs = 1;
    impl->error = error;
    impl->request = retain_reference( request );
    if (FAILED(hr = make_reference( (IUnknown *)response, &IID_IHttpResponseMessage, &impl->response )))
    {
        result_Release( &impl->IHttpRequestResult_iface );
        return hr;
    }
    *out = &impl->IHttpRequestResult_iface;
    return S_OK;
}

/* Preserve programming errors as errors, not as a failed network result. */
static BOOL is_network_error( HRESULT hr )
{
    if (SUCCEEDED(hr) || HRESULT_FACILITY(hr) != FACILITY_WIN32) return FALSE;
    switch (HRESULT_CODE(hr))
    {
    case ERROR_WINHTTP_TIMEOUT:
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
    case ERROR_WINHTTP_SECURE_FAILURE:
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_REDIRECT_FAILED:
        return TRUE;
    default:
        return FALSE;
    }
}

#define OP_CLOSED ((AsyncStatus)4)

struct try_operation
{
    try_op try_op_iface;
    IAsyncInfo IAsyncInfo_iface;
    SRWLOCK lock;
    LONG refs;
    UINT32 id;
    AsyncStatus status;
    HRESULT error;
    BOOL completion_assigned;
    IAgileReference *inner, *request, *filter, *completed, *progress;
    IHttpRequestResult *result;
};

static struct try_operation *try_from_iface( try_op *iface )
{
    return CONTAINING_RECORD( iface, struct try_operation, try_op_iface );
}

static ULONG WINAPI try_AddRef( try_op *iface )
{
    return InterlockedIncrement( &try_from_iface( iface )->refs );
}

static ULONG WINAPI try_Release( try_op *iface )
{
    struct try_operation *impl = try_from_iface( iface );
    ULONG refs = InterlockedDecrement( &impl->refs );

    if (!refs)
    {
        release_reference( impl->inner );
        release_reference( impl->completed );
        release_reference( impl->progress );
        release_reference( impl->request );
        release_reference( impl->filter );
        if (impl->result) IHttpRequestResult_Release( impl->result );
        free( impl );
    }
    return refs;
}

static HRESULT WINAPI try_QueryInterface( try_op *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgress_HttpRequestResult_HttpProgress ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo )) *out = &try_from_iface( iface )->IAsyncInfo_iface;
    else return E_NOINTERFACE;
    try_AddRef( iface );
    return S_OK;
}

static HRESULT WINAPI try_GetIids( try_op *iface, ULONG *count, IID **out )
{
    static const IID *const iids[] = {&IID_IAsyncOperationWithProgress_HttpRequestResult_HttpProgress,
            &IID_IAsyncInfo};
    return copy_iids( iids, ARRAY_SIZE(iids), count, out );
}

static HRESULT WINAPI try_GetRuntimeClassName( try_op *iface, HSTRING *out )
{
    return inspectable_name( L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpRequestResult, Windows.Web.Http.HttpProgress>", out );
}

static HRESULT WINAPI try_GetTrustLevel( try_op *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT try_get_handler( struct try_operation *impl, BOOL completed, const IID *iid, void **out )
{
    IAgileReference *reference = NULL;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &impl->lock );
    if (impl->status == OP_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else reference = retain_reference( completed ? impl->completed : impl->progress );
    ReleaseSRWLockShared( &impl->lock );
    if (reference) hr = IAgileReference_Resolve( reference, iid, out );
    release_reference( reference );
    return hr;
}

static HRESULT WINAPI try_put_Progress( try_op *iface, try_progress *handler )
{
    struct try_operation *impl = try_from_iface( iface );
    IAgileReference *reference, *old = NULL;
    HRESULT hr;

    if (FAILED(hr = make_reference( (IUnknown *)handler,
            &IID_IAsyncOperationProgressHandler_HttpRequestResult_HttpProgress, &reference ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    if (impl->status == OP_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else
    {
        old = impl->progress;
        impl->progress = reference;
        reference = NULL;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    release_reference( old );
    release_reference( reference );
    return hr;
}

static HRESULT WINAPI try_get_Progress( try_op *iface, try_progress **out )
{
    return try_get_handler( try_from_iface( iface ), FALSE,
            &IID_IAsyncOperationProgressHandler_HttpRequestResult_HttpProgress, (void **)out );
}

static void invoke_completed( try_op *iface, AsyncStatus status, IAgileReference *reference )
{
    try_completed *handler;

    if (!reference) return;
    if (SUCCEEDED(IAgileReference_Resolve( reference,
            &IID_IAsyncOperationWithProgressCompletedHandler_HttpRequestResult_HttpProgress, (void **)&handler )))
    {
        handler->lpVtbl->Invoke( handler, iface, status );
        handler->lpVtbl->Release( handler );
    }
    release_reference( reference );
}

static HRESULT WINAPI try_put_Completed( try_op *iface, try_completed *handler )
{
    struct try_operation *impl = try_from_iface( iface );
    IAgileReference *reference, *invoke = NULL;
    AsyncStatus status;
    HRESULT hr;

    if (FAILED(hr = make_reference( (IUnknown *)handler,
            &IID_IAsyncOperationWithProgressCompletedHandler_HttpRequestResult_HttpProgress, &reference ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    status = impl->status;
    if (status == OP_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->completion_assigned) hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    else
    {
        impl->completion_assigned = TRUE;
        if (status == Started) impl->completed = reference;
        else invoke = reference;
        reference = NULL;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    release_reference( reference );
    invoke_completed( iface, status, invoke );
    return hr;
}

static HRESULT WINAPI try_get_Completed( try_op *iface, try_completed **out )
{
    return try_get_handler( try_from_iface( iface ), TRUE,
            &IID_IAsyncOperationWithProgressCompletedHandler_HttpRequestResult_HttpProgress, (void **)out );
}

static HRESULT WINAPI try_GetResults( try_op *iface, IHttpRequestResult **out )
{
    struct try_operation *impl = try_from_iface( iface );
    HRESULT hr = E_ILLEGAL_METHOD_CALL;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &impl->lock );
    if (impl->status == Error || (impl->status == Canceled && FAILED(impl->error))) hr = impl->error;
    else if (impl->status == Completed)
    {
        IHttpRequestResult_AddRef( (*out = impl->result) );
        hr = S_OK;
    }
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

DEFINE_IINSPECTABLE( try_info, IAsyncInfo, struct try_operation, try_op_iface )

static HRESULT WINAPI try_info_get_Id( IAsyncInfo *iface, UINT32 *out )
{
    struct try_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if (impl->status == OP_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else *out = impl->id;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI try_info_get_Status( IAsyncInfo *iface, AsyncStatus *out )
{
    struct try_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if (impl->status == OP_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else *out = impl->status;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI try_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *out )
{
    struct try_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if (impl->status == OP_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else *out = impl->error;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI try_info_Cancel( IAsyncInfo *iface )
{
    struct try_operation *impl = impl_from_IAsyncInfo( iface );
    IAgileReference *reference;
    HRESULT hr = S_OK;
    IAsyncInfo *inner;

    AcquireSRWLockShared( &impl->lock );
    if (impl->status == OP_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    reference = retain_reference( impl->inner );
    ReleaseSRWLockShared( &impl->lock );
    if (reference)
    {
        if (SUCCEEDED(hr = IAgileReference_Resolve( reference, &IID_IAsyncInfo, (void **)&inner )))
        {
            hr = IAsyncInfo_Cancel( inner );
            IAsyncInfo_Release( inner );
        }
        release_reference( reference );
    }
    return hr;
}

static HRESULT WINAPI try_info_Close( IAsyncInfo *iface )
{
    struct try_operation *impl = impl_from_IAsyncInfo( iface );
    IAgileReference *progress = NULL;
    IHttpRequestResult *result = NULL;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->status == Started) hr = E_ILLEGAL_STATE_CHANGE;
    else
    {
        impl->status = OP_CLOSED;
        result = impl->result;
        impl->result = NULL;
        progress = impl->progress;
        impl->progress = NULL;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    release_reference( progress );
    if (result) IHttpRequestResult_Release( result );
    return hr;
}

static const IAsyncOperationWithProgress_HttpRequestResult_HttpProgressVtbl try_vtbl =
{
    try_QueryInterface, try_AddRef, try_Release, try_GetIids, try_GetRuntimeClassName, try_GetTrustLevel,
    try_put_Progress, try_get_Progress, try_put_Completed, try_get_Completed, try_GetResults,
};

static const IAsyncInfoVtbl try_info_vtbl =
{
    try_info_QueryInterface, try_info_AddRef, try_info_Release, try_info_GetIids, try_info_GetRuntimeClassName,
    try_info_GetTrustLevel, try_info_get_Id, try_info_get_Status, try_info_get_ErrorCode, try_info_Cancel, try_info_Close,
};

/* The filter may retain its delegates after completion. Detach the owner once
 * so this cannot form a reference cycle, even with a custom filter. */
struct try_relay
{
    response_completed completed;
    response_progress progress;
    SRWLOCK lock;
    LONG refs;
    struct try_operation *owner;
};

static struct try_operation *relay_detach( struct try_relay *relay )
{
    struct try_operation *owner;

    AcquireSRWLockExclusive( &relay->lock );
    owner = relay->owner;
    relay->owner = NULL;
    ReleaseSRWLockExclusive( &relay->lock );
    return owner;
}

static HRESULT relay_QI( struct try_relay *relay, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_HttpResponseMessage_HttpProgress ))
        *out = &relay->completed;
    else if (IsEqualGUID( iid, &IID_IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress ))
        *out = &relay->progress;
    else return E_NOINTERFACE;
    InterlockedIncrement( &relay->refs );
    return S_OK;
}

static ULONG relay_release( struct try_relay *relay )
{
    ULONG refs = InterlockedDecrement( &relay->refs );
    struct try_operation *owner;

    if (!refs)
    {
        if ((owner = relay_detach( relay ))) try_Release( &owner->try_op_iface );
        free( relay );
    }
    return refs;
}

#define RELAY_UNKNOWN(prefix, type) \
    static HRESULT WINAPI relay_##prefix##_QueryInterface( type *iface, REFIID iid, void **out ) \
    { return relay_QI( CONTAINING_RECORD( iface, struct try_relay, prefix ), iid, out ); } \
    static ULONG WINAPI relay_##prefix##_AddRef( type *iface ) \
    { return InterlockedIncrement( &CONTAINING_RECORD( iface, struct try_relay, prefix )->refs ); } \
    static ULONG WINAPI relay_##prefix##_Release( type *iface ) \
    { return relay_release( CONTAINING_RECORD( iface, struct try_relay, prefix ) ); }

RELAY_UNKNOWN( completed, response_completed )
RELAY_UNKNOWN( progress, response_progress )

static HRESULT WINAPI relay_completed_Invoke( response_completed *iface, response_op *inner, AsyncStatus status )
{
    struct try_relay *relay = CONTAINING_RECORD( iface, struct try_relay, completed );
    struct try_operation *impl = relay_detach( relay );
    IHttpResponseMessage *response = NULL;
    IAgileReference *handler, *reference, *request, *filter;
    IHttpRequestResult *result = NULL;
    HRESULT hr = S_OK;
    IAsyncInfo *info;

    if (!impl) return S_OK;
    if (status == Completed)
    {
        hr = inner->lpVtbl->GetResults( inner, &response );
        if (SUCCEEDED(hr) && !response) hr = E_UNEXPECTED;
    }
    else if (status == Error || status == Canceled)
    {
        HRESULT error = status == Error ? E_FAIL : S_OK;

        if (SUCCEEDED(hr = inner->lpVtbl->QueryInterface( inner, &IID_IAsyncInfo, (void **)&info )))
        {
            hr = IAsyncInfo_get_ErrorCode( info, &error );
            IAsyncInfo_Release( info );
        }
        if (status == Canceled) hr = SUCCEEDED(hr) ? error : S_OK;
        else if (SUCCEEDED(hr)) hr = FAILED(error) ? error : E_FAIL;
    }
    else if (status != Canceled) hr = E_UNEXPECTED;

    if (status != Canceled)
    {
        if (SUCCEEDED(hr) || is_network_error( hr )) hr = result_create( impl->request, response, hr, &result );
        status = SUCCEEDED(hr) ? Completed : Error;
    }
    if (response) IHttpResponseMessage_Release( response );

    AcquireSRWLockExclusive( &impl->lock );
    impl->status = status;
    impl->error = hr;
    impl->result = result;
    handler = impl->completed;
    reference = impl->inner;
    request = impl->request;
    filter = impl->filter;
    impl->completed = impl->inner = impl->request = impl->filter = NULL;
    ReleaseSRWLockExclusive( &impl->lock );
    release_reference( reference );
    release_reference( request );
    release_reference( filter );
    invoke_completed( &impl->try_op_iface, status, handler );
    try_Release( &impl->try_op_iface );
    return S_OK;
}

static HRESULT WINAPI relay_progress_Invoke( response_progress *iface, response_op *inner, HttpProgress value )
{
    struct try_relay *relay = CONTAINING_RECORD( iface, struct try_relay, progress );
    struct try_operation *owner;
    try_progress *handler;

    AcquireSRWLockShared( &relay->lock );
    if ((owner = relay->owner)) try_AddRef( &owner->try_op_iface );
    ReleaseSRWLockShared( &relay->lock );
    if (!owner) return S_OK;
    if (SUCCEEDED(try_get_Progress( &owner->try_op_iface, &handler )) && handler)
    {
        handler->lpVtbl->Invoke( handler, &owner->try_op_iface, value );
        handler->lpVtbl->Release( handler );
    }
    try_Release( &owner->try_op_iface );
    return S_OK;
}

static const IAsyncOperationWithProgressCompletedHandler_HttpResponseMessage_HttpProgressVtbl relay_completed_vtbl =
{
    relay_completed_QueryInterface, relay_completed_AddRef, relay_completed_Release, relay_completed_Invoke,
};

static const IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgressVtbl relay_progress_vtbl =
{
    relay_progress_QueryInterface, relay_progress_AddRef, relay_progress_Release, relay_progress_Invoke,
};

HRESULT http_try_send( IHttpFilter *filter, IHttpRequestMessage *request, BOOL headers_only, try_op **out )
{
    static LONG next_id;
    struct try_operation *impl, *owner;
    struct try_relay *relay = NULL;
    response_op *inner = NULL;
    IAsyncInfo *info = NULL;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->try_op_iface.lpVtbl = &try_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &try_info_vtbl;
    impl->refs = 1;
    impl->id = InterlockedIncrement( &next_id );
    if (FAILED(hr = make_reference( (IUnknown *)request, &IID_IHttpRequestMessage, &impl->request )) ||
        FAILED(hr = make_reference( (IUnknown *)filter, &IID_IHttpFilter, &impl->filter ))) goto done;
    if (!(relay = calloc( 1, sizeof(*relay) )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    relay->completed.lpVtbl = &relay_completed_vtbl;
    relay->progress.lpVtbl = &relay_progress_vtbl;
    relay->refs = 1;
    relay->owner = impl;
    try_AddRef( &impl->try_op_iface );
    if (FAILED(hr = http_filter_send( filter, request, headers_only, &inner )))
    {
        if (!inner && is_network_error( hr ) &&
            SUCCEEDED(hr = result_create( impl->request, NULL, hr, &impl->result )))
        {
            impl->status = Completed;
            release_reference( impl->request );
            release_reference( impl->filter );
            impl->request = impl->filter = NULL;
            *out = &impl->try_op_iface;
        }
        goto done;
    }
    if (!inner)
    {
        hr = E_UNEXPECTED;
        goto done;
    }
    if (FAILED(hr = inner->lpVtbl->QueryInterface( inner, &IID_IAsyncInfo, (void **)&info )) ||
        FAILED(hr = make_reference( (IUnknown *)info, &IID_IAsyncInfo, &impl->inner )) ||
        FAILED(hr = inner->lpVtbl->put_Progress( inner, &relay->progress )) ||
        FAILED(hr = inner->lpVtbl->put_Completed( inner, &relay->completed ))) goto done;
    *out = &impl->try_op_iface;

done:
    if (FAILED(hr))
    {
        if (relay && (owner = relay_detach( relay ))) try_Release( &owner->try_op_iface );
        if (info) IAsyncInfo_Cancel( info );
        try_Release( &impl->try_op_iface );
    }
    if (relay) relay_release( relay );
    if (info) IAsyncInfo_Release( info );
    if (inner) inner->lpVtbl->Release( inner );
    return hr;
}
