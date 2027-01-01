/*
 * Retained DirectComposition objects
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
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <limits.h>
#include "dcomp_private.h"
#include "dcomp.h"
#include "ntuser.h"
#include "objects.h"
#include "surface.h"
#include "d3d11.h"
#include "wine/debug.h"
#include "wine/dcomp_shared.h"
#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

struct dcomp_device;
struct dcomp_visual;
struct dcomp_target;
struct dcomp_shared_resource;

#ifdef __x86_64__
static const GUID IID_IDCompositionDeviceInternal2 =
        {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};

static const GUID IID_IDCompositionBatchDevice =
        {0x28d6ad3d, 0xee2a, 0x4bcd, {0x94, 0x19, 0x7d, 0x54, 0x80, 0x04, 0x35, 0xb1}};

/* Keep the observed x86-64 layout. The newer FrameworkUdk thunk uses a
 * second slot for the same commit-completion event contract. */
struct dcomp_device_internal2_vtbl
{
    IUnknownVtbl base;
    HRESULT (WINAPI *HintSize)(IUnknown *iface, UINT width, UINT height);
    HRESULT (WINAPI *unimplemented_before_completion)(IUnknown *iface, ...);
    HRESULT (WINAPI *SetCommitCompletionEvent)(IUnknown *iface, HANDLE event);
    HRESULT (WINAPI *unimplemented_after_completion[2])(IUnknown *iface, ...);
    HRESULT (WINAPI *SetCommitCompletionEventCo)(IUnknown *iface, HANDLE event);
};

C_ASSERT(FIELD_OFFSET(struct dcomp_device_internal2_vtbl, HintSize) == 3 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_device_internal2_vtbl, SetCommitCompletionEvent) == 5 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_device_internal2_vtbl, SetCommitCompletionEventCo) == 8 * sizeof(void *));
C_ASSERT(sizeof(struct dcomp_device_internal2_vtbl) == 9 * sizeof(void *));
#endif

#ifdef __x86_64__
static const GUID IID_IDCompositionDesktopDevicePartner6 =
        {0xd14b6158, 0xc3fa, 0x4bce, {0x9c, 0x1f, 0xb6, 0x1d, 0x86, 0x65, 0xea, 0xb0}};

static const GUID IID_IDCompositionVisualRestricted =
        {0x2c4eef28, 0x1bc0, 0x4736, {0xb7, 0xdd, 0xb6, 0x26, 0x92, 0xf9, 0xbd, 0x67}};
#endif

struct dcomp_partner6_vtbl
{
    IDCompositionDesktopDeviceVtbl base;
    HRESULT (WINAPI *CreateSharedResource)(IDCompositionDesktopDevice *, REFGUID, void **);
    HRESULT (WINAPI *OpenSharedResourceHandle)(IDCompositionDesktopDevice *, IUnknown *, void **);
    HRESULT (WINAPI *OpenSharedResource)(IDCompositionDesktopDevice *, HANDLE, REFGUID, void **);
    HRESULT (WINAPI *unimplemented[15])(IDCompositionDesktopDevice *, ...);
    HRESULT (WINAPI *GetSubmittedBatchNext)(IDCompositionDesktopDevice *, UINT *);
    HRESULT (WINAPI *GetProcessedBatch)(IDCompositionDesktopDevice *, UINT *);
};

C_ASSERT(FIELD_OFFSET(struct dcomp_partner6_vtbl, GetSubmittedBatchNext) == 45 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_partner6_vtbl, GetProcessedBatch) == 46 * sizeof(void *));

#ifdef __x86_64__
typedef HRESULT (WINAPI *dcomp_visual_restricted_stub_fn)(IDCompositionVisual2 *, ...);

struct dcomp_visual_restricted_vtbl
{
    IDCompositionVisual2Vtbl visual2;
    dcomp_visual_restricted_stub_fn private_before_input[13];
    HRESULT (WINAPI *SetInputSink)(IDCompositionVisual2 *, HANDLE);
    HRESULT (WINAPI *SetWidth)(IDCompositionVisual2 *, float);
    HRESULT (WINAPI *SetHeight)(IDCompositionVisual2 *, float);
    HRESULT (WINAPI *SetRelativeOffsetX)(IDCompositionVisual2 *, float);
    HRESULT (WINAPI *SetRelativeOffsetY)(IDCompositionVisual2 *, float);
    HRESULT (WINAPI *SetRelativeWidth)(IDCompositionVisual2 *, float);
    HRESULT (WINAPI *SetRelativeHeight)(IDCompositionVisual2 *, float);
};

C_ASSERT(FIELD_OFFSET(struct dcomp_visual_restricted_vtbl, SetInputSink) == 35 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_visual_restricted_vtbl, SetWidth) == 36 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_visual_restricted_vtbl, SetHeight) == 37 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_visual_restricted_vtbl, SetRelativeOffsetX) == 38 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_visual_restricted_vtbl, SetRelativeOffsetY) == 39 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_visual_restricted_vtbl, SetRelativeWidth) == 40 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct dcomp_visual_restricted_vtbl, SetRelativeHeight) == 41 * sizeof(void *));
C_ASSERT(sizeof(struct dcomp_visual_restricted_vtbl) == 42 * sizeof(void *));
#endif

struct content
{
    LONG refs;
    IWineDXGICompositionSwapChain2 *source;
    struct dcomp_surface *surface;
    DXGI_ALPHA_MODE alpha;
    unsigned int width, height;
};

struct dcomp_input_sink
{
    LONG refs;
    HANDLE handle;
};

struct visual_state
{
    struct list garbage_entry;
    unsigned int refs, child_count;
    struct dcomp_scene_node geometry;
    float size[2], relative_offset[2], relative_size[2];
    float sprite_anchor[2];
    BOOL sprite_layout;
    enum DCOMPOSITION_BORDER_MODE border;
    enum DCOMPOSITION_COMPOSITE_MODE composite;
    enum DCOMPOSITION_BACKFACE_VISIBILITY backface_visibility;
    struct content *content;
    struct dcomp_object *transform, *clip, *effect;
    struct dcomp_input_sink *input;
    struct dcomp_visual **children;
};

struct dcomp_system
{
    unsigned int refs;
    struct dcomp_compositor *compositor;
};

struct dcomp_device
{
    IDCompositionDevice IDCompositionDevice_iface;
    IDCompositionDesktopDevice IDCompositionDesktopDevice_iface;
    IDCompositionDevice3 IDCompositionDevice3_iface;
#ifdef __x86_64__
    IUnknown IDCompositionDeviceInternal2_iface;
#endif
    LONG refs;
    unsigned int version;
    struct dcomp_rendering_device *rendering;
    IWineDXGICompositionDevice *backend;
    struct dcomp_system *system;
    struct dcomp_surface_device surfaces;
    UINT64 serial;
#ifdef __x86_64__
    HANDLE completion_event;
    BOOL commit_started;
#endif
};

struct dcomp_visual
{
    IDCompositionVisual IDCompositionVisual_iface;
    IDCompositionVisual2 IDCompositionVisual2_iface;
    struct list entry;
    ULONG refs;
    struct dcomp_device *device;
    struct visual_state *pending, *committed;
    struct dcomp_visual *parent, *mark_next;
    struct dcomp_target *root_target;
    struct dcomp_shared_resource *shared;
    HANDLE shared_endpoint;
    BOOL marked;
    UINT64 visit;
};

struct target_backend
{
    LONG refs;
    IWineDXGICompositionTarget5 *target;
};

struct dcomp_target
{
    IDCompositionTarget IDCompositionTarget_iface;
    struct list entry;
    ULONG refs, pins;
    struct dcomp_device *device;
    struct target_backend *backend;
    struct dcomp_visual *pending, *committed;
    struct dcomp_shared_resource *shared;
    HANDLE shared_endpoint;
    HWND hwnd;
    BOOL topmost;
    HANDLE input_regions;
};

struct dcomp_shared_resource
{
    struct list entry;
    UINT64 id;
    struct dcomp_visual *root;
    HANDLE destroyed;
    PTP_WAIT wait;
    HMODULE module;
};

struct visual_snapshot { struct dcomp_visual *visual; struct visual_state *state; };
struct root_snapshot { struct dcomp_target *target; struct dcomp_visual *root; BOOL adopt; };
struct transaction
{
    struct list entry;
    UINT64 epoch, resize_serial;
    unsigned int visual_count, target_count;
    struct visual_snapshot *visuals;
    struct root_snapshot *targets;
    struct dcomp_object_capture *objects;
    unsigned int object_count;
    struct dcomp_surface_capture *surfaces;
    unsigned int surface_count;
};
struct garbage
{
    struct list visuals, states, targets;
};

SRWLOCK dcomp_graph_lock = SRWLOCK_INIT;
static struct list visuals = LIST_INIT(visuals), targets = LIST_INIT(targets);
static struct list shared_resources = LIST_INIT(shared_resources);
static struct dcomp_system *shared_system;
static struct list transactions = LIST_INIT(transactions);
static SRWLOCK shared_attach_lock = SRWLOCK_INIT;
static SRWLOCK input_publish_lock = SRWLOCK_INIT;
static UINT64 graph_epoch;
static UINT64 visit_serial;
static const IDCompositionDeviceVtbl device_vtbl;
static const struct dcomp_partner6_vtbl device2_vtbl;
static const IDCompositionDevice3Vtbl device3_vtbl;
static HRESULT WINAPI device_QueryInterface(IDCompositionDevice *iface, REFIID iid, void **out);
#ifdef __x86_64__
static const struct dcomp_device_internal2_vtbl device_internal2_vtbl;
#endif
static const IDCompositionVisualVtbl visual_vtbl;
static const IDCompositionVisual2Vtbl visual2_vtbl;
#ifdef __x86_64__
static const struct dcomp_visual_restricted_vtbl visual_restricted_vtbl;
#endif
static const IDCompositionTargetVtbl target_vtbl;
static void garbage_init(struct garbage *garbage);
static void collect_visuals(struct garbage *garbage);
static void garbage_destroy(struct garbage *garbage);

static HRESULT dcomp_shared_status_to_hresult(NTSTATUS status)
{
    switch ((ULONG)status)
    {
    case 0xc0000008: /* STATUS_INVALID_HANDLE */
    case 0xc0000024: /* STATUS_OBJECT_TYPE_MISMATCH */
        return E_HANDLE;
    case 0xc000000d: return E_INVALIDARG;   /* STATUS_INVALID_PARAMETER */
    case 0xc0000022: return E_ACCESSDENIED; /* STATUS_ACCESS_DENIED */
    case 0xc0000002:                       /* STATUS_NOT_IMPLEMENTED */
    case 0xc00000bb: return E_NOTIMPL;     /* STATUS_NOT_SUPPORTED */
    default: return status ? E_FAIL : S_OK;
    }
}

HRESULT dcomp_shared_handle_create(HANDLE *handle)
{
    NTSTATUS status;

    if (!handle) return E_INVALIDARG;
    *handle = NULL;
    status = NtDCompositionCreateSharedResourceHandle(0xb8, handle);
    TRACE("shared handle create status %#lx, handle %p.\n", status, *handle);
    return dcomp_shared_status_to_hresult(status);
}

static void CALLBACK shared_resource_destroyed(PTP_CALLBACK_INSTANCE instance, void *context,
        PTP_WAIT wait, TP_WAIT_RESULT result)
{
    struct dcomp_shared_resource *shared = context;
    struct garbage garbage;
    HMODULE module = shared->module;

    garbage_init(&garbage);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    TRACE("shared resource %s destroyed.\n", wine_dbgstr_longlong(shared->id));
    list_remove(&shared->entry);
    shared->root = NULL;
    collect_visuals(&garbage);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    garbage_destroy(&garbage);
    CloseHandle(shared->destroyed);
    CloseThreadpoolWait(wait);
    free(shared);
    FreeLibraryWhenCallbackReturns(instance, module);
}

static HRESULT shared_resource_attach(HANDLE handle, unsigned int role,
        struct dcomp_shared_resource **result, HANDLE *retained)
{
    struct wine_dcomp_shared_attach params = {0};
    struct dcomp_shared_resource *created, *shared = NULL, *entry;
    HRESULT hr = E_OUTOFMEMORY;
    NTSTATUS status;

    *result = NULL;
    *retained = NULL;
    if (!(created = calloc(1, sizeof(*created)))) return E_OUTOFMEMORY;
    if (!(created->destroyed = CreateEventW(NULL, TRUE, FALSE, NULL))) goto done;
    if (!(created->wait = CreateThreadpoolWait(shared_resource_destroyed, created, NULL))) goto done;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            (const WCHAR *)shared_resource_destroyed, &created->module)) goto done;

    params.version = WINE_DCOMP_SHARED_VERSION;
    params.role = role;
    params.handle = (UINT_PTR)handle;
    params.destroyed_event = (UINT_PTR)created->destroyed;

    AcquireSRWLockExclusive(&shared_attach_lock);
    status = NtWineDCompAttach(&params, sizeof(params));
    hr = dcomp_shared_status_to_hresult(status);
    if (SUCCEEDED(hr))
    {
        AcquireSRWLockExclusive(&dcomp_graph_lock);
        LIST_FOR_EACH_ENTRY(entry, &shared_resources, struct dcomp_shared_resource, entry)
            if (entry->id == params.resource_id) { shared = entry; break; }
        if (!shared && params.first_binding)
        {
            shared = created;
            created = NULL;
            shared->id = params.resource_id;
            list_add_tail(&shared_resources, &shared->entry);
        }
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        if (!shared)
        {
            CloseHandle((HANDLE)(UINT_PTR)params.retained_handle);
            hr = E_NOTIMPL;
        }
        else
        {
            *result = shared;
            *retained = (HANDLE)(UINT_PTR)params.retained_handle;
            TRACE("shared resource %s attached as %s, endpoint %p, first binding %u.\n",
                    wine_dbgstr_longlong(shared->id),
                    role == WINE_DCOMP_SHARED_TARGET ? "target" : "visual", *retained,
                    params.first_binding);
            if (params.first_binding) SetThreadpoolWait(shared->wait, shared->destroyed, NULL);
        }
    }
    ReleaseSRWLockExclusive(&shared_attach_lock);

done:
    if (created)
    {
        if (created->wait) CloseThreadpoolWait(created->wait);
        if (created->destroyed) CloseHandle(created->destroyed);
        if (created->module) FreeLibrary(created->module);
        free(created);
    }
    return hr;
}

