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
#include "aclapi.h"
#include "roapi.h"
#include "userenv.h"
#include "winreg.h"
#include "winternl.h"
#include "winioctl.h"
#include "wine/appmodel.h"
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

struct package_dacl_change
{
    const WCHAR *path;
    PSECURITY_DESCRIPTOR descriptor;
    PACL replacement;
    BOOL changed;
};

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

static BOOL registry_value_equal( const struct package_registry_value *value, BOOL present,
                                  DWORD type, const BYTE *data, DWORD size )
{
    return value->present == present && (!present ||
           (value->type == type && value->size == size && !memcmp( value->data, data, size )));
}

static LONG rollback_registry_value( HKEY key, const WCHAR *name,
                                     const struct package_registry_value *before,
                                     BOOL expected_present, DWORD expected_type,
                                     const BYTE *expected_data, DWORD expected_size )
{
    struct package_registry_value current;
    LONG status;

    if ((status = read_registry_value( key, name, &current ))) return status;
    if (!registry_value_equal( &current, expected_present, expected_type, expected_data, expected_size ))
    {
        WARN( "Not rolling back concurrently changed package catalog value %s.\n", debugstr_w(name) );
        release_registry_value( &current );
        return ERROR_BUSY;
    }
    if (before->present)
        status = RegSetValueExW( key, name, 0, before->type, before->data, before->size );
    else if (current.present)
        status = RegDeleteValueW( key, name );
    else
        status = ERROR_SUCCESS;
    release_registry_value( &current );
    return status;
}

static LONG remove_empty_registry_key( HKEY user )
{
    DWORD subkeys, values;
    HKEY key;
    LONG status;

    if ((status = RegOpenKeyExW( user, WINE_PACKAGE_REGISTRY_KEY, 0, KEY_QUERY_VALUE, &key )))
        return status;
    status = RegQueryInfoKeyW( key, NULL, NULL, NULL, &subkeys, NULL, NULL,
                               &values, NULL, NULL, NULL, NULL );
    RegCloseKey( key );
    if (status) return status;
    if (subkeys || values) return ERROR_BUSY;
    return RegDeleteKeyW( user, WINE_PACKAGE_REGISTRY_KEY );
}

static HRESULT acquire_package_deployment_mutex( HANDLE *mutex )
{
    DWORD wait;

    *mutex = CreateMutexW( NULL, FALSE, WINE_PACKAGE_DEPLOYMENT_MUTEX );
    if (!*mutex) return HRESULT_FROM_WIN32( GetLastError() );
    wait = WaitForSingleObject( *mutex, INFINITE );
    if (wait == WAIT_OBJECT_0) return S_OK;
    if (wait == WAIT_ABANDONED)
    {
        WARN( "Continuing after an abandoned package deployment transaction.\n" );
        return S_OK;
    }
    CloseHandle( *mutex );
    *mutex = NULL;
    return wait == WAIT_FAILED ? HRESULT_FROM_WIN32( GetLastError() ) : E_FAIL;
}

static void release_dacl_change( struct package_dacl_change *change )
{
    free( change->replacement );
    LocalFree( change->descriptor );
    memset( change, 0, sizeof(*change) );
}

static HRESULT prepare_package_dacl( const struct wine_package_data *data, BOOL add, HANDLE directory,
                                     struct package_dacl_change *change )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    const WCHAR *name = wine_package_string( data, data->name );
    const WCHAR *publisher_id = wine_package_string( data, data->publisher_id );
    PACL original = NULL;
    PACL prefix = NULL;
    DWORD error;
    HRESULT hr;

    memset( change, 0, sizeof(*change) );
    change->path = wine_package_string( data, data->path );
    if (!name || !publisher_id || !change->path ||
        swprintf( family, ARRAY_SIZE(family), L"%s_%s", name, publisher_id ) < 0)
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (FAILED(hr = create_package_prefix( family, &prefix ))) return hr;
    if (directory)
        error = GetSecurityInfo( directory, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                  NULL, NULL, &original, NULL, &change->descriptor );
    else
        error = GetNamedSecurityInfoW( (WCHAR *)change->path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                       NULL, NULL, &original, NULL, &change->descriptor );
    if (error)
    {
        hr = HRESULT_FROM_WIN32( error );
        goto done;
    }
    if (FAILED(hr = create_updated_acl( original, prefix, add,
                                        &change->replacement, &change->changed ))) goto done;
done:
    free( prefix );
    if (FAILED(hr)) release_dacl_change( change );
    return hr;
}

static HRESULT apply_package_dacl( const struct package_dacl_change *change, HANDLE directory )
{
    DWORD error;

    if (!change->changed) return S_OK;
    if (directory)
        error = SetSecurityInfo( directory, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                  NULL, NULL, change->replacement, NULL );
    else
        error = SetNamedSecurityInfoW( (WCHAR *)change->path, SE_FILE_OBJECT,
                                       DACL_SECURITY_INFORMATION, NULL, NULL,
                                       change->replacement, NULL );
    return HRESULT_FROM_WIN32( error );
}

