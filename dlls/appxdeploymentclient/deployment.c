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

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "private.h"
#include "localstate.h"
#include "aclapi.h"
#include "appxpackaging.h"
#include "msopc.h"
#include "roapi.h"
#include "shlwapi.h"
#include "userenv.h"
#include "winreg.h"
#undef FileAttributes /* WinRT enum collides with NT file information fields. */
#include "winternl.h"
#include "winioctl.h"
#include "wine/appmodel.h"
#include "wine/appx_file_plan.h"
#include "wine/appx_loose.h"
#include "wine/appx_recovery.h"
#include "wine/appxpackaging.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

typedef IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress deployment_async;
typedef IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress deployment_completed;
typedef IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress deployment_progress;

/* Family-independent capability entry prepended by Windows package deployment. */
static const struct
{
    BYTE revision;
    BYTE sub_authority_count;
    SID_IDENTIFIER_AUTHORITY identifier_authority;
    DWORD sub_authority[10];
} package_capability_sid =
{
    SID_REVISION, 10, {{0, 0, 0, 0, 0, 15}},
    {3, 1024, 3635283841u, 2530182609u, 996808640u, 1887759898u,
     3848208603u, 3313616867u, 983405619u, 2501854204u}
};

enum package_condition_opcode
{
    PACKAGE_CONDITION_STRING = 0x10,
    PACKAGE_CONDITION_CONTAINS = 0x86,
    PACKAGE_CONDITION_LOCAL = 0xf8
};

static const WCHAR package_condition_attribute[] = L"WIN://SYSAPPID";

#define PACKAGE_REGISTRATION_RID 3

struct deployment_result
{
    IDeploymentResult IDeploymentResult_iface;
    LONG ref;
    GUID activity_id;
    HSTRING error_text;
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
    BOOL closed, completed_assigned, completed_invoked, cancel_requested, install_admitted;
    enum deployment_kind kind;
    DeploymentOptions add_options;
    RemovalOptions removal_options;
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
    if (!ref)
    {
        WindowsDeleteString( impl->error_text );
        free( impl );
    }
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

    /* The worker publishes the optional text before publishing the error. */
    if (FAILED(error) && impl->error_text) return WindowsDuplicateString( impl->error_text, value );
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
    else if (impl->status == Started && !impl->install_admitted) impl->cancel_requested = TRUE;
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

struct package_registry_value
{
    BYTE *data;
    DWORD size;
    DWORD type;
    BOOL present;
};

enum package_acl_action
{
    PACKAGE_ACL_NONE,
    PACKAGE_ACL_PREPEND,
    PACKAGE_ACL_INSERT_SID,
    PACKAGE_ACL_REMOVE_SID
};

static void write_uint32( BYTE **cursor, DWORD value )
{
    memcpy( *cursor, &value, sizeof(value) );
    *cursor += sizeof(value);
}

static SIZE_T allowed_ace_size( PSID sid )
{
    return offsetof(ACCESS_ALLOWED_ACE, SidStart) + GetLengthSid( sid );
}

static SIZE_T callback_ace_size( PSID sid, const WCHAR *family )
{
    SIZE_T condition = 4 + 1 + sizeof(DWORD) +
                       (ARRAY_SIZE(package_condition_attribute) - 1) * sizeof(WCHAR) +
                       1 + sizeof(DWORD) + wcslen( family ) * sizeof(WCHAR) + 1;

    condition = (condition + sizeof(DWORD) - 1) & ~(sizeof(DWORD) - 1);
    return allowed_ace_size( sid ) + condition;
}

static HRESULT add_callback_ace( PACL acl, PSID sid, const WCHAR *family )
{
    ACCESS_ALLOWED_ACE *allowed;
    SIZE_T family_size = wcslen( family ) * sizeof(WCHAR);
    SIZE_T ace_size = callback_ace_size( sid, family );
    SIZE_T sid_size = GetLengthSid( sid );
    ACE_HEADER *header;
    BYTE *cursor, *sid_data;
    HRESULT hr = S_OK;

    if (ace_size > MAXWORD || family_size > MAXDWORD) return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
    if (!(header = calloc( 1, ace_size ))) return E_OUTOFMEMORY;
    header->AceType = ACCESS_ALLOWED_CALLBACK_ACE_TYPE;
    header->AceFlags = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
    header->AceSize = ace_size;
    allowed = (ACCESS_ALLOWED_ACE *)header;
    allowed->Mask = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    sid_data = (BYTE *)header + offsetof(ACCESS_ALLOWED_ACE, SidStart);
    if (!CopySid( sid_size, sid_data, sid ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto done;
    }
    cursor = sid_data + sid_size;
    memcpy( cursor, "artx", 4 );
    cursor += 4;
    *cursor++ = PACKAGE_CONDITION_LOCAL;
    write_uint32( &cursor, (ARRAY_SIZE(package_condition_attribute) - 1) * sizeof(WCHAR) );
    memcpy( cursor, package_condition_attribute,
            (ARRAY_SIZE(package_condition_attribute) - 1) * sizeof(WCHAR) );
    cursor += (ARRAY_SIZE(package_condition_attribute) - 1) * sizeof(WCHAR);
    *cursor++ = PACKAGE_CONDITION_STRING;
    write_uint32( &cursor, family_size );
    memcpy( cursor, family, family_size );
    cursor += family_size;
    *cursor = PACKAGE_CONDITION_CONTAINS;
    if (!AddAce( acl, ACL_REVISION, MAXDWORD, header, header->AceSize ))
        hr = HRESULT_FROM_WIN32( GetLastError() );
done:
    free( header );
    return hr;
}

static HRESULT derive_registration_sid( const WCHAR *family, PSID *registration_sid )
{
    SID_IDENTIFIER_AUTHORITY authority = {SECURITY_APP_PACKAGE_AUTHORITY};
    PSID sid;
    HRESULT hr;

    *registration_sid = NULL;
    if (FAILED(hr = DeriveAppContainerSidFromAppContainerName( family, &sid ))) return hr;
    if (!IsValidSid( sid ) || *GetSidSubAuthorityCount( sid ) != SECURITY_APP_PACKAGE_RID_COUNT ||
        memcmp( GetSidIdentifierAuthority( sid ), &authority, sizeof(authority) ) ||
        *GetSidSubAuthority( sid, 0 ) != SECURITY_APP_PACKAGE_BASE_RID)
    {
        FreeSid( sid );
        return HRESULT_FROM_WIN32( ERROR_INVALID_SID );
    }
    *GetSidSubAuthority( sid, 0 ) = PACKAGE_REGISTRATION_RID;
    *registration_sid = sid;
    return S_OK;
}

static HRESULT create_package_prefix( const WCHAR *family, PACL *result )
{
    BYTE system_buffer[SECURITY_MAX_SID_SIZE], local_buffer[SECURITY_MAX_SID_SIZE];
    BYTE network_buffer[SECURITY_MAX_SID_SIZE], restricted_buffer[SECURITY_MAX_SID_SIZE];
    BYTE users_buffer[SECURITY_MAX_SID_SIZE];
    DWORD system_size = sizeof(system_buffer), local_size = sizeof(local_buffer);
    DWORD network_size = sizeof(network_buffer), restricted_size = sizeof(restricted_buffer);
    DWORD users_size = sizeof(users_buffer);
    PSID fixed = (PSID)&package_capability_sid, registration = NULL;
    PSID system = system_buffer, local = local_buffer, network = network_buffer;
    PSID restricted = restricted_buffer, users = users_buffer;
    SIZE_T size;
    PACL acl = NULL;
    HRESULT hr;

    *result = NULL;
    if (!IsValidSid( fixed )) return HRESULT_FROM_WIN32( ERROR_INVALID_SID );
    if (!CreateWellKnownSid( WinLocalSystemSid, NULL, system, &system_size ) ||
        !CreateWellKnownSid( WinLocalServiceSid, NULL, local, &local_size ) ||
        !CreateWellKnownSid( WinNetworkServiceSid, NULL, network, &network_size ) ||
        !CreateWellKnownSid( WinRestrictedCodeSid, NULL, restricted, &restricted_size ) ||
        !CreateWellKnownSid( WinBuiltinUsersSid, NULL, users, &users_size ))
        return HRESULT_FROM_WIN32( GetLastError() );
    if (FAILED(hr = derive_registration_sid( family, &registration ))) return hr;
    size = sizeof(ACL) + 2 * allowed_ace_size( fixed ) + 2 * allowed_ace_size( system ) +
           allowed_ace_size( local ) + allowed_ace_size( network ) + allowed_ace_size( restricted ) +
           callback_ace_size( users, family ) + allowed_ace_size( registration ) + allowed_ace_size( users );
    if (size > MAXWORD)
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
        goto done;
    }
    if (!(acl = malloc( size )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (!InitializeAcl( acl, size, ACL_REVISION ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, 0, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, fixed ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE,
                               GENERIC_READ | GENERIC_EXECUTE, fixed ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, 0, FILE_ALL_ACCESS, system ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE,
                               GENERIC_ALL, system ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, local ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, network ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, restricted ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto done;
    }
    if (FAILED(hr = add_callback_ace( acl, users, family ))) goto done;
    if (!AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, registration ) ||
        !AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_GENERIC_READ, users ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto done;
    }
    if (!IsValidAcl( acl ) || acl->AceCount != 10)
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
        goto done;
    }
    *result = acl;
    acl = NULL;
    hr = S_OK;
done:
    free( acl );
    if (registration) FreeSid( registration );
    return hr;
}

static BOOL equal_ace( PACL left, DWORD left_index, PACL right, DWORD right_index )
{
    ACE_HEADER *left_ace, *right_ace;

    return GetAce( left, left_index, (void **)&left_ace ) &&
           GetAce( right, right_index, (void **)&right_ace ) &&
           left_ace->AceSize == right_ace->AceSize && !memcmp( left_ace, right_ace, left_ace->AceSize );
}

/* GetAce/IsValidAcl do not establish that a counted SID fits its ACE. Check
 * the serialized bounds before either is used to inspect untrusted bytes. */
static BOOL valid_package_acl( PACL acl )
{
    SIZE_T offset = sizeof(ACL), sid_size;
    ACE_HEADER *ace;
    SID *sid;
    DWORD i;

    if (!acl) return TRUE;
    if (acl->AclSize < sizeof(ACL)) return FALSE;
    for (i = 0; i < acl->AceCount; ++i)
    {
        if (offset > acl->AclSize || acl->AclSize - offset < sizeof(*ace)) return FALSE;
        ace = (ACE_HEADER *)((BYTE *)acl + offset);
        if (ace->AceSize < sizeof(*ace) || ace->AceSize % sizeof(DWORD) ||
            ace->AceSize > acl->AclSize - offset) return FALSE;
        if (ace->AceType == ACCESS_ALLOWED_ACE_TYPE || ace->AceType == ACCESS_DENIED_ACE_TYPE ||
            ace->AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE || ace->AceType == SYSTEM_AUDIT_ACE_TYPE ||
            ace->AceType == SYSTEM_ALARM_ACE_TYPE || ace->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
        {
            if (ace->AceSize < offsetof(ACCESS_ALLOWED_ACE, SidStart) + offsetof(SID, SubAuthority))
                return FALSE;
            sid = (SID *)((BYTE *)ace + offsetof(ACCESS_ALLOWED_ACE, SidStart));
            sid_size = offsetof(SID, SubAuthority) + sid->SubAuthorityCount * sizeof(DWORD);
            if (sid->Revision != SID_REVISION || sid->SubAuthorityCount > SID_MAX_SUB_AUTHORITIES ||
                sid_size > ace->AceSize - offsetof(ACCESS_ALLOWED_ACE, SidStart)) return FALSE;
        }
        offset += ace->AceSize;
    }
    return IsValidAcl( acl );
}

struct package_acl_view
{
    PACL acl;
    ACE_HEADER **ordered, **sorted;
    BOOL stable;
};

static int compare_package_ace( const void *left, const void *right )
{
    const ACE_HEADER *a = *(const ACE_HEADER *const *)left, *b = *(const ACE_HEADER *const *)right;

    if (a->AceSize != b->AceSize) return a->AceSize < b->AceSize ? -1 : 1;
    return memcmp( a, b, a->AceSize );
}

/* Keep the comparison count bounded for adversarial ACL order as well. */
static void sort_package_aces( ACE_HEADER **aces, DWORD count )
{
    DWORD start, end, root, child;
    ACE_HEADER *value;

    if (count < 2) return;
    start = count / 2;
    end = count;
    while (end > 1)
    {
        if (start) value = aces[--start];
        else
        {
            value = aces[--end];
            aces[end] = aces[0];
        }
        root = start;
        while ((child = 2 * root + 1) < end)
        {
            if (child + 1 < end && compare_package_ace( &aces[child], &aces[child + 1] ) < 0) child++;
            if (compare_package_ace( &value, &aces[child] ) >= 0) break;
            aces[root] = aces[child];
            root = child;
        }
        aces[root] = value;
    }
}

static HRESULT index_package_acl( PACL acl, struct package_acl_view *view )
{
    ACE_HEADER *ace;
    DWORD i;

    memset( view, 0, sizeof(*view) );
    view->acl = acl;
    view->stable = TRUE;
    if (!valid_package_acl( acl )) return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
    if (!acl || !acl->AceCount) return S_OK;
    if (!(view->ordered = malloc( 2 * acl->AceCount * sizeof(*view->ordered) ))) return E_OUTOFMEMORY;
    view->sorted = view->ordered + acl->AceCount;
    ace = (ACE_HEADER *)(acl + 1);
    for (i = 0; i < acl->AceCount; ++i)
    {
        view->ordered[i] = view->sorted[i] = ace;
        ace = (ACE_HEADER *)((BYTE *)ace + ace->AceSize);
    }
    sort_package_aces( view->sorted, acl->AceCount );
    for (i = 1; i < acl->AceCount; ++i)
    {
        ace = view->sorted[i];
        if ((ace->AceType == ACCESS_ALLOWED_ACE_TYPE || ace->AceType == ACCESS_DENIED_ACE_TYPE) &&
            !compare_package_ace( &view->sorted[i - 1], &view->sorted[i] )) view->stable = FALSE;
    }
    return S_OK;
}

static BOOL equal_indexed_ace( const struct package_acl_view *view, DWORD index, PACL prefix, DWORD prefix_index )
{
    ACE_HEADER *ace;

    if (!view->acl || index >= view->acl->AceCount || !GetAce( prefix, prefix_index, (void **)&ace )) return FALSE;
    return !compare_package_ace( &view->ordered[index], &ace );
}

static DWORD find_package_prefixes( const struct package_acl_view *view, PACL prefix, BOOL registered, DWORD *start )
{
    DWORD i, j, matches = 0, count = registered ? 10 : 9;

    if (!view->acl || view->acl->AceCount < count) return 0;
    for (j = 0; j <= view->acl->AceCount - count; ++j)
    {
        for (i = 0; i < 8; ++i) if (!equal_indexed_ace( view, j + i, prefix, i )) break;
        if (i != 8) continue;
        if (registered && !equal_indexed_ace( view, j + 8, prefix, 8 )) continue;
        if (!equal_indexed_ace( view, j + (registered ? 9 : 8), prefix, 9 )) continue;
        if (!matches) *start = j;
        matches++;
    }
    return matches;
}

static DWORD count_equal_aces( const struct package_acl_view *view, PACL prefix, DWORD prefix_index )
{
    DWORD low = 0, high = view->acl ? view->acl->AceCount : 0, first, middle, count = high;
    ACE_HEADER *ace;

    GetAce( prefix, prefix_index, (void **)&ace );
    while (low < high)
    {
        middle = low + (high - low) / 2;
        if (compare_package_ace( &view->sorted[middle], &ace ) < 0) low = middle + 1;
        else high = middle;
    }
    first = low;
    high = count;
    while (low < high)
    {
        middle = low + (high - low) / 2;
        if (compare_package_ace( &view->sorted[middle], &ace ) <= 0) low = middle + 1;
        else high = middle;
    }
    return low - first;
}

/* These are syntactic tags, not authenticated ownership. In particular an
 * identical user-authored tag cannot be distinguished from a producer tag. */
static BOOL package_tag_candidate( const struct package_acl_view *view, DWORD index, PACL prefix )
{
    ACCESS_ALLOWED_ACE *ace, *callback;
    SID *sid;
    SID_IDENTIFIER_AUTHORITY authority = {SECURITY_APP_PACKAGE_AUTHORITY};

    if (index >= view->acl->AceCount) return FALSE;
    ace = (ACCESS_ALLOWED_ACE *)view->ordered[index];
    if (ace->Header.AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE)
    {
        GetAce( prefix, 7, (void **)&callback );
        return EqualSid( &ace->SidStart, &callback->SidStart );
    }
    if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) return FALSE;
    sid = (SID *)&ace->SidStart;
    return sid->SubAuthorityCount == SECURITY_APP_PACKAGE_RID_COUNT &&
           !memcmp( &sid->IdentifierAuthority, &authority, sizeof(authority) ) &&
           sid->SubAuthority[0] == PACKAGE_REGISTRATION_RID;
}

/* Read only the source-form callback envelope. Rebuilding and comparing the
 * complete ACE checks flags, masks, opcodes, lengths and zero padding. */
static HRESULT prefix_from_callback( const struct package_acl_view *view, DWORD index, PACL model, PACL *result )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    ACCESS_ALLOWED_ACE *ace, *callback;
    const BYTE *cursor, *end;
    DWORD size, i;
    HRESULT hr;

    *result = NULL;
    if (index >= view->acl->AceCount) goto invalid;
    ace = (ACCESS_ALLOWED_ACE *)view->ordered[index];
    GetAce( model, 7, (void **)&callback );
    if (ace->Header.AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE ||
        !EqualSid( &ace->SidStart, &callback->SidStart )) goto invalid;
    cursor = (BYTE *)&ace->SidStart + GetLengthSid( &ace->SidStart );
    end = (BYTE *)ace + ace->Header.AceSize;
    size = 4 + 1 + sizeof(DWORD) + (ARRAY_SIZE(package_condition_attribute) - 1) * sizeof(WCHAR) + 1;
    if (end - cursor < size + sizeof(DWORD)) goto invalid;
    cursor += size;
    memcpy( &size, cursor, sizeof(size) );
    cursor += sizeof(size);
    if (!size || size % sizeof(WCHAR) || size > sizeof(family) - sizeof(WCHAR) || end - cursor < size)
        goto invalid;
    memcpy( family, cursor, size );
    for (i = 0; i < size / sizeof(WCHAR); ++i) if (!family[i]) goto invalid;
    family[i] = 0;
    if (FAILED(hr = create_package_prefix( family, result ))) return hr;
    if (equal_indexed_ace( view, index, *result, 7 )) return S_OK;
    free( *result );
    *result = NULL;
invalid:
    return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
}

/* Normalizing successive prepends produces C[7] Q1 R1? W Q2 R2? ... .
 * Recognize that ordered region, followed by an opaque tag-free suffix. */
static HRESULT find_normalized_package( const struct package_acl_view *view, PACL target, DWORD *insert, DWORD *skip, BOOL *found )
{
    PACL current = NULL, *families = NULL;
    ACE_HEADER **registrations = NULL;
    PACL acl = view->acl;
    DWORD i, j, count = 0, position = 7, registration;
    BOOL first = TRUE;
    HRESULT hr = HRESULT_FROM_WIN32( ERROR_INVALID_ACL );

    *found = FALSE;
    if (!acl || acl->AceCount < 9) return S_OK;
    for (i = 0; i < 7; ++i) if (!equal_indexed_ace( view, i, target, i )) return S_OK;
    /* Each callback consumes at least an ACE header; the count was validated
     * against the serialized ACL before these bounded arrays are allocated. */
    if (!(families = calloc( acl->AceCount, sizeof(*families) ))) return E_OUTOFMEMORY;
    if (!(registrations = malloc( acl->AceCount * sizeof(*registrations) )))
    {
        free( families );
        return E_OUTOFMEMORY;
    }
    do
    {
        if (FAILED(hr = prefix_from_callback( view, position, target, &current ))) goto done;
        GetAce( current, 8, (void **)&registrations[count] );
        families[count++] = current;
        current = NULL;
        if (count_equal_aces( view, families[count - 1], 7 ) != 1) goto invalid;
        registration = count_equal_aces( view, families[count - 1], 8 );
        if (registration > 1 || (registration &&
            !equal_indexed_ace( view, position + 1, families[count - 1], 8 ))) goto invalid;
        if (equal_ace( families[count - 1], 7, target, 7 ))
        {
            *found = TRUE;
            *insert = position + 1;
            *skip = registration ? position + 1 : MAXDWORD;
        }
        position += 1 + registration;
        if (first)
        {
            if (!equal_indexed_ace( view, position, target, 9 )) goto invalid;
            position++;
            first = FALSE;
        }
    } while (position < acl->AceCount && package_tag_candidate( view, position, target ));
    /* A later tag or another common ACE is not part of this grammar. */
    for (i = position; i < acl->AceCount; ++i)
    {
        if (package_tag_candidate( view, i, target )) goto invalid;
        for (j = 0; j < 7; ++j) if (equal_indexed_ace( view, i, target, j )) goto invalid;
        if (equal_indexed_ace( view, i, target, 9 )) goto invalid;
    }
    sort_package_aces( registrations, count );
    for (i = 1; i < count; ++i)
        if (!compare_package_ace( &registrations[i - 1], &registrations[i] )) goto invalid;
    hr = S_OK;
    goto done;
invalid:
    hr = HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
done:
    free( current );
    for (i = 0; i < count; ++i) free( families[i] );
    free( families );
    free( registrations );
    return hr;
}

static void copy_package_ace( PACL acl, BYTE **cursor, const ACE_HEADER *ace )
{
    memcpy( *cursor, ace, ace->AceSize );
    *cursor += ace->AceSize;
    acl->AceCount++;
}

static HRESULT create_updated_acl_indexed( const struct package_acl_view *view, PACL prefix, BOOL add, PACL *result, BOOL *changed )
{
    enum package_acl_action action = PACKAGE_ACL_NONE;
    PACL original = view->acl;
    DWORD i, skip = MAXDWORD, insert = MAXDWORD, prefix_start = 0, persistent_start = 0;
    DWORD registered_prefixes, persistent_prefixes, registration_aces, callback_aces;
    DWORD count = original ? original->AceCount : 0;
    SIZE_T size = sizeof(ACL);
    ACE_HEADER *ace;
    PACL acl;
    HRESULT hr;
    BOOL normalized = FALSE;
    BYTE *cursor;

    *result = NULL;
    *changed = FALSE;

    registered_prefixes = find_package_prefixes( view, prefix, TRUE, &prefix_start );
    persistent_prefixes = find_package_prefixes( view, prefix, FALSE, &persistent_start );
    registration_aces = count_equal_aces( view, prefix, 8 );
    callback_aces = count_equal_aces( view, prefix, 7 );
    if (registered_prefixes > 1 || persistent_prefixes > 1 ||
        (registered_prefixes && persistent_prefixes))
        return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
    if (!registered_prefixes && !persistent_prefixes && (registration_aces || callback_aces))
    {
        if (FAILED(hr = find_normalized_package( view, prefix, &insert, &skip, &normalized ))) return hr;
        if (normalized)
        {
            if (!view->stable) return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            if (callback_aces != 1 || registration_aces != (skip != MAXDWORD))
                return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            if (add == (skip != MAXDWORD)) return S_OK;
            action = add ? PACKAGE_ACL_INSERT_SID : PACKAGE_ACL_REMOVE_SID;
            if (add) skip = MAXDWORD;
        }
    }
    if (!normalized && add)
    {
        if (registered_prefixes)
        {
            if (registration_aces != 1 || callback_aces != 1)
                return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            return S_OK;
        }
        if (persistent_prefixes)
        {
            if (registration_aces || callback_aces != 1)
                return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            action = PACKAGE_ACL_INSERT_SID;
            insert = persistent_start + 8;
        }
        else
        {
            if (registration_aces || callback_aces) return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            action = PACKAGE_ACL_PREPEND;
        }
    }
    else if (!normalized)
    {
        if (registered_prefixes)
        {
            if (registration_aces != 1 || callback_aces != 1)
                return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            skip = prefix_start + 8;
        }
        else if (persistent_prefixes)
        {
            if (registration_aces || callback_aces != 1)
                return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            return S_OK;
        }
        else
        {
            if (registration_aces || callback_aces) return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
            return S_OK;
        }
        action = PACKAGE_ACL_REMOVE_SID;
    }
    for (i = 0; i < count; ++i)
    {
        if (i == skip) continue;
        ace = view->ordered[i];
        size += ace->AceSize;
    }
    if (action == PACKAGE_ACL_PREPEND)
        for (i = 0; i < prefix->AceCount; ++i)
        {
            if (!GetAce( prefix, i, (void **)&ace )) return HRESULT_FROM_WIN32( GetLastError() );
            size += ace->AceSize;
        }
    else if (action == PACKAGE_ACL_INSERT_SID)
    {
        if (!GetAce( prefix, 8, (void **)&ace )) return HRESULT_FROM_WIN32( GetLastError() );
        size += ace->AceSize;
    }
    if (size > MAXWORD) return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
    if (!(acl = malloc( size ))) return E_OUTOFMEMORY;
    if (!InitializeAcl( acl, size, original ? original->AclRevision : ACL_REVISION ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto failed;
    }
    cursor = (BYTE *)(acl + 1);
    if (action == PACKAGE_ACL_PREPEND)
        for (i = 0; i < prefix->AceCount; ++i)
        {
            GetAce( prefix, i, (void **)&ace );
            copy_package_ace( acl, &cursor, ace );
        }
    /* Include count itself so insertion after the last callback is explicit. */
    for (i = 0; i <= count; ++i)
    {
        if (action == PACKAGE_ACL_INSERT_SID && i == insert)
        {
            GetAce( prefix, 8, (void **)&ace );
            copy_package_ace( acl, &cursor, ace );
        }
        if (i < count && i != skip) copy_package_ace( acl, &cursor, view->ordered[i] );
    }
    if (!IsValidAcl( acl ))
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
        goto failed;
    }
    *result = acl;
    *changed = TRUE;
    return S_OK;
failed:
    free( acl );
    return hr;
}

static HRESULT create_updated_acl( PACL original, PACL prefix, BOOL add, PACL *result, BOOL *changed )
{
    struct package_acl_view view;
    HRESULT hr;

    *result = NULL;
    *changed = FALSE;
    if (!valid_package_acl( prefix )) return HRESULT_FROM_WIN32( ERROR_INVALID_ACL );
    if (FAILED(hr = index_package_acl( original, &view ))) return hr;
    hr = create_updated_acl_indexed( &view, prefix, add, result, changed );
    free( view.ordered );
    return hr;
}

static void release_registry_value( struct package_registry_value *value )
{
    HeapFree( GetProcessHeap(), 0, value->data );
    memset( value, 0, sizeof(*value) );
}

static LONG read_registry_value( HKEY key, const WCHAR *name, struct package_registry_value *value )
{
    BYTE *buffer = NULL, *new_buffer;
    DWORD capacity = 0, size, type;
    LONG status;

    memset( value, 0, sizeof(*value) );
    for (;;)
    {
        size = capacity;
        status = RegQueryValueExW( key, name, NULL, &type, buffer, &size );
        if (status == ERROR_FILE_NOT_FOUND)
        {
            HeapFree( GetProcessHeap(), 0, buffer );
            return ERROR_SUCCESS;
        }
        if (status != ERROR_MORE_DATA && (status || buffer)) break;
        if (!size) size = 1;
        if (buffer) new_buffer = HeapReAlloc( GetProcessHeap(), 0, buffer, size );
        else new_buffer = HeapAlloc( GetProcessHeap(), 0, size );
        if (!new_buffer)
        {
            HeapFree( GetProcessHeap(), 0, buffer );
            return ERROR_OUTOFMEMORY;
        }
        buffer = new_buffer;
        capacity = size;
    }
    if (status)
    {
        HeapFree( GetProcessHeap(), 0, buffer );
        return status;
    }
    value->data = buffer;
    value->size = size;
    value->type = type;
    value->present = TRUE;
    return ERROR_SUCCESS;
}

HRESULT package_registration_acl( const struct wine_package_data *data, BOOL add, PACL original,
                                  PACL *replacement, BOOL *changed )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    const WCHAR *name = wine_package_string( data, data->name );
    const WCHAR *publisher_id = wine_package_string( data, data->publisher_id );
    PACL prefix = NULL;
    HRESULT hr;