static struct dcomp_device *device_from_iface(IDCompositionDevice *iface)
{ return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDevice_iface); }
static struct dcomp_visual *visual_from_iface(IDCompositionVisual *iface)
{ return CONTAINING_RECORD(iface, struct dcomp_visual, IDCompositionVisual_iface); }
static struct dcomp_device *device2_from_iface(IDCompositionDesktopDevice *iface)
{ return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDesktopDevice_iface); }
static struct dcomp_device *device3_from_iface(IDCompositionDevice3 *iface)
{ return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDevice3_iface); }
#ifdef __x86_64__
static struct dcomp_device *device_internal2_from_iface(IUnknown *iface)
{ return CONTAINING_RECORD(iface, struct dcomp_device, IDCompositionDeviceInternal2_iface); }
#endif
static struct dcomp_visual *visual2_from_iface(IDCompositionVisual2 *iface)
{ return CONTAINING_RECORD(iface, struct dcomp_visual, IDCompositionVisual2_iface); }
static struct dcomp_target *target_from_iface(IDCompositionTarget *iface)
{ return CONTAINING_RECORD(iface, struct dcomp_target, IDCompositionTarget_iface); }

static void garbage_init(struct garbage *garbage)
{
    list_init(&garbage->visuals);
    list_init(&garbage->states);
    list_init(&garbage->targets);
}

static void content_release(struct content *content)
{
    if (!content || InterlockedDecrement(&content->refs)) return;
    if (content->source) IWineDXGICompositionSwapChain2_Release(content->source);
    if (content->surface) dcomp_surface_release(content->surface);
    free(content);
}

static void input_sink_addref(struct dcomp_input_sink *sink)
{
    if (sink) InterlockedIncrement(&sink->refs);
}

static void input_sink_release(struct dcomp_input_sink *sink)
{
    if (!sink || InterlockedDecrement(&sink->refs)) return;
    CloseHandle(sink->handle);
    free(sink);
}

static void backend_release(struct target_backend *backend)
{
    if (!backend || InterlockedDecrement(&backend->refs)) return;
    IWineDXGICompositionTarget5_Release(backend->target);
    free(backend);
}

static void state_release(struct visual_state *state, struct garbage *garbage)
{
    if (state && !--state->refs) list_add_tail(&garbage->states, &state->garbage_entry);
}

static struct visual_state *state_clone(struct visual_state *state)
{
    struct visual_state *copy;

    if (!(copy = calloc(1, sizeof(*copy)))) return NULL;
    if (state->child_count && !(copy->children = calloc(state->child_count, sizeof(*copy->children))))
    {
        free(copy);
        return NULL;
    }
    copy->refs = 1;
    copy->geometry = state->geometry;
    copy->sprite_layout = state->sprite_layout;
    memcpy(copy->sprite_anchor, state->sprite_anchor, sizeof(copy->sprite_anchor));
    memcpy(copy->size, state->size, sizeof(copy->size));
    memcpy(copy->relative_offset, state->relative_offset, sizeof(copy->relative_offset));
    memcpy(copy->relative_size, state->relative_size, sizeof(copy->relative_size));
    copy->border = state->border;
    copy->composite = state->composite;
    copy->backface_visibility = state->backface_visibility;
    copy->child_count = state->child_count;
    if (copy->child_count) memcpy(copy->children, state->children, copy->child_count * sizeof(*copy->children));
    if ((copy->content = state->content)) InterlockedIncrement(&copy->content->refs);
    if ((copy->transform = state->transform)) dcomp_object_addref(copy->transform);
    if ((copy->clip = state->clip)) dcomp_object_addref(copy->clip);
    if ((copy->effect = state->effect)) dcomp_object_addref(copy->effect);
    if ((copy->input = state->input)) input_sink_addref(copy->input);
    return copy;
}

static BOOL writable_state(struct dcomp_visual *visual, struct garbage *garbage)
{
    struct visual_state *state;

    if (visual->pending->refs == 1) return TRUE;
    if (!(state = state_clone(visual->pending))) return FALSE;
    state_release(visual->pending, garbage);
    visual->pending = state;
    return TRUE;
}

static void mark_visual(struct dcomp_visual *visual, struct dcomp_visual **work)
{
    if (!visual || visual->marked) return;
    visual->marked = TRUE;
    visual->mark_next = *work;
    *work = visual;
}

static void mark_children(struct visual_state *state, struct dcomp_visual **work)
{
    unsigned int i;

    for (i = 0; i < state->child_count; ++i) mark_visual(state->children[i], work);
}

/* Edges do not hold COM references. Individually acyclic pending and committed
 * graphs can jointly contain a cycle, so reference counting their union leaks.
 * External interfaces, live target roots and commit captures are the roots.
 * The intrusive worklist needs neither allocation nor recursion. */
static void collect_visuals(struct garbage *garbage)
{
    struct dcomp_visual *visual, *next, *work = NULL;
    struct dcomp_target *target;
    struct dcomp_shared_resource *shared;
    struct transaction *transaction;
    unsigned int i;

    LIST_FOR_EACH_ENTRY(visual, &visuals, struct dcomp_visual, entry) visual->marked = FALSE;
    LIST_FOR_EACH_ENTRY(visual, &visuals, struct dcomp_visual, entry)
        if (visual->refs) mark_visual(visual, &work);
    LIST_FOR_EACH_ENTRY(shared, &shared_resources, struct dcomp_shared_resource, entry)
        mark_visual(shared->root, &work);
    LIST_FOR_EACH_ENTRY(target, &targets, struct dcomp_target, entry)
        if (target->refs)
        {
            mark_visual(target->pending, &work);
            mark_visual(target->committed, &work);
        }
    LIST_FOR_EACH_ENTRY(transaction, &transactions, struct transaction, entry)
    {
        for (i = 0; i < transaction->visual_count; ++i)
        {
            mark_visual(transaction->visuals[i].visual, &work);
            mark_children(transaction->visuals[i].state, &work);
        }
        for (i = 0; i < transaction->target_count; ++i) mark_visual(transaction->targets[i].root, &work);
    }
    while ((visual = work))
    {
        work = visual->mark_next;
        mark_children(visual->pending, &work);
        mark_children(visual->committed, &work);
    }
    /* Clear weak pending-parent links while every victim is still allocated. */
    LIST_FOR_EACH_ENTRY(visual, &visuals, struct dcomp_visual, entry)
        if (!visual->marked)
            for (i = 0; i < visual->pending->child_count; ++i)
                if (visual->pending->children[i]->parent == visual) visual->pending->children[i]->parent = NULL;
    LIST_FOR_EACH_ENTRY_SAFE(visual, next, &visuals, struct dcomp_visual, entry)
        if (!visual->marked)
        {
            list_remove(&visual->entry);
            state_release(visual->pending, garbage);
            state_release(visual->committed, garbage);
            list_add_tail(&garbage->visuals, &visual->entry);
        }
}

static void garbage_destroy(struct garbage *garbage)
{
    struct visual_state *state, *next_state;
    struct dcomp_visual *visual, *next_visual;
    struct dcomp_target *target, *next_target;

    /* External COM calls and worker joins must never run under graph_lock. */
    LIST_FOR_EACH_ENTRY_SAFE(state, next_state, &garbage->states, struct visual_state, garbage_entry)
    {
        content_release(state->content);
        if (state->transform) dcomp_object_release(state->transform);
        if (state->clip) dcomp_object_release(state->clip);
        if (state->effect) dcomp_object_release(state->effect);
        input_sink_release(state->input);
        free(state->children);
        free(state);
    }
    LIST_FOR_EACH_ENTRY_SAFE(visual, next_visual, &garbage->visuals, struct dcomp_visual, entry)
    {
        if (visual->shared_endpoint) CloseHandle(visual->shared_endpoint);
        IDCompositionDevice_Release(&visual->device->IDCompositionDevice_iface);
        free(visual);
    }
    LIST_FOR_EACH_ENTRY_SAFE(target, next_target, &garbage->targets, struct dcomp_target, entry)
    {
        if (target->shared_endpoint) CloseHandle(target->shared_endpoint);
        if (target->input_regions) CloseHandle(target->input_regions);
        backend_release(target->backend);
        IDCompositionDevice_Release(&target->device->IDCompositionDevice_iface);
        free(target);
    }
}

static HRESULT acquire_system(struct dcomp_system **out)
{
    struct dcomp_system *system, *unused = NULL;
    HRESULT hr;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if ((system = shared_system)) ++system->refs;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (system) { *out = system; return S_OK; }
    if (!(system = calloc(1, sizeof(*system)))) return E_OUTOFMEMORY;
    if (FAILED(hr = dcomp_compositor_create(&system->compositor))) { free(system); return hr; }
    system->refs = 1;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (shared_system)
    {
        unused = system;
        system = shared_system;
        ++system->refs;
    }
    else shared_system = system;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (unused) { dcomp_compositor_destroy(unused->compositor); free(unused); }
    *out = system;
    return S_OK;
}

static ULONG WINAPI device_AddRef(IDCompositionDevice *iface)
{ return InterlockedIncrement(&device_from_iface(iface)->refs); }

static ULONG WINAPI device_Release(IDCompositionDevice *iface)
{
    struct dcomp_device *device = device_from_iface(iface);
    struct dcomp_system *system = device->system;
    ULONG refs = InterlockedDecrement(&device->refs);
    BOOL destroy;

    if (refs) return refs;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if ((destroy = !--system->refs)) shared_system = NULL;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (destroy)
    {
        dcomp_compositor_destroy_async(system->compositor);
        free(system);
    }
    if (device->backend) IWineDXGICompositionDevice_Release(device->backend);
    dcomp_rendering_device_release(device->rendering);
#ifdef __x86_64__
    if (device->completion_event) CloseHandle(device->completion_event);
#endif
    free(device);
    return 0;
}

#ifdef __x86_64__
static HRESULT WINAPI device_internal2_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    struct dcomp_device *device = device_internal2_from_iface(iface);

    return device_QueryInterface(&device->IDCompositionDevice_iface, iid, out);
}

static ULONG WINAPI device_internal2_AddRef(IUnknown *iface)
{
    struct dcomp_device *device = device_internal2_from_iface(iface);

    return device_AddRef(&device->IDCompositionDevice_iface);
}

static ULONG WINAPI device_internal2_Release(IUnknown *iface)
{
    struct dcomp_device *device = device_internal2_from_iface(iface);

    return device_Release(&device->IDCompositionDevice_iface);
}

static HRESULT WINAPI device_internal2_HintSize(IUnknown *iface, UINT width, UINT height)
{
    DWORD last_error = GetLastError();

    /* Windows treats these values only as allocation hints. This backend has
     * no shared surface atlas; backing textures are allocated per update. */
    TRACE("iface %p, width %u, height %u.\n", iface, width, height);
    SetLastError(last_error);
    return S_OK;
}

static HRESULT WINAPI device_internal2_unimplemented(IUnknown *iface, ...)
{
    FIXME("iface %p, unsupported IDCompositionDeviceInternal2 method.\n", iface);
    return E_NOTIMPL;
}

static HRESULT WINAPI device_internal2_SetCommitCompletionEvent(IUnknown *iface, HANDLE event)
{
    struct dcomp_device *device = device_internal2_from_iface(iface);
    HANDLE retained = NULL;
    HRESULT hr = S_OK;

    TRACE("iface %p, event %p.\n", iface, event);
    if (!event) return E_INVALIDARG;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (device->completion_event || device->commit_started) hr = E_ACCESSDENIED;
    else if (!DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &retained,
            EVENT_MODIFY_STATE, FALSE, 0))
        hr = HRESULT_FROM_WIN32(GetLastError());
    else device->completion_event = retained;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return hr;
}

static const struct dcomp_device_internal2_vtbl device_internal2_vtbl =
{
    {device_internal2_QueryInterface, device_internal2_AddRef, device_internal2_Release},
    device_internal2_HintSize,
    device_internal2_unimplemented,
    device_internal2_SetCommitCompletionEvent,
    {device_internal2_unimplemented, device_internal2_unimplemented},
    device_internal2_SetCommitCompletionEvent,
};
#endif

static HRESULT WINAPI device_QueryInterface(IDCompositionDevice *iface, REFIID iid, void **out)
{
    struct dcomp_device *device = device_from_iface(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDCompositionDevice)) *out = iface;
    else if (device->version >= 2 && (IsEqualGUID(iid, &IID_IDCompositionDevice2)
            || IsEqualGUID(iid, &IID_IDCompositionDesktopDevice)
#ifdef __x86_64__
            || IsEqualGUID(iid, &IID_IDCompositionDesktopDevicePartner6)
            || IsEqualGUID(iid, &IID_IDCompositionBatchDevice)
#endif
            ))
        *out = &device->IDCompositionDesktopDevice_iface;
    else if (device->version >= 2 && IsEqualGUID(iid, &IID_IDCompositionDevice3))
        *out = &device->IDCompositionDevice3_iface;
#ifdef __x86_64__
    else if (device->version >= 2 && IsEqualGUID(iid, &IID_IDCompositionDeviceInternal2))
        *out = &device->IDCompositionDeviceInternal2_iface;
#endif
    else return E_NOINTERFACE;
    device_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI visual_AddRef(IDCompositionVisual *iface)
{
    struct dcomp_visual *visual = visual_from_iface(iface);
    ULONG refs;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    refs = ++visual->refs;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return refs;
}

/* Dropping an external reference cannot make this subtree unreachable if a
 * pending ancestor is still an external root. Avoid a whole-graph collection
 * for the usual release-after-insertion case. A mere parent pointer is not
 * enough: pending and committed edges may jointly form an unrooted cycle. */
static BOOL externally_owned_ancestor(struct dcomp_visual *visual)
{
    if (visual->root_target) return TRUE;
    for (visual = visual->parent; visual; visual = visual->parent)
        if (visual->refs || visual->root_target) return TRUE;
    return FALSE;
}

static ULONG WINAPI visual_Release(IDCompositionVisual *iface)
{
    struct dcomp_visual *visual = visual_from_iface(iface);
    struct garbage garbage;
    ULONG refs;

    garbage_init(&garbage);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (!(refs = --visual->refs) && !externally_owned_ancestor(visual)) collect_visuals(&garbage);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    garbage_destroy(&garbage);
    return refs;
}

#ifdef __x86_64__
static HRESULT WINAPI visual_restricted_unimplemented(IDCompositionVisual2 *iface, ...)
{
    FIXME("iface %p, unsupported restricted visual method.\n", iface);
    return E_NOTIMPL;
}
#endif

static HRESULT WINAPI visual_QueryInterface(IDCompositionVisual *iface, REFIID iid, void **out)
{
    struct dcomp_visual *visual = visual_from_iface(iface);

    if (!out)
    {
#ifdef __x86_64__
        if (iid && IsEqualGUID(iid, &IID_IDCompositionVisualRestricted)) return E_INVALIDARG;
#endif
        return E_POINTER;
    }
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDCompositionVisual)) *out = iface;
    else if (visual->device->version >= 2 && IsEqualGUID(iid, &IID_IDCompositionVisual2))
        *out = &visual->IDCompositionVisual2_iface;