static HRESULT register_package( HKEY user, const WCHAR *name, const struct wine_package_data *data )
{
    struct package_registry_value before = {0};
    struct package_dacl_change dacl = {0};
    DWORD disposition = 0;
    LONG rollback_status = ERROR_SUCCESS, status;
    BOOL remove_created_key = FALSE;
    HKEY key;
    HRESULT hr;

    if (FAILED(hr = prepare_package_dacl( data, TRUE, NULL, &dacl ))) return hr;
    status = RegCreateKeyExW( user, WINE_PACKAGE_REGISTRY_KEY, 0, NULL, 0,
                              KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, &disposition );
    if (status)
    {
        hr = HRESULT_FROM_WIN32( status );
        goto done;
    }
    if (!(status = read_registry_value( key, name, &before )))
        status = RegSetValueExW( key, name, 0, REG_BINARY, (const BYTE *)data, data->size );
    if (status)
    {
        hr = HRESULT_FROM_WIN32( status );
        remove_created_key = disposition == REG_CREATED_NEW_KEY;
    }
    else if (FAILED(hr = apply_package_dacl( &dacl, NULL )))
    {
        rollback_status = rollback_registry_value( key, name, &before, TRUE, REG_BINARY,
                                                   (const BYTE *)data, data->size );
        if (rollback_status)
            WARN( "Failed to roll back package catalog value %s, error %lu.\n",
                  debugstr_w(name), rollback_status );
        else if (disposition == REG_CREATED_NEW_KEY && !before.present)
            remove_created_key = TRUE;
    }
    RegCloseKey( key );
    if (remove_created_key && (status = remove_empty_registry_key( user )))
        WARN( "Failed to remove newly created package catalog key, error %lu.\n", status );
done:
    release_registry_value( &before );
    release_dacl_change( &dacl );
    return hr;
}

/* Bind a catalog value to the identity serialized by the manifest producer.
 * Do not use the stricter public full-name parser here: v1 snapshots may have
 * been produced before strict package-string validation was introduced. */
