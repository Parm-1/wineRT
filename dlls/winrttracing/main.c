/*
 * Windows.Foundation.Diagnostics implementation
 *
 * Copyright 2026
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

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#include "initguid.h"

#include "windef.h"
#include "winbase.h"

#define COBJMACROS
#include "objbase.h"
#include "winstring.h"
#include "activation.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation_Diagnostics
#include "windows.foundation.diagnostics.h"

#include "wine/debug.h"
#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(winrttracing);

LONG winrttracing_object_count;

struct logging_channel_options
{
    ILoggingChannelOptions ILoggingChannelOptions_iface;
    LONG ref;
    GUID group;
    SRWLOCK lock;
};

struct logging_channel_options_factory
{
    IActivationFactory IActivationFactory_iface;
    ILoggingChannelOptionsFactory ILoggingChannelOptionsFactory_iface;
    LONG ref;
};

static const GUID null_group;

static inline struct logging_channel_options *impl_from_ILoggingChannelOptions(
        ILoggingChannelOptions *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel_options, ILoggingChannelOptions_iface);
}

static inline struct logging_channel_options_factory *factory_from_IActivationFactory(
        IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel_options_factory,
            IActivationFactory_iface);
}

static inline struct logging_channel_options_factory *factory_from_ILoggingChannelOptionsFactory(
        ILoggingChannelOptionsFactory *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel_options_factory,
            ILoggingChannelOptionsFactory_iface);
}

static HRESULT options_query_interface(struct logging_channel_options *impl, REFIID iid,
        void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_ILoggingChannelOptions))
        *out = &impl->ILoggingChannelOptions_iface;
    else
        return E_NOINTERFACE;
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static HRESULT WINAPI options_QueryInterface(ILoggingChannelOptions *iface, REFIID iid,
        void **out)
{
    return options_query_interface(impl_from_ILoggingChannelOptions(iface), iid, out);
}

static ULONG WINAPI options_AddRef(ILoggingChannelOptions *iface)
{
    return InterlockedIncrement(&impl_from_ILoggingChannelOptions(iface)->ref);
}

static ULONG WINAPI options_Release(ILoggingChannelOptions *iface)
{
    struct logging_channel_options *impl = impl_from_ILoggingChannelOptions(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        free(impl);
        InterlockedDecrement(&winrttracing_object_count);
    }
    return ref;
}

static HRESULT WINAPI options_GetIids(ILoggingChannelOptions *iface, ULONG *count, IID **iids)
{
    IID *values;

    *count = 0;
    *iids = NULL;
    if (!(values = CoTaskMemAlloc(sizeof(*values)))) return E_OUTOFMEMORY;
    values[0] = IID_ILoggingChannelOptions;
    *iids = values;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI options_GetRuntimeClassName(ILoggingChannelOptions *iface,
        HSTRING *class_name)
{
    *class_name = NULL;
    return WindowsCreateString(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannelOptions,
            wcslen(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannelOptions), class_name);
}

static HRESULT WINAPI options_GetTrustLevel(ILoggingChannelOptions *iface, TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI options_get_Group(ILoggingChannelOptions *iface, GUID *value)
{
    struct logging_channel_options *impl = impl_from_ILoggingChannelOptions(iface);

    AcquireSRWLockShared(&impl->lock);
    *value = impl->group;
    ReleaseSRWLockShared(&impl->lock);
    return S_OK;
}

static HRESULT WINAPI options_put_Group(ILoggingChannelOptions *iface, GUID value)
{
    struct logging_channel_options *impl = impl_from_ILoggingChannelOptions(iface);

    AcquireSRWLockExclusive(&impl->lock);
    impl->group = value;
    ReleaseSRWLockExclusive(&impl->lock);
    return S_OK;
}

static const struct ILoggingChannelOptionsVtbl options_vtbl =
{
    options_QueryInterface,
    options_AddRef,
    options_Release,
    options_GetIids,
    options_GetRuntimeClassName,
    options_GetTrustLevel,
    options_get_Group,
    options_put_Group,
};

static HRESULT options_create(GUID group, ILoggingChannelOptions **out)
{
    struct logging_channel_options *impl;

    *out = NULL;
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->ILoggingChannelOptions_iface.lpVtbl = &options_vtbl;
    impl->ref = 1;
    impl->group = group;
    InitializeSRWLock(&impl->lock);
    InterlockedIncrement(&winrttracing_object_count);
    *out = &impl->ILoggingChannelOptions_iface;
    return S_OK;
}

static HRESULT options_factory_query_interface(struct logging_channel_options_factory *impl,
        REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_ILoggingChannelOptionsFactory))
        *out = &impl->ILoggingChannelOptionsFactory_iface;
    else
        return E_NOINTERFACE;
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static HRESULT WINAPI options_factory_QueryInterface(IActivationFactory *iface, REFIID iid,
        void **out)
{
    return options_factory_query_interface(factory_from_IActivationFactory(iface), iid, out);
}

static ULONG WINAPI options_factory_AddRef(IActivationFactory *iface)
{
    return InterlockedIncrement(&factory_from_IActivationFactory(iface)->ref);
}

static ULONG WINAPI options_factory_Release(IActivationFactory *iface)
{
    return InterlockedDecrement(&factory_from_IActivationFactory(iface)->ref);
}

static HRESULT WINAPI options_factory_GetIids(IActivationFactory *iface, ULONG *count, IID **iids)
{
    IID *values;

    *count = 0;
    *iids = NULL;
    if (!(values = CoTaskMemAlloc(2 * sizeof(*values)))) return E_OUTOFMEMORY;
    values[0] = IID_IActivationFactory;
    values[1] = IID_ILoggingChannelOptionsFactory;
    *iids = values;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI options_factory_GetRuntimeClassName(IActivationFactory *iface,
        HSTRING *class_name)
{
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI options_factory_GetTrustLevel(IActivationFactory *iface,
        TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI options_factory_ActivateInstance(IActivationFactory *iface,
        IInspectable **instance)
{
    ILoggingChannelOptions *options;
    HRESULT hr;

    *instance = NULL;
    if (SUCCEEDED(hr = options_create(null_group, &options))) *instance = (IInspectable *)options;
    return hr;
}

static const struct IActivationFactoryVtbl options_factory_vtbl =
{
    options_factory_QueryInterface,
    options_factory_AddRef,
    options_factory_Release,
    options_factory_GetIids,
    options_factory_GetRuntimeClassName,
    options_factory_GetTrustLevel,
    options_factory_ActivateInstance,
};

static HRESULT WINAPI options_factory_interface_QueryInterface(
        ILoggingChannelOptionsFactory *iface, REFIID iid, void **out)
{
    return options_factory_query_interface(
            factory_from_ILoggingChannelOptionsFactory(iface), iid, out);
}

static ULONG WINAPI options_factory_interface_AddRef(ILoggingChannelOptionsFactory *iface)
{
    return InterlockedIncrement(&factory_from_ILoggingChannelOptionsFactory(iface)->ref);
}

static ULONG WINAPI options_factory_interface_Release(ILoggingChannelOptionsFactory *iface)
{
    return InterlockedDecrement(&factory_from_ILoggingChannelOptionsFactory(iface)->ref);
}

static HRESULT WINAPI options_factory_interface_GetIids(ILoggingChannelOptionsFactory *iface,
        ULONG *count, IID **iids)
{
    return IActivationFactory_GetIids(&factory_from_ILoggingChannelOptionsFactory(iface)->
            IActivationFactory_iface, count, iids);
}

static HRESULT WINAPI options_factory_interface_GetRuntimeClassName(
        ILoggingChannelOptionsFactory *iface, HSTRING *class_name)
{
    return IActivationFactory_GetRuntimeClassName(&factory_from_ILoggingChannelOptionsFactory(iface)->
            IActivationFactory_iface, class_name);
}

static HRESULT WINAPI options_factory_interface_GetTrustLevel(ILoggingChannelOptionsFactory *iface,
        TrustLevel *trust_level)
{
    return IActivationFactory_GetTrustLevel(&factory_from_ILoggingChannelOptionsFactory(iface)->
            IActivationFactory_iface, trust_level);
}

static HRESULT WINAPI options_factory_interface_Create(ILoggingChannelOptionsFactory *iface,
        GUID group, ILoggingChannelOptions **result)
{
    return options_create(group, result);
}

static const struct ILoggingChannelOptionsFactoryVtbl options_factory_interface_vtbl =
{
    options_factory_interface_QueryInterface,
    options_factory_interface_AddRef,
    options_factory_interface_Release,
    options_factory_interface_GetIids,
    options_factory_interface_GetRuntimeClassName,
    options_factory_interface_GetTrustLevel,
    options_factory_interface_Create,
};

static struct logging_channel_options_factory options_factory =
{
    {&options_factory_vtbl},
    {&options_factory_interface_vtbl},
    1,
};

HRESULT WINAPI DllCanUnloadNow(void)
{
    return !InterlockedCompareExchange(&winrttracing_object_count, 0, 0) &&
            InterlockedCompareExchange(&options_factory.ref, 0, 0) == 1 &&
            logging_channel_factory_can_unload() && logging_session_factory_can_unload() ? S_OK : S_FALSE;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    TRACE("clsid %s, iid %s, out %p.\n", debugstr_guid(clsid), debugstr_guid(iid), out);
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **out)
{
    const WCHAR *name = WindowsGetStringRawBuffer(classid, NULL);

    TRACE("class %s, out %p.\n", debugstr_hstring(classid), out);

    *out = NULL;
    if (!wcscmp(name, RuntimeClass_Windows_Foundation_Diagnostics_LoggingSession))
        return IActivationFactory_QueryInterface(logging_session_factory,
                &IID_IActivationFactory, (void **)out);
    if (!wcscmp(name, RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannel))
        return IActivationFactory_QueryInterface(logging_channel_factory,
                &IID_IActivationFactory, (void **)out);
    if (!wcscmp(name, RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannelOptions))
        return IActivationFactory_QueryInterface(&options_factory.IActivationFactory_iface,
                &IID_IActivationFactory, (void **)out);
    return CLASS_E_CLASSNOTAVAILABLE;
}
