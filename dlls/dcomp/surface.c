/*
 * DirectComposition drawing surfaces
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
#include <limits.h>
#include "dcomp_private.h"
#include "objects.h"
#include "surface.h"
#include "d3d11.h"
#include "d2d1_1.h"

#define ATLAS_MAX_DIMENSION 2048
/* Both supported formats use four bytes per pixel. Limit each page to 4 MiB. */
#define ATLAS_MAX_PIXELS (1024 * 1024)
#define ATLAS_GUTTER 1
#define ATLAS_PEER_SCAN_LIMIT 16

struct atlas_region
{
    struct list entry;
    struct atlas_page *page;
    unsigned int x, y, width, height;
};

struct atlas_page
{
    struct list entry, free_regions;
    ID3D11Device *graphics;
    ID3D11Texture2D *texture;
    DXGI_FORMAT format;
    unsigned int used;
};

struct surface_update
{
    struct list entry;
    LONG refs;
    ID3D11Texture2D *texture;
    ID3D11Texture2D *snapshot;
    ID2D1DeviceContext *context;
    struct atlas_region *region;
    RECT rect;
    POINT source, destination;
    BOOL atlas_compatible;
};

struct dcomp_surface_frame
{
    LONG refs;
    ID3D11Texture2D *texture;
    IWineDXGICompositionImage *image;
};

struct dcomp_surface
{
    IDCompositionSurface IDCompositionSurface_iface;
    LONG refs;
    struct list entry, updates;
    IDCompositionDevice *owner;
    IDCompositionSurfaceFactory *factory;
    struct dcomp_rendering_device *rendering;
    struct dcomp_surface_device *device;
    ID3D11Device *graphics;
    IWineDXGICompositionDevice2 *backend;
    unsigned int width, height, limit, update_count, capture_index;
    unsigned int committed_width, committed_height;
    DXGI_FORMAT format;
    DXGI_ALPHA_MODE alpha;
    enum { DRAW_IDLE, DRAW_BEGINNING, DRAW_ACTIVE, DRAW_SUSPENDED, DRAW_ENDING } state;
    BOOL initialized, atlas_supported, detaching, reset;
    struct surface_update *drawing;
    struct dcomp_surface_frame *committed;
};

#ifdef __x86_64__
static const GUID IID_IDCompositionSurfacePartner =
        {0x5680c979, 0x14c8, 0x48b5, {0x8b, 0x92, 0x32, 0x47, 0x37, 0x9f, 0xd9, 0x07}};
#endif

/* The partner shares the public surface pointer and its first eight slots. */
struct surface_partner_vtbl
{
    IDCompositionSurfaceVtbl base;
    HRESULT (WINAPI *unimplemented[2])(IDCompositionSurface *, ...);
    HRESULT (WINAPI *HasValidPixels)(IDCompositionSurface *, BOOL *);
    HRESULT (WINAPI *Resize)(IDCompositionSurface *, UINT, UINT);
};
C_ASSERT(FIELD_OFFSET(struct surface_partner_vtbl, Resize) == 11 * sizeof(void *));
static const struct surface_partner_vtbl surface_vtbl;

static struct dcomp_surface *impl_from_IDCompositionSurface(IDCompositionSurface *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_surface, IDCompositionSurface_iface);
}

struct dcomp_surface *dcomp_surface_from_iface(IDCompositionSurface *iface)
{
    if (!iface || iface->lpVtbl != &surface_vtbl.base) return NULL;
    return impl_from_IDCompositionSurface(iface);
}

BOOL dcomp_surface_has_device(struct dcomp_surface *surface, IDCompositionDevice *device)
{
    return surface->owner == device;
}

DXGI_ALPHA_MODE dcomp_surface_alpha(struct dcomp_surface *surface)
{
    return surface->alpha;
}

void dcomp_surface_get_size(struct dcomp_surface *surface, struct dcomp_surface_device *device,
        unsigned int *width, unsigned int *height)
{
    /* Match dcomp_surface_select(): another device sees only published state. */
    *width = surface->device == device ? surface->width : surface->committed_width;
    *height = surface->device == device ? surface->height : surface->committed_height;
}

static HRESULT update_end_drawing(struct surface_update *update)
{
    ID2D1DeviceContext *context = update->context;
    HRESULT hr;

    if (!context) return S_OK;
    update->context = NULL;
    hr = ID2D1DeviceContext_EndDraw(context, NULL, NULL);
    ID2D1DeviceContext_SetTarget(context, NULL);
    ID2D1DeviceContext_Release(context);
    return hr;
}

static void atlas_page_destroy(struct atlas_page *page)
{
    struct atlas_region *region, *next;

    LIST_FOR_EACH_ENTRY_SAFE(region, next, &page->free_regions, struct atlas_region, entry)
    {
        list_remove(&region->entry);
        free(region);
    }
    if (page->texture) ID3D11Texture2D_Release(page->texture);
    ID3D11Device_Release(page->graphics);
    free(page);
}

