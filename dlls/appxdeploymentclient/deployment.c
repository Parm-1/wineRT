/*
 * Asynchronous development package registration
 *
 * Copyright 2026 Parminder Sandhal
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

#include "private.h"
#include "roapi.h"
#include "winreg.h"
#include "wine/appmodel.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

typedef IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress deployment_async;
typedef IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress deployment_completed;
typedef IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress deployment_progress;

struct deployment_result
{
    IDeploymentResult IDeploymentResult_iface;
    LONG ref;
    GUID activity_id;
    HRESULT error;
};

struct deployment_operation
{
    deployment_async IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    UINT32 id;
    AsyncStatus status;
    HRESULT error;
    BOOL closed, completed_assigned, completed_invoked, cancel_requested, remove;
    IAgileReference *completed, *progress;
    struct deployment_result *result;
    HKEY user;
    WCHAR *path;
};

static struct deployment_result *impl_from_IDeploymentResult( IDeploymentResult *iface )
{
    return CONTAINING_RECORD( iface, struct deployment_result, IDeploymentResult_iface );
}

static HRESULT WINAPI result_QueryInterface( IDeploymentResult *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IAgileObject ) && !IsEqualGUID( iid, &IID_IDeploymentResult )) return E_NOINTERFACE;
    IDeploymentResult_AddRef( (*out = iface) );
    return S_OK;
}

static ULONG WINAPI result_AddRef( IDeploymentResult *iface )
{
    return InterlockedIncrement( &impl_from_IDeploymentResult( iface )->ref );
}

static ULONG WINAPI result_Release( IDeploymentResult *iface )
{
    struct deployment_result *impl = impl_from_IDeploymentResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI result_GetIids( IDeploymentResult *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    **iids = IID_IDeploymentResult;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI result_GetRuntimeClassName( IDeploymentResult *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Management.Deployment.DeploymentResult";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI result_GetTrustLevel( IDeploymentResult *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI result_get_ErrorText( IDeploymentResult *iface, HSTRING *value )
{
    struct deployment_result *impl = impl_from_IDeploymentResult( iface );
    HRESULT error = InterlockedCompareExchange( &impl->error, 0, 0 );
    WCHAR fallback[64];
    WCHAR *message = NULL;
    DWORD len = 0;
    HRESULT hr;

    if (FAILED(error))
        len = FormatMessageW( FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS,
                              NULL, error, 0, (WCHAR *)&message, 0, NULL );
    if (!len && FAILED(error))
    {
        swprintf( fallback, ARRAY_SIZE(fallback), L"Package deployment failed (0x%08lx).", error );
        hr = WindowsCreateString( fallback, wcslen( fallback ), value );
    }
    else hr = WindowsCreateString( message, len, value );
    LocalFree( message );
    return hr;
}

static HRESULT WINAPI result_get_ActivityId( IDeploymentResult *iface, GUID *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IDeploymentResult( iface )->activity_id;
    return S_OK;
}

static HRESULT WINAPI result_get_ExtendedErrorCode( IDeploymentResult *iface, HRESULT *value )
{
    if (!value) return E_POINTER;
    *value = InterlockedCompareExchange( &impl_from_IDeploymentResult( iface )->error, 0, 0 );
    return S_OK;
}

static const struct IDeploymentResultVtbl result_vtbl =
{
    result_QueryInterface,
    result_AddRef,
    result_Release,
    result_GetIids,
    result_GetRuntimeClassName,
    result_GetTrustLevel,
    result_get_ErrorText,
    result_get_ActivityId,
    result_get_ExtendedErrorCode,
};

static struct deployment_operation *impl_from_deployment_async( deployment_async *iface )
{
    return CONTAINING_RECORD( iface, struct deployment_operation,
                             IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface );
}

static HRESULT WINAPI operation_QueryInterface( deployment_async *iface, REFIID iid, void **out )
{
    struct deployment_operation *impl = impl_from_deployment_async( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress )) *out = iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo )) *out = &impl->IAsyncInfo_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI operation_AddRef( deployment_async *iface )
{
    return InterlockedIncrement( &impl_from_deployment_async( iface )->ref );
}

static ULONG WINAPI operation_Release( deployment_async *iface )
{
    struct deployment_operation *impl = impl_from_deployment_async( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->completed) IAgileReference_Release( impl->completed );
        if (impl->progress) IAgileReference_Release( impl->progress );
        IDeploymentResult_Release( &impl->result->IDeploymentResult_iface );
        if (impl->user) RegCloseKey( impl->user );
        DeleteCriticalSection( &impl->cs );
        free( impl->path );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI operation_GetIids( deployment_async *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress;
    (*iids)[1] = IID_IAsyncInfo;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI operation_GetRuntimeClassName( deployment_async *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Foundation.IAsyncOperationWithProgress`2<"
        "Windows.Management.Deployment.DeploymentResult,Windows.Management.Deployment.DeploymentProgress>";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI operation_GetTrustLevel( deployment_async *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

/* Take the delegate reference under the lock, but resolve and call outside it.
 * A delegate may query, close, or release the operation from its callback. */
