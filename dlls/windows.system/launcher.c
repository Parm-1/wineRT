/*
 * Windows.System.Launcher implementation
 *
 * Copyright 2026 w4am contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#define COBJMACROS

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "windef.h"
#include "winbase.h"
#include "shellapi.h"
#include "winstring.h"
#include "initguid.h"
#include "activation.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage
#include "windows.foundation.h"
#define WIDL_using_Windows_System
#include "windows.system.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(launcher);

struct completed_boolean
{
    IAsyncOperation_boolean IAsyncOperation_boolean_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    BOOL handler_assigned;
    BOOL closed;
    BOOLEAN result;
};

static struct completed_boolean *impl_from_async_operation(IAsyncOperation_boolean *iface)
{
    return CONTAINING_RECORD(iface, struct completed_boolean, IAsyncOperation_boolean_iface);
}

static struct completed_boolean *impl_from_async_info(IAsyncInfo *iface)
{
    return CONTAINING_RECORD(iface, struct completed_boolean, IAsyncInfo_iface);
}

static ULONG completed_boolean_addref(struct completed_boolean *impl)
{
    return InterlockedIncrement(&impl->ref);
}

static ULONG completed_boolean_release(struct completed_boolean *impl)
{
    ULONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection(&impl->cs);
        free(impl);
    }
    return ref;
}

static HRESULT completed_boolean_query_interface(struct completed_boolean *impl, REFIID iid,
        void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject)
            || IsEqualGUID(iid, &IID_IAsyncOperation_boolean))
        *out = &impl->IAsyncOperation_boolean_iface;
    else if (IsEqualGUID(iid, &IID_IAsyncInfo))
        *out = &impl->IAsyncInfo_iface;
    else
        return E_NOINTERFACE;
    completed_boolean_addref(impl);
    return S_OK;
}

static HRESULT completed_boolean_get_iids(ULONG *count, IID **iids)
{
    IID *copy;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(copy = CoTaskMemAlloc(2 * sizeof(*copy)))) return E_OUTOFMEMORY;
    copy[0] = IID_IAsyncOperation_boolean;
    copy[1] = IID_IAsyncInfo;
    *count = 2;
    *iids = copy;
    return S_OK;
}

static HRESULT completed_boolean_get_runtime_class_name(HSTRING *name)
{
    static const WCHAR class_name[] = L"Windows.Foundation.IAsyncOperation`1<Boolean>";

    if (!name) return E_POINTER;
    *name = NULL;
    return WindowsCreateString(class_name, ARRAY_SIZE(class_name) - 1, name);
}

static HRESULT completed_boolean_get_trust_level(TrustLevel *level)
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI async_operation_QueryInterface(IAsyncOperation_boolean *iface, REFIID iid,
        void **out)
{
    return completed_boolean_query_interface(impl_from_async_operation(iface), iid, out);
}

static ULONG WINAPI async_operation_AddRef(IAsyncOperation_boolean *iface)
{
    return completed_boolean_addref(impl_from_async_operation(iface));
}

static ULONG WINAPI async_operation_Release(IAsyncOperation_boolean *iface)
{
    return completed_boolean_release(impl_from_async_operation(iface));
}

static HRESULT WINAPI async_operation_GetIids(IAsyncOperation_boolean *iface, ULONG *count,
        IID **iids)
{
    return completed_boolean_get_iids(count, iids);
}

static HRESULT WINAPI async_operation_GetRuntimeClassName(IAsyncOperation_boolean *iface,
        HSTRING *name)
{
    return completed_boolean_get_runtime_class_name(name);
}

static HRESULT WINAPI async_operation_GetTrustLevel(IAsyncOperation_boolean *iface,
        TrustLevel *level)
{
    return completed_boolean_get_trust_level(level);
}

static HRESULT WINAPI async_operation_put_Completed(IAsyncOperation_boolean *iface,
        IAsyncOperationCompletedHandler_boolean *handler)
{
    struct completed_boolean *impl = impl_from_async_operation(iface);
    HRESULT hr = S_OK;

    EnterCriticalSection(&impl->cs);
    if (impl->closed)
        hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->handler_assigned)
        hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    else
    {
        impl->handler_assigned = TRUE;
        if (handler) IAsyncOperationCompletedHandler_boolean_AddRef(handler);
        completed_boolean_addref(impl);
    }
    LeaveCriticalSection(&impl->cs);

    if (SUCCEEDED(hr))
    {
        if (handler)
        {
            IAsyncOperationCompletedHandler_boolean_Invoke(handler, iface, Completed);
            IAsyncOperationCompletedHandler_boolean_Release(handler);
        }
        completed_boolean_release(impl);
    }
    return hr;
}

static HRESULT WINAPI async_operation_get_Completed(IAsyncOperation_boolean *iface,
        IAsyncOperationCompletedHandler_boolean **handler)
{
    struct completed_boolean *impl = impl_from_async_operation(iface);
    HRESULT hr = S_OK;

    if (!handler) return E_POINTER;
    *handler = NULL;
    EnterCriticalSection(&impl->cs);
    if (impl->closed)
        hr = E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection(&impl->cs);
    return hr;
}

static HRESULT WINAPI async_operation_GetResults(IAsyncOperation_boolean *iface, BOOLEAN *result)
{
    struct completed_boolean *impl = impl_from_async_operation(iface);
    HRESULT hr = S_OK;

    if (!result) return E_POINTER;
    EnterCriticalSection(&impl->cs);
    if (impl->closed)
        hr = E_ILLEGAL_METHOD_CALL;
    else
        *result = impl->result;
    LeaveCriticalSection(&impl->cs);
    return hr;
}

static const IAsyncOperation_booleanVtbl async_operation_vtbl =
{
    async_operation_QueryInterface,
    async_operation_AddRef,
    async_operation_Release,
    async_operation_GetIids,
    async_operation_GetRuntimeClassName,
    async_operation_GetTrustLevel,
    async_operation_put_Completed,
    async_operation_get_Completed,
    async_operation_GetResults,
};

static HRESULT WINAPI async_info_QueryInterface(IAsyncInfo *iface, REFIID iid, void **out)
{
    return completed_boolean_query_interface(impl_from_async_info(iface), iid, out);
}

static ULONG WINAPI async_info_AddRef(IAsyncInfo *iface)
{
    return completed_boolean_addref(impl_from_async_info(iface));
}

static ULONG WINAPI async_info_Release(IAsyncInfo *iface)
{
    return completed_boolean_release(impl_from_async_info(iface));
}

static HRESULT WINAPI async_info_GetIids(IAsyncInfo *iface, ULONG *count, IID **iids)
{
    return completed_boolean_get_iids(count, iids);
}

static HRESULT WINAPI async_info_GetRuntimeClassName(IAsyncInfo *iface, HSTRING *name)
{
    return completed_boolean_get_runtime_class_name(name);
}

static HRESULT WINAPI async_info_GetTrustLevel(IAsyncInfo *iface, TrustLevel *level)
{
    return completed_boolean_get_trust_level(level);
}

static HRESULT WINAPI async_info_get_Id(IAsyncInfo *iface, UINT32 *id)
{
    struct completed_boolean *impl = impl_from_async_info(iface);
    HRESULT hr = S_OK;

    if (!id) return E_POINTER;
    EnterCriticalSection(&impl->cs);
    if (impl->closed)
        hr = E_ILLEGAL_METHOD_CALL;
    else
        *id = 1;
    LeaveCriticalSection(&impl->cs);
    return hr;
}

static HRESULT WINAPI async_info_get_Status(IAsyncInfo *iface, AsyncStatus *status)
{
    struct completed_boolean *impl = impl_from_async_info(iface);
    HRESULT hr = S_OK;

    if (!status) return E_POINTER;
    EnterCriticalSection(&impl->cs);
    if (impl->closed)
        hr = E_ILLEGAL_METHOD_CALL;
    else
        *status = Completed;
    LeaveCriticalSection(&impl->cs);
    return hr;
}

static HRESULT WINAPI async_info_get_ErrorCode(IAsyncInfo *iface, HRESULT *error)
{
    struct completed_boolean *impl = impl_from_async_info(iface);
    HRESULT hr = S_OK;

    if (!error) return E_POINTER;
    EnterCriticalSection(&impl->cs);
    if (impl->closed)
        *error = hr = E_ILLEGAL_METHOD_CALL;
    else
        *error = S_OK;
    LeaveCriticalSection(&impl->cs);
    return hr;
}

static HRESULT WINAPI async_info_Cancel(IAsyncInfo *iface)
{
    struct completed_boolean *impl = impl_from_async_info(iface);
    HRESULT hr = S_OK;

    EnterCriticalSection(&impl->cs);
    if (impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection(&impl->cs);
    return hr;
}

static HRESULT WINAPI async_info_Close(IAsyncInfo *iface)
{
    struct completed_boolean *impl = impl_from_async_info(iface);

    EnterCriticalSection(&impl->cs);
    impl->closed = TRUE;
    LeaveCriticalSection(&impl->cs);
    return S_OK;
}

static const IAsyncInfoVtbl async_info_vtbl =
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

static HRESULT completed_boolean_create(BOOLEAN result, IAsyncOperation_boolean **out)
{
    struct completed_boolean *impl;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IAsyncOperation_boolean_iface.lpVtbl = &async_operation_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &async_info_vtbl;
    impl->ref = 1;
    impl->result = result;
    InitializeCriticalSectionEx(&impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": completed_boolean.cs");
    *out = &impl->IAsyncOperation_boolean_iface;
    return S_OK;
}

static void completed_boolean_set_result(IAsyncOperation_boolean *operation, BOOLEAN result)
{
    struct completed_boolean *impl = impl_from_async_operation(operation);

    EnterCriticalSection(&impl->cs);
    impl->result = result;
    LeaveCriticalSection(&impl->cs);
}

struct launcher_statics
{
    IActivationFactory IActivationFactory_iface;
    ILauncherStatics ILauncherStatics_iface;
};

static struct launcher_statics launcher_statics;

static HRESULT launcher_query_interface(REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &launcher_statics.IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_ILauncherStatics))
        *out = &launcher_statics.ILauncherStatics_iface;
    else
        return E_NOINTERFACE;
    IInspectable_AddRef(*out);
    return S_OK;
}

static HRESULT launcher_get_iids(ULONG *count, IID **iids)
{
    static const IID supported[] = {IID_IActivationFactory, IID_ILauncherStatics};

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc(sizeof(supported)))) return E_OUTOFMEMORY;
    memcpy(*iids, supported, sizeof(supported));
    *count = ARRAY_SIZE(supported);
    return S_OK;
}

static HRESULT launcher_get_runtime_class_name(HSTRING *name)
{
    if (!name) return E_POINTER;
    *name = NULL;
    return WindowsCreateString(RuntimeClass_Windows_System_Launcher,
            ARRAY_SIZE(RuntimeClass_Windows_System_Launcher) - 1, name);
}

static HRESULT launcher_get_trust_level(TrustLevel *level)
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    return launcher_query_interface(iid, out);
}

static ULONG WINAPI factory_AddRef(IActivationFactory *iface)
{
    return 2;
}

static ULONG WINAPI factory_Release(IActivationFactory *iface)
{
    return 1;
}

static HRESULT WINAPI factory_GetIids(IActivationFactory *iface, ULONG *count, IID **iids)
{
    return launcher_get_iids(count, iids);
}

static HRESULT WINAPI factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *name)
{
    return launcher_get_runtime_class_name(name);
}

static HRESULT WINAPI factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *level)
{
    return launcher_get_trust_level(level);
}

static HRESULT WINAPI factory_ActivateInstance(IActivationFactory *iface, IInspectable **instance)
{
    if (!instance) return E_POINTER;
    *instance = NULL;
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

static HRESULT WINAPI statics_QueryInterface(ILauncherStatics *iface, REFIID iid, void **out)
{
    return launcher_query_interface(iid, out);
}

static ULONG WINAPI statics_AddRef(ILauncherStatics *iface)
{
    return 2;
}

static ULONG WINAPI statics_Release(ILauncherStatics *iface)
{
    return 1;
}

static HRESULT WINAPI statics_GetIids(ILauncherStatics *iface, ULONG *count, IID **iids)
{
    return launcher_get_iids(count, iids);
}

static HRESULT WINAPI statics_GetRuntimeClassName(ILauncherStatics *iface, HSTRING *name)
{
    return launcher_get_runtime_class_name(name);
}

static HRESULT WINAPI statics_GetTrustLevel(ILauncherStatics *iface, TrustLevel *level)
{
    return launcher_get_trust_level(level);
}

static HRESULT unsupported_operation(IAsyncOperation_boolean **operation)
{
    if (!operation) return E_POINTER;
    *operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_LaunchFileAsync(ILauncherStatics *iface, IStorageFile *file,
        IAsyncOperation_boolean **operation)
{
    return unsupported_operation(operation);
}

static HRESULT WINAPI statics_LaunchFileWithOptionsAsync(ILauncherStatics *iface,
        IStorageFile *file, ILauncherOptions *options, IAsyncOperation_boolean **operation)
{
    return unsupported_operation(operation);
}

static HRESULT WINAPI statics_LaunchUriAsync(ILauncherStatics *iface, IUriRuntimeClass *uri,
        IAsyncOperation_boolean **operation)
{
    SHELLEXECUTEINFOW execute = {sizeof(execute)};
    const WCHAR *absolute;
    HSTRING value = NULL;
    UINT32 length;
    HRESULT hr;
    BOOL launched;

    TRACE("iface %p, uri %p, operation %p.\n", iface, uri, operation);
    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!uri) return E_POINTER;
    if (FAILED(hr = IUriRuntimeClass_get_AbsoluteUri(uri, &value))) return hr;
    absolute = WindowsGetStringRawBuffer(value, &length);
    if (wcsnlen(absolute, length) != length)
        hr = E_INVALIDARG;
    else if (SUCCEEDED(hr = completed_boolean_create(FALSE, operation)))
    {
        execute.fMask = SEE_MASK_FLAG_NO_UI;
        execute.lpVerb = L"open";
        execute.lpFile = absolute;
        execute.nShow = SW_SHOWNORMAL;
        launched = ShellExecuteExW(&execute);
        completed_boolean_set_result(*operation, launched);
    }
    WindowsDeleteString(value);
    return hr;
}

static HRESULT WINAPI statics_LaunchUriWithOptionsAsync(ILauncherStatics *iface,
        IUriRuntimeClass *uri, ILauncherOptions *options, IAsyncOperation_boolean **operation)
{
    return unsupported_operation(operation);
}

static const ILauncherStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_LaunchFileAsync,
    statics_LaunchFileWithOptionsAsync,
    statics_LaunchUriAsync,
    statics_LaunchUriWithOptionsAsync,
};

static struct launcher_statics launcher_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory(HSTRING class_id, IActivationFactory **factory)
{
    const WCHAR *name;
    UINT32 length;

    if (!factory) return E_POINTER;
    *factory = NULL;
    name = WindowsGetStringRawBuffer(class_id, &length);
    if (length != ARRAY_SIZE(RuntimeClass_Windows_System_Launcher) - 1
            || wmemcmp(name, RuntimeClass_Windows_System_Launcher, length))
        return CLASS_E_CLASSNOTAVAILABLE;
    *factory = &launcher_statics.IActivationFactory_iface;
    IActivationFactory_AddRef(*factory);
    return S_OK;
}