static BOOL atlas_merge_regions(struct atlas_region *region, const struct atlas_region *other)
{
    if (region->y == other->y && region->height == other->height
            && (region->x + region->width == other->x || other->x + other->width == region->x))
    {
        region->x = min(region->x, other->x);
        region->width += other->width;
        return TRUE;
    }
    if (region->x == other->x && region->width == other->width
            && (region->y + region->height == other->y || other->y + other->height == region->y))
    {
        region->y = min(region->y, other->y);
        region->height += other->height;
        return TRUE;
    }
    return FALSE;
}

static void atlas_region_release(struct atlas_region *region)
{
    struct atlas_page *page = region->page;
    struct atlas_region *other;
    BOOL destroy, merged;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    /* An exposed texture can hold caller-provided COM references. Drop the
     * page when its last reservation retires to avoid an idle reference cycle. */
    if ((destroy = !--page->used)) list_remove(&page->entry);
    else
    {
        do
        {
            merged = FALSE;
            LIST_FOR_EACH_ENTRY(other, &page->free_regions, struct atlas_region, entry)
            {
                if (!atlas_merge_regions(region, other)) continue;
                list_remove(&other->entry);
                free(other);
                merged = TRUE;
                break;
            }
        } while (merged);
    }
    list_add_head(&page->free_regions, &region->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (destroy) atlas_page_destroy(page);
}

static void update_release(struct surface_update *update)
{
    if (!update || InterlockedDecrement(&update->refs)) return;
    update_end_drawing(update);
    if (update->region) atlas_region_release(update->region);
    else if (update->texture) ID3D11Texture2D_Release(update->texture);
    if (update->snapshot) ID3D11Texture2D_Release(update->snapshot);
    free(update);
}

static BOOL surface_has_detachable_update(const struct dcomp_surface *surface)
{
    const struct surface_update *update;

    LIST_FOR_EACH_ENTRY(update, &surface->updates, const struct surface_update, entry)
        if (update->refs == 1 && update->region && update->snapshot) return TRUE;
    return FALSE;
}

static struct atlas_region *surface_detach_one_update(struct dcomp_surface *surface)
{
    struct surface_update *update;
    struct atlas_region *region;

    LIST_FOR_EACH_ENTRY(update, &surface->updates, struct surface_update, entry)
    {
        if (update->refs != 1 || !update->region || !update->snapshot) continue;
        region = update->region;
        update->region = NULL;
        update->texture = update->snapshot;
        update->snapshot = NULL;
        update->source = (POINT){0, 0};
        return region;
    }
    return NULL;
}

static void surface_detach_pending_updates(struct dcomp_surface *surface)
{
    struct atlas_region *region;

    for (;;)
    {
        AcquireSRWLockExclusive(&dcomp_graph_lock);
        region = surface_detach_one_update(surface);
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        if (!region) return;
        atlas_region_release(region);
    }
}

static void frame_release(struct dcomp_surface_frame *frame)
{
    if (!frame || InterlockedDecrement(&frame->refs)) return;
    if (frame->image) IWineDXGICompositionImage_Release(frame->image);
    if (frame->texture) ID3D11Texture2D_Release(frame->texture);
    free(frame);
}

ULONG dcomp_surface_addref(struct dcomp_surface *surface)
{
    return InterlockedIncrement(&surface->refs);
}

static ULONG dcomp_surface_release_impl(struct dcomp_surface *surface, BOOL allow_detach)
{
    struct surface_update *update, *next;
    BOOL detach = FALSE;
    ULONG refs;

    /* Removal and the final decrement share the capture lock, so a capture
     * cannot discover an object whose destruction has already begun. */
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (!(refs = InterlockedDecrement(&surface->refs)))
    {
        list_remove(&surface->entry);
        if (surface->device->active == surface) surface->device->active = NULL;
    }
    else if (allow_detach && refs == 1 && !surface->detaching && surface_has_detachable_update(surface))
    {
        /* A shared draw texture may hold this surface in its private data.
         * Keep the surface alive while its uncaptured updates leave the page. */
        surface->detaching = TRUE;
        InterlockedIncrement(&surface->refs);
        detach = TRUE;
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (detach)
    {
        surface_detach_pending_updates(surface);
        AcquireSRWLockExclusive(&dcomp_graph_lock);
        surface->detaching = FALSE;
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        return dcomp_surface_release_impl(surface, FALSE);
    }
    if (refs) return refs;
    LIST_FOR_EACH_ENTRY_SAFE(update, next, &surface->updates, struct surface_update, entry)
        update_release(update);
    update_release(surface->drawing);
    frame_release(surface->committed);
    IWineDXGICompositionDevice2_Release(surface->backend);
    ID3D11Device_Release(surface->graphics);
    dcomp_rendering_device_release(surface->rendering);
    if (surface->factory) IDCompositionSurfaceFactory_Release(surface->factory);
    IDCompositionDevice_Release(surface->owner);
    free(surface);
    return 0;
}

ULONG dcomp_surface_release(struct dcomp_surface *surface)
{
    return dcomp_surface_release_impl(surface, FALSE);
}

static HRESULT WINAPI surface_QueryInterface(IDCompositionSurface *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IDCompositionSurface)
#ifdef __x86_64__
            && !IsEqualGUID(iid, &IID_IDCompositionSurfacePartner)
#endif
            ) return E_NOINTERFACE;
    dcomp_surface_addref(impl_from_IDCompositionSurface(iface));
    *out = iface;
    return S_OK;
}

