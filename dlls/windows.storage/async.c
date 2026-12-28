/* WinRT IAsync* implementation
 *
 * Copyright 2022 Bernhard Kölbl for CodeWeavers
 * Copyright 2022 Rémi Bernon for CodeWeavers
 * Copyright 2026 Conor McCarthy for CodeWeavers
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

#define WIDL_using_Wine_Internal
#include "private.h"
#include "initguid.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

#define Closed 4
#define HANDLER_NOT_SET ((void *)~(ULONG_PTR)0)

struct async_info
{
    IAsyncInfoImpl IAsyncInfoImpl_iface;
    IAsyncInfo IAsyncInfo_iface;
    IInspectable *IInspectable_outer;
    LONG ref;

    async_operation_callback callback;
    TP_WORK *async_run_work;
    HANDLE cancel_event;
    HANDLE picker_cancel;
    picker_commit_callback picker_commit;
    BOOL picker_committing;
    BOOL write_action, write_started;
    IUnknown *invoker;
    IUnknown *param;

    CRITICAL_SECTION cs;
    IAsyncOperationCompletedHandlerImpl *handler;
    PROPVARIANT result;
    AsyncStatus status;
    HRESULT hr;
};

static inline struct async_info *impl_from_IAsyncInfoImpl( IAsyncInfoImpl *iface )
{
    return CONTAINING_RECORD( iface, struct async_info, IAsyncInfoImpl_iface );
}

static HRESULT WINAPI async_impl_QueryInterface( IAsyncInfoImpl *iface, REFIID iid, void **out )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncInfoImpl ))
    {
        IInspectable_AddRef( (*out = &impl->IAsyncInfoImpl_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IAsyncInfo ))
    {
        IInspectable_AddRef( (*out = &impl->IAsyncInfo_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI async_impl_AddRef( IAsyncInfoImpl *iface )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI async_impl_Release( IAsyncInfoImpl *iface )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        IAsyncInfo_Close( &impl->IAsyncInfo_iface );
        if (impl->handler && impl->handler != HANDLER_NOT_SET) IAsyncOperationCompletedHandlerImpl_Release( impl->handler );
        if (impl->param) IUnknown_Release( impl->param );
        if (impl->invoker) IUnknown_Release( impl->invoker );
        if (impl->picker_cancel) CloseHandle( impl->picker_cancel );
        PropVariantClear( &impl->result );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI async_impl_put_Completed( IAsyncInfoImpl *iface, IAsyncOperationCompletedHandlerImpl *handler )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->handler != HANDLER_NOT_SET) hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    else if ((impl->handler = handler))
    {
        IAsyncOperationCompletedHandlerImpl_AddRef( impl->handler );

        if (impl->status > Started)
        {
            IInspectable *operation = impl->IInspectable_outer;
            AsyncStatus status = impl->status;
            impl->handler = NULL; /* Prevent concurrent invoke. */
            LeaveCriticalSection( &impl->cs );

            IAsyncOperationCompletedHandlerImpl_Invoke( handler, operation, status );
            IAsyncOperationCompletedHandlerImpl_Release( handler );

            return S_OK;
        }
    }
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_impl_get_Completed( IAsyncInfoImpl *iface, IAsyncOperationCompletedHandlerImpl **handler )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    if (impl->handler == NULL || impl->handler == HANDLER_NOT_SET) *handler = NULL;
    else IAsyncOperationCompletedHandlerImpl_AddRef( (*handler = impl->handler) );
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_impl_get_Result( IAsyncInfoImpl *iface, PROPVARIANT *result )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    HRESULT hr = E_ILLEGAL_METHOD_CALL;

    TRACE( "iface %p, result %p.\n", iface, result );

    EnterCriticalSection( &impl->cs );
    if ((impl->picker_cancel || impl->write_action) && impl->status == Canceled) hr = impl->hr;
    else if (impl->status == Completed || impl->status == Error)
    {
        PropVariantCopy( result, &impl->result );
        hr = impl->hr;
    }
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static BOOL async_info_complete( struct async_info *impl, BOOL called_async )
{
    IInspectable *operation = impl->IInspectable_outer;
    IAsyncOperationCompletedHandlerImpl *handler;
    IUnknown *invoker = NULL;
    IUnknown *write_param = NULL;
    PROPVARIANT result = {0};
    TP_WORK *work = NULL;
    AsyncStatus status;
    HRESULT hr;

    if (impl->picker_cancel && !called_async) return FALSE;
    if (impl->write_action)
    {
        if (!called_async) return FALSE;
        EnterCriticalSection( &impl->cs );
        impl->write_started = impl->status == Started;
        LeaveCriticalSection( &impl->cs );
        hr = impl->write_started ? impl->callback( impl->invoker, impl->param, &result, TRUE ) : E_ABORT;
    }
    else hr = impl->callback( impl->invoker, impl->param, &result, called_async );
    if (!called_async && hr == STATUS_PENDING) return FALSE;

    EnterCriticalSection( &impl->cs );
    if (impl->write_action)
    {
        write_param = impl->param;
        impl->param = NULL;
    }
    if (impl->cancel_event)
    {
        /* FileIO's invoker owns the event and pool. They are only used by the worker. */
        impl->cancel_event = NULL;
        invoker = impl->invoker;
        impl->invoker = NULL;
        work = impl->async_run_work;
        impl->async_run_work = NULL;
    }
    if (impl->picker_cancel && WaitForSingleObject( impl->picker_cancel, 0 ) == WAIT_OBJECT_0)
    {
        impl->status = Canceled;
        impl->hr = E_ABORT;
    }
    if (impl->status == Started)
    {
        if (impl->picker_commit && SUCCEEDED(hr))
        {
            PROPVARIANT file = {0};
            /* Cancellation no longer wins once the selected path can be created. */
            impl->picker_committing = TRUE;
            LeaveCriticalSection( &impl->cs );
            hr = impl->picker_commit( &result, &file );
            PropVariantClear( &result );
            result = file;
            EnterCriticalSection( &impl->cs );
        }
        impl->status = FAILED(hr) ? Error : Completed;
        impl->result = result;
        PropVariantInit( &result );
        impl->hr = hr;
    }

    status = impl->status;
    handler = impl->handler;
    if (handler != HANDLER_NOT_SET) impl->handler = NULL;
    LeaveCriticalSection( &impl->cs );

    if (work) CloseThreadpoolWork( work );
    if (invoker) IUnknown_Release( invoker );
    if (write_param) IUnknown_Release( write_param );
    PropVariantClear( &result );
    if (handler && handler != HANDLER_NOT_SET)
    {
        if (status != Closed) IAsyncOperationCompletedHandlerImpl_Invoke( handler, operation, status );
        IAsyncOperationCompletedHandlerImpl_Release( handler );
    }

    /* release refcount acquired in Start */
    IInspectable_Release( operation );

    return TRUE;
}

