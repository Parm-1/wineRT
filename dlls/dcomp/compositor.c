/*
 * Private composition frame consumer
 *
 * Copyright 2026 Parminder Sandhal
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdlib.h>
#include "initguid.h"
#include "dcomp_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

#define SOURCE_CHANGED 1
#define TARGET_CHANGED 2

struct frame_job;
struct frame_wait
{
    struct frame_job *job;
    PTP_WAIT wait;
    HANDLE event;
    LONG flag;
};

struct frame_job
{
    struct dcomp_compositor *compositor;
    IWineDXGICompositionTarget3 *target;
    IWineDXGICompositionSubscription *subscription;
    IWineDXGICompositionImage *image;
    struct frame_wait source_wait, target_wait;
    DXGI_ALPHA_MODE alpha_mode;
    LONG dirty;
    BOOL source_pending, render_pending, retired;
    DWORD retry_delay;
    ULONGLONG retry_at;
    HRESULT error;
};

struct binding_batch
{
    UINT64 serial;
    unsigned int count;
    struct frame_job *jobs;
};

struct dcomp_compositor
{
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE processed_event;
    HANDLE wake, thread;
    HMODULE module;
    struct binding_batch *pending;
    UINT64 submitted, processed;
    HRESULT fatal_error, render_error;
    BOOL stopping;
};

static void CALLBACK frame_changed(PTP_CALLBACK_INSTANCE instance, void *context, PTP_WAIT wait, TP_WAIT_RESULT result)
{
    struct frame_wait *notification = context;

    InterlockedOr(&notification->job->dirty, notification->flag);
    SetEvent(notification->job->compositor->wake);
}

static HRESULT create_frame_wait(struct frame_wait *notification, struct frame_job *job, LONG flag)
{
    notification->job = job;
    notification->flag = flag;
    if (!(notification->wait = CreateThreadpoolWait(frame_changed, notification, NULL)))
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

static void destroy_frame_wait(struct frame_wait *notification)
{
    if (notification->wait)
    {
        SetThreadpoolWait(notification->wait, NULL, NULL);
        WaitForThreadpoolWaitCallbacks(notification->wait, TRUE);
        CloseThreadpoolWait(notification->wait);
    }
    if (notification->event) CloseHandle(notification->event);
}

static BOOL contains_target(const struct binding_batch *batch, IWineDXGICompositionTarget3 *target)
{
    unsigned int i;

    if (batch)
        for (i = 0; i < batch->count; ++i)
            if (batch->jobs[i].target == target) return TRUE;
    return FALSE;
}

static HRESULT destroy_batch(struct binding_batch *batch, BOOL clear, const struct binding_batch *replacement)
{
    HRESULT hr = S_OK, status;
    struct frame_job *job;
    unsigned int i;

    if (!batch) return S_OK;
    for (i = 0; i < batch->count; ++i)
    {
        job = &batch->jobs[i];
        destroy_frame_wait(&job->source_wait);
        destroy_frame_wait(&job->target_wait);
        if (clear && job->target && !contains_target(replacement, job->target))
        {
            status = IWineDXGICompositionTarget3_clear(job->target);
            if (FAILED(status) && status != HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE) && SUCCEEDED(hr))
                hr = status;
        }
        if (job->image) IWineDXGICompositionImage_Release(job->image);
        if (job->subscription) IWineDXGICompositionSubscription_Release(job->subscription);
        if (job->target) IWineDXGICompositionTarget3_Release(job->target);
    }
    free(batch->jobs);
    free(batch);
    return hr;
}

static HRESULT prepare_batch(struct dcomp_compositor *compositor, const struct dcomp_binding *bindings,
        unsigned int count, struct binding_batch **out)
{
    struct binding_batch *batch;
    struct frame_job *job;
    unsigned int i, j;
    HRESULT hr;

    *out = NULL;
    if (count && !bindings) return E_INVALIDARG;
    if (!(batch = calloc(1, sizeof(*batch)))) return E_OUTOFMEMORY;
    if (count && !(batch->jobs = calloc(count, sizeof(*job))))
    {
        free(batch);
        return E_OUTOFMEMORY;
    }
    batch->count = count;
    for (i = 0; i < count; ++i)
    {
        job = &batch->jobs[i];
        job->compositor = compositor;
        job->dirty = SOURCE_CHANGED | TARGET_CHANGED;
        job->alpha_mode = bindings[i].alpha_mode;
        hr = E_INVALIDARG;
        if (!bindings[i].target) goto fail;
        if (job->alpha_mode != DXGI_ALPHA_MODE_PREMULTIPLIED && job->alpha_mode != DXGI_ALPHA_MODE_IGNORE)
        {
            hr = E_NOTIMPL;
            goto fail;
        }
        if (FAILED(hr = IWineDXGICompositionTarget_QueryInterface(bindings[i].target,
                &IID_IWineDXGICompositionTarget3, (void **)&job->target))) goto fail;
        for (j = 0; j < i; ++j)
            if (batch->jobs[j].target == job->target) { hr = E_INVALIDARG; goto fail; }
        if (FAILED(hr = IWineDXGICompositionTarget3_get_update_event(job->target, &job->target_wait.event))) goto fail;
        if (FAILED(hr = create_frame_wait(&job->target_wait, job, TARGET_CHANGED))) goto fail;
        if (bindings[i].source)
        {
            if (FAILED(hr = IWineDXGICompositionSwapChain2_subscribe(bindings[i].source, &job->subscription))) goto fail;
            if (FAILED(hr = IWineDXGICompositionSubscription_get_event(job->subscription, &job->source_wait.event))) goto fail;
            if (FAILED(hr = create_frame_wait(&job->source_wait, job, SOURCE_CHANGED))) goto fail;
        }
    }
    *out = batch;
    return S_OK;
fail:
    destroy_batch(batch, FALSE, NULL);
    return hr;
}

static void retry_job(struct frame_job *job, HRESULT error)
{
    HANDLE event;
    HRESULT status;

    if (job->error != error) WARN("Target %p failed, hr %#lx.\n", job->target, error);
    job->error = error;
    status = IWineDXGICompositionTarget3_get_update_event(job->target, &event);
    if (SUCCEEDED(status)) CloseHandle(event);
    if (status == HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE))
    {
        job->retired = TRUE;
        if (job->source_wait.wait) SetThreadpoolWait(job->source_wait.wait, NULL, NULL);
        SetThreadpoolWait(job->target_wait.wait, NULL, NULL);
        return;
    }
    /* A failed acquisition may leave its event signaled; a failed presentation
     * may already have acknowledged it. Keep explicit work and back off instead
     * of spinning on a signaled wait or requiring another application commit. */
    job->retry_delay = job->retry_delay ? min(job->retry_delay * 2, 1000) : 10;
    job->retry_at = GetTickCount64() + job->retry_delay;
}