#ifdef __x86_64__
    else if (IsEqualGUID(iid, &IID_IDCompositionVisualRestricted))
        *out = &visual->IDCompositionVisual2_iface;
#endif
    else
    {
        TRACE("visual %p rejected iid %s.\n", visual, debugstr_guid(iid));
        return E_NOINTERFACE;
    }
    TRACE("visual %p accepted iid %s as %p.\n", visual, debugstr_guid(iid), *out);
    visual_AddRef(iface);
    return S_OK;
}

static struct dcomp_visual *checked_visual(IDCompositionVisual *iface)
{
    if (!iface) return NULL;
    if (iface->lpVtbl == &visual_vtbl) return visual_from_iface(iface);
    if ((const void *)iface->lpVtbl == &visual2_vtbl) return visual2_from_iface((IDCompositionVisual2 *)iface);
#ifdef __x86_64__
    if ((const void *)iface->lpVtbl == &visual_restricted_vtbl.visual2)
        return visual2_from_iface((IDCompositionVisual2 *)iface);
#endif
    return NULL;
}

static struct visual_state *lock_state(struct dcomp_visual *visual, struct garbage *garbage)
{
    garbage_init(garbage);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (writable_state(visual, garbage)) return visual->pending;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    garbage_destroy(garbage);
    return NULL;
}

static void unlock_state(struct garbage *garbage)
{
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    garbage_destroy(garbage);
}

#ifdef __x86_64__
static HRESULT visual_restricted_set_layout(IDCompositionVisual2 *iface, unsigned int property, float value)
{
    struct dcomp_visual *visual = visual2_from_iface(iface);
    struct visual_state *state;
    struct garbage garbage;

    TRACE("iface %p, property %u, value %f.\n", iface, property, value);

    /* The native scalar differential covers finite validation for absolute
     * size and relative offset. The relative-size invalid-value contract has
     * not been established, so retain its value instead of inventing one. */
    if (property < 4 && !isfinite(value)) return E_INVALIDARG;
    if (!(state = lock_state(visual, &garbage))) return E_OUTOFMEMORY;
    if (property < 2) state->size[property] = value;
    else if (property < 4) state->relative_offset[property - 2] = value;
    else state->relative_size[property - 4] = value;
    unlock_state(&garbage);
    return S_OK;
}

static HRESULT WINAPI visual_restricted_SetInputSink(IDCompositionVisual2 *iface, HANDLE handle)
{
    struct dcomp_visual *visual = visual2_from_iface(iface);
    struct wine_dcomp_input_update request = {0};
    struct dcomp_input_sink *sink = NULL, *old;
    struct visual_state *state;
    struct garbage garbage;
    HRESULT hr;

    TRACE("iface %p, sink %p.\n", iface, handle);
    if (handle)
    {
        if (!(sink = calloc(1, sizeof(*sink)))) return E_OUTOFMEMORY;
        request.version = WINE_DCOMP_INPUT_VERSION;
        request.operation = WINE_DCOMP_INPUT_RETAIN;
        request.handle = (UINT_PTR)handle;
        hr = dcomp_shared_status_to_hresult(NtWineDCompAttach(&request, sizeof(request)));
        if (FAILED(hr))
        {
            free(sink);
            return hr;
        }
        sink->refs = 1;
        sink->handle = (HANDLE)(UINT_PTR)request.handle;
    }
    if (!(state = lock_state(visual, &garbage)))
    {
        input_sink_release(sink);
        return E_OUTOFMEMORY;
    }
    old = state->input;
    state->input = sink;
    unlock_state(&garbage);
    input_sink_release(old);
    return S_OK;
}

static HRESULT WINAPI visual_restricted_SetWidth(IDCompositionVisual2 *iface, float value)
{
    return visual_restricted_set_layout(iface, 0, value);
}

static HRESULT WINAPI visual_restricted_SetHeight(IDCompositionVisual2 *iface, float value)
{
    return visual_restricted_set_layout(iface, 1, value);
}

static HRESULT WINAPI visual_restricted_SetRelativeOffsetX(IDCompositionVisual2 *iface, float value)
{
    return visual_restricted_set_layout(iface, 2, value);
}

static HRESULT WINAPI visual_restricted_SetRelativeOffsetY(IDCompositionVisual2 *iface, float value)
{
    return visual_restricted_set_layout(iface, 3, value);
}

static HRESULT WINAPI visual_restricted_SetRelativeWidth(IDCompositionVisual2 *iface, float value)
{
    return visual_restricted_set_layout(iface, 4, value);
}

static HRESULT WINAPI visual_restricted_SetRelativeHeight(IDCompositionVisual2 *iface, float value)
{
    return visual_restricted_set_layout(iface, 5, value);
}

#endif

static HRESULT set_offset(IDCompositionVisual *iface, unsigned int axis, float value)
{
    struct garbage garbage;
    struct visual_state *state;

    if (!isfinite(value)) return E_INVALIDARG;
    if (!(state = lock_state(visual_from_iface(iface), &garbage))) return E_OUTOFMEMORY;
    state->geometry.offset[axis] = value;
    unlock_state(&garbage);
    return S_OK;
}

static HRESULT WINAPI visual_SetOffsetX(IDCompositionVisual *iface, float value) { return set_offset(iface, 0, value); }
static HRESULT WINAPI visual_SetOffsetY(IDCompositionVisual *iface, float value) { return set_offset(iface, 1, value); }
static HRESULT WINAPI visual_SetOffsetXAnimation(IDCompositionVisual *iface, IDCompositionAnimation *animation)
{ FIXME("Animation %p is not implemented.\n", animation); return E_NOTIMPL; }
static HRESULT WINAPI visual_SetOffsetYAnimation(IDCompositionVisual *iface, IDCompositionAnimation *animation)
{ FIXME("Animation %p is not implemented.\n", animation); return E_NOTIMPL; }

static HRESULT WINAPI visual_SetTransform(IDCompositionVisual *iface, const D2D_MATRIX_3X2_F *matrix)
{
    struct garbage garbage;
    struct visual_state *state;
    float values[6];
    struct dcomp_object *old;
    unsigned int i;

    if (!matrix) return E_INVALIDARG;
    memcpy(values, matrix, sizeof(values));
    for (i = 0; i < ARRAY_SIZE(values); ++i) if (!isfinite(values[i])) return E_INVALIDARG;
    if (!(state = lock_state(visual_from_iface(iface), &garbage))) return E_OUTOFMEMORY;
    memcpy(state->geometry.matrix, values, sizeof(values));
    old = state->transform;
    state->transform = NULL;
    unlock_state(&garbage);
    if (old) dcomp_object_release(old);
    return S_OK;
}

HRESULT dcomp_sprite_set_layout(IDCompositionVisual2 *iface, const D2D_MATRIX_3X2_F *matrix,
        float width, float height, float relative_width, float relative_height,
        float relative_x, float relative_y, float anchor_x, float anchor_y)
{
    struct dcomp_visual *visual = checked_visual((IDCompositionVisual *)iface);
    struct visual_state *state;
    struct dcomp_object *old;
    struct garbage garbage;

    if (!visual || !matrix) return E_INVALIDARG;
    if (matrix->_12 || matrix->_21) return E_NOTIMPL;
    if (!(state = lock_state(visual, &garbage))) return E_OUTOFMEMORY;
    memcpy(state->geometry.matrix, matrix, sizeof(state->geometry.matrix));
    state->geometry.offset[0] = state->geometry.offset[1] = 0;
    state->size[0] = width;
    state->size[1] = height;
    state->relative_size[0] = relative_width;
    state->relative_size[1] = relative_height;
    state->relative_offset[0] = relative_x;
    state->relative_offset[1] = relative_y;
    state->sprite_anchor[0] = anchor_x;
    state->sprite_anchor[1] = anchor_y;
    state->sprite_layout = TRUE;
    old = state->transform;
    state->transform = NULL;
    unlock_state(&garbage);
    if (old) dcomp_object_release(old);
    return S_OK;
}

static HRESULT WINAPI visual_SetTransformObject(IDCompositionVisual *iface, IDCompositionTransform *transform)
{
    struct dcomp_visual *visual = visual_from_iface(iface);
    struct dcomp_object *object = dcomp_transform_from_iface(transform), *old;
    D2D_MATRIX_3X2_F identity = {.m11 = 1.0f, .m22 = 1.0f};
    struct visual_state *state;
    struct garbage garbage;

    if (!transform) return visual_SetTransform(iface, &identity);
    if (!object || !dcomp_object_has_device(object, &visual->device->IDCompositionDevice_iface)) return E_INVALIDARG;
    if (!(state = lock_state(visual, &garbage))) return E_OUTOFMEMORY;
    dcomp_object_addref(object);
    old = state->transform;
    state->transform = object;
    unlock_state(&garbage);
    if (old) dcomp_object_release(old);
    return S_OK;
}

static HRESULT WINAPI visual_SetTransformParent(IDCompositionVisual *iface, IDCompositionVisual *parent)
{
    /* Only the ordinary parent coordinate system is currently supported. */
    return parent ? E_NOTIMPL : S_OK;
}

static HRESULT WINAPI visual_SetEffect(IDCompositionVisual *iface, IDCompositionEffect *effect)
{
    struct dcomp_visual *visual = visual_from_iface(iface);
    struct dcomp_object *object = dcomp_effect_from_iface(effect), *old;
    struct visual_state *state;
    struct garbage garbage;

    if (effect && (!object || !dcomp_object_has_device(object, &visual->device->IDCompositionDevice_iface)))
        return E_INVALIDARG;
    if (!(state = lock_state(visual, &garbage))) return E_OUTOFMEMORY;
    if (object) dcomp_object_addref(object);
    old = state->effect;
    state->effect = object;
    unlock_state(&garbage);
    if (old) dcomp_object_release(old);
    return S_OK;
}

static HRESULT WINAPI visual_SetBitmapInterpolationMode(IDCompositionVisual *iface,
        enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE mode)
{
    enum dcomp_scene_filter filter;
    struct visual_state *state;
    struct garbage garbage;

    switch (mode)
    {
        case DCOMPOSITION_BITMAP_INTERPOLATION_MODE_INHERIT: filter = DCOMP_FILTER_INHERIT; break;
        case DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR: filter = DCOMP_FILTER_NEAREST; break;
        case DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR: filter = DCOMP_FILTER_LINEAR; break;
        default: return E_INVALIDARG;
    }
    if (!(state = lock_state(visual_from_iface(iface), &garbage))) return E_OUTOFMEMORY;
    state->geometry.filter = filter;
    unlock_state(&garbage);
    return S_OK;
}

static HRESULT WINAPI visual_SetBorderMode(IDCompositionVisual *iface, enum DCOMPOSITION_BORDER_MODE mode)
{
    struct visual_state *state;
    struct garbage garbage;

    TRACE("iface %p, mode %#x.\n", iface, mode);

    if (mode != DCOMPOSITION_BORDER_MODE_SOFT && mode != DCOMPOSITION_BORDER_MODE_HARD
            && mode != DCOMPOSITION_BORDER_MODE_INHERIT) return E_INVALIDARG;
    if (!(state = lock_state(visual_from_iface(iface), &garbage))) return E_OUTOFMEMORY;
    state->border = mode;
    unlock_state(&garbage);
    return S_OK;
}

static HRESULT WINAPI visual_SetCompositeMode(IDCompositionVisual *iface, enum DCOMPOSITION_COMPOSITE_MODE mode)
{
    struct visual_state *state;
    struct garbage garbage;

    if (mode == DCOMPOSITION_COMPOSITE_MODE_DESTINATION_INVERT || mode == DCOMPOSITION_COMPOSITE_MODE_MIN_BLEND)
        return E_NOTIMPL;
    if (mode != DCOMPOSITION_COMPOSITE_MODE_SOURCE_OVER && mode != DCOMPOSITION_COMPOSITE_MODE_INHERIT) return E_INVALIDARG;
    if (!(state = lock_state(visual_from_iface(iface), &garbage))) return E_OUTOFMEMORY;
    state->composite = mode;
    unlock_state(&garbage);
    return S_OK;
}

static HRESULT WINAPI visual_SetClip(IDCompositionVisual *iface, const D2D_RECT_F *rect)
{
    struct garbage garbage;
    struct visual_state *state;
    float values[4];
    struct dcomp_object *old;
    unsigned int i;

    if (!rect) return E_INVALIDARG;
    memcpy(values, rect, sizeof(values));
    for (i = 0; i < ARRAY_SIZE(values); ++i)
    {
        if (!isfinite(values[i])) return E_INVALIDARG;
        if (values[i] > 2097152.0f) values[i] = 2097152.0f;
        if (values[i] < -2097152.0f) values[i] = -2097152.0f;
    }
    if (!(state = lock_state(visual_from_iface(iface), &garbage))) return E_OUTOFMEMORY;
    memcpy(state->geometry.clip, values, sizeof(values));
    state->geometry.has_clip = TRUE;
    old = state->clip;
    state->clip = NULL;
    unlock_state(&garbage);
    if (old) dcomp_object_release(old);
    return S_OK;
}

static HRESULT WINAPI visual_SetClipObject(IDCompositionVisual *iface, IDCompositionClip *clip)
{
    struct dcomp_visual *visual = visual_from_iface(iface);
    struct dcomp_object *object = dcomp_clip_from_iface(clip), *old;
    struct garbage garbage;
    struct visual_state *state;

    if (clip && (!object || !dcomp_object_has_device(object, &visual->device->IDCompositionDevice_iface)))
        return E_INVALIDARG;
    if (!(state = lock_state(visual, &garbage))) return E_OUTOFMEMORY;
    if (object) dcomp_object_addref(object);
    old = state->clip;
    state->clip = object;
    state->geometry.has_clip = !!object;
    unlock_state(&garbage);
    if (old) dcomp_object_release(old);
    return S_OK;
}

