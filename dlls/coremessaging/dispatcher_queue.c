/*
 * Thread-owned dispatcher queues.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include <stdlib.h>

#include "private.h"
#include "winuser.h"
#include "objbase.h"

WINE_DEFAULT_DEBUG_CHANNEL(messaging);

#define DISPATCH_WORK (WM_APP + 0x371)

struct queue_work
{
    struct queue_work *next;
    IDispatcherQueueHandler *callback;
    INT priority;
};

struct dispatcher_queue
{
    IDispatcherQueue IDispatcherQueue_iface;
    IDispatcherQueue2 IDispatcherQueue2_iface;
    LONG ref;
    struct dispatcher_queue *next;
    struct queue_work *work;
    HWND window;
    DWORD thread_id;
    HANDLE thread, stopped;
    BOOL closing, closed, dispatching, drained;
};

static SRWLOCK queues_lock = SRWLOCK_INIT;
static struct dispatcher_queue *queues;
static INIT_ONCE queue_class_once = INIT_ONCE_STATIC_INIT;
static HMODULE queue_module;

static struct dispatcher_queue *queue_from_iface(IDispatcherQueue *iface)
{
    return CONTAINING_RECORD(iface, struct dispatcher_queue, IDispatcherQueue_iface);
}

static void release_work(struct queue_work *work)
{
    while (work)
    {
        struct queue_work *next = work->next;
        IDispatcherQueueHandler_Release(work->callback);
        free(work);
        work = next;
    }
}

static ULONG WINAPI queue_AddRef(IDispatcherQueue *iface)
{
    struct dispatcher_queue *impl = queue_from_iface(iface);
    ULONG ref;
    AcquireSRWLockExclusive(&queues_lock);
    ref = ++impl->ref;
    ReleaseSRWLockExclusive(&queues_lock);
    return ref;
}

static ULONG WINAPI queue_Release(IDispatcherQueue *iface)
{
    struct dispatcher_queue *impl = queue_from_iface(iface), **cursor;
    ULONG ref;

    AcquireSRWLockExclusive(&queues_lock);
    ref = --impl->ref;
    if (!ref)
    {
        for (cursor = &queues; *cursor && *cursor != impl; cursor = &(*cursor)->next) {}
        if (*cursor) *cursor = impl->next;
        impl->closed = TRUE;
    }
    ReleaseSRWLockExclusive(&queues_lock);
    if (!ref)
    {
        /* The window keeps no object pointer. After unlink, late messages cannot acquire it. */
        if (impl->window)
        {
            if (impl->thread_id == GetCurrentThreadId()) DestroyWindow(impl->window);
            else PostMessageW(impl->window, WM_CLOSE, 0, 0);
        }
        release_work(impl->work);
        CloseHandle(impl->thread);
        CloseHandle(impl->stopped);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI queue_QueryInterface(IDispatcherQueue *iface, REFIID iid, void **out)
{
    struct dispatcher_queue *impl = queue_from_iface(iface);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable)
            || IsEqualIID(iid, &IID_IAgileObject) || IsEqualIID(iid, &IID_IDispatcherQueue))
        *out = &impl->IDispatcherQueue_iface;
    else if (IsEqualIID(iid, &IID_IDispatcherQueue2))
        *out = &impl->IDispatcherQueue2_iface;
    else return E_NOINTERFACE;
    queue_AddRef(iface);
    return S_OK;
}

static HRESULT WINAPI queue_GetIids(IDispatcherQueue *iface, ULONG *count, IID **iids)
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = CoTaskMemAlloc(2 * sizeof(**iids));
    if (!*iids) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IDispatcherQueue;
    (*iids)[1] = IID_IDispatcherQueue2;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI queue_GetRuntimeClassName(IDispatcherQueue *iface, HSTRING *name)
{
    static const WCHAR value[] = L"Windows.System.DispatcherQueue";
    if (!name) return E_POINTER;
    return WindowsCreateString(value, ARRAY_SIZE(value) - 1, name);
}