static ULONG WINAPI surface_AddRef(IDCompositionSurface *iface)
{
    return dcomp_surface_addref(impl_from_IDCompositionSurface(iface));
}

static ULONG WINAPI surface_Release(IDCompositionSurface *iface)
{
    return dcomp_surface_release_impl(impl_from_IDCompositionSurface(iface), TRUE);
}

static HRESULT create_texture(struct dcomp_surface *surface, unsigned int width,
        unsigned int height, BOOL draw_target, ID3D11Texture2D **out)
{
    D3D11_TEXTURE2D_DESC desc = {0};

    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = surface->format;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    /* BeginDraw callers can query the returned BGRA texture for IDXGISurface1
     * and draw through its DC. Internal copies need no GDI backing. */
    if (draw_target && desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM)
        desc.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
    return ID3D11Device_CreateTexture2D(surface->graphics, &desc, NULL, out);
}

/* Split an unused rectangle into the reservation and two disjoint remainders.
 * Allocate both remainders before changing the page's free list. */
static struct atlas_region *atlas_take_region(struct atlas_region *region, unsigned int width, unsigned int height)
{
    struct atlas_region *right = NULL, *bottom = NULL;
    struct atlas_page *page = region->page;

    if (region->width > width && !(right = malloc(sizeof(*right)))) return NULL;
    if (region->height > height && !(bottom = malloc(sizeof(*bottom))))
    {
        free(right);
        return NULL;
    }
    if (right)
    {
        *right = (struct atlas_region){.page = page, .x = region->x + width, .y = region->y,
                .width = region->width - width, .height = height};
        list_add_tail(&page->free_regions, &right->entry);
    }
    if (bottom)
    {
        *bottom = (struct atlas_region){.page = page, .x = region->x, .y = region->y + height,
                .width = region->width, .height = region->height - height};
        list_add_tail(&page->free_regions, &bottom->entry);
    }
    list_remove(&region->entry);
    region->width = width;
    region->height = height;
    ++page->used;
    return region;
}

static BOOL atlas_page_matches(const struct atlas_page *page, const struct dcomp_surface *surface)
{
    return page->graphics == surface->graphics && page->format == surface->format;
}

/* Caller holds dcomp_graph_lock. A queued draw that would fit beside the
 * new draw indicates a batch that could share a page. Existing draws keep
 * their original textures and reservations. */
static BOOL atlas_has_pending_peer(const struct dcomp_surface *surface, unsigned int width, unsigned int height,
        unsigned int page_width, unsigned int page_height)
{
    unsigned int remaining = ATLAS_PEER_SCAN_LIMIT, peer_width, peer_height;
    const struct dcomp_surface *peer;
    const struct surface_update *update;

    LIST_FOR_EACH_ENTRY_REV(peer, &surface->device->surfaces, struct dcomp_surface, entry)
    {
        if (!remaining) return FALSE;
        --remaining;
        if (peer->graphics != surface->graphics || peer->format != surface->format) continue;

        LIST_FOR_EACH_ENTRY_REV(update, &peer->updates, struct surface_update, entry)
        {
            if (!remaining) return FALSE;
            --remaining;
            if (!update->atlas_compatible) continue;
            peer_width = update->rect.right - update->rect.left + 2 * ATLAS_GUTTER;
            peer_height = update->rect.bottom - update->rect.top + 2 * ATLAS_GUTTER;
            if ((peer_width <= page_width - width && peer_height <= height)
                    || (peer_width <= page_width && peer_height <= page_height - height)) return TRUE;
        }
    }
    return FALSE;
}

static struct atlas_region *atlas_reserve(struct dcomp_surface *surface, unsigned int width, unsigned int height)
{
    struct dcomp_surface_device *device = surface->device;
    unsigned int page_width = 1, page_height = 1;
    struct atlas_region *region, *reserved;
    struct atlas_page *page;
    BOOL has_peer;

