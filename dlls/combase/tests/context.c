/* COM context callback tests
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#include "objbase.h"
#include "ctxtcall.h"
#include "wine/test.h"

struct callback_target
{
    IContextCallback *callback, *previous;
    ULONG_PTR token;
    DWORD sta_tid;
    LONG calls;
};

static HRESULT WINAPI check_context(ComCallData *data)
{
    struct callback_target *target = data->pUserDefined;
    ULONG_PTR token = 0;
    HRESULT hr;

    InterlockedIncrement(&target->calls);
    hr = CoGetContextToken(&token);
    ok(hr == S_OK, "CoGetContextToken returned %#lx.\n", hr);
    ok(token == target->token, "Got token %#Ix, expected %#Ix.\n", token, target->token);
    if (target->sta_tid)
        ok(GetCurrentThreadId() == target->sta_tid, "Callback ran on the wrong STA.\n");
    return S_FALSE;
}

static DWORD WINAPI call_from_thread(void *arg)
{
    struct callback_target *target = arg;
    ComCallData data = {0, 0, target};
    HRESULT hr;

    hr = CoInitializeEx(NULL, target->sta_tid ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %#lx.\n", hr);
    if (FAILED(hr)) return 0;

    hr = IContextCallback_ContextCallback(target->callback, check_context, &data, &IID_IContextCallback, 5, NULL);
    ok(hr == S_FALSE, "ContextCallback returned %#lx.\n", hr);
    ok(target->calls == 1, "Got %ld calls.\n", target->calls);

    if (target->previous)
    {
        hr = IContextCallback_ContextCallback(target->previous, check_context, &data, &IID_IContextCallback, 5, NULL);
        ok(hr == RPC_E_DISCONNECTED, "Previous context returned %#lx.\n", hr);
        ok(target->calls == 1, "Previous context dispatched a callback.\n");
        hr = IContextCallback_ContextCallback(target->callback, check_context, &data, &IID_IContextCallback, 5, NULL);
        ok(hr == S_FALSE, "Second live call returned %#lx.\n", hr);
        ok(target->calls == 2, "Got %ld calls.\n", target->calls);
    }
    CoUninitialize();
    return 0;
}

/* CoWaitForMultipleHandles would itself prepare the apartment for incoming calls. */
static void call_from_other_apartment(struct callback_target *target)
{
    DWORD start = GetTickCount(), elapsed, ret;
    HANDLE thread;
    MSG msg;

    thread = CreateThread(NULL, 0, call_from_thread, target, 0, NULL);
    ok(!!thread, "CreateThread failed, error %lu.\n", GetLastError());
    if (!thread) return;
    for (;;)
    {
        elapsed = GetTickCount() - start;
        ret = MsgWaitForMultipleObjectsEx(1, &thread, elapsed < 10000 ? 10000 - elapsed : 0,
                QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ret == WAIT_OBJECT_0) break;
        if (ret != WAIT_OBJECT_0 + 1 || elapsed >= 10000)
        {
            ok(0, "Waiting for callback failed, result %lu.\n", ret);
            ExitProcess(1);
        }
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    CloseHandle(thread);
}

static void test_first_callback(DWORD model)
{
    struct callback_target target = {0};
    HRESULT hr;

    hr = CoInitializeEx(NULL, model);
    ok(hr == S_OK, "CoInitializeEx returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    if (model == COINIT_APARTMENTTHREADED) target.sta_tid = GetCurrentThreadId();
    hr = CoGetObjectContext(&IID_IContextCallback, (void **)&target.callback);
    ok(hr == S_OK, "CoGetObjectContext returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = CoGetContextToken(&target.token);
        ok(hr == S_OK, "CoGetContextToken returned %#lx.\n", hr);
        hr = CoInitializeEx(NULL, model);
        ok(hr == S_FALSE, "Nested CoInitializeEx returned %#lx.\n", hr);
        if (SUCCEEDED(hr)) CoUninitialize();
        call_from_other_apartment(&target);
        IContextCallback_Release(target.callback);
    }
    CoUninitialize();
}

static void test_reinitialize_sta(void)
{
    struct callback_target target = {0};
    HRESULT hr;

    target.sta_tid = GetCurrentThreadId();
    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = CoGetObjectContext(&IID_IContextCallback, (void **)&target.previous);
    ok(hr == S_OK, "CoGetObjectContext returned %#lx.\n", hr);
    CoUninitialize();
    if (FAILED(hr)) return;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "Reinitialization returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = CoGetObjectContext(&IID_IContextCallback, (void **)&target.callback);
        ok(hr == S_OK, "CoGetObjectContext returned %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = CoGetContextToken(&target.token);
            ok(hr == S_OK, "CoGetContextToken returned %#lx.\n", hr);
            call_from_other_apartment(&target);
            IContextCallback_Release(target.callback);
        }
        CoUninitialize();
    }
    IContextCallback_Release(target.previous);
}

START_TEST(context)
{
    winetest_push_context("MTA");
    test_first_callback(COINIT_MULTITHREADED);
    winetest_pop_context();
    winetest_push_context("STA");
    test_first_callback(COINIT_APARTMENTTHREADED);
    test_reinitialize_sta();
    winetest_pop_context();
}
