/*
 * Windows.Foundation.Diagnostics.LoggingSession tests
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
#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Diagnostics
#include "windows.foundation.diagnostics.h"

#include "wine/test.h"

START_TEST(logging_session)
{
    IActivationFactory *activation = NULL;
    ILoggingSessionFactory *factory = NULL;
    ILoggingChannelFactory *channel_factory = NULL;
    ILoggingSession *session = NULL;
    ILoggingChannel *channel = NULL;
    IWeakReferenceSource *source = NULL;
    IWeakReference *weak = NULL;
    IInspectable *resolved = NULL;
    IClosable *closable = NULL;
    HSTRING class_name = NULL, name = NULL, copy = NULL;
    WCHAR long_name[65];
    unsigned int i;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    WindowsCreateString(RuntimeClass_Windows_Foundation_Diagnostics_LoggingSession,
            wcslen(RuntimeClass_Windows_Foundation_Diagnostics_LoggingSession), &class_name);
    hr = RoGetActivationFactory(class_name, &IID_ILoggingSessionFactory, (void **)&factory);
    WindowsDeleteString(class_name);
    class_name = NULL;
    if (FAILED(hr))
    {
        win_skip("LoggingSession is unavailable, %#lx.\n", hr);
        goto done;
    }

    hr = ILoggingSessionFactory_QueryInterface(factory, &IID_IActivationFactory, (void **)&activation);
    ok(hr == S_OK, "Activation factory QI returned %#lx.\n", hr);
    if (activation)
    {
        resolved = (void *)0xdeadbeef;
        hr = IActivationFactory_ActivateInstance(activation, &resolved);
        ok(hr == E_NOTIMPL && !resolved, "ActivateInstance returned %#lx, %p.\n", hr, resolved);
        if (SUCCEEDED(hr) && resolved) IInspectable_Release(resolved);
        resolved = NULL;
        IActivationFactory_Release(activation);
        activation = NULL;
    }
    for (i = 0; i < ARRAY_SIZE(long_name); ++i) long_name[i] = 'a';
    WindowsCreateString(long_name, ARRAY_SIZE(long_name), &name);
    session = (void *)0xdeadbeef;
    hr = ILoggingSessionFactory_Create(factory, name, &session);
    ok(hr == E_INVALIDARG && !session, "65-character name returned %#lx, %p.\n", hr, session);
    WindowsDeleteString(name);
    name = NULL;
    if (SUCCEEDED(hr) && session) ILoggingSession_Release(session);
    session = NULL;

    WindowsCreateString(long_name, ARRAY_SIZE(long_name) - 1, &name);
    hr = ILoggingSessionFactory_Create(factory, name, &session);
    ok(hr == S_OK, "64-character name returned %#lx.\n", hr);
    WindowsDeleteString(name);
    name = NULL;
    if (FAILED(hr)) goto done;
    hr = ILoggingSession_get_Name(session, &copy);
    ok(hr == S_OK && WindowsGetStringLen(copy) == 64, "Owned name returned %#lx, %u.\n",
            hr, WindowsGetStringLen(copy));
    WindowsDeleteString(copy);
    copy = NULL;
    hr = ILoggingSession_QueryInterface(session, &IID_IWeakReferenceSource, (void **)&source);
    ok(hr == E_NOINTERFACE && !source, "Session weak source returned %#lx, %p.\n", hr, source);
    if (source) IWeakReferenceSource_Release(source);
    source = NULL;
    hr = ILoggingSession_QueryInterface(session, &IID_IClosable, (void **)&closable);
    ok(hr == S_OK, "Closable QI returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = ILoggingSession_AddLoggingChannel(session, NULL);
    ok(hr == E_INVALIDARG, "Add NULL returned %#lx.\n", hr);
    hr = ILoggingSession_RemoveLoggingChannel(session, NULL);
    ok(hr == E_INVALIDARG, "Remove NULL returned %#lx.\n", hr);

    WindowsCreateString(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannel,
            wcslen(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannel), &class_name);
    hr = RoGetActivationFactory(class_name, &IID_ILoggingChannelFactory, (void **)&channel_factory);
    WindowsDeleteString(class_name);
    class_name = NULL;
    ok(hr == S_OK, "Channel factory returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    WindowsCreateString(L"MyProvider", 10, &name);
    hr = ILoggingChannelFactory_Create(channel_factory, name, &channel);
    WindowsDeleteString(name);
    name = NULL;
    ok(hr == S_OK, "Create channel returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = ILoggingSession_AddLoggingChannelWithLevel(session, channel, (LoggingLevel)5);
    ok(hr == E_INVALIDARG, "Invalid level returned %#lx.\n", hr);
    hr = ILoggingSession_AddLoggingChannel(session, channel);
    ok(hr == S_OK, "Add channel returned %#lx.\n", hr);
    hr = ILoggingChannel_QueryInterface(channel, &IID_IWeakReferenceSource, (void **)&source);
    ok(hr == S_OK, "Channel weak source returned %#lx.\n", hr);
    if (source)
    {
        hr = IWeakReferenceSource_GetWeakReference(source, &weak);
        ok(hr == S_OK, "GetWeakReference returned %#lx.\n", hr);
        IWeakReferenceSource_Release(source);
        source = NULL;
    }
    ILoggingChannel_Release(channel);
    channel = NULL;
    if (weak)
    {
        hr = IWeakReference_Resolve(weak, &IID_ILoggingChannel, &resolved);
        ok(hr == S_OK && !resolved, "Attachment kept channel alive: %#lx, %p.\n", hr, resolved);
        if (resolved) IInspectable_Release(resolved);
        resolved = NULL;
    }
    hr = IClosable_Close(closable);
    ok(hr == S_OK, "Close returned %#lx.\n", hr);
    hr = IClosable_Close(closable);
    ok(hr == S_OK, "Repeated Close returned %#lx.\n", hr);
    hr = ILoggingSession_get_Name(session, &copy);
    ok(hr == S_OK && WindowsGetStringLen(copy) == 64, "Closed name returned %#lx.\n", hr);
    WindowsDeleteString(copy);
    copy = NULL;
    hr = ILoggingChannelFactory_Create(channel_factory, NULL, &channel);
    ok(hr == S_OK, "Create channel returned %#lx.\n", hr);
    if (channel)
    {
        hr = ILoggingSession_AddLoggingChannel(session, channel);
        ok(hr == E_UNEXPECTED, "Add after Close returned %#lx.\n", hr);
        hr = ILoggingSession_RemoveLoggingChannel(session, channel);
        ok(hr == S_OK, "Remove after Close returned %#lx.\n", hr);
    }
done:
    if (weak) IWeakReference_Release(weak);
    if (channel) ILoggingChannel_Release(channel);
    if (channel_factory) ILoggingChannelFactory_Release(channel_factory);
    if (closable) IClosable_Release(closable);
    if (session) ILoggingSession_Release(session);
    if (factory) ILoggingSessionFactory_Release(factory);
    RoUninitialize();
}