    if (width > ATLAS_MAX_DIMENSION - 2 * ATLAS_GUTTER || height > ATLAS_MAX_DIMENSION - 2 * ATLAS_GUTTER)
        return NULL;
    width += 2 * ATLAS_GUTTER;
    height += 2 * ATLAS_GUTTER;
    while (page_width < width) page_width *= 2;
    while (page_height < height) page_height *= 2;
    /* Round up to fit the update and double one axis to leave room for a peer. */
    if (page_width <= page_height) page_width *= 2;
    else page_height *= 2;
    if (page_width > ATLAS_MAX_DIMENSION || page_height > ATLAS_MAX_DIMENSION
            || page_width * page_height > ATLAS_MAX_PIXELS) return NULL;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    LIST_FOR_EACH_ENTRY(page, &device->atlases, struct atlas_page, entry)
    {
        if (!atlas_page_matches(page, surface)) continue;
        LIST_FOR_EACH_ENTRY(region, &page->free_regions, struct atlas_region, entry)
        {
            if (region->width < width || region->height < height) continue;
            reserved = atlas_take_region(region, width, height);
            ReleaseSRWLockExclusive(&dcomp_graph_lock);
            return reserved;
        }
    }
    has_peer = atlas_has_pending_peer(surface, width, height, page_width, page_height);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (!has_peer) return NULL;

    if (!(page = calloc(1, sizeof(*page)))) return NULL;
    if (!(region = calloc(1, sizeof(*region))))
    {
        free(page);
        return NULL;
    }
    page->format = surface->format;
    page->graphics = surface->graphics;
    ID3D11Device_AddRef(page->graphics);
    region->page = page;
    region->width = page_width;
    region->height = page_height;
    list_init(&page->free_regions);
    list_add_head(&page->free_regions, &region->entry);
    if (FAILED(create_texture(surface, page_width, page_height, TRUE, &page->texture))
            || !(reserved = atlas_take_region(region, width, height)))
    {
        atlas_page_destroy(page);
        return NULL;
    }
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    list_add_tail(&device->atlases, &page->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return reserved;
}

static HRESULT create_update_texture(struct dcomp_surface *surface, struct surface_update *update, REFIID iid)
{
    unsigned int width = update->rect.right - update->rect.left;
    unsigned int height = update->rect.bottom - update->rect.top;
    struct atlas_region *region;

    /* Texture callers draw only within the returned update rectangle. Keep
     * a dedicated target for Direct2D operations that cover the entire target. */
    update->atlas_compatible = surface->atlas_supported
            && (IsEqualGUID(iid, &IID_IDXGISurface) || IsEqualGUID(iid, &IID_ID3D11Texture2D));
    if (update->atlas_compatible && (region = atlas_reserve(surface, width, height)))
    {
        /* A queued update and every captured reference keep the region reserved. */
        update->region = region;
        update->texture = region->page->texture;
        update->source = (POINT){region->x + ATLAS_GUTTER, region->y + ATLAS_GUTTER};
        return S_OK;
    }
    return create_texture(surface, width, height, TRUE, &update->texture);
}

static HRESULT snapshot_atlas_update(struct dcomp_surface *surface, struct surface_update *update)
{
    const unsigned int width = update->rect.right - update->rect.left;
    const unsigned int height = update->rect.bottom - update->rect.top;
    D3D11_BOX source = {update->source.x, update->source.y, 0,
            update->source.x + width, update->source.y + height, 1};
    ID3D11DeviceContext *context;
    HRESULT hr;

    if (!update->region) return S_OK;
    if (FAILED(hr = create_texture(surface, width, height, FALSE, &update->snapshot))) return hr;
    ID3D11Device_GetImmediateContext(surface->graphics, &context);
    ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)update->snapshot, 0,
            0, 0, 0, (ID3D11Resource *)update->texture, 0, &source);
    ID3D11DeviceContext_Release(context);
    return S_OK;
}

static HRESULT create_drawing_context(struct dcomp_surface *surface, struct surface_update *update, void **out)
{
    D2D1_BITMAP_PROPERTIES1 properties = {{surface->format, surface->alpha == DXGI_ALPHA_MODE_IGNORE
            ? D2D1_ALPHA_MODE_IGNORE : D2D1_ALPHA_MODE_PREMULTIPLIED}, 96.0f, 96.0f, D2D1_BITMAP_OPTIONS_TARGET, NULL};
    ID2D1DeviceContext *context;
    ID2D1Bitmap1 *bitmap;
    IDXGISurface *dxgi_surface;
    HRESULT hr;

    if (FAILED(hr = ID2D1Device_CreateDeviceContext(surface->rendering->d2d,
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context))) return hr;
    if (SUCCEEDED(hr = ID3D11Texture2D_QueryInterface(update->texture, &IID_IDXGISurface, (void **)&dxgi_surface)))
    {
        hr = ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, dxgi_surface, &properties, &bitmap);
        IDXGISurface_Release(dxgi_surface);
        if (SUCCEEDED(hr))
        {
            ID2D1DeviceContext_SetTarget(context, (ID2D1Image *)bitmap);
            ID2D1Bitmap1_Release(bitmap);
            ID2D1DeviceContext_BeginDraw(context);
            update->context = context;
            ID2D1DeviceContext_AddRef(context);
            *out = context;
        }
    }
    if (FAILED(hr)) ID2D1DeviceContext_Release(context);
    return hr;
}

