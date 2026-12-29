/*
 * Windows.System.Power implementation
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

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "winstring.h"
#include "initguid.h"
#include "activation.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_System_Power
#include "windows.system.power.h"

#include "wine/debug.h"
#include "wine/winrt_event.h"

WINE_DEFAULT_DEBUG_CHANNEL(power);

struct power_manager_statics
{
    IActivationFactory IActivationFactory_iface;
    IPowerManagerStatics IPowerManagerStatics_iface;
};

static struct power_manager_statics power_manager_statics;

static HRESULT WINAPI factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &power_manager_statics.IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_IPowerManagerStatics))
        *out = &power_manager_statics.IPowerManagerStatics_iface;
    else
        return E_NOINTERFACE;

    IInspectable_AddRef(*out);
    return S_OK;
}

static ULONG WINAPI factory_AddRef(IActivationFactory *iface)
{
    return 2;
}

static ULONG WINAPI factory_Release(IActivationFactory *iface)
{
    return 1;
}

static HRESULT get_iids(ULONG *iid_count, IID **iids, REFIID iid)
{
    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    *iids = CoTaskMemAlloc(sizeof(**iids));
    if (!*iids) return E_OUTOFMEMORY;
    **iids = *iid;
    *iid_count = 1;
    return S_OK;
}

static HRESULT get_runtime_class_name(HSTRING *class_name)
{
    static const WCHAR name[] = L"Windows.System.Power.PowerManager";

    if (!class_name) return E_POINTER;
    return WindowsCreateString(name, ARRAY_SIZE(name) - 1, class_name);
}

static HRESULT get_trust_level(TrustLevel *trust_level)
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_GetIids(IActivationFactory *iface, ULONG *iid_count, IID **iids)
{
    return get_iids(iid_count, iids, &IID_IActivationFactory);
}

static HRESULT WINAPI factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *class_name)
{
    return get_runtime_class_name(class_name);
}

static HRESULT WINAPI factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *trust_level)
{
    return get_trust_level(trust_level);
}

static HRESULT WINAPI factory_ActivateInstance(IActivationFactory *iface, IInspectable **instance)
{
    if (!instance) return E_POINTER;
    *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

static HRESULT WINAPI statics_QueryInterface(IPowerManagerStatics *iface, REFIID iid, void **out)
{
    return factory_QueryInterface(&power_manager_statics.IActivationFactory_iface, iid, out);
}

static ULONG WINAPI statics_AddRef(IPowerManagerStatics *iface)
{
    return 2;
}

static ULONG WINAPI statics_Release(IPowerManagerStatics *iface)
{
    return 1;
}

static HRESULT WINAPI statics_GetIids(IPowerManagerStatics *iface, ULONG *iid_count, IID **iids)
{
    return get_iids(iid_count, iids, &IID_IPowerManagerStatics);
}

static HRESULT WINAPI statics_GetRuntimeClassName(IPowerManagerStatics *iface, HSTRING *class_name)
{
    return get_runtime_class_name(class_name);
}

static HRESULT WINAPI statics_GetTrustLevel(IPowerManagerStatics *iface, TrustLevel *trust_level)
{
    return get_trust_level(trust_level);
}

static HRESULT get_status(SYSTEM_POWER_STATUS *status)
{
    if (GetSystemPowerStatus(status)) return S_OK;
    return HRESULT_FROM_WIN32(GetLastError());
}

static BOOL has_battery(const SYSTEM_POWER_STATUS *status)
{
    return !(status->BatteryFlag & 128);
}

static HRESULT WINAPI statics_get_EnergySaverStatus(IPowerManagerStatics *iface, EnergySaverStatus *value)
{
    SYSTEM_POWER_STATUS status;
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = get_status(&status))) return hr;
    *value = !has_battery(&status) ? EnergySaverStatus_Disabled
            : status.SystemStatusFlag ? EnergySaverStatus_On : EnergySaverStatus_Off;
    return S_OK;
}

static HRESULT WINAPI statics_get_BatteryStatus(IPowerManagerStatics *iface, BatteryStatus *value)
{
    SYSTEM_POWER_STATUS status;
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = get_status(&status))) return hr;
    if (!has_battery(&status)) *value = BatteryStatus_NotPresent;
    else if (status.ACLineStatus == 0) *value = BatteryStatus_Discharging;
    else if (status.BatteryFlag & 8) *value = BatteryStatus_Charging;
    else *value = BatteryStatus_Idle;
    return S_OK;
}

static HRESULT WINAPI statics_get_PowerSupplyStatus(IPowerManagerStatics *iface, PowerSupplyStatus *value)
{
    SYSTEM_POWER_STATUS status;
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = get_status(&status))) return hr;
    *value = status.ACLineStatus == 1 ? PowerSupplyStatus_Adequate
            : status.ACLineStatus == 0 ? PowerSupplyStatus_NotPresent : PowerSupplyStatus_Inadequate;
    return S_OK;
}

static HRESULT WINAPI statics_get_RemainingChargePercent(IPowerManagerStatics *iface, INT32 *value)
{
    SYSTEM_POWER_STATUS status;
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = get_status(&status))) return hr;
    *value = has_battery(&status) && status.BatteryLifePercent <= 100
            ? status.BatteryLifePercent : 100;
    return S_OK;
}

static HRESULT WINAPI statics_get_RemainingDischargeTime(IPowerManagerStatics *iface, TimeSpan *value)
{
    SYSTEM_POWER_STATUS status;
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = get_status(&status))) return hr;
    value->Duration = status.BatteryLifeTime == (DWORD)-1 ? 0x7fffffffffffffffLL
            : (INT64)status.BatteryLifeTime * 10000000;
    return S_OK;
}

/* Store subscriptions independently of the status getters. Host power
 * notification delivery is not implemented yet. */