static HRESULT WINAPI queue_GetTrustLevel(IDispatcherQueue *iface, TrustLevel *level)
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI queue_CreateTimer(IDispatcherQueue *iface, IDispatcherQueueTimer **timer)
{
    if (!timer) return E_POINTER;
    *timer = NULL;
    FIXME("DispatcherQueue timers are not implemented.\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI queue_TryEnqueueWithPriority(IDispatcherQueue *iface, DispatcherQueuePriority priority,
        IDispatcherQueueHandler *callback, boolean *accepted)
{
    struct dispatcher_queue *impl = queue_from_iface(iface);
    struct queue_work *work, **cursor;
    HRESULT hr = S_OK;

    if (!accepted) return E_POINTER;
    *accepted = FALSE;
    if (!callback || (priority != -10 && priority != 0 && priority != 10)) return E_INVALIDARG;
    if (!(work = malloc(sizeof(*work)))) return E_OUTOFMEMORY;
    work->callback = callback;
    work->priority = priority;
    IDispatcherQueueHandler_AddRef(callback);

    AcquireSRWLockExclusive(&queues_lock);
    if (!impl->closing && !impl->closed && impl->window
            && WaitForSingleObject(impl->thread, 0) == WAIT_TIMEOUT)
    {
        for (cursor = &impl->work; *cursor && (*cursor)->priority >= priority; cursor = &(*cursor)->next) {}
        work->next = *cursor;
        *cursor = work;
        if (PostMessageW(impl->window, DISPATCH_WORK, 0, 0))
        {
            *accepted = TRUE;
            work = NULL;
        }
        else
        {
            *cursor = work->next;
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }
    ReleaseSRWLockExclusive(&queues_lock);
    if (work)
    {
        IDispatcherQueueHandler_Release(work->callback);
        free(work);
    }
    return hr;
}

static HRESULT WINAPI queue_TryEnqueue(IDispatcherQueue *iface, IDispatcherQueueHandler *callback, boolean *accepted)
{
    return queue_TryEnqueueWithPriority(iface, 0, callback, accepted);
}

static HRESULT WINAPI queue_add_ShutdownStarting(IDispatcherQueue *iface,
        ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs *handler, EventRegistrationToken *token)
{
    FIXME("DispatcherQueue shutdown events are not implemented.\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI queue_remove_ShutdownStarting(IDispatcherQueue *iface, EventRegistrationToken token)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI queue_add_ShutdownCompleted(IDispatcherQueue *iface,
        ITypedEventHandler_DispatcherQueue_IInspectable *handler, EventRegistrationToken *token)
{
    FIXME("DispatcherQueue shutdown events are not implemented.\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI queue_remove_ShutdownCompleted(IDispatcherQueue *iface, EventRegistrationToken token)
{
    return E_NOTIMPL;
}

static const struct IDispatcherQueueVtbl queue_vtbl =
{
    queue_QueryInterface, queue_AddRef, queue_Release,
    queue_GetIids, queue_GetRuntimeClassName, queue_GetTrustLevel,
    queue_CreateTimer, queue_TryEnqueue, queue_TryEnqueueWithPriority,
    queue_add_ShutdownStarting, queue_remove_ShutdownStarting,
    queue_add_ShutdownCompleted, queue_remove_ShutdownCompleted
};

DEFINE_IINSPECTABLE(queue2, IDispatcherQueue2, struct dispatcher_queue, IDispatcherQueue_iface)

static HRESULT WINAPI queue2_get_HasThreadAccess(IDispatcherQueue2 *iface, boolean *value)
{
    struct dispatcher_queue *impl = impl_from_IDispatcherQueue2(iface);
    if (!value) return E_POINTER;
    *value = GetCurrentThreadId() == impl->thread_id
            && WaitForSingleObject(impl->thread, 0) == WAIT_TIMEOUT;
    return S_OK;
}

static const struct IDispatcherQueue2Vtbl queue2_vtbl =
{
    queue2_QueryInterface, queue2_AddRef, queue2_Release,
    queue2_GetIids, queue2_GetRuntimeClassName, queue2_GetTrustLevel,
    queue2_get_HasThreadAccess
};

static LRESULT CALLBACK queue_window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    struct dispatcher_queue *impl;
    struct queue_work *work = NULL;
    BOOL destroy = FALSE;

    if (message == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lparam)->lpCreateParams);

    AcquireSRWLockExclusive(&queues_lock);
    for (impl = queues; impl && impl->window != hwnd; impl = impl->next) {}
    if (impl) ++impl->ref;
    ReleaseSRWLockExclusive(&queues_lock);

    if (impl && message == DISPATCH_WORK)
    {
        AcquireSRWLockExclusive(&queues_lock);
        if (!impl->dispatching && !impl->closed)
        {
            impl->dispatching = TRUE;
            for (;;)
            {
                work = impl->work;
                if (impl->closed || !work) break;
                impl->work = work->next;
                ReleaseSRWLockExclusive(&queues_lock);
                IDispatcherQueueHandler_Invoke(work->callback);
                IDispatcherQueueHandler_Release(work->callback);
                free(work);
                AcquireSRWLockExclusive(&queues_lock);
            }
            impl->dispatching = FALSE;
            if (impl->closing && !impl->closed)
            {
                impl->closed = TRUE;
                impl->drained = TRUE;
                impl->window = NULL;
                SetEvent(impl->stopped);
                destroy = TRUE;
            }
        }
        ReleaseSRWLockExclusive(&queues_lock);
        if (destroy) DestroyWindow(hwnd);
    }
    else if (impl && message == WM_NCDESTROY)
    {
        AcquireSRWLockExclusive(&queues_lock);
        impl->closed = TRUE;
        impl->window = NULL;
        work = impl->work;
        impl->work = NULL;
        SetEvent(impl->stopped);
        ReleaseSRWLockExclusive(&queues_lock);
        release_work(work);
    }
    if (impl) queue_Release(&impl->IDispatcherQueue_iface);
    if (message == WM_NCDESTROY && GetWindowLongPtrW(hwnd, GWLP_USERDATA)) PostQuitMessage(0);
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static BOOL CALLBACK initialize_queue_class(INIT_ONCE *once, void *parameter, void **context)
{
    WNDCLASSW cls = {0};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            (const WCHAR *)queue_window_proc, &queue_module)) return FALSE;
    cls.hInstance = queue_module;
    cls.lpfnWndProc = queue_window_proc;
    cls.lpszClassName = L"WineDispatcherQueue";
    return RegisterClassW(&cls) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

HRESULT WINAPI GetDispatcherQueueForCurrentThread(IDispatcherQueue **out)
{
    struct dispatcher_queue *impl;
    DWORD thread_id = GetCurrentThreadId();

    TRACE("out %p.\n", out);
    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockExclusive(&queues_lock);
    for (impl = queues; impl; impl = impl->next)
        if (impl->thread_id == thread_id && !impl->closed
                && WaitForSingleObject(impl->thread, 0) == WAIT_TIMEOUT)
        {
            ++impl->ref;
            *out = &impl->IDispatcherQueue_iface;
            break;
        }
    ReleaseSRWLockExclusive(&queues_lock);
    return S_OK;
}

static HRESULT create_current_queue(BOOL unique, BOOL dedicated, IDispatcherQueue **out)
{
    struct dispatcher_queue *impl;
    IDispatcherQueue *existing = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    GetDispatcherQueueForCurrentThread(&existing);
    if (existing)
    {
        if (!unique) { *out = existing; return S_OK; }
        IDispatcherQueue_Release(existing);
        return RPC_E_WRONG_THREAD;
    }
    if (!InitOnceExecuteOnce(&queue_class_once, initialize_queue_class, NULL, NULL))
        return HRESULT_FROM_WIN32(GetLastError());
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IDispatcherQueue_iface.lpVtbl = &queue_vtbl;
    impl->IDispatcherQueue2_iface.lpVtbl = &queue2_vtbl;
    impl->ref = 1;
    impl->thread_id = GetCurrentThreadId();
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
            &impl->thread, SYNCHRONIZE, FALSE, 0)
            || !(impl->stopped = CreateEventW(NULL, TRUE, FALSE, NULL)))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        if (impl->thread) CloseHandle(impl->thread);
        free(impl);
        return hr;
    }
    impl->window = CreateWindowExW(0, L"WineDispatcherQueue", NULL, 0, 0, 0, 0, 0,
            HWND_MESSAGE, NULL, queue_module, (void *)(ULONG_PTR)dedicated);
    if (!impl->window)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(impl->thread);
        CloseHandle(impl->stopped);
        free(impl);
        return hr;
    }
    AcquireSRWLockExclusive(&queues_lock);
    impl->next = queues;
    queues = impl;
    ReleaseSRWLockExclusive(&queues_lock);
    *out = &impl->IDispatcherQueue_iface;
    return S_OK;
}

