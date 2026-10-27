/*
 * Windows.Foundation.Diagnostics tests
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

#define COBJMACROS
#include <stdarg.h>
#include <wchar.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "initguid.h"
#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Diagnostics
#include "windows.foundation.diagnostics.h"

#include "wine/test.h"

static const GUID test_group =
        {0x12345678, 0x9abc, 0x4def, {0x81, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef}};
static const GUID second_group =
        {0xfedcba98, 0x7654, 0x4321, {0x8f, 0xed, 0xcb, 0xa9, 0x87, 0x65, 0x43, 0x21}};
static const GUID unknown_iid =
        {0xdeadbeef, 0x1111, 0x2222, {0x83, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa}};

static void check_object_metadata(ILoggingChannelOptions *options)
{
    IWeakReferenceSource *weak_source = (void *)0xdeadbeef;
    IClassFactory *class_factory = (void *)0xdeadbeef;
    IAgileObject *agile = NULL;
    HSTRING class_name = NULL;
    TrustLevel trust = FullTrust;
    IID *iids = NULL;
    ULONG count = 0;
    HRESULT hr;

    hr = ILoggingChannelOptions_GetIids(options, &count, &iids);
    ok(hr == S_OK, "GetIids returned %#lx.\n", hr);
    ok(count == 1, "got count %lu.\n", count);
    ok(iids && IsEqualGUID(&iids[0], &IID_ILoggingChannelOptions), "unexpected IID.\n");
    CoTaskMemFree(iids);

    hr = ILoggingChannelOptions_GetRuntimeClassName(options, &class_name);
    ok(hr == S_OK, "GetRuntimeClassName returned %#lx.\n", hr);
    ok(!wcscmp(WindowsGetStringRawBuffer(class_name, NULL),
            RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannelOptions),
            "got class %s.\n", debugstr_hstring(class_name));
    WindowsDeleteString(class_name);

    hr = ILoggingChannelOptions_GetTrustLevel(options, &trust);
    ok(hr == S_OK, "GetTrustLevel returned %#lx.\n", hr);
    ok(trust == BaseTrust, "got trust %u.\n", trust);

    hr = ILoggingChannelOptions_QueryInterface(options, &IID_IAgileObject, (void **)&agile);
    ok(hr == S_OK, "IAgileObject QI returned %#lx.\n", hr);
    IAgileObject_Release(agile);

    hr = ILoggingChannelOptions_QueryInterface(options, &IID_IWeakReferenceSource,
            (void **)&weak_source);
    ok(hr == E_NOINTERFACE, "IWeakReferenceSource QI returned %#lx.\n", hr);
    ok(!weak_source, "got weak source %p.\n", weak_source);

    hr = ILoggingChannelOptions_QueryInterface(options, &IID_IClassFactory,
            (void **)&class_factory);
    ok(hr == E_NOINTERFACE, "IClassFactory QI returned %#lx.\n", hr);
    ok(!class_factory, "got class factory %p.\n", class_factory);

    class_factory = (void *)0xdeadbeef;
    hr = ILoggingChannelOptions_QueryInterface(options, &unknown_iid,
            (void **)&class_factory);
    ok(hr == E_NOINTERFACE, "unknown QI returned %#lx.\n", hr);
    ok(!class_factory, "got unknown interface %p.\n", class_factory);
}

static void test_logging_channel_options(void)
{
    ILoggingChannelOptionsFactory *options_factory = NULL;
    ILoggingChannelOptions *options = NULL;
    IActivationFactory *factory = NULL;
    IInspectable *instance = NULL;
    IClassFactory *class_factory = (void *)0xdeadbeef;
    IAgileObject *agile = NULL;
    HSTRING class_name = NULL;
    TrustLevel trust = FullTrust;
    IID *iids = NULL;
    GUID group;
    ULONG count = 0, ref;
    HRESULT hr;

    hr = WindowsCreateString(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannelOptions,
            wcslen(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannelOptions), &class_name);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = RoGetActivationFactory(class_name, &IID_IActivationFactory, (void **)&factory);
    WindowsDeleteString(class_name);
    class_name = NULL;
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG),
            "RoGetActivationFactory returned %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("LoggingChannelOptions is not registered.\n");
        return;
    }

    hr = IActivationFactory_GetIids(factory, &count, &iids);
    ok(hr == S_OK, "factory GetIids returned %#lx.\n", hr);
    ok(count == 2, "got count %lu.\n", count);
    ok(iids && IsEqualGUID(&iids[0], &IID_IActivationFactory), "unexpected first IID.\n");
    ok(iids && IsEqualGUID(&iids[1], &IID_ILoggingChannelOptionsFactory),
            "unexpected second IID.\n");
    CoTaskMemFree(iids);

    hr = IActivationFactory_GetRuntimeClassName(factory, &class_name);
    ok(hr == E_ILLEGAL_METHOD_CALL, "factory GetRuntimeClassName returned %#lx.\n", hr);
    ok(!class_name, "got factory class name %s.\n", debugstr_hstring(class_name));

    hr = IActivationFactory_GetTrustLevel(factory, &trust);
    ok(hr == S_OK, "factory GetTrustLevel returned %#lx.\n", hr);
    ok(trust == BaseTrust, "got trust %u.\n", trust);

    hr = IActivationFactory_QueryInterface(factory, &IID_ILoggingChannelOptionsFactory,
            (void **)&options_factory);
    ok(hr == S_OK, "factory interface QI returned %#lx.\n", hr);
    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&agile);
    ok(hr == S_OK, "factory IAgileObject QI returned %#lx.\n", hr);
    IAgileObject_Release(agile);
    hr = IActivationFactory_QueryInterface(factory, &IID_IClassFactory,
            (void **)&class_factory);
    ok(hr == E_NOINTERFACE, "factory IClassFactory QI returned %#lx.\n", hr);
    ok(!class_factory, "got class factory %p.\n", class_factory);

    hr = IActivationFactory_ActivateInstance(factory, &instance);
    ok(hr == S_OK, "ActivateInstance returned %#lx.\n", hr);
    hr = IInspectable_QueryInterface(instance, &IID_ILoggingChannelOptions, (void **)&options);
    ok(hr == S_OK, "object QI returned %#lx.\n", hr);
    IInspectable_Release(instance);
    check_object_metadata(options);

    hr = ILoggingChannelOptions_get_Group(options, &group);
    ok(hr == S_OK, "get_Group returned %#lx.\n", hr);
    ok(IsEqualGUID(&group, &GUID_NULL), "got group %s.\n", wine_dbgstr_guid(&group));
    ref = ILoggingChannelOptions_AddRef(options);
    ok(ref == 2, "AddRef returned %lu.\n", ref);
    ref = ILoggingChannelOptions_Release(options);
    ok(ref == 1, "Release returned %lu.\n", ref);
    hr = ILoggingChannelOptions_put_Group(options, test_group);
    ok(hr == S_OK, "put_Group returned %#lx.\n", hr);
    hr = ILoggingChannelOptions_get_Group(options, &group);
    ok(hr == S_OK, "get_Group returned %#lx.\n", hr);
    ok(IsEqualGUID(&group, &test_group), "got group %s.\n", wine_dbgstr_guid(&group));
    hr = ILoggingChannelOptions_put_Group(options, GUID_NULL);
    ok(hr == S_OK, "put_Group returned %#lx.\n", hr);
    ILoggingChannelOptions_Release(options);

    hr = ILoggingChannelOptionsFactory_Create(options_factory, test_group, &options);
    ok(hr == S_OK, "factory Create returned %#lx.\n", hr);
    check_object_metadata(options);
    hr = ILoggingChannelOptions_get_Group(options, &group);
    ok(hr == S_OK, "factory object get_Group returned %#lx.\n", hr);
    ok(IsEqualGUID(&group, &test_group), "got group %s.\n", wine_dbgstr_guid(&group));
    hr = ILoggingChannelOptions_put_Group(options, second_group);
    ok(hr == S_OK, "factory object put_Group returned %#lx.\n", hr);
    hr = ILoggingChannelOptions_get_Group(options, &group);
    ok(hr == S_OK, "factory object get_Group returned %#lx.\n", hr);
    ok(IsEqualGUID(&group, &second_group), "got group %s.\n", wine_dbgstr_guid(&group));
    ILoggingChannelOptions_Release(options);

    hr = ILoggingChannelOptionsFactory_Create(options_factory, GUID_NULL, &options);
    ok(hr == S_OK, "factory Create null GUID returned %#lx.\n", hr);
    hr = ILoggingChannelOptions_get_Group(options, &group);
    ok(hr == S_OK, "factory null object get_Group returned %#lx.\n", hr);
    ok(IsEqualGUID(&group, &GUID_NULL), "got group %s.\n", wine_dbgstr_guid(&group));
    ILoggingChannelOptions_Release(options);

    ILoggingChannelOptionsFactory_Release(options_factory);
    IActivationFactory_Release(factory);
}

START_TEST(logging_channel_options)
{
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return;

    test_logging_channel_options();
    RoUninitialize();
}
