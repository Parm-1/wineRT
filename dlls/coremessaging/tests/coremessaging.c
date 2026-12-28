/*
 * Copyright (C) 2025 Mohamad Al-Jaf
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
#include "initguid.h"
#include <stdarg.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "winternl.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_System
#include "windows.system.h"

#include "dispatcherqueue.h"

#include "wine/test.h"

typedef HRESULT (WINAPI *core_ui_create_fn)(void **session);
typedef HRESULT (WINAPI *core_ui_create_ex_fn)(DWORD flags, void **session);
typedef HRESULT (WINAPI *message_callback_fn)(void *context, const void *message, int size);

struct message_session;

struct message_session_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct message_session *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(struct message_session *iface);
    ULONG (WINAPI *Release)(struct message_session *iface);
    HRESULT (WINAPI *GetMessageRegistrar)(struct message_session *iface, IUnknown **registrar);
    HRESULT (WINAPI *methods_4_to_7[4])(struct message_session *iface);
    HRESULT (WINAPI *CreatePort)(struct message_session *iface, void *security_descriptor, IUnknown **port);
    HRESULT (WINAPI *methods_9_to_11[3])(struct message_session *iface);
    HRESULT (WINAPI *CreateEndpoint)(struct message_session *iface, message_callback_fn callback,
            void *context, IUnknown *port, ULONGLONG *endpoint);
    HRESULT (WINAPI *CreateEndpointLegacy)(struct message_session *iface, message_callback_fn callback,
            void *context, IUnknown *port, ULONGLONG *endpoint);
    HRESULT (WINAPI *methods_14_to_19[6])(struct message_session *iface);
    HRESULT (WINAPI *CloseEndpoint)(struct message_session *iface, ULONGLONG endpoint);
    HRESULT (WINAPI *CloseEndpointLegacy)(struct message_session *iface, ULONGLONG endpoint);
};

struct message_session
{
    const struct message_session_vtbl *lpVtbl;
};

struct message_registrar;

struct message_registrar_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct message_registrar *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(struct message_registrar *iface);
    ULONG (WINAPI *Release)(struct message_registrar *iface);
    HRESULT (WINAPI *FindEndpoint)(struct message_registrar *iface, const WCHAR *name,
            UINT32 scope, ULONGLONG *endpoint);
    HRESULT (WINAPI *FindProcessEndpoint)(struct message_registrar *iface);
    HRESULT (WINAPI *PublishEndpoint)(struct message_registrar *iface, const WCHAR *name,
            ULONGLONG endpoint, UINT32 scope);
    HRESULT (WINAPI *RevokeEndpoint)(struct message_registrar *iface, const WCHAR *name, UINT32 scope);
};

struct message_registrar
{
    const struct message_registrar_vtbl *lpVtbl;
};

static BOOL get_current_process_handle_count(ULONG_PTR *count)
{
    SYSTEM_HANDLE_INFORMATION_EX *info = NULL, *new_info;
    ULONG size = 4096, return_length = 0;
    ULONG_PTR i, process_id = GetCurrentProcessId();
    NTSTATUS status;

    for (;;)
    {
        if (!(new_info = realloc(info, size)))
        {
            free(info);
            SetLastError(ERROR_OUTOFMEMORY);
            return FALSE;
        }
        info = new_info;
        status = NtQuerySystemInformation(SystemExtendedHandleInformation, info, size, &return_length);
        if (status != STATUS_INFO_LENGTH_MISMATCH) break;
        if (return_length > size)
            size = return_length;
        else
            size *= 2;
    }

    if (status)
    {
        free(info);
        SetLastError(RtlNtStatusToDosError(status));
        return FALSE;
    }

    *count = 0;
    for (i = 0; i < info->NumberOfHandles; ++i)
        if (info->Handles[i].UniqueProcessId == process_id) ++*count;
    free(info);
    return TRUE;
}

static HRESULT WINAPI message_endpoint_callback(void *context, const void *message, int size)
{
    LONG *calls = context;

    (void)message;
    (void)size;
    InterlockedIncrement(calls);
    return S_OK;
}

static const IID core_ui_session_iids[] =
{
    {0xbbba0bd0, 0x9e1a, 0x4ce1, {0x82, 0x3e, 0x18, 0x11, 0x1b, 0x3d, 0x08, 0x37}},
    {0x84b02fd3, 0xb2e6, 0x4824, {0xba, 0x70, 0x2d, 0xb6, 0x5a, 0x64, 0x22, 0xfe}},
    {0x4b2edab9, 0x129b, 0x4733, {0xbe, 0x15, 0x35, 0x68, 0x53, 0xd5, 0x5a, 0xce}},
    {0x8dfddcea, 0x6bfd, 0x4323, {0x83, 0x2b, 0x17, 0x58, 0x1d, 0x16, 0xac, 0x52}},
    {0xda3f325f, 0xb84e, 0x456a, {0xab, 0x0a, 0x54, 0x8f, 0xf2, 0x73, 0xcb, 0xec}},
    {0x710a0204, 0x4683, 0x4f67, {0x9c, 0x69, 0x43, 0x2a, 0xf5, 0xba, 0x36, 0x83}},
};

static void test_CoreUICreate(void)
{
    static const WCHAR endpoint_name[] = L"WineCoreMessagingEndpoint";
    static const IID unsupported_iid =
        {0xdeadbeef, 0xdead, 0xbeef, {0xde, 0xad, 0xbe, 0xef, 0xde, 0xad, 0xbe, 0xef}};
    static const IID message_session_iid =
        {0x4b2edab9, 0x129b, 0x4733, {0xbe, 0x15, 0x35, 0x68, 0x53, 0xd5, 0x5a, 0xce}};
    static const IID message_port_iid =
        {0xfcd9d50d, 0x0902, 0x4a2d, {0xac, 0x94, 0xb9, 0x5c, 0x33, 0x16, 0xf6, 0xa0}};
    static const IID message_registrar_iid =
        {0x37a94c05, 0x1aa6, 0x4cea, {0x90, 0x49, 0x08, 0x3b, 0xba, 0x05, 0x5c, 0xec}};
    core_ui_create_fn core_ui_create;
    core_ui_create_ex_fn core_ui_create_ex;
    IUnknown *first = NULL, *second = NULL, *ex = NULL, *iface, *identity, *first_identity = NULL;
    IUnknown *first_port = NULL, *second_port = NULL, *port_iface = NULL;
    IUnknown *first_port_identity = NULL, *second_port_identity = NULL;
    IUnknown *valid_port = NULL;
    IUnknown *endpoint_port = NULL;
    IUnknown *first_registrar = NULL, *second_registrar = NULL;
    IUnknown *first_registrar_identity = NULL, *second_registrar_identity = NULL;
    IUnknown *registrar_iface = NULL;
    IUnknown *loop_ports[16] = {0};
    struct message_session *message_session = NULL;
    struct message_registrar *message_registrar = NULL;
    SECURITY_DESCRIPTOR descriptor;
    ULONG_PTR handle_count_before, handle_count_live, handle_count_after;
    ULONGLONG first_endpoint = 0, second_endpoint = 0, lookup_endpoint = 0;
    ULONGLONG second_lookup_endpoint = 0, closed_endpoint = 0;
    LONG callback_count = 0;
    BOOL ret;
    void *invalid = (void *)0xdeadbeef;
    unsigned int i;
    HMODULE module;
    HRESULT hr;

    module = GetModuleHandleW(L"coremessaging.dll");
    ok(module != NULL, "coremessaging.dll is not loaded.\n");
    if (!module) return;

    core_ui_create = (core_ui_create_fn)(void *)GetProcAddress(module, "CoreUICreate");
    core_ui_create_ex = (core_ui_create_ex_fn)(void *)GetProcAddress(module, "CoreUICreateEx");
    ok(core_ui_create != NULL, "CoreUICreate is not exported.\n");
    ok(core_ui_create_ex != NULL, "CoreUICreateEx is not exported.\n");
    if (!core_ui_create || !core_ui_create_ex) return;

    hr = core_ui_create(NULL);
    ok(hr == E_POINTER, "got CoreUICreate(NULL) hr %#lx.\n", hr);
    hr = core_ui_create((void **)&first);
    ok(hr == S_OK, "got CoreUICreate hr %#lx.\n", hr);
    ok(first != NULL, "got first %p.\n", first);
    if (FAILED(hr) || !first) return;

    hr = IUnknown_QueryInterface(first, &IID_IUnknown, (void **)&first_identity);
    ok(hr == S_OK, "got first identity hr %#lx.\n", hr);
    ok(first_identity != NULL, "got first identity %p.\n", first_identity);

    for (i = 0; i < ARRAY_SIZE(core_ui_session_iids); ++i)
    {
        iface = NULL;
        identity = NULL;
        hr = IUnknown_QueryInterface(first, &core_ui_session_iids[i], (void **)&iface);
        ok(hr == S_OK, "interface %u returned hr %#lx.\n", i, hr);
        ok(iface != NULL, "interface %u returned %p.\n", i, iface);
        if (!iface) continue;
        hr = IUnknown_QueryInterface(iface, &IID_IUnknown, (void **)&identity);
        ok(hr == S_OK, "interface %u identity returned hr %#lx.\n", i, hr);
        ok(identity == first_identity, "interface %u identity %p, expected %p.\n",
                i, identity, first_identity);
        if (identity) IUnknown_Release(identity);
        IUnknown_Release(iface);
    }

    iface = (void *)0xdeadbeef;
    hr = IUnknown_QueryInterface(first, &unsupported_iid, (void **)&iface);
    ok(hr == E_NOINTERFACE, "got unsupported QI hr %#lx.\n", hr);
    ok(iface == NULL, "got unsupported result %p.\n", iface);

    hr = core_ui_create((void **)&second);
    ok(hr == S_OK, "got second CoreUICreate hr %#lx.\n", hr);
    identity = NULL;
    if (second) hr = IUnknown_QueryInterface(second, &IID_IUnknown, (void **)&identity);
    ok(second && hr == S_OK, "got second identity hr %#lx, object %p.\n", hr, second);
    ok(identity == first_identity, "second identity %p, expected %p.\n", identity, first_identity);
    if (identity) IUnknown_Release(identity);

    hr = core_ui_create_ex(0, (void **)&ex);
    ok(hr == S_OK, "got CoreUICreateEx(0) hr %#lx.\n", hr);
    identity = NULL;
    if (ex) hr = IUnknown_QueryInterface(ex, &IID_IUnknown, (void **)&identity);
    ok(ex && hr == S_OK, "got CoreUICreateEx identity hr %#lx, object %p.\n", hr, ex);
    ok(identity == first_identity, "CoreUICreateEx identity %p, expected %p.\n", identity, first_identity);
    if (identity) IUnknown_Release(identity);

    hr = core_ui_create_ex(0, NULL);
    ok(hr == E_POINTER, "got CoreUICreateEx(0, NULL) hr %#lx.\n", hr);
    hr = core_ui_create_ex(1, &invalid);
    ok(hr == E_NOTIMPL, "got CoreUICreateEx(valid unsupported mode) hr %#lx.\n", hr);
    ok(invalid == NULL, "got unsupported mode result %p.\n", invalid);
    invalid = (void *)0xdeadbeef;
    hr = core_ui_create_ex(0x80000000, &invalid);
    ok(hr == E_INVALIDARG, "got CoreUICreateEx(invalid mode) hr %#lx.\n", hr);
    ok(invalid == NULL, "got invalid mode result %p.\n", invalid);

    hr = IUnknown_QueryInterface(first, &message_session_iid, (void **)&message_session);
    ok(hr == S_OK, "got message session hr %#lx.\n", hr);
    ok(message_session != NULL, "got message session %p.\n", message_session);
    if (message_session)
    {
        hr = message_session->lpVtbl->GetMessageRegistrar(message_session, NULL);
        ok(hr == E_POINTER, "got GetMessageRegistrar(NULL output) hr %#lx.\n", hr);
        hr = message_session->lpVtbl->GetMessageRegistrar(message_session, &first_registrar);
        ok(hr == S_OK, "got first GetMessageRegistrar hr %#lx.\n", hr);
        ok(first_registrar != NULL, "got first registrar %p.\n", first_registrar);
        if (first_registrar)
        {
            hr = IUnknown_QueryInterface(first_registrar, &IID_IUnknown,
                    (void **)&first_registrar_identity);
            ok(hr == S_OK, "got first registrar identity hr %#lx.\n", hr);
            ok(first_registrar_identity != NULL, "got first registrar identity %p.\n",
                    first_registrar_identity);
            ok(first_registrar_identity != first_registrar,
                    "registrar interface reused IUnknown identity %p.\n", first_registrar_identity);
            ok(first_registrar_identity != first_identity,
                    "registrar reused session identity %p.\n", first_registrar_identity);
            hr = IUnknown_QueryInterface(first_registrar, &message_registrar_iid,
                    (void **)&registrar_iface);
            ok(hr == S_OK, "got registrar interface hr %#lx.\n", hr);
            ok(registrar_iface == first_registrar, "got registrar interface %p, expected %p.\n",
                    registrar_iface, first_registrar);
            message_registrar = (struct message_registrar *)first_registrar;
        }
        hr = message_session->lpVtbl->GetMessageRegistrar(message_session, &second_registrar);
        ok(hr == S_OK, "got second GetMessageRegistrar hr %#lx.\n", hr);
        ok(second_registrar == first_registrar, "registrar changed, first %p, second %p.\n",
                first_registrar, second_registrar);
        if (second_registrar)
        {
            hr = IUnknown_QueryInterface(second_registrar, &IID_IUnknown,
                    (void **)&second_registrar_identity);
            ok(hr == S_OK, "got second registrar identity hr %#lx.\n", hr);
            ok(second_registrar_identity == first_registrar_identity,
                    "registrar identity changed, first %p, second %p.\n",
                    first_registrar_identity, second_registrar_identity);
        }

        hr = message_session->lpVtbl->CreatePort(message_session, NULL, NULL);
        ok(hr == E_POINTER, "got CreatePort(NULL output) hr %#lx.\n", hr);

        ret = InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION);
        ok(ret, "InitializeSecurityDescriptor failed, error %lu.\n", GetLastError());
        if (ret)
        {
            ret = SetSecurityDescriptorDacl(&descriptor, TRUE, NULL, FALSE);
            ok(ret, "SetSecurityDescriptorDacl failed, error %lu.\n", GetLastError());
        }
        if (ret)
        {
            ret = get_current_process_handle_count(&handle_count_before);
            ok(ret, "handle count before CreatePort failed, error %lu.\n", GetLastError());
            hr = message_session->lpVtbl->CreatePort(message_session, &descriptor, &valid_port);
            ok(hr == S_OK, "got CreatePort(valid security) hr %#lx.\n", hr);
            ok(valid_port != NULL, "got valid-security port %p.\n", valid_port);
            if (ret && valid_port)
            {
                ret = get_current_process_handle_count(&handle_count_live);
                ok(ret, "live handle count failed, error %lu.\n", GetLastError());
                if (ret) ok(handle_count_live == handle_count_before + 1,
                        "handle count changed from %Iu to %Iu.\n", handle_count_before, handle_count_live);
                IUnknown_Release(valid_port);
                valid_port = NULL;
                ret = get_current_process_handle_count(&handle_count_after);
                ok(ret, "handle count after release failed, error %lu.\n", GetLastError());
                if (ret) ok(handle_count_after == handle_count_before,
                        "handle count changed from %Iu to %Iu.\n", handle_count_before, handle_count_after);
            }

            ret = get_current_process_handle_count(&handle_count_before);
            ok(ret, "handle count before loop failed, error %lu.\n", GetLastError());
            if (ret)
            {
                for (i = 0; i < ARRAY_SIZE(loop_ports); ++i)
                {
                    hr = message_session->lpVtbl->CreatePort(message_session, &descriptor, &loop_ports[i]);
                    ok(hr == S_OK, "iteration %u CreatePort hr %#lx.\n", i, hr);
                    ok(loop_ports[i] != NULL, "iteration %u got port %p.\n", i, loop_ports[i]);
                }

                ret = get_current_process_handle_count(&handle_count_live);
                ok(ret, "live loop handle count failed, error %lu.\n", GetLastError());
                if (ret) ok(handle_count_live == handle_count_before + ARRAY_SIZE(loop_ports),
                        "live handle count changed from %Iu to %Iu.\n", handle_count_before, handle_count_live);

                for (i = 0; i < ARRAY_SIZE(loop_ports); ++i)
                    if (loop_ports[i])
                    {
                        IUnknown_Release(loop_ports[i]);
                        loop_ports[i] = NULL;
                    }

                ret = get_current_process_handle_count(&handle_count_after);
                ok(ret, "handle count after loop failed, error %lu.\n", GetLastError());
                if (ret) ok(handle_count_after == handle_count_before,
                        "handle count changed from %Iu to %Iu.\n", handle_count_before, handle_count_after);
            }
        }

        hr = message_session->lpVtbl->CreatePort(message_session, NULL, &first_port);
        ok(hr == S_OK, "got first CreatePort hr %#lx.\n", hr);
        ok(first_port != NULL, "got first port %p.\n", first_port);
        if (first_port)
        {
            hr = IUnknown_QueryInterface(first_port, &message_port_iid, (void **)&port_iface);
            ok(hr == S_OK, "got port interface hr %#lx.\n", hr);
            ok(port_iface == first_port, "got port interface %p, expected %p.\n", port_iface, first_port);
            hr = IUnknown_QueryInterface(first_port, &IID_IUnknown, (void **)&first_port_identity);
            ok(hr == S_OK, "got first port identity hr %#lx.\n", hr);
            ok(first_port_identity != NULL, "got first port identity %p.\n", first_port_identity);
        }

        hr = message_session->lpVtbl->CreatePort(message_session, NULL, &second_port);
        ok(hr == S_OK, "got second CreatePort hr %#lx.\n", hr);
        ok(second_port != NULL, "got second port %p.\n", second_port);
        if (second_port)
        {
            hr = IUnknown_QueryInterface(second_port, &IID_IUnknown, (void **)&second_port_identity);
            ok(hr == S_OK, "got second port identity hr %#lx.\n", hr);
            ok(second_port_identity != NULL, "got second port identity %p.\n", second_port_identity);
            ok(second_port_identity != first_port_identity, "port identity was reused, first %p, second %p.\n",
                    first_port_identity, second_port_identity);
        }

        ret = get_current_process_handle_count(&handle_count_before);
        ok(ret, "endpoint handle count before failed, error %lu.\n", GetLastError());
        hr = message_session->lpVtbl->CreatePort(message_session, NULL, &endpoint_port);
        ok(hr == S_OK, "got endpoint CreatePort hr %#lx.\n", hr);
        ok(endpoint_port != NULL, "got endpoint port %p.\n", endpoint_port);
        if (endpoint_port)
        {
            hr = message_session->lpVtbl->CreateEndpoint(message_session, NULL,
                    &callback_count, endpoint_port, &first_endpoint);
            ok(hr == E_INVALIDARG, "got CreateEndpoint(NULL callback) hr %#lx.\n", hr);
            ok(first_endpoint == 0, "got endpoint %#I64x.\n", first_endpoint);
            hr = message_session->lpVtbl->CreateEndpoint(message_session, message_endpoint_callback,
                    &callback_count, endpoint_port, NULL);
            ok(hr == E_POINTER, "got CreateEndpoint(NULL output) hr %#lx.\n", hr);

            hr = message_session->lpVtbl->CreateEndpoint(message_session, message_endpoint_callback,
                    &callback_count, endpoint_port, &first_endpoint);
            ok(hr == S_OK, "got first CreateEndpoint hr %#lx.\n", hr);
            ok(first_endpoint != 0, "got first endpoint %#I64x.\n", first_endpoint);
            hr = message_session->lpVtbl->CreateEndpointLegacy(message_session, message_endpoint_callback,
                    &callback_count, endpoint_port, &second_endpoint);
            ok(hr == S_OK, "got legacy CreateEndpoint hr %#lx.\n", hr);
            ok(second_endpoint != 0 && second_endpoint != first_endpoint,
                    "got endpoints %#I64x and %#I64x.\n", first_endpoint, second_endpoint);
            ok(callback_count == 0, "callback count %ld.\n", callback_count);

            IUnknown_Release(endpoint_port);
            endpoint_port = NULL;
            ret = get_current_process_handle_count(&handle_count_live);
            ok(ret, "retained endpoint handle count failed, error %lu.\n", GetLastError());
            if (ret) ok(handle_count_live == handle_count_before + 1,
                    "handle count changed from %Iu to %Iu.\n", handle_count_before, handle_count_live);

            if (message_registrar)
            {
                lookup_endpoint = 0xdeadbeef;
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        endpoint_name, 2, &lookup_endpoint);
                ok(hr == 0x87b20809, "got initial FindEndpoint hr %#lx.\n", hr);
                ok(!lookup_endpoint, "got initial lookup endpoint %#I64x.\n", lookup_endpoint);
                lookup_endpoint = 0xdeadbeef;
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        NULL, 2, &lookup_endpoint);
                ok(hr == E_INVALIDARG, "got FindEndpoint(NULL name) hr %#lx.\n", hr);
                ok(!lookup_endpoint, "got NULL-name lookup endpoint %#I64x.\n", lookup_endpoint);
                lookup_endpoint = 0xdeadbeef;
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        endpoint_name, 1, &lookup_endpoint);
                ok(hr == E_NOTIMPL, "got unsupported-scope FindEndpoint hr %#lx.\n", hr);
                ok(!lookup_endpoint, "got unsupported-scope lookup endpoint %#I64x.\n",
                        lookup_endpoint);

                hr = message_registrar->lpVtbl->PublishEndpoint(message_registrar,
                        NULL, first_endpoint, 2);
                ok(hr == E_INVALIDARG, "got PublishEndpoint(NULL name) hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->PublishEndpoint(message_registrar,
                        endpoint_name, first_endpoint, 1);
                ok(hr == E_NOTIMPL, "got unsupported-scope PublishEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->PublishEndpoint(message_registrar,
                        endpoint_name, 0, 2);
                ok(hr == 0x87b20806, "got invalid-endpoint PublishEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->PublishEndpoint(message_registrar,
                        endpoint_name, first_endpoint, 2);
                ok(hr == S_OK, "got PublishEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->PublishEndpoint(message_registrar,
                        endpoint_name, first_endpoint, 2);
                ok(hr == 0x87b20803, "got duplicate PublishEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->PublishEndpoint(message_registrar,
                        endpoint_name, second_endpoint, 2);
                ok(hr == 0x87b20803, "got conflicting PublishEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        endpoint_name, 2, NULL);
                ok(hr == S_OK, "got FindEndpoint(NULL output) hr %#lx.\n", hr);

                closed_endpoint = first_endpoint;
                hr = message_session->lpVtbl->CloseEndpoint(message_session, first_endpoint);
                ok(hr == S_OK, "got published CloseEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        endpoint_name, 2, &lookup_endpoint);
                ok(hr == S_OK, "got retained FindEndpoint hr %#lx.\n", hr);
                ok(lookup_endpoint != 0 && lookup_endpoint != second_endpoint,
                        "got retained lookup endpoint %#I64x.\n", lookup_endpoint);
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        endpoint_name, 2, &second_lookup_endpoint);
                ok(hr == S_OK, "got second retained FindEndpoint hr %#lx.\n", hr);
                ok(second_lookup_endpoint != 0 && second_lookup_endpoint != lookup_endpoint &&
                        second_lookup_endpoint != second_endpoint,
                        "got lookup endpoints %#I64x and %#I64x.\n",
                        lookup_endpoint, second_lookup_endpoint);
                hr = message_session->lpVtbl->CloseEndpoint(message_session, lookup_endpoint);
                ok(hr == S_OK, "got first lookup CloseEndpoint hr %#lx.\n", hr);
                lookup_endpoint = 0;
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        endpoint_name, 2, NULL);
                ok(hr == S_OK, "got post-alias-close FindEndpoint hr %#lx.\n", hr);

                hr = message_registrar->lpVtbl->RevokeEndpoint(message_registrar, NULL, 2);
                ok(hr == E_INVALIDARG, "got RevokeEndpoint(NULL name) hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->RevokeEndpoint(message_registrar,
                        endpoint_name, 1);
                ok(hr == E_NOTIMPL, "got unsupported-scope RevokeEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->RevokeEndpoint(message_registrar,
                        endpoint_name, 2);
                ok(hr == S_OK, "got RevokeEndpoint hr %#lx.\n", hr);
                hr = message_registrar->lpVtbl->RevokeEndpoint(message_registrar,
                        endpoint_name, 2);
                ok(hr == 0x87b20809, "got stale RevokeEndpoint hr %#lx.\n", hr);
                first_endpoint = 0xdeadbeef;
                hr = message_registrar->lpVtbl->FindEndpoint(message_registrar,
                        endpoint_name, 2, &first_endpoint);
                ok(hr == 0x87b20809, "got final FindEndpoint hr %#lx.\n", hr);
                ok(!first_endpoint, "got final lookup endpoint %#I64x.\n", first_endpoint);

                hr = message_session->lpVtbl->CloseEndpoint(message_session, second_lookup_endpoint);
                ok(hr == S_OK, "got retained lookup CloseEndpoint hr %#lx.\n", hr);
                second_lookup_endpoint = 0;
            }
            else
            {
                closed_endpoint = first_endpoint;
                hr = message_session->lpVtbl->CloseEndpoint(message_session, first_endpoint);
                ok(hr == S_OK, "got first CloseEndpoint hr %#lx.\n", hr);
            }
            hr = message_session->lpVtbl->CloseEndpointLegacy(message_session, second_endpoint);
            ok(hr == S_OK, "got legacy CloseEndpoint hr %#lx.\n", hr);
            second_endpoint = 0;
            hr = message_session->lpVtbl->CloseEndpoint(message_session, closed_endpoint);
            ok(hr == 0x87b20806, "got stale CloseEndpoint hr %#lx.\n", hr);
            hr = message_session->lpVtbl->CloseEndpointLegacy(message_session, 0);
            ok(hr == 0x87b20806, "got zero legacy CloseEndpoint hr %#lx.\n", hr);
            ok(callback_count == 0, "callback count %ld.\n", callback_count);

            ret = get_current_process_handle_count(&handle_count_after);
            ok(ret, "endpoint handle count after failed, error %lu.\n", GetLastError());
            if (ret) ok(handle_count_after == handle_count_before,
                    "handle count changed from %Iu to %Iu.\n", handle_count_before, handle_count_after);
        }
    }

    if (second_port_identity) IUnknown_Release(second_port_identity);
    if (second_port) IUnknown_Release(second_port);
    if (first_port_identity) IUnknown_Release(first_port_identity);
    if (port_iface) IUnknown_Release(port_iface);
    if (first_port) IUnknown_Release(first_port);
    if (endpoint_port) IUnknown_Release(endpoint_port);
    if (second_registrar_identity) IUnknown_Release(second_registrar_identity);
    if (second_registrar) IUnknown_Release(second_registrar);
    if (registrar_iface) IUnknown_Release(registrar_iface);
    if (first_registrar_identity) IUnknown_Release(first_registrar_identity);
    if (first_registrar) IUnknown_Release(first_registrar);
    if (message_session) message_session->lpVtbl->Release(message_session);
    if (ex) IUnknown_Release(ex);
    if (second) IUnknown_Release(second);
    if (first_identity) IUnknown_Release(first_identity);
    IUnknown_Release(first);
}

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
}

struct typed_event_handler_dispatcher_queue
{
    ITypedEventHandler_DispatcherQueue_IInspectable ITypedEventHandler_DispatcherQueue_IInspectable_iface;
    LONG ref;

    HANDLE event;
};

static struct typed_event_handler_dispatcher_queue *impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct typed_event_handler_dispatcher_queue, ITypedEventHandler_DispatcherQueue_IInspectable_iface );
}

static HRESULT WINAPI typed_event_handler_dispatcher_queue_QueryInterface( ITypedEventHandler_DispatcherQueue_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_ITypedEventHandler_DispatcherQueue_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IUnknown ))
    {
        *out = iface;
        ITypedEventHandler_DispatcherQueue_IInspectable_AddRef( iface );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI typed_event_handler_dispatcher_queue_AddRef( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    struct typed_event_handler_dispatcher_queue *handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( iface );
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI typed_event_handler_dispatcher_queue_Release( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    struct typed_event_handler_dispatcher_queue *handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &handler->ref );

    if (!ref)
    {
        CloseHandle( handler->event );
        free( handler );
    }

    return ref;
}

static HRESULT WINAPI typed_event_handler_dispatcher_queue_Invoke( ITypedEventHandler_DispatcherQueue_IInspectable *iface, IDispatcherQueue *queue, IInspectable *inspectable )
{
    struct typed_event_handler_dispatcher_queue *handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( iface );

    SetEvent( handler->event );
    return S_OK;
}

static const ITypedEventHandler_DispatcherQueue_IInspectableVtbl typed_event_handler_dispatcher_queue_vtbl =
{
    typed_event_handler_dispatcher_queue_QueryInterface,
    typed_event_handler_dispatcher_queue_AddRef,
    typed_event_handler_dispatcher_queue_Release,
    typed_event_handler_dispatcher_queue_Invoke,
};

static HRESULT create_typed_event_handler_dispatcher_queue( ITypedEventHandler_DispatcherQueue_IInspectable **handler )
{
    struct typed_event_handler_dispatcher_queue *impl;

    *handler = NULL;

    if (!(impl = calloc( 1, sizeof( *impl ) ))) return E_OUTOFMEMORY;

    impl->ITypedEventHandler_DispatcherQueue_IInspectable_iface.lpVtbl = &typed_event_handler_dispatcher_queue_vtbl;
    impl->ref = 1;
    impl->event = CreateEventW( NULL, TRUE, FALSE, NULL );

    *handler = &impl->ITypedEventHandler_DispatcherQueue_IInspectable_iface;
    return S_OK;
}

struct dispatcher_queue_handler
{
    IDispatcherQueueHandler IDispatcherQueueHandler_iface;
    LONG ref;

    HANDLE event;
};

static struct dispatcher_queue_handler *impl_from_IDispatcherQueueHandler( IDispatcherQueueHandler *iface )
{
    return CONTAINING_RECORD( iface, struct dispatcher_queue_handler, IDispatcherQueueHandler_iface );
}

static HRESULT WINAPI dispatcher_queue_handler_QueryInterface( IDispatcherQueueHandler *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IDispatcherQueueHandler ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IUnknown ))
    {
        *out = iface;
        IDispatcherQueueHandler_AddRef( iface );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI dispatcher_queue_handler_AddRef( IDispatcherQueueHandler *iface )
{
    struct dispatcher_queue_handler *handler = impl_from_IDispatcherQueueHandler( iface );
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI dispatcher_queue_handler_Release( IDispatcherQueueHandler *iface )
{
    struct dispatcher_queue_handler *handler = impl_from_IDispatcherQueueHandler( iface );
    ULONG ref = InterlockedDecrement( &handler->ref );

    if (!ref)
    {
        CloseHandle( handler->event );
        free( handler );
    }

    return ref;
}

static HRESULT WINAPI dispatcher_queue_handler_Invoke( IDispatcherQueueHandler *iface )
{
    struct dispatcher_queue_handler *handler = impl_from_IDispatcherQueueHandler( iface );
    DWORD ret;

    ret = WaitForSingleObject( handler->event, 5000 );
    ok( !ret, "Unexpected wait result %lu.\n", ret );

    return S_OK;
}

static const IDispatcherQueueHandlerVtbl dispatcher_queue_handler_vtbl =
{
    dispatcher_queue_handler_QueryInterface,
    dispatcher_queue_handler_AddRef,
    dispatcher_queue_handler_Release,
    dispatcher_queue_handler_Invoke,
};

static HRESULT create_dispatcher_queue_handler( IDispatcherQueueHandler **handler )
{
    struct dispatcher_queue_handler *impl;

    *handler = NULL;

    if (!(impl = calloc( 1, sizeof( *impl ) ))) return E_OUTOFMEMORY;

    impl->IDispatcherQueueHandler_iface.lpVtbl = &dispatcher_queue_handler_vtbl;
    impl->ref = 1;
    impl->event = CreateEventW( NULL, TRUE, FALSE, NULL );

    *handler = &impl->IDispatcherQueueHandler_iface;
    return S_OK;
}

#define wait_messages( a ) msg_wait_for_events_( __FILE__, __LINE__, 0, NULL, a )
#define msg_wait_for_events( a, b, c ) msg_wait_for_events_( __FILE__, __LINE__, a, b, c )
static DWORD msg_wait_for_events_( const char *file, int line, DWORD count, HANDLE *events, DWORD timeout )
{
    DWORD ret, end = GetTickCount() + min( timeout, 5000 );
    MSG msg;

    while ((ret = MsgWaitForMultipleObjects( count, events, FALSE, min( timeout, 5000 ), QS_ALLINPUT )) <= count)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        if (ret < count) return ret;
        if (timeout >= 5000) continue;
        if (end <= GetTickCount()) timeout = 0;
        else timeout = end - GetTickCount();
    }

    if (timeout >= 5000) ok_(file, line)( 0, "MsgWaitForMultipleObjects returned %#lx\n", ret );
    else ok_(file, line)( ret == WAIT_TIMEOUT, "MsgWaitForMultipleObjects returned %#lx\n", ret );
    return ret;
}

#define check_create_dispatcher_queue_controller( size, thread_type, apartment_type, expected_hr ) \
        check_create_dispatcher_queue_controller_( __LINE__, size, thread_type, apartment_type, expected_hr )
static void check_create_dispatcher_queue_controller_( unsigned int line, DWORD size, DISPATCHERQUEUE_THREAD_TYPE thread_type,
                                                       DISPATCHERQUEUE_THREAD_APARTMENTTYPE apartment_type, HRESULT expected_hr )
{
    ITypedEventHandler_DispatcherQueue_IInspectable *event_handler_iface = NULL;
    struct typed_event_handler_dispatcher_queue *event_handler = NULL;
    IDispatcherQueueController *dispatcher_queue_controller = NULL;
    struct dispatcher_queue_handler *queue_handler = NULL;
    IDispatcherQueueHandler *handler_iface = NULL;
    struct DispatcherQueueOptions options = { 0 };
    IDispatcherQueue2 *dispatcher_queue2 = NULL;
    IDispatcherQueue *dispatcher_queue = NULL;
    IAsyncAction *operation = NULL;
    IAsyncInfo *async_info = NULL;
    EventRegistrationToken token;
    AsyncStatus status;
    boolean result;
    HRESULT hr;
    DWORD ret;
    LONG ref;

    options.dwSize = size;
    options.threadType = thread_type;
    options.apartmentType = apartment_type;

    hr = CreateDispatcherQueueController( options, &dispatcher_queue_controller );
    ok_(__FILE__, line)( hr == expected_hr, "got CreateDispatcherQueueController hr %#lx.\n", hr );
    if (hr == E_INVALIDARG) return;

    hr = IDispatcherQueueController_get_DispatcherQueue( dispatcher_queue_controller, &dispatcher_queue );
    todo_wine
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueueController_get_DispatcherQueue hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    hr = IDispatcherQueue_QueryInterface( dispatcher_queue, &IID_IDispatcherQueue2, (void **)&dispatcher_queue2 );
    ok_(__FILE__, line)( hr == S_OK || broken(hr == E_NOINTERFACE) /* w1064v1809 */, "got IDispatcherQueue_QueryInterface hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IDispatcherQueue2_get_HasThreadAccess( dispatcher_queue2, &result );
        ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue2_get_HasThreadAccess hr %#lx.\n", hr );
        ok_(__FILE__, line)( result == (thread_type == DQTYPE_THREAD_CURRENT ? TRUE : FALSE), "got IDispatcherQueue2_get_HasThreadAccess result %d.\n", result );
        ref = IDispatcherQueue2_Release( dispatcher_queue2 );
        ok_(__FILE__, line)( ref == (thread_type == DQTYPE_THREAD_CURRENT ? 2 : 3), "got IDispatcherQueue2_Release ref %ld.\n", ref );
    }

    hr = create_dispatcher_queue_handler( &handler_iface );
    ok_(__FILE__, line)( hr == S_OK, "create_dispatcher_queue_handler failed, hr %#lx.\n", hr );
    queue_handler = impl_from_IDispatcherQueueHandler( handler_iface );

    hr = IDispatcherQueue_TryEnqueue( dispatcher_queue, handler_iface, &result );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue_TryEnqueue hr %#lx.\n", hr );
    ok_(__FILE__, line)( result == TRUE, "got IDispatcherQueue_TryEnqueue result %d.\n", result );

    hr = create_typed_event_handler_dispatcher_queue( &event_handler_iface );
    ok_(__FILE__, line)( hr == S_OK, "create_typed_event_handler_dispatcher_queue failed, hr %#lx.\n", hr );
    event_handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( event_handler_iface );

    hr = IDispatcherQueue_add_ShutdownCompleted( dispatcher_queue, event_handler_iface, &token );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue_add_ShutdownCompleted hr %#lx.\n", hr );
    hr = IDispatcherQueueController_ShutdownQueueAsync( dispatcher_queue_controller, &operation );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueueController_ShutdownQueueAsync hr %#lx.\n", hr );

    hr = IAsyncAction_QueryInterface( operation, &IID_IAsyncInfo, (void **)&async_info );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncAction_QueryInterface hr %#lx.\n", hr );

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncInfo_get_Status hr %#lx.\n", hr );
    ok_(__FILE__, line)( status == Started, "got IAsyncInfo_get_Status status %d.\n", status );

    /* shutdown waits for queued handlers */
    if (winetest_platform_is_wine) Sleep( 200 );
    ret = WaitForSingleObject( event_handler->event, 100 );
    todo_wine ok_(__FILE__, line)( ret == WAIT_TIMEOUT, "Unexpected wait result %lu.\n", ret );
    SetEvent( queue_handler->event );

    /* queue uses the message loop when dispatched on current thread */
    if (thread_type == DQTYPE_THREAD_CURRENT)
    {
        ret = WaitForSingleObject( event_handler->event, 100 );
        ok_(__FILE__, line)( ret == WAIT_TIMEOUT, "Unexpected wait result %lu.\n", ret );
        ret = msg_wait_for_events( 1, &event_handler->event, 5000 );
        ok_(__FILE__, line)( !ret, "Unexpected wait result %lu.\n", ret );
    }
    else
    {
        ret = WaitForSingleObject( event_handler->event, 5000 );
        ok_(__FILE__, line)( !ret, "Unexpected wait result %lu.\n", ret );
    }

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncInfo_get_Status hr %#lx.\n", hr );
    ok_(__FILE__, line)( status == Completed, "got IAsyncInfo_get_Status status %d.\n", status );

    hr = IAsyncInfo_Close( async_info );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncInfo_Close hr %#lx.\n", hr );
    ref = IAsyncInfo_Release( async_info );
    ok_(__FILE__, line)( ref == 2, "got IAsyncInfo_Release ref %ld.\n", ref );
    ref = IAsyncAction_Release( operation );
    ok_(__FILE__, line)( ref == 1, "got IAsyncAction_Release ref %ld.\n", ref );
    hr = IDispatcherQueue_remove_ShutdownCompleted( dispatcher_queue, token );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue_remove_ShutdownCompleted hr %#lx.\n", hr );

    ref = ITypedEventHandler_DispatcherQueue_IInspectable_Release( event_handler_iface );
    ok_(__FILE__, line)( ref == 0, "got ITypedEventHandler_DispatcherQueue_IInspectable_Release ref %ld.\n", ref );
    ref = IDispatcherQueueHandler_Release( handler_iface );
    ok_(__FILE__, line)( ref == 0, "got IDispatcherQueueHandler_Release ref %ld.\n", ref );
    IDispatcherQueue_Release( dispatcher_queue );
