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

struct dcomp_compositor;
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
HRESULT dcomp_compositor_wait(struct dcomp_compositor *compositor, UINT64 serial);
HRESULT dcomp_compositor_get_error(struct dcomp_compositor *compositor);
/* The owner must stop concurrent API calls before destruction. This drains
 * callbacks and joins the consumer; it does not leave a detached worker. */
HRESULT dcomp_compositor_destroy(struct dcomp_compositor *compositor);

#endif
