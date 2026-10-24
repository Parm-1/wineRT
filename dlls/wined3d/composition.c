/*
 * Private composition image transport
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

#include "wined3d_private.h"
#include "wined3d_gl.h"
#include "ntuser.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d);

struct wined3d_composition_image
{
    struct wined3d_texture *texture;
    GLsync sync;
};

struct wined3d_composition_target
{
    struct wined3d_device *device;
    HWND window;
    HDC dc;
};

struct composition_image_init
{
    struct wined3d_composition_image *image;
    HRESULT hr;
};

static bool composition_supported(const struct wined3d_device *device)
{
    return !(device->wined3d->flags & WINED3D_NO3D) && wined3d_get_renderer() == WINED3D_RENDERER_OPENGL;
}

static void composition_image_init(void *object)
{
    struct composition_image_init *args = object;
    struct wined3d_composition_image *image = args->image;
    struct wined3d_texture *texture = image->texture;
    struct wined3d_context *context;
    struct wined3d_context_gl *context_gl;
    const struct wined3d_gl_info *gl_info;

    if (!(context = context_acquire(texture->resource.device, texture, 0))) return;
    context_gl = wined3d_context_gl(context);
    gl_info = context_gl->gl_info;
    args->hr = E_FAIL;
    if (!context_gl->valid) goto done;
    if (!gl_info->supported[ARB_SYNC])
    {
        args->hr = WINED3DERR_NOTAVAILABLE;
        goto done;
    }
    if (!wined3d_texture_load_location(texture, 0, &context_gl->c, WINED3D_LOCATION_TEXTURE_RGB))
        goto done;

    /* The snapshot copy precedes this callback on the device's command stream.
     * Offscreen textures use its current context. Flush the fence so a different
     * context in this device's share group can wait on the GPU dependency. */
    image->sync = GL_EXTCALL(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0));
    gl_info->gl_ops.gl.p_glFlush();
    if (image->sync && gl_info->gl_ops.gl.p_glGetError() == GL_NO_ERROR)
        args->hr = S_OK;
    else if (image->sync)
    {
        GL_EXTCALL(glDeleteSync(image->sync));
        image->sync = NULL;
    }
done:
    context_release(&context_gl->c);
}

HRESULT CDECL wined3d_composition_image_create(struct wined3d_texture *texture,
        struct wined3d_composition_image **out)
{
    struct wined3d_device *device = texture->resource.device;
    struct composition_image_init args;
    struct wined3d_composition_image *image;

    TRACE("texture %p, out %p.\n", texture, out);

    *out = NULL;
    if (!composition_supported(device)) return WINED3DERR_NOTAVAILABLE;
    if (texture->resource.type != WINED3D_RTYPE_TEXTURE_2D || texture->level_count != 1
            || texture->layer_count != 1 || texture->resource.multisample_type != WINED3D_MULTISAMPLE_NONE)
        return WINED3DERR_INVALIDCALL;
    if (!(image = calloc(1, sizeof(*image)))) return E_OUTOFMEMORY;
    image->texture = texture;
    args.image = image;
    args.hr = E_FAIL;
    wined3d_cs_execute(device->cs, composition_image_init, &args);
    if (FAILED(args.hr))
    {
        free(image);
        return args.hr;
    }
    wined3d_texture_incref(texture);
    wined3d_device_incref(device);
    *out = image;
    return S_OK;
}

static void composition_image_cleanup(void *object)
{
    struct wined3d_composition_image *image = object;
    struct wined3d_context *context;
    struct wined3d_context_gl *context_gl;
    const struct wined3d_gl_info *gl_info;

    if (!(context = context_acquire(image->texture->resource.device, NULL, 0))) return;
    context_gl = wined3d_context_gl(context);
    gl_info = context_gl->gl_info;
    /* GL retains the sync and texture storage for already submitted consumers. */
    if (context_gl->valid) GL_EXTCALL(glDeleteSync(image->sync));
    context_release(&context_gl->c);
}

void CDECL wined3d_composition_image_destroy(struct wined3d_composition_image *image)
{
    struct wined3d_device *device = image->texture->resource.device;

    wined3d_cs_execute(device->cs, composition_image_cleanup, image);
    wined3d_texture_decref(image->texture);
    wined3d_device_decref(device);
    free(image);
}

struct composition_target_init
{
    struct wined3d_composition_target *target;
    BOOL topmost;
    HRESULT hr;
};

static void composition_target_init(void *object)
{
    struct composition_target_init *args = object;
    struct wined3d_composition_target *target = args->target;
    struct wined3d_context *context;
    struct wined3d_context_gl *context_gl;
    DWORD error;

    if (!(context = context_acquire(target->device, NULL, 0))) return;
    context_gl = wined3d_context_gl(context);
    args->hr = E_FAIL;
    if (!context_gl->valid) goto done;
    if (!context_gl->gl_info->supported[ARB_SYNC] || !context_gl->gl_info->fbo_ops.glBlitFramebuffer)
    {
        args->hr = WINED3DERR_NOTAVAILABLE;
        goto done;
    }
    SetLastError(0);
    target->dc = NtUserCreateCompositionDC(target->window, context_gl->pixel_format, args->topmost);
    error = GetLastError();
    args->hr = target->dc ? S_OK : error ? HRESULT_FROM_WIN32(error) : E_FAIL;
done:
    context_release(&context_gl->c);
}