static HRESULT WINAPI async_impl_Start( IAsyncInfoImpl *iface )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );

    TRACE( "iface %p.\n", iface );

    /* keep the async alive in the callback */
    IInspectable_AddRef( impl->IInspectable_outer );
    if (!async_info_complete( impl, FALSE )) SubmitThreadpoolWork( impl->async_run_work );

    return S_OK;
}

static const struct IAsyncInfoImplVtbl async_impl_vtbl =
{
    /* IUnknown methods */
    async_impl_QueryInterface,
    async_impl_AddRef,
    async_impl_Release,
    /* IAsyncInfoImpl */
    async_impl_put_Completed,
    async_impl_get_Completed,
    async_impl_get_Result,
    async_impl_Start,
};

DEFINE_IINSPECTABLE_OUTER( async_info, IAsyncInfo, struct async_info, IInspectable_outer )

static HRESULT WINAPI async_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, id %p.\n", iface, id );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    *id = 1;
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, status %p.\n", iface, status );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    *status = impl->status;
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, error_code %p.\n", iface, error_code );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) *error_code = hr = E_ILLEGAL_METHOD_CALL;
    else *error_code = impl->hr;
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_Cancel( IAsyncInfo *iface )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->status == Started)
    {
        if (impl->picker_cancel)
        {
            if (!impl->picker_committing && !SetEvent( impl->picker_cancel ))
                hr = HRESULT_FROM_WIN32( GetLastError() );
        }
        else if (impl->write_action)
        {
            if (!impl->write_started)
            {
                impl->status = Canceled;
                impl->hr = E_ABORT;
            }
        }
        else
        {
            impl->status = Canceled;
            if (impl->cancel_event) SetEvent( impl->cancel_event );
        }
    }
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_Close( IAsyncInfo *iface )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    IAsyncOperationCompletedHandlerImpl *handler = NULL;
    PROPVARIANT result = {0};
    TP_WORK *work = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Started)
        hr = E_ILLEGAL_STATE_CHANGE;
    else if (impl->status != Closed)
    {
        work = impl->async_run_work;
        impl->async_run_work = NULL;
        if (impl->handler != HANDLER_NOT_SET) handler = impl->handler;
        impl->handler = NULL;
        result = impl->result;
        PropVariantInit( &impl->result );
        impl->status = Closed;
    }
    LeaveCriticalSection( &impl->cs );

    if (work) CloseThreadpoolWork( work );
    if (handler) IAsyncOperationCompletedHandlerImpl_Release( handler );
    PropVariantClear( &result );

    return hr;
}

static const struct IAsyncInfoVtbl async_info_vtbl =
{
    /* IUnknown methods */
    async_info_QueryInterface,
    async_info_AddRef,
    async_info_Release,
    /* IInspectable methods */
    async_info_GetIids,
    async_info_GetRuntimeClassName,
    async_info_GetTrustLevel,
    /* IAsyncInfo */
    async_info_get_Id,
    async_info_get_Status,
    async_info_get_ErrorCode,
    async_info_Cancel,
    async_info_Close,
};

static void CALLBACK async_info_callback( TP_CALLBACK_INSTANCE *instance, void *iface, TP_WORK *work )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );

    async_info_complete( impl, TRUE );
}

