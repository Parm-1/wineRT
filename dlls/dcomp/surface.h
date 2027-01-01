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

#ifndef __WINE_DCOMP_SURFACE_H
#define __WINE_DCOMP_SURFACE_H

#include "dcomp.h"
#include "wine/list.h"

struct dcomp_surface;
struct dcomp_surface_frame;
struct surface_update;

/* Immutable rendering association, shared by the device's implicit factory,
 * explicit factories and their surfaces. COM callbacks run outside the graph lock. */
struct dcomp_rendering_device
{
    LONG refs;
    IDXGIDevice *dxgi;
    ID2D1Device *d2d;
};

struct dcomp_surface_device
{
    struct list surfaces, atlases;
    struct dcomp_surface *active;
    UINT64 resize_serial;
    BOOL allow_repeated_draw;
};

struct dcomp_surface_capture
{
    struct dcomp_surface *surface;
    struct surface_update **updates;
    unsigned int update_count, width, height;
    BOOL reset;
    struct dcomp_surface_frame *previous, *prepared, *displaced;
    BOOL adopted;
};

struct dcomp_surface_snapshot
{
    unsigned int index;
    struct dcomp_surface_frame *frame;
};

void dcomp_surfaces_init(struct dcomp_surface_device *device, BOOL allow_repeated_draw);
HRESULT dcomp_rendering_device_create(IUnknown *device, BOOL allow_d2d, struct dcomp_rendering_device **out);
void dcomp_rendering_device_addref(struct dcomp_rendering_device *device);
void dcomp_rendering_device_release(struct dcomp_rendering_device *device);
HRESULT dcomp_surface_factory_create(IDCompositionDevice *owner, struct dcomp_surface_device *state,
        IUnknown *rendering_device, IDCompositionSurfaceFactory **out);
HRESULT dcomp_surface_create(IDCompositionDevice *owner, struct dcomp_rendering_device *device,
        struct dcomp_surface_device *state, IDCompositionSurfaceFactory *factory, unsigned int width, unsigned int height,
        DXGI_FORMAT format, DXGI_ALPHA_MODE alpha, IDCompositionSurface **out);
struct dcomp_surface *dcomp_surface_from_iface(IDCompositionSurface *iface);
BOOL dcomp_surface_has_device(struct dcomp_surface *surface, IDCompositionDevice *device);
DXGI_ALPHA_MODE dcomp_surface_alpha(struct dcomp_surface *surface);
/* Called while capturing input regions under dcomp_graph_lock. */
void dcomp_surface_get_size(struct dcomp_surface *surface, struct dcomp_surface_device *device,
        unsigned int *width, unsigned int *height);
ULONG dcomp_surface_addref(struct dcomp_surface *surface);
ULONG dcomp_surface_release(struct dcomp_surface *surface);

/* Capture, selection and adoption hold dcomp_graph_lock and only retain internal
 * references. Preparation and release perform external GPU/COM calls and must
 * run outside it. A successful publication alone admits the captured updates. */
HRESULT dcomp_surfaces_capture(struct dcomp_surface_device *device,
        struct dcomp_surface_capture **out, unsigned int *count);
void dcomp_surface_select(struct dcomp_surface *surface, struct dcomp_surface_device *device,
        struct dcomp_surface_snapshot *out);
HRESULT dcomp_surfaces_prepare(struct dcomp_surface_capture *capture, unsigned int count);
IWineDXGICompositionImage *dcomp_surface_image(const struct dcomp_surface_snapshot *snapshot,
        const struct dcomp_surface_capture *capture);
void dcomp_surfaces_adopt(struct dcomp_surface_capture *capture, unsigned int count);
void dcomp_surfaces_release_capture(struct dcomp_surface_capture *capture, unsigned int count);
void dcomp_surface_release_snapshot(struct dcomp_surface_snapshot *snapshot);

#endif