static BOOL package_value_identity( const WCHAR *name, const struct wine_package_data *data )
{
    WCHAR expected[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    const WCHAR *architecture;

    switch (data->architecture)
    {
    case PROCESSOR_ARCHITECTURE_INTEL: architecture = L"x86"; break;
    case PROCESSOR_ARCHITECTURE_AMD64: architecture = L"x64"; break;
    case PROCESSOR_ARCHITECTURE_ARM: architecture = L"arm"; break;
    case PROCESSOR_ARCHITECTURE_ARM64: architecture = L"arm64"; break;
    case PROCESSOR_ARCHITECTURE_NEUTRAL: architecture = L"neutral"; break;
    default: return FALSE;
    }
    if (swprintf( expected, ARRAY_SIZE(expected), L"%s_%u.%u.%u.%u_%s_%s_%s",
                  wine_package_string( data, data->name ), (UINT)(data->version >> 48),
                  (UINT)((data->version >> 32) & 0xffff), (UINT)((data->version >> 16) & 0xffff),
                  (UINT)(data->version & 0xffff), architecture,
                  wine_package_string( data, data->resource_id ),
                  wine_package_string( data, data->publisher_id ) ) < 0) return FALSE;
    return !wcsicmp( name, expected );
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

static HRESULT package_directory_id( HANDLE directory, FILE_OBJECTID_BUFFER *id )
{
    DWORD size = 0;

    memset( id, 0, sizeof(*id) );
    if (!DeviceIoControl( directory, FSCTL_GET_OBJECT_ID, NULL, 0, id, sizeof(*id), &size, NULL ))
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

/* The deployment mutex serializes cooperating current-user catalog writers.
 * Keep every compared directory open through the catalog/ACL change. This is
 * live-object identity only; it does not establish historical path identity or
 * exclude external catalog and namespace changes. */
static HRESULT find_package_survivor( HKEY key, const WCHAR *removed,
                                      const struct wine_package_data *target,
                                      const FILE_OBJECTID_BUFFER *target_id,
                                      struct package_directory **directories, BOOL *survivor )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    const struct wine_package_data *data;
    struct package_registry_value value;
    struct package_directory *directory;
    FILE_OBJECTID_BUFFER id;
    DWORD index = 0, length;
    LONG status;
    HRESULT hr;

    *survivor = FALSE;
    for (;;)
    {
        length = ARRAY_SIZE(name);
        status = RegEnumValueW( key, index++, name, &length, NULL, NULL, NULL, NULL );
        if (status == ERROR_NO_MORE_ITEMS) return S_OK;
        if (status) return HRESULT_FROM_WIN32( status );
        if (!wcsicmp( name, removed )) continue;
        if ((status = read_registry_value( key, name, &value ))) return HRESULT_FROM_WIN32( status );
        data = (const struct wine_package_data *)value.data;
        if (!value.present || value.type != REG_BINARY || !wine_package_validate( data, value.size ) ||
            !package_value_identity( name, data )) hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        else if (wcsicmp( wine_package_string( target, target->name ), wine_package_string( data, data->name ) ) ||
                 wcsicmp( wine_package_string( target, target->publisher_id ),
                           wine_package_string( data, data->publisher_id ) )) hr = S_OK;
        else if (!(directory = calloc( 1, sizeof(*directory) ))) hr = E_OUTOFMEMORY;
        else
        {
            if (SUCCEEDED(hr = open_package_directory( wine_package_string( data, data->path ), &directory->handle )))
            {
                directory->next = *directories;
                *directories = directory;
                if (SUCCEEDED(hr = package_directory_id( directory->handle, &id )) &&
                    !memcmp( id.ObjectId, target_id->ObjectId, sizeof(id.ObjectId) )) *survivor = TRUE;
            }
            else free( directory );
        }
        release_registry_value( &value );
        /* Do not stop at the first survivor: another relevant record may be
         * corrupt or unresolvable and must fail before any mutation. */
        if (FAILED(hr)) return hr;
    }
}

static HRESULT reopen_package_directory( HANDLE directory, HANDLE *writable )
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"");
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    *writable = NULL;
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, directory, NULL );
    status = NtOpenFile( writable, READ_CONTROL | WRITE_DAC, &attr, &io,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         FILE_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

static HRESULT remove_package( HKEY user, const WCHAR *name )
{
    struct package_registry_value before = {0};
    struct package_dacl_change dacl = {0};
    const struct wine_package_data *data;
    struct package_directory *directories = NULL;
    FILE_OBJECTID_BUFFER id, writable_id;
    HANDLE directory = NULL, writable = NULL;
    BOOL survivor;
    LONG rollback_status, status;
    HKEY key;
    HRESULT hr;

    status = RegOpenKeyExW( user, WINE_PACKAGE_REGISTRY_KEY, 0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE, &key );
    if (status == ERROR_FILE_NOT_FOUND) return HRESULT_FROM_WIN32( ERROR_INSTALL_PACKAGE_NOT_FOUND );
    if (status) return HRESULT_FROM_WIN32( status );
    if (!(status = read_registry_value( key, name, &before )) && !before.present)
        status = ERROR_INSTALL_PACKAGE_NOT_FOUND;
    if (!status && (before.type != REG_BINARY ||
        !wine_package_validate( data = (const struct wine_package_data *)before.data, before.size ) ||
        !package_value_identity( name, data )))
        status = ERROR_INVALID_DATA;
    if (status)
    {
        hr = HRESULT_FROM_WIN32( status );
        goto done;
    }
    if (FAILED(hr = open_package_directory( wine_package_string( data, data->path ), &directory ))) goto done;
    if (FAILED(hr = prepare_package_dacl( data, FALSE, directory, &dacl ))) goto done;
    if (FAILED(hr = package_directory_id( directory, &id ))) goto done;
    if (FAILED(hr = find_package_survivor( key, name, data, &id, &directories, &survivor ))) goto done;
    if (!survivor && dacl.changed)
    {
        if (FAILED(hr = reopen_package_directory( directory, &writable ))) goto done;
        if (FAILED(hr = package_directory_id( writable, &writable_id ))) goto done;
        if (memcmp( id.ObjectId, writable_id.ObjectId, sizeof(id.ObjectId) ))
        {
            hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
            goto done;
        }
    }
    if ((status = RegDeleteValueW( key, name )))
    {
        hr = HRESULT_FROM_WIN32( status );
        goto done;
    }
    if (!survivor && FAILED(hr = apply_package_dacl( &dacl, writable )))
    {
        rollback_status = rollback_registry_value( key, name, &before, FALSE, 0, NULL, 0 );
        if (rollback_status)
            WARN( "Failed to restore package catalog value %s, error %lu.\n",
                  debugstr_w(name), rollback_status );
    }
done:
    if (writable) CloseHandle( writable );
    if (directory) CloseHandle( directory );
    release_package_directories( directories );
    RegCloseKey( key );
    release_registry_value( &before );
    release_dacl_change( &dacl );
    return hr;
}

static void CALLBACK deployment_callback( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct deployment_operation *impl = context;
    struct wine_package_data *data = NULL;
    HANDLE deployment_mutex = NULL;
    WCHAR *name = NULL;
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
            if (SUCCEEDED(hr = acquire_package_deployment_mutex( &deployment_mutex )))
            {
                if (impl->remove) hr = remove_package( impl->user, impl->path );
                else hr = register_package( impl->user, name, data );
                if (!ReleaseMutex( deployment_mutex ))
                    WARN( "Failed to release package deployment mutex, error %lu.\n", GetLastError() );
                CloseHandle( deployment_mutex );
                deployment_mutex = NULL;
            }
        }
        impl->error = hr;
        InterlockedExchange( &impl->result->error, FAILED(extended_error) ? extended_error : hr );
        impl->status = FAILED(hr) ? Error : Completed;
    }
    completed = impl->status == Completed;
    LeaveCriticalSection( &impl->cs );
    if (deployment_mutex) CloseHandle( deployment_mutex );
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