static DWORD process_job(struct frame_job *job)
{
    IWineDXGICompositionImage *image = NULL;
    LONG dirty = InterlockedExchange(&job->dirty, 0);
    ULONGLONG now = GetTickCount64();
    UINT64 sequence;
    HRESULT hr;

    if (job->retired) return INFINITE;
    if (dirty & SOURCE_CHANGED) job->source_pending = TRUE;
    if (dirty) job->render_pending = TRUE;
    if (!job->source_pending && !job->render_pending) return INFINITE;
    if (!dirty && job->retry_at > now) return min(job->retry_at - now, 1000);
    if (job->source_pending)
    {
        if (job->subscription)
        {
            hr = IWineDXGICompositionSubscription_acquire_frame(job->subscription,
                    &IID_IWineDXGICompositionImage, (void **)&image, &sequence);
            if (FAILED(hr)) goto failed;
        }
        if (job->image) IWineDXGICompositionImage_Release(job->image);
        job->image = image;
        job->source_pending = FALSE;
        if (job->source_wait.wait) SetThreadpoolWait(job->source_wait.wait, job->source_wait.event, NULL);
    }
    if (job->image)
        hr = IWineDXGICompositionTarget3_present(job->target, job->image, job->alpha_mode);
    else
        hr = IWineDXGICompositionTarget3_clear(job->target);
    if (FAILED(hr)) goto failed;
    job->render_pending = FALSE;
    job->retry_at = job->retry_delay = 0;
    job->error = S_OK;
    SetThreadpoolWait(job->target_wait.wait, job->target_wait.event, NULL);
    return INFINITE;
failed:
    retry_job(job, hr);
    return job->retired ? INFINITE : job->retry_delay;
}