struct queue_startup
{
    HANDLE ready;
    HRESULT hr;
    IDispatcherQueue *queue;
};

static DWORD WINAPI dedicated_queue_thread(void *parameter)
{
    struct queue_startup *startup = parameter;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    HRESULT created;
    MSG message;

    startup->hr = FAILED(hr) ? hr : create_current_queue(TRUE, TRUE, &startup->queue);
    created = startup->hr;
    SetEvent(startup->ready);
    if (SUCCEEDED(created))
        while (GetMessageW(&message, NULL, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    if (SUCCEEDED(hr)) CoUninitialize();
    return 0;
}

HRESULT dispatcher_queue_create(BOOL dedicated, UINT apartment, IDispatcherQueue **out)
{
    struct queue_startup startup = {0};
    HANDLE thread;
    HRESULT hr;

    if (!dedicated) return create_current_queue(TRUE, FALSE, out);
    /* An ASTA requires a separate apartment contract, not a renamed STA. */
    if (apartment != 2) return E_NOTIMPL;
    if (!(startup.ready = CreateEventW(NULL, FALSE, FALSE, NULL)))
        return HRESULT_FROM_WIN32(GetLastError());
    thread = CreateThread(NULL, 0, dedicated_queue_thread, &startup, 0, NULL);
    if (!thread)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(startup.ready);
        return hr;
    }
    WaitForSingleObject(startup.ready, INFINITE);
    CloseHandle(startup.ready);
    CloseHandle(thread);
    *out = startup.queue;
    return startup.hr;
}

HRESULT WINAPI CreateDispatcherQueueForCurrentThread(IDispatcherQueue **out)
{
    return create_current_queue(FALSE, FALSE, out);
}

static HRESULT await_queue_shutdown(IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async)
{
    struct dispatcher_queue *impl = queue_from_iface((IDispatcherQueue *)invoker);
    HANDLE handles[2] = {impl->stopped, impl->thread};
    DWORD wait = WaitForMultipleObjects(2, handles, FALSE, called_async ? INFINITE : 0);
    BOOL drained;

    if (!called_async && wait == WAIT_TIMEOUT) return STATUS_PENDING;
    if (wait != WAIT_OBJECT_0) return E_FAIL;
    /* Window destruction also signals stopped, even if work was discarded. */
    AcquireSRWLockShared(&queues_lock);
    drained = impl->drained;
    ReleaseSRWLockShared(&queues_lock);
    return drained ? S_OK : E_FAIL;
}

HRESULT dispatcher_queue_shutdown(IDispatcherQueue *queue, IAsyncAction **out)
{
    struct dispatcher_queue *impl = queue_from_iface(queue);
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockExclusive(&queues_lock);
    if (impl->closing || impl->closed) hr = E_ILLEGAL_METHOD_CALL;
    else
    {
        impl->closing = TRUE;
        if (!PostMessageW(impl->window, DISPATCH_WORK, 0, 0))
        {
            impl->closing = FALSE;
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }
    ReleaseSRWLockExclusive(&queues_lock);
    if (FAILED(hr)) return hr;
    return async_action_create((IUnknown *)queue, await_queue_shutdown, out);
}

struct queue_factory
{
    IActivationFactory IActivationFactory_iface;
    IDispatcherQueueStatics IDispatcherQueueStatics_iface;
    LONG ref;
};

static struct queue_factory *queue_factory_from_iface(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct queue_factory, IActivationFactory_iface);
}

static HRESULT WINAPI queue_factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    struct queue_factory *impl = queue_factory_from_iface(iface);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = iface;
    else if (IsEqualGUID(iid, &IID_IDispatcherQueueStatics))
        *out = &impl->IDispatcherQueueStatics_iface;
    else
        return E_NOINTERFACE;
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI queue_factory_AddRef(IActivationFactory *iface)
{
    return InterlockedIncrement(&queue_factory_from_iface(iface)->ref);
}

static ULONG WINAPI queue_factory_Release(IActivationFactory *iface)
{
    return InterlockedDecrement(&queue_factory_from_iface(iface)->ref);
}

static HRESULT WINAPI queue_factory_GetIids(IActivationFactory *iface, ULONG *count, IID **iids)
{
    FIXME("iface %p, count %p, iids %p stub!\n", iface, count, iids);
    return E_NOTIMPL;
}

static HRESULT WINAPI queue_factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *name)
{
    FIXME("iface %p, name %p stub!\n", iface, name);
    return E_NOTIMPL;
}