static HRESULT create_content(struct dcomp_device *owner, IUnknown *object, struct content **out)
{
    struct content *content;
    IDCompositionSurface *surface;
    struct dcomp_surface *impl;
    IDXGISwapChain1 *swapchain;
    DXGI_SWAP_CHAIN_DESC1 desc;
    HRESULT hr;

    *out = NULL;
    if (!object) return S_OK;
    if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IDCompositionSurface, (void **)&surface)))
    {
        impl = dcomp_surface_from_iface(surface);
        if (!impl || !dcomp_surface_has_device(impl, &owner->IDCompositionDevice_iface))
        { IDCompositionSurface_Release(surface); return E_INVALIDARG; }
        if (!(content = calloc(1, sizeof(*content))))
        { IDCompositionSurface_Release(surface); return E_OUTOFMEMORY; }
        content->refs = 1;
        content->surface = impl;
        content->alpha = dcomp_surface_alpha(impl);
        *out = content;
        return S_OK;
    }
    if (FAILED(IUnknown_QueryInterface(object, &IID_IDXGISwapChain1, (void **)&swapchain))) return E_NOTIMPL;
    if (!(content = calloc(1, sizeof(*content)))) { IDXGISwapChain1_Release(swapchain); return E_OUTOFMEMORY; }
    content->refs = 1;
    if (SUCCEEDED(hr = IDXGISwapChain1_GetDesc1(swapchain, &desc)))
    {
        if (desc.AlphaMode != DXGI_ALPHA_MODE_PREMULTIPLIED && desc.AlphaMode != DXGI_ALPHA_MODE_IGNORE)
            hr = E_NOTIMPL;
        else
        {
            content->alpha = desc.AlphaMode;
            content->width = desc.Width;
            content->height = desc.Height;
        }
    }
    if (SUCCEEDED(hr)) hr = IDXGISwapChain1_QueryInterface(swapchain,
            &IID_IWineDXGICompositionSwapChain2, (void **)&content->source);
    IDXGISwapChain1_Release(swapchain);
    if (FAILED(hr))
    {
        if (content->source) IWineDXGICompositionSwapChain2_Release(content->source);
        free(content);
        return hr;
    }
    *out = content;
    return S_OK;
}

static HRESULT WINAPI visual_SetContent(IDCompositionVisual *iface, IUnknown *object)
{
    struct visual_state *state;
    struct content *content, *old;
    struct garbage garbage;
    HRESULT hr;

    /* The input object and displaced content can release their owner while
     * QueryInterface or Release calls back into application code. */
    visual_AddRef(iface);
    if (FAILED(hr = create_content(visual_from_iface(iface)->device, object, &content))) goto done;
    if (!(state = lock_state(visual_from_iface(iface), &garbage)))
    {
        content_release(content);
        hr = E_OUTOFMEMORY;
        goto done;
    }
    old = state->content;
    state->content = content;
    unlock_state(&garbage);
    content_release(old);
done:
    visual_Release(iface);
    return hr;
}

static HRESULT WINAPI visual_AddVisual(IDCompositionVisual *iface, IDCompositionVisual *child_iface,
        BOOL above, IDCompositionVisual *reference_iface)
{
    struct dcomp_visual *visual = visual_from_iface(iface), *child = checked_visual(child_iface);
    struct dcomp_visual *reference = checked_visual(reference_iface), *ancestor, **children;
    struct visual_state *state;
    struct garbage garbage;
    unsigned int position, i;
    HRESULT hr = E_INVALIDARG;

    if (!child || (reference_iface && !reference)) return E_INVALIDARG;
    garbage_init(&garbage);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (child->parent || child->root_target) goto done;
    for (ancestor = visual; ancestor; ancestor = ancestor->parent) if (ancestor == child) goto done;
    state = visual->pending;
    if (reference)
    {
        for (i = 0; i < state->child_count; ++i) if (state->children[i] == reference) break;
        if (i == state->child_count) goto done;
        position = i + !!above;
    }
    else position = above ? 0 : state->child_count;
    hr = E_OUTOFMEMORY;
    if (state->child_count == UINT_MAX || !writable_state(visual, &garbage)) goto done;
    state = visual->pending;
    if (!(children = calloc((size_t)state->child_count + 1, sizeof(*children)))) goto done;
    if (position) memcpy(children, state->children, position * sizeof(*children));
    children[position] = child;
    if (position < state->child_count) memcpy(children + position + 1, state->children + position,
            (state->child_count - position) * sizeof(*children));
    free(state->children);
    state->children = children;
    ++state->child_count;
    child->parent = visual;
    hr = S_OK;
done:
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    garbage_destroy(&garbage);
    return hr;
}

static HRESULT WINAPI visual_RemoveVisual(IDCompositionVisual *iface, IDCompositionVisual *child_iface)
{
    struct dcomp_visual *visual = visual_from_iface(iface), *child = checked_visual(child_iface);
    struct visual_state *state;
    struct garbage garbage;
    unsigned int i;
    HRESULT hr = E_INVALIDARG;

    if (!child) return E_INVALIDARG;
    garbage_init(&garbage);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (child->parent != visual) goto done;
    if (!writable_state(visual, &garbage)) { hr = E_OUTOFMEMORY; goto done; }
    state = visual->pending;
    for (i = 0; i < state->child_count; ++i) if (state->children[i] == child) break;
    memmove(state->children + i, state->children + i + 1, (state->child_count - i - 1) * sizeof(*state->children));
    --state->child_count;
    child->parent = NULL;
    collect_visuals(&garbage);
    hr = S_OK;
done:
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    garbage_destroy(&garbage);
    return hr;
}

static HRESULT WINAPI visual_RemoveAllVisuals(IDCompositionVisual *iface)
{
    struct dcomp_visual *visual = visual_from_iface(iface);
    struct visual_state *state;
    struct garbage garbage;
    unsigned int i;

    if (!(state = lock_state(visual, &garbage))) return E_OUTOFMEMORY;
    for (i = 0; i < state->child_count; ++i) state->children[i]->parent = NULL;
    free(state->children);
    state->children = NULL;
    state->child_count = 0;
    collect_visuals(&garbage);
    unlock_state(&garbage);
    return S_OK;
}

static const IDCompositionVisualVtbl visual_vtbl =
{
    visual_QueryInterface, visual_AddRef, visual_Release,
    visual_SetOffsetXAnimation, visual_SetOffsetX, visual_SetOffsetYAnimation, visual_SetOffsetY,
    visual_SetTransformObject, visual_SetTransform, visual_SetTransformParent, visual_SetEffect,
    visual_SetBitmapInterpolationMode, visual_SetBorderMode, visual_SetClipObject, visual_SetClip,
    visual_SetContent, visual_AddVisual, visual_RemoveVisual, visual_RemoveAllVisuals, visual_SetCompositeMode,
};

static HRESULT WINAPI visual2_QueryInterface(IDCompositionVisual2 *iface, REFIID iid, void **out)
{
    return visual_QueryInterface(&visual2_from_iface(iface)->IDCompositionVisual_iface, iid, out);
}

static ULONG WINAPI visual2_AddRef(IDCompositionVisual2 *iface)
{
    return visual_AddRef(&visual2_from_iface(iface)->IDCompositionVisual_iface);
}

static ULONG WINAPI visual2_Release(IDCompositionVisual2 *iface)
{
    return visual_Release(&visual2_from_iface(iface)->IDCompositionVisual_iface);
}

static HRESULT WINAPI visual2_SetOffsetXAnimation(IDCompositionVisual2 *iface, IDCompositionAnimation *animation)
{
    return visual_SetOffsetXAnimation(&visual2_from_iface(iface)->IDCompositionVisual_iface, animation);
}

static HRESULT WINAPI visual2_SetOffsetX(IDCompositionVisual2 *iface, float value)
{
    return visual_SetOffsetX(&visual2_from_iface(iface)->IDCompositionVisual_iface, value);
}

static HRESULT WINAPI visual2_SetOffsetYAnimation(IDCompositionVisual2 *iface, IDCompositionAnimation *animation)
{
    return visual_SetOffsetYAnimation(&visual2_from_iface(iface)->IDCompositionVisual_iface, animation);
}

static HRESULT WINAPI visual2_SetOffsetY(IDCompositionVisual2 *iface, float value)
{
    return visual_SetOffsetY(&visual2_from_iface(iface)->IDCompositionVisual_iface, value);
}

static HRESULT WINAPI visual2_SetTransformObject(IDCompositionVisual2 *iface, IDCompositionTransform *transform)
{
    return visual_SetTransformObject(&visual2_from_iface(iface)->IDCompositionVisual_iface, transform);
}

static HRESULT WINAPI visual2_SetTransform(IDCompositionVisual2 *iface, const D2D_MATRIX_3X2_F *matrix)
{
    return visual_SetTransform(&visual2_from_iface(iface)->IDCompositionVisual_iface, matrix);
}

static HRESULT WINAPI visual2_SetTransformParent(IDCompositionVisual2 *iface, IDCompositionVisual *parent)
{
    return visual_SetTransformParent(&visual2_from_iface(iface)->IDCompositionVisual_iface, parent);
}

static HRESULT WINAPI visual2_SetEffect(IDCompositionVisual2 *iface, IDCompositionEffect *effect)
{
    return visual_SetEffect(&visual2_from_iface(iface)->IDCompositionVisual_iface, effect);
}

static HRESULT WINAPI visual2_SetBitmapInterpolationMode(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE mode)
{
    return visual_SetBitmapInterpolationMode(&visual2_from_iface(iface)->IDCompositionVisual_iface, mode);
}

static HRESULT WINAPI visual2_SetBorderMode(IDCompositionVisual2 *iface, enum DCOMPOSITION_BORDER_MODE mode)
{
    return visual_SetBorderMode(&visual2_from_iface(iface)->IDCompositionVisual_iface, mode);
}

static HRESULT WINAPI visual2_SetClipObject(IDCompositionVisual2 *iface, IDCompositionClip *clip)
{
    return visual_SetClipObject(&visual2_from_iface(iface)->IDCompositionVisual_iface, clip);
}

static HRESULT WINAPI visual2_SetClip(IDCompositionVisual2 *iface, const D2D_RECT_F *rect)
{
    return visual_SetClip(&visual2_from_iface(iface)->IDCompositionVisual_iface, rect);
}

static HRESULT WINAPI visual2_SetContent(IDCompositionVisual2 *iface, IUnknown *object)
{
    return visual_SetContent(&visual2_from_iface(iface)->IDCompositionVisual_iface, object);
}

static HRESULT WINAPI visual2_AddVisual(IDCompositionVisual2 *iface, IDCompositionVisual *child_iface,
        BOOL above, IDCompositionVisual *reference_iface)
{
    return visual_AddVisual(&visual2_from_iface(iface)->IDCompositionVisual_iface, child_iface, above, reference_iface);
}

static HRESULT WINAPI visual2_RemoveVisual(IDCompositionVisual2 *iface, IDCompositionVisual *child_iface)
{
    return visual_RemoveVisual(&visual2_from_iface(iface)->IDCompositionVisual_iface, child_iface);
}

static HRESULT WINAPI visual2_RemoveAllVisuals(IDCompositionVisual2 *iface)
{
    return visual_RemoveAllVisuals(&visual2_from_iface(iface)->IDCompositionVisual_iface);
}

static HRESULT WINAPI visual2_SetCompositeMode(IDCompositionVisual2 *iface, enum DCOMPOSITION_COMPOSITE_MODE mode)
{
    return visual_SetCompositeMode(&visual2_from_iface(iface)->IDCompositionVisual_iface, mode);
}

static HRESULT WINAPI visual2_SetOpacityMode(IDCompositionVisual2 *iface, enum DCOMPOSITION_OPACITY_MODE mode)
{
    if (mode != DCOMPOSITION_OPACITY_MODE_LAYER && mode != DCOMPOSITION_OPACITY_MODE_MULTIPLY
            && mode != DCOMPOSITION_OPACITY_MODE_INHERIT) return E_INVALIDARG;
    return E_NOTIMPL;
}

static HRESULT WINAPI visual2_SetBackFaceVisibility(IDCompositionVisual2 *iface, enum DCOMPOSITION_BACKFACE_VISIBILITY visibility)
{
    struct visual_state *state;
    struct garbage garbage;

    TRACE("iface %p, visibility %#x.\n", iface, visibility);

    if (visibility != DCOMPOSITION_BACKFACE_VISIBILITY_VISIBLE && visibility != DCOMPOSITION_BACKFACE_VISIBILITY_HIDDEN
            && visibility != DCOMPOSITION_BACKFACE_VISIBILITY_INHERIT) return E_INVALIDARG;
    if (!(state = lock_state(visual2_from_iface(iface), &garbage))) return E_OUTOFMEMORY;
    state->backface_visibility = visibility;
    unlock_state(&garbage);
    return S_OK;
}

static const IDCompositionVisual2Vtbl visual2_vtbl =
{
    visual2_QueryInterface,
    visual2_AddRef,
    visual2_Release,
    visual2_SetOffsetXAnimation,
    visual2_SetOffsetX,
    visual2_SetOffsetYAnimation,
    visual2_SetOffsetY,
    visual2_SetTransformObject,
    visual2_SetTransform,
    visual2_SetTransformParent,
    visual2_SetEffect,
    visual2_SetBitmapInterpolationMode,
    visual2_SetBorderMode,
    visual2_SetClipObject,
    visual2_SetClip,
    visual2_SetContent,
    visual2_AddVisual,
    visual2_RemoveVisual,
    visual2_RemoveAllVisuals,
    visual2_SetCompositeMode,
    visual2_SetOpacityMode, visual2_SetBackFaceVisibility,
};

#ifdef __x86_64__
static const struct dcomp_visual_restricted_vtbl visual_restricted_vtbl =
{
    {
        visual2_QueryInterface,
        visual2_AddRef,
        visual2_Release,
        visual2_SetOffsetXAnimation,
        visual2_SetOffsetX,
        visual2_SetOffsetYAnimation,
        visual2_SetOffsetY,
        visual2_SetTransformObject,
        visual2_SetTransform,
        visual2_SetTransformParent,
        visual2_SetEffect,
        visual2_SetBitmapInterpolationMode,
        visual2_SetBorderMode,
        visual2_SetClipObject,
        visual2_SetClip,
        visual2_SetContent,
        visual2_AddVisual,
        visual2_RemoveVisual,
        visual2_RemoveAllVisuals,
        visual2_SetCompositeMode,
        visual2_SetOpacityMode,
        visual2_SetBackFaceVisibility,
    },
    {[0 ... 12] = visual_restricted_unimplemented},
    visual_restricted_SetInputSink,
    visual_restricted_SetWidth,
    visual_restricted_SetHeight,
    visual_restricted_SetRelativeOffsetX,
    visual_restricted_SetRelativeOffsetY,
    visual_restricted_SetRelativeWidth,
    visual_restricted_SetRelativeHeight,
};
#endif

static ULONG WINAPI target_AddRef(IDCompositionTarget *iface)
{
    ULONG refs;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    refs = ++target_from_iface(iface)->refs;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return refs;
}