static HRESULT WINAPI surface_BeginDraw(IDCompositionSurface *iface, const RECT *rectangle,
        REFIID iid, void **out, POINT *offset)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct surface_update *update = NULL;
    RECT full, rect;
    HRESULT hr;

    if (out) *out = NULL;
    if (offset) *offset = (POINT){0, 0};
    if (!out || !offset) return E_POINTER;
    if (!iid || (IsEqualGUID(iid, &IID_ID2D1DeviceContext) && !surface->rendering->d2d)) return E_INVALIDARG;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    full = (RECT){0, 0, surface->width, surface->height};
    rect = rectangle ? *rectangle : full;
    /* A second request for the same DXGI draw on a newer device returns
     * the existing update. Keep it alive across QueryInterface without
     * calling into the graphics device under the graph lock. */
    if (surface->device->allow_repeated_draw && surface->state == DRAW_ACTIVE
            && IsEqualGUID(iid, &IID_IDXGISurface) && !surface->drawing->context
            && EqualRect(&rect, &surface->drawing->rect))
    {
        update = surface->drawing;
        InterlockedIncrement(&update->refs);
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        hr = ID3D11Texture2D_QueryInterface(update->texture, iid, out);
        if (SUCCEEDED(hr)) *offset = update->source;
        update_release(update);
        return hr;
    }

    if (rect.left < 0 || rect.top < 0 || rect.right > full.right || rect.bottom > full.bottom
            || rect.left >= rect.right || rect.top >= rect.bottom) hr = E_INVALIDARG;
    else if (surface->state != DRAW_IDLE || surface->device->active) hr = DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    else if (!surface->initialized && (rect.left || rect.top || rect.right != full.right || rect.bottom != full.bottom))
        hr = E_INVALIDARG;
    else if (surface->update_count == UINT_MAX) hr = E_OUTOFMEMORY;
    else
    {
        surface->device->active = surface;
        surface->state = DRAW_BEGINNING;
        dcomp_surface_addref(surface);
        hr = S_OK;
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (FAILED(hr)) return hr;

    /* Reserve the draw before calling the graphics device, but never hold the
     * graph lock across allocation or a caller-visible COM implementation. */
    if (!(update = calloc(1, sizeof(*update)))) hr = E_OUTOFMEMORY;
    else
    {
        update->refs = 1;
        update->rect = rect;
        if (SUCCEEDED(hr = create_update_texture(surface, update, iid)))
        {
            if (IsEqualGUID(iid, &IID_ID2D1DeviceContext)) hr = create_drawing_context(surface, update, out);
            else hr = ID3D11Texture2D_QueryInterface(update->texture, iid, out);
        }
    }
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (SUCCEEDED(hr))
    {
        surface->drawing = update;
        surface->state = DRAW_ACTIVE;
        *offset = update->source;
    }
    else
    {
        surface->device->active = NULL;
        surface->state = DRAW_IDLE;
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (FAILED(hr)) update_release(update);
    dcomp_surface_release(surface);
    return hr;
}

static HRESULT WINAPI surface_EndDraw(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct surface_update *update = NULL;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (surface->state == DRAW_IDLE) hr = DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
    else if (surface->state == DRAW_BEGINNING || surface->state == DRAW_ENDING) hr = DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    else
    {
        surface->state = DRAW_ENDING;
        update = surface->drawing;
        dcomp_surface_addref(surface);
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (FAILED(hr)) return hr;

    /* D2D submits its batch and reports deferred errors here. Its callbacks
     * must see a reserved draw, not a published update or an unlocked owner. */
    if (SUCCEEDED(hr = update_end_drawing(update))) hr = snapshot_atlas_update(surface, update);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (surface->device->active == surface) surface->device->active = NULL;
    surface->drawing = NULL;
    surface->state = DRAW_IDLE;
    if (SUCCEEDED(hr))
    {
        list_add_tail(&surface->updates, &update->entry);
        ++surface->update_count;
        surface->initialized = TRUE;
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (FAILED(hr)) update_release(update);
    dcomp_surface_release(surface);
    return hr;
}

static HRESULT WINAPI surface_SuspendDraw(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (surface->state == DRAW_IDLE) hr = DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
    else if (surface->state != DRAW_ACTIVE) hr = DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    else
    {
        surface->state = DRAW_SUSPENDED;
        surface->device->active = NULL;
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return hr;
}

static HRESULT WINAPI surface_ResumeDraw(IDCompositionSurface *iface)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (surface->state == DRAW_IDLE) hr = DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
    else if (surface->state != DRAW_SUSPENDED || surface->device->active) hr = DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    else
    {
        surface->state = DRAW_ACTIVE;
        surface->device->active = surface;
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return hr;
}

static HRESULT WINAPI surface_Scroll(IDCompositionSurface *iface, const RECT *rectangle,
        const RECT *clip_rectangle, int offset_x, int offset_y)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    RECT full, rect, clip;
    LONGLONG left, top, right, bottom;
    struct surface_update *update;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&dcomp_graph_lock);
    full = (RECT){0, 0, surface->width, surface->height};
    rect = rectangle ? *rectangle : full;
    clip = clip_rectangle ? *clip_rectangle : full;
    if (rect.left < 0 || rect.top < 0 || rect.right > full.right || rect.bottom > full.bottom
            || rect.left > rect.right || rect.top > rect.bottom || clip.left > clip.right || clip.top > clip.bottom)
    {
        ReleaseSRWLockExclusive(&dcomp_graph_lock);
        return E_INVALIDARG;
    }
    /* Clip both the original and translated source. Wide intermediates avoid
     * overflow even for INT_MIN/INT_MAX offsets or clip coordinates. */
    clip.left = max(clip.left, 0); clip.top = max(clip.top, 0);
    clip.right = min(clip.right, full.right); clip.bottom = min(clip.bottom, full.bottom);
    left = max(rect.left, clip.left); top = max(rect.top, clip.top);
    right = min(rect.right, clip.right); bottom = min(rect.bottom, clip.bottom);
    left = max(left, (LONGLONG)clip.left - offset_x); top = max(top, (LONGLONG)clip.top - offset_y);
    right = min(right, (LONGLONG)clip.right - offset_x); bottom = min(bottom, (LONGLONG)clip.bottom - offset_y);
    if (surface->state != DRAW_IDLE) hr = DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    else if (surface->initialized && left < right && top < bottom && (offset_x || offset_y))
    {
        if (surface->update_count == UINT_MAX || !(update = calloc(1, sizeof(*update)))) hr = E_OUTOFMEMORY;
        else
        {
            update->refs = 1;
            update->rect = (RECT){left, top, right, bottom};
            update->destination = (POINT){left + offset_x, top + offset_y};
            list_add_tail(&surface->updates, &update->entry);
            ++surface->update_count;
        }
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return hr;
}

static HRESULT WINAPI surface_partner_stub(IDCompositionSurface *iface, ...)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI surface_HasValidPixels(IDCompositionSurface *iface, BOOL *valid)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);

    if (!valid) return E_POINTER;
    AcquireSRWLockShared(&dcomp_graph_lock);
    *valid = surface->initialized;
    ReleaseSRWLockShared(&dcomp_graph_lock);
    return S_OK;
}

static HRESULT WINAPI surface_Resize(IDCompositionSurface *iface, UINT width, UINT height)
{
    struct dcomp_surface *surface = impl_from_IDCompositionSurface(iface);
    struct surface_update *update, *next;
    struct list retired;
    HRESULT hr = S_OK;

    if (!width || !height || width > surface->limit || height > surface->limit) return E_INVALIDARG;
    list_init(&retired);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (surface->state != DRAW_IDLE)
        hr = DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
    else
    {
        /* Even a same-size resize discards outstanding draws. A transaction
         * preparing the old updates owns references to them, but must retry
         * before publishing. Leave the committed image intact until then. */
        ++surface->device->resize_serial;
        list_move_tail(&retired, &surface->updates);
        surface->update_count = 0;
        surface->width = width;
        surface->height = height;
        surface->initialized = FALSE;
        surface->reset = TRUE;
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);

    LIST_FOR_EACH_ENTRY_SAFE(update, next, &retired, struct surface_update, entry)
        update_release(update);
    return hr;
}

static const struct surface_partner_vtbl surface_vtbl =
{
    {
        surface_QueryInterface, surface_AddRef, surface_Release,
        surface_BeginDraw, surface_EndDraw, surface_SuspendDraw, surface_ResumeDraw, surface_Scroll,
    },
    {surface_partner_stub, surface_partner_stub},
    surface_HasValidPixels, surface_Resize,
};

void dcomp_surfaces_init(struct dcomp_surface_device *device, BOOL allow_repeated_draw)
{
    list_init(&device->surfaces);
    list_init(&device->atlases);
    device->active = NULL;
    device->resize_serial = 0;
    device->allow_repeated_draw = allow_repeated_draw;
}

HRESULT dcomp_surface_create(IDCompositionDevice *owner, struct dcomp_rendering_device *device,
        struct dcomp_surface_device *state, IDCompositionSurfaceFactory *factory, unsigned int width, unsigned int height,
        DXGI_FORMAT format, DXGI_ALPHA_MODE alpha, IDCompositionSurface **out)
{
    struct dcomp_surface *surface;
    D3D_FEATURE_LEVEL level;
    unsigned int limit, support;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!width || !height) return E_INVALIDARG;
    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) return E_NOTIMPL;
    if (format != DXGI_FORMAT_B8G8R8A8_UNORM && format != DXGI_FORMAT_R8G8B8A8_UNORM) return E_INVALIDARG;
    if (alpha == DXGI_ALPHA_MODE_UNSPECIFIED) alpha = DXGI_ALPHA_MODE_IGNORE;
    if (alpha != DXGI_ALPHA_MODE_IGNORE && alpha != DXGI_ALPHA_MODE_PREMULTIPLIED) return E_INVALIDARG;
    if (!(surface = calloc(1, sizeof(*surface)))) return E_OUTOFMEMORY;
    surface->owner = owner;
    IDCompositionDevice_AddRef(owner);
    surface->rendering = device;
    dcomp_rendering_device_addref(device);
    if ((surface->factory = factory)) IDCompositionSurfaceFactory_AddRef(factory);
    if (FAILED(hr = IDXGIDevice_QueryInterface(device->dxgi, &IID_ID3D11Device, (void **)&surface->graphics))) goto failed;
    if (FAILED(hr = IDXGIDevice_QueryInterface(device->dxgi, &IID_IWineDXGICompositionDevice2, (void **)&surface->backend))) goto failed;
    level = ID3D11Device_GetFeatureLevel(surface->graphics);
    limit = level >= D3D_FEATURE_LEVEL_11_0 ? 16384 : level >= D3D_FEATURE_LEVEL_10_0 ? 8192
            : level >= D3D_FEATURE_LEVEL_9_3 ? 4096 : 2048;
    if (width > limit || height > limit) { hr = E_INVALIDARG; goto failed; }
    if (FAILED(hr = ID3D11Device_CheckFormatSupport(surface->graphics, format, &support))) goto failed;
    if ((support & (D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE))
            != (D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE))
    { hr = DXGI_ERROR_UNSUPPORTED; goto failed; }
    surface->IDCompositionSurface_iface.lpVtbl = &surface_vtbl.base;
    surface->refs = 1;
    surface->device = state;
    surface->width = surface->committed_width = width;
    surface->height = surface->committed_height = height;
    surface->limit = limit;
    surface->format = format;
    surface->alpha = alpha;
    surface->atlas_supported = level >= D3D_FEATURE_LEVEL_10_0;
    list_init(&surface->updates);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    list_add_tail(&state->surfaces, &surface->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    *out = &surface->IDCompositionSurface_iface;
    return S_OK;
failed:
    if (surface->backend) IWineDXGICompositionDevice2_Release(surface->backend);
    if (surface->graphics) ID3D11Device_Release(surface->graphics);
    dcomp_rendering_device_release(surface->rendering);
    if (surface->factory) IDCompositionSurfaceFactory_Release(surface->factory);
    IDCompositionDevice_Release(surface->owner);
    free(surface);
    return hr;
}