static HRESULT async_info_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
                                  IInspectable *outer, TP_CALLBACK_ENVIRON *environment,
                                  HANDLE cancel_event, IAsyncInfoImpl **out )
{
    struct async_info *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(struct async_info) ))) return E_OUTOFMEMORY;
    impl->IAsyncInfoImpl_iface.lpVtbl = &async_impl_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &async_info_vtbl;
    impl->IInspectable_outer = outer;
    impl->ref = 1;

    impl->callback = callback;
    /* The retained invoker owns this optional cancellation event. */
    impl->cancel_event = cancel_event;
    impl->handler = HANDLER_NOT_SET;
    impl->status = Started;
    if (!(impl->async_run_work = CreateThreadpoolWork( async_info_callback, &impl->IAsyncInfoImpl_iface, environment )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( impl );
        return hr;
    }

    if ((impl->invoker = invoker)) IUnknown_AddRef( impl->invoker );
    if ((impl->param = param)) IUnknown_AddRef( impl->param );

    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": async_info.cs" );

    *out = &impl->IAsyncInfoImpl_iface;
    return S_OK;
}

#define DEFINE_IASYNCOPERATIONWITHPROGRESS( iface_type, progress_type, completed_type, cs_type_str, impl_type,      \
        result_type, propvar_type, propvar_name, creation_fn )                                                      \