static void invoke_completed( struct deployment_operation *impl )
{
    IAgileReference *reference = NULL, *stored, *progress = NULL;
    deployment_completed *handler;
    AsyncStatus status;

    EnterCriticalSection( &impl->cs );
    status = impl->status;
    if (!impl->closed && status != Started && impl->completed && !impl->completed_invoked)
    {
        impl->completed_invoked = TRUE;
        reference = impl->completed;
        IAgileReference_AddRef( reference );
        /* Progress stops before completion is delivered. Keep the old delegate
         * alive through Invoke without taking a replacement installed there. */
        progress = impl->progress;
        impl->progress = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (!reference) return;
    if (SUCCEEDED(IAgileReference_Resolve( reference,
            &IID_IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress, (void **)&handler )))
    {
        IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress_Invoke( handler,
                &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface, status );
        IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress_Release( handler );
    }
    /* The handler remains observable until its invocation has returned. */
    EnterCriticalSection( &impl->cs );
    stored = impl->completed;
    impl->completed = NULL;
    LeaveCriticalSection( &impl->cs );
    if (stored) IAgileReference_Release( stored );
    IAgileReference_Release( reference );
    if (progress) IAgileReference_Release( progress );
}

static HRESULT WINAPI operation_put_Progress( deployment_async *iface, deployment_progress *handler )
{
    struct deployment_operation *impl = impl_from_deployment_async( iface );
    IAgileReference *reference = NULL, *old = NULL;
    HRESULT hr = S_OK;

    operation_AddRef( iface );
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr)) goto done;
    if (handler && FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT,
            &IID_IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress, (IUnknown *)handler, &reference ))) goto done;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    else
    {
        old = impl->progress;
        impl->progress = reference;
        reference = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (reference) IAgileReference_Release( reference );
    if (old) IAgileReference_Release( old );
done:
    operation_Release( iface );
    return hr;
}

static HRESULT get_handler( struct deployment_operation *impl, BOOL completed, REFIID iid, void **out )
{
    IAgileReference *reference = NULL;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    else if ((reference = completed ? impl->completed : impl->progress)) IAgileReference_AddRef( reference );
    LeaveCriticalSection( &impl->cs );
    if (reference)
    {
        hr = IAgileReference_Resolve( reference, iid, out );
        IAgileReference_Release( reference );
    }
    return hr;
}

static HRESULT WINAPI operation_get_Progress( deployment_async *iface, deployment_progress **handler )
{
    return get_handler( impl_from_deployment_async( iface ), FALSE,
            &IID_IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress, (void **)handler );
}

static HRESULT WINAPI operation_put_Completed( deployment_async *iface, deployment_completed *handler )
{
    struct deployment_operation *impl = impl_from_deployment_async( iface );
    IAgileReference *reference = NULL;
    HRESULT hr = S_OK;

    operation_AddRef( iface );
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->completed_assigned) hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr)) goto done;
    if (handler && FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT,
            &IID_IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress,
            (IUnknown *)handler, &reference ))) goto done;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->completed_assigned) hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    else
    {
        impl->completed_assigned = TRUE;
        impl->completed = reference;
        reference = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (reference) IAgileReference_Release( reference );
    if (SUCCEEDED(hr)) invoke_completed( impl );
done:
    operation_Release( iface );
    return hr;
}

static HRESULT WINAPI operation_get_Completed( deployment_async *iface, deployment_completed **handler )
{
    return get_handler( impl_from_deployment_async( iface ), TRUE,
            &IID_IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress, (void **)handler );
}