static HRESULT WINAPI queue_factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *level)
{
    FIXME("iface %p, level %p stub!\n", iface, level);
    return E_NOTIMPL;
}

static HRESULT WINAPI queue_factory_ActivateInstance(IActivationFactory *iface, IInspectable **instance)
{
    if (!instance) return E_POINTER;
    *instance = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl queue_factory_vtbl =
{
    queue_factory_QueryInterface, queue_factory_AddRef, queue_factory_Release,
    queue_factory_GetIids, queue_factory_GetRuntimeClassName, queue_factory_GetTrustLevel,
    queue_factory_ActivateInstance
};

DEFINE_IINSPECTABLE(queue_statics, IDispatcherQueueStatics, struct queue_factory, IActivationFactory_iface)

static HRESULT WINAPI queue_statics_GetForCurrentThread(IDispatcherQueueStatics *iface, IDispatcherQueue **out)
{
    return GetDispatcherQueueForCurrentThread(out);
}

static const IDispatcherQueueStaticsVtbl queue_statics_vtbl =
{
    queue_statics_QueryInterface, queue_statics_AddRef, queue_statics_Release,
    queue_statics_GetIids, queue_statics_GetRuntimeClassName, queue_statics_GetTrustLevel,
    queue_statics_GetForCurrentThread
};

static struct queue_factory queue_factory =
{
    {&queue_factory_vtbl}, {&queue_statics_vtbl}, 1
};

HRESULT dispatcher_queue_get_factory(IActivationFactory **out)
{
    return IActivationFactory_QueryInterface(&queue_factory.IActivationFactory_iface,
            &IID_IActivationFactory, (void **)out);
}
