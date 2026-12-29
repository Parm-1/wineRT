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
#include "dcomp_private.h"
#include "d3d11.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

#define SOURCE_CHANGED 1
#define TARGET_CHANGED 2

struct frame_job;
struct frame_source;
struct frame_wait
{
    struct frame_job *job;
    struct frame_source *source;
    PTP_WAIT wait;
    HANDLE event;
    LONG flag;
};

struct frame_source
{
    IUnknown *identity;
    IWineDXGICompositionSubscription *subscription;
    struct frame_wait wait;
    LONG dirty;
    BOOL pending, immutable;
};

struct frame_job
{
    struct dcomp_compositor *compositor;
    IWineDXGICompositionTarget3 *target;
    IWineDXGICompositionTarget4 *geometry_target;
    struct dcomp_scene *scene;
    struct frame_source *sources;
    struct dcomp_scene_frame *frames;
    unsigned int source_count;
    struct frame_wait target_wait;
    LONG dirty;
    BOOL render_pending, retired;
    DWORD retry_delay;
    ULONGLONG retry_at;
    HRESULT error;
};

struct dcomp_batch
{
    UINT64 serial;
    unsigned int count;
    struct frame_job *jobs;
    HANDLE completion_event;
};

struct dcomp_compositor
{
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE processed_event;
    HANDLE wake, thread;
    HMODULE module;
    struct dcomp_batch *pending, *idle;
    UINT64 submitted, processed;
    HRESULT fatal_error, render_error;
    BOOL stopping, exited, destroy_on_exit;
    DWORD thread_id;
};

static void CALLBACK frame_changed(PTP_CALLBACK_INSTANCE instance, void *context, PTP_WAIT wait, TP_WAIT_RESULT result)
{
    struct frame_wait *notification = context;

    if (notification->source) InterlockedExchange(&notification->source->dirty, 1);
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
        notification->wait = NULL;
    }
    if (notification->event) CloseHandle(notification->event);
    notification->event = NULL;
}

static BOOL contains_target(const struct dcomp_batch *batch, IWineDXGICompositionTarget3 *target)
{
    unsigned int i;

    if (batch)
        for (i = 0; i < batch->count; ++i)
            if (batch->jobs[i].target == target) return TRUE;
    return FALSE;
}

static void release_job(struct frame_job *job)
{
    unsigned int i;

    for (i = 0; i < job->source_count; ++i) destroy_frame_wait(&job->sources[i].wait);
    destroy_frame_wait(&job->target_wait);
    for (i = 0; i < job->source_count; ++i)
    {
        if (job->frames[i].image) IWineDXGICompositionImage_Release(job->frames[i].image);
        if (job->sources[i].subscription) IWineDXGICompositionSubscription_Release(job->sources[i].subscription);
        if (job->sources[i].identity) IUnknown_Release(job->sources[i].identity);
    }
    dcomp_scene_destroy(job->scene);
    free(job->sources); free(job->frames);
    if (job->geometry_target) IWineDXGICompositionTarget4_Release(job->geometry_target);
    if (job->target) IWineDXGICompositionTarget3_Release(job->target);
    job->scene = NULL; job->sources = NULL; job->frames = NULL;
    job->geometry_target = NULL; job->target = NULL; job->source_count = 0;
}

static HRESULT destroy_batch(struct dcomp_batch *batch, BOOL clear, const struct dcomp_batch *replacement)
{
    HRESULT hr = S_OK, status;
    struct frame_job *job;
    unsigned int i, j;

    if (!batch) return S_OK;
    for (i = 0; i < batch->count; ++i)
    {
        job = &batch->jobs[i];
        for (j = 0; j < job->source_count; ++j) destroy_frame_wait(&job->sources[j].wait);
        destroy_frame_wait(&job->target_wait);
        if (clear && job->target && !contains_target(replacement, job->target))
        {
            status = IWineDXGICompositionTarget3_clear(job->target);
            if (FAILED(status) && status != HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE) && SUCCEEDED(hr))
                hr = status;
        }
        release_job(job);
    }
    if (batch->completion_event) CloseHandle(batch->completion_event);
    free(batch->jobs);
    free(batch);
    return hr;
}

static HRESULT image_size(IWineDXGICompositionImage *image, unsigned int *width, unsigned int *height)
{
    ID3D11Texture2D *texture;
    D3D11_TEXTURE2D_DESC desc;
    HRESULT hr;

    *width = *height = 0;
    if (!image) return S_OK;
    if (FAILED(hr = IWineDXGICompositionImage_get_resource(image, &IID_ID3D11Texture2D, (void **)&texture))) return hr;
    ID3D11Texture2D_GetDesc(texture, &desc);
    ID3D11Texture2D_Release(texture);
    *width = desc.Width;
    *height = desc.Height;
    return S_OK;
}

