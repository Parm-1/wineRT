/* Empty scoped-batch lifecycle and dispatcher-owned completion delivery. */
#define COBJMACROS
#define CONST_VTABLE
#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_System
#include <stdlib.h>
#include <windows.h>
#include <objbase.h>
#include <winstring.h>
#include <windows.ui.composition.h>
#include <windows.system.h>

typedef __FITypedEventHandler_2_IInspectable_Windows__CUI__CComposition__CCompositionBatchCompletedEventArgs Handler;

struct subscription
{
    struct subscription *next;
    Handler *handler;
    INT64 token;
};

struct scoped_batch
{
    ICompositionScopedBatch iface;
    IDispatcherQueueHandler work;
    LONG refs;
    SRWLOCK lock;
    BOOL active, ended, delivered;
    ICompositor *owner;
    IDispatcherQueue *queue;
    struct subscription *subscriptions;
};

struct completed_args
{
    ICompositionBatchCompletedEventArgs iface;
    LONG refs;
};

static LONG64 next_token;

static struct scoped_batch *from_batch(ICompositionScopedBatch *iface)
{
    return CONTAINING_RECORD(iface, struct scoped_batch, iface);
}

static struct scoped_batch *from_work(IDispatcherQueueHandler *iface)
{
    return CONTAINING_RECORD(iface, struct scoped_batch, work);
}

static ULONG retain(struct scoped_batch *batch)
{
    return InterlockedIncrement(&batch->refs);
}

static ULONG release(struct scoped_batch *batch)
{
    ULONG refs = InterlockedDecrement(&batch->refs);

    if (!refs)
    {
        struct subscription *subscription, *next;

        for (subscription = batch->subscriptions; subscription; subscription = next)
        {
            next = subscription->next;
            subscription->handler->lpVtbl->Release(subscription->handler);
            free(subscription);
        }
        IDispatcherQueue_Release(batch->queue);
        ICompositor_Release(batch->owner);
        free(batch);
    }
    return refs;
}

static HRESULT WINAPI batch_QueryInterface(ICompositionScopedBatch *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IInspectable)
            && !IsEqualGUID(iid, &IID_IAgileObject)
            && !IsEqualGUID(iid, &IID_ICompositionScopedBatch))
        return E_NOINTERFACE;
    *out = iface;
    retain(from_batch(iface));
    return S_OK;
}

static ULONG WINAPI batch_AddRef(ICompositionScopedBatch *iface)
{
    return retain(from_batch(iface));
}

static ULONG WINAPI batch_Release(ICompositionScopedBatch *iface)
{
    return release(from_batch(iface));
}

static HRESULT one_iid(REFIID iid, ULONG *count, IID **out)
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    *out = CoTaskMemAlloc(sizeof(**out));
    if (!*out) return E_OUTOFMEMORY;
    **out = *iid;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI batch_GetIids(ICompositionScopedBatch *iface, ULONG *count, IID **out)
{
    (void)iface;
    return one_iid(&IID_ICompositionScopedBatch, count, out);
}

static HRESULT WINAPI batch_GetRuntimeClassName(ICompositionScopedBatch *iface, HSTRING *out)
{
    static const WCHAR name[] = L"Windows.UI.Composition.CompositionScopedBatch";

    (void)iface;
    if (!out) return E_POINTER;
    return WindowsCreateString(name, ARRAY_SIZE(name) - 1, out);
}