    if (!name || !publisher_id ||
        swprintf( family, ARRAY_SIZE(family), L"%s_%s", name, publisher_id ) < 0)
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (FAILED(hr = create_package_prefix( family, &prefix ))) return hr;
    hr = create_updated_acl( original, prefix, add, replacement, changed );
    free( prefix );
    return hr;
}

static const struct wine_package_data *get_package_registration( const struct package_registry_value *value,
                                                                 const WCHAR *name )
{
    const struct wine_package_data *data = (const struct wine_package_data *)value->data;

    if (!value->present || value->type != REG_BINARY || !wine_package_validate( data, value->size ) ||
        !wine_package_value_identity( name, data )) return NULL;
    return data;
}

/* The caller owns the returned snapshot. S_FALSE marks the end of the catalog. */
static HRESULT next_package_registration( HKEY key, DWORD *index, WCHAR *name, struct wine_package_data **data )
{
    DWORD length = PACKAGE_FULL_NAME_MAX_LENGTH + 1;
    LONG status;

    if ((status = RegEnumValueW( key, (*index)++, name, &length, NULL, NULL, NULL, NULL )))
        return status == ERROR_NO_MORE_ITEMS ? S_FALSE : HRESULT_FROM_WIN32( status );
    return HRESULT_FROM_WIN32( wine_package_read( key, name, data ) );
}

static BOOL same_package_family( const struct wine_package_data *left, const struct wine_package_data *right )
{
    return wine_package_names_equal( wine_package_string( left, left->name ), wine_package_string( right, right->name ) ) &&
           wine_package_names_equal( wine_package_string( left, left->publisher_id ),
                                     wine_package_string( right, right->publisher_id ) );
}

static BOOL same_package_record( const struct wine_package_data *left, const struct wine_package_data *right )
{
    return left->size == right->size && !memcmp( left, right, left->size );
}

/* A loose V3 retry may describe the same registration written before
 * manifest filenames were recorded. Retry using the existing bytes and
 * leave addition of the filename to a fresh registration. */
static BOOL matches_legacy_v3_record( const struct wine_package_data *data, const struct wine_package_data *old )
{
    const SIZE_T payload = offsetof(struct wine_package_data, size) + sizeof(data->size);
    const WCHAR *filename;

    if (data->format != WINE_PACKAGE_DATA_VERSION_3 || old->format != WINE_PACKAGE_DATA_VERSION_3 ||
        wine_package_manifest_filename( old ) || !(filename = wine_package_manifest_filename( data )) ||
        old->size != (const BYTE *)filename - (const BYTE *)data) return FALSE;
    return !memcmp( (const BYTE *)data + payload, (const BYTE *)old + payload, old->size - payload );
}

static BOOL package_may_depend_on( const struct wine_package_data *package, const struct wine_package_data *framework )
{
    const struct wine_package_dependency *dependencies;
    UINT32 count, i;

    if (!wine_package_is_framework( framework )) return FALSE;
    dependencies = wine_package_dependencies( package, &count );
    for (i = 0; i < count; ++i)
        if (wine_package_dependency_match( package, &dependencies[i], framework ) != WINE_PACKAGE_DEPENDENCY_NONE)
            return TRUE;
    return FALSE;
}

static HRESULT resolve_package_graph( HKEY key, const struct wine_package_data *package,
                                      struct wine_package_data ***dependencies, UINT32 *count )
{
    SIZE_T size;
    UINT32 i, declarations;
    LONG status;

    *dependencies = NULL;
    *count = 0;
    if (!wine_package_dependencies( package, &declarations )) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (declarations >= WINE_PACKAGE_GRAPH_MAX_COUNT) return HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW );
    if (!key) return HRESULT_FROM_WIN32( ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED );
    if ((status = wine_package_resolve_dependencies( key, package, dependencies, count )))
        return status == ERROR_NOT_SUPPORTED ? E_NOTIMPL : HRESULT_FROM_WIN32( status );

    /* Shell activation serializes the head and ordered bindings in an aligned graph. */
    size = wine_package_graph_align( offsetof(struct wine_package_graph, offsets) + (*count + 1) * sizeof(UINT32) );
    for (i = 0; i <= *count; ++i)
    {
        const struct wine_package_data *record = i ? (*dependencies)[i - 1] : package;
        if (record->size > WINE_PACKAGE_GRAPH_MAX_BYTES - size)
        {
            wine_package_release_dependencies( *dependencies, *count );
            *dependencies = NULL;
            *count = 0;
            return HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW );
        }
        size = wine_package_graph_align( size + record->size );
    }
    return S_OK;
}