static ULONG WINAPI target_Release(IDCompositionTarget *iface)
{
    struct dcomp_target *target = target_from_iface(iface);
    struct target_backend *retire = NULL;
    struct dcomp_batch *idle = NULL;
    struct garbage garbage;
    ULONG refs;
    HRESULT hr;

    garbage_init(&garbage);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (!(refs = --target->refs))
    {
        if (graph_epoch != ~(UINT64)0) ++graph_epoch;
        retire = target->backend;
        if (retire) InterlockedIncrement(&retire->refs);
        if (target->pending) target->pending->root_target = NULL;
        target->pending = target->committed = NULL;
        list_remove(&target->entry);
        list_init(&target->entry);
        if (!target->pins)
        {
            list_add_tail(&garbage.targets, &target->entry);
            /* The last target keeps the compositor alive until garbage_destroy().
             * Release idle frames here so they don't outlive the caller's final
             * graphics device reference. Never wait for an active frame. */
            if (list_empty(&targets))
                idle = dcomp_compositor_take_idle(target->device->system->compositor);
        }
        collect_visuals(&garbage);
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (retire)
    {
        if (FAILED(hr = IWineDXGICompositionTarget5_retire(retire->target))) WARN("Target retirement failed, hr %#lx.\n", hr);
        backend_release(retire);
    }
    dcomp_compositor_discard(idle);
    garbage_destroy(&garbage);
    return refs;
}

static HRESULT WINAPI target_QueryInterface(IDCompositionTarget *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IDCompositionTarget)) return E_NOINTERFACE;
    target_AddRef(iface);
    *out = iface;
    return S_OK;
}

