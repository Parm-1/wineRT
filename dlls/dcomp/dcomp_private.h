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

#ifndef __WINE_DCOMP_PRIVATE_H
#define __WINE_DCOMP_PRIVATE_H

#define COBJMACROS
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "objbase.h"
struct wined3d_resource;
struct wined3d_texture;
struct wined3d_device_parent;
#include "wine/winedxgi.h"

HRESULT dcomp_device_create(IDXGIDevice *dxgi_device, REFIID iid, void **out);
HRESULT dcomp_device_create2(IUnknown *rendering_device, REFIID iid, void **out);
HRESULT dcomp_shared_handle_create(HANDLE *handle);

struct dcomp_compositor;
struct dcomp_batch;
struct dcomp_scene;

#define DCOMP_SCENE_NONE (~0u)
enum dcomp_scene_filter { DCOMP_FILTER_INHERIT, DCOMP_FILTER_NEAREST, DCOMP_FILTER_LINEAR };

/* Nodes are in painter order, with each parent preceding its descendants.
 * The offset is applied before the local row-vector affine matrix and then
 * the parent transform. Clips are local rectangles and affect descendants.
 * This is hard-edged, source-over scene geometry, not the public visual API. */
struct dcomp_scene_node
{
    unsigned int parent, source;
    float offset[2], matrix[6], clip[4], layout_size[2];
    BOOL has_clip, scale_content, hidden;
    enum dcomp_scene_filter filter;
};

enum dcomp_source_type { DCOMP_SOURCE_SWAPCHAIN, DCOMP_SOURCE_IMAGE };

struct dcomp_scene_source
{
    IWineDXGICompositionSwapChain2 *source;
    DXGI_ALPHA_MODE alpha_mode;
    enum dcomp_source_type type;
    /* An immutable surface snapshot. NULL denotes an uninitialized surface,
     * which stays transparent even with DXGI_ALPHA_MODE_IGNORE. */
    IWineDXGICompositionImage *image;
};

struct dcomp_scene_binding
{
    IWineDXGICompositionTarget *target;
    unsigned int node_count, source_count;
    const struct dcomp_scene_node *nodes;
    const struct dcomp_scene_source *sources;
};

struct dcomp_scene_frame
{
    IWineDXGICompositionImage *image;
    unsigned int width, height;
    DXGI_ALPHA_MODE alpha_mode;
};

HRESULT dcomp_scene_create(const struct dcomp_scene_node *nodes, unsigned int count,
        const unsigned int *source_map, unsigned int source_count, struct dcomp_scene **out);
void dcomp_scene_destroy(struct dcomp_scene *scene);
HRESULT dcomp_scene_draw(struct dcomp_scene *scene, IWineDXGICompositionTarget4 *target,
        const struct dcomp_scene_frame *frames);

struct dcomp_binding
{
    IWineDXGICompositionTarget *target;
    IWineDXGICompositionSwapChain2 *source;
    DXGI_ALPHA_MODE alpha_mode;
};

/* Private execution substrate, not the public visual-tree API. Each commit
 * replaces the complete binding set. Preparation failures leave it unchanged.
 * Processing a generation installs its bindings, not its displayed pixels.
 * A source may be NULL to retain a target with no visible content. */
HRESULT dcomp_compositor_create(struct dcomp_compositor **out);
HRESULT dcomp_compositor_commit(struct dcomp_compositor *compositor,
        const struct dcomp_binding *bindings, unsigned int count, UINT64 *serial);
/* Copies the complete immutable scene configuration before publication.
 * Repeated source identities within a target share one subscription/frame. */
HRESULT dcomp_compositor_commit_scenes(struct dcomp_compositor *compositor,
        const struct dcomp_scene_binding *bindings, unsigned int count, UINT64 *serial);
HRESULT dcomp_compositor_prepare_scenes(struct dcomp_compositor *compositor,
        const struct dcomp_scene_binding *bindings, unsigned int count, struct dcomp_batch **out);
HRESULT dcomp_compositor_set_completion_event(struct dcomp_batch *batch, HANDLE event);
/* A successful publish consumes batch and returns the displaced pending batch;
 * failure leaves ownership with the caller. No external COM calls or disposal occur. */
HRESULT dcomp_compositor_publish(struct dcomp_compositor *compositor, struct dcomp_batch *batch,
        UINT64 *serial, struct dcomp_batch **displaced);
void dcomp_compositor_discard(struct dcomp_batch *batch);
/* Once all targets are gone, the graph may reclaim a processed batch from
 * the sleeping consumer. Discard it outside the graph lock. */
struct dcomp_batch *dcomp_compositor_take_idle(struct dcomp_compositor *compositor);
HRESULT dcomp_compositor_wait(struct dcomp_compositor *compositor, UINT64 serial);
HRESULT dcomp_compositor_get_error(struct dcomp_compositor *compositor);
/* The owner must stop concurrent API calls before destruction. This drains
 * callbacks and joins the consumer. A request from a resource-release callback
 * on that worker defers final storage cleanup to its exit. */
HRESULT dcomp_compositor_destroy(struct dcomp_compositor *compositor);
/* Consumes ownership without joining the consumer. Public Release may run
 * under a graphics lock needed to drain retained resources. As with destroy,
 * the owner must stop concurrent API calls before transferring ownership. */
void dcomp_compositor_destroy_async(struct dcomp_compositor *compositor);

#endif