static BOOL graph_binds_framework( struct wine_package_data **dependencies, UINT32 count,
                                   const struct wine_package_data *framework )
{
    UINT32 i;

    for (i = 0; i < count; ++i)
        if (same_package_record( dependencies[i], framework )) return TRUE;
    return FALSE;
}

static HRESULT make_package_comparison( const WCHAR *name, const struct wine_package_data *after,
                                        BOOL key_exists, const struct package_registry_value *before,
                                        const void **comparison, UINT32 *comparison_size )
{
    struct wine_appx_recovery_header catalog = {.version = WINE_APPX_RECOVERY_VERSION};
    SIZE_T name_size = wcslen( name ) * sizeof(WCHAR);
    BYTE *buffer, *cursor;
    UINT32 size;

    if (!name_size || name_size > PACKAGE_FULL_NAME_MAX_LENGTH * sizeof(WCHAR)) return E_INVALIDARG;
    if (key_exists) catalog.flags |= WINE_APPX_RECOVERY_BEFORE_KEY;
    if (before->present)
    {
        catalog.flags |= WINE_APPX_RECOVERY_BEFORE_VALUE;
        catalog.before_type = before->type;
        catalog.before_size = before->size;
    }
    if (after)
    {
        catalog.flags |= WINE_APPX_RECOVERY_AFTER_VALUE;
        catalog.after_size = after->size;
    }
    catalog.name_size = name_size;
    size = sizeof(catalog) + name_size;
    if (catalog.before_size > APPX_RECOVERY_MAX_BYTES - size ||
        catalog.after_size > APPX_RECOVERY_MAX_BYTES - size - catalog.before_size)
        return HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW );
    size += catalog.before_size + catalog.after_size;
    if (!(buffer = malloc( size ))) return E_OUTOFMEMORY;
    memcpy( buffer, &catalog, sizeof(catalog) );
    cursor = buffer + sizeof(catalog);
    memcpy( cursor, name, name_size );
    cursor += name_size;
    if (catalog.before_size) memcpy( cursor, before->data, catalog.before_size );
    cursor += catalog.before_size;
    if (catalog.after_size) memcpy( cursor, after, catalog.after_size );
    *comparison = buffer;
    *comparison_size = size;
    return S_OK;
}

static HRESULT transact_package_registration( HKEY user, const WCHAR *name, const struct wine_package_data *data,
                                              HANDLE directory, enum package_file_acl action, BOOL key_exists,
                                              const struct package_registry_value *before,
                                              struct package_local_state *local_state, BOOL *submitted )
{
    const void *comparison;
    UINT32 size;
    HRESULT hr;

    if (FAILED(hr = make_package_comparison( name, data, key_exists, before, &comparison, &size )))
        return hr;
    hr = execute_package_file_plan( user, data, directory, action, comparison, size, local_state, submitted );
    free( (void *)comparison );
    return hr;
}

static HRESULT open_package_directory( const WCHAR *path, HANDLE *directory )
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    *directory = NULL;
    if (!RtlDosPathNameToNtPathName_U( path, &name, NULL, NULL ))
        return HRESULT_FROM_WIN32( ERROR_PATH_NOT_FOUND );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, NULL, NULL );
    status = NtOpenFile( directory, READ_CONTROL, &attr, &io,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         FILE_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT );
    RtlFreeUnicodeString( &name );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

HRESULT query_package_file_id( HANDLE file, FILE_OBJECTID_BUFFER *id )
{
    DWORD size = 0;

    memset( id, 0, sizeof(*id) );
    if (!DeviceIoControl( file, FSCTL_GET_OBJECT_ID, NULL, 0, id, sizeof(*id), &size, NULL ))
        return HRESULT_FROM_WIN32( GetLastError() );
    if (size != sizeof(*id)) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    return S_OK;
}

struct package_directory
{
    struct package_directory *next;
    HANDLE handle;
};

static void release_package_directories( struct package_directory *directories )
{
    struct package_directory *next;

    while (directories)
    {
        next = directories->next;
        CloseHandle( directories->handle );
        free( directories );
        directories = next;
    }
}

static BOOL same_framework_payload( const struct wine_package_data *left, const struct wine_package_data *right )
{
    SIZE_T flags = offsetof(struct wine_package_data, applications);
    SIZE_T strings = flags + sizeof(UINT32);

    return left->size == right->size && !memcmp( left, right, flags ) &&
           !memcmp( (const BYTE *)left + strings, (const BYTE *)right + strings, left->size - strings );
}

/* The publisher and family spelling feed dependency matching and ACLs. */
static BOOL same_framework_identity( const struct wine_package_data *left, const struct wine_package_data *right )
{
    return left->architecture == right->architecture && left->version == right->version &&
           !wcscmp( wine_package_string( left, left->name ), wine_package_string( right, right->name ) ) &&
           !wcscmp( wine_package_string( left, left->publisher ), wine_package_string( right, right->publisher ) ) &&
           !wcscmp( wine_package_string( left, left->resource_id ), wine_package_string( right, right->resource_id ) ) &&
           !wcscmp( wine_package_string( left, left->publisher_id ), wine_package_string( right, right->publisher_id ) );
}

/* A metadata update retains the live directory and its registration ACL. */
static HRESULT transact_framework_state( HKEY user, const WCHAR *name, const struct wine_package_data *after,
                                         HANDLE retained, const struct package_registry_value *before )
{
    HANDLE directory = retained;
    HRESULT hr;

    if (!directory && FAILED(hr = open_package_directory( wine_package_string( after, after->path ), &directory )))
        return hr;
    hr = transact_package_registration( user, name, after, directory, PACKAGE_FILE_ACL_RETAIN, TRUE, before, NULL, NULL );
    if (!retained) CloseHandle( directory );
    return hr;
}

static HRESULT refresh_framework_registration( HKEY user, const WCHAR *name, const struct wine_package_data *old,
                                                const struct wine_package_data *data,
                                                const struct package_registry_value *before )
{
    FILE_OBJECTID_BUFFER old_id, new_id;
    HANDLE old_directory = NULL, new_directory = NULL;
    HRESULT hr;

    if (FAILED(hr = open_package_directory( wine_package_string( old, old->path ), &old_directory )) ||
        FAILED(hr = open_package_directory( wine_package_string( data, data->path ), &new_directory )) ||
        FAILED(hr = query_package_file_id( old_directory, &old_id )) ||
        FAILED(hr = query_package_file_id( new_directory, &new_id ))) goto done;

    /* The checked file plan binds the new catalog path back to the held old
     * object. A different object would also require retiring the old ACL. */
    if (memcmp( old_id.ObjectId, new_id.ObjectId, sizeof(old_id.ObjectId) )) hr = E_NOTIMPL;
    else hr = transact_framework_state( user, name, data, old_directory, before );

done:
    if (new_directory) CloseHandle( new_directory );
    if (old_directory) CloseHandle( old_directory );
    return hr;
}

static HRESULT check_package_registration( HKEY key, const WCHAR *name, const struct wine_package_data *data,
                                           const struct wine_package_data *old, BOOL refresh )
{
    WCHAR registered_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    struct wine_package_data *registered, **dependencies;
    BOOL referenced = FALSE;
    DWORD index = 0;
    UINT32 count;
    HRESULT hr;

    if (wine_package_has_dependencies( data ))
    {
        if (FAILED(hr = resolve_package_graph( key, data, &dependencies, &count ))) return hr;
        wine_package_release_dependencies( dependencies, count );
    }
    if (!key) return S_OK;

    while ((hr = next_package_registration( key, &index, registered_name, &registered )) == S_OK)
    {
        /* Shell activation needs one head record for the app family. */
        if ((wine_package_has_dependency_table( data ) || wine_package_has_dependency_table( registered )) &&
            !wine_package_names_equal( name, registered_name ) && same_package_family( data, registered ))
            hr = E_NOTIMPL;
        else if (package_may_depend_on( registered, data ) || (old && package_may_depend_on( registered, old )))
        {
            /* A new eligible framework or a changed payload can change an
             * existing binding. Only exact payloads can retry in that case. */
            if (!old || refresh) hr = E_NOTIMPL;
            else if (SUCCEEDED(hr = resolve_package_graph( key, registered, &dependencies, &count )))
            {
                if (!graph_binds_framework( dependencies, count, old )) hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
                else referenced = TRUE;
                wine_package_release_dependencies( dependencies, count );
            }
        }
        HeapFree( GetProcessHeap(), 0, registered );
        if (FAILED(hr)) return hr;
    }
    if (hr != S_FALSE) return hr;
    if (old && wine_package_is_implicit( old ) && !referenced) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    return S_OK;
}

static HRESULT register_application( HKEY user, const WCHAR *name,
                                     const struct wine_package_data *data, BOOL key_exists,
                                     const struct package_registry_value *before )
{
    struct package_local_state local_state = {0};
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], *local_appdata;
    BOOL submitted = FALSE;
    HANDLE install;
    PACKAGE_ID id;
    HRESULT hr;

    wine_package_fill_id( data, &id );
    if (!package_local_state_family( &id, family )) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (FAILED(hr = open_package_directory( wine_package_string( data, data->path ), &install ))) return hr;
    if (SUCCEEDED(hr = package_local_state_get_profile( user, &local_appdata )) &&
        SUCCEEDED(hr = package_local_state_open( local_appdata, family, install, &local_state )))
        hr = transact_package_registration( user, name, data, install, PACKAGE_FILE_ACL_ADD,
                                            key_exists, before, &local_state, &submitted );
    /* A submitted plan can publish before reporting a failure. Leave any
     * provisioned state in place for catalog recovery in that case. */
    package_local_state_close( &local_state, FAILED(hr) && !submitted );
    free( local_appdata );
    NtClose( install );
    return hr;
}

static HRESULT register_package( HKEY user, const WCHAR *name, const struct wine_package_data *data )
{
    struct package_registry_value before = {0};
    const struct wine_package_data *old = NULL;
    BOOL refresh = FALSE;
    HKEY key = NULL;
    LONG status;
    HRESULT hr;

    status = RegOpenKeyExW( user, WINE_PACKAGE_REGISTRY_KEY, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key );
    if (!status) status = read_registry_value( key, name, &before );
    else if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    hr = HRESULT_FROM_WIN32( status );
    if (FAILED(hr)) goto done;
    if (before.present)
    {
        if (!(old = get_package_registration( &before, name )))
        {
            hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
            goto done;
        }
        if (matches_legacy_v3_record( data, old )) data = old;
        if (old->format != data->format ||
            (wine_package_has_dependency_table( data ) && !same_package_record( data, old )))
        {
            hr = E_NOTIMPL;
            goto done;
        }
        if (wine_package_is_framework( data ) && !same_framework_payload( data, old ))
        {
            if (wine_package_is_implicit( old ) || !same_framework_identity( old, data ))
            {
                hr = E_NOTIMPL;
                goto done;
            }
            refresh = TRUE;
        }
    }
    if (FAILED(hr = check_package_registration( key, name, data, old, refresh ))) goto done;
    if (refresh) hr = refresh_framework_registration( user, name, old, data, &before );
    else if (old && wine_package_is_implicit( old )) hr = transact_framework_state( user, name, data, NULL, &before );
    else if (wine_package_is_framework( data ))
        hr = transact_package_registration( user, name, data, NULL, PACKAGE_FILE_ACL_ADD, !!key, &before, NULL, NULL );
    else hr = register_application( user, name, data, !!key, &before );

done:
    if (key) RegCloseKey( key );
    release_registry_value( &before );
    return hr;
}

struct package_removal
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    const struct wine_package_data *data;
    HANDLE directory;
    FILE_OBJECTID_BUFFER id;
    BOOL referenced, edit_acl;
};

static HRESULT find_framework_references( HKEY key, const WCHAR *excluded, struct package_removal *removals,
                                          UINT32 removal_count )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    struct wine_package_data *data, **dependencies;
    DWORD index = 0;
    UINT32 i, count;
    HRESULT hr;

    if (!removal_count) return S_OK;
    while ((hr = next_package_registration( key, &index, name, &data )) == S_OK)
    {
        if (!wine_package_names_equal( name, excluded ))
        {
            for (i = 0; i < removal_count; ++i)
                if (package_may_depend_on( data, removals[i].data )) break;
            if (i < removal_count && SUCCEEDED(hr = resolve_package_graph( key, data, &dependencies, &count )))
            {
                /* Verify actual selected records, including identity and path,
                 * rather than treating a declaration as a reverse binding. */
                for (; i < removal_count; ++i)
                {
                    if (!package_may_depend_on( data, removals[i].data )) continue;
                    if (!graph_binds_framework( dependencies, count, removals[i].data ))
                    {
                        hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
                        break;
                    }
                    removals[i].referenced = TRUE;
                }
                wine_package_release_dependencies( dependencies, count );
            }
        }
        HeapFree( GetProcessHeap(), 0, data );
        if (FAILED(hr)) return hr;
    }
    return hr == S_FALSE ? S_OK : hr;
}

/* Keep the compared directories open through the checked catalog/ACL change.
 * The identity is that of the live object beneath each catalog path. */
static HRESULT find_package_survivors( HKEY key, struct package_removal *removals, UINT32 count,
                                       struct package_directory **directories )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    struct wine_package_data *data;
    struct package_directory *directory;
    FILE_OBJECTID_BUFFER id;
    DWORD index = 0;
    UINT32 i;
    HRESULT hr;

    while ((hr = next_package_registration( key, &index, name, &data )) == S_OK)
    {
        for (i = 0; i < count; ++i)
            if (wine_package_names_equal( name, removals[i].name )) break;
        if (i == count)
        {
            for (i = 0; i < count; ++i)
                if (same_package_family( data, removals[i].data )) break;
            if (i < count)
            {
                if (!(directory = calloc( 1, sizeof(*directory) ))) hr = E_OUTOFMEMORY;
                else if (FAILED(hr = open_package_directory( wine_package_string( data, data->path ),
                                                           &directory->handle ))) free( directory );
                else
                {
                    directory->next = *directories;
                    *directories = directory;
                    if (SUCCEEDED(hr = query_package_file_id( directory->handle, &id )))
                        for (; i < count; ++i)
                            if (same_package_family( data, removals[i].data ) &&
                                !memcmp( id.ObjectId, removals[i].id.ObjectId, sizeof(id.ObjectId) ))
                                removals[i].edit_acl = FALSE;
                }
            }
        }
        HeapFree( GetProcessHeap(), 0, data );
        if (FAILED(hr)) return hr;
    }
    return hr == S_FALSE ? S_OK : hr;
}

static int __cdecl compare_package_removals( const void *left, const void *right )
{
    const struct package_removal *a = left, *b = right;
    return wcsicmp( a->name, b->name );
}

static HRESULT transact_package_removals( HKEY user, struct package_removal *removals, UINT32 count )
{
    struct package_file_edit *edits;
    unsigned int i;
    HRESULT hr;

    if (!(edits = calloc( count, sizeof(*edits) ))) return E_OUTOFMEMORY;
    qsort( removals, count, sizeof(*removals), compare_package_removals );
    for (i = 0; i < count; ++i)
    {
        const struct package_removal *removal = &removals[i];
        const struct package_registry_value before = {(BYTE *)removal->data, removal->data->size, REG_BINARY, TRUE};
        struct package_file_edit *edit = &edits[i];

        if (FAILED(hr = make_package_comparison( removal->name, NULL, TRUE, &before,
                                                &edit->catalog, &edit->catalog_size ))) goto done;
        edit->data = removal->data;
        edit->directory = removal->directory;
        edit->action = removal->edit_acl ? PACKAGE_FILE_ACL_REMOVE : PACKAGE_FILE_ACL_OBSERVE;
    }
    if (count == 1)
        hr = execute_package_file_plan( user, edits->data, edits->directory, edits->action,
                                        edits->catalog, edits->catalog_size, NULL, NULL );
    else hr = execute_package_file_batch( user, edits, count );

done:
    while (i) free( (void *)edits[--i].catalog );
    free( edits );
    return hr;
}

static HRESULT remove_owned_framework( HKEY user, const WCHAR *name, const struct package_registry_value *before );