static HRESULT WINAPI batch_GetTrustLevel(ICompositionScopedBatch *iface, TrustLevel *out)
{
    (void)iface;
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI batch_get_IsActive(ICompositionScopedBatch *iface, boolean *out)
{
    struct scoped_batch *batch = from_batch(iface);

    if (!out) return E_POINTER;
    AcquireSRWLockShared(&batch->lock);
    *out = batch->active;
    ReleaseSRWLockShared(&batch->lock);
    return S_OK;
}

static HRESULT WINAPI batch_get_IsEnded(ICompositionScopedBatch *iface, boolean *out)
{
    struct scoped_batch *batch = from_batch(iface);

    if (!out) return E_POINTER;
    AcquireSRWLockShared(&batch->lock);
    *out = batch->ended;
    ReleaseSRWLockShared(&batch->lock);
    return S_OK;
}

static HRESULT WINAPI batch_End(ICompositionScopedBatch *iface)
{
    struct scoped_batch *batch = from_batch(iface);
    boolean queued = FALSE;
    HRESULT hr;

    AcquireSRWLockExclusive(&batch->lock);
    if (batch->ended)
    {
        ReleaseSRWLockExclusive(&batch->lock);
        return E_ILLEGAL_METHOD_CALL;
    }
    batch->ended = TRUE;
    batch->active = FALSE;
    ReleaseSRWLockExclusive(&batch->lock);
    hr = IDispatcherQueue_TryEnqueue(batch->queue, &batch->work, &queued);
    if (FAILED(hr)) return hr;
    return queued ? S_OK : RO_E_CLOSED;
}

static HRESULT set_active(ICompositionScopedBatch *iface, BOOL active)
{
    struct scoped_batch *batch = from_batch(iface);

    AcquireSRWLockExclusive(&batch->lock);
    if (batch->ended)
    {
        ReleaseSRWLockExclusive(&batch->lock);
        return E_ILLEGAL_METHOD_CALL;
    }
    batch->active = active;
    ReleaseSRWLockExclusive(&batch->lock);
    return S_OK;
}

static HRESULT WINAPI batch_Resume(ICompositionScopedBatch *iface)
{
    return set_active(iface, TRUE);
}

static HRESULT WINAPI batch_Suspend(ICompositionScopedBatch *iface)
{
    return set_active(iface, FALSE);
}

static HRESULT WINAPI batch_add_Completed(ICompositionScopedBatch *iface, Handler *handler,
        EventRegistrationToken *token)
{
    struct scoped_batch *batch = from_batch(iface);
    struct subscription *subscription, **tail;

    if (!handler || !token) return E_POINTER;
    if (!(subscription = calloc(1, sizeof(*subscription)))) return E_OUTOFMEMORY;
    subscription->handler = handler;
    subscription->token = InterlockedIncrement64(&next_token);
    handler->lpVtbl->AddRef(handler);
    AcquireSRWLockExclusive(&batch->lock);
    for (tail = &batch->subscriptions; *tail; tail = &(*tail)->next) {}
    *tail = subscription;
    token->value = subscription->token;
    ReleaseSRWLockExclusive(&batch->lock);
    return S_OK;
}

static HRESULT WINAPI batch_remove_Completed(ICompositionScopedBatch *iface,
        EventRegistrationToken token)
{
    struct scoped_batch *batch = from_batch(iface);
    struct subscription **link, *subscription = NULL;

    AcquireSRWLockExclusive(&batch->lock);
    for (link = &batch->subscriptions; *link; link = &(*link)->next)
    {
        if ((*link)->token == token.value)
        {
            subscription = *link;
            *link = subscription->next;
            break;
        }
    }
    ReleaseSRWLockExclusive(&batch->lock);
    if (subscription)
    {
        subscription->handler->lpVtbl->Release(subscription->handler);
        free(subscription);
    }
    return S_OK;
}

static const ICompositionScopedBatchVtbl batch_vtable =
{
    batch_QueryInterface, batch_AddRef, batch_Release, batch_GetIids,
    batch_GetRuntimeClassName, batch_GetTrustLevel, batch_get_IsActive,
    batch_get_IsEnded, batch_End, batch_Resume, batch_Suspend,
    batch_add_Completed, batch_remove_Completed
};

static HRESULT WINAPI args_QueryInterface(ICompositionBatchCompletedEventArgs *iface,
        REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IInspectable)
            && !IsEqualGUID(iid, &IID_IAgileObject)
            && !IsEqualGUID(iid, &IID_ICompositionBatchCompletedEventArgs))
        return E_NOINTERFACE;
    *out = iface;
    InterlockedIncrement(&((struct completed_args *)iface)->refs);
    return S_OK;
}

static ULONG WINAPI args_AddRef(ICompositionBatchCompletedEventArgs *iface)
{
    return InterlockedIncrement(&((struct completed_args *)iface)->refs);
}

static ULONG WINAPI args_Release(ICompositionBatchCompletedEventArgs *iface)
{
    ULONG refs = InterlockedDecrement(&((struct completed_args *)iface)->refs);

    if (!refs) free(iface);
    return refs;
}