HRESULT CDECL wined3d_composition_target_create(struct wined3d_device *device, HWND window,
        BOOL topmost, struct wined3d_composition_target **out)
{
    struct wined3d_composition_target *target;
    struct composition_target_init args;

    TRACE("device %p, window %p, topmost %#x, out %p.\n", device, window, topmost, out);

    *out = NULL;
    if (!composition_supported(device)) return WINED3DERR_NOTAVAILABLE;
    if (!(target = calloc(1, sizeof(*target)))) return E_OUTOFMEMORY;
    target->device = device;
    target->window = window;
    args.target = target;
    args.topmost = topmost;
    args.hr = E_FAIL;
    wined3d_cs_execute(device->cs, composition_target_init, &args);
    if (FAILED(args.hr))
    {
        free(target);
        return args.hr;
    }
    wined3d_device_incref(device);
    *out = target;
    return S_OK;
}

void CDECL wined3d_composition_target_destroy(struct wined3d_composition_target *target)
{
    /* Presentation is synchronous with respect to the CPU command stream. No
     * context remains bound to this DC after a presentation call. */
    DeleteDC(target->dc);
    wined3d_device_decref(target->device);
    free(target);
}

HRESULT CDECL wined3d_composition_target_get_update_event(struct wined3d_composition_target *target, HANDLE *event)
{
    DWORD error;

    SetLastError(0);
    if ((*event = NtUserGetCompositionUpdateEvent(target->window, target->dc))) return S_OK;
    error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

HRESULT CDECL wined3d_composition_target_clear(struct wined3d_composition_target *target)
{
    DWORD error;

    SetLastError(0);
    if (NtUserClearCompositionDC(target->window, target->dc)) return S_OK;
    error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

struct composition_present
{
    struct wined3d_composition_target *target;
    struct wined3d_composition_image *image;
    BOOL ignore_alpha;
    HRESULT hr;
};

static void composition_present(void *object)
{
    struct composition_present *args = object;
    struct wined3d_composition_target *target = args->target;
    struct wined3d_context *context;
    struct wined3d_context_gl *context_gl;
    const struct wined3d_gl_info *gl_info;
    RGNDATA *data = NULL;
    DWORD bytes, error;
    HRGN region;
    RECT rect;
    SIZE size;

    args->hr = HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    if (!NtUserGetClientRect(target->window, &rect, NtUserGetDpiForWindow(target->window))) return;
    size.cx = rect.right - rect.left;
    size.cy = rect.bottom - rect.top;
    SetLastError(0);
    if (!(region = NtUserGetCompositionRegion(target->window, target->dc)))
    {
        error = GetLastError();
        args->hr = error ? HRESULT_FROM_WIN32(error) : E_FAIL;
        return;
    }
    if (!size.cx || !size.cy)
    {
        args->hr = S_FALSE;
        goto done;
    }
    args->hr = E_FAIL;
    if (!(bytes = GetRegionData(region, 0, NULL))) goto done;
    if (!(data = malloc(bytes)))
    {
        args->hr = E_OUTOFMEMORY;
        goto done;
    }
    if (!GetRegionData(region, bytes, data)) goto done;
    if (!(context = context_acquire(target->device, args->image->texture, 0))) goto done;
    context_gl = wined3d_context_gl(context);
    gl_info = context_gl->gl_info;
    args->hr = E_FAIL;
    if (context_gl->valid)
    {
        GL_EXTCALL(glWaitSync(args->image->sync, 0, GL_TIMEOUT_IGNORED));
        if (gl_info->gl_ops.gl.p_glGetError() == GL_NO_ERROR)
            args->hr = wined3d_context_gl_present_composition(context_gl, target->dc,
                    args->image->texture, &size, (const RECT *)data->Buffer, data->rdh.nCount, args->ignore_alpha);
    }
    context_release(&context_gl->c);
done:
    free(data);
    DeleteObject(region);
}

HRESULT CDECL wined3d_composition_target_present(struct wined3d_composition_target *target,
        struct wined3d_composition_image *image, BOOL ignore_alpha)
{
    struct composition_present args = {target, image, ignore_alpha, E_FAIL};
    struct wined3d_resource *resource = &image->texture->resource;

    if (resource->device != target->device) return WINED3DERR_INVALIDCALL;
    if (resource->format->id != WINED3DFMT_B8G8R8A8_UNORM && resource->format->id != WINED3DFMT_R8G8B8A8_UNORM)
        return WINED3DERR_NOTAVAILABLE;
    wined3d_cs_execute(target->device->cs, composition_present, &args);
    return args.hr;
}