HRESULT dcomp_surfaces_capture(struct dcomp_surface_device *device,
        struct dcomp_surface_capture **out, unsigned int *count)
{
    struct dcomp_surface_capture *capture, *item;
    struct dcomp_surface *surface;
    struct surface_update *update;
    unsigned int total = 0;

    *out = NULL;
    *count = 0;
    LIST_FOR_EACH_ENTRY(surface, &device->surfaces, struct dcomp_surface, entry)
    {
        if (total == UINT_MAX) return E_OUTOFMEMORY;
        ++total;
    }
    if (!total) return S_OK;
    if (!(capture = calloc(total, sizeof(*capture)))) return E_OUTOFMEMORY;
    *out = capture;
    LIST_FOR_EACH_ENTRY(surface, &device->surfaces, struct dcomp_surface, entry)
    {
        surface->capture_index = *count;
        item = &capture[(*count)++];
        item->surface = surface;
        dcomp_surface_addref(surface);
        item->width = surface->width;
        item->height = surface->height;
        item->reset = surface->reset;
        if (!item->reset && (item->previous = surface->committed))
            InterlockedIncrement(&item->previous->refs);
        if (surface->update_count && !(item->updates = calloc(surface->update_count, sizeof(*item->updates))))
            return E_OUTOFMEMORY;
        LIST_FOR_EACH_ENTRY(update, &surface->updates, struct surface_update, entry)
        {
            item->updates[item->update_count++] = update;
            InterlockedIncrement(&update->refs);
        }
    }
    return S_OK;
}

