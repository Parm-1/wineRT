/*
 * Windows.System tests
 *
 * Copyright 2026 w4am contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#define COBJMACROS

#include <windows.h>
#include <initguid.h>
#include <roapi.h>
#include <stdlib.h>
#include <winstring.h>

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage
#include "windows.foundation.h"
#define WIDL_using_Windows_System
#include "windows.system.h"
#define WIDL_using_Windows_System_Power
#include "windows.system.power.h"

#include "wine/test.h"

struct completion_handler
{
    IAsyncOperationCompletedHandler_boolean IAsyncOperationCompletedHandler_boolean_iface;
    LONG ref;
    LONG calls;
    AsyncStatus status;
    IAsyncOperation_boolean *operation;
};

static struct completion_handler *impl_from_handler(IAsyncOperationCompletedHandler_boolean *iface)
{
    return CONTAINING_RECORD(iface, struct completion_handler,
            IAsyncOperationCompletedHandler_boolean_iface);
}

static HRESULT WINAPI handler_QueryInterface(IAsyncOperationCompletedHandler_boolean *iface,
        REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown)
            && !IsEqualIID(iid, &IID_IAsyncOperationCompletedHandler_boolean))
        return E_NOINTERFACE;
    *out = iface;
    IAsyncOperationCompletedHandler_boolean_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI handler_AddRef(IAsyncOperationCompletedHandler_boolean *iface)
{
    return InterlockedIncrement(&impl_from_handler(iface)->ref);
}

static ULONG WINAPI handler_Release(IAsyncOperationCompletedHandler_boolean *iface)
{
    return InterlockedDecrement(&impl_from_handler(iface)->ref);
}

static HRESULT WINAPI handler_Invoke(IAsyncOperationCompletedHandler_boolean *iface,
        IAsyncOperation_boolean *operation, AsyncStatus status)
{
    struct completion_handler *impl = impl_from_handler(iface);

    InterlockedIncrement(&impl->calls);
    impl->status = status;
    impl->operation = operation;
    return S_OK;
}

static const IAsyncOperationCompletedHandler_booleanVtbl handler_vtbl =
{
    handler_QueryInterface,
    handler_AddRef,
    handler_Release,
    handler_Invoke,
};

static HRESULT get_launcher_interface(REFIID iid, void **out)
{
    HSTRING class_id = NULL;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = WindowsCreateString(RuntimeClass_Windows_System_Launcher,
            ARRAY_SIZE(RuntimeClass_Windows_System_Launcher) - 1, &class_id))) return hr;
    hr = RoGetActivationFactory(class_id, iid, out);
    WindowsDeleteString(class_id);
    return hr;
}

static HRESULT get_launcher(ILauncherStatics **launcher)
{
    return get_launcher_interface(&IID_ILauncherStatics, (void **)launcher);
}

static HRESULT create_uri(const WCHAR *string, IUriRuntimeClass **uri)
{
    IUriRuntimeClassFactory *factory = NULL;
    HSTRING class_id = NULL, value = NULL;
    HRESULT hr;

    *uri = NULL;
    if (FAILED(hr = WindowsCreateString(RuntimeClass_Windows_Foundation_Uri,
            ARRAY_SIZE(RuntimeClass_Windows_Foundation_Uri) - 1, &class_id))) return hr;
    hr = RoGetActivationFactory(class_id, &IID_IUriRuntimeClassFactory, (void **)&factory);
    WindowsDeleteString(class_id);
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = WindowsCreateString(string, wcslen(string), &value)))
        hr = IUriRuntimeClassFactory_CreateUri(factory, value, uri);
    WindowsDeleteString(value);
    IUriRuntimeClassFactory_Release(factory);
    return hr;
}

static void test_launcher_factory(void)
{
    IActivationFactory *factory = NULL;
    ILauncherStatics *launcher = NULL;
    IAgileObject *agile = NULL;
    HSTRING class_name = NULL;
    IInspectable *instance = (void *)0xdeadbeef;
    WCHAR embedded_name[ARRAY_SIZE(RuntimeClass_Windows_System_Launcher) + 1];
    HSTRING embedded_class = NULL;
    const WCHAR *actual_name;
    TrustLevel trust = FullTrust;
    ULONG count = 0;
    IID *iids = NULL;
    HRESULT hr;

    hr = get_launcher_interface(&IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "get_launcher_interface failed, hr %#lx.\n", hr);
    if (FAILED(hr)) return;

    hr = IActivationFactory_QueryInterface(factory, &IID_ILauncherStatics, (void **)&launcher);
    ok(hr == S_OK, "ILauncherStatics query failed, hr %#lx.\n", hr);
    hr = ILauncherStatics_QueryInterface(launcher, &IID_IAgileObject, (void **)&agile);
    ok(hr == E_NOINTERFACE && !agile, "Got agile %p, hr %#lx.\n", agile, hr);
    hr = ILauncherStatics_GetIids(launcher, &count, &iids);
    ok(hr == S_OK && count == 2 && iids
            && IsEqualGUID(&iids[0], &IID_IActivationFactory)
            && IsEqualGUID(&iids[1], &IID_ILauncherStatics),
            "Got count %lu, iids %p, hr %#lx.\n", count, iids, hr);
    CoTaskMemFree(iids);
    hr = ILauncherStatics_GetRuntimeClassName(launcher, &class_name);
    actual_name = WindowsGetStringRawBuffer(class_name, NULL);
    ok(hr == S_OK && actual_name
            && !wcscmp(actual_name, RuntimeClass_Windows_System_Launcher),
            "Got class %s, hr %#lx.\n", wine_dbgstr_w(actual_name), hr);
    WindowsDeleteString(class_name);
    hr = ILauncherStatics_GetTrustLevel(launcher, &trust);
    ok(hr == S_OK && trust == BaseTrust, "Got trust %u, hr %#lx.\n", trust, hr);
    hr = IActivationFactory_ActivateInstance(factory, &instance);
    ok(hr == E_NOTIMPL && !instance, "Got instance %p, hr %#lx.\n", instance, hr);

    memcpy(embedded_name, RuntimeClass_Windows_System_Launcher,
            sizeof(RuntimeClass_Windows_System_Launcher));
    embedded_name[ARRAY_SIZE(RuntimeClass_Windows_System_Launcher) - 1] = 0;
    embedded_name[ARRAY_SIZE(RuntimeClass_Windows_System_Launcher)] = 'x';
    hr = WindowsCreateString(embedded_name, ARRAY_SIZE(embedded_name), &embedded_class);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    instance = (void *)0xdeadbeef;
    hr = RoGetActivationFactory(embedded_class, &IID_IInspectable, (void **)&instance);
    ok(hr == REGDB_E_CLASSNOTREG && !instance, "Got instance %p, hr %#lx.\n", instance, hr);
    WindowsDeleteString(embedded_class);

    ILauncherStatics_Release(launcher);
    IActivationFactory_Release(factory);
}

static void test_unsupported_methods(void)
{
    ILauncherStatics *launcher = NULL;
    IAsyncOperation_boolean *operation;
    HRESULT hr;

    hr = get_launcher(&launcher);
    ok(hr == S_OK, "get_launcher failed, hr %#lx.\n", hr);
    if (FAILED(hr)) return;

    operation = (void *)0xdeadbeef;
    hr = ILauncherStatics_LaunchFileAsync(launcher, NULL, &operation);
    ok(hr == E_NOTIMPL && !operation, "Got operation %p, hr %#lx.\n", operation, hr);
    operation = (void *)0xdeadbeef;
    hr = ILauncherStatics_LaunchFileWithOptionsAsync(launcher, NULL, NULL, &operation);
    ok(hr == E_NOTIMPL && !operation, "Got operation %p, hr %#lx.\n", operation, hr);
    operation = (void *)0xdeadbeef;
    hr = ILauncherStatics_LaunchUriWithOptionsAsync(launcher, NULL, NULL, &operation);
    ok(hr == E_NOTIMPL && !operation, "Got operation %p, hr %#lx.\n", operation, hr);
    hr = ILauncherStatics_LaunchFileAsync(launcher, NULL, NULL);
    ok(hr == E_POINTER, "Got hr %#lx.\n", hr);
    ILauncherStatics_Release(launcher);
}

static void check_completed_operation(IAsyncOperation_boolean *operation, BOOLEAN expected)
{
    struct completion_handler handler = {{&handler_vtbl}, 1, 0, Started, NULL};
    IAsyncOperationCompletedHandler_boolean *current = (void *)0xdeadbeef;
    IAsyncInfo *info = NULL;
    IAgileObject *agile = NULL;
    AsyncStatus status = Started;
    HRESULT error = E_FAIL, hr;
    BOOLEAN result = !expected;
    UINT32 id = 0;

    hr = IAsyncOperation_boolean_QueryInterface(operation, &IID_IAsyncInfo, (void **)&info);
    ok(hr == S_OK, "IAsyncInfo query failed, hr %#lx.\n", hr);
    hr = IAsyncOperation_boolean_QueryInterface(operation, &IID_IAgileObject, (void **)&agile);
    ok(hr == S_OK, "IAgileObject query failed, hr %#lx.\n", hr);
    if (agile) IAgileObject_Release(agile);
    if (!info) return;

    hr = IAsyncInfo_get_Id(info, &id);
    ok(hr == S_OK && id == 1, "Got id %u, hr %#lx.\n", id, hr);
    hr = IAsyncInfo_get_Status(info, &status);
    ok(hr == S_OK && status == Completed, "Got status %u, hr %#lx.\n", status, hr);
    hr = IAsyncInfo_get_ErrorCode(info, &error);
    ok(hr == S_OK && error == S_OK, "Got error %#lx, hr %#lx.\n", error, hr);
    hr = IAsyncOperation_boolean_GetResults(operation, &result);
    ok(hr == S_OK && result == expected, "Got result %u, hr %#lx.\n", result, hr);
    hr = IAsyncOperation_boolean_get_Completed(operation, &current);
    ok(hr == S_OK && !current, "Got handler %p, hr %#lx.\n", current, hr);
    hr = IAsyncOperation_boolean_put_Completed(operation,
            &handler.IAsyncOperationCompletedHandler_boolean_iface);
    ok(hr == S_OK && handler.calls == 1 && handler.status == Completed
            && handler.operation == operation && handler.ref == 1,
            "Got calls %ld, status %u, operation %p, ref %ld, hr %#lx.\n",
            handler.calls, handler.status, handler.operation, handler.ref, hr);
    current = (void *)0xdeadbeef;
    hr = IAsyncOperation_boolean_get_Completed(operation, &current);
    ok(hr == S_OK && !current, "Got handler %p, hr %#lx.\n", current, hr);
    hr = IAsyncOperation_boolean_put_Completed(operation,
            &handler.IAsyncOperationCompletedHandler_boolean_iface);
    ok(hr == E_ILLEGAL_DELEGATE_ASSIGNMENT && handler.calls == 1,
            "Got calls %ld, hr %#lx.\n", handler.calls, hr);
    hr = IAsyncInfo_Cancel(info);
    ok(hr == S_OK, "Cancel failed, hr %#lx.\n", hr);
    hr = IAsyncInfo_Close(info);
    ok(hr == S_OK, "Close failed, hr %#lx.\n", hr);
    hr = IAsyncInfo_get_Status(info, &status);
    ok(hr == E_ILLEGAL_METHOD_CALL, "Got status %u, hr %#lx.\n", status, hr);
    IAsyncInfo_Release(info);
}

static void test_launch_uri(void)
{
    WCHAR module[MAX_PATH], scheme[64], uri_string[128], key_path[256];
    WCHAR event_name[64], command[2 * MAX_PATH];
    IAsyncOperation_boolean *operation = NULL;
    ILauncherStatics *launcher = NULL;
    IUriRuntimeClass *uri = NULL;
    HKEY classes = NULL, class_key = NULL, command_key = NULL;
    DWORD disposition, wait, module_length;
    HANDLE event = NULL;
    HRESULT hr;
    LONG ret;

    hr = get_launcher(&launcher);
    ok(hr == S_OK, "get_launcher failed, hr %#lx.\n", hr);
    if (FAILED(hr)) return;

    swprintf(scheme, ARRAY_SIZE(scheme), L"wine-launcher-test-%lu", GetCurrentProcessId());
    swprintf(uri_string, ARRAY_SIZE(uri_string), L"%ls://dispatch/", scheme);
    swprintf(key_path, ARRAY_SIZE(key_path), L"Software\\%ls", scheme);
    swprintf(event_name, ARRAY_SIZE(event_name), L"wine_launcher_test_%lu", GetCurrentProcessId());
    event = CreateEventW(NULL, TRUE, FALSE, event_name);
    ok(!!event, "CreateEventW failed, error %lu.\n", GetLastError());
    ok(SetEnvironmentVariableW(L"WINETEST_LAUNCHER_EVENT", event_name),
            "SetEnvironmentVariableW failed, error %lu.\n", GetLastError());
    ok(SetEnvironmentVariableW(L"WINETEST_LAUNCHER_URI", uri_string),
            "SetEnvironmentVariableW failed, error %lu.\n", GetLastError());
    module_length = GetModuleFileNameW(NULL, module, ARRAY_SIZE(module));
    ok(module_length && module_length < ARRAY_SIZE(module),
            "GetModuleFileNameW returned %lu, error %lu.\n", module_length, GetLastError());
    if (!event || !module_length || module_length >= ARRAY_SIZE(module)) goto cleanup;
    swprintf(command, ARRAY_SIZE(command), L"\"%ls\" system launcher-child \"%%1\"", module);

    /* Give ShellExecute a process-local classes root, without depending on
     * the system's merged view of per-user protocol registrations. */
    ret = RegCreateKeyExW(HKEY_CURRENT_USER, key_path, 0, NULL, REG_OPTION_VOLATILE,
            KEY_READ | KEY_WRITE, NULL, &classes, &disposition);
    ok(!ret && disposition == REG_CREATED_NEW_KEY, "Failed to create private classes root, error %ld.\n", ret);
    if (ret || disposition != REG_CREATED_NEW_KEY) goto cleanup;

    ret = RegCreateKeyExW(classes, scheme, 0, NULL, REG_OPTION_VOLATILE, KEY_WRITE, NULL,
            &class_key, NULL);
    ok(ret == ERROR_SUCCESS, "RegCreateKeyExW failed, error %ld.\n", ret);
    if (ret == ERROR_SUCCESS)
    {
        ret = RegSetValueExW(class_key, L"URL Protocol", 0, REG_SZ, (BYTE *)L"", sizeof(WCHAR));
        ok(ret == ERROR_SUCCESS, "RegSetValueExW failed, error %ld.\n", ret);
        ret = RegCreateKeyExW(class_key, L"shell\\open\\command", 0, NULL, REG_OPTION_VOLATILE, KEY_WRITE,
                NULL, &command_key, &disposition);
        ok(ret == ERROR_SUCCESS, "RegCreateKeyExW failed, error %ld.\n", ret);
        if (ret == ERROR_SUCCESS)
        {
            ret = RegSetValueExW(command_key, NULL, 0, REG_SZ, (BYTE *)command,
                    (wcslen(command) + 1) * sizeof(WCHAR));
            ok(ret == ERROR_SUCCESS, "RegSetValueExW failed, error %ld.\n", ret);
        }
    }
    if (command_key) RegCloseKey(command_key);
    if (class_key) RegCloseKey(class_key);

    if (ret) goto cleanup;
    ret = RegOverridePredefKey(HKEY_CLASSES_ROOT, classes);
    ok(!ret, "RegOverridePredefKey failed, error %ld.\n", ret);
    if (ret) goto cleanup;

    hr = create_uri(uri_string, &uri);
    ok(hr == S_OK, "create_uri failed, hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) hr = ILauncherStatics_LaunchUriAsync(launcher, uri, &operation);
    ok(hr == S_OK && operation, "LaunchUriAsync failed, operation %p, hr %#lx.\n",
            operation, hr);
    if (operation)
    {
        check_completed_operation(operation, TRUE);
        IAsyncOperation_boolean_Release(operation);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    ret = RegOverridePredefKey(HKEY_CLASSES_ROOT, NULL);
    ok(!ret, "Restoring classes root failed, error %ld.\n", ret);
    wait = event ? WaitForSingleObject(event, 5000) : WAIT_FAILED;
    ok(wait == WAIT_OBJECT_0, "Protocol handler wait returned %lu.\n", wait);

cleanup:
    if (classes)
    {
        RegCloseKey(classes);
        if (disposition == REG_CREATED_NEW_KEY)
        {
            ret = RegDeleteTreeW(HKEY_CURRENT_USER, key_path);
            ok(!ret, "RegDeleteTreeW failed, error %ld.\n", ret);
        }
    }
    SetEnvironmentVariableW(L"WINETEST_LAUNCHER_EVENT", NULL);
    SetEnvironmentVariableW(L"WINETEST_LAUNCHER_URI", NULL);
    if (event) CloseHandle(event);
    ILauncherStatics_Release(launcher);
}

static BOOL run_launcher_child(void)
{
    const char *event_name, *expected_uri;
    HANDLE event;
    char **argv;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc < 3 || strcmp(argv[2], "launcher-child")) return FALSE;
    if (argc >= 4 && (expected_uri = getenv("WINETEST_LAUNCHER_URI"))
            && !strcmp(argv[3], expected_uri)
            && (event_name = getenv("WINETEST_LAUNCHER_EVENT"))
            && (event = OpenEventA(EVENT_MODIFY_STATE, FALSE, event_name)))
    {
        SetEvent(event);
        CloseHandle(event);
    }
    return TRUE;
}