static inline struct impl_type *impl_from_##iface_type( iface_type *iface )                                         \
{                                                                                                                   \
    return CONTAINING_RECORD( iface, struct impl_type, iface_type##_iface );                                        \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_QueryInterface( iface_type *iface, REFIID iid, void **out )                       \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
                                                                                                                    \
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );                                       \
                                                                                                                    \
    if (IsEqualGUID( iid, &IID_IUnknown ) ||                                                                        \
        IsEqualGUID( iid, &IID_IInspectable ) ||                                                                    \
        IsEqualGUID( iid, &IID_IAgileObject ) ||                                                                    \
        IsEqualGUID( iid, &IID_##iface_type ))                                                                      \
    {                                                                                                               \
        IInspectable_AddRef( (*out = &impl->iface_type##_iface) );                                                  \
        return S_OK;                                                                                                \
    }                                                                                                               \
                                                                                                                    \
    return IAsyncInfoImpl_QueryInterface( impl->IAsyncInfoImpl_inner, iid, out );                                   \
}                                                                                                                   \
static ULONG WINAPI impl_type##_AddRef( iface_type *iface )                                                         \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    ULONG ref = InterlockedIncrement( &impl->ref );                                                                 \
    TRACE( "iface %p, ref %lu.\n", iface, ref );                                                                    \
    return ref;                                                                                                     \
}                                                                                                                   \
static ULONG WINAPI impl_type##_Release( iface_type *iface )                                                        \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    ULONG ref = InterlockedDecrement( &impl->ref );                                                                 \
    TRACE( "iface %p, ref %lu.\n", iface, ref );                                                                    \
                                                                                                                    \
    if (!ref)                                                                                                       \
    {                                                                                                               \
        /* guard against re-entry if inner releases an outer iface */                                               \
        InterlockedIncrement( &impl->ref );                                                                         \
        IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );                                                       \
        free( impl );                                                                                               \
    }                                                                                                               \
                                                                                                                    \
    return ref;                                                                                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )                        \
{                                                                                                                   \
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );                                     \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )                     \
{                                                                                                                   \
    return WindowsCreateString( L"Windows.Foundation.IAsyncOperationWithProgress`2<"cs_type_str">",                 \
                                ARRAY_SIZE(L"Windows.Foundation.IAsyncOperationWithProgress`2<"cs_type_str">"),     \
                                class_name );                                                                       \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )                       \
{                                                                                                                   \
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );                                                \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_put_Progress( iface_type *iface, progress_type *handler )                         \
{                                                                                                                   \
    FIXME( "iface %p, handler %p stub!\n", iface, handler );                                                        \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_get_Progress( iface_type *iface, progress_type **handler )                        \
{                                                                                                                   \
    FIXME( "iface %p, handler %p stub!\n", iface, handler );                                                        \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_put_Completed( iface_type *iface, completed_type *typed_handler )                 \
{                                                                                                                   \
    IAsyncOperationCompletedHandlerImpl *handler = (IAsyncOperationCompletedHandlerImpl *)typed_handler;            \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    TRACE( "iface %p, handler %p.\n", iface, handler );                                                             \
    return IAsyncInfoImpl_put_Completed( impl->IAsyncInfoImpl_inner, handler );                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_get_Completed( iface_type *iface, completed_type **typed_handler )                \
{                                                                                                                   \
    IAsyncOperationCompletedHandlerImpl **handler = (IAsyncOperationCompletedHandlerImpl **)typed_handler;          \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    TRACE( "iface %p, handler %p.\n", iface, handler );                                                             \
    return IAsyncInfoImpl_get_Completed( impl->IAsyncInfoImpl_inner, handler );                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetResults( iface_type *iface, result_type *results )                             \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    PROPVARIANT result = {.vt = propvar_type};                                                                      \
    HRESULT hr;                                                                                                     \
                                                                                                                    \
    TRACE( "iface %p, results %p.\n", iface, results );                                                             \
                                                                                                                    \
    hr = IAsyncInfoImpl_get_Result( impl->IAsyncInfoImpl_inner, &result );                                          \
                                                                                                                    \
    *results = (result_type)result.propvar_name;                                                                    \
    if (propvar_type == VT_UNKNOWN && result.punkVal) IUnknown_AddRef( result.punkVal );                            \
    PropVariantClear( &result );                                                                                    \
    return hr;                                                                                                      \
}                                                                                                                   \
static const struct iface_type##Vtbl impl_type##_vtbl =                                                             \
{                                                                                                                   \
    /* IUnknown methods */                                                                                          \
    impl_type##_QueryInterface,                                                                                     \
    impl_type##_AddRef,                                                                                             \
    impl_type##_Release,                                                                                            \
    /* IInspectable methods */                                                                                      \
    impl_type##_GetIids,                                                                                            \
    impl_type##_GetRuntimeClassName,                                                                                \
    impl_type##_GetTrustLevel,                                                                                      \
    /* IAsyncOperationWithProgress<result_type,prog_type> */                                                        \
    impl_type##_put_Progress,                                                                                       \
    impl_type##_get_Progress,                                                                                       \
    impl_type##_put_Completed,                                                                                      \
    impl_type##_get_Completed,                                                                                      \
    impl_type##_GetResults,                                                                                         \
};                                                                                                                  \
HRESULT creation_fn( IUnknown *invoker, IUnknown *param,                                                            \
        async_operation_callback callback, iface_type **out )                                                       \
{                                                                                                                   \
    struct impl_type *impl;                                                                                         \
    HRESULT hr;                                                                                                     \
                                                                                                                    \
    *out = NULL;                                                                                                    \
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;                                                 \
    impl->iface_type##_iface.lpVtbl = &impl_type##_vtbl;                                                            \
    impl->ref = 1;                                                                                                  \
                                                                                                                    \
    if (FAILED(hr = async_info_create( invoker, param, callback,                                                    \
            (IInspectable *)&impl->iface_type##_iface, NULL, NULL, &impl->IAsyncInfoImpl_inner ))                               \
            || FAILED(hr = IAsyncInfoImpl_Start( impl->IAsyncInfoImpl_inner )))                                     \
    {                                                                                                               \
        if (impl->IAsyncInfoImpl_inner) IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );                       \
        free( impl );                                                                                               \
        return hr;                                                                                                  \
    }                                                                                                               \
                                                                                                                    \
    *out = &impl->iface_type##_iface;                                                                               \
    TRACE( "created IAsyncOperationWithProgress %p.\n", *out );                                                      \
    return S_OK;                                                                                                    \
}                                                                                                                   \

struct async_buffer_uint32
{
    IAsyncOperationWithProgress_IBuffer_UINT32 IAsyncOperationWithProgress_IBuffer_UINT32_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATIONWITHPROGRESS( IAsyncOperationWithProgress_IBuffer_UINT32, \
        IAsyncOperationProgressHandler_IBuffer_UINT32, \
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32, \
        "IBuffer,UInt32", async_buffer_uint32, IBuffer*, VT_UNKNOWN, punkVal, async_operation_buffer_uint32_create )

struct async_uint32_uint32
{
    IAsyncOperationWithProgress_UINT32_UINT32 IAsyncOperationWithProgress_UINT32_UINT32_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATIONWITHPROGRESS( IAsyncOperationWithProgress_UINT32_UINT32, \
        IAsyncOperationProgressHandler_UINT32_UINT32, \
        IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32, \
        "UInt32,UInt32", async_uint32_uint32, UINT32, VT_UI4, ulVal, async_operation_uint32_uint32_create )

struct object_async
{
    IAsyncInfoImpl *inner;
    LONG ref;
};

typedef HRESULT (*completed_invoke)( IUnknown *handler, IInspectable *operation, AsyncStatus status );

struct object_async_handler
{
    IAsyncOperationCompletedHandlerImpl IAsyncOperationCompletedHandlerImpl_iface;
    const IID *iid;
    completed_invoke invoke;
    IAgileReference *reference;
    LONG ref;
};

static struct object_async_handler *impl_from_IAsyncOperationCompletedHandlerImpl(
        IAsyncOperationCompletedHandlerImpl *iface )
{
    return CONTAINING_RECORD( iface, struct object_async_handler, IAsyncOperationCompletedHandlerImpl_iface );
}

static ULONG WINAPI object_async_handler_AddRef( IAsyncOperationCompletedHandlerImpl *iface )
{
    struct object_async_handler *impl = impl_from_IAsyncOperationCompletedHandlerImpl( iface );
    return InterlockedIncrement( &impl->ref );
}

static HRESULT WINAPI object_async_handler_QueryInterface( IAsyncOperationCompletedHandlerImpl *iface, REFIID iid,
        void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IAgileObject )) return E_NOINTERFACE;
    object_async_handler_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI object_async_handler_Release( IAsyncOperationCompletedHandlerImpl *iface )
{
    struct object_async_handler *impl = impl_from_IAsyncOperationCompletedHandlerImpl( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IAgileReference_Release( impl->reference );
        free( impl );
    }
    return ref;
}

static HRESULT object_async_handler_resolve( IAsyncOperationCompletedHandlerImpl *iface, void **out )
{
    struct object_async_handler *impl = impl_from_IAsyncOperationCompletedHandlerImpl( iface );

    return IAgileReference_Resolve( impl->reference, impl->iid, out );
}

static HRESULT WINAPI object_async_handler_Invoke( IAsyncOperationCompletedHandlerImpl *iface,
        IInspectable *operation, AsyncStatus status )
{
    struct object_async_handler *impl = impl_from_IAsyncOperationCompletedHandlerImpl( iface );
    HRESULT hr, init_hr;
    IUnknown *handler;

    /* The shared engine may call us on its threadpool worker or on the setter's apartment. */
    init_hr = CoInitializeEx( NULL, COINIT_MULTITHREADED );
    if (FAILED(init_hr) && init_hr != RPC_E_CHANGED_MODE) return init_hr;

    if (SUCCEEDED(hr = object_async_handler_resolve( iface, (void **)&handler )))
    {
        hr = impl->invoke( handler, operation, status );
        IUnknown_Release( handler );
    }

    if (SUCCEEDED(init_hr)) CoUninitialize();
    return hr;
}

static const IAsyncOperationCompletedHandlerImplVtbl object_async_handler_vtbl =
{
    object_async_handler_QueryInterface,
    object_async_handler_AddRef,
    object_async_handler_Release,
    object_async_handler_Invoke,
};

static HRESULT object_async_query( struct object_async *impl, IInspectable *outer, REFIID operation_iid,
        REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, operation_iid ))
        *out = outer;
    else if (IsEqualIID( iid, &IID_IAsyncInfo ))
        *out = &impl_from_IAsyncInfoImpl( impl->inner )->IAsyncInfo_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( outer );
    return S_OK;
}

static HRESULT object_async_get_iids( REFIID iid, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = *iid;
    (*iids)[1] = IID_IAsyncInfo;
    *count = 2;
    return S_OK;
}

static HRESULT object_async_put_completed( struct object_async *impl, IInspectable *outer, IUnknown *handler,
        const IID *iid, completed_invoke invoke )
{
    struct async_info *info = impl_from_IAsyncInfoImpl( impl->inner );
    struct object_async_handler *wrapper;
    AsyncStatus status;
    HRESULT hr;

    if (FAILED(hr = IAsyncInfo_get_Status( &info->IAsyncInfo_iface, &status ))) return hr;

    /* Delegate marshaling and immediate completion can call back into the caller. */
    IInspectable_AddRef( outer );
    if (!handler) hr = IAsyncInfoImpl_put_Completed( impl->inner, NULL );
    else if (!(wrapper = calloc( 1, sizeof(*wrapper) ))) hr = E_OUTOFMEMORY;
    else
    {
        hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, iid, handler, &wrapper->reference );
        if (FAILED(hr)) free( wrapper );
        else
        {
            wrapper->IAsyncOperationCompletedHandlerImpl_iface.lpVtbl = &object_async_handler_vtbl;
            wrapper->iid = iid;
            wrapper->invoke = invoke;
            wrapper->ref = 1;
            hr = IAsyncInfoImpl_put_Completed( impl->inner, &wrapper->IAsyncOperationCompletedHandlerImpl_iface );
            object_async_handler_Release( &wrapper->IAsyncOperationCompletedHandlerImpl_iface );
        }
    }
    IInspectable_Release( outer );
    return hr;
}

static HRESULT object_async_get_completed( struct object_async *impl, void **out )
{
    IAsyncOperationCompletedHandlerImpl *handler = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    hr = IAsyncInfoImpl_get_Completed( impl->inner, &handler );
    if (handler)
    {
        if (SUCCEEDED(hr)) hr = object_async_handler_resolve( handler, out );
        IAsyncOperationCompletedHandlerImpl_Release( handler );
    }
    return hr;
}

static HRESULT object_async_get_results( struct object_async *impl, REFIID iid, void **out )
{
    PROPVARIANT result = {0};
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (SUCCEEDED(hr = IAsyncInfoImpl_get_Result( impl->inner, &result )))
    {
        if (result.vt == VT_UNKNOWN && result.punkVal) hr = IUnknown_QueryInterface( result.punkVal, iid, out );
        else if (result.vt != VT_EMPTY || !impl_from_IAsyncInfoImpl( impl->inner )->picker_cancel) hr = E_UNEXPECTED;
    }
    PropVariantClear( &result );
    return hr;
}

struct string_async
{
    IAsyncOperation_HSTRING iface;
    struct object_async async;
};

static struct object_async *string_async_impl( IAsyncOperation_HSTRING *iface )
{
    return &CONTAINING_RECORD( iface, struct string_async, iface )->async;
}

static HRESULT WINAPI string_async_QueryInterface( IAsyncOperation_HSTRING *iface, REFIID iid, void **out )
{
    return object_async_query( string_async_impl( iface ), (IInspectable *)iface, &IID_IAsyncOperation_HSTRING,
                               iid, out );
}

static ULONG WINAPI string_async_AddRef( IAsyncOperation_HSTRING *iface )
{
    return InterlockedIncrement( &string_async_impl( iface )->ref );
}

static ULONG WINAPI string_async_Release( IAsyncOperation_HSTRING *iface )
{
    struct string_async *impl = CONTAINING_RECORD( iface, struct string_async, iface );
    ULONG ref = InterlockedDecrement( &impl->async.ref );

    if (!ref)
    {
        IAsyncInfoImpl_Release( impl->async.inner );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI string_async_GetIids( IAsyncOperation_HSTRING *iface, ULONG *count, IID **iids )
{
    return object_async_get_iids( &IID_IAsyncOperation_HSTRING, count, iids );
}

static HRESULT WINAPI string_async_GetRuntimeClassName( IAsyncOperation_HSTRING *iface, HSTRING *out )
{
    static const WCHAR name[] = L"Windows.Foundation.IAsyncOperation`1<String>";

    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, out );
}

static HRESULT WINAPI string_async_GetTrustLevel( IAsyncOperation_HSTRING *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT string_async_invoke( IUnknown *handler, IInspectable *operation, AsyncStatus status )
{
    return IAsyncOperationCompletedHandler_HSTRING_Invoke( (IAsyncOperationCompletedHandler_HSTRING *)handler,
                                                           (IAsyncOperation_HSTRING *)operation, status );
}

static HRESULT WINAPI string_async_put_Completed( IAsyncOperation_HSTRING *iface,
                                                  IAsyncOperationCompletedHandler_HSTRING *handler )
{
    return object_async_put_completed( string_async_impl( iface ), (IInspectable *)iface, (IUnknown *)handler,
                                       &IID_IAsyncOperationCompletedHandler_HSTRING, string_async_invoke );
}

static HRESULT WINAPI string_async_get_Completed( IAsyncOperation_HSTRING *iface,
                                                  IAsyncOperationCompletedHandler_HSTRING **out )
{
    return object_async_get_completed( string_async_impl( iface ), (void **)out );
}

static HRESULT WINAPI string_async_GetResults( IAsyncOperation_HSTRING *iface, HSTRING *out )
{
    IPropertyValue *value;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (SUCCEEDED(hr = object_async_get_results( string_async_impl( iface ), &IID_IPropertyValue, (void **)&value )))
    {
        hr = IPropertyValue_GetString( value, out );
        IPropertyValue_Release( value );
    }
    return hr;
}

static const IAsyncOperation_HSTRINGVtbl string_async_vtbl =
{
    string_async_QueryInterface,
    string_async_AddRef,
    string_async_Release,
    string_async_GetIids,
    string_async_GetRuntimeClassName,
    string_async_GetTrustLevel,
    string_async_put_Completed,
    string_async_get_Completed,
    string_async_GetResults,
};

HRESULT async_operation_hstring_create( IUnknown *invoker, async_operation_callback callback,
        TP_CALLBACK_ENVIRON *environment, HANDLE cancel_event, IAsyncOperation_HSTRING **out )
{
    struct string_async *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->iface.lpVtbl = &string_async_vtbl;
    impl->async.ref = 1;

    if (FAILED(hr = async_info_create( invoker, NULL, callback, (IInspectable *)&impl->iface, environment,
                                      cancel_event, &impl->async.inner )))
    {
        free( impl );
        return hr;
    }

    if (FAILED(hr = IAsyncInfoImpl_Start( impl->async.inner ))) string_async_Release( &impl->iface );
    else *out = &impl->iface;
    return hr;
}

struct async_write_action
{
    IAsyncAction IAsyncAction_iface;
    struct object_async async;
};

static struct object_async *write_action_impl( IAsyncAction *iface )
{
    return &CONTAINING_RECORD( iface, struct async_write_action, IAsyncAction_iface )->async;
}

static HRESULT WINAPI write_action_QueryInterface( IAsyncAction *iface, REFIID iid, void **out )
{
    return object_async_query( write_action_impl( iface ), (IInspectable *)iface, &IID_IAsyncAction, iid, out );
}

static ULONG WINAPI write_action_AddRef( IAsyncAction *iface )
{
    return InterlockedIncrement( &write_action_impl( iface )->ref );
}

static ULONG WINAPI write_action_Release( IAsyncAction *iface )
{
    struct async_write_action *impl = CONTAINING_RECORD( iface, struct async_write_action, IAsyncAction_iface );
    ULONG ref = InterlockedDecrement( &impl->async.ref );

    if (!ref)
    {
        IAsyncInfoImpl_Release( impl->async.inner );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI write_action_GetIids( IAsyncAction *iface, ULONG *count, IID **out )
{
    return object_async_get_iids( &IID_IAsyncAction, count, out );
}

static HRESULT WINAPI write_action_GetRuntimeClassName( IAsyncAction *iface, HSTRING *out )
{
    static const WCHAR name[] = L"Windows.Foundation.IAsyncAction";
    if (!out) return E_POINTER;
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, out );
}

static HRESULT WINAPI write_action_GetTrustLevel( IAsyncAction *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT write_action_invoke( IUnknown *handler, IInspectable *operation, AsyncStatus status )
{
    return IAsyncActionCompletedHandler_Invoke( (IAsyncActionCompletedHandler *)handler,
            (IAsyncAction *)operation, status );
}

static HRESULT WINAPI write_action_put_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler *handler )
{
    return object_async_put_completed( write_action_impl( iface ), (IInspectable *)iface,
            (IUnknown *)handler, &IID_IAsyncActionCompletedHandler, write_action_invoke );
}

static HRESULT WINAPI write_action_get_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler **out )
{
    return object_async_get_completed( write_action_impl( iface ), (void **)out );
}

static HRESULT WINAPI write_action_GetResults( IAsyncAction *iface )
{
    PROPVARIANT result = {0};
    HRESULT hr = IAsyncInfoImpl_get_Result( write_action_impl( iface )->inner, &result );

    PropVariantClear( &result );
    return hr;
}

static const IAsyncActionVtbl write_action_vtbl =
{
    write_action_QueryInterface, write_action_AddRef, write_action_Release,
    write_action_GetIids, write_action_GetRuntimeClassName, write_action_GetTrustLevel,
    write_action_put_Completed, write_action_get_Completed, write_action_GetResults,
};

HRESULT async_write_action_create( IUnknown *param, async_operation_callback callback, IAsyncAction **out )
{
    struct async_write_action *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncAction_iface.lpVtbl = &write_action_vtbl;
    impl->async.ref = 1;
    if (FAILED(hr = async_info_create( NULL, param, callback, (IInspectable *)&impl->IAsyncAction_iface,
                                      NULL, NULL, &impl->async.inner )))
    {
        free( impl );
        return hr;
    }
    impl_from_IAsyncInfoImpl( impl->async.inner )->write_action = TRUE;
    if (FAILED(hr = IAsyncInfoImpl_Start( impl->async.inner )))
        IAsyncAction_Release( &impl->IAsyncAction_iface );
    else *out = &impl->IAsyncAction_iface;
    return hr;
}

#define DEFINE_OBJECT_ASYNC_IMPL( prefix, operation_type, completed_type, result_type, class_name, ... )          \
struct prefix                                                                                                     \
{                                                                                                                 \
    operation_type iface;                                                                                         \
    struct object_async async;                                                                                    \
};                                                                                                                \
static struct object_async *prefix##_impl( operation_type *iface )                                                \
{                                                                                                                 \
    return &CONTAINING_RECORD( iface, struct prefix, iface )->async;                                              \
}                                                                                                                 \
static HRESULT WINAPI prefix##_QueryInterface( operation_type *iface, REFIID iid, void **out )                    \
{                                                                                                                 \
    return object_async_query( prefix##_impl( iface ), (IInspectable *)iface, &IID_##operation_type, iid, out );  \
}                                                                                                                 \
static ULONG WINAPI prefix##_AddRef( operation_type *iface )                                                      \
{                                                                                                                 \
    return InterlockedIncrement( &prefix##_impl( iface )->ref );                                                  \
}                                                                                                                 \
static ULONG WINAPI prefix##_Release( operation_type *iface )                                                     \
{                                                                                                                 \
    struct prefix *impl = CONTAINING_RECORD( iface, struct prefix, iface );                                       \
    ULONG ref = InterlockedDecrement( &impl->async.ref );                                                         \
    if (!ref)                                                                                                     \
    {                                                                                                             \
        IAsyncInfoImpl_Release( impl->async.inner );                                                              \
        free( impl );                                                                                             \
    }                                                                                                             \
    return ref;                                                                                                   \
}                                                                                                                 \
static HRESULT WINAPI prefix##_GetIids( operation_type *iface, ULONG *count, IID **iids )                         \
{                                                                                                                 \
    return object_async_get_iids( &IID_##operation_type, count, iids );                                           \
}                                                                                                                 \
static HRESULT WINAPI prefix##_GetRuntimeClassName( operation_type *iface, HSTRING *out )                         \
{                                                                                                                 \
    if (!out) return E_POINTER;                                                                                   \
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, out );                                    \
}                                                                                                                 \
static HRESULT WINAPI prefix##_GetTrustLevel( operation_type *iface, TrustLevel *level )                          \
{                                                                                                                 \
    if (!level) return E_POINTER;                                                                                 \
    *level = BaseTrust;                                                                                           \
    return S_OK;                                                                                                  \
}                                                                                                                 \
static HRESULT prefix##_invoke( IUnknown *handler, IInspectable *operation, AsyncStatus status )                  \
{                                                                                                                 \
    return completed_type##_Invoke( (completed_type *)handler, (operation_type *)operation, status );             \
}                                                                                                                 \
static HRESULT WINAPI prefix##_put_Completed( operation_type *iface, completed_type *handler )                    \
{                                                                                                                 \
    return object_async_put_completed( prefix##_impl( iface ), (IInspectable *)iface, (IUnknown *)handler,        \
                                       &IID_##completed_type, prefix##_invoke );                                  \
}                                                                                                                 \
static HRESULT WINAPI prefix##_get_Completed( operation_type *iface, completed_type **out )                       \
{                                                                                                                 \
    return object_async_get_completed( prefix##_impl( iface ), (void **)out );                                    \
}                                                                                                                 \
static HRESULT WINAPI prefix##_GetResults( operation_type *iface, result_type **out )                             \
{                                                                                                                 \
    return object_async_get_results( prefix##_impl( iface ), &IID_##result_type, (void **)out );                  \
}                                                                                                                 \
static const operation_type##Vtbl prefix##_vtbl =                                                                 \
{                                                                                                                 \
    prefix##_QueryInterface, prefix##_AddRef, prefix##_Release,                                                   \
    prefix##_GetIids, prefix##_GetRuntimeClassName, prefix##_GetTrustLevel,                                       \
    __VA_ARGS__                                                                                                   \
    prefix##_put_Completed, prefix##_get_Completed, prefix##_GetResults,                                          \
};                                                                                                                \
static HRESULT prefix##_start( IUnknown *invoker, IUnknown *param, async_operation_callback callback,             \
        TP_CALLBACK_ENVIRON *environment, HANDLE cancel, operation_type **out )                                   \
{                                                                                                                 \
    struct prefix *impl;                                                                                          \
    HRESULT hr;                                                                                                   \
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;                                               \
    impl->iface.lpVtbl = &prefix##_vtbl;                                                                          \
    impl->async.ref = 1;                                                                                          \
    if (FAILED(hr = async_info_create( invoker, param, callback, (IInspectable *)&impl->iface, environment,       \
                                       cancel, &impl->async.inner )))                                             \
    {                                                                                                             \
        free( impl );                                                                                             \
        return hr;                                                                                                \
    }                                                                                                             \
    if (FAILED(hr = IAsyncInfoImpl_Start( impl->async.inner ))) prefix##_Release( &impl->iface );                 \
    else *out = &impl->iface;                                                                                     \
    return hr;                                                                                                    \
}

#define DEFINE_OBJECT_ASYNC( prefix, operation_type, ... )                                                        \
DEFINE_OBJECT_ASYNC_IMPL( prefix, operation_type, __VA_ARGS__ )                                                   \
HRESULT prefix##_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,                   \
                         operation_type **out )                                                                   \
{                                                                                                                 \
    return prefix##_start( invoker, param, callback, NULL, NULL, out );                                           \
}

DEFINE_OBJECT_ASYNC_IMPL( async_operation_buffer, IAsyncOperation_IBuffer, IAsyncOperationCompletedHandler_IBuffer,
        IBuffer, L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IBuffer>" )

HRESULT async_operation_buffer_create( IUnknown *invoker, async_operation_callback callback,
        TP_CALLBACK_ENVIRON *environment, HANDLE cancel_event, IAsyncOperation_IBuffer **out )
{
    return async_operation_buffer_start( invoker, NULL, callback, environment, cancel_event, out );
}

DEFINE_OBJECT_ASYNC( async_operation_basic_properties, IAsyncOperation_BasicProperties,
        IAsyncOperationCompletedHandler_BasicProperties, IBasicProperties,
        L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.FileProperties.BasicProperties>", )

DEFINE_OBJECT_ASYNC( async_operation_storage_folder, IAsyncOperation_StorageFolder,
        IAsyncOperationCompletedHandler_StorageFolder, IStorageFolder,
        L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.StorageFolder>", )

DEFINE_OBJECT_ASYNC( async_operation_storage_file, IAsyncOperation_StorageFile,
        IAsyncOperationCompletedHandler_StorageFile, IStorageFile,
        L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.StorageFile>", )

HRESULT async_operation_picker_create( IUnknown *param, async_operation_callback callback, HANDLE cancel,
        picker_commit_callback commit, IAsyncOperation_StorageFile **out )
{
    struct async_operation_storage_file *impl;
    struct async_info *inner;
    HANDLE event;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!param || !callback || !cancel || !commit) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!DuplicateHandle( GetCurrentProcess(), cancel, GetCurrentProcess(), &event, 0, FALSE, DUPLICATE_SAME_ACCESS ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( impl );
        return hr;
    }

    impl->iface.lpVtbl = &async_operation_storage_file_vtbl;
    impl->async.ref = 1;
    hr = async_info_create( NULL, param, callback, (IInspectable *)&impl->iface, NULL, NULL, &impl->async.inner );
    if (FAILED(hr))
    {
        CloseHandle( event );
        free( impl );
        return hr;
    }
    inner = impl_from_IAsyncInfoImpl( impl->async.inner );
    inner->picker_cancel = event;
    inner->picker_commit = commit;
    if (FAILED(hr = IAsyncInfoImpl_Start( impl->async.inner ))) async_operation_storage_file_Release( &impl->iface );
    else *out = &impl->iface;
    return hr;
}

DEFINE_OBJECT_ASYNC( async_operation_input_stream, IAsyncOperation_IInputStream,
        IAsyncOperationCompletedHandler_IInputStream, IInputStream,
        L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IInputStream>", )

static HRESULT WINAPI async_read_put_Progress( IAsyncOperationWithProgress_IBuffer_UINT32 *iface,
        IAsyncOperationProgressHandler_IBuffer_UINT32 *handler )
{
    FIXME( "iface %p, handler %p stub!\n", iface, handler );
    return E_NOTIMPL;
}

static HRESULT WINAPI async_read_get_Progress( IAsyncOperationWithProgress_IBuffer_UINT32 *iface,
        IAsyncOperationProgressHandler_IBuffer_UINT32 **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

#define ASYNC_READ_PROGRESS_METHODS async_read_put_Progress, async_read_get_Progress,
DEFINE_OBJECT_ASYNC( async_operation_file_read, IAsyncOperationWithProgress_IBuffer_UINT32,
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32, IBuffer,
        L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer,UInt32>",
        ASYNC_READ_PROGRESS_METHODS )
