/*
 * Windows.Foundation.Diagnostics.LoggingChannel tests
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
#include "winstring.h"
/* Shared WinRT GUID definitions are emitted by logging_channel_options.c. */
#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Diagnostics
#include "windows.foundation.diagnostics.h"

#include "wine/test.h"

static const GUID legacy_id =
        {0x4bd2826e, 0x54a1, 0x4ba9, {0xbf, 0x63, 0x92, 0xb7, 0x3e, 0xa1, 0xac, 0x4a}};
static const GUID modern_id =
        {0xb3864c38, 0x4273, 0x58c5, {0x54, 0x5b, 0x8b, 0x36, 0x08, 0x34, 0x34, 0x71}};
static const GUID explicit_id =
        {0x12345678, 0x9abc, 0x4def, {0x81, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef}};

static void check_channel(ILoggingChannel *channel, const GUID *expected)
{
    IWeakReferenceSource *weak_source = NULL;
    IWeakReference *weak = NULL;
    ILoggingChannel2 *channel2 = NULL;
    IInspectable *resolved = NULL;
    IClosable *closable = NULL;
    HSTRING name = NULL;
    LoggingLevel level = -1;
    boolean enabled = 0xcc;
    GUID id = {0};
    HRESULT hr;

    hr = ILoggingChannel_get_Name(channel, &name);
    ok(hr == S_OK, "Name returned %#lx.\n", hr);
    ok(!wcscmp(WindowsGetStringRawBuffer(name, NULL), L"MyProvider"),
            "Unexpected name %s.\n", debugstr_hstring(name));
    WindowsDeleteString(name);
    hr = ILoggingChannel_get_Enabled(channel, &enabled);
    ok(hr == S_OK, "Enabled returned %#lx.\n", hr);
    hr = ILoggingChannel_get_Level(channel, &level);
    ok(hr == S_OK, "Level returned %#lx.\n", hr);
    ok((unsigned int)level <= LoggingLevel_Critical, "Unexpected level %u.\n", level);
    if (!enabled)
    {
        ok(level == LoggingLevel_Critical, "Disabled level is %u.\n", level);
        hr = ILoggingChannel_LogMessageWithLevel(channel, NULL, (LoggingLevel)5);
        ok(hr == S_OK, "Disabled LogMessage returned %#lx.\n", hr);
    }

    hr = ILoggingChannel_QueryInterface(channel, &IID_ILoggingChannel2, (void **)&channel2);
    ok(hr == S_OK, "Channel2 QI returned %#lx.\n", hr);
    if (channel2)
    {
        hr = ILoggingChannel2_get_Id(channel2, &id);
        ok(hr == S_OK, "Id returned %#lx.\n", hr);
        ok(IsEqualGUID(&id, expected), "Got id %s, expected %s.\n", wine_dbgstr_guid(&id), wine_dbgstr_guid(expected));
        ILoggingChannel2_Release(channel2);
    }
    hr = ILoggingChannel_QueryInterface(channel, &IID_IWeakReferenceSource, (void **)&weak_source);
    ok(hr == S_OK, "Weak source QI returned %#lx.\n", hr);
    if (weak_source)
    {
        hr = IWeakReferenceSource_GetWeakReference(weak_source, &weak);
        ok(hr == S_OK, "GetWeakReference returned %#lx.\n", hr);
        IWeakReferenceSource_Release(weak_source);
    }
    hr = ILoggingChannel_QueryInterface(channel, &IID_IClosable, (void **)&closable);
    ok(hr == S_OK, "Closable QI returned %#lx.\n", hr);
    if (closable)
    {
        hr = IClosable_Close(closable);
        ok(hr == S_OK, "Close returned %#lx.\n", hr);
        hr = IClosable_Close(closable);
        ok(hr == S_OK, "Repeated Close returned %#lx.\n", hr);
        IClosable_Release(closable);
    }
    if (weak)
    {
        hr = IWeakReference_Resolve(weak, &IID_ILoggingChannel, &resolved);
        ok(hr == S_OK && !!resolved, "Closed but owned channel resolved with %#lx, %p.\n", hr, resolved);
        if (resolved) IInspectable_Release(resolved);
    }
    ILoggingChannel_Release(channel);
    if (weak)
    {
        resolved = (void *)0xdeadbeef;
        hr = IWeakReference_Resolve(weak, &IID_ILoggingChannel, &resolved);
        ok(hr == S_OK && !resolved, "Released channel resolved with %#lx, %p.\n", hr, resolved);
        IWeakReference_Release(weak);
    }
}