static LONG event_refs = 1;

static HRESULT WINAPI event_QueryInterface(IEventHandler_IInspectable *iface, REFIID iid, void **out)
{
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IEventHandler_IInspectable)
            && !IsEqualGUID(iid, &IID_IAgileObject))
        return E_NOINTERFACE;
    *out = iface;
    IEventHandler_IInspectable_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI event_AddRef(IEventHandler_IInspectable *iface)
{
    return InterlockedIncrement(&event_refs);
}

static ULONG WINAPI event_Release(IEventHandler_IInspectable *iface)
{
    return InterlockedDecrement(&event_refs);
}

static HRESULT WINAPI event_Invoke(IEventHandler_IInspectable *iface, IInspectable *sender, IInspectable *args)
{
    return S_OK;
}

static IEventHandler_IInspectableVtbl event_vtbl =
{
    event_QueryInterface,
    event_AddRef,
    event_Release,
    event_Invoke,
};

static IEventHandler_IInspectable event_handler = {&event_vtbl};

static void test_power_events(void)
{
    static const WCHAR name[] = L"Windows.System.Power.PowerManager";
    EventRegistrationToken tokens[5] = {{0}};
    IPowerManagerStatics *power;
    unsigned int i, j;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString(name, ARRAY_SIZE(name) - 1, &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IPowerManagerStatics, (void **)&power);
    WindowsDeleteString(str);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("PowerManager not registered.\n");
        return;
    }
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    if (FAILED(hr)) return;

    hr = IPowerManagerStatics_add_EnergySaverStatusChanged(power, &event_handler, &tokens[0]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_add_BatteryStatusChanged(power, &event_handler, &tokens[1]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_add_PowerSupplyStatusChanged(power, &event_handler, &tokens[2]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_add_RemainingChargePercentChanged(power, &event_handler, &tokens[3]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_add_RemainingDischargeTimeChanged(power, &event_handler, &tokens[4]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    for (i = 0; i < ARRAY_SIZE(tokens); ++i)
    {
        ok(tokens[i].value != 0, "Missing token %u.\n", i);
        for (j = 0; j < i; ++j)
            ok(tokens[i].value != tokens[j].value, "Tokens %u and %u match.\n", i, j);
    }
    hr = IPowerManagerStatics_remove_BatteryStatusChanged(power, tokens[0]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(event_refs == 6, "Wrong event removal left %ld references.\n", event_refs);
    hr = IPowerManagerStatics_remove_EnergySaverStatusChanged(power, tokens[0]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_remove_BatteryStatusChanged(power, tokens[1]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_remove_PowerSupplyStatusChanged(power, tokens[2]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_remove_RemainingChargePercentChanged(power, tokens[3]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IPowerManagerStatics_remove_RemainingDischargeTimeChanged(power, tokens[4]);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(event_refs == 1, "Got %ld references.\n", event_refs);
    IPowerManagerStatics_Release(power);
}

START_TEST(system)
{
    HRESULT hr;

    if (run_launcher_child()) return;
    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr);
    test_launcher_factory();
    test_unsupported_methods();
    test_launch_uri();
    test_power_events();
    RoUninitialize();
}