static HRESULT remove_package( HKEY user, const WCHAR *name, RemovalOptions options )
{
    struct package_registry_value before = {0};
    struct wine_loose_package loose;
    const struct wine_package_data *data;
    struct wine_package_data **dependencies = NULL, *implicit;
    struct package_directory *directories = NULL;
    struct package_removal *removals = NULL, *removal;
    const UINT32 flags = WINE_PACKAGE_FLAG_FRAMEWORK | WINE_PACKAGE_FLAG_IMPLICIT;
    UINT32 count = 1, dependency_count = 0, name_length, i, next;
    unsigned int ownership;
    PACKAGE_ID id;
    LONG status;
    HKEY key;
    HRESULT hr;

    status = wine_appx_query_loose( user, APPX_LOOSE_MATCH_FULL_NAME, name, &loose );
    if (!status)
    {
        /* The development layout and profile remain with the caller.
         * This operation retires only the checked registration. */
        hr = remove_loose_package_generation( user, loose.name, loose.generation );
        HeapFree( GetProcessHeap(), 0, loose.data );
        return hr;
    }
    if (!wine_appx_loose_unavailable( status )) return HRESULT_FROM_WIN32( status );

    status = RegOpenKeyExW( user, WINE_PACKAGE_REGISTRY_KEY, 0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, &key );
    if (status == ERROR_FILE_NOT_FOUND) return HRESULT_FROM_WIN32( ERROR_INSTALL_PACKAGE_NOT_FOUND );
    if (status) return HRESULT_FROM_WIN32( status );
    if ((status = read_registry_value( key, name, &before )) || !before.present)
    {
        hr = HRESULT_FROM_WIN32( status ? status : ERROR_INSTALL_PACKAGE_NOT_FOUND );
        goto done;
    }
    if (!(data = get_package_registration( &before, name )))
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        goto done;
    }
    /* Preserve is supported for ordinary loose development applications. */
    if (wine_package_is_implicit( data ) ||
        (options == RemovalOptions_PreserveApplicationData && wine_package_is_framework( data )))
    {
        hr = E_NOTIMPL;
        goto done;
    }
    if (FAILED(hr = submit_package_remove( user, APPX_REMOVE_QUERY, NULL, NULL, NULL, NULL, 0, &ownership ))) goto done;
    if (ownership != APPX_OWNERSHIP_NONE)
    {
        hr = wine_package_is_framework( data ) ? remove_owned_framework( user, name, &before ) : E_NOTIMPL;
        goto done;
    }

    if (wine_package_has_dependencies( data ) &&
        FAILED(hr = resolve_package_graph( key, data, &dependencies, &dependency_count ))) goto done;
    if (!(removals = calloc( dependency_count + 1, sizeof(*removals) )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    removals[0].data = data;
    wcscpy( removals[0].name, name );
    if (wine_package_is_framework( data ))
    {
        if (FAILED(hr = find_framework_references( key, name, removals, 1 ))) goto done;
        if (removals[0].referenced)
        {
            if (!(implicit = malloc( data->size )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            memcpy( implicit, data, data->size );
            memcpy( (BYTE *)implicit + offsetof(struct wine_package_data, applications), &flags, sizeof(flags) );
            hr = transact_framework_state( user, name, implicit, NULL, &before );
            free( implicit );
            goto done;
        }
    }
    for (i = 0; i < dependency_count; ++i)
    {
        if (!wine_package_is_implicit( dependencies[i] )) continue;
        removal = &removals[count++];
        removal->data = dependencies[i];
        wine_package_fill_id( removal->data, &id );
        name_length = ARRAY_SIZE(removal->name);
        if ((status = PackageFullNameFromId( &id, &name_length, removal->name )))
        {
            hr = HRESULT_FROM_WIN32( status );
            goto done;
        }
    }
    if (FAILED(hr = find_framework_references( key, name, removals + 1, count - 1 ))) goto done;
    for (i = next = 1; i < count; ++i)
        if (!removals[i].referenced) removals[next++] = removals[i];
    count = next;

    for (i = 0; i < count; ++i)
    {
        removal = &removals[i];
        if (FAILED(hr = open_package_directory( wine_package_string( removal->data, removal->data->path ),
                                               &removal->directory )) ||
            FAILED(hr = query_package_file_id( removal->directory, &removal->id ))) goto done;
        removal->edit_acl = TRUE;
    }
    if (FAILED(hr = find_package_survivors( key, removals, count, &directories ))) goto done;
    hr = transact_package_removals( user, removals, count );

done:
    if (removals)
        for (i = 0; i < count; ++i)
            if (removals[i].directory) CloseHandle( removals[i].directory );
    free( removals );
    if (dependencies) wine_package_release_dependencies( dependencies, dependency_count );
    release_package_directories( directories );
    RegCloseKey( key );
    release_registry_value( &before );
    return hr;
}

static HRESULT inspect_package_manifest( IAppxPackageReader *reader, WCHAR **name,
        struct wine_package_data **data, struct wine_package_applicability *applicability,
        HRESULT *extended_error )
{
    IAppxFile *file;
    IStream *stream;
    HRESULT hr;

    if (FAILED(hr = IAppxPackageReader_GetFootprintFile( reader, APPX_FOOTPRINT_FILE_TYPE_MANIFEST, &file )))
        return hr;
    if (SUCCEEDED(hr = IAppxFile_GetStream( file, &stream )))
    {
        hr = package_manifest_read_deployment_stream( stream, name, data, applicability, extended_error );
        IStream_Release( stream );
    }
    IAppxFile_Release( file );
    return hr;
}

static HRESULT inspect_signature( HRESULT hr, IAppxFile *signature, HRESULT *extended_error )
{
    IStream *stream = NULL;

    if (hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND )) return *extended_error = TRUST_E_NOSIGNATURE;
    if (FAILED(hr)) return hr;
    if (!signature) return E_UNEXPECTED;
    hr = IAppxFile_GetStream( signature, &stream );
    IAppxFile_Release( signature );
    if (FAILED(hr)) return hr;
    if (!stream) return E_UNEXPECTED;
    TRACE( "opened signature footprint stream %p.\n", stream );
    IStream_Release( stream );
    return S_OK;
}

static HRESULT inspect_package( IAppxPackageReader *reader, WCHAR **name,
        struct wine_package_data **data, struct wine_package_applicability *applicability,
        HRESULT *extended_error )
{
    IAppxFile *signature = NULL;
    HRESULT hr;

    if (FAILED(hr = inspect_package_manifest( reader, name, data, applicability, extended_error ))) return hr;
    hr = IAppxPackageReader_GetFootprintFile( reader, APPX_FOOTPRINT_FILE_TYPE_SIGNATURE, &signature );
    return inspect_signature( hr, signature, extended_error );
}

static HRESULT inspect_bundle( IAppxBundleReader *reader, HRESULT *extended_error )
{
    IAppxBundleManifestReader *manifest;
    IAppxFile *signature = NULL;
    HRESULT hr;

    if (FAILED(hr = IAppxBundleReader_GetManifest( reader, &manifest ))) return hr;
    IAppxBundleManifestReader_Release( manifest );
    hr = IAppxBundleReader_GetFootprintFile( reader, APPX_BUNDLE_FOOTPRINT_FILE_TYPE_SIGNATURE, &signature );
    return inspect_signature( hr, signature, extended_error );
}

struct deployment_preflight
{
    HRESULT *extended_error;
    BOOL *is_bundle;
    WCHAR *name;
    struct wine_package_data *data;
    struct wine_package_applicability applicability;
};

static HRESULT WINAPI preflight_archive( IAppxPackageReader *package, IAppxBundleReader *bundle, void *context )
{
    struct deployment_preflight *preflight = context;

    if (!!package == !!bundle) return E_UNEXPECTED;
    *preflight->is_bundle = !!bundle;
    if (bundle) return inspect_bundle( bundle, preflight->extended_error );
    return inspect_package( package, &preflight->name, &preflight->data,
                            &preflight->applicability, preflight->extended_error );
}

static HRESULT check_package_architecture( const struct wine_package_data *data )
{
    USHORT machine;
    MACHINE_ATTRIBUTES attributes;
    HRESULT hr;

    switch (data->architecture)
    {
    case PROCESSOR_ARCHITECTURE_NEUTRAL:
        return S_OK;
    case PROCESSOR_ARCHITECTURE_INTEL:
        machine = IMAGE_FILE_MACHINE_I386;
        break;
    case PROCESSOR_ARCHITECTURE_AMD64:
        machine = IMAGE_FILE_MACHINE_AMD64;
        break;
    case PROCESSOR_ARCHITECTURE_ARM:
        machine = IMAGE_FILE_MACHINE_ARMNT;
        break;
    case PROCESSOR_ARCHITECTURE_ARM64:
        machine = IMAGE_FILE_MACHINE_ARM64;
        break;
    default:
        return HRESULT_FROM_WIN32( ERROR_INSTALL_WRONG_PROCESSOR_ARCHITECTURE );
    }
    if (FAILED(hr = GetMachineTypeAttributes( machine, &attributes ))) return hr;
    TRACE( "package architecture %u machine %#x attributes %#x.\n", data->architecture, machine, attributes );
    return attributes & UserEnabled ? S_OK : HRESULT_FROM_WIN32( ERROR_INSTALL_WRONG_PROCESSOR_ARCHITECTURE );
}

static HRESULT get_package_machine_build( HKEY key, DWORD *build )
{
    WCHAR text[16];
    DWORD size = sizeof(text), type, value = 0, i, length;
    LSTATUS status;

    status = RegGetValueW( key, NULL, L"CurrentBuildNumber", RRF_RT_REG_SZ | RRF_NOEXPAND,
                           &type, text, &size );
    if (status == ERROR_UNSUPPORTED_TYPE || status == ERROR_MORE_DATA)
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (status)
        return HRESULT_FROM_WIN32( status );
    if (type != REG_SZ || size < 2 * sizeof(WCHAR) || size % sizeof(WCHAR) ||
        text[size / sizeof(WCHAR) - 1]) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    length = size / sizeof(WCHAR) - 1;
    for (i = 0; i < length; ++i)
    {
        if (text[i] < '0' || text[i] > '9' || value > (65535 - (text[i] - '0')) / 10)
            return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        value = value * 10 + text[i] - '0';
    }
    *build = value;
    return S_OK;
}

static HRESULT get_package_machine_dword( HKEY key, const WCHAR *name, DWORD *value )
{
    DWORD size = sizeof(*value), type;
    LSTATUS status;

    *value = 0;
    status = RegGetValueW( key, NULL, name, RRF_RT_REG_DWORD, &type, value, &size );
    if (status == ERROR_UNSUPPORTED_TYPE || status == ERROR_MORE_DATA)
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (status) return HRESULT_FROM_WIN32( status );
    if (type != REG_DWORD || size != sizeof(*value)) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    return S_OK;
}

static HRESULT get_package_device_family_version( ULONGLONG *version )
{
    static const WCHAR key_name[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion";
    DWORD major, minor, build, revision;
    HKEY key;
    LSTATUS status;
    HRESULT hr;

    if ((status = RegOpenKeyExW( HKEY_LOCAL_MACHINE, key_name, 0, KEY_QUERY_VALUE, &key )))
        return HRESULT_FROM_WIN32( status );
    hr = get_package_machine_dword( key, L"CurrentMajorVersionNumber", &major );
    if (SUCCEEDED(hr)) hr = get_package_machine_dword( key, L"CurrentMinorVersionNumber", &minor );
    if (SUCCEEDED(hr) && (major > 65535 || minor > 65535))
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (SUCCEEDED(hr)) hr = get_package_machine_build( key, &build );
    if (SUCCEEDED(hr))
    {
        hr = get_package_machine_dword( key, L"UBR", &revision );
        if (hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND )) revision = 0, hr = S_OK;
        else if (revision > 65535) hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        if (SUCCEEDED(hr))
            *version = (ULONGLONG)major << 48 | (ULONGLONG)minor << 32 |
                       (ULONGLONG)build << 16 | revision;
    }
    RegCloseKey( key );
    return hr;
}

static HRESULT check_package_family( const struct wine_package_applicability *applicability )
{
    const struct wine_package_target_family *desktop = NULL, *universal = NULL, *family;
    ULONGLONG host;
    UINT32 i;
    HRESULT hr;

    for (i = 0; i < applicability->family_count; ++i)
    {
        family = applicability->families + i;
        if (!wcsicmp( family->name, L"Windows.Desktop" )) desktop = family;
        else if (!wcsicmp( family->name, L"Windows.Universal" )) universal = family;
    }
    /* A declared Desktop row is authoritative for this device; a lower
     * Universal minimum must not bypass an incompatible Desktop minimum. */
    if (!(family = desktop ? desktop : universal))
        return HRESULT_FROM_WIN32( ERROR_INSTALL_PREREQUISITE_FAILED );
    if (FAILED(hr = get_package_device_family_version( &host ))) return hr;
    TRACE( "package family %s minimum %s maximum tested %s, host %s.\n", debugstr_w(family->name),
           wine_dbgstr_longlong(family->minimum_version), wine_dbgstr_longlong(family->maximum_tested),
           wine_dbgstr_longlong(host) );
    if (host < family->minimum_version)
        return HRESULT_FROM_WIN32( ERROR_INSTALL_PREREQUISITE_FAILED );
    return S_OK;
}

static HRESULT check_package_applicability( const struct wine_package_data *data,
        const struct wine_package_applicability *applicability )
{
    HRESULT hr;

    if (FAILED(hr = check_package_architecture( data ))) return hr;
    return check_package_family( applicability );
}

static HRESULT check_package_publisher( const struct wine_package_data *data, PCCERT_CONTEXT signer )
{
    const WCHAR *publisher = wine_package_string( data, data->publisher );
    WCHAR *subject;
    DWORD length, publisher_length = wcslen( publisher ) + 1;
    HRESULT hr;

    SetLastError( ERROR_SUCCESS );
    length = CertNameToStrW( X509_ASN_ENCODING, &signer->pCertInfo->Subject,
                             CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG, NULL, 0 );
    if (!length)
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        return FAILED(hr) ? hr : E_FAIL;
    }
    if (!(subject = malloc( length * sizeof(*subject) ))) return E_OUTOFMEMORY;
    if (CertNameToStrW( X509_ASN_ENCODING, &signer->pCertInfo->Subject,
                        CERT_X500_NAME_STR | CERT_NAME_STR_REVERSE_FLAG, subject, length ) != length)
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        if (SUCCEEDED(hr)) hr = E_FAIL;
    }
    else
    {
        hr = length != publisher_length || memcmp( publisher, subject, length * sizeof(WCHAR) ) ?
             TRUST_E_SUBJECT_NOT_TRUSTED : S_OK;
        if (SUCCEEDED(hr))
            TRACE( "manifest publisher %s matches authenticated signer subject.\n", debugstr_w(publisher) );
    }
    free( subject );
    return hr;
}

static HRESULT validate_certificate_info_der( PCCERT_CONTEXT cert );

static HRESULT find_unique_certificate_extension( PCCERT_CONTEXT cert, const char *oid,
                                                  PCERT_EXTENSION *extension )
{
    DWORD i;
    HRESULT hr;

    *extension = NULL;
    if (FAILED(hr = validate_certificate_info_der( cert ))) return hr;
    if (cert->pCertInfo->cExtension && !cert->pCertInfo->rgExtension) return CRYPT_E_ASN1_CORRUPT;
    for (i = 0; i < cert->pCertInfo->cExtension; ++i)
    {
        const char *candidate = cert->pCertInfo->rgExtension[i].pszObjId;

        if (!candidate || !*candidate) return CRYPT_E_ASN1_CORRUPT;
        if (strcmp( candidate, oid )) continue;
        if (*extension) return CRYPT_E_ASN1_CORRUPT;
        *extension = &cert->pCertInfo->rgExtension[i];
    }
    return S_OK;
}

static HRESULT read_der_value( const BYTE *encoded, DWORD size, BYTE tag, const BYTE **value,
                               DWORD *value_size, DWORD *consumed )
{
    DWORD header = 2, length, count, i;

    *value = NULL;
    *value_size = *consumed = 0;
    if (!encoded || size < 2 || encoded[0] != tag) return CRYPT_E_ASN1_CORRUPT;
    length = encoded[1];
    if (length & 0x80)
    {
        count = length & 0x7f;
        if (!count || count > sizeof(DWORD) || size < header + count || !encoded[2])
            return CRYPT_E_ASN1_CORRUPT;
        length = 0;
        for (i = 0; i < count; ++i) length = (length << 8) | encoded[header + i];
        if (length < 0x80) return CRYPT_E_ASN1_CORRUPT;
        header += count;
    }
    if (length > size - header) return CRYPT_E_ASN1_CORRUPT;
    *value = encoded + header;
    *value_size = length;
    *consumed = header + length;
    return S_OK;
}