static HRESULT WINAPI args_GetIids(ICompositionBatchCompletedEventArgs *iface, ULONG *count,
        IID **out)
{
    (void)iface;
    return one_iid(&IID_ICompositionBatchCompletedEventArgs, count, out);
}

static HRESULT WINAPI args_GetRuntimeClassName(ICompositionBatchCompletedEventArgs *iface,
        HSTRING *out)
{
    static const WCHAR name[] = L"Windows.UI.Composition.CompositionBatchCompletedEventArgs";

    (void)iface;
    if (!out) return E_POINTER;
    return WindowsCreateString(name, ARRAY_SIZE(name) - 1, out);
}

static HRESULT WINAPI args_GetTrustLevel(ICompositionBatchCompletedEventArgs *iface,
        TrustLevel *out)
{
    (void)iface;
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static const ICompositionBatchCompletedEventArgsVtbl args_vtable =
{
    args_QueryInterface, args_AddRef, args_Release, args_GetIids,
    args_GetRuntimeClassName, args_GetTrustLevel
};

static HRESULT WINAPI work_QueryInterface(IDispatcherQueueHandler *iface, REFIID iid,
        void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IAgileObject)
            && !IsEqualGUID(iid, &IID_IDispatcherQueueHandler))
        return E_NOINTERFACE;
    *out = iface;
    retain(from_work(iface));
    return S_OK;
}

static ULONG WINAPI work_AddRef(IDispatcherQueueHandler *iface)
{
    return retain(from_work(iface));
}

static ULONG WINAPI work_Release(IDispatcherQueueHandler *iface)
{
    return release(from_work(iface));
}

static HRESULT WINAPI work_Invoke(IDispatcherQueueHandler *iface)
{
    struct scoped_batch *batch = from_work(iface);
    struct completed_args *args;
    struct subscription *subscription;
    Handler **handlers;
    size_t count = 0, i = 0;

    if (!(args = calloc(1, sizeof(*args)))) return E_OUTOFMEMORY;
    args->iface.lpVtbl = &args_vtable;
    args->refs = 1;
    AcquireSRWLockExclusive(&batch->lock);
    if (batch->delivered)
    {
        ReleaseSRWLockExclusive(&batch->lock);
        args_Release(&args->iface);
        return S_OK;
    }
    for (subscription = batch->subscriptions; subscription; subscription = subscription->next)
        ++count;
    handlers = count ? calloc(count, sizeof(*handlers)) : NULL;
    if (count && !handlers)
    {
        ReleaseSRWLockExclusive(&batch->lock);
        args_Release(&args->iface);
        return E_OUTOFMEMORY;
    }
    for (subscription = batch->subscriptions; subscription; subscription = subscription->next)
    {
        handlers[i++] = subscription->handler;
        subscription->handler->lpVtbl->AddRef(subscription->handler);
    }
    batch->delivered = TRUE;
    ReleaseSRWLockExclusive(&batch->lock);
    for (i = 0; i < count; ++i)
    {
        handlers[i]->lpVtbl->Invoke(handlers[i], (IInspectable *)&batch->iface, &args->iface);
        handlers[i]->lpVtbl->Release(handlers[i]);
    }
    free(handlers);
    args_Release(&args->iface);
    return S_OK;
}

static const IDispatcherQueueHandlerVtbl work_vtable =
{
    work_QueryInterface, work_AddRef, work_Release, work_Invoke
};

HRESULT dcomp_scoped_batch_create(ICompositor *owner, IDispatcherQueue *queue,
        CompositionBatchTypes type, ICompositionScopedBatch **out)
{
    struct scoped_batch *batch;

    if (!out) return E_POINTER;
    *out = NULL;
    if (type != 1) return E_NOTIMPL;
    if (!owner || !queue) return E_INVALIDARG;
    if (!(batch = calloc(1, sizeof(*batch)))) return E_OUTOFMEMORY;
    batch->iface.lpVtbl = &batch_vtable;
    batch->work.lpVtbl = &work_vtable;
    batch->refs = 1;
    batch->active = TRUE;
    batch->owner = owner;
    batch->queue = queue;
    ICompositor_AddRef(owner);
    IDispatcherQueue_AddRef(queue);
    *out = &batch->iface;
    return S_OK;
}
