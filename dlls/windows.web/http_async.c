/* WinRT asynchronous operations for HTTP requests and content.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define WIDL_using_Windows_Storage_Streams
#include "http_private.h"

#define HTTP_ASYNC_CLOSED ((AsyncStatus)4)

struct operation_kind
{
    const IID *iid, *completed, *progress, *object;
    HRESULT (*invoke)( IUnknown *, void *, AsyncStatus );
};

struct http_async
{
    union
    {
        http_response_op response;
        IAsyncOperationWithProgress_IBuffer_UINT64 buffer;
        IAsyncOperationWithProgress_IBuffer_UINT32 read;
        IAsyncOperationWithProgress_IInputStream_UINT64 input;
        IAsyncOperationWithProgress_HSTRING_UINT64 string;
        IAsyncOperationWithProgress_UINT64_UINT64 size;
    } iface;
    IAsyncInfo IAsyncInfo_iface;
    const struct operation_kind *kind;
    SRWLOCK lock;
    LONG ref;
    UINT32 id;
    AsyncStatus status;
    HRESULT hr;
    BOOL completed_set;
    IAgileReference *completed, *progress, *object;
    HSTRING string;
    UINT64 size;
    http_async_work work;
    void *context;
    void (*destroy)( void * );
    HANDLE cancel;
};

static IAgileReference *retain( IAgileReference *ref )
{
    if (ref) IAgileReference_AddRef( ref );
    return ref;
}

static void release( IAgileReference *ref )
{
    if (ref) IAgileReference_Release( ref );
}

static ULONG async_release( struct http_async *impl )
{
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->destroy) impl->destroy( impl->context );
        if (impl->cancel) CloseHandle( impl->cancel );
        release( impl->completed );
        release( impl->progress );
        release( impl->object );
        WindowsDeleteString( impl->string );
        free( impl );
    }
    return ref;
}

static HRESULT async_qi( struct http_async *impl, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, impl->kind->iid ))
        *out = &impl->iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo )) *out = &impl->IAsyncInfo_iface;
    else return E_NOINTERFACE;
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static HRESULT async_get_iids( struct http_async *impl, ULONG *count, IID **out )
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( 2 * sizeof(**out) ))) return E_OUTOFMEMORY;
    (*out)[0] = *impl->kind->iid;
    (*out)[1] = IID_IAsyncInfo;
    *count = 2;
    return S_OK;
}

static HRESULT async_get_name( HSTRING *out )
{
    static const WCHAR name[] = L"Windows.Foundation.IAsyncOperationWithProgress`2";
    if (!out) return E_POINTER;
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, out );
}

static HRESULT async_get_trust( TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT async_notify( struct http_async *impl, IAgileReference *ref, AsyncStatus status )
{
    IUnknown *callback = NULL;
    HRESULT hr = S_OK;

    if (ref && SUCCEEDED(hr = IAgileReference_Resolve( ref, impl->kind->completed, (void **)&callback )))
    {
        hr = impl->kind->invoke( callback, &impl->iface, status );
        IUnknown_Release( callback );
    }
    release( ref );
    return hr;
}

static HRESULT async_put_handler( struct http_async *impl, BOOL completed, IUnknown *handler )
{
    IAgileReference *ref = NULL, *old = NULL, *notify = NULL;
    AsyncStatus status = Started;
    HRESULT hr = S_OK;

    if (handler && FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT,
            completed ? impl->kind->completed : impl->kind->progress, handler, &ref ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    if (impl->status == HTTP_ASYNC_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else if (completed)
    {
        if (impl->completed_set) hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
        else
        {
            impl->completed_set = TRUE;
            impl->completed = ref;
            ref = NULL;
            if ((status = impl->status) != Started) notify = retain( impl->completed );
        }
    }
    else
    {
        old = impl->progress;
        impl->progress = ref;
        ref = NULL;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    release( old );
    release( ref );
    if (notify) async_notify( impl, notify, status );
    return hr;
}

static HRESULT async_get_handler( struct http_async *impl, BOOL completed, void **out )
{
    IAgileReference *ref = NULL;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &impl->lock );
    if (impl->status == HTTP_ASYNC_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    else ref = retain( completed ? impl->completed : impl->progress );
    ReleaseSRWLockShared( &impl->lock );
    if (ref) hr = IAgileReference_Resolve( ref, completed ? impl->kind->completed : impl->kind->progress, out );
    release( ref );
    return hr;
}

static HRESULT async_get_result( struct http_async *impl, void *out )
{
    IAgileReference *ref = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    if (impl->kind->object) *(void **)out = NULL;
    else if (impl->kind->iid == &IID_IAsyncOperationWithProgress_HSTRING_UINT64) *(HSTRING *)out = NULL;
    else *(UINT64 *)out = 0;
    AcquireSRWLockShared( &impl->lock );
    if (impl->status == Completed)
    {
        if (impl->kind->object) ref = retain( impl->object );
        else if (impl->kind->iid == &IID_IAsyncOperationWithProgress_HSTRING_UINT64)
        {
            hr = WindowsDuplicateString( impl->string, out );
            ReleaseSRWLockShared( &impl->lock );
            return hr;
        }
        else *(UINT64 *)out = impl->size;
        hr = S_OK;
    }
    else if (impl->status == Error || impl->status == Canceled) hr = impl->hr;
    else hr = E_ILLEGAL_METHOD_CALL;
    ReleaseSRWLockShared( &impl->lock );
    if (ref) hr = IAgileReference_Resolve( ref, impl->kind->object, out );
    release( ref );
    return hr;
}

#define DEFINE_OPERATION(name, suffix, member, result_type, result_iid) \
    typedef IAsyncOperationWithProgress_##suffix name##_iface; \
    typedef IAsyncOperationWithProgressCompletedHandler_##suffix name##_completed; \
    typedef IAsyncOperationProgressHandler_##suffix name##_progress; \
    static struct http_async *name##_impl( name##_iface *iface ) \
    { return CONTAINING_RECORD( iface, struct http_async, iface.member ); } \
    static HRESULT WINAPI name##_qi( name##_iface *iface, REFIID iid, void **out ) \
    { return async_qi( name##_impl( iface ), iid, out ); } \
    static ULONG WINAPI name##_addref( name##_iface *iface ) { return InterlockedIncrement( &name##_impl( iface )->ref ); } \
    static ULONG WINAPI name##_release( name##_iface *iface ) { return async_release( name##_impl( iface ) ); } \
    static HRESULT WINAPI name##_iids( name##_iface *iface, ULONG *count, IID **out ) \
    { return async_get_iids( name##_impl( iface ), count, out ); } \
    static HRESULT WINAPI name##_name( name##_iface *iface, HSTRING *out ) { return async_get_name( out ); } \
    static HRESULT WINAPI name##_trust( name##_iface *iface, TrustLevel *out ) { return async_get_trust( out ); } \
    static HRESULT WINAPI name##_put_progress( name##_iface *iface, name##_progress *handler ) \
    { return async_put_handler( name##_impl( iface ), FALSE, (IUnknown *)handler ); } \
    static HRESULT WINAPI name##_get_progress( name##_iface *iface, name##_progress **out ) \
    { return async_get_handler( name##_impl( iface ), FALSE, (void **)out ); } \
    static HRESULT WINAPI name##_put_completed( name##_iface *iface, name##_completed *handler ) \
    { return async_put_handler( name##_impl( iface ), TRUE, (IUnknown *)handler ); } \
    static HRESULT WINAPI name##_get_completed( name##_iface *iface, name##_completed **out ) \
    { return async_get_handler( name##_impl( iface ), TRUE, (void **)out ); } \
    static HRESULT WINAPI name##_results( name##_iface *iface, result_type *out ) \
    { return async_get_result( name##_impl( iface ), out ); } \
    static HRESULT name##_invoke( IUnknown *callback, void *op, AsyncStatus status ) \
    { name##_completed *handler = (name##_completed *)callback; return handler->lpVtbl->Invoke( handler, op, status ); } \
    static const IAsyncOperationWithProgress_##suffix##Vtbl name##_vtbl = \
    { name##_qi, name##_addref, name##_release, name##_iids, name##_name, name##_trust, \
      name##_put_progress, name##_get_progress, name##_put_completed, name##_get_completed, name##_results }; \
    static const struct operation_kind name##_kind = \
    { &IID_IAsyncOperationWithProgress_##suffix, &IID_IAsyncOperationWithProgressCompletedHandler_##suffix, \
      &IID_IAsyncOperationProgressHandler_##suffix, result_iid, name##_invoke };

DEFINE_OPERATION( response_op, HttpResponseMessage_HttpProgress, response, IHttpResponseMessage *, &IID_IHttpResponseMessage )
DEFINE_OPERATION( buffer_op, IBuffer_UINT64, buffer, IBuffer *, &IID_IBuffer )
DEFINE_OPERATION( read_op, IBuffer_UINT32, read, IBuffer *, &IID_IBuffer )
DEFINE_OPERATION( input_op, IInputStream_UINT64, input, IInputStream *, &IID_IInputStream )
DEFINE_OPERATION( string_op, HSTRING_UINT64, string, HSTRING, NULL )
DEFINE_OPERATION( size_op, UINT64_UINT64, size, UINT64, NULL )

static struct http_async *async_from_info( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct http_async, IAsyncInfo_iface );
}

static HRESULT WINAPI info_qi( IAsyncInfo *iface, REFIID iid, void **out ) { return async_qi( async_from_info( iface ), iid, out ); }
static ULONG WINAPI info_addref( IAsyncInfo *iface ) { return InterlockedIncrement( &async_from_info( iface )->ref ); }
static ULONG WINAPI info_release( IAsyncInfo *iface ) { return async_release( async_from_info( iface ) ); }
static HRESULT WINAPI info_iids( IAsyncInfo *iface, ULONG *count, IID **out )
{ return async_get_iids( async_from_info( iface ), count, out ); }
static HRESULT WINAPI info_name( IAsyncInfo *iface, HSTRING *out ) { return async_get_name( out ); }
static HRESULT WINAPI info_trust( IAsyncInfo *iface, TrustLevel *out ) { return async_get_trust( out ); }

#define INFO_PROPERTY(name, type, field) \
    static HRESULT WINAPI info_##name( IAsyncInfo *iface, type *out ) \
    { \
        struct http_async *impl = async_from_info( iface ); \
        HRESULT hr = S_OK; \
        if (!out) return E_POINTER; \
        AcquireSRWLockShared( &impl->lock ); \
        if (impl->status == HTTP_ASYNC_CLOSED) hr = E_ILLEGAL_METHOD_CALL; \
        else *out = impl->field; \
        ReleaseSRWLockShared( &impl->lock ); \
        return hr; \
    }

INFO_PROPERTY( id, UINT32, id )
INFO_PROPERTY( status, AsyncStatus, status )
INFO_PROPERTY( error, HRESULT, hr )

static HRESULT WINAPI info_cancel( IAsyncInfo *iface )
{
    struct http_async *impl = async_from_info( iface );
    HRESULT hr = S_OK;

    AcquireSRWLockShared( &impl->lock );
    if (impl->status == Started) SetEvent( impl->cancel );
    else if (impl->status == HTTP_ASYNC_CLOSED) hr = E_ILLEGAL_METHOD_CALL;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI info_close( IAsyncInfo *iface )
{
    struct http_async *impl = async_from_info( iface );
    IAgileReference *completed = NULL, *progress = NULL, *object = NULL;
    HSTRING string = NULL;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->status == Started) hr = E_ILLEGAL_STATE_CHANGE;
    else
    {
        impl->status = HTTP_ASYNC_CLOSED;
        completed = impl->completed;
        progress = impl->progress;
        object = impl->object;
        string = impl->string;
        impl->completed = impl->progress = impl->object = NULL;
        impl->string = NULL;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    release( completed );
    release( progress );
    release( object );
    WindowsDeleteString( string );
    return hr;
}

static const IAsyncInfoVtbl info_vtbl =
{
    info_qi, info_addref, info_release, info_iids, info_name, info_trust,
    info_id, info_status, info_error, info_cancel, info_close,
};

static struct http_async *async_create( const struct operation_kind *kind )
{
    static LONG next_id;
    struct http_async *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->kind = kind;
    impl->IAsyncInfo_iface.lpVtbl = &info_vtbl;
    impl->ref = 1;
    impl->id = InterlockedIncrement( &next_id );
    impl->status = Completed;
    return impl;
}

static void CALLBACK async_worker( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct http_async *impl = context;
    struct http_async_result value = {0};
    IAgileReference *notify, *result = NULL;
    AsyncStatus status;
    HRESULT init, hr;

    if (SUCCEEDED(hr = init = RoInitialize( RO_INIT_MULTITHREADED )))
    {
        hr = impl->work( impl->context, impl->cancel, &value );
        if (SUCCEEDED(hr) && impl->kind->object)
        {
            if (!value.object) hr = E_UNEXPECTED;
            else hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, impl->kind->object, value.object, &result );
        }
    }
    if (value.object) IUnknown_Release( value.object );
    impl->destroy( impl->context );
    impl->destroy = NULL;

    AcquireSRWLockExclusive( &impl->lock );
    if (WaitForSingleObject( impl->cancel, 0 ) == WAIT_OBJECT_0 || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
    {
        status = Canceled;
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    else status = SUCCEEDED(hr) ? Completed : Error;
    if (status == Completed)
    {
        impl->object = result;
        impl->string = value.string;
        impl->size = value.size;
        value.string = NULL;
        result = NULL;
    }
    impl->hr = hr;
    impl->status = status;
    notify = retain( impl->completed );
    ReleaseSRWLockExclusive( &impl->lock );
    release( result );
    WindowsDeleteString( value.string );
    if (notify) async_notify( impl, notify, status );
    async_release( impl );
    if (SUCCEEDED(init)) RoUninitialize();
}

static HRESULT async_start( struct http_async *impl, http_async_work work, void *context, void (*destroy)(void *) )
{
    HRESULT hr;

    if (!impl)
    {
        destroy( context );
        return E_OUTOFMEMORY;
    }
    impl->status = Started;
    impl->work = work;
    impl->context = context;
    impl->destroy = destroy;
    if (!(impl->cancel = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        async_release( impl );
        return hr;
    }
    InterlockedIncrement( &impl->ref );
    if (!TrySubmitThreadpoolCallback( async_worker, impl, NULL ))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        async_release( impl );
        async_release( impl );
        return hr;
    }
    return S_OK;
}

#define DEFINE_WORKER(name, member, type) \
    HRESULT http_async_##name( http_async_work work, void *context, void (*destroy)(void *), type **out ) \
    { \
        struct http_async *impl = async_create( &member##_op_kind ); \
        HRESULT hr; \
        *out = NULL; \
        if (impl) impl->iface.member.lpVtbl = &member##_op_vtbl; \
        if (SUCCEEDED(hr = async_start( impl, work, context, destroy ))) *out = &impl->iface.member; \
        return hr; \
    }

DEFINE_WORKER( response, response, http_response_op )
DEFINE_WORKER( read_buffer, buffer, IAsyncOperationWithProgress_IBuffer_UINT64 )
DEFINE_WORKER( input_read, read, IAsyncOperationWithProgress_IBuffer_UINT32 )
DEFINE_WORKER( read_string, string, IAsyncOperationWithProgress_HSTRING_UINT64 )
DEFINE_WORKER( read_size, size, IAsyncOperationWithProgress_UINT64_UINT64 )

static HRESULT async_set_object( struct http_async *impl, IUnknown *object )
{
    HRESULT hr;

    hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, impl->kind->object, object, &impl->object );
    if (FAILED(hr)) async_release( impl );
    return hr;
}

HRESULT http_async_buffer( IBuffer *buffer, IAsyncOperationWithProgress_IBuffer_UINT64 **out )
{
    struct http_async *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = async_create( &buffer_op_kind ))) return E_OUTOFMEMORY;
    impl->iface.buffer.lpVtbl = &buffer_op_vtbl;
    if (SUCCEEDED(hr = async_set_object( impl, (IUnknown *)buffer ))) *out = &impl->iface.buffer;
    return hr;
}

HRESULT http_async_input( IInputStream *stream, IAsyncOperationWithProgress_IInputStream_UINT64 **out )
{
    struct http_async *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = async_create( &input_op_kind ))) return E_OUTOFMEMORY;
    impl->iface.input.lpVtbl = &input_op_vtbl;
    if (SUCCEEDED(hr = async_set_object( impl, (IUnknown *)stream ))) *out = &impl->iface.input;
    return hr;
}

HRESULT http_async_string( HSTRING string, IAsyncOperationWithProgress_HSTRING_UINT64 **out )
{
    struct http_async *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = async_create( &string_op_kind ))) return E_OUTOFMEMORY;
    impl->iface.string.lpVtbl = &string_op_vtbl;
    if (FAILED(hr = WindowsDuplicateString( string, &impl->string )))
    {
        async_release( impl );
        return hr;
    }
    *out = &impl->iface.string;
    return S_OK;
}

HRESULT http_async_size( UINT64 size, IAsyncOperationWithProgress_UINT64_UINT64 **out )
{
    struct http_async *impl;

    *out = NULL;
    if (!(impl = async_create( &size_op_kind ))) return E_OUTOFMEMORY;
    impl->iface.size.lpVtbl = &size_op_vtbl;
    impl->size = size;
    *out = &impl->iface.size;
    return S_OK;
}