static struct winrt_event_source events;

#define DEFINE_POWER_EVENT(name) \
    static struct list name##_handlers = LIST_INIT(name##_handlers); \
    static HRESULT WINAPI statics_add_##name(IPowerManagerStatics *iface, \
            IEventHandler_IInspectable *handler, EventRegistrationToken *token) \
    { \
        return winrt_event_add(&events, &name##_handlers, handler, token); \
    } \
    static HRESULT WINAPI statics_remove_##name(IPowerManagerStatics *iface, EventRegistrationToken token) \
    { \
        return winrt_event_remove(&events, &name##_handlers, token); \
    }

DEFINE_POWER_EVENT(EnergySaverStatusChanged)
DEFINE_POWER_EVENT(BatteryStatusChanged)
DEFINE_POWER_EVENT(PowerSupplyStatusChanged)
DEFINE_POWER_EVENT(RemainingChargePercentChanged)
DEFINE_POWER_EVENT(RemainingDischargeTimeChanged)

static const struct IPowerManagerStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_get_EnergySaverStatus,
    statics_add_EnergySaverStatusChanged,
    statics_remove_EnergySaverStatusChanged,
    statics_get_BatteryStatus,
    statics_add_BatteryStatusChanged,
    statics_remove_BatteryStatusChanged,
    statics_get_PowerSupplyStatus,
    statics_add_PowerSupplyStatusChanged,
    statics_remove_PowerSupplyStatusChanged,
    statics_get_RemainingChargePercent,
    statics_add_RemainingChargePercentChanged,
    statics_remove_RemainingChargePercentChanged,
    statics_get_RemainingDischargeTime,
    statics_add_RemainingDischargeTimeChanged,
    statics_remove_RemainingDischargeTimeChanged,
};

static struct power_manager_statics power_manager_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
};

HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    const WCHAR *buffer;

    if (!factory) return E_POINTER;
    *factory = NULL;
    if (!(buffer = WindowsGetStringRawBuffer(classid, NULL))) return CLASS_E_CLASSNOTAVAILABLE;
    if (wcscmp(buffer, RuntimeClass_Windows_System_Power_PowerManager)) return CLASS_E_CLASSNOTAVAILABLE;
    *factory = &power_manager_statics.IActivationFactory_iface;
    IActivationFactory_AddRef(*factory);
    return S_OK;
}