void dcomp_surface_select(struct dcomp_surface *surface, struct dcomp_surface_device *device,
        struct dcomp_surface_snapshot *out)
{
    out->index = DCOMP_SCENE_NONE;
    out->frame = NULL;
    if (surface->device == device) out->index = surface->capture_index;
    else if ((out->frame = surface->committed)) InterlockedIncrement(&out->frame->refs);
}

static HRESULT prepare_surface(struct dcomp_surface_capture *capture)
{
    struct dcomp_surface *surface = capture->surface;
    struct dcomp_surface_frame *frame;
    struct surface_update *update;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *scratch = NULL;
    unsigned int i, width = 0, height = 0;
    D3D11_BOX box;
    HRESULT hr;

    if (!capture->update_count) return S_OK;
    if (!(frame = calloc(1, sizeof(*frame)))) return E_OUTOFMEMORY;
    frame->refs = 1;
    ID3D11Device_GetImmediateContext(surface->graphics, &context);
    if (FAILED(hr = create_texture(surface, capture->width, capture->height, FALSE, &frame->texture))) goto done;
    for (i = 0; i < capture->update_count; ++i)
    {
        update = capture->updates[i];
        if (update->texture) continue;
        width = max(width, update->rect.right - update->rect.left);
        height = max(height, update->rect.bottom - update->rect.top);
    }
    if (width && FAILED(hr = create_texture(surface, width, height, FALSE, &scratch))) goto done;
    if (capture->previous)
        ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)frame->texture, (ID3D11Resource *)capture->previous->texture);
    for (i = 0; i < capture->update_count; ++i)
    {
        update = capture->updates[i];
        box = (D3D11_BOX){update->source.x, update->source.y, 0,
                update->source.x + update->rect.right - update->rect.left,
                update->source.y + update->rect.bottom - update->rect.top, 1};
        if (update->texture)
            ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)frame->texture, 0,
                    update->rect.left, update->rect.top, 0, (ID3D11Resource *)update->texture, 0, &box);
        else
        {
            D3D11_BOX source = {update->rect.left, update->rect.top, 0, update->rect.right, update->rect.bottom, 1};
            /* A same-resource overlapping copy is not defined by D3D11. Use
             * one temporary texture per commit, reused in command order. */
            ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)scratch, 0, 0, 0, 0,
                    (ID3D11Resource *)frame->texture, 0, &source);
            ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)frame->texture, 0,
                    update->destination.x, update->destination.y, 0, (ID3D11Resource *)scratch, 0, &box);
        }
    }
    hr = IWineDXGICompositionDevice2_create_image(surface->backend, (IUnknown *)frame->texture, &frame->image);
    if (SUCCEEDED(hr))
    {
        capture->prepared = frame;
        frame = NULL;
    }