static HRESULT WINAPI operation_GetResults( deployment_async *iface, IDeploymentResult **result )
{
    struct deployment_operation *impl = impl_from_deployment_async( iface );
    HRESULT hr = S_OK;

    if (!result) return E_POINTER;
    *result = NULL;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    else IDeploymentResult_AddRef( (*result = &impl->result->IDeploymentResult_iface) );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static const struct IAsyncOperationWithProgress_DeploymentResult_DeploymentProgressVtbl operation_vtbl =
{
    operation_QueryInterface,
    operation_AddRef,
    operation_Release,
    operation_GetIids,
    operation_GetRuntimeClassName,
    operation_GetTrustLevel,
    operation_put_Progress,
    operation_get_Progress,
    operation_put_Completed,
    operation_get_Completed,
    operation_GetResults,
};

DEFINE_IINSPECTABLE( async_info, IAsyncInfo, struct deployment_operation,
                    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface )

static HRESULT WINAPI async_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct deployment_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;
    if (!id) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    *id = impl->id;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI async_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct deployment_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;
    if (!status) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    *status = impl->closed ? 4 /* Closed */ : impl->status;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI async_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error )
{
    struct deployment_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;
    if (!error) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    *error = impl->closed ? hr : impl->error;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI async_info_Cancel( IAsyncInfo *iface )
{
    struct deployment_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;
    EnterCriticalSection( &impl->cs );
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->status == Started) impl->cancel_requested = TRUE;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI async_info_Close( IAsyncInfo *iface )
{
    struct deployment_operation *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;
    EnterCriticalSection( &impl->cs );
    if (impl->status == Started) hr = E_ILLEGAL_STATE_CHANGE;
    else impl->closed = TRUE;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static const struct IAsyncInfoVtbl async_info_vtbl =
{
    async_info_QueryInterface,
    async_info_AddRef,
    async_info_Release,
    async_info_GetIids,
    async_info_GetRuntimeClassName,
    async_info_GetTrustLevel,
    async_info_get_Id,
    async_info_get_Status,
    async_info_get_ErrorCode,
    async_info_Cancel,
    async_info_Close,
};

static void report_progress( struct deployment_operation *impl, UINT32 percentage )
{
    deployment_async *iface = &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface;
    DeploymentProgress value = {DeploymentProgressState_Processing, percentage};
    deployment_progress *handler;

    if (SUCCEEDED(operation_get_Progress( iface, &handler )) && handler)
    {
        IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress_Invoke( handler, iface, value );
        IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress_Release( handler );
    }
}

static void CALLBACK deployment_callback( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct deployment_operation *impl = context;
    struct wine_package_data *data = NULL;
    WCHAR *name = NULL;
    HKEY key;
    LONG status;
    BOOL completed, canceled;
    HRESULT hr, init_hr, extended_error = S_OK;

    TRACE( "operation %p, remove %u.\n", impl, impl->remove );
    init_hr = hr = RoInitialize( RO_INIT_MULTITHREADED );
    if (SUCCEEDED(hr))
    {
        report_progress( impl, 0 );
        EnterCriticalSection( &impl->cs );
        canceled = impl->cancel_requested;
        LeaveCriticalSection( &impl->cs );
        if (!impl->remove && !canceled) hr = package_manifest_read( impl->path, &name, &data, &extended_error );
    }
    EnterCriticalSection( &impl->cs );
    if (impl->cancel_requested)
    {
        impl->error = S_OK;
        InterlockedExchange( &impl->result->error, HRESULT_FROM_WIN32( ERROR_INSTALL_CANCEL ) );
        impl->status = Canceled;
    }
    else
    {
        if (SUCCEEDED(hr))
        {
            if (impl->remove)
            {
                if (!(status = RegOpenKeyExW( impl->user, WINE_PACKAGE_REGISTRY_KEY, 0, KEY_SET_VALUE, &key )))
                {
                    status = RegDeleteValueW( key, impl->path );
                    RegCloseKey( key );
                }
                if (status == ERROR_FILE_NOT_FOUND) status = ERROR_INSTALL_PACKAGE_NOT_FOUND;
            }
            else if (!(status = RegCreateKeyExW( impl->user, WINE_PACKAGE_REGISTRY_KEY, 0, NULL, 0,
                                                KEY_SET_VALUE, NULL, &key, NULL )))
            {
                status = RegSetValueExW( key, name, 0, REG_BINARY, (BYTE *)data, data->size );
                RegCloseKey( key );
            }
            hr = HRESULT_FROM_WIN32( status );
        }
        impl->error = hr;
        InterlockedExchange( &impl->result->error, FAILED(extended_error) ? extended_error : hr );
        impl->status = FAILED(hr) ? Error : Completed;
    }
    completed = impl->status == Completed;
    LeaveCriticalSection( &impl->cs );
    free( data );
    free( name );
    if (completed) report_progress( impl, 100 );
    invoke_completed( impl );
    if (SUCCEEDED(init_hr)) RoUninitialize();
    operation_Release( &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface );
}

HRESULT deployment_operation_create( const WCHAR *path, BOOL remove, deployment_async **out )
{
    static LONG next_id;
    struct deployment_operation *impl;
    HRESULT hr;
    LONG status;

    TRACE( "path %s, remove %u, out %p.\n", debugstr_w(path), remove, out );
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!(impl->path = wcsdup( path )) || !(impl->result = calloc( 1, sizeof(*impl->result) )))
    {
        free( impl->path );
        free( impl );
        return E_OUTOFMEMORY;
    }
    impl->result->IDeploymentResult_iface.lpVtbl = &result_vtbl;
    impl->result->ref = 1;
    impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface.lpVtbl = &operation_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &async_info_vtbl;
    impl->ref = 1;
    do impl->id = InterlockedIncrement( &next_id ); while (!impl->id);
    impl->status = Started;
    impl->remove = remove;
    InitializeCriticalSectionEx( &impl->cs, 0, 0 );
    hr = CoCreateGuid( &impl->result->activity_id );
    if (SUCCEEDED(hr) && (status = RegOpenCurrentUser( KEY_READ | KEY_WRITE, &impl->user ))) hr = HRESULT_FROM_WIN32( status );
    if (FAILED(hr)) goto failed;

    /* The worker owns a reference even when the caller immediately releases. */
    operation_AddRef( &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface );
    if (!TrySubmitThreadpoolCallback( deployment_callback, impl, NULL ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        operation_Release( &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface );
        goto failed;
    }
    *out = &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface;
    return S_OK;

failed:
    operation_Release( &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface );
    return hr;
}