done:
    IDispatcherQueueController_Release( dispatcher_queue_controller );
}

static void test_CreateDispatcherQueueController(void)
{
    IDispatcherQueueController *dispatcher_queue_controller = (void *)0xdeadbeef;
    struct DispatcherQueueOptions options = { 0 };
    HRESULT hr;

    hr = CreateDispatcherQueueController( options, NULL );
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = CreateDispatcherQueueController( options, &dispatcher_queue_controller );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( dispatcher_queue_controller == (void *)0xdeadbeef, "got dispatcher_queue_controller %p.\n", dispatcher_queue_controller );

    /* Invalid args */

    check_create_dispatcher_queue_controller( 0,                                    0,                       DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    0,                       DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    0,                       DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_CURRENT,   DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_CURRENT,   DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_DEDICATED, DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_DEDICATED, DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_DEDICATED, DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0,                       DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0,                       DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0,                       DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0xdeadbeef,              DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0xdeadbeef,              DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0xdeadbeef,              DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ) - 1, DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ) + 1, DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, E_INVALIDARG );

    if (0) /* Silently crashes in Windows */
    {
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, 0xdeadbeef,     S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, DQTAT_COM_NONE, S_OK );
    }

    /* Valid args */

    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   0xdeadbeef,     S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   DQTAT_COM_ASTA, S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   DQTAT_COM_STA,  S_OK );

    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, DQTAT_COM_ASTA, S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, DQTAT_COM_STA,  S_OK );
}