static HRESULT prepare_job(struct frame_job *job, const struct dcomp_scene_binding *binding, BOOL geometry)
{
    const struct dcomp_scene_source *input;
    struct frame_source *source;
    unsigned int i, j, *map = NULL;
    IUnknown *identity;
    HRESULT hr;

    if (!binding->target || (binding->source_count && !binding->sources)) return E_INVALIDARG;
    if (FAILED(hr = IWineDXGICompositionTarget_QueryInterface(binding->target,
            &IID_IWineDXGICompositionTarget3, (void **)&job->target))) return hr;
    if (geometry && FAILED(hr = IWineDXGICompositionTarget_QueryInterface(binding->target,
            &IID_IWineDXGICompositionTarget4, (void **)&job->geometry_target))) return hr;
    if (FAILED(hr = IWineDXGICompositionTarget3_get_update_event(job->target, &job->target_wait.event))) return hr;
    if (FAILED(hr = create_frame_wait(&job->target_wait, job, TARGET_CHANGED))) return hr;
    if (binding->source_count)
    {
        if (!(job->sources = calloc(binding->source_count, sizeof(*job->sources)))
                || !(job->frames = calloc(binding->source_count, sizeof(*job->frames)))
                || !(map = calloc(binding->source_count, sizeof(*map)))) { hr = E_OUTOFMEMORY; goto done; }
    }
    for (i = 0; i < binding->source_count; ++i)
    {
        input = &binding->sources[i];
        if (input->alpha_mode != DXGI_ALPHA_MODE_PREMULTIPLIED
                && input->alpha_mode != DXGI_ALPHA_MODE_IGNORE) { hr = E_NOTIMPL; goto done; }
        identity = NULL;
        if (input->type == DCOMP_SOURCE_SWAPCHAIN)
        {
            if (!input->source || input->image) { hr = E_INVALIDARG; goto done; }
            if (FAILED(hr = IWineDXGICompositionSwapChain2_QueryInterface(input->source,
                    &IID_IUnknown, (void **)&identity))) goto done;
        }
        else if (input->type == DCOMP_SOURCE_IMAGE)
        {
            if (input->source) { hr = E_INVALIDARG; goto done; }
            if (input->image && FAILED(hr = IWineDXGICompositionImage_QueryInterface(input->image,
                    &IID_IUnknown, (void **)&identity))) goto done;
        }
        else { hr = E_INVALIDARG; goto done; }
        for (j = 0; j < job->source_count; ++j)
            if (identity && job->sources[j].identity == identity
                    && job->sources[j].immutable == (input->type == DCOMP_SOURCE_IMAGE)) break;
        map[i] = j;
        if (j < job->source_count)
        {
            IUnknown_Release(identity);
            if (job->frames[j].alpha_mode != input->alpha_mode) { hr = E_INVALIDARG; goto done; }
            continue;
        }
        source = &job->sources[job->source_count++];
        source->identity = identity;
        source->immutable = input->type == DCOMP_SOURCE_IMAGE;
        job->frames[j].alpha_mode = input->alpha_mode;
        if (source->immutable)
        {
            if ((job->frames[j].image = input->image)) IWineDXGICompositionImage_AddRef(input->image);
            if (FAILED(hr = image_size(input->image, &job->frames[j].width, &job->frames[j].height))) goto done;
            continue;
        }
        source->pending = TRUE;
        if (FAILED(hr = IWineDXGICompositionSwapChain2_subscribe(input->source, &source->subscription))) goto done;
        if (FAILED(hr = IWineDXGICompositionSubscription_get_event(source->subscription, &source->wait.event))) goto done;
        source->wait.source = source;
        if (FAILED(hr = create_frame_wait(&source->wait, job, SOURCE_CHANGED))) goto done;
    }
    hr = geometry ? dcomp_scene_create(binding->nodes, binding->node_count, map, binding->source_count, &job->scene) : S_OK;
done:
    free(map);
    return hr;
}