static HRESULT validate_certificate_info_der( PCCERT_CONTEXT cert )
{
    const BYTE *certificate, *tbs;
    BYTE *encoded = NULL;
    DWORD certificate_size, tbs_size, certificate_consumed, tbs_consumed, encoded_size = 0;
    HRESULT hr;

    if (FAILED(hr = read_der_value( cert->pbCertEncoded, cert->cbCertEncoded, 0x30, &certificate,
                                    &certificate_size, &certificate_consumed )) ||
        certificate_consumed != cert->cbCertEncoded) return FAILED(hr) ? hr : CRYPT_E_ASN1_CORRUPT;
    if (FAILED(hr = read_der_value( certificate, certificate_size, 0x30, &tbs,
                                    &tbs_size, &tbs_consumed ))) return hr;
    SetLastError( ERROR_SUCCESS );
    if (!CryptEncodeObjectEx( X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, cert->pCertInfo,
                              CRYPT_ENCODE_ALLOC_FLAG, NULL, &encoded, &encoded_size ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        return FAILED(hr) ? hr : E_FAIL;
    }
    hr = encoded_size == tbs_consumed && !memcmp( encoded, certificate, encoded_size ) ?
         S_OK : CRYPT_E_ASN1_CORRUPT;
    LocalFree( encoded );
    return hr;
}

static HRESULT inspect_eku_der( const CRYPT_DATA_BLOB *encoded, const BYTE *required, DWORD required_size,
                                BOOL allow_any, BOOL *allowed, BOOL *lifetime, DWORD *count )
{
    static const BYTE any_eku[] = {0x55,0x1d,0x25,0x00};
    static const BYTE lifetime_signing[] = {0x2b,0x06,0x01,0x04,0x01,0x82,0x37,0x0a,0x03,0x0d};
    const BYTE *sequence, *oid;
    DWORD sequence_size, oid_size, consumed, offset = 0, i;
    BOOL component_start;
    HRESULT hr;

    *allowed = FALSE;
    if (lifetime) *lifetime = FALSE;
    *count = 0;
    if (FAILED(hr = read_der_value( encoded->pbData, encoded->cbData, 0x30, &sequence,
                                    &sequence_size, &consumed )) || consumed != encoded->cbData)
        return FAILED(hr) ? hr : CRYPT_E_ASN1_CORRUPT;
    while (offset < sequence_size)
    {
        if (FAILED(hr = read_der_value( sequence + offset, sequence_size - offset, 0x06,
                                        &oid, &oid_size, &consumed ))) return hr;
        if (!oid_size) return CRYPT_E_ASN1_CORRUPT;
        component_start = TRUE;
        for (i = 0; i < oid_size; ++i)
        {
            if (component_start && oid[i] == 0x80) return CRYPT_E_ASN1_CORRUPT;
            component_start = !(oid[i] & 0x80);
        }
        if (!component_start) return CRYPT_E_ASN1_CORRUPT;
        if (oid_size == required_size && !memcmp( oid, required, oid_size )) *allowed = TRUE;
        if (allow_any && oid_size == sizeof(any_eku) && !memcmp( oid, any_eku, oid_size )) *allowed = TRUE;
        if (lifetime && oid_size == sizeof(lifetime_signing) &&
            !memcmp( oid, lifetime_signing, oid_size )) *lifetime = TRUE;
        ++*count;
        offset += consumed;
    }
    return offset == sequence_size ? S_OK : CRYPT_E_ASN1_CORRUPT;
}

static const BYTE code_signing_eku[] = {0x2b,0x06,0x01,0x05,0x05,0x07,0x03,0x03};
static const BYTE timestamp_signing_eku[] = {0x2b,0x06,0x01,0x05,0x05,0x07,0x03,0x08};

static HRESULT check_certificate_eku( PCCERT_CONTEXT cert, const BYTE *required_usage,
                                      DWORD required_size, BOOL leaf,
                                      BOOL *lifetime_signing )
{
    PCERT_EXTENSION extension = NULL;
    DWORD count;
    BOOL allowed = FALSE;
    HRESULT hr;

    if (lifetime_signing) *lifetime_signing = FALSE;
    if (FAILED(hr = find_unique_certificate_extension( cert, szOID_ENHANCED_KEY_USAGE, &extension ))) return hr;
    if (!extension) return leaf ? CERT_E_WRONG_USAGE : S_OK;
    if (FAILED(hr = inspect_eku_der( &extension->Value, required_usage, required_size, !leaf,
                                     &allowed, lifetime_signing, &count ))) return hr;
    return allowed ? S_OK : CERT_E_WRONG_USAGE;
}

static HRESULT check_certificate_key_usage( PCCERT_CONTEXT cert, BYTE required_usage, BOOL required )
{
    const BYTE *encoded, *usage;
    PCERT_EXTENSION extension;
    DWORD encoded_size, consumed, unused, usage_size, trailing = 0;
    HRESULT hr;

    if (FAILED(hr = find_unique_certificate_extension( cert, szOID_KEY_USAGE, &extension ))) return hr;
    if (!extension) return required ? CERT_E_WRONG_USAGE : S_OK;
    if (FAILED(hr = read_der_value( extension->Value.pbData, extension->Value.cbData, 0x03,
                                    &encoded, &encoded_size, &consumed ))) return hr;
    if (consumed != extension->Value.cbData || encoded_size < 2 || encoded_size > 3)
        return CRYPT_E_ASN1_CORRUPT;
    unused = encoded[0];
    usage = encoded + 1;
    usage_size = encoded_size - 1;
    if (unused > 7 || (usage[usage_size - 1] & ((1u << unused) - 1)) ||
        (usage_size == 2 && (usage[1] & ~CERT_DECIPHER_ONLY_KEY_USAGE)))
        return CRYPT_E_ASN1_CORRUPT;
    while (trailing < 8 && !(usage[usage_size - 1] & (1u << trailing))) ++trailing;
    if (trailing == 8 || unused != trailing) return CRYPT_E_ASN1_CORRUPT;
    return usage[0] & required_usage ? S_OK : CERT_E_WRONG_USAGE;
}

static HRESULT check_package_leaf_constraints( PCCERT_CONTEXT signer, BOOL *lifetime_signing )
{
    HRESULT hr;

    if (FAILED(hr = check_certificate_eku( signer, code_signing_eku, sizeof(code_signing_eku), TRUE,
                                           lifetime_signing ))) return hr;
    return check_certificate_key_usage( signer, CERT_DIGITAL_SIGNATURE_KEY_USAGE, TRUE );
}

static HRESULT certificate_in_system_store( PCCERT_CONTEXT cert, const WCHAR *name, DWORD location, BOOL *found )
{
    PCCERT_CONTEXT candidate = NULL;
    HCERTSTORE store;
    DWORD error;
    HRESULT hr = S_OK;

    *found = FALSE;
    SetLastError( ERROR_SUCCESS );
    store = CertOpenStore( CERT_STORE_PROV_SYSTEM_W, 0, 0,
                           location | CERT_STORE_READONLY_FLAG | CERT_STORE_OPEN_EXISTING_FLAG, name );
    if (!store)
    {
        error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == CRYPT_E_NOT_FOUND)
            return S_OK;
        return error ? HRESULT_FROM_WIN32( error ) : E_FAIL;
    }
    for (;;)
    {
        SetLastError( ERROR_SUCCESS );
        candidate = CertEnumCertificatesInStore( store, candidate );
        if (!candidate)
        {
            error = GetLastError();
            if (error != CRYPT_E_NOT_FOUND) hr = error ? HRESULT_FROM_WIN32( error ) : E_FAIL;
            break;
        }
        if (candidate->cbCertEncoded == cert->cbCertEncoded &&
            !memcmp( candidate->pbCertEncoded, cert->pbCertEncoded, candidate->cbCertEncoded ))
        {
            *found = TRUE;
            break;
        }
    }
    CertFreeCertificateContext( candidate );
    CertCloseStore( store, 0 );
    return hr;
}

static HRESULT certificate_is_disallowed( PCCERT_CONTEXT cert )
{
    BOOL found;
    HRESULT hr;

    if (FAILED(hr = certificate_in_system_store( cert, L"Disallowed", CERT_SYSTEM_STORE_LOCAL_MACHINE, &found )) ||
        found) return found ? TRUST_E_EXPLICIT_DISTRUST : hr;
    if (FAILED(hr = certificate_in_system_store( cert, L"Disallowed", CERT_SYSTEM_STORE_CURRENT_USER, &found )) ||
        found) return found ? TRUST_E_EXPLICIT_DISTRUST : hr;
    return S_OK;
}

static HRESULT check_package_chain_usage( PCCERT_CHAIN_CONTEXT chain, PCCERT_CONTEXT signer,
                                          const BYTE *required_usage, DWORD required_size )
{
    PCERT_SIMPLE_CHAIN simple;
    PCCERT_CONTEXT cert;
    DWORD i;
    HRESULT hr;

    if (!chain->cChain || !chain->rgpChain || !(simple = chain->rgpChain[0]) ||
        !simple->cElement || !simple->rgpElement || !simple->rgpElement[0]) return E_UNEXPECTED;
    cert = simple->rgpElement[0]->pCertContext;
    if (!cert || cert->cbCertEncoded != signer->cbCertEncoded ||
        memcmp( cert->pbCertEncoded, signer->pbCertEncoded, cert->cbCertEncoded )) return E_UNEXPECTED;
    for (i = 0; i < simple->cElement; ++i)
    {
        if (!simple->rgpElement[i]) return E_UNEXPECTED;
        cert = simple->rgpElement[i]->pCertContext;
        if (!cert || FAILED(hr = certificate_is_disallowed( cert ))) return cert ? hr : E_UNEXPECTED;
        if (i && FAILED(hr = check_certificate_eku( cert, required_usage, required_size,
                                                    FALSE, NULL ))) return hr;
    }
    return S_OK;
}