static HRESULT WINAPI target_SetRoot(IDCompositionTarget *iface, IDCompositionVisual *root_iface)
{
    struct dcomp_target *target = target_from_iface(iface);
    struct dcomp_visual *root = checked_visual(root_iface);
    struct garbage garbage;
    HRESULT hr = S_OK;

    if (root_iface && !root) return E_INVALIDARG;
    garbage_init(&garbage);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (root && (root->device != target->device || root->parent || (root->root_target && root->root_target != target)))
        hr = E_INVALIDARG;
    else
    {
        if (target->pending) target->pending->root_target = NULL;
        if ((target->pending = root)) root->root_target = target;
        collect_visuals(&garbage);
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    garbage_destroy(&garbage);
    return hr;
}

static const IDCompositionTargetVtbl target_vtbl = {target_QueryInterface, target_AddRef, target_Release, target_SetRoot};

static HRESULT WINAPI device_CreateVisual(IDCompositionDevice *iface, IDCompositionVisual **out)
{
    struct dcomp_visual *visual;
    struct visual_state *state;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(visual = calloc(1, sizeof(*visual)))) return E_OUTOFMEMORY;
    if (!(state = calloc(1, sizeof(*state)))) { free(visual); return E_OUTOFMEMORY; }
    visual->IDCompositionVisual_iface.lpVtbl = &visual_vtbl;
#ifdef __x86_64__
    visual->IDCompositionVisual2_iface.lpVtbl = &visual_restricted_vtbl.visual2;
#else
    visual->IDCompositionVisual2_iface.lpVtbl = &visual2_vtbl;
#endif
    visual->refs = 1;
    visual->device = device_from_iface(iface);
    device_AddRef(iface);
    state->refs = 2;
    state->geometry.matrix[0] = state->geometry.matrix[3] = 1.0f;
    state->geometry.parent = state->geometry.source = DCOMP_SCENE_NONE;
    state->geometry.filter = DCOMP_FILTER_INHERIT;
    state->border = DCOMPOSITION_BORDER_MODE_INHERIT;
    state->composite = DCOMPOSITION_COMPOSITE_MODE_INHERIT;
    state->backface_visibility = DCOMPOSITION_BACKFACE_VISIBILITY_INHERIT;
    visual->pending = visual->committed = state;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    list_add_tail(&visuals, &visual->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    *out = &visual->IDCompositionVisual_iface;
    return S_OK;
}

static HRESULT WINAPI device_CreateTargetForHwnd(IDCompositionDevice *iface, HWND hwnd, BOOL topmost, IDCompositionTarget **out)
{
    struct dcomp_device *device = device_from_iface(iface);
    struct dcomp_target *target;
    struct target_backend *backend;
    IWineDXGICompositionTarget *base;
    IWineDXGICompositionFactory *factory;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(target = calloc(1, sizeof(*target)))) return E_OUTOFMEMORY;
    if (!(backend = calloc(1, sizeof(*backend)))) { free(target); return E_OUTOFMEMORY; }
    if (device->backend)
        hr = IWineDXGICompositionDevice_create_target(device->backend, hwnd, topmost, &base);
    else if (SUCCEEDED(hr = CreateDXGIFactory1(&IID_IWineDXGICompositionFactory, (void **)&factory)))
    {
        hr = IWineDXGICompositionFactory_create_target(factory, hwnd, topmost, &base);
        IWineDXGICompositionFactory_Release(factory);
    }
    if (SUCCEEDED(hr))
    {
        hr = IWineDXGICompositionTarget_QueryInterface(base, &IID_IWineDXGICompositionTarget5, (void **)&backend->target);
        IWineDXGICompositionTarget_Release(base);
    }
    if (FAILED(hr)) { free(backend); free(target); return hr; }
    backend->refs = 1;
    target->backend = backend;
    target->refs = 1;
    target->device = device;
    target->hwnd = hwnd;
    target->topmost = topmost;
    device_AddRef(iface);
    target->IDCompositionTarget_iface.lpVtbl = &target_vtbl;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    list_add_tail(&targets, &target->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    *out = &target->IDCompositionTarget_iface;
    return S_OK;
}

static HRESULT create_shared_target(struct dcomp_device *device, struct dcomp_shared_resource *shared,
        HANDLE endpoint, IDCompositionTarget **out)
{
    struct dcomp_target *target;

    if (!(target = calloc(1, sizeof(*target)))) return E_OUTOFMEMORY;
    target->IDCompositionTarget_iface.lpVtbl = &target_vtbl;
    target->refs = 1;
    target->device = device;
    target->shared = shared;
    target->shared_endpoint = endpoint;
    device_AddRef(&device->IDCompositionDevice_iface);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    list_add_tail(&targets, &target->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    *out = &target->IDCompositionTarget_iface;
    return S_OK;
}

struct dcomp_input_frame
{
    struct wine_dcomp_input_region *regions;
    unsigned int count, capacity;
    struct wine_dcomp_input_update *request;
    UINT request_size;
};

struct scene_input
{
    struct dcomp_scene_node *nodes;
    struct dcomp_scene_source *sources;
    struct content **contents;
    struct dcomp_surface_snapshot *surface_sources;
    unsigned int content_count;
    struct target_backend *backend;
    struct dcomp_target *target;
    HWND hwnd;
    BOOL topmost;
    struct dcomp_input_frame input;
};
struct scene_inputs
{
    unsigned int count;
    struct scene_input *scenes;
    struct dcomp_scene_binding *bindings;
};
struct walk_entry { struct dcomp_visual *visual; unsigned int parent; };

static void release_inputs(struct scene_inputs *inputs)
{
    unsigned int i, j;

    for (i = 0; i < inputs->count; ++i)
    {
        for (j = 0; j < inputs->scenes[i].content_count; ++j)
        {
            dcomp_surface_release_snapshot(&inputs->scenes[i].surface_sources[j]);
            content_release(inputs->scenes[i].contents[j]);
        }
        backend_release(inputs->scenes[i].backend);
        free(inputs->scenes[i].nodes);
        free(inputs->scenes[i].sources);
        free(inputs->scenes[i].contents);
        free(inputs->scenes[i].surface_sources);
        free(inputs->scenes[i].input.regions);
        free(inputs->scenes[i].input.request);
    }
    free(inputs->scenes);
    free(inputs->bindings);
}

static struct visual_state *selected_state(struct dcomp_visual *visual, struct dcomp_device *device)
{
    return visual->device == device ? visual->pending : visual->committed;
}

static BOOL compose_input_matrix(double *out, const struct dcomp_scene_node *node, const double *parent)
{
    double local[6];
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(local); ++i)
    {
        if (!isfinite(node->matrix[i])) return FALSE;
        local[i] = node->matrix[i];
    }
    if (!isfinite(node->offset[0]) || !isfinite(node->offset[1])) return FALSE;
    local[4] += node->offset[0] * local[0] + node->offset[1] * local[2];
    local[5] += node->offset[0] * local[1] + node->offset[1] * local[3];
    if (parent)
    {
        out[0] = local[0] * parent[0] + local[1] * parent[2];
        out[1] = local[0] * parent[1] + local[1] * parent[3];
        out[2] = local[2] * parent[0] + local[3] * parent[2];
        out[3] = local[2] * parent[1] + local[3] * parent[3];
        out[4] = local[4] * parent[0] + local[5] * parent[2] + parent[4];
        out[5] = local[4] * parent[1] + local[5] * parent[3] + parent[5];
    }
    else memcpy(out, local, sizeof(local));
    for (i = 0; i < ARRAY_SIZE(local); ++i) if (!isfinite(out[i])) return FALSE;
    return TRUE;
}

static HRESULT capture_input_regions(struct scene_input *scene, const struct walk_entry *order,
        struct dcomp_device *device, unsigned int count)
{
    struct dcomp_input_sink **sinks = NULL, *sink;
    struct wine_dcomp_input_region *regions, *region;
    double (*matrices)[6] = NULL;
    BOOL *clipped = NULL;
    struct visual_state *state;
    const double *parent;
    double left, top, right, bottom, width, height;
    unsigned int i, capacity;
    HRESULT hr = E_OUTOFMEMORY;

    if (count && (!(matrices = calloc(count, sizeof(*matrices)))
            || !(sinks = calloc(count, sizeof(*sinks)))
            || !(clipped = calloc(count, sizeof(*clipped))))) goto done;
    for (i = 0; i < count; ++i)
    {
        parent = order[i].parent == DCOMP_SCENE_NONE ? NULL : matrices[order[i].parent];
        hr = E_INVALIDARG;
        if (!compose_input_matrix(matrices[i], &scene->nodes[i], parent)) goto done;
        state = selected_state(order[i].visual, device);
        sink = state->input;
        if (!sink && order[i].parent != DCOMP_SCENE_NONE) sink = sinks[order[i].parent];
        sinks[i] = sink;
        clipped[i] = scene->nodes[i].has_clip
                || (order[i].parent != DCOMP_SCENE_NONE && clipped[order[i].parent]);
        if (!sink || !state->content) continue;
        /* The measured contract is positive axis-aligned content bounds. */
        hr = E_NOTIMPL;
        if (clipped[i] || matrices[i][1] != 0.0 || matrices[i][2] != 0.0
                || matrices[i][0] < 0.0 || matrices[i][3] < 0.0) goto done;
        width = state->content->width;
        height = state->content->height;
        if (state->content->surface)
        {
            unsigned int w, h;

            dcomp_surface_get_size(state->content->surface, &device->surfaces, &w, &h);
            width = w;
            height = h;
        }
        else if (scene->nodes[i].layout_size[0] > 0.0f && scene->nodes[i].layout_size[1] > 0.0f)
        {
            width = scene->nodes[i].layout_size[0];
            height = scene->nodes[i].layout_size[1];
        }
        left = ceil(matrices[i][4]);
        top = ceil(matrices[i][5]);
        right = ceil(matrices[i][4] + width * matrices[i][0]);
        bottom = ceil(matrices[i][5] + height * matrices[i][3]);
        if (!isfinite(left) || !isfinite(top) || !isfinite(right) || !isfinite(bottom)
                || left < INT_MIN || top < INT_MIN || right > INT_MAX || bottom > INT_MAX
                || right < left || bottom < top) goto done;
        if (scene->input.count == WINE_DCOMP_INPUT_MAX_REGIONS) goto done;
        if (scene->input.count == scene->input.capacity)
        {
            capacity = scene->input.capacity ? scene->input.capacity * 2 : 8;
            if (capacity > WINE_DCOMP_INPUT_MAX_REGIONS) capacity = WINE_DCOMP_INPUT_MAX_REGIONS;
            if (!(regions = realloc(scene->input.regions, capacity * sizeof(*regions))))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            scene->input.regions = regions;
            scene->input.capacity = capacity;
        }
        region = &scene->input.regions[scene->input.count++];
        region->sink = (UINT_PTR)sink->handle;
        region->left = left;
        region->top = top;
        region->right = right;
        region->bottom = bottom;
        region->scale[0] = matrices[i][0];
        region->scale[1] = matrices[i][3];
        region->offset[0] = matrices[i][4];
        region->offset[1] = matrices[i][5];
    }
    hr = S_OK;
done:
    free(matrices);
    free(sinks);
    free(clipped);
    return hr;
}

static struct dcomp_visual *selected_shared_root(struct dcomp_shared_resource *shared,
        struct dcomp_device *device)
{
    struct dcomp_target *target;

    LIST_FOR_EACH_ENTRY(target, &targets, struct dcomp_target, entry)
        if (target->shared == shared && target->device == device) return target->pending;
    return shared->root;
}

static void target_layout_size(struct dcomp_target *target, float size[2])
{
    RECT client;

    size[0] = size[1] = 0.0f;
    if (target->hwnd && GetClientRect(target->hwnd, &client))
    {
        size[0] = max(client.right - client.left, 0);
        size[1] = max(client.bottom - client.top, 0);
    }
}

static HRESULT resolve_visual_layout(struct dcomp_scene_node *node, const struct visual_state *state,
        const float parent_size[2])
{
    float offset, size;
    unsigned int i;

    for (i = 0; i < 2; ++i)
    {
        offset = node->offset[i] + state->relative_offset[i] * parent_size[i];
        size = fmaxf(0.0f, state->size[i] + state->relative_size[i] * parent_size[i]);
        if (!isfinite(offset) || !isfinite(size)) return E_INVALIDARG;
        node->offset[i] = offset;
        node->layout_size[i] = size;
        if (state->sprite_layout)
        {
            /* The painted texel spans the resolved extent. Position it in parent coordinates. */
            node->matrix[4 + i] += offset - state->sprite_anchor[i] * size * node->matrix[3 * i];
            node->matrix[3 * i] *= size;
            node->offset[i] = 0;
        }
    }
    node->scale_content = state->content && !state->content->surface;
    return S_OK;
}

/* input_publish_lock and dcomp_graph_lock are held, in that order. */
static HRESULT capture_transaction(struct dcomp_device *device, struct transaction *tx, struct scene_inputs *inputs)
{
    struct dcomp_visual *visual, *root;
    struct dcomp_target *target;
    struct visual_state *state;
    struct scene_input *scene;
    struct dcomp_scene_binding *binding;
    struct walk_entry *stack = NULL, *order = NULL, entry;
    const float *parent_size;
    float root_size[2];
    unsigned int node_count = 0, visual_count = 0, scene_target_count = 0, target_count = 0;
    unsigned int i, j, index, count, depth;
    BOOL retired = FALSE;
    HRESULT hr = E_OUTOFMEMORY;

    memset(tx, 0, sizeof(*tx));
    list_init(&tx->entry);
    memset(inputs, 0, sizeof(*inputs));
    tx->epoch = graph_epoch;
    tx->resize_serial = device->surfaces.resize_serial;
    if (graph_epoch == ~(UINT64)0) return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    LIST_FOR_EACH_ENTRY(target, &targets, struct dcomp_target, entry)
    {
        if (!target->backend || !target->hwnd || IsWindow(target->hwnd)) continue;

        /* The public target and its visual tree can outlive the window. */
        if (target->input_regions) CloseHandle(target->input_regions);
        target->input_regions = NULL;
        target->hwnd = NULL;
        retired = TRUE;
    }
    if (retired) tx->epoch = ++graph_epoch;
    if (graph_epoch == ~(UINT64)0) return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    if (FAILED(hr = dcomp_objects_capture(&device->IDCompositionDevice_iface, &tx->objects, &tx->object_count))) return hr;
    if (FAILED(hr = dcomp_surfaces_capture(&device->surfaces, &tx->surfaces, &tx->surface_count))) return hr;
    hr = E_OUTOFMEMORY;
    LIST_FOR_EACH_ENTRY(visual, &visuals, struct dcomp_visual, entry)
    {
        if (node_count == UINT_MAX) return E_OUTOFMEMORY;
        ++node_count;
        if (visual->device == device) ++visual_count;
    }
    LIST_FOR_EACH_ENTRY(target, &targets, struct dcomp_target, entry)
    {
        if (target_count == UINT_MAX) return E_OUTOFMEMORY;
        ++target_count;
        if (target->backend && target->hwnd)
        {
            if (scene_target_count == UINT_MAX) return E_OUTOFMEMORY;
            ++scene_target_count;
        }
    }
    if ((visual_count && !(tx->visuals = calloc(visual_count, sizeof(*tx->visuals))))
            || (target_count && !(tx->targets = calloc(target_count, sizeof(*tx->targets))))) goto done;
    LIST_FOR_EACH_ENTRY(visual, &visuals, struct dcomp_visual, entry)
        if (visual->device == device)
        {
            ++visual->pending->refs;
            tx->visuals[tx->visual_count++] = (struct visual_snapshot){visual, visual->pending};
        }
    LIST_FOR_EACH_ENTRY(target, &targets, struct dcomp_target, entry)
    {
        BOOL own = target->device == device;

        ++target->pins;
        tx->targets[tx->target_count++] = (struct root_snapshot){target,
                own ? target->pending : target->committed, own};
    }
    list_add_tail(&transactions, &tx->entry);
    if (scene_target_count)
    {
        if (!(inputs->scenes = calloc(scene_target_count, sizeof(*inputs->scenes)))
                || !(inputs->bindings = calloc(scene_target_count, sizeof(*inputs->bindings)))) goto done;
        inputs->count = scene_target_count;
    }
    if (node_count && (!(stack = calloc(node_count, sizeof(*stack))) || !(order = calloc(node_count, sizeof(*order))))) goto done;
    if (!++visit_serial)
    {
        LIST_FOR_EACH_ENTRY(visual, &visuals, struct dcomp_visual, entry) visual->visit = 0;
        ++visit_serial;
    }
    index = 0;
    LIST_FOR_EACH_ENTRY(target, &targets, struct dcomp_target, entry)
    {
        if (!target->backend || !target->hwnd) continue;
        scene = &inputs->scenes[index];
        binding = &inputs->bindings[index++];
        scene->backend = target->backend;
        scene->target = target;
        scene->hwnd = target->hwnd;
        scene->topmost = target->topmost;
        InterlockedIncrement(&scene->backend->refs);
        binding->target = (IWineDXGICompositionTarget *)scene->backend->target;
        root = target->device == device ? target->pending : target->committed;
        count = depth = 0;
        if (root)
        {
            /* Mixed creator-device versions can conflict during reparenting.
             * Do not publish a cyclic or multiply-parented candidate. */
            hr = E_NOTIMPL;
            if (root->visit == visit_serial) goto done;
            root->visit = visit_serial;
            stack[depth++] = (struct walk_entry){root, DCOMP_SCENE_NONE};
        }
        while (depth)
        {
            entry = stack[--depth];
            visual = entry.visual;
            order[count] = entry;
            state = selected_state(visual, device);
            for (i = state->child_count; i; --i)
            {
                struct dcomp_visual *child = state->children[i - 1];
                hr = E_NOTIMPL;
                if (child->visit == visit_serial || depth == node_count) goto done;
                child->visit = visit_serial;
                stack[depth++] = (struct walk_entry){child, count};
            }
            if (visual->shared)
            {
                struct dcomp_visual *shared_root = selected_shared_root(visual->shared, device);

                if (shared_root)
                {
                    hr = E_NOTIMPL;
                    if (shared_root->visit == visit_serial || depth == node_count) goto done;
                    shared_root->visit = visit_serial;
                    stack[depth++] = (struct walk_entry){shared_root, count};
                }
            }
            ++count;
        }
        hr = E_OUTOFMEMORY;
        if (count && (!(scene->nodes = calloc(count, sizeof(*scene->nodes)))
                || !(scene->sources = calloc(count, sizeof(*scene->sources)))
                || !(scene->surface_sources = calloc(count, sizeof(*scene->surface_sources)))
                || !(scene->contents = calloc(count, sizeof(*scene->contents))))) goto done;
        binding->node_count = count;
        binding->nodes = scene->nodes;
        binding->sources = scene->sources;
        target_layout_size(target, root_size);
        for (i = 0; i < count; ++i)
        {
            state = selected_state(order[i].visual, device);
            scene->nodes[i] = state->geometry;
            if (state->transform && FAILED(hr = dcomp_transform_get_matrix(state->transform, scene->nodes[i].matrix)))
                goto done;
            if (state->clip) dcomp_clip_get_rect(state->clip, &device->IDCompositionDevice_iface, scene->nodes[i].clip);
            scene->nodes[i].parent = order[i].parent;
            scene->nodes[i].source = DCOMP_SCENE_NONE;
            parent_size = order[i].parent == DCOMP_SCENE_NONE
                    ? root_size : scene->nodes[order[i].parent].layout_size;
            if (FAILED(hr = resolve_visual_layout(&scene->nodes[i], state, parent_size))) goto done;
            if (!state->content) continue;
            j = binding->source_count++;
            scene->nodes[i].source = j;
            if (state->content->surface)
            {
                scene->sources[j].type = DCOMP_SOURCE_IMAGE;
                dcomp_surface_select(state->content->surface, &device->surfaces, &scene->surface_sources[j]);
            }
            else scene->sources[j].source = state->content->source;
            scene->sources[j].alpha_mode = state->content->alpha;
            scene->contents[scene->content_count++] = state->content;
            InterlockedIncrement(&state->content->refs);
        }
        if (FAILED(hr = capture_input_regions(scene, order, device, count))) goto done;
    }
    hr = S_OK;
done:
    free(stack);
    free(order);
    return hr;
}

static HRESULT prepare_input_updates(struct scene_inputs *inputs)
{
    struct dcomp_input_frame *frame;
    const struct scene_input *scene;
    struct wine_dcomp_input_update *request;
    SIZE_T size;
    unsigned int i;

    for (i = 0; i < inputs->count; ++i)
    {
        frame = &inputs->scenes[i].input;
        scene = &inputs->scenes[i];
        if (!frame->count) continue;
        size = sizeof(*request) + frame->count * sizeof(*frame->regions);
        if (size > UINT_MAX || !(request = calloc(1, size))) return E_OUTOFMEMORY;
        request->version = WINE_DCOMP_INPUT_VERSION;
        request->operation = WINE_DCOMP_INPUT_REGIONS;
        request->hwnd = (UINT_PTR)scene->hwnd;
        request->count = frame->count;
        request->topmost = scene->topmost;
        memcpy(request + 1, frame->regions, frame->count * sizeof(*frame->regions));
        frame->request = request;
        frame->request_size = size;
    }
    return S_OK;
}

static HRESULT publish_input_update(struct scene_input *scene)
{
    struct dcomp_input_frame *frame = &scene->input;
    struct dcomp_target *target = scene->target;
    HANDLE old = target->input_regions, retained;
    HRESULT hr;

    if (!frame->count)
    {
        if (old) CloseHandle(old);
        target->input_regions = NULL;
        return S_OK;
    }
    frame->request->handle = (UINT_PTR)old;
    hr = dcomp_shared_status_to_hresult(NtWineDCompAttach(frame->request, frame->request_size));
    if (FAILED(hr))
    {
        if (old) CloseHandle(old);
        target->input_regions = NULL;
        return hr;
    }
    retained = (HANDLE)(UINT_PTR)frame->request->handle;
    if (old && old != retained) CloseHandle(old);
    target->input_regions = retained;
    return S_OK;
}

static HRESULT publish_input_updates(struct scene_inputs *inputs)
{
    HRESULT hr = S_OK, current;
    unsigned int i;

    for (i = 0; i < inputs->count; ++i)
        if (FAILED(current = publish_input_update(&inputs->scenes[i])) && SUCCEEDED(hr)) hr = current;
    return hr;
}

static void finish_transaction(struct transaction *tx, BOOL adopt, struct garbage *garbage)
{
    struct dcomp_visual *visual;
    struct dcomp_target *target;
    unsigned int i;

    list_remove(&tx->entry);
    if (adopt)
    {
        dcomp_objects_adopt(tx->objects, tx->object_count);
        dcomp_surfaces_adopt(tx->surfaces, tx->surface_count);
    }
    for (i = 0; i < tx->visual_count; ++i)
    {
        visual = tx->visuals[i].visual;
        if (adopt)
        {
            state_release(visual->committed, garbage);
            visual->committed = tx->visuals[i].state;
        }
        else state_release(tx->visuals[i].state, garbage);
    }
    for (i = 0; i < tx->target_count; ++i)
    {
        target = tx->targets[i].target;
        if (adopt && tx->targets[i].adopt)
        {
            if (target->refs) target->committed = tx->targets[i].root;
            if (target->shared)
            {
                target->shared->root = tx->targets[i].root;
                TRACE("shared resource %s published root %p.\n",
                        wine_dbgstr_longlong(target->shared->id), tx->targets[i].root);
            }
        }
    }
    collect_visuals(garbage);
}

static void release_transaction_targets(struct transaction *tx, struct garbage *garbage)
{
    struct dcomp_target *target;
    unsigned int i;

    for (i = 0; i < tx->target_count; ++i)
    {
        target = tx->targets[i].target;
        if (!--target->pins && !target->refs) list_add_tail(&garbage->targets, &target->entry);
    }
    collect_visuals(garbage);
}

static HRESULT WINAPI device_Commit(IDCompositionDevice *iface)
{
    struct dcomp_device *device = device_from_iface(iface);
    struct dcomp_batch *batch, *displaced;
    struct scene_inputs inputs;
    struct transaction tx;
    struct garbage garbage;
    UINT64 serial;
    unsigned int i, j;
    BOOL retry, published, input_locked;
    HRESULT hr, input_hr;

    /* Releasing captured resources can call application code which drops the
     * last external device reference. Keep the device alive across retries. */
    device_AddRef(iface);
#ifdef __x86_64__
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    device->commit_started = TRUE;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
#endif
    for (;;)
    {
        garbage_init(&garbage);
        batch = displaced = NULL;
        published = FALSE;
        input_locked = FALSE;
        AcquireSRWLockExclusive(&input_publish_lock);
        AcquireSRWLockExclusive(&dcomp_graph_lock);
        hr = capture_transaction(device, &tx, &inputs);
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        ReleaseSRWLockExclusive(&input_publish_lock);
        if (SUCCEEDED(hr)) hr = prepare_input_updates(&inputs);
        if (SUCCEEDED(hr)) hr = dcomp_surfaces_prepare(tx.surfaces, tx.surface_count);
        if (SUCCEEDED(hr))
            for (i = 0; i < inputs.count; ++i)
                for (j = 0; j < inputs.bindings[i].source_count; ++j)
                    if (inputs.scenes[i].sources[j].type == DCOMP_SOURCE_IMAGE)
                        inputs.scenes[i].sources[j].image = dcomp_surface_image(
                                &inputs.scenes[i].surface_sources[j], tx.surfaces);
        if (SUCCEEDED(hr)) hr = dcomp_compositor_prepare_scenes(device->system->compositor,
                inputs.bindings, inputs.count, &batch);
#ifdef __x86_64__
        if (SUCCEEDED(hr) && device->completion_event)
            hr = dcomp_compositor_set_completion_event(batch, device->completion_event);
#endif
        if (SUCCEEDED(hr))
        {
            AcquireSRWLockExclusive(&input_publish_lock);
            input_locked = TRUE;
        }
        AcquireSRWLockExclusive(&dcomp_graph_lock);
        retry = tx.epoch != graph_epoch || tx.resize_serial != device->surfaces.resize_serial;
        if (!retry && SUCCEEDED(hr))
        {
            hr = dcomp_compositor_publish(device->system->compositor, batch, &serial, &displaced);
            if ((published = SUCCEEDED(hr)))
            {
                device->serial = serial;
                ++graph_epoch;
            }
        }
        finish_transaction(&tx, published, &garbage);
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        if (published && FAILED(input_hr = publish_input_updates(&inputs))) hr = input_hr;
        if (input_locked) ReleaseSRWLockExclusive(&input_publish_lock);
        AcquireSRWLockExclusive(&dcomp_graph_lock);
        release_transaction_targets(&tx, &garbage);
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        if (!published) dcomp_compositor_discard(batch);
        dcomp_compositor_discard(displaced);
        release_inputs(&inputs);
        dcomp_objects_release_capture(tx.objects, tx.object_count);
        dcomp_surfaces_release_capture(tx.surfaces, tx.surface_count);
        free(tx.visuals);
        free(tx.targets);
        garbage_destroy(&garbage);
        if (!retry) break;
        /* A concurrent commit, target release or surface resize changed
         * the scene during preparation. Recapture; never overwrite that state
         * with a stale batch. No external calls run under graph_lock. */
    }
    device_Release(iface);
    return hr;
}

static HRESULT WINAPI device_WaitForCommitCompletion(IDCompositionDevice *iface)
{
    struct dcomp_device *device = device_from_iface(iface);
    UINT64 serial;

    AcquireSRWLockShared(&dcomp_graph_lock);
    serial = device->serial;
    ReleaseSRWLockShared(&dcomp_graph_lock);
    return dcomp_compositor_wait(device->system->compositor, serial);
}

static HRESULT WINAPI device_CheckDeviceState(IDCompositionDevice *iface, BOOL *valid)
{
    struct dcomp_device *device = device_from_iface(iface);
    ID3D11Device *d3d_device;
    HRESULT hr;

    if (!valid) return E_POINTER;
    *valid = FALSE;
    if (!device->rendering) return E_NOTIMPL;
    if (FAILED(hr = IDXGIDevice_QueryInterface(device->rendering->dxgi, &IID_ID3D11Device, (void **)&d3d_device))) return hr;
    *valid = SUCCEEDED(ID3D11Device_GetDeviceRemovedReason(d3d_device));
    ID3D11Device_Release(d3d_device);
    return S_OK;
}

static HRESULT WINAPI device_GetFrameStatistics(IDCompositionDevice *iface, DCOMPOSITION_FRAME_STATISTICS *statistics)
{
    if (!statistics) return E_POINTER;
    memset(statistics, 0, sizeof(*statistics));
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateSurface(IDCompositionDevice *iface, UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, IDCompositionSurface **surface)
{
    struct dcomp_device *device = device_from_iface(iface);

    if (!surface) return E_POINTER;
    *surface = NULL;
    if (!device->rendering) return E_INVALIDARG;
    return dcomp_surface_create(iface, device->rendering, &device->surfaces, NULL, width, height,
            pixel_format, alpha_mode, surface);
}

static HRESULT WINAPI device_CreateVirtualSurface(IDCompositionDevice *iface, UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, IDCompositionVirtualSurface **surface)
{
    if (!surface) return E_POINTER;
    *surface = NULL;
    if (!device_from_iface(iface)->rendering) return E_INVALIDARG;
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateSurfaceFromHandle(IDCompositionDevice *iface, HANDLE handle, IUnknown **surface)
{
    if (!surface) return E_POINTER;
    *surface = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateSurfaceFromHwnd(IDCompositionDevice *iface, HWND hwnd, IUnknown **surface)
{
    if (!surface) return E_POINTER;
    *surface = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateTranslateTransform(IDCompositionDevice *iface, IDCompositionTranslateTransform **transform)
{
    return dcomp_object_create(iface, DCOMP_OBJECT_TRANSLATE, (void **)transform);
}

static HRESULT WINAPI device_CreateScaleTransform(IDCompositionDevice *iface, IDCompositionScaleTransform **transform)
{
    if (!transform) return E_INVALIDARG;
    return dcomp_object_create(iface, DCOMP_OBJECT_SCALE, (void **)transform);
}

static HRESULT WINAPI device_CreateRotateTransform(IDCompositionDevice *iface, IDCompositionRotateTransform **transform)
{
    return dcomp_object_create(iface, DCOMP_OBJECT_ROTATE, (void **)transform);
}

static HRESULT WINAPI device_CreateSkewTransform(IDCompositionDevice *iface, IDCompositionSkewTransform **transform)
{
    return dcomp_object_create(iface, DCOMP_OBJECT_SKEW, (void **)transform);
}

static HRESULT WINAPI device_CreateMatrixTransform(IDCompositionDevice *iface, IDCompositionMatrixTransform **transform)
{
    return dcomp_object_create(iface, DCOMP_OBJECT_MATRIX, (void **)transform);
}

static HRESULT WINAPI device_CreateTransformGroup(IDCompositionDevice *iface, IDCompositionTransform **transforms, UINT elements, IDCompositionTransform **transform_group)
{
    return dcomp_transform_group_create(iface, transforms, elements, transform_group);
}

static HRESULT WINAPI device_CreateTranslateTransform3D(IDCompositionDevice *iface, IDCompositionTranslateTransform3D **transform_3d)
{
    if (!transform_3d) return E_POINTER;
    *transform_3d = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateScaleTransform3D(IDCompositionDevice *iface, IDCompositionScaleTransform3D **transform_3d)
{
    if (!transform_3d) return E_POINTER;
    *transform_3d = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateRotateTransform3D(IDCompositionDevice *iface, IDCompositionRotateTransform3D **transform_3d)
{
    if (!transform_3d) return E_POINTER;
    *transform_3d = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateMatrixTransform3D(IDCompositionDevice *iface, IDCompositionMatrixTransform3D **transform_3d)
{
    if (!transform_3d) return E_INVALIDARG;
    return dcomp_object_create(iface, DCOMP_OBJECT_MATRIX3D, (void **)transform_3d);
}

static HRESULT WINAPI device_CreateTransform3DGroup(IDCompositionDevice *iface, IDCompositionTransform3D **transforms_3d, UINT elements, IDCompositionTransform3D **transform_3d_group)
{
    if (!transform_3d_group) return E_POINTER;
    *transform_3d_group = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI device_CreateEffectGroup(IDCompositionDevice *iface, IDCompositionEffectGroup **effect_group)
{
    if (!effect_group) return E_INVALIDARG;
    return dcomp_object_create(iface, DCOMP_OBJECT_EFFECT_GROUP, (void **)effect_group);
}

static HRESULT WINAPI device_CreateRectangleClip(IDCompositionDevice *iface, IDCompositionRectangleClip **clip)
{
    return dcomp_object_create(iface, DCOMP_OBJECT_CLIP, (void **)clip);
}

static HRESULT WINAPI device_CreateAnimation(IDCompositionDevice *iface, IDCompositionAnimation **animation)
{
    if (!animation) return E_POINTER;
    *animation = NULL;
    return E_NOTIMPL;
}

static const IDCompositionDeviceVtbl device_vtbl =
{
    device_QueryInterface, device_AddRef, device_Release,
    device_Commit, device_WaitForCommitCompletion, device_GetFrameStatistics,
    device_CreateTargetForHwnd, device_CreateVisual,
    device_CreateSurface,
    device_CreateVirtualSurface,
    device_CreateSurfaceFromHandle,
    device_CreateSurfaceFromHwnd,
    device_CreateTranslateTransform,
    device_CreateScaleTransform,
    device_CreateRotateTransform,
    device_CreateSkewTransform,
    device_CreateMatrixTransform,
    device_CreateTransformGroup,
    device_CreateTranslateTransform3D,
    device_CreateScaleTransform3D,
    device_CreateRotateTransform3D,
    device_CreateMatrixTransform3D,
    device_CreateTransform3DGroup,
    device_CreateEffectGroup,
    device_CreateRectangleClip,
    device_CreateAnimation,
    device_CheckDeviceState,
};

static HRESULT WINAPI device2_QueryInterface(IDCompositionDesktopDevice *iface, REFIID iid, void **out)
{
    return device_QueryInterface(&device2_from_iface(iface)->IDCompositionDevice_iface, iid, out);
}

static ULONG WINAPI device2_AddRef(IDCompositionDesktopDevice *iface)
{
    return device_AddRef(&device2_from_iface(iface)->IDCompositionDevice_iface);
}

static ULONG WINAPI device2_Release(IDCompositionDesktopDevice *iface)
{
    return device_Release(&device2_from_iface(iface)->IDCompositionDevice_iface);
}

static HRESULT WINAPI device2_Commit(IDCompositionDesktopDevice *iface)
{
    return device_Commit(&device2_from_iface(iface)->IDCompositionDevice_iface);
}

static HRESULT WINAPI device2_WaitForCommitCompletion(IDCompositionDesktopDevice *iface)
{
    return device_WaitForCommitCompletion(&device2_from_iface(iface)->IDCompositionDevice_iface);
}

static HRESULT WINAPI device2_GetFrameStatistics(IDCompositionDesktopDevice *iface, DCOMPOSITION_FRAME_STATISTICS *statistics)
{
    return device_GetFrameStatistics(&device2_from_iface(iface)->IDCompositionDevice_iface, statistics);
}

static HRESULT WINAPI device2_CreateSurface(IDCompositionDesktopDevice *iface, UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, IDCompositionSurface **surface)
{
    return device_CreateSurface(&device2_from_iface(iface)->IDCompositionDevice_iface, width, height, pixel_format, alpha_mode, surface);
}

static HRESULT WINAPI device2_CreateVirtualSurface(IDCompositionDesktopDevice *iface, UINT width, UINT height, DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, IDCompositionVirtualSurface **surface)
{
    return device_CreateVirtualSurface(&device2_from_iface(iface)->IDCompositionDevice_iface, width, height, pixel_format, alpha_mode, surface);
}

static HRESULT WINAPI device2_CreateTranslateTransform(IDCompositionDesktopDevice *iface, IDCompositionTranslateTransform **transform)
{
    return device_CreateTranslateTransform(&device2_from_iface(iface)->IDCompositionDevice_iface, transform);
}

static HRESULT WINAPI device2_CreateScaleTransform(IDCompositionDesktopDevice *iface, IDCompositionScaleTransform **transform)
{
    return device_CreateScaleTransform(&device2_from_iface(iface)->IDCompositionDevice_iface, transform);
}

static HRESULT WINAPI device2_CreateRotateTransform(IDCompositionDesktopDevice *iface, IDCompositionRotateTransform **transform)
{
    return device_CreateRotateTransform(&device2_from_iface(iface)->IDCompositionDevice_iface, transform);
}

static HRESULT WINAPI device2_CreateSkewTransform(IDCompositionDesktopDevice *iface, IDCompositionSkewTransform **transform)
{
    return device_CreateSkewTransform(&device2_from_iface(iface)->IDCompositionDevice_iface, transform);
}

static HRESULT WINAPI device2_CreateMatrixTransform(IDCompositionDesktopDevice *iface, IDCompositionMatrixTransform **transform)
{
    return device_CreateMatrixTransform(&device2_from_iface(iface)->IDCompositionDevice_iface, transform);
}

static HRESULT WINAPI device2_CreateTransformGroup(IDCompositionDesktopDevice *iface, IDCompositionTransform **transforms, UINT elements, IDCompositionTransform **transform_group)
{
    return device_CreateTransformGroup(&device2_from_iface(iface)->IDCompositionDevice_iface, transforms, elements, transform_group);
}

static HRESULT WINAPI device2_CreateTranslateTransform3D(IDCompositionDesktopDevice *iface, IDCompositionTranslateTransform3D **transform_3d)
{
    return device_CreateTranslateTransform3D(&device2_from_iface(iface)->IDCompositionDevice_iface, transform_3d);
}

static HRESULT WINAPI device2_CreateScaleTransform3D(IDCompositionDesktopDevice *iface, IDCompositionScaleTransform3D **transform_3d)
{
    return device_CreateScaleTransform3D(&device2_from_iface(iface)->IDCompositionDevice_iface, transform_3d);
}

static HRESULT WINAPI device2_CreateRotateTransform3D(IDCompositionDesktopDevice *iface, IDCompositionRotateTransform3D **transform_3d)
{
    return device_CreateRotateTransform3D(&device2_from_iface(iface)->IDCompositionDevice_iface, transform_3d);
}

static HRESULT WINAPI device2_CreateMatrixTransform3D(IDCompositionDesktopDevice *iface, IDCompositionMatrixTransform3D **transform_3d)
{
    return device_CreateMatrixTransform3D(&device2_from_iface(iface)->IDCompositionDevice_iface, transform_3d);
}

static HRESULT WINAPI device2_CreateTransform3DGroup(IDCompositionDesktopDevice *iface, IDCompositionTransform3D **transforms_3d, UINT elements, IDCompositionTransform3D **transform_3d_group)
{
    return device_CreateTransform3DGroup(&device2_from_iface(iface)->IDCompositionDevice_iface, transforms_3d, elements, transform_3d_group);
}

static HRESULT WINAPI device2_CreateEffectGroup(IDCompositionDesktopDevice *iface, IDCompositionEffectGroup **effect_group)
{
    return device_CreateEffectGroup(&device2_from_iface(iface)->IDCompositionDevice_iface, effect_group);
}

static HRESULT WINAPI device2_CreateRectangleClip(IDCompositionDesktopDevice *iface, IDCompositionRectangleClip **clip)
{
    return device_CreateRectangleClip(&device2_from_iface(iface)->IDCompositionDevice_iface, clip);
}

static HRESULT WINAPI device2_CreateAnimation(IDCompositionDesktopDevice *iface, IDCompositionAnimation **animation)
{
    return device_CreateAnimation(&device2_from_iface(iface)->IDCompositionDevice_iface, animation);
}

static HRESULT WINAPI device2_CreateTargetForHwnd(IDCompositionDesktopDevice *iface, HWND hwnd, BOOL topmost, IDCompositionTarget **out)
{
    return device_CreateTargetForHwnd(&device2_from_iface(iface)->IDCompositionDevice_iface, hwnd, topmost, out);
}

static HRESULT WINAPI device2_CreateSurfaceFromHandle(IDCompositionDesktopDevice *iface, HANDLE handle, IUnknown **surface)
{
    return device_CreateSurfaceFromHandle(&device2_from_iface(iface)->IDCompositionDevice_iface, handle, surface);
}

static HRESULT WINAPI device2_CreateSurfaceFromHwnd(IDCompositionDesktopDevice *iface, HWND hwnd, IUnknown **surface)
{
    return device_CreateSurfaceFromHwnd(&device2_from_iface(iface)->IDCompositionDevice_iface, hwnd, surface);
}

static HRESULT WINAPI device2_CreateVisual(IDCompositionDesktopDevice *iface, IDCompositionVisual2 **out)
{
    IDCompositionVisual *visual;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = device_CreateVisual(&device2_from_iface(iface)->IDCompositionDevice_iface, &visual))) return hr;
    hr = IDCompositionVisual_QueryInterface(visual, &IID_IDCompositionVisual2, (void **)out);
    IDCompositionVisual_Release(visual);
    return hr;
}

static HRESULT WINAPI device2_CreateSurfaceFactory(IDCompositionDesktopDevice *iface,
        IUnknown *rendering_device, IDCompositionSurfaceFactory **out)
{
    struct dcomp_device *device = device2_from_iface(iface);
    HRESULT hr;

    device_AddRef(&device->IDCompositionDevice_iface);
    hr = dcomp_surface_factory_create(&device->IDCompositionDevice_iface, &device->surfaces, rendering_device, out);
    device_Release(&device->IDCompositionDevice_iface);
    return hr;
}

static HRESULT WINAPI device3_QueryInterface(IDCompositionDevice3 *iface, REFIID iid, void **out)
{
    return device_QueryInterface(&device3_from_iface(iface)->IDCompositionDevice_iface, iid, out);
}

static ULONG WINAPI device3_AddRef(IDCompositionDevice3 *iface)
{
    return device_AddRef(&device3_from_iface(iface)->IDCompositionDevice_iface);
}

static ULONG WINAPI device3_Release(IDCompositionDevice3 *iface)
{
    return device_Release(&device3_from_iface(iface)->IDCompositionDevice_iface);
}

static HRESULT WINAPI device3_Commit(IDCompositionDevice3 *iface)
{
    return device2_Commit(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface);
}

static HRESULT WINAPI device3_WaitForCommitCompletion(IDCompositionDevice3 *iface)
{
    return device2_WaitForCommitCompletion(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface);
}

static HRESULT WINAPI device3_GetFrameStatistics(IDCompositionDevice3 *iface,
        DCOMPOSITION_FRAME_STATISTICS *statistics)
{
    return device2_GetFrameStatistics(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface, statistics);
}

static HRESULT WINAPI device3_CreateVisual(IDCompositionDevice3 *iface, IDCompositionVisual2 **visual)
{
    return device2_CreateVisual(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface, visual);
}

static HRESULT WINAPI device3_CreateSurfaceFactory(IDCompositionDevice3 *iface,
        IUnknown *rendering_device, IDCompositionSurfaceFactory **surface_factory)
{
    return device2_CreateSurfaceFactory(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            rendering_device, surface_factory);
}

static HRESULT WINAPI device3_CreateSurface(IDCompositionDevice3 *iface, UINT width, UINT height,
        DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, IDCompositionSurface **surface)
{
    return device2_CreateSurface(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            width, height, pixel_format, alpha_mode, surface);
}

static HRESULT WINAPI device3_CreateVirtualSurface(IDCompositionDevice3 *iface, UINT width, UINT height,
        DXGI_FORMAT pixel_format, DXGI_ALPHA_MODE alpha_mode, IDCompositionVirtualSurface **surface)
{
    return device2_CreateVirtualSurface(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            width, height, pixel_format, alpha_mode, surface);
}

static HRESULT WINAPI device3_CreateTranslateTransform(IDCompositionDevice3 *iface,
        IDCompositionTranslateTransform **transform)
{
    return device2_CreateTranslateTransform(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateScaleTransform(IDCompositionDevice3 *iface,
        IDCompositionScaleTransform **transform)
{
    return device2_CreateScaleTransform(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateRotateTransform(IDCompositionDevice3 *iface,
        IDCompositionRotateTransform **transform)
{
    return device2_CreateRotateTransform(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateSkewTransform(IDCompositionDevice3 *iface,
        IDCompositionSkewTransform **transform)
{
    return device2_CreateSkewTransform(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateMatrixTransform(IDCompositionDevice3 *iface,
        IDCompositionMatrixTransform **transform)
{
    return device2_CreateMatrixTransform(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateTransformGroup(IDCompositionDevice3 *iface,
        IDCompositionTransform **transforms, UINT elements, IDCompositionTransform **transform_group)
{
    return device2_CreateTransformGroup(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transforms, elements, transform_group);
}

static HRESULT WINAPI device3_CreateTranslateTransform3D(IDCompositionDevice3 *iface,
        IDCompositionTranslateTransform3D **transform)
{
    return device2_CreateTranslateTransform3D(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateScaleTransform3D(IDCompositionDevice3 *iface,
        IDCompositionScaleTransform3D **transform)
{
    return device2_CreateScaleTransform3D(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateRotateTransform3D(IDCompositionDevice3 *iface,
        IDCompositionRotateTransform3D **transform)
{
    return device2_CreateRotateTransform3D(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateMatrixTransform3D(IDCompositionDevice3 *iface,
        IDCompositionMatrixTransform3D **transform)
{
    return device2_CreateMatrixTransform3D(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transform);
}

static HRESULT WINAPI device3_CreateTransform3DGroup(IDCompositionDevice3 *iface,
        IDCompositionTransform3D **transforms, UINT elements, IDCompositionTransform3D **transform_group)
{
    return device2_CreateTransform3DGroup(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            transforms, elements, transform_group);
}

static HRESULT WINAPI device3_CreateEffectGroup(IDCompositionDevice3 *iface,
        IDCompositionEffectGroup **effect_group)
{
    return device2_CreateEffectGroup(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface,
            effect_group);
}

static HRESULT WINAPI device3_CreateRectangleClip(IDCompositionDevice3 *iface,
        IDCompositionRectangleClip **clip)
{
    return device2_CreateRectangleClip(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface, clip);
}

static HRESULT WINAPI device3_CreateAnimation(IDCompositionDevice3 *iface,
        IDCompositionAnimation **animation)
{
    return device2_CreateAnimation(&device3_from_iface(iface)->IDCompositionDesktopDevice_iface, animation);
}

#define DEFINE_DEVICE3_EFFECT_CREATE(name, type) \
static HRESULT WINAPI device3_##name(IDCompositionDevice3 *iface, type **effect) \
{ \
    if (!effect) return E_POINTER; \
    *effect = NULL; \
    FIXME("iface %p, effect %p: unsupported IDCompositionDevice3 method " #name ".\n", iface, effect); \
    return E_NOTIMPL; \
}

DEFINE_DEVICE3_EFFECT_CREATE(CreateGaussianBlurEffect, IDCompositionGaussianBlurEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateBrightnessEffect, IDCompositionBrightnessEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateColorMatrixEffect, IDCompositionColorMatrixEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateShadowEffect, IDCompositionShadowEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateHueRotationEffect, IDCompositionHueRotationEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateSaturationEffect, IDCompositionSaturationEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateTurbulenceEffect, IDCompositionTurbulenceEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateLinearTransferEffect, IDCompositionLinearTransferEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateTableTransferEffect, IDCompositionTableTransferEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateCompositeEffect, IDCompositionCompositeEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateBlendEffect, IDCompositionBlendEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateArithmeticCompositeEffect, IDCompositionArithmeticCompositeEffect)
DEFINE_DEVICE3_EFFECT_CREATE(CreateAffineTransform2DEffect, IDCompositionAffineTransform2DEffect)

#undef DEFINE_DEVICE3_EFFECT_CREATE

static HRESULT WINAPI device2_CreateSharedResource(IDCompositionDesktopDevice *iface,
        REFGUID resource_iid, void **resource)
{
    if (resource) *resource = NULL;
    FIXME("iface %p, resource_iid %s, resource %p: unsupported private method.\n",
            iface, debugstr_guid(resource_iid), resource);
    return E_NOTIMPL;
}

static HRESULT WINAPI device2_OpenSharedResourceHandle(IDCompositionDesktopDevice *iface,
        IUnknown *resource, void **handle)
{
    if (handle) *handle = NULL;
    FIXME("iface %p, resource %p, handle %p: unsupported private method.\n", iface, resource, handle);
    return E_NOTIMPL;
}

HRESULT WINAPI dcomp_open_shared_resource(IDCompositionDesktopDevice *iface,
        HANDLE handle, REFGUID resource_iid, void **resource)
{
    struct dcomp_device *device = device2_from_iface(iface);
    struct dcomp_shared_resource *shared;
    struct dcomp_visual *visual;
    IDCompositionVisual *visual_iface;
    HANDLE endpoint;
    unsigned int role;
    HRESULT hr;

    TRACE("iface %p, handle %p, resource_iid %s, resource %p.\n",
            iface, handle, debugstr_guid(resource_iid), resource);
    if (!resource) return E_INVALIDARG;
    *resource = NULL;
    if (!handle) return E_HANDLE;
    if (!resource_iid) return E_INVALIDARG;
    if (IsEqualGUID(resource_iid, &IID_IDCompositionVisual)) role = WINE_DCOMP_SHARED_VISUAL;
    else if (IsEqualGUID(resource_iid, &IID_IDCompositionTarget)) role = WINE_DCOMP_SHARED_TARGET;
    else return E_NOINTERFACE;
    if (FAILED(hr = shared_resource_attach(handle, role, &shared, &endpoint))) return hr;

    if (role == WINE_DCOMP_SHARED_TARGET)
    {
        hr = create_shared_target(device, shared, endpoint, (IDCompositionTarget **)resource);
        if (FAILED(hr)) CloseHandle(endpoint);
        return hr;
    }

    if (FAILED(hr = device_CreateVisual(&device->IDCompositionDevice_iface, &visual_iface)))
    {
        CloseHandle(endpoint);
        return hr;
    }
    visual = visual_from_iface(visual_iface);
    visual->shared = shared;
    visual->shared_endpoint = endpoint;
    *resource = visual_iface;
    return S_OK;
}

static HRESULT WINAPI device2_unimplemented(IDCompositionDesktopDevice *iface, ...)
{
    FIXME("iface %p, unsupported private Partner6 method.\n", iface);
    return E_NOTIMPL;
}

static HRESULT WINAPI device2_GetSubmittedBatchNext(IDCompositionDesktopDevice *iface, UINT *value)
{
    struct dcomp_device *device = device2_from_iface(iface);
    UINT64 serial;

    if (!value) return E_INVALIDARG;
    AcquireSRWLockShared(&dcomp_graph_lock);
    serial = device->serial;
    ReleaseSRWLockShared(&dcomp_graph_lock);
    *value = serial >= UINT_MAX ? UINT_MAX : serial + 1;
    return S_OK;
}

static HRESULT WINAPI device2_GetProcessedBatch(IDCompositionDesktopDevice *iface, UINT *value)
{
    struct dcomp_device *device = device2_from_iface(iface);
    UINT64 serial;

    if (!value) return E_INVALIDARG;
    AcquireSRWLockShared(&dcomp_graph_lock);
    serial = device->serial;
    ReleaseSRWLockShared(&dcomp_graph_lock);
    *value = serial >= UINT_MAX ? UINT_MAX : serial;
    return S_OK;
}

static const struct dcomp_partner6_vtbl device2_vtbl =
{
    {
        device2_QueryInterface,
        device2_AddRef,
        device2_Release,
        device2_Commit,
        device2_WaitForCommitCompletion,
        device2_GetFrameStatistics,
        device2_CreateVisual,
        device2_CreateSurfaceFactory,
        device2_CreateSurface,
        device2_CreateVirtualSurface,
        device2_CreateTranslateTransform,
        device2_CreateScaleTransform,
        device2_CreateRotateTransform,
        device2_CreateSkewTransform,
        device2_CreateMatrixTransform,
        device2_CreateTransformGroup,
        device2_CreateTranslateTransform3D,
        device2_CreateScaleTransform3D,
        device2_CreateRotateTransform3D,
        device2_CreateMatrixTransform3D,
        device2_CreateTransform3DGroup,
        device2_CreateEffectGroup,
        device2_CreateRectangleClip,
        device2_CreateAnimation,
        device2_CreateTargetForHwnd,
        device2_CreateSurfaceFromHandle,
        device2_CreateSurfaceFromHwnd,
    },
    device2_CreateSharedResource,
    device2_OpenSharedResourceHandle,
    dcomp_open_shared_resource,
    {
        device2_unimplemented, device2_unimplemented, device2_unimplemented,
        device2_unimplemented, device2_unimplemented, device2_unimplemented,
        device2_unimplemented, device2_unimplemented, device2_unimplemented,
        device2_unimplemented, device2_unimplemented, device2_unimplemented,
        device2_unimplemented, device2_unimplemented, device2_unimplemented,
    },
    device2_GetSubmittedBatchNext,
    device2_GetProcessedBatch,
};

static const IDCompositionDevice3Vtbl device3_vtbl =
{
    device3_QueryInterface,
    device3_AddRef,
    device3_Release,
    device3_Commit,
    device3_WaitForCommitCompletion,
    device3_GetFrameStatistics,
    device3_CreateVisual,
    device3_CreateSurfaceFactory,
    device3_CreateSurface,
    device3_CreateVirtualSurface,
    device3_CreateTranslateTransform,
    device3_CreateScaleTransform,
    device3_CreateRotateTransform,
    device3_CreateSkewTransform,
    device3_CreateMatrixTransform,
    device3_CreateTransformGroup,
    device3_CreateTranslateTransform3D,
    device3_CreateScaleTransform3D,
    device3_CreateRotateTransform3D,
    device3_CreateMatrixTransform3D,
    device3_CreateTransform3DGroup,
    device3_CreateEffectGroup,
    device3_CreateRectangleClip,
    device3_CreateAnimation,
    device3_CreateGaussianBlurEffect,
    device3_CreateBrightnessEffect,
    device3_CreateColorMatrixEffect,
    device3_CreateShadowEffect,
    device3_CreateHueRotationEffect,
    device3_CreateSaturationEffect,
    device3_CreateTurbulenceEffect,
    device3_CreateLinearTransferEffect,
    device3_CreateTableTransferEffect,
    device3_CreateCompositeEffect,
    device3_CreateBlendEffect,
    device3_CreateArithmeticCompositeEffect,
    device3_CreateAffineTransform2DEffect,
};

static HRESULT create_device(IUnknown *rendering_device, unsigned int version, REFIID iid, void **out)
{
    struct dcomp_device *device;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IDCompositionDevice)
            && !(version >= 2 && (IsEqualGUID(iid, &IID_IDCompositionDevice2)
            || IsEqualGUID(iid, &IID_IDCompositionDesktopDevice)
            || IsEqualGUID(iid, &IID_IDCompositionDevice3)
#ifdef __x86_64__
            || IsEqualGUID(iid, &IID_IDCompositionDesktopDevicePartner6)
            || IsEqualGUID(iid, &IID_IDCompositionBatchDevice)
#endif
            ))) return E_NOINTERFACE;
    if (version == 1 && !rendering_device) return E_INVALIDARG;
    if (!(device = calloc(1, sizeof(*device)))) return E_OUTOFMEMORY;
    dcomp_surfaces_init(&device->surfaces, version >= 2);
    if (rendering_device)
    {
        if (FAILED(hr = dcomp_rendering_device_create(rendering_device, version >= 2, &device->rendering))) goto failed;
        if (FAILED(hr = IDXGIDevice_QueryInterface(device->rendering->dxgi, &IID_IWineDXGICompositionDevice,
                (void **)&device->backend))) goto failed;
    }
    if (FAILED(hr = acquire_system(&device->system))) goto failed;
    device->IDCompositionDevice_iface.lpVtbl = &device_vtbl;
    device->IDCompositionDesktopDevice_iface.lpVtbl = &device2_vtbl.base;
    device->IDCompositionDevice3_iface.lpVtbl = &device3_vtbl;
#ifdef __x86_64__
    device->IDCompositionDeviceInternal2_iface.lpVtbl = &device_internal2_vtbl.base;
#endif
    device->refs = 1;
    device->version = version;
    hr = device_QueryInterface(&device->IDCompositionDevice_iface, iid, out);
    device_Release(&device->IDCompositionDevice_iface);
    return hr;
failed:
    if (device->backend) IWineDXGICompositionDevice_Release(device->backend);
    dcomp_rendering_device_release(device->rendering);
    free(device);
    return hr;
}

HRESULT dcomp_device_create(IDXGIDevice *dxgi_device, REFIID iid, void **out)
{
    return create_device((IUnknown *)dxgi_device, 1, iid, out);
}

HRESULT dcomp_device_create2(IUnknown *rendering_device, REFIID iid, void **out)
{
    return create_device(rendering_device, 2, iid, out);
}