static void test_DispatcherQueueController_Statics(void)
{
    static const WCHAR *dispatcher_queue_controller_statics_name = L"Windows.System.DispatcherQueueController";
    IDispatcherQueueControllerStatics *dispatcher_queue_controller_statics = (void *)0xdeadbeef;
    ITypedEventHandler_DispatcherQueue_IInspectable *event_handler_iface = (void *)0xdeadbeef;
    struct typed_event_handler_dispatcher_queue *event_handler = (void *)0xdeadbeef;
    IDispatcherQueueController *dispatcher_queue_controller = (void *)0xdeadbeef;
    struct dispatcher_queue_handler *queue_handler = (void *)0xdeadbeef;
    IDispatcherQueueHandler *handler_iface = (void *)0xdeadbeef;
    IDispatcherQueue2 *dispatcher_queue2 = (void *)0xdeadbeef;
    IDispatcherQueue *dispatcher_queue = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    IAsyncAction *operation = (void *)0xdeadbeef;
    IAsyncInfo *async_info = (void *)0xdeadbeef;
    EventRegistrationToken token;
    AsyncStatus status;
    HSTRING str = NULL;
    boolean result;
    HRESULT hr;
    DWORD ret;
    LONG ref;

    hr = WindowsCreateString( dispatcher_queue_controller_statics_name, wcslen( dispatcher_queue_controller_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( dispatcher_queue_controller_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IDispatcherQueueControllerStatics, (void **)&dispatcher_queue_controller_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueueControllerStatics_CreateOnDedicatedThread( dispatcher_queue_controller_statics, NULL );
    todo_wine
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueControllerStatics_CreateOnDedicatedThread( dispatcher_queue_controller_statics, &dispatcher_queue_controller );
    todo_wine
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    hr = IDispatcherQueueController_get_DispatcherQueue( dispatcher_queue_controller, NULL );
    todo_wine
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueController_get_DispatcherQueue( dispatcher_queue_controller, &dispatcher_queue );
    todo_wine
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( dispatcher_queue, &IID_IUnknown );
    check_interface( dispatcher_queue, &IID_IInspectable );
    check_interface( dispatcher_queue, &IID_IAgileObject );

    hr = create_dispatcher_queue_handler( &handler_iface );
    ok( hr == S_OK, "Unexpected hr %#lx.\n", hr );
    queue_handler = impl_from_IDispatcherQueueHandler( handler_iface );

    hr = IDispatcherQueue_TryEnqueue( dispatcher_queue, handler_iface, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( result == TRUE, "got result %d.\n", result );

    hr = IDispatcherQueue_QueryInterface( dispatcher_queue, &IID_IDispatcherQueue2, (void **)&dispatcher_queue2 );
    ok( hr == S_OK || broken(hr == E_NOINTERFACE) /* w1064v1809 */, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IDispatcherQueue2_get_HasThreadAccess( dispatcher_queue2, &result );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( result == FALSE, "got result %d.\n", result );
        ref = IDispatcherQueue2_Release( dispatcher_queue2 );
        ok( ref == 3, "got ref %ld.\n", ref );
    }

    hr = create_typed_event_handler_dispatcher_queue( &event_handler_iface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    event_handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( event_handler_iface );
    hr = IDispatcherQueue_add_ShutdownCompleted( dispatcher_queue, event_handler_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueueController_ShutdownQueueAsync( dispatcher_queue_controller, NULL );
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueController_ShutdownQueueAsync( dispatcher_queue_controller, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( operation, &IID_IInspectable );
    check_interface( operation, &IID_IAgileObject );
    check_interface( operation, &IID_IAsyncAction );

    hr = IAsyncAction_QueryInterface( operation, &IID_IAsyncInfo, (void **)&async_info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( status == Started, "got status %d.\n", status );

    /* shutdown waits for queued handlers */
    if (winetest_platform_is_wine) Sleep( 200 );
    ret = WaitForSingleObject( event_handler->event, 100 );
    todo_wine ok( ret == WAIT_TIMEOUT, "Unexpected wait result %lu.\n", ret );

    SetEvent( queue_handler->event );
    ret = WaitForSingleObject( event_handler->event, 5000 );
    ok( !ret, "Unexpected wait result %lu.\n", ret );

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( status == Completed, "got status %d.\n", status );

    hr = IAsyncInfo_Close( async_info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ref = IAsyncInfo_Release( async_info );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IAsyncAction_Release( operation );
    ok( ref == 1, "got ref %ld.\n", ref );
    hr = IDispatcherQueue_remove_ShutdownCompleted( dispatcher_queue, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueue_TryEnqueue( dispatcher_queue, handler_iface, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( result == FALSE, "got result %d.\n", result );

    ref = ITypedEventHandler_DispatcherQueue_IInspectable_Release( event_handler_iface );
    ok( ref == 0, "got ref %ld.\n", ref );
    ref = IDispatcherQueueHandler_Release( handler_iface );
    ok( ref == 0, "got ref %ld.\n", ref );
    IDispatcherQueue_Release( dispatcher_queue );
    IDispatcherQueueController_Release( dispatcher_queue_controller );
done:
    ref = IDispatcherQueueControllerStatics_Release( dispatcher_queue_controller_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

START_TEST(coremessaging)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_CreateDispatcherQueueController();
    test_DispatcherQueueController_Statics();
    test_CoreUICreate();

    RoUninitialize();
}
