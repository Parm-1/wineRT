/*
 * Copyright 2022 Nikolay Sivov for CodeWeavers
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

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "initguid.h"
#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_System_Threading
#include "windows.system.threading.h"

#include "wine/test.h"

#define check_interface(a, b, c) check_interface_(__LINE__, a, b, c)
static void check_interface_(unsigned int line, void *iface_ptr, REFIID iid, BOOL supported)
{
    IUnknown *iface = iface_ptr;
    HRESULT hr, expected_hr;
    IUnknown *unk;

    expected_hr = supported ? S_OK : E_NOINTERFACE;

    hr = IUnknown_QueryInterface(iface, iid, (void **)&unk);
    ok_(__FILE__, line)(hr == expected_hr, "Got hr %#lx, expected %#lx.\n", hr, expected_hr);
    if (SUCCEEDED(hr))
        IUnknown_Release(unk);
}

static const WCHAR *threadpool_class_name = L"Windows.System.Threading.ThreadPool";

static void test_interfaces(void)
{
    IThreadPoolStatics *threadpool_statics;
    IActivationFactory *factory;
    HSTRING classid;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "Unexpected hr %#lx.\n", hr);

    hr = WindowsCreateString(threadpool_class_name, wcslen(threadpool_class_name), &classid);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    hr = RoGetActivationFactory(classid, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "Unexpected hr %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(threadpool_class_name));
        return;
    }

    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IThreadPoolStatics, TRUE);

    hr = IActivationFactory_QueryInterface(factory, &IID_IThreadPoolStatics, (void **)&threadpool_statics);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    check_interface(threadpool_statics, &IID_IInspectable, TRUE);
    check_interface(threadpool_statics, &IID_IAgileObject, TRUE);

    IThreadPoolStatics_Release(threadpool_statics);
    IActivationFactory_Release(factory);
    WindowsDeleteString(classid);

    RoUninitialize();
}

struct work_item
{
    IWorkItemHandler IWorkItemHandler_iface;
    LONG refcount;
    HANDLE event;
};

static struct work_item * impl_from_IWorkItemHandler(IWorkItemHandler *iface)
{
    return CONTAINING_RECORD(iface, struct work_item, IWorkItemHandler_iface);
}

static HRESULT STDMETHODCALLTYPE work_item_QueryInterface(IWorkItemHandler *iface, REFIID riid, void **obj)
{
    if (IsEqualIID(riid, &IID_IWorkItemHandler)
        || IsEqualIID(riid, &IID_IUnknown))
    {
        *obj = iface;
        IWorkItemHandler_AddRef(iface);
        return S_OK;
    }

    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE work_item_AddRef(IWorkItemHandler *iface)
{
    struct work_item *item = impl_from_IWorkItemHandler(iface);
    return InterlockedIncrement(&item->refcount);
}

static ULONG STDMETHODCALLTYPE work_item_Release(IWorkItemHandler *iface)
{
    struct work_item *item = impl_from_IWorkItemHandler(iface);
    ULONG refcount = InterlockedDecrement(&item->refcount);

    if (!refcount)
    {
        CloseHandle(item->event);
        free(item);
    }

    return refcount;
}

static HRESULT STDMETHODCALLTYPE work_item_Invoke(IWorkItemHandler *iface, IAsyncAction *action)
{
    struct work_item *item = impl_from_IWorkItemHandler(iface);
    IAsyncActionCompletedHandler *handler;
    IAsyncInfo *async_info;
    AsyncStatus status;
    HRESULT hr;

    hr = IAsyncAction_QueryInterface(action, &IID_IAsyncInfo, (void **)&async_info);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = IAsyncInfo_get_Status(async_info, &status);
    todo_wine
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) ok(status == Started, "Unexpected status %d.\n", status);

    hr = IAsyncInfo_Cancel(async_info);
    todo_wine
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    IAsyncInfo_Release(async_info);

    hr = IAsyncAction_GetResults(action);
    todo_wine
    ok(hr == E_ILLEGAL_METHOD_CALL, "Unexpected hr %#lx.\n", hr);

    handler = (void *)0xdeadbeef;
    hr = IAsyncAction_get_Completed(action, &handler);
    todo_wine
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    todo_wine
    ok(!handler, "Unexpected pointer %p.\n", handler);

    hr = IAsyncAction_put_Completed(action, NULL);
    todo_wine
    ok(hr == E_POINTER, "Unexpected hr %#lx.\n", hr);

    SetEvent(item->event);

    return S_OK;
}

static const IWorkItemHandlerVtbl work_item_vtbl =
{
    work_item_QueryInterface,
    work_item_AddRef,
    work_item_Release,
    work_item_Invoke,
};

static HRESULT create_work_item(IWorkItemHandler **item)
{
    struct work_item *object;

    *item = NULL;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->IWorkItemHandler_iface.lpVtbl = &work_item_vtbl;
    object->refcount = 1;
    object->event = CreateEventW(NULL, FALSE, FALSE, NULL);

    *item = &object->IWorkItemHandler_iface;

    return S_OK;
}

static void test_RunAsync(void)
{
    IActivationFactory *factory = NULL;
    IThreadPoolStatics *threadpool_statics;
    IWorkItemHandler *item_iface;
    struct work_item *item;
    IAsyncAction *action;
    HSTRING classid;
    HRESULT hr;
    DWORD ret;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "Unexpected hr %#lx.\n", hr);

    hr = WindowsCreateString(threadpool_class_name, wcslen(threadpool_class_name), &classid);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    hr = RoGetActivationFactory(classid, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "Unexpected hr %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
        return;

    hr = IActivationFactory_QueryInterface(factory, &IID_IThreadPoolStatics, (void **)&threadpool_statics);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    hr = IThreadPoolStatics_RunAsync(threadpool_statics, NULL, &action);
    ok(hr == E_INVALIDARG, "Unexpected hr %#lx.\n", hr);

    hr = create_work_item(&item_iface);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    item = impl_from_IWorkItemHandler(item_iface);

    hr = IThreadPoolStatics_RunWithPriorityAsync(threadpool_statics, item_iface, WorkItemPriority_High + 1, &action);
    ok(hr == E_INVALIDARG, "Unexpected hr %#lx.\n", hr);

    hr = IThreadPoolStatics_RunAsync(threadpool_statics, item_iface, &action);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ret = WaitForSingleObject(item->event, 1000);
    ok(!ret, "Unexpected wait result %lu.\n", ret);

    check_interface(action, &IID_IAsyncAction, TRUE);
    check_interface(action, &IID_IAsyncInfo, TRUE);
    check_interface(action, &IID_IInspectable, TRUE);

    IAsyncAction_Release(action);

    hr = IThreadPoolStatics_RunWithPriorityAsync(threadpool_statics, item_iface, WorkItemPriority_Normal, &action);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ret = WaitForSingleObject(item->event, 1000);
    ok(!ret, "Unexpected wait result %lu.\n", ret);
    IAsyncAction_Release(action);

    hr = IThreadPoolStatics_RunWithPriorityAndOptionsAsync(threadpool_statics, item_iface, WorkItemPriority_Normal,
            WorkItemOptions_TimeSliced, &action);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ret = WaitForSingleObject(item->event, 1000);
    ok(!ret, "Unexpected wait result %lu.\n", ret);
    IAsyncAction_Release(action);

    hr = IThreadPoolStatics_RunWithPriorityAndOptionsAsync(threadpool_statics, item_iface, WorkItemPriority_Low,
            WorkItemOptions_TimeSliced, &action);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ret = WaitForSingleObject(item->event, 1000);
    ok(!ret, "Unexpected wait result %lu.\n", ret);
    IAsyncAction_Release(action);

    hr = IThreadPoolStatics_RunWithPriorityAndOptionsAsync(threadpool_statics, item_iface, WorkItemPriority_High,
            WorkItemOptions_TimeSliced, &action);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ret = WaitForSingleObject(item->event, 1000);
    ok(!ret, "Unexpected wait result %lu.\n", ret);
    IAsyncAction_Release(action);

    IWorkItemHandler_Release(item_iface);

    IThreadPoolStatics_Release(threadpool_statics);
    IActivationFactory_Release(factory);

    WindowsDeleteString(classid);

    RoUninitialize();
}

struct timer_handler
{
    ITimerElapsedHandler ITimerElapsedHandler_iface;
    ITimerDestroyedHandler ITimerDestroyedHandler_iface;
    LONG refcount;
    LONG elapsed_count;
    LONG destroyed_count;
    LONG active;
    LONG max_active;
    LONG elapsed_tail;
    LONG destroyed_active;
    LONG destroyed_tail;
    LONG errors;
    BOOL block;
    BOOL cancel_from_elapsed;
    HRESULT cancel_hr;
    void *volatile expected_timer;
    HANDLE elapsed_event;
    HANDLE resume_event;
    HANDLE destroyed_event;
    HANDLE delegates_released;
};

static struct timer_handler *impl_from_ITimerElapsedHandler(ITimerElapsedHandler *iface)
{
    return CONTAINING_RECORD(iface, struct timer_handler, ITimerElapsedHandler_iface);
}

static struct timer_handler *impl_from_ITimerDestroyedHandler(ITimerDestroyedHandler *iface)
{
    return CONTAINING_RECORD(iface, struct timer_handler, ITimerDestroyedHandler_iface);
}

static ULONG timer_handler_addref(struct timer_handler *handler)
{
    ULONG refcount = InterlockedIncrement(&handler->refcount);

    if (refcount == 2)
        ResetEvent(handler->delegates_released);

    return refcount;
}

static ULONG timer_handler_release(struct timer_handler *handler)
{
    ULONG refcount = InterlockedDecrement(&handler->refcount);

    if (refcount == 1)
        SetEvent(handler->delegates_released);

    return refcount;
}

static HRESULT timer_handler_QueryInterface(struct timer_handler *handler, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;

    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IAgileObject) ||
        IsEqualIID(iid, &IID_ITimerElapsedHandler))
        *out = &handler->ITimerElapsedHandler_iface;
    else if (IsEqualIID(iid, &IID_ITimerDestroyedHandler))
        *out = &handler->ITimerDestroyedHandler_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }

    timer_handler_addref(handler);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE timer_elapsed_QueryInterface(ITimerElapsedHandler *iface, REFIID iid, void **out)
{
    return timer_handler_QueryInterface(impl_from_ITimerElapsedHandler(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE timer_elapsed_AddRef(ITimerElapsedHandler *iface)
{
    return timer_handler_addref(impl_from_ITimerElapsedHandler(iface));
}

static ULONG STDMETHODCALLTYPE timer_elapsed_Release(ITimerElapsedHandler *iface)
{
    return timer_handler_release(impl_from_ITimerElapsedHandler(iface));
}

static HRESULT STDMETHODCALLTYPE timer_elapsed_Invoke(ITimerElapsedHandler *iface, IThreadPoolTimer *timer)
{
    struct timer_handler *handler = impl_from_ITimerElapsedHandler(iface);
    IThreadPoolTimer *expected;
    LONG active, maximum;

    active = InterlockedIncrement(&handler->active);
    do
        maximum = InterlockedCompareExchange(&handler->max_active, 0, 0);
    while (active > maximum &&
            InterlockedCompareExchange(&handler->max_active, active, maximum) != maximum);

    InterlockedIncrement(&handler->elapsed_count);
    expected = InterlockedCompareExchangePointer(&handler->expected_timer, NULL, NULL);
    if (expected && timer != expected)
        InterlockedIncrement(&handler->errors);
    SetEvent(handler->elapsed_event);

    if (handler->block && WaitForSingleObject(handler->resume_event, 5000) != WAIT_OBJECT_0)
        InterlockedIncrement(&handler->errors);
    if (handler->cancel_from_elapsed)
        handler->cancel_hr = IThreadPoolTimer_Cancel(timer);

    InterlockedIncrement(&handler->elapsed_tail);
    InterlockedDecrement(&handler->active);
    return S_OK;
}

static const ITimerElapsedHandlerVtbl timer_elapsed_vtbl =
{
    timer_elapsed_QueryInterface,
    timer_elapsed_AddRef,
    timer_elapsed_Release,
    timer_elapsed_Invoke,
};

static HRESULT STDMETHODCALLTYPE timer_destroyed_QueryInterface(ITimerDestroyedHandler *iface,
        REFIID iid, void **out)
{
    return timer_handler_QueryInterface(impl_from_ITimerDestroyedHandler(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE timer_destroyed_AddRef(ITimerDestroyedHandler *iface)
{
    return timer_handler_addref(impl_from_ITimerDestroyedHandler(iface));
}

static ULONG STDMETHODCALLTYPE timer_destroyed_Release(ITimerDestroyedHandler *iface)
{
    return timer_handler_release(impl_from_ITimerDestroyedHandler(iface));
}

static HRESULT STDMETHODCALLTYPE timer_destroyed_Invoke(ITimerDestroyedHandler *iface, IThreadPoolTimer *timer)
{
    struct timer_handler *handler = impl_from_ITimerDestroyedHandler(iface);
    IThreadPoolTimer *expected;

    expected = InterlockedCompareExchangePointer(&handler->expected_timer, NULL, NULL);
    if (expected && timer != expected)
        InterlockedIncrement(&handler->errors);
    handler->destroyed_active = InterlockedCompareExchange(&handler->active, 0, 0);
    handler->destroyed_tail = InterlockedCompareExchange(&handler->elapsed_tail, 0, 0);
    InterlockedIncrement(&handler->destroyed_count);
    SetEvent(handler->destroyed_event);
    return S_OK;
}

static const ITimerDestroyedHandlerVtbl timer_destroyed_vtbl =
{
    timer_destroyed_QueryInterface,
    timer_destroyed_AddRef,
    timer_destroyed_Release,
    timer_destroyed_Invoke,
};

static struct timer_handler *timer_handler_create(void)
{
    struct timer_handler *handler;

    if (!(handler = calloc(1, sizeof(*handler))))
        return NULL;

    handler->ITimerElapsedHandler_iface.lpVtbl = &timer_elapsed_vtbl;
    handler->ITimerDestroyedHandler_iface.lpVtbl = &timer_destroyed_vtbl;
    handler->refcount = 1;
    handler->elapsed_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    handler->resume_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    handler->destroyed_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    handler->delegates_released = CreateEventW(NULL, TRUE, TRUE, NULL);
    if (!handler->elapsed_event || !handler->resume_event || !handler->destroyed_event ||
        !handler->delegates_released)
    {
        if (handler->elapsed_event) CloseHandle(handler->elapsed_event);
        if (handler->resume_event) CloseHandle(handler->resume_event);
        if (handler->destroyed_event) CloseHandle(handler->destroyed_event);
        if (handler->delegates_released) CloseHandle(handler->delegates_released);
        free(handler);
        return NULL;
    }

    return handler;
}

static void timer_handler_destroy(struct timer_handler *handler)
{
    DWORD result;

    if (!handler)
        return;

    result = WaitForSingleObject(handler->delegates_released, 3000);
    ok(result == WAIT_OBJECT_0, "Delegate wait returned %lu.\n", result);
    ok(handler->refcount == 1, "Unexpected refcount %ld.\n", handler->refcount);
    ok(!handler->active, "Unexpected active callback count %ld.\n", handler->active);
    if (result != WAIT_OBJECT_0 || handler->refcount != 1 || handler->active)
        return;

    CloseHandle(handler->elapsed_event);
    CloseHandle(handler->resume_event);
    CloseHandle(handler->destroyed_event);
    CloseHandle(handler->delegates_released);
    free(handler);
}

static IThreadPoolTimerStatics *get_timer_statics(void)
{
    static const WCHAR class_name[] = L"Windows.System.Threading.ThreadPoolTimer";
    IThreadPoolTimerStatics *statics = NULL;
    HSTRING classid;
    HRESULT hr;

    hr = WindowsCreateString(class_name, ARRAY_SIZE(class_name) - 1, &classid);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        return NULL;

    hr = RoGetActivationFactory(classid, &IID_IThreadPoolTimerStatics, (void **)&statics);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "Unexpected hr %#lx.\n", hr);
    WindowsDeleteString(classid);

    return statics;
}

static void test_timer_metadata(IThreadPoolTimerStatics *statics, IThreadPoolTimer *timer)
{
    static const WCHAR class_name[] = L"Windows.System.Threading.ThreadPoolTimer";
    static const IID expected_factory_iids[] = {IID_IActivationFactory, IID_IThreadPoolTimerStatics};
    static const IID expected_timer_iids[] = {IID_IThreadPoolTimer, IID_IWeakReferenceSource};
    TrustLevel trust = FullTrust;
    IActivationFactory *factory = NULL;
    HSTRING name = NULL;
    IID *iids = NULL;
    ULONG count = 0;
    HRESULT hr;

    check_interface(statics, &IID_IInspectable, TRUE);
    check_interface(statics, &IID_IAgileObject, TRUE);
    check_interface(statics, &IID_IActivationFactory, TRUE);

    hr = IThreadPoolTimerStatics_QueryInterface(statics, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
        return;
    hr = IActivationFactory_GetIids(factory, &count, &iids);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(count == ARRAY_SIZE(expected_factory_iids), "Unexpected IID count %lu.\n", count);
    if (hr == S_OK && count == ARRAY_SIZE(expected_factory_iids) && iids)
    {
        ok(IsEqualIID(&iids[0], &expected_factory_iids[0]), "Unexpected first factory IID.\n");
        ok(IsEqualIID(&iids[1], &expected_factory_iids[1]), "Unexpected second factory IID.\n");
    }
    CoTaskMemFree(iids);
    iids = NULL;
    count = 0;
    hr = IActivationFactory_GetRuntimeClassName(factory, &name);
    ok(hr == E_ILLEGAL_METHOD_CALL, "Unexpected hr %#lx.\n", hr);
    ok(!name, "Unexpected class name.\n");
    WindowsDeleteString(name);
    name = NULL;
    hr = IActivationFactory_GetTrustLevel(factory, &trust);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(trust == BaseTrust, "Unexpected trust level %u.\n", trust);
    IActivationFactory_Release(factory);

    check_interface(timer, &IID_IInspectable, TRUE);
    check_interface(timer, &IID_IAgileObject, TRUE);
    check_interface(timer, &IID_IWeakReferenceSource, TRUE);
    hr = IThreadPoolTimer_GetIids(timer, &count, &iids);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(count == ARRAY_SIZE(expected_timer_iids), "Unexpected IID count %lu.\n", count);
    if (hr == S_OK && count == ARRAY_SIZE(expected_timer_iids) && iids)
    {
        ok(IsEqualIID(&iids[0], &expected_timer_iids[0]), "Unexpected first timer IID.\n");
        ok(IsEqualIID(&iids[1], &expected_timer_iids[1]), "Unexpected second timer IID.\n");
    }
    CoTaskMemFree(iids);
    iids = NULL;
    hr = IThreadPoolTimer_GetRuntimeClassName(timer, &name);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(name && !wcscmp(WindowsGetStringRawBuffer(name, NULL), class_name), "Unexpected class name.\n");
    WindowsDeleteString(name);
    trust = FullTrust;
    hr = IThreadPoolTimer_GetTrustLevel(timer, &trust);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(trust == BaseTrust, "Unexpected trust level %u.\n", trust);
}

static void test_timer_one_shot(IThreadPoolTimerStatics *statics)
{
    struct timer_handler *handler = timer_handler_create();
    IWeakReferenceSource *weak_source = NULL;
    IThreadPoolTimer *timer;
    IInspectable *resolved = NULL;
    IWeakReference *weak = NULL;
    TimeSpan value, period = {-1}, delay = {-1};
    DWORD result, start;
    HRESULT hr;

    ok(!!handler, "Failed to create handler.\n");
    if (!handler)
        return;

    value.Duration = 500000;
    hr = IThreadPoolTimerStatics_CreateTimerWithCompletion(statics,
            &handler->ITimerElapsedHandler_iface, value,
            &handler->ITimerDestroyedHandler_iface, &timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        timer_handler_destroy(handler);
        return;
    }
    InterlockedExchangePointer(&handler->expected_timer, timer);

    test_timer_metadata(statics, timer);
    hr = IThreadPoolTimer_get_Period(timer, &period);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(!period.Duration, "Unexpected period %s.\n", wine_dbgstr_longlong(period.Duration));
    hr = IThreadPoolTimer_get_Delay(timer, &delay);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(delay.Duration == value.Duration, "Unexpected delay %s.\n", wine_dbgstr_longlong(delay.Duration));

    hr = IThreadPoolTimer_QueryInterface(timer, &IID_IWeakReferenceSource, (void **)&weak_source);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IWeakReferenceSource_GetWeakReference(weak_source, &weak);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        IWeakReferenceSource_Release(weak_source);
    }

    if (weak)
    {
        hr = IWeakReference_Resolve(weak, &IID_IThreadPoolTimer, &resolved);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        ok(!!resolved, "Expected a live weak reference.\n");
        if (resolved) IInspectable_Release(resolved);
    }

    result = WaitForSingleObject(handler->elapsed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Elapsed wait returned %lu.\n", result);
    result = WaitForSingleObject(handler->destroyed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Destroyed wait returned %lu.\n", result);
    ok(handler->elapsed_count == 1, "Unexpected elapsed count %ld.\n", handler->elapsed_count);
    ok(handler->elapsed_tail == 1, "Unexpected elapsed tail %ld.\n", handler->elapsed_tail);
    ok(handler->destroyed_count == 1, "Unexpected destroyed count %ld.\n", handler->destroyed_count);
    ok(!handler->destroyed_active, "Unexpected active count %ld.\n", handler->destroyed_active);
    ok(handler->destroyed_tail == 1, "Unexpected destroyed tail %ld.\n", handler->destroyed_tail);
    ok(!handler->errors, "Unexpected handler errors %ld.\n", handler->errors);
    hr = IThreadPoolTimer_Cancel(timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IThreadPoolTimer_Release(timer);

    result = WaitForSingleObject(handler->delegates_released, 3000);
    ok(result == WAIT_OBJECT_0, "Delegate wait returned %lu.\n", result);
    if (weak)
    {
        start = GetTickCount();
        do
        {
            resolved = (IInspectable *)0xdeadbeef;
            hr = IWeakReference_Resolve(weak, &IID_IThreadPoolTimer, &resolved);
            ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
            if (FAILED(hr) || !resolved)
                break;
            IInspectable_Release(resolved);
            Sleep(1);
        } while (GetTickCount() - start < 3000);
        ok(!resolved, "Unexpected resolved object %p.\n", resolved);
        IWeakReference_Release(weak);
    }
    timer_handler_destroy(handler);
}

static void test_timer_cancel_and_reentrancy(IThreadPoolTimerStatics *statics)
{
    struct timer_handler *handler;
    IThreadPoolTimer *timer;
    TimeSpan delay = {500000};
    DWORD result;
    HRESULT hr;

    handler = timer_handler_create();
    ok(!!handler, "Failed to create handler.\n");
    if (!handler)
        return;
    handler->block = TRUE;
    hr = IThreadPoolTimerStatics_CreateTimerWithCompletion(statics,
            &handler->ITimerElapsedHandler_iface, delay,
            &handler->ITimerDestroyedHandler_iface, &timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        timer_handler_destroy(handler);
        return;
    }
    InterlockedExchangePointer(&handler->expected_timer, timer);
    result = WaitForSingleObject(handler->elapsed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Elapsed wait returned %lu.\n", result);
    hr = IThreadPoolTimer_Cancel(timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    result = WaitForSingleObject(handler->destroyed_event, 0);
    ok(result == WAIT_TIMEOUT, "Destroyed handler ran before elapsed handler returned.\n");
    SetEvent(handler->resume_event);
    result = WaitForSingleObject(handler->destroyed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Destroyed wait returned %lu.\n", result);
    ok(handler->elapsed_count == 1, "Unexpected elapsed count %ld.\n", handler->elapsed_count);
    ok(handler->elapsed_tail == 1, "Unexpected elapsed tail %ld.\n", handler->elapsed_tail);
    ok(handler->destroyed_count == 1, "Unexpected destroyed count %ld.\n", handler->destroyed_count);
    ok(!handler->destroyed_active, "Unexpected active count %ld.\n", handler->destroyed_active);
    ok(handler->destroyed_tail == 1, "Unexpected destroyed tail %ld.\n", handler->destroyed_tail);
    ok(!handler->errors, "Unexpected handler errors %ld.\n", handler->errors);
    IThreadPoolTimer_Release(timer);
    timer_handler_destroy(handler);

    handler = timer_handler_create();
    ok(!!handler, "Failed to create handler.\n");
    if (!handler)
        return;
    handler->cancel_from_elapsed = TRUE;
    handler->cancel_hr = E_FAIL;
    hr = IThreadPoolTimerStatics_CreateTimerWithCompletion(statics,
            &handler->ITimerElapsedHandler_iface, delay,
            &handler->ITimerDestroyedHandler_iface, &timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        timer_handler_destroy(handler);
        return;
    }
    InterlockedExchangePointer(&handler->expected_timer, timer);
    result = WaitForSingleObject(handler->destroyed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Destroyed wait returned %lu.\n", result);
    ok(handler->cancel_hr == S_OK, "Unexpected cancel hr %#lx.\n", handler->cancel_hr);
    ok(handler->elapsed_count == 1, "Unexpected elapsed count %ld.\n", handler->elapsed_count);
    ok(handler->elapsed_tail == 1, "Unexpected elapsed tail %ld.\n", handler->elapsed_tail);
    ok(handler->destroyed_count == 1, "Unexpected destroyed count %ld.\n", handler->destroyed_count);
    ok(!handler->destroyed_active, "Unexpected active count %ld.\n", handler->destroyed_active);
    ok(handler->destroyed_tail == 1, "Unexpected destroyed tail %ld.\n", handler->destroyed_tail);
    ok(!handler->errors, "Unexpected handler errors %ld.\n", handler->errors);
    IThreadPoolTimer_Release(timer);
    timer_handler_destroy(handler);
}

static void test_timer_periodic(IThreadPoolTimerStatics *statics)
{
    struct timer_handler *handler = timer_handler_create();
    IThreadPoolTimer *timer;
    TimeSpan value, period = {-1}, delay = {-1};
    LONG count;
    DWORD result, start;
    HRESULT hr;

    ok(!!handler, "Failed to create handler.\n");
    if (!handler)
        return;

    value.Duration = 200000;
    hr = IThreadPoolTimerStatics_CreatePeriodicTimerWithCompletion(statics,
            &handler->ITimerElapsedHandler_iface, value,
            &handler->ITimerDestroyedHandler_iface, &timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        timer_handler_destroy(handler);
        return;
    }
    InterlockedExchangePointer(&handler->expected_timer, timer);
    hr = IThreadPoolTimer_get_Period(timer, &period);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(period.Duration == value.Duration, "Unexpected period %s.\n", wine_dbgstr_longlong(period.Duration));
    hr = IThreadPoolTimer_get_Delay(timer, &delay);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(delay.Duration == value.Duration, "Unexpected delay %s.\n", wine_dbgstr_longlong(delay.Duration));

    start = GetTickCount();
    while (InterlockedCompareExchange(&handler->elapsed_count, 0, 0) < 3 && GetTickCount() - start < 3000)
        WaitForSingleObject(handler->elapsed_event, 100);
    ok(handler->elapsed_count >= 3, "Unexpected elapsed count %ld.\n", handler->elapsed_count);
    hr = IThreadPoolTimer_Cancel(timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    result = WaitForSingleObject(handler->destroyed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Destroyed wait returned %lu.\n", result);
    count = handler->elapsed_count;
    Sleep(100);
    ok(handler->elapsed_count == count, "Elapsed count changed from %ld to %ld.\n",
            count, handler->elapsed_count);
    ok(handler->elapsed_tail == count, "Unexpected elapsed tail %ld.\n", handler->elapsed_tail);
    ok(handler->destroyed_count == 1, "Unexpected destroyed count %ld.\n", handler->destroyed_count);
    ok(!handler->destroyed_active, "Unexpected active count %ld.\n", handler->destroyed_active);
    ok(handler->destroyed_tail == count, "Unexpected destroyed tail %ld.\n", handler->destroyed_tail);
    ok(!handler->errors, "Unexpected handler errors %ld.\n", handler->errors);
    IThreadPoolTimer_Release(timer);
    timer_handler_destroy(handler);
}

static void test_timer_release_and_short_period(IThreadPoolTimerStatics *statics)
{
    struct timer_handler *handler;
    IThreadPoolTimer *timer;
    TimeSpan value;
    DWORD result;
    HRESULT hr;

    handler = timer_handler_create();
    ok(!!handler, "Failed to create handler.\n");
    if (!handler)
        return;
    value.Duration = 500000;
    hr = IThreadPoolTimerStatics_CreateTimer(statics, &handler->ITimerElapsedHandler_iface, value, &timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        timer_handler_destroy(handler);
        return;
    }
    InterlockedExchangePointer(&handler->expected_timer, timer);
    IThreadPoolTimer_Release(timer);
    result = WaitForSingleObject(handler->elapsed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Elapsed wait returned %lu.\n", result);
    result = WaitForSingleObject(handler->delegates_released, 3000);
    ok(result == WAIT_OBJECT_0, "Delegate wait returned %lu.\n", result);
    ok(handler->elapsed_count == 1, "Unexpected elapsed count %ld.\n", handler->elapsed_count);
    ok(handler->elapsed_tail == 1, "Unexpected elapsed tail %ld.\n", handler->elapsed_tail);
    ok(!handler->destroyed_count, "Unexpected destroyed count %ld.\n", handler->destroyed_count);
    ok(!handler->errors, "Unexpected handler errors %ld.\n", handler->errors);
    timer_handler_destroy(handler);

    handler = timer_handler_create();
    ok(!!handler, "Failed to create handler.\n");
    if (!handler)
        return;
    value.Duration = 5000;
    hr = IThreadPoolTimerStatics_CreatePeriodicTimerWithCompletion(statics,
            &handler->ITimerElapsedHandler_iface, value,
            &handler->ITimerDestroyedHandler_iface, &timer);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        timer_handler_destroy(handler);
        return;
    }
    InterlockedExchangePointer(&handler->expected_timer, timer);
    result = WaitForSingleObject(handler->destroyed_event, 3000);
    ok(result == WAIT_OBJECT_0, "Destroyed wait returned %lu.\n", result);
    ok(handler->elapsed_count == 1, "Unexpected elapsed count %ld.\n", handler->elapsed_count);
    ok(handler->elapsed_tail == 1, "Unexpected elapsed tail %ld.\n", handler->elapsed_tail);
    ok(handler->destroyed_count == 1, "Unexpected destroyed count %ld.\n", handler->destroyed_count);
    ok(!handler->destroyed_active, "Unexpected active count %ld.\n", handler->destroyed_active);
    ok(handler->destroyed_tail == 1, "Unexpected destroyed tail %ld.\n", handler->destroyed_tail);
    ok(!handler->errors, "Unexpected handler errors %ld.\n", handler->errors);
    IThreadPoolTimer_Release(timer);
    timer_handler_destroy(handler);
}

static void test_ThreadPoolTimer(void)
{
    IThreadPoolTimerStatics *statics;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "Unexpected hr %#lx.\n", hr);

    statics = get_timer_statics();
    if (statics)
    {
        test_timer_one_shot(statics);
        test_timer_cancel_and_reentrancy(statics);
        test_timer_periodic(statics);
        test_timer_release_and_short_period(statics);
        IThreadPoolTimerStatics_Release(statics);
    }

    RoUninitialize();
}

START_TEST(threadpool)
{
    test_interfaces();
    test_RunAsync();
    test_ThreadPoolTimer();
}