static HRESULT prepare_batch(struct dcomp_compositor *compositor, const struct dcomp_binding *bindings,
        const struct dcomp_scene_binding *scenes, unsigned int count, struct dcomp_batch **out)
{
    struct dcomp_scene_binding binding = {0};
    struct dcomp_scene_source source = {0};
    struct dcomp_batch *batch;
    struct frame_job *job;
    unsigned int i, j;
    HRESULT hr;

    *out = NULL;
    if (count && !bindings && !scenes) return E_INVALIDARG;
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
        if (bindings)
        {
            binding.target = bindings[i].target;
            source.source = bindings[i].source;
            source.alpha_mode = bindings[i].alpha_mode;
            if (source.alpha_mode != DXGI_ALPHA_MODE_PREMULTIPLIED && source.alpha_mode != DXGI_ALPHA_MODE_IGNORE)
            { hr = E_NOTIMPL; goto fail; }
            binding.source_count = source.source ? 1 : 0;
            binding.sources = &source;
        }
        if (FAILED(hr = prepare_job(job, bindings ? &binding : &scenes[i], !bindings))) goto fail;
        for (j = 0; j < i; ++j)
            if (batch->jobs[j].target == job->target) { hr = E_INVALIDARG; goto fail; }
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
        release_job(job);
        return;
    }
    /* A failed acquisition may leave its event signaled; a failed presentation
     * may already have acknowledged it. Keep explicit work and back off instead
     * of spinning on a signaled wait or requiring another application commit. */
    job->retry_delay = job->retry_delay ? min(job->retry_delay * 2, 1000) : 10;
    job->retry_at = GetTickCount64() + job->retry_delay;
}

static HRESULT acquire_source(struct frame_job *job, unsigned int index)
{
    struct frame_source *source = &job->sources[index];
    struct dcomp_scene_frame *frame = &job->frames[index];
    IWineDXGICompositionImage *image = NULL;
    unsigned int width = 0, height = 0;
    UINT64 sequence;
    HRESULT hr;

    if (FAILED(hr = IWineDXGICompositionSubscription_acquire_frame(source->subscription,
            &IID_IWineDXGICompositionImage, (void **)&image, &sequence))) return hr;
    if (image && job->scene)
    {
        if (FAILED(hr = image_size(image, &width, &height)))
        {
            IWineDXGICompositionImage_Release(image);
            return hr;
        }
    }
    if (frame->image) IWineDXGICompositionImage_Release(frame->image);
    frame->image = image;
    frame->width = width; frame->height = height;
    source->pending = FALSE;
    SetThreadpoolWait(source->wait.wait, source->wait.event, NULL);
    return S_OK;
}