static HRESULT check_certificate_chain_policy( LPCSTR policy_oid, PCCERT_CHAIN_CONTEXT chain )
{
    CERT_CHAIN_POLICY_STATUS policy_status = {sizeof(policy_status)};
    CERT_CHAIN_POLICY_PARA policy = {sizeof(policy)};
    HRESULT hr;

    SetLastError( ERROR_SUCCESS );
    if (!CertVerifyCertificateChainPolicy( policy_oid, chain, &policy, &policy_status ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        return FAILED(hr) ? hr : E_FAIL;
    }
    return policy_status.dwError;
}

static HRESULT check_package_chain_trust( const struct wine_appx_authentication_evidence *evidence,
                                          FILETIME *time )
{
    CERT_CHAIN_PARA parameters = {sizeof(parameters)};
    PCCERT_CHAIN_CONTEXT chain = NULL;
    LPSTR usage = (char *)szOID_PKIX_KP_CODE_SIGNING;
    BOOL peer;
    DWORD error;
    HRESULT hr;

    if (FAILED(hr = certificate_in_system_store( evidence->signer, L"TrustedPeople",
                                                  CERT_SYSTEM_STORE_LOCAL_MACHINE, &peer ))) return hr;
    if (peer)
    {
        TRACE( "authenticated signer is an exact Local Machine TrustedPeople certificate.\n" );
        return CertVerifyTimeValidity( time, evidence->signer->pCertInfo ) ? CERT_E_EXPIRED : S_OK;
    }

    parameters.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    parameters.RequestedUsage.Usage.cUsageIdentifier = 1;
    parameters.RequestedUsage.Usage.rgpszUsageIdentifier = &usage;
    SetLastError( ERROR_SUCCESS );
    if (!CertGetCertificateChain( HCCE_LOCAL_MACHINE, evidence->signer, time, evidence->message_store,
                                  &parameters, CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL |
                                  CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE, NULL, &chain ))
    {
        error = GetLastError();
        hr = HRESULT_FROM_WIN32( error );
        return FAILED(hr) ? hr : E_FAIL;
    }
    if (chain->TrustStatus.dwErrorStatus) hr = TRUST_E_SUBJECT_NOT_TRUSTED;
    else hr = check_package_chain_usage( chain, evidence->signer, code_signing_eku,
                                         sizeof(code_signing_eku) );
    if (SUCCEEDED(hr)) hr = check_certificate_chain_policy( CERT_CHAIN_POLICY_AUTHENTICODE, chain );
    if (SUCCEEDED(hr)) TRACE( "authenticated signer passed the Local Machine Authenticode chain policy.\n" );
    CertFreeCertificateChain( chain );
    return hr;
}

static HRESULT check_timestamp_leaf_constraints( PCCERT_CONTEXT signer )
{
    PCERT_EXTENSION extension = NULL;
    DWORD count;
    BOOL allowed;
    HRESULT hr;

    if (FAILED(hr = find_unique_certificate_extension( signer, szOID_ENHANCED_KEY_USAGE, &extension ))) return hr;
    if (!extension || !extension->fCritical) return CERT_E_WRONG_USAGE;
    if (FAILED(hr = inspect_eku_der( &extension->Value, timestamp_signing_eku,
                                     sizeof(timestamp_signing_eku), FALSE,
                                     &allowed, NULL, &count ))) return hr;
    if (!allowed || count != 1) return CERT_E_WRONG_USAGE;
    return check_certificate_key_usage( signer, CERT_DIGITAL_SIGNATURE_KEY_USAGE |
                                        CERT_NON_REPUDIATION_KEY_USAGE, FALSE );
}

static HRESULT create_timestamp_chain_store( const struct wine_appx_authentication_evidence *evidence,
                                             HCERTSTORE *store )
{
    DWORD error;
    HRESULT hr;

    *store = NULL;
    SetLastError( ERROR_SUCCESS );
    if (!(*store = CertOpenStore( CERT_STORE_PROV_COLLECTION, 0, 0,
                                  CERT_STORE_CREATE_NEW_FLAG, NULL )))
    {
        error = GetLastError();
        return error ? HRESULT_FROM_WIN32( error ) : E_FAIL;
    }
    SetLastError( ERROR_SUCCESS );
    if (!CertAddStoreToCollection( *store, evidence->timestamp_store, 0, 100 ) ||
        !CertAddStoreToCollection( *store, evidence->message_store, 0, 50 ))
    {
        error = GetLastError();
        hr = error ? HRESULT_FROM_WIN32( error ) : E_FAIL;
        CertCloseStore( *store, 0 );
        *store = NULL;
        return hr;
    }
    return S_OK;
}

static HRESULT check_timestamp_trust( const struct wine_appx_authentication_evidence *evidence,
                                      FILETIME *time )
{
    CERT_CHAIN_PARA parameters = {sizeof(parameters)};
    PCCERT_CHAIN_CONTEXT chain = NULL;
    HCERTSTORE store = NULL;
    LPSTR usage = (char *)szOID_PKIX_KP_TIMESTAMP_SIGNING;
    DWORD error;
    HRESULT hr;

    if (FAILED(hr = check_timestamp_leaf_constraints( evidence->timestamp_signer )) ||
        FAILED(hr = certificate_is_disallowed( evidence->timestamp_signer )) ||
        FAILED(hr = create_timestamp_chain_store( evidence, &store ))) return hr;
    parameters.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    parameters.RequestedUsage.Usage.cUsageIdentifier = 1;
    parameters.RequestedUsage.Usage.rgpszUsageIdentifier = &usage;
    SetLastError( ERROR_SUCCESS );
    if (!CertGetCertificateChain( HCCE_LOCAL_MACHINE, evidence->timestamp_signer, time, store,
                                  &parameters, CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL |
                                  CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE, NULL, &chain ))
    {
        error = GetLastError();
        hr = error ? HRESULT_FROM_WIN32( error ) : E_FAIL;
    }
    else if (chain->TrustStatus.dwErrorStatus) hr = TRUST_E_TIME_STAMP;
    else
    {
        hr = check_package_chain_usage( chain, evidence->timestamp_signer, timestamp_signing_eku,
                                        sizeof(timestamp_signing_eku) );
        if (SUCCEEDED(hr)) hr = check_certificate_chain_policy( CERT_CHAIN_POLICY_BASE, chain );
    }
    if (SUCCEEDED(hr)) TRACE( "RFC 3161 signer passed the Local Machine base chain policy.\n" );
    CertFreeCertificateChain( chain );
    CertCloseStore( store, 0 );
    return hr;
}

static HRESULT check_package_trust( const struct wine_appx_authentication_evidence *evidence )
{
    FILETIME *timestamp = NULL;
    FILETIME now;
    BOOL lifetime_signing;
    HRESULT hr;

    if (FAILED(hr = check_package_leaf_constraints( evidence->signer, &lifetime_signing )) ||
        FAILED(hr = certificate_is_disallowed( evidence->signer ))) return hr;
    if (evidence->timestamp || evidence->timestamp_signer || evidence->timestamp_store)
    {
        if (!evidence->timestamp || !evidence->timestamp_signer || !evidence->timestamp_store ||
            !evidence->timestamp->pTimeStamp) return E_UNEXPECTED;
        timestamp = &evidence->timestamp->pTimeStamp->ftTime;
        if (!timestamp->dwLowDateTime && !timestamp->dwHighDateTime) return TRUST_E_TIME_STAMP;
        GetSystemTimeAsFileTime( &now );
        /* Historical validity cannot pre-authorize a package with a future signing time. */
        if (CompareFileTime( timestamp, &now ) > 0) return TRUST_E_TIME_STAMP;
        if (FAILED(hr = check_timestamp_trust( evidence, timestamp ))) return hr;
        if (lifetime_signing && CertVerifyTimeValidity( NULL, evidence->signer->pCertInfo ))
            return CERT_E_EXPIRED;
    }
    return check_package_chain_trust( evidence, timestamp );
}

#define PACKAGE_STAGE_MAX_FILE (64u * 1024 * 1024)
#define PACKAGE_STAGE_MAX_BYTES (256u * 1024 * 1024)
#define PACKAGE_STAGE_MAX_DEPTH 64

struct package_stage_entry
{
    HANDLE handle;
    WCHAR name[256];
    SIZE_T size;
    LONGLONG file_id;
    unsigned int parent, child, sibling;
    BOOL directory, seen;
};

struct package_stage
{
    struct package_stage_entry *entries;
    SIZE_T bytes;
    unsigned int count;
    BOOL persistent, adopted, claimed;
};

static HRESULT stage_status( NTSTATUS status )
{
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

static NTSTATUS get_stage_file_id( HANDLE handle, LONGLONG *id )
{
    FILE_INTERNAL_INFORMATION info;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    if ((status = NtQueryInformationFile( handle, &io, &info, sizeof(info), FileInternalInformation ))) return status;
    if (!info.IndexNumber.QuadPart) return STATUS_DATA_ERROR;
    *id = info.IndexNumber.QuadPart;
    return STATUS_SUCCESS;
}

static NTSTATUS open_stage_parent( HANDLE parent, const WCHAR *component, const WCHAR *path,
                                   ACCESS_MASK extra_access, HANDLE *out )
{
    FILE_BASIC_INFORMATION basic;
    FILE_ATTRIBUTE_TAG_INFORMATION tag;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING absolute, relative;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    if (!RtlDosPathNameToNtPathName_U( path, &absolute, NULL, NULL )) return STATUS_OBJECT_PATH_INVALID;
    InitializeObjectAttributes( &attr, &absolute, OBJ_CASE_INSENSITIVE, NULL, NULL );
    status = NtQueryAttributesFile( &attr, &basic );
    if (!status && (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        status = STATUS_REPARSE_POINT_ENCOUNTERED;
    if (parent)
    {
        RtlInitUnicodeString( &relative, component );
        InitializeObjectAttributes( &attr, &relative, OBJ_CASE_INSENSITIVE, parent, NULL );
    }
    if (!status)
        status = NtOpenFile( out, FILE_READ_ATTRIBUTES | FILE_TRAVERSE | FILE_LIST_DIRECTORY | SYNCHRONIZE | extra_access,
                             &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT );
    RtlFreeUnicodeString( &absolute );
    if (status) return status;

    status = NtQueryInformationFile( *out, &io, &tag, sizeof(tag), FileAttributeTagInformation );
    if (!status && (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        status = STATUS_REPARSE_POINT_ENCOUNTERED;
    if (status)
    {
        NtClose( *out );
        *out = NULL;
    }
    return status;
}

static NTSTATUS create_stage_entry( HANDLE parent, const WCHAR *path, BOOL directory, BOOL persistent, HANDLE *out )
{
    ACCESS_MASK access = DELETE | SYNCHRONIZE | FILE_READ_ATTRIBUTES;
    ULONG options = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT;
    ULONG share = 0;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    IO_STATUS_BLOCK io;

    access |= directory ? FILE_LIST_DIRECTORY | FILE_TRAVERSE : FILE_READ_DATA | FILE_WRITE_DATA;
    options |= directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE;
    if (persistent)
    {
        share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        if (directory) access |= READ_CONTROL | WRITE_DAC;
    }
    else options |= FILE_DELETE_ON_CLOSE;
    RtlInitUnicodeString( &name, path );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, parent, NULL );
    return NtCreateFile( out, access, &attr, &io, NULL, 0, share, FILE_CREATE, options, NULL, 0 );
}

static NTSTATUS open_existing_stage_entry( HANDLE parent, const WCHAR *component, BOOL directory, HANDLE *out )
{
    FILE_ATTRIBUTE_TAG_INFORMATION tag;
    ACCESS_MASK access = DELETE | SYNCHRONIZE | FILE_READ_ATTRIBUTES;
    ULONG options = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    access |= directory ? FILE_LIST_DIRECTORY | FILE_TRAVERSE | READ_CONTROL | WRITE_DAC : FILE_READ_DATA;
    options |= directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE;
    RtlInitUnicodeString( &name, component );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, parent, NULL );
    if ((status = NtOpenFile( out, access, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              options ))) return status;
    status = NtQueryInformationFile( *out, &io, &tag, sizeof(tag), FileAttributeTagInformation );
    if (!status && (tag.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)))
        status = STATUS_REPARSE_POINT_ENCOUNTERED;
    if (status)
    {
        NtClose( *out );
        *out = NULL;
    }
    return status;
}

static unsigned int find_stage_entry( const struct package_stage *stage, unsigned int parent, const WCHAR *name )
{
    unsigned int index;

    for (index = stage->entries[parent].child; index; index = stage->entries[index].sibling)
        if (!wcsicmp( name, stage->entries[index].name )) break;
    return index;
}

static HRESULT resolve_stage_path( struct package_stage *stage, const WCHAR *path, BOOL create,
                                   unsigned int *result )
{
    const WCHAR *start = path, *end;
    struct package_stage_entry *entry;
    unsigned int parent = 0, depth = 0, index;
    WCHAR name[256];
    SIZE_T length;
    NTSTATUS status;
    BOOL directory;

    if (!path || wcslen( path ) > APPX_FILE_PLAN_MAX_PATH) return HRESULT_FROM_WIN32( ERROR_INVALID_NAME );
    for (;;)
    {
        for (end = start; *end && *end != '/' && *end != '\\'; ++end) {}
        length = end - start;
        if (!length || length >= ARRAY_SIZE(name) || ++depth > PACKAGE_STAGE_MAX_DEPTH)
            return HRESULT_FROM_WIN32( ERROR_INVALID_NAME );
        memcpy( name, start, length * sizeof(WCHAR) );
        name[length] = 0;
        if (!wine_package_valid_manifest_filename( name )) return HRESULT_FROM_WIN32( ERROR_INVALID_NAME );
        directory = !!*end;
        index = find_stage_entry( stage, parent, name );
        if (index)
        {
            entry = &stage->entries[index];
            if (entry->directory != directory || (create && (!directory || wcscmp( entry->name, name ))))
                return HRESULT_FROM_WIN32( ERROR_DUP_NAME );
        }
        else
        {
            if (!create) return HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND );
            if (stage->count == APPX_FILE_PLAN_MAX_ENTRIES) return HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW );
            index = stage->count;
            entry = &stage->entries[index];
            if (stage->adopted)
                status = open_existing_stage_entry( stage->entries[parent].handle, name, directory, &entry->handle );
            else
                status = create_stage_entry( stage->entries[parent].handle, name, directory, stage->persistent,
                                             &entry->handle );
            if (status) return stage_status( status );
            memcpy( entry->name, name, (length + 1) * sizeof(WCHAR) );
            entry->directory = directory;
            entry->parent = parent;
            entry->sibling = stage->entries[parent].child;
            stage->entries[parent].child = index;
            ++stage->count;
            if (stage->claimed && (status = get_stage_file_id( entry->handle, &entry->file_id )))
                return stage_status( status );
        }
        if (!directory)
        {
            *result = index;
            return S_OK;
        }
        parent = index;
        start = end + 1;
    }
}

static HRESULT WINAPI stage_package_payload( const WCHAR *name, const WCHAR *media_type,
                                             const BYTE *bytes, SIZE_T size, void *context )
{
    struct package_stage *stage = context;
    BYTE readback[4096];
    LARGE_INTEGER offset;
    IO_STATUS_BLOCK io;
    unsigned int index;
    SIZE_T position;
    ULONG length;
    HANDLE handle;
    NTSTATUS status;
    HRESULT hr;

    if (size > PACKAGE_STAGE_MAX_FILE || size > PACKAGE_STAGE_MAX_BYTES - stage->bytes)
        return HRESULT_FROM_WIN32( ERROR_FILE_TOO_LARGE );
    if (FAILED(hr = resolve_stage_path( stage, name, TRUE, &index ))) return hr;
    handle = stage->entries[index].handle;
    if (size && !stage->adopted)
    {
        status = NtWriteFile( handle, NULL, NULL, NULL, &io, bytes, size, NULL, NULL );
        if (status) return stage_status( status );
        if (io.Information != size) return HRESULT_FROM_WIN32( ERROR_WRITE_FAULT );
    }
    for (position = 0; position < size; position += length)
    {
        length = min( size - position, sizeof(readback) );
        offset.QuadPart = position;
        status = NtReadFile( handle, NULL, NULL, NULL, &io, readback, length, &offset, NULL );
        if (status) return stage_status( status );
        if (io.Information != length || memcmp( readback, bytes + position, length ))
            return HRESULT_FROM_WIN32( ERROR_DATA_CHECKSUM_ERROR );
    }
    stage->entries[index].size = size;
    stage->bytes += size;
    return S_OK;
}

static HRESULT stage_package_manifest( IAppxPackageReader *reader, struct package_stage *stage )
{
    IAppxFile *file;
    IStream *stream;
    STATSTG stat;
    BYTE *bytes = NULL;
    ULONG size;
    HRESULT hr;

    if (FAILED(hr = IAppxPackageReader_GetFootprintFile( reader, APPX_FOOTPRINT_FILE_TYPE_MANIFEST, &file )))
        return hr;
    hr = IAppxFile_GetStream( file, &stream );
    IAppxFile_Release( file );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = IStream_Stat( stream, &stat, STATFLAG_NONAME )))
    {
        if (!stat.cbSize.QuadPart || stat.cbSize.QuadPart > PACKAGE_STAGE_MAX_FILE)
            hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        else if (!(bytes = malloc( stat.cbSize.QuadPart ))) hr = E_OUTOFMEMORY;
        else if (SUCCEEDED(hr = IStream_Read( stream, bytes, stat.cbSize.QuadPart, &size )))
        {
            if (size != stat.cbSize.QuadPart) hr = HRESULT_FROM_WIN32( ERROR_HANDLE_EOF );
            else hr = stage_package_payload( L"AppxManifest.xml", NULL, bytes, size, stage );
        }
    }
    free( bytes );
    IStream_Release( stream );
    return hr;
}

union stage_directory_info
{
    FILE_ID_FULL_DIRECTORY_INFORMATION info;
    BYTE bytes[offsetof(FILE_ID_FULL_DIRECTORY_INFORMATION, FileName) + 256 * sizeof(WCHAR)];
};