START_TEST(logging_channel)
{
    static const WCHAR embedded[] = {'a', 0, 'b'};
    IActivationFactory *factory = NULL;
    ILoggingChannelFactory *legacy = NULL;
    ILoggingChannelFactory2 *modern = NULL;
    ILoggingChannel *channel = NULL;
    IInspectable *instance = (void *)0xdeadbeef;
    HSTRING class_name = NULL, name = NULL;
    HRESULT hr;
    unsigned int i;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = WindowsCreateString(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannel,
            wcslen(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannel), &class_name);
    ok(hr == S_OK, "Class string creation returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = RoGetActivationFactory(class_name, &IID_IActivationFactory, (void **)&factory);
    WindowsDeleteString(class_name);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("LoggingChannel is unavailable.\n");
        RoUninitialize();
        return;
    }
    ok(hr == S_OK, "Activation factory returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IActivationFactory_ActivateInstance(factory, &instance);
    ok(hr == E_NOTIMPL && !instance, "ActivateInstance returned %#lx, %p.\n", hr, instance);
    hr = IActivationFactory_QueryInterface(factory, &IID_ILoggingChannelFactory, (void **)&legacy);
    ok(hr == S_OK, "Legacy factory QI returned %#lx.\n", hr);
    hr = IActivationFactory_QueryInterface(factory, &IID_ILoggingChannelFactory2, (void **)&modern);
    ok(hr == S_OK, "Modern factory QI returned %#lx.\n", hr);
    if (!legacy || !modern) goto done;
    for (i = 0; i < 3; ++i)
    {
        hr = WindowsCreateString(L"MyProvider", 10, &name);
        ok(hr == S_OK, "Name creation returned %#lx.\n", hr);
        if (FAILED(hr)) continue;
        channel = NULL;
        if (!i) hr = ILoggingChannelFactory_Create(legacy, name, &channel);
        else if (i == 1) hr = ILoggingChannelFactory2_CreateWithOptions(modern, name, NULL, &channel);
        else hr = ILoggingChannelFactory2_CreateWithOptionsAndId(modern, name, NULL, explicit_id, &channel);
        ok(hr == S_OK && !!channel, "Constructor %u returned %#lx, %p.\n", i, hr, channel);
        WindowsDeleteString(name);
        if (SUCCEEDED(hr) && channel) check_channel(channel, !i ? &legacy_id : i == 1 ? &modern_id : &explicit_id);
    }
    hr = WindowsCreateString(embedded, ARRAY_SIZE(embedded), &name);
    ok(hr == S_OK, "Embedded name creation returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    channel = (void *)0xdeadbeef;
    hr = ILoggingChannelFactory_Create(legacy, name, &channel);
    ok(hr == E_INVALIDARG && !channel, "Embedded name returned %#lx, %p.\n", hr, channel);
    channel = (void *)0xdeadbeef;
    hr = ILoggingChannelFactory2_CreateWithOptionsAndId(modern, name, NULL, explicit_id, &channel);
    ok(hr == E_INVALIDARG && !channel, "Embedded modern name returned %#lx, %p.\n", hr, channel);
    WindowsDeleteString(name);
done:
    if (legacy) ILoggingChannelFactory_Release(legacy);
    if (modern) ILoggingChannelFactory2_Release(modern);
    if (factory) IActivationFactory_Release(factory);
    RoUninitialize();
}