static DWORD process_job(struct frame_job *job)
{
    LONG dirty = InterlockedExchange(&job->dirty, 0);
    ULONGLONG now = GetTickCount64();
    unsigned int i;
    HRESULT hr;

    if (job->retired) return INFINITE;
    if (dirty) job->render_pending = TRUE;
    if (!job->render_pending) return INFINITE;
    if (!dirty && job->retry_at > now) return min(job->retry_at - now, 1000);
    for (i = 0; i < job->source_count; ++i)
    {
        if (InterlockedExchange(&job->sources[i].dirty, 0)) job->sources[i].pending = TRUE;
        if (job->sources[i].pending && FAILED(hr = acquire_source(job, i))) goto failed;
    }
    if (job->scene)
        hr = dcomp_scene_draw(job->scene, job->geometry_target, job->frames);
    else if (job->source_count && job->frames[0].image)
        hr = IWineDXGICompositionTarget3_present(job->target, job->frames[0].image, job->frames[0].alpha_mode);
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

static void free_compositor(struct dcomp_compositor *compositor)
{
    CloseHandle(compositor->thread);
    CloseHandle(compositor->wake);
    DeleteCriticalSection(&compositor->lock);
    free(compositor);
}

static DWORD WINAPI compositor_run(void *context)
{
    struct dcomp_compositor *compositor = context;
    HMODULE module = compositor->module;
    struct dcomp_batch *current = NULL, *pending;
    HRESULT hr = S_OK, error;
    DWORD timeout, status, delay;
    unsigned int i;
    BOOL destroy;

    SetThreadDescription(GetCurrentThread(), L"dcomp_frame_consumer");
    for (;;)
    {
        EnterCriticalSection(&compositor->lock);
        current = compositor->idle;
        compositor->idle = NULL;
        if (compositor->stopping || FAILED(hr))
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
            if (current->completion_event && !SetEvent(current->completion_event))
            {
                hr = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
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
        compositor->idle = current;
        LeaveCriticalSection(&compositor->lock);
        status = WaitForSingleObject(compositor->wake, timeout);
        if (status == WAIT_FAILED) hr = HRESULT_FROM_WIN32(GetLastError());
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
    EnterCriticalSection(&compositor->lock);
    compositor->exited = TRUE;
    destroy = compositor->destroy_on_exit;
    LeaveCriticalSection(&compositor->lock);
    /* A destructor observing exited may free the storage immediately. */
    if (destroy) free_compositor(compositor);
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
    if (!(compositor->thread = CreateThread(NULL, 0, compositor_run, compositor, 0, &compositor->thread_id))) goto failed;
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

/* Publication performs no allocation, external COM calls, or batch disposal.
 * The graph owner can therefore publish and adopt its state under one lock,
 * then release displaced resources after dropping that lock. */
HRESULT dcomp_compositor_publish(struct dcomp_compositor *compositor, struct dcomp_batch *batch,
        UINT64 *serial, struct dcomp_batch **displaced)
{
    HRESULT hr = S_OK;

    *serial = 0;
    *displaced = NULL;
    EnterCriticalSection(&compositor->lock);
    if (compositor->stopping)
        hr = FAILED(compositor->fatal_error) ? compositor->fatal_error : HRESULT_FROM_WIN32(ERROR_CANCELLED);
    else if (compositor->submitted == ~(UINT64)0)
        hr = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    else
    {
        batch->serial = compositor->submitted + 1;
        *displaced = compositor->pending;
        compositor->pending = batch;
        compositor->submitted = *serial = batch->serial;
        SetEvent(compositor->wake);
    }
    LeaveCriticalSection(&compositor->lock);
    return hr;
}

void dcomp_compositor_discard(struct dcomp_batch *batch)
{
    destroy_batch(batch, FALSE, NULL);
}

struct dcomp_batch *dcomp_compositor_take_idle(struct dcomp_compositor *compositor)
{
    struct dcomp_batch *batch;

    EnterCriticalSection(&compositor->lock);
    batch = compositor->idle;
    compositor->idle = NULL;
    LeaveCriticalSection(&compositor->lock);
    return batch;
}

HRESULT dcomp_compositor_prepare_scenes(struct dcomp_compositor *compositor,
        const struct dcomp_scene_binding *bindings, unsigned int count, struct dcomp_batch **out)
{
    return prepare_batch(compositor, NULL, bindings, count, out);
}

HRESULT dcomp_compositor_set_completion_event(struct dcomp_batch *batch, HANDLE event)
{
    HANDLE retained;

    if (!batch || !event) return E_INVALIDARG;
    if (!DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &retained,
            EVENT_MODIFY_STATE, FALSE, 0))
        return HRESULT_FROM_WIN32(GetLastError());
    if (batch->completion_event) CloseHandle(batch->completion_event);
    batch->completion_event = retained;
    return S_OK;
}

static HRESULT submit_batch(struct dcomp_compositor *compositor, struct dcomp_batch *batch, UINT64 *serial)
{
    struct dcomp_batch *displaced;
    HRESULT hr;

    hr = dcomp_compositor_publish(compositor, batch, serial, &displaced);
    if (FAILED(hr)) dcomp_compositor_discard(batch);
    dcomp_compositor_discard(displaced);
    return hr;
}

HRESULT dcomp_compositor_commit(struct dcomp_compositor *compositor,
        const struct dcomp_binding *bindings, unsigned int count, UINT64 *serial)
{
    struct dcomp_batch *batch;
    HRESULT hr;

    if (!serial) return E_POINTER;
    *serial = 0;
    if (FAILED(hr = prepare_batch(compositor, bindings, NULL, count, &batch))) return hr;
    return submit_batch(compositor, batch, serial);
}

HRESULT dcomp_compositor_commit_scenes(struct dcomp_compositor *compositor,
        const struct dcomp_scene_binding *bindings, unsigned int count, UINT64 *serial)
{
    struct dcomp_batch *batch;
    HRESULT hr;

    if (!serial) return E_POINTER;
    *serial = 0;
    if (FAILED(hr = dcomp_compositor_prepare_scenes(compositor, bindings, count, &batch))) return hr;
    return submit_batch(compositor, batch, serial);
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
    BOOL self = GetCurrentThreadId() == compositor->thread_id;
    HRESULT hr;

    EnterCriticalSection(&compositor->lock);
    compositor->stopping = TRUE;
    compositor->destroy_on_exit = self;
    SetEvent(compositor->wake);
    LeaveCriticalSection(&compositor->lock);
    /* Releasing a source's private data can release the last public device on
     * this worker. It must finish its current callback before freeing itself. */
    if (self) return S_OK;
    WaitForSingleObject(compositor->thread, INFINITE);
    hr = compositor->fatal_error;
    free_compositor(compositor);
    return hr;
}

void dcomp_compositor_destroy_async(struct dcomp_compositor *compositor)
{
    BOOL exited;

    EnterCriticalSection(&compositor->lock);
    compositor->stopping = TRUE;
    exited = compositor->exited;
    if (!exited)
    {
        compositor->destroy_on_exit = TRUE;
        SetEvent(compositor->wake);
    }
    LeaveCriticalSection(&compositor->lock);
    if (exited) free_compositor(compositor);
}