static NTSTATUS query_stage_child( HANDLE directory, UNICODE_STRING *filter, union stage_directory_info *buffer,
                                  WCHAR *name, SIZE_T capacity )
{
    const FILE_ID_FULL_DIRECTORY_INFORMATION *info = &buffer->info;
    const SIZE_T offset = offsetof(FILE_ID_FULL_DIRECTORY_INFORMATION, FileName);
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    status = NtQueryDirectoryFile( directory, NULL, NULL, NULL, &io, buffer, sizeof(*buffer),
                                   FileIdFullDirectoryInformation, TRUE, filter, !!filter );
    if (status) return status;
    if (io.Information < offset || io.Information > sizeof(*buffer) || !info->FileNameLength ||
        info->FileNameLength > io.Information - offset || info->FileNameLength >= capacity * sizeof(WCHAR) ||
        info->FileNameLength % sizeof(WCHAR)) return STATUS_DATA_ERROR;
    memcpy( name, info->FileName, info->FileNameLength );
    name[info->FileNameLength / sizeof(WCHAR)] = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS verify_stage_directory( struct package_stage *stage, unsigned int parent )
{
    union stage_directory_info buffer;
    WCHAR name[256];
    unsigned int index;
    NTSTATUS status;

    for (;;)
    {
        status = query_stage_child( stage->entries[parent].handle, NULL, &buffer, name, ARRAY_SIZE(name) );
        if (status == STATUS_NO_MORE_FILES) return STATUS_SUCCESS;
        if (status) return status;
        if (!wcscmp( name, L"." ) || !wcscmp( name, L".." )) continue;
        index = find_stage_entry( stage, parent, name );
        if (!index || stage->entries[index].seen || wcscmp( name, stage->entries[index].name ) ||
            (buffer.info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !buffer.info.FileId.QuadPart ||
            (stage->entries[index].file_id && stage->entries[index].file_id != buffer.info.FileId.QuadPart))
            return STATUS_DATA_ERROR;
        stage->entries[index].file_id = buffer.info.FileId.QuadPart;
        stage->entries[index].seen = TRUE;
    }
}

static HRESULT verify_package_stage( struct package_stage *stage, const struct wine_package_data *data )
{
    FILE_ATTRIBUTE_TAG_INFORMATION tag;
    FILE_INTERNAL_INFORMATION internal;
    FILE_STANDARD_INFORMATION standard;
    IO_STATUS_BLOCK io;
    unsigned int i, index;
    NTSTATUS status;
    HRESULT hr;

    for (i = 0; i < stage->count; ++i)
    {
        struct package_stage_entry *entry = &stage->entries[i];

        if (!entry->seen) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        status = NtQueryInformationFile( entry->handle, &io, &internal, sizeof(internal), FileInternalInformation );
        if (status) return stage_status( status );
        if (internal.IndexNumber.QuadPart != entry->file_id) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        status = NtQueryInformationFile( entry->handle, &io, &tag, sizeof(tag), FileAttributeTagInformation );
        if (status) return stage_status( status );
        if ((tag.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) ||
            !!(tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != entry->directory)
            return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        if (entry->directory) status = verify_stage_directory( stage, i );
        else
        {
            status = NtQueryInformationFile( entry->handle, &io, &standard, sizeof(standard), FileStandardInformation );
            if (!status && (standard.NumberOfLinks != 1 || standard.EndOfFile.QuadPart != entry->size))
                status = STATUS_DATA_ERROR;
        }
        if (status) return stage_status( status );
    }
    for (i = 0; i < data->application_count; ++i)
    {
        const WCHAR *name = wine_package_string( data, data->applications[i].executable );

        if (FAILED(hr = resolve_stage_path( stage, name, FALSE, &index ))) return hr;
    }
    return S_OK;
}

static HRESULT protect_package_stage( HANDLE root, BOOL adopted )
{
    PSECURITY_DESCRIPTOR descriptor;
    DWORD error;
    PACL acl;

    error = GetSecurityInfo( root, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &acl, NULL, &descriptor );
    if (error) return HRESULT_FROM_WIN32( error );
    if (!acl) error = ERROR_INVALID_ACL;
    else if (adopted)
    {
        SECURITY_DESCRIPTOR_CONTROL control;
        DWORD revision;

        if (!GetSecurityDescriptorControl( descriptor, &control, &revision )) error = GetLastError();
        else if (!(control & SE_DACL_PROTECTED)) error = ERROR_INVALID_ACL;
    }
    else error = SetSecurityInfo( root, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  NULL, NULL, acl, NULL );
    LocalFree( descriptor );
    return HRESULT_FROM_WIN32( error );
}

static HRESULT populate_package_stage( IAppxPackageReader *reader, const struct wine_package_data *data,
                                        wine_visit_appx_deployment_payloads *visit, struct package_stage *stage )
{
    HRESULT hr;

    if (FAILED(hr = stage_package_manifest( reader, stage )) ||
        FAILED(hr = visit( reader, PACKAGE_STAGE_MAX_FILE, stage_package_payload, stage ))) return hr;
    hr = verify_package_stage( stage, data );
    if (SUCCEEDED(hr) && stage->adopted)
        TRACE( "verified existing framework stage, %u entries, %Iu bytes.\n", stage->count, stage->bytes );
    return hr;
}

static void close_package_stage( struct package_stage *stage )
{
    unsigned int i = stage->count;

    while (i--)
    {
        if (stage->entries[i].handle) NtClose( stage->entries[i].handle );
        stage->entries[i].handle = NULL;
    }
}

static NTSTATUS query_fresh_stage_child( HANDLE parent, const WCHAR *name, union stage_directory_info *buffer,
                                        WCHAR *found )
{
    UNICODE_STRING self = {0}, filter;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    HANDLE listing;
    NTSTATUS status;

    /* RestartScan alone does not discard a cached Wine listing for the
     * same mask. Open a new file object after each namespace transition. */
    InitializeObjectAttributes( &attr, &self, 0, parent, NULL );
    if ((status = NtOpenFile( &listing, FILE_LIST_DIRECTORY | SYNCHRONIZE, &attr, &io,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT )))
        return status;
    RtlInitUnicodeString( &filter, name );
    status = query_stage_child( listing, &filter, buffer, found, 256 );
    NtClose( listing );
    return status;
}

static NTSTATUS check_package_stage_absent( HANDLE parent, const WCHAR *name )
{
    union stage_directory_info buffer;
    WCHAR found[256];
    NTSTATUS status = query_fresh_stage_child( parent, name, &buffer, found );

    if (status == STATUS_NO_MORE_FILES || status == STATUS_NO_SUCH_FILE) return STATUS_SUCCESS;
    return status ? status : STATUS_OBJECT_NAME_COLLISION;
}

static NTSTATUS get_stage_directory_id( HANDLE parent, const WCHAR *name, LONGLONG *id )
{
    union stage_directory_info buffer;
    WCHAR found[256];
    NTSTATUS status = query_fresh_stage_child( parent, name, &buffer, found );

    if (status) return status;
    /* Cross-device directory entries have no file ID in Wine enumeration. */
    if (wcscmp( name, found )) return STATUS_OBJECT_NAME_COLLISION;
    if (!buffer.info.FileId.QuadPart || !(buffer.info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (buffer.info.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)))
        return STATUS_DATA_ERROR;
    *id = buffer.info.FileId.QuadPart;
    return STATUS_SUCCESS;
}

static HRESULT prove_package_staging( IAppxPackageReader *reader, const struct wine_package_data *data,
                                      wine_visit_appx_deployment_payloads *visit )
{
    static const WCHAR prefix[] = L".wine-appx-proof-";
    struct package_stage stage = {0};
    HANDLE drive = NULL, programs = NULL, apps = NULL, parent;
    WCHAR name[ARRAY_SIZE(prefix) + 38];
    GUID guid;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = CoCreateGuid( &guid ))) goto done;
    wcscpy( name, prefix );
    if (!StringFromGUID2( &guid, name + ARRAY_SIZE(prefix) - 1, 39 ))
    {
        hr = E_UNEXPECTED;
        goto done;
    }
    if ((status = open_stage_parent( NULL, NULL, L"C:\\", 0, &drive )) ||
        (status = open_stage_parent( drive, L"Program Files", L"C:\\Program Files", 0, &programs ))) goto failed;
    status = open_stage_parent( programs, L"WindowsApps", PACKAGE_INSTALL_ROOT, 0, &apps );
    if (status && status != STATUS_OBJECT_NAME_NOT_FOUND && status != STATUS_NO_SUCH_FILE) goto failed;
    parent = apps ? apps : programs;
    if (!(stage.entries = calloc( APPX_FILE_PLAN_MAX_ENTRIES, sizeof(*stage.entries) )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if ((status = create_stage_entry( parent, name, TRUE, FALSE, &stage.entries[0].handle ))) goto failed;
    stage.count = 1;
    stage.entries[0].directory = TRUE;
    stage.entries[0].seen = TRUE;
    status = get_stage_directory_id( parent, name, &stage.entries[0].file_id );
    hr = status ? stage_status( status ) : populate_package_stage( reader, data, visit, &stage );
    if (stage.count)
    {
        close_package_stage( &stage );
        if ((status = check_package_stage_absent( parent, name )))
        {
            WARN( "could not confirm stage removal, status %#lx.\n", status );
            if (SUCCEEDED(hr)) hr = stage_status( status );
        }
    }
    if (SUCCEEDED(hr))
        TRACE( "verified and removed authenticated package stage, %u entries, %Iu bytes.\n", stage.count, stage.bytes );
    goto done;

failed:
    hr = stage_status( status );
done:
    if (apps) NtClose( apps );
    if (programs) NtClose( programs );
    if (drive) NtClose( drive );
    free( stage.entries );
    return hr;
}

/* Reopen the verified names only after the server reports that no journal
 * or catalog publication still owns the stage. Validate all identities before
 * removing any entry. An interrupted worker leaves the stage for recovery. */
static NTSTATUS reopen_package_stage( struct package_stage *stage, HANDLE parent, const WCHAR *name )
{
    const ULONG share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    FILE_INTERNAL_INFORMATION internal;
    union stage_directory_info buffer;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING filter;
    IO_STATUS_BLOCK io;
    WCHAR found[256];
    unsigned int i;
    NTSTATUS status;

    for (i = 0; i < stage->count; ++i)
    {
        struct package_stage_entry *entry = &stage->entries[i];
        HANDLE directory = i ? stage->entries[entry->parent].handle : parent;
        const WCHAR *component = i ? entry->name : name;
        ULONG options = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT;
        ACCESS_MASK access = DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE;

        RtlInitUnicodeString( &filter, component );
        if ((status = query_stage_child( directory, &filter, &buffer, found, ARRAY_SIZE(found) ))) return status;
        if (wcscmp( component, found ) || !entry->file_id || buffer.info.FileId.QuadPart != entry->file_id ||
            (buffer.info.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) ||
            !!(buffer.info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != entry->directory)
            return STATUS_FILE_LOCK_CONFLICT;
        options |= entry->directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE;
        if (entry->directory) access |= FILE_LIST_DIRECTORY | FILE_TRAVERSE;
        InitializeObjectAttributes( &attr, &filter, OBJ_CASE_INSENSITIVE, directory, NULL );
        if ((status = NtOpenFile( &entry->handle, access, &attr, &io, share, options ))) return status;
        if ((status = NtQueryInformationFile( entry->handle, &io, &internal, sizeof(internal),
                                              FileInternalInformation ))) return status;
        if (internal.IndexNumber.QuadPart != entry->file_id) return STATUS_FILE_LOCK_CONFLICT;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS remove_package_stage( struct package_stage *stage, HANDLE parent, const WCHAR *name )
{
    FILE_DISPOSITION_INFORMATION disposition = {TRUE};
    NTSTATUS status, first = STATUS_SUCCESS;
    unsigned int i = stage->count;
    IO_STATUS_BLOCK io;

    if (!stage->entries[0].handle && (status = reopen_package_stage( stage, parent, name ))) return status;
    while (i--)
    {
        HANDLE handle = stage->entries[i].handle;

        status = NtSetInformationFile( handle, &io, &disposition, sizeof(disposition), FileDispositionInformation );
        if (status && !first) first = status;
        NtClose( handle );
        stage->entries[i].handle = NULL;
    }
    return first ? first : check_package_stage_absent( parent, name );
}

struct framework_stage_location
{
    HKEY user;
    HANDLE target, staging;
    const WCHAR *leaf;
    const void *catalog;
    UINT32 catalog_size;
};

static void format_stage_sibling( WCHAR *name, const WCHAR *prefix, const BYTE *nonce )
{
    static const WCHAR hex[] = L"0123456789abcdef";
    unsigned int i;

    while (*prefix) *name++ = *prefix++;
    for (i = 0; i < sizeof(GUID); ++i)
    {
        *name++ = hex[nonce[i] >> 4];
        *name++ = hex[nonce[i] & 15];
    }
    *name = 0;
}

/* Once the empty directory has a durable ownership marker, it can occupy
 * the canonical name. A crash before then leaves the name available. */
static HRESULT claim_framework_stage( const struct framework_stage_location *location, struct package_stage *stage )
{
    WCHAR sibling[ARRAY_SIZE(L".wine-appx-build-") + 2 * sizeof(GUID)];
    struct package_stage_entry *root = stage->entries;
    unsigned int movement;
    NTSTATUS status;
    HANDLE handle;
    HRESULT hr;
    GUID nonce;

    if (FAILED(hr = CoCreateGuid( &nonce ))) return hr;
    format_stage_sibling( sibling, L".wine-appx-build-", (const BYTE *)&nonce );
    if ((status = create_stage_entry( location->staging, sibling, TRUE, TRUE, &handle ))) return stage_status( status );
    status = get_stage_file_id( handle, &root->file_id );
    NtClose( handle );
    if (status) return stage_status( status );
    root->directory = TRUE;
    stage->count = 1;
    hr = submit_package_stage_move( location->user, APPX_STAGE_CLAIM, location->target, location->staging,
                                    root->file_id, (const BYTE *)&nonce, location->catalog,
                                    location->catalog_size, &movement );
    if (SUCCEEDED(hr)) stage->claimed = TRUE;
    else if (movement == APPX_STAGE_NO_MOVE && (status = remove_package_stage( stage, location->staging, sibling )))
        WARN( "could not remove unused build stage, status %#lx.\n", status );
    return hr;
}

static HRESULT quarantine_framework_stage( const struct framework_stage_location *location, struct package_stage *stage,
                                           BOOL remove )
{
    WCHAR sibling[ARRAY_SIZE(L".wine-appx-quarantine-") + 2 * sizeof(GUID)];
    unsigned int movement;
    NTSTATUS status;
    HRESULT hr;
    GUID nonce;

    close_package_stage( stage );
    if (FAILED(hr = CoCreateGuid( &nonce ))) return hr;
    if (FAILED(hr = submit_package_stage_move( location->user, APPX_STAGE_QUARANTINE, location->target, location->staging,
                                              stage->entries[0].file_id, (const BYTE *)&nonce, location->catalog,
                                              location->catalog_size, &movement ))) return hr;
    /* A previous attempt's stage stays intact. Only this attempt's
     * recorded entries can be deleted, and only at the new name. */
    if (!remove) return S_OK;
    format_stage_sibling( sibling, L".wine-appx-quarantine-", (const BYTE *)&nonce );
    status = remove_package_stage( stage, location->staging, sibling );
    return stage_status( status );
}

static HRESULT read_framework_stage( IAppxPackageReader *reader, const struct wine_package_data *data,
                                     wine_visit_appx_deployment_payloads *visit,
                                     const struct framework_stage_location *location, struct package_stage *stage )
{
    struct package_stage_entry *root = stage->entries;
    LONGLONG id;
    NTSTATUS status;
    HRESULT hr;

    if ((status = get_stage_directory_id( location->staging, location->leaf, &id ))) return stage_status( status );
    if (id != root->file_id) return stage_status( STATUS_FILE_LOCK_CONFLICT );
    if ((status = open_existing_stage_entry( location->staging, location->leaf, TRUE, &root->handle )) ||
        (status = get_stage_file_id( root->handle, &id ))) return stage_status( status );
    if (id != root->file_id) return stage_status( STATUS_FILE_LOCK_CONFLICT );
    root->seen = TRUE;
    if (FAILED(hr = protect_package_stage( root->handle, stage->adopted ))) return hr;
    return populate_package_stage( reader, data, visit, stage );
}

static BOOL framework_stage_mismatch( HRESULT hr )
{
    return hr == HRESULT_FROM_WIN32( ERROR_INVALID_ACL ) || hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ) ||
           hr == HRESULT_FROM_WIN32( ERROR_PATH_NOT_FOUND ) || hr == HRESULT_FROM_WIN32( ERROR_INVALID_DATA ) ||
           hr == HRESULT_FROM_WIN32( ERROR_HANDLE_EOF ) || hr == HRESULT_FROM_WIN32( ERROR_DATA_CHECKSUM_ERROR ) ||
           hr == HRESULT_FROM_WIN32( ERROR_CRC );
}

static BOOL framework_cancel_requested( struct deployment_operation *operation )
{
    BOOL requested;

    EnterCriticalSection( &operation->cs );
    requested = operation->cancel_requested && !operation->install_admitted;
    LeaveCriticalSection( &operation->cs );
    return requested;
}

static HRESULT prepare_framework_stage( struct deployment_operation *operation, IAppxPackageReader *reader,
                                        const struct wine_package_data *data, wine_visit_appx_deployment_payloads *visit,
                                        const struct framework_stage_location *location, struct package_stage *stage )
{
    struct package_stage_entry *root;
    NTSTATUS status;
    HRESULT hr, move_hr;

    if (!(root = stage->entries = calloc( APPX_FILE_PLAN_MAX_ENTRIES, sizeof(*stage->entries) )))
        return E_OUTOFMEMORY;
    status = get_stage_directory_id( location->staging, location->leaf, &root->file_id );
    if (status != STATUS_NO_MORE_FILES && status != STATUS_NO_SUCH_FILE && status != STATUS_OBJECT_NAME_NOT_FOUND)
    {
        if (status) return stage_status( status );
        /* Complete stages, including earlier unmarked ones returned by
         * cold recovery, can be adopted after exact verification. */
        stage->adopted = TRUE;
        root->directory = TRUE;
        stage->count = 1;
        hr = read_framework_stage( reader, data, visit, location, stage );
        if (!framework_stage_mismatch( hr ) || framework_cancel_requested( operation )) return hr;
        move_hr = quarantine_framework_stage( location, stage, FALSE );
        if (move_hr == HRESULT_FROM_WIN32( ERROR_NOT_FOUND )) return hr;
        if (FAILED(move_hr)) return move_hr;
        memset( stage->entries, 0, stage->count * sizeof(*stage->entries) );
        stage->count = stage->bytes = 0;
        stage->adopted = FALSE;
    }
    if (framework_cancel_requested( operation )) return HRESULT_FROM_WIN32( ERROR_INSTALL_CANCEL );
    if (FAILED(hr = claim_framework_stage( location, stage ))) return hr;
    return read_framework_stage( reader, data, visit, location, stage );
}

static BOOL allow_framework_transaction( struct deployment_operation *operation )
{
    BOOL allowed;

    EnterCriticalSection( &operation->cs );
    if ((allowed = operation->install_admitted || !operation->cancel_requested)) operation->install_admitted = TRUE;
    LeaveCriticalSection( &operation->cs );
    return allowed;
}

static BOOL framework_install_supported( const struct deployment_operation *operation, const WCHAR *name,
                                         const struct wine_package_data *data )
{
    UINT32 count;

    wine_package_dependencies( data, &count );
    return operation->add_options == DeploymentOptions_None && wine_package_is_framework( data ) &&
           !wine_package_is_implicit( data ) && data->architecture == PROCESSOR_ARCHITECTURE_AMD64 && !count &&
           !*wine_package_string( data, data->resource_id ) && wine_package_valid_manifest_filename( name );
}

static HRESULT check_framework_catalog( HKEY user, BOOL *key_exists )
{
    HKEY key;
    DWORD count;
    LONG error;

    *key_exists = FALSE;
    error = wine_appx_open_catalog_key( user, &key );
    if (error == ERROR_FILE_NOT_FOUND) return S_OK;
    if (error) return HRESULT_FROM_WIN32( error );
    error = RegQueryInfoKeyW( key, NULL, NULL, NULL, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL );
    RegCloseKey( key );
    if (error) return HRESULT_FROM_WIN32( error );
    *key_exists = TRUE;
    return count ? E_NOTIMPL : S_OK;
}

static NTSTATUS open_framework_parents( HANDLE *apps, HANDLE *staging )
{
    const ACCESS_MASK access = FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD;
    HANDLE drive = NULL, programs = NULL;
    NTSTATUS status;

    if (!(status = open_stage_parent( NULL, NULL, L"C:\\", 0, &drive )) &&
        !(status = open_stage_parent( drive, L"Program Files", L"C:\\Program Files", 0, &programs )) &&
        !(status = open_stage_parent( programs, L"WindowsApps", PACKAGE_INSTALL_ROOT, access, apps )))
        status = open_stage_parent( *apps, L".wine-appx-stage", PACKAGE_INSTALL_ROOT L"\\.wine-appx-stage", access,
                                    staging );
    if (programs) NtClose( programs );
    if (drive) NtClose( drive );
    return status;
}

static HRESULT retire_framework( HKEY user, unsigned int operation, HANDLE apps, HANDLE staging,
                                 const void *catalog, UINT32 catalog_size )
{
    GUID nonce;
    HRESULT hr;

    if (FAILED(hr = CoCreateGuid( &nonce ))) return hr;
    return submit_package_remove( user, operation, apps, staging, (const BYTE *)&nonce, catalog, catalog_size, NULL );
}

static HRESULT remove_owned_framework( HKEY user, const WCHAR *name, const struct package_registry_value *before )
{
    HANDLE apps = NULL, staging = NULL;
    const void *catalog = NULL;
    UINT32 catalog_size;
    NTSTATUS status;
    HRESULT hr;

    if ((status = open_framework_parents( &apps, &staging ))) hr = stage_status( status );
    else if (SUCCEEDED(hr = make_package_comparison( name, NULL, TRUE, before, &catalog, &catalog_size )))
        hr = retire_framework( user, APPX_REMOVE_EXECUTE, apps, staging, catalog, catalog_size );
    free( (void *)catalog );
    if (staging) NtClose( staging );
    if (apps) NtClose( apps );
    return hr;
}

static HRESULT install_authenticated_framework( struct deployment_operation *operation, IAppxPackageReader *reader,
                                                wine_visit_appx_deployment_payloads *visit, const WCHAR *name,
                                                const struct wine_package_data *data )
{
    struct package_registry_value before = {0};
    struct wine_appx_registry_result result;
    struct package_install_plan *plan = NULL;
    struct package_stage stage = {.persistent = TRUE};
    struct framework_stage_location location = {0};
    HANDLE apps = NULL, staging = NULL, mutex = NULL;
    const void *catalog = NULL;
    BOOL key_exists, remove_stage = TRUE;
    unsigned int ownership;
    UINT32 catalog_size;
    HKEY user = NULL;
    HRESULT hr, abort_hr, cleanup_hr;
    NTSTATUS status;

    /* The private prefix operator provisions and owns these parents and
     * keeps the prefix quiescent. Recovery revalidates them on the server. */
    if ((status = open_framework_parents( &apps, &staging )))
    {
        hr = status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_NO_SUCH_FILE ? E_NOTIMPL : stage_status( status );
        goto done;
    }
    if (FAILED(hr = HRESULT_FROM_WIN32( wine_appx_open_user( KEY_READ | KEY_WRITE, &user ) )) ||
        FAILED(hr = HRESULT_FROM_WIN32( wine_appx_lock_catalog( &mutex ) )) ||
        FAILED(hr = recover_package_files( user )) || FAILED(hr = check_framework_catalog( user, &key_exists )) ||
        FAILED(hr = make_package_comparison( name, data, key_exists, &before, &catalog, &catalog_size )) ||
        FAILED(hr = submit_package_remove( user, APPX_REMOVE_QUERY, NULL, NULL, NULL, NULL, 0, &ownership ))) goto done;
    if (ownership == APPX_OWNERSHIP_RETAINED)
    {
        if (!allow_framework_transaction( operation ))
        {
            hr = HRESULT_FROM_WIN32( ERROR_INSTALL_CANCEL );
            goto done;
        }
        if (FAILED(hr = retire_framework( user, APPX_REMOVE_RECLAIM, apps, staging, catalog, catalog_size ))) goto done;
    }
    if ((status = check_package_stage_absent( apps, name )))
    {
        hr = stage_status( status );
        goto done;
    }
    location = (struct framework_stage_location){user, apps, staging, name, catalog, catalog_size};
    if (FAILED(hr = prepare_framework_stage( operation, reader, data, visit, &location, &stage )) ||
        FAILED(hr = create_package_install_plan( data, stage.entries[0].handle, &plan ))) goto done;
    if (!allow_framework_transaction( operation ))
    {
        hr = HRESULT_FROM_WIN32( ERROR_INSTALL_CANCEL );
        goto done;
    }

    hr = submit_package_install( user, APPX_INSTALL_PREPARE, apps, staging, plan, catalog, catalog_size, &result );
    release_package_install_plan( plan );
    plan = NULL;
    remove_stage = result.publication == APPX_REGISTRY_UNPUBLISHED && !(result.state & APPX_REGISTRY_HAS_INTENT);
    if (result.publication != APPX_REGISTRY_UNPUBLISHED || !(result.state & APPX_REGISTRY_HAS_INTENT))
    {
        if (SUCCEEDED(hr)) hr = HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
        goto done;
    }

    close_package_stage( &stage );
    if (SUCCEEDED(hr) && result.state == APPX_REGISTRY_HAS_INTENT)
    {
        hr = submit_package_install( user, APPX_INSTALL_COMMIT, NULL, NULL, NULL, NULL, 0, &result );
        remove_stage = result.publication == APPX_REGISTRY_UNPUBLISHED && !(result.state & APPX_REGISTRY_HAS_INTENT);
        if (SUCCEEDED(hr))
        {
            if (result.publication == APPX_REGISTRY_PUBLISHED_SYNCED && !result.state)
                TRACE( "installed authenticated framework %s, %u entries, %Iu bytes.\n", debugstr_w(name),
                       stage.count, stage.bytes );
            else hr = HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
        }
    }
    else if (SUCCEEDED(hr)) hr = HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );

    if (result.publication == APPX_REGISTRY_UNPUBLISHED && (result.state & APPX_REGISTRY_HAS_INTENT))
    {
        abort_hr = submit_package_install( user, APPX_INSTALL_ABORT, NULL, NULL, NULL, NULL, 0, &result );
        remove_stage = SUCCEEDED(abort_hr) && result.publication == APPX_REGISTRY_UNPUBLISHED && !result.state;
        if (!remove_stage) WARN( "could not settle framework install intent, hr %#lx, publication %u, state %#x.\n",
                                 abort_hr, result.publication, result.state );
    }

done:
    release_package_install_plan( plan );
    if (remove_stage && stage.claimed && FAILED(cleanup_hr = quarantine_framework_stage( &location, &stage, TRUE )))
    {
        WARN( "could not remove owned framework stage, hr %#lx.\n", cleanup_hr );
        hr = HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE );
    }
    if (!remove_stage && FAILED(hr))
        WARN( "framework install ownership remains with the server, hr %#lx.\n", hr );
    close_package_stage( &stage );
    free( stage.entries );
    free( (void *)catalog );
    if (mutex) wine_appx_unlock_catalog( mutex );
    if (user) RegCloseKey( user );
    if (staging) NtClose( staging );
    if (apps) NtClose( apps );
    return hr;
}

static HRESULT inspect_archive( struct deployment_operation *operation, IStream *stream,
                                HRESULT *extended_error, BOOL *is_bundle )
{
    struct deployment_preflight preflight = {extended_error, is_bundle};
    wine_create_appx_deployment_reader_v4 *create_reader;
    wine_free_appx_authentication_evidence *free_evidence;
    wine_visit_appx_deployment_payloads *visit;
    struct wine_appx_authentication_evidence *evidence = NULL;
    IAppxPackageReader *package = NULL;
    IAppxBundleReader *bundle = NULL;
    IStream *snapshot = NULL;
    HMODULE packaging;
    HRESULT hr = E_NOTIMPL;

    if (!(packaging = LoadLibraryExW( L"appxpackaging.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 )))
        return HRESULT_FROM_WIN32( GetLastError() );
    create_reader = (void *)GetProcAddress( packaging, "__wine_create_appx_deployment_reader_v4" );
    free_evidence = (void *)GetProcAddress( packaging, "__wine_free_appx_authentication_evidence" );
    visit = (void *)GetProcAddress( packaging, "__wine_visit_appx_deployment_payloads" );
    if (!create_reader || !free_evidence) TRACE( "deployment authentication evidence ABI unavailable.\n" );
    else if (SUCCEEDED(hr = create_reader( stream, preflight_archive, &preflight, &package, &bundle,
                                           &evidence, &snapshot )))
    {
        if (!evidence || !evidence->signer || !evidence->message_store || !snapshot ||
            (!!package == !!bundle) || (!!bundle != *is_bundle)) hr = E_UNEXPECTED;
        else if (package && (!preflight.name || !preflight.data || !preflight.applicability.family_count ||
                 !wine_package_validate( preflight.data, preflight.data->size ) ||
                 !wine_package_value_identity( preflight.name, preflight.data )))
            hr = E_UNEXPECTED;
        else if (package) hr = check_package_applicability( preflight.data, &preflight.applicability );
        if (SUCCEEDED(hr) && package) hr = check_package_publisher( preflight.data, evidence->signer );
        if (SUCCEEDED(hr) && package) hr = check_package_trust( evidence );
        if (SUCCEEDED(hr))
        {
            if (!package || !visit) hr = E_NOTIMPL;
            else if (framework_install_supported( operation, preflight.name, preflight.data ))
                hr = install_authenticated_framework( operation, package, visit, preflight.name, preflight.data );
            else if (SUCCEEDED(hr = prove_package_staging( package, preflight.data, visit ))) hr = E_NOTIMPL;
        }
    }
    if (snapshot) IStream_Release( snapshot );
    if (package) IAppxPackageReader_Release( package );
    if (bundle) IAppxBundleReader_Release( bundle );
    if (free_evidence) free_evidence( evidence );
    package_applicability_clear( &preflight.applicability );
    free( preflight.data );
    free( preflight.name );
    FreeLibrary( packaging );

    if (hr == OPC_E_ZIP_MISSING_END_OF_CENTRAL_DIRECTORY || hr == OPC_E_MISSING_CONTENT_TYPES)
    {
        *extended_error = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        return HRESULT_FROM_WIN32( ERROR_INSTALL_OPEN_PACKAGE_FAILED );
    }
    return hr;
}

static HRESULT open_package_file( struct deployment_operation *operation, HRESULT *extended_error, BOOL *is_bundle )
{
    IStream *stream;
    HRESULT hr;

    if (FAILED(hr = SHCreateStreamOnFileEx( operation->path, STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL,
                                           FALSE, NULL, &stream )))
    {
        if (hr == E_OUTOFMEMORY) return hr;
        *extended_error = hr;
        return HRESULT_FROM_WIN32( ERROR_INSTALL_OPEN_PACKAGE_FAILED );
    }

    hr = inspect_archive( operation, stream, extended_error, is_bundle );
    IStream_Release( stream );
    return hr;
}

static void set_add_package_error_text( struct deployment_operation *impl, HRESULT hr, HRESULT error, BOOL is_bundle )
{
    static const WCHAR signature_error[] =
        L"error 0x800B0100: The app package must be digitally signed for signature validation.";
    static const WCHAR bundle_signature_error[] =
        L"error 0x800B0100: The app bundle must be digitally signed for signature validation.";
    static const WCHAR format[] = L"error 0x%08lX: Opening the package from location %s failed.";
    const WCHAR *name = PathFindFileNameW( impl->path );
    size_t size = wcslen( name ) + ARRAY_SIZE(format) + 8;
    WCHAR *message;
    int len;

    if (error == TRUST_E_NOSIGNATURE)
    {
        if (is_bundle)
            WindowsCreateString( bundle_signature_error, ARRAY_SIZE(bundle_signature_error) - 1, &impl->result->error_text );
        else
            WindowsCreateString( signature_error, ARRAY_SIZE(signature_error) - 1, &impl->result->error_text );
        return;
    }
    if (hr != HRESULT_FROM_WIN32( ERROR_INSTALL_OPEN_PACKAGE_FAILED )) return;
    if (!(message = malloc( size * sizeof(*message) ))) return;
    len = swprintf( message, size, format, error, name );
    if (len >= 0) WindowsCreateString( message, len, &impl->result->error_text );
    free( message );
}

static void CALLBACK deployment_callback( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct deployment_operation *impl = context;
    struct wine_package_data *data = NULL;
    HANDLE deployment_mutex = NULL;
    HANDLE directory = NULL, manifest = NULL;
    WCHAR *name = NULL;
    BOOL admitted = FALSE, completed = FALSE, canceled = FALSE, is_bundle = FALSE;
    HRESULT hr, init_hr, extended_error = S_OK;

    TRACE( "operation %p, kind %u.\n", impl, impl->kind );
    init_hr = hr = RoInitialize( RO_INIT_MULTITHREADED );
    if (SUCCEEDED(hr))
    {
        report_progress( impl, 0 );
        EnterCriticalSection( &impl->cs );
        canceled = impl->cancel_requested;
        LeaveCriticalSection( &impl->cs );
        if (!canceled && impl->kind == DEPLOYMENT_ADD) hr = open_package_file( impl, &extended_error, &is_bundle );
        else if (!canceled && impl->kind == DEPLOYMENT_REGISTER)
        {
            hr = package_manifest_read_registration( impl->path, &name, &data, &directory, &manifest, &extended_error );
            /* A decoded declaration cannot be published until activation
             * and executable admission can honor its package ownership. */
            if (SUCCEEDED(hr) && data->format == WINE_PACKAGE_DATA_VERSION_4) hr = E_NOTIMPL;
            if (SUCCEEDED(hr) && directory)
                hr = HRESULT_FROM_WIN32( wine_appx_lock_catalog( &deployment_mutex ) );
        }
        else if (!canceled && impl->kind == DEPLOYMENT_REMOVE)
        {
            /* Keep Cancel responsive while waiting for deployment admission. */
            hr = HRESULT_FROM_WIN32( wine_appx_lock_catalog( &deployment_mutex ) );
        }
    }
    if (!canceled && SUCCEEDED(hr) && impl->kind != DEPLOYMENT_ADD && !deployment_mutex)
        hr = HRESULT_FROM_WIN32( wine_appx_lock_catalog( &deployment_mutex ) );

    /* Decide cancellation or admission while holding the operation lock, but
     * never hold it across catalog recovery or registration. IAsyncInfo status
     * and cancellation must remain observable while the admitted transaction
     * performs file, ACL, registry, and server work. */
    EnterCriticalSection( &impl->cs );
    if (impl->cancel_requested && !impl->install_admitted && hr != HRESULT_FROM_WIN32( ERROR_RECOVERY_FAILURE ))
    {
        impl->error = S_OK;
        InterlockedExchange( &impl->result->error, HRESULT_FROM_WIN32( ERROR_INSTALL_CANCEL ) );
        impl->status = Canceled;
    }
    else
    {
        if (impl->kind == DEPLOYMENT_ADD && FAILED(extended_error))
            set_add_package_error_text( impl, hr, extended_error, is_bundle );
        if (impl->kind != DEPLOYMENT_ADD && SUCCEEDED(hr))
            admitted = impl->install_admitted = TRUE;
        else
        {
            impl->error = hr;
            InterlockedExchange( &impl->result->error, FAILED(extended_error) ? extended_error : hr );
            impl->status = FAILED(hr) ? Error : Completed;
            completed = impl->status == Completed;
        }
    }
    LeaveCriticalSection( &impl->cs );

    if (admitted)
    {
        hr = recover_package_files( impl->user );
        if (SUCCEEDED(hr))
        {
            if (impl->kind == DEPLOYMENT_REMOVE) hr = remove_package( impl->user, impl->path, impl->removal_options );
            else if (directory) hr = register_loose_package_receipt_locked( impl->user, data, directory );
            else hr = register_package( impl->user, name, data );
        }
        EnterCriticalSection( &impl->cs );
        impl->error = hr;
        InterlockedExchange( &impl->result->error, FAILED(extended_error) ? extended_error : hr );
        impl->status = FAILED(hr) ? Error : Completed;
        completed = impl->status == Completed;
        LeaveCriticalSection( &impl->cs );
    }
    if (deployment_mutex) wine_appx_unlock_catalog( deployment_mutex );
    if (manifest) NtClose( manifest );
    if (directory) NtClose( directory );
    free( data );
    free( name );
    if (completed) report_progress( impl, 100 );
    invoke_completed( impl );
    if (SUCCEEDED(init_hr)) RoUninitialize();
    operation_Release( &impl->IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_iface );
}

HRESULT deployment_operation_create( const WCHAR *path, enum deployment_kind kind, unsigned int options, deployment_async **out )
{
    static LONG next_id;
    struct deployment_operation *impl;
    HRESULT hr;
    LONG status;
    HANDLE token;

    TRACE( "path %s, kind %u, out %p.\n", debugstr_w(path), kind, out );
    *out = NULL;
    /* The threadpool worker uses the process token. Do not transfer an
     * impersonated caller's hive or silently change its execution context. */
    if (OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
    {
        CloseHandle( token );
        return HRESULT_FROM_WIN32( ERROR_NOT_SUPPORTED );
    }
    if ((status = GetLastError()) != ERROR_NO_TOKEN) return HRESULT_FROM_WIN32( status );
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
    impl->kind = kind;
    if (kind == DEPLOYMENT_ADD) impl->add_options = options;
    else if (kind == DEPLOYMENT_REMOVE) impl->removal_options = options;
    InitializeCriticalSectionEx( &impl->cs, 0, 0 );
    hr = CoCreateGuid( &impl->result->activity_id );
    if (SUCCEEDED(hr) && kind != DEPLOYMENT_ADD &&
        (status = wine_appx_open_user( KEY_READ | KEY_WRITE, &impl->user ))) hr = HRESULT_FROM_WIN32( status );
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