done:
    if (scratch) ID3D11Texture2D_Release(scratch);
    ID3D11DeviceContext_Release(context);
    frame_release(frame);
    return hr;
}

HRESULT dcomp_surfaces_prepare(struct dcomp_surface_capture *capture, unsigned int count)
{
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < count; ++i)
        if (FAILED(hr = prepare_surface(&capture[i]))) return hr;
    return S_OK;
}

IWineDXGICompositionImage *dcomp_surface_image(const struct dcomp_surface_snapshot *snapshot,
        const struct dcomp_surface_capture *capture)
{
    const struct dcomp_surface_capture *item;
    struct dcomp_surface_frame *frame = snapshot->frame;

    if (snapshot->index != DCOMP_SCENE_NONE)
    {
        item = &capture[snapshot->index];
        frame = item->prepared ? item->prepared : item->previous;
    }
    return frame ? frame->image : NULL;
}

void dcomp_surfaces_adopt(struct dcomp_surface_capture *capture, unsigned int count)
{
    struct dcomp_surface_capture *item;
    struct dcomp_surface *surface;
    unsigned int i, j;

    for (i = 0; i < count; ++i)
    {
        item = &capture[i];
        if (!item->update_count && !item->reset) continue;
        surface = item->surface;
        surface->committed_width = item->width;
        surface->committed_height = item->height;
        surface->reset = FALSE;
        item->displaced = surface->committed;
        surface->committed = item->prepared;
        if (item->prepared) InterlockedIncrement(&item->prepared->refs);
        for (j = 0; j < item->update_count; ++j) list_remove(&item->updates[j]->entry);
        surface->update_count -= item->update_count;
        item->adopted = TRUE;
    }
}

void dcomp_surfaces_release_capture(struct dcomp_surface_capture *capture, unsigned int count)
{
    unsigned int i, j;

    for (i = 0; i < count; ++i)
    {
        for (j = 0; j < capture[i].update_count; ++j)
        {
            if (capture[i].adopted) update_release(capture[i].updates[j]);
            update_release(capture[i].updates[j]);
        }
        free(capture[i].updates);
        frame_release(capture[i].previous);
        frame_release(capture[i].prepared);
        frame_release(capture[i].displaced);
        dcomp_surface_release(capture[i].surface);
    }
    free(capture);
}

void dcomp_surface_release_snapshot(struct dcomp_surface_snapshot *snapshot)
{
    frame_release(snapshot->frame);
}