static DWORD WINAPI compositor_run(void *context)
{
    struct dcomp_compositor *compositor = context;
    HMODULE module = compositor->module;
    struct binding_batch *current = NULL, *pending;
    HRESULT hr = S_OK, error;
    DWORD timeout, status, delay;
    unsigned int i;

    SetThreadDescription(GetCurrentThread(), L"dcomp_frame_consumer");
    for (;;)
    {
        EnterCriticalSection(&compositor->lock);
        if (compositor->stopping)
        {
            LeaveCriticalSection(&compositor->lock);
            break;
        }
        pending = compositor->pending;
        compositor->pending = NULL;
        LeaveCriticalSection(&compositor->lock);
        if (pending)
        {
            hr = destroy_batch(current, TRUE, pending);
            current = pending;
            if (FAILED(hr)) break;
            EnterCriticalSection(&compositor->lock);
            compositor->processed = current->serial;
            WakeAllConditionVariable(&compositor->processed_event);
            LeaveCriticalSection(&compositor->lock);
        }
        timeout = INFINITE;
        error = S_OK;
        if (current)
            for (i = 0; i < current->count; ++i)
            {
                delay = process_job(&current->jobs[i]);
                timeout = min(timeout, delay);
                if (FAILED(current->jobs[i].error) && SUCCEEDED(error)) error = current->jobs[i].error;
            }
        EnterCriticalSection(&compositor->lock);
        compositor->render_error = error;
        LeaveCriticalSection(&compositor->lock);
        status = WaitForSingleObject(compositor->wake, timeout);
        if (status == WAIT_FAILED) { hr = HRESULT_FROM_WIN32(GetLastError()); break; }
    }
    error = destroy_batch(current, TRUE, NULL);
    if (SUCCEEDED(hr)) hr = error;
    EnterCriticalSection(&compositor->lock);
    pending = compositor->pending;
    compositor->pending = NULL;
    compositor->fatal_error = hr;
    compositor->stopping = TRUE;
    WakeAllConditionVariable(&compositor->processed_event);
    LeaveCriticalSection(&compositor->lock);
    destroy_batch(pending, FALSE, NULL);
    FreeLibraryAndExitThread(module, 0);
}

HRESULT dcomp_compositor_create(struct dcomp_compositor **out)
{
    struct dcomp_compositor *compositor;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(compositor = calloc(1, sizeof(*compositor)))) return E_OUTOFMEMORY;
    InitializeCriticalSection(&compositor->lock);
    InitializeConditionVariable(&compositor->processed_event);
    if (!(compositor->wake = CreateEventW(NULL, FALSE, FALSE, NULL))) goto failed;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)compositor_run,
            &compositor->module)) goto failed;
    if (!(compositor->thread = CreateThread(NULL, 0, compositor_run, compositor, 0, NULL))) goto failed;
    *out = compositor;
    return S_OK;
failed:
    hr = HRESULT_FROM_WIN32(GetLastError());
    if (compositor->module) FreeLibrary(compositor->module);
    if (compositor->wake) CloseHandle(compositor->wake);
    DeleteCriticalSection(&compositor->lock);
    free(compositor);
    return hr;
}

HRESULT dcomp_compositor_commit(struct dcomp_compositor *compositor,
        const struct dcomp_binding *bindings, unsigned int count, UINT64 *serial)
{
    struct binding_batch *batch, *old = NULL;
    HRESULT hr;

    if (!serial) return E_POINTER;
    *serial = 0;
    if (FAILED(hr = prepare_batch(compositor, bindings, count, &batch))) return hr;
    EnterCriticalSection(&compositor->lock);
    if (compositor->stopping)
        hr = FAILED(compositor->fatal_error) ? compositor->fatal_error : HRESULT_FROM_WIN32(ERROR_CANCELLED);
    else if (compositor->submitted == ~(UINT64)0)
        hr = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    else
    {
        batch->serial = compositor->submitted + 1;
        old = compositor->pending;
        compositor->pending = batch;
        compositor->submitted = *serial = batch->serial;
        SetEvent(compositor->wake);
    }
    LeaveCriticalSection(&compositor->lock);
    if (FAILED(hr)) destroy_batch(batch, FALSE, NULL);
    destroy_batch(old, FALSE, NULL);
    return hr;
}

HRESULT dcomp_compositor_wait(struct dcomp_compositor *compositor, UINT64 serial)
{
    HRESULT hr = S_OK;

    EnterCriticalSection(&compositor->lock);
    if (serial > compositor->submitted) hr = E_INVALIDARG;
    else
    {
        while (compositor->processed < serial && !compositor->stopping)
            if (!SleepConditionVariableCS(&compositor->processed_event, &compositor->lock, INFINITE))
            {
                hr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
        if (compositor->stopping)
            hr = FAILED(compositor->fatal_error) ? compositor->fatal_error : HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    LeaveCriticalSection(&compositor->lock);
    return hr;
}

HRESULT dcomp_compositor_get_error(struct dcomp_compositor *compositor)
{
    HRESULT hr;

    EnterCriticalSection(&compositor->lock);
    hr = FAILED(compositor->fatal_error) ? compositor->fatal_error : compositor->render_error;
    LeaveCriticalSection(&compositor->lock);
    return hr;
}

HRESULT dcomp_compositor_destroy(struct dcomp_compositor *compositor)
{
    HRESULT hr;

    EnterCriticalSection(&compositor->lock);
    compositor->stopping = TRUE;
    SetEvent(compositor->wake);
    LeaveCriticalSection(&compositor->lock);
    WaitForSingleObject(compositor->thread, INFINITE);
    hr = compositor->fatal_error;
    CloseHandle(compositor->thread);
    CloseHandle(compositor->wake);
    DeleteCriticalSection(&compositor->lock);
    free(compositor);
    return hr;
}
