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
    BOOL retired;
    HGLRC gl_ctx;
    GLuint program, buffer, vao, samplers[2];
    GLint size_location, alpha_location;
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

/* These objects belong exclusively to the target. A private context also
 * keeps composition draws out of application queries and transform feedback.
 * Only the immutable image textures and fences are shared with the producer. */
static HRESULT composition_renderer_init(struct wined3d_composition_target *target,
        const struct wined3d_gl_info *gl_info)
{
    static const char vertex_source[] =
        "#version 150\n"
        "in vec2 position; in vec2 texcoord; out vec2 uv; uniform vec2 size;\n"
        "void main() { gl_Position = vec4(position * vec2(2., -2.) / size"
        " + vec2(-1., 1.), 0., 1.); uv = texcoord; }\n";
    static const char fragment_source[] =
        "#version 150\n"
        "in vec2 uv; out vec4 color; uniform sampler2D image; uniform bool ignore_alpha;\n"
        "void main() { color = texture(image, uv); if (ignore_alpha) color.a = 1.; }\n";
    const char *sources[] = {vertex_source, fragment_source};
    const GLenum types[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    GLuint shader;
    GLint status, image_location;
    unsigned int i;

    if (!(target->program = GL_EXTCALL(glCreateProgram()))) return E_FAIL;
    for (i = 0; i < ARRAY_SIZE(types); ++i)
    {
        if (!(shader = GL_EXTCALL(glCreateShader(types[i])))) return E_FAIL;
        GL_EXTCALL(glShaderSource(shader, 1, &sources[i], NULL));
        GL_EXTCALL(glCompileShader(shader));
        GL_EXTCALL(glGetShaderiv(shader, GL_COMPILE_STATUS, &status));
        if (status) GL_EXTCALL(glAttachShader(target->program, shader));
        GL_EXTCALL(glDeleteShader(shader));
        if (!status) return E_FAIL;
    }
    GL_EXTCALL(glBindAttribLocation(target->program, 0, "position"));
    GL_EXTCALL(glBindAttribLocation(target->program, 1, "texcoord"));
    GL_EXTCALL(glBindFragDataLocation(target->program, 0, "color"));
    GL_EXTCALL(glLinkProgram(target->program));
    GL_EXTCALL(glGetProgramiv(target->program, GL_LINK_STATUS, &status));
    if (!status) return E_FAIL;
    target->size_location = GL_EXTCALL(glGetUniformLocation(target->program, "size"));
    target->alpha_location = GL_EXTCALL(glGetUniformLocation(target->program, "ignore_alpha"));
    if (target->size_location == -1 || target->alpha_location == -1) return E_FAIL;
    GL_EXTCALL(glUseProgram(target->program));
    image_location = GL_EXTCALL(glGetUniformLocation(target->program, "image"));
    if (image_location == -1) return E_FAIL;
    GL_EXTCALL(glUniform1i(image_location, 0));
    GL_EXTCALL(glGenVertexArrays(1, &target->vao));
    GL_EXTCALL(glBindVertexArray(target->vao));
    GL_EXTCALL(glGenBuffers(1, &target->buffer));
    GL_EXTCALL(glBindBuffer(GL_ARRAY_BUFFER, target->buffer));
    GL_EXTCALL(glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), NULL));
    GL_EXTCALL(glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float))));
    GL_EXTCALL(glEnableVertexAttribArray(0));
    GL_EXTCALL(glEnableVertexAttribArray(1));
    GL_EXTCALL(glGenSamplers(2, target->samplers));
    for (i = 0; i < ARRAY_SIZE(target->samplers); ++i)
    {
        GL_EXTCALL(glSamplerParameteri(target->samplers[i], GL_TEXTURE_MIN_FILTER, i ? GL_LINEAR : GL_NEAREST));
        GL_EXTCALL(glSamplerParameteri(target->samplers[i], GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST));
        GL_EXTCALL(glSamplerParameteri(target->samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE));
        GL_EXTCALL(glSamplerParameteri(target->samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE));
    }
    gl_info->gl_ops.gl.p_glEnable(GL_BLEND);
    gl_info->gl_ops.gl.p_glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl_info->gl_ops.gl.p_glDrawBuffer(GL_BACK);
    if (!target->vao || !target->buffer || !target->samplers[0] || !target->samplers[1]) return E_FAIL;
    return gl_info->gl_ops.gl.p_glGetError() == GL_NO_ERROR ? S_OK : E_FAIL;
}

static void composition_target_cleanup(void *object)
{
    struct wined3d_composition_target *target = object;
    struct wined3d_context *context;
    struct wined3d_context_gl *context_gl;
    const struct wined3d_gl_info *gl_info;

    if (!target->gl_ctx) return;
    /* Delete shared objects using a live device context. The target HWND may
     * already be gone; its private VAO dies with its context below. */
    if ((context = context_acquire(target->device, NULL, 0)))
    {
        context_gl = wined3d_context_gl(context);
        gl_info = context_gl->gl_info;
        if (context_gl->valid)
        {
            GL_EXTCALL(glDeleteProgram(target->program));
            GL_EXTCALL(glDeleteBuffers(1, &target->buffer));
            GL_EXTCALL(glDeleteSamplers(2, target->samplers));
        }
        else
            WARN("No GL context for shared object cleanup; objects remain until share-group destruction.\n");
        context_release(context);
    }
    if (!wglDeleteContext(target->gl_ctx))
        ERR("Failed to delete composition context %p, error %lu.\n", target->gl_ctx, GetLastError());
    target->gl_ctx = NULL;
}

struct composition_target_init
{
    struct wined3d_composition_target *target;
    HRESULT hr;
};

static void composition_target_init(void *object)
{
    struct composition_target_init *args = object;
    struct wined3d_composition_target *target = args->target;
    struct wined3d_context *context;
    struct wined3d_context_gl *context_gl;
    const struct wined3d_gl_info *gl_info;
    DWORD error;

    if (!(context = context_acquire(target->device, NULL, 0))) return;
    context_gl = wined3d_context_gl(context);
    args->hr = E_FAIL;
    if (!context_gl->valid) goto done;
    gl_info = context_gl->gl_info;
    if (!gl_info->supported[ARB_SYNC] || !gl_info->supported[ARB_SAMPLER_OBJECTS]
            || gl_info->glsl_version < MAKEDWORD_VERSION(1, 50)
            || !gl_info->gl_ops.ext.p_glGenVertexArrays || !gl_info->p_wglCreateContextAttribsARB)
    {
        args->hr = WINED3DERR_NOTAVAILABLE;
        goto done;
    }
    /* Prepare the renderer on the producer's drawable before committing the
     * reserved plane to its pixel format. Failed initialization is retryable. */
    if (!(target->gl_ctx = context_create_wgl_attribs(gl_info, context_gl->dc, context_gl->gl_ctx))) goto done;
    if (wglMakeCurrent(context_gl->dc, target->gl_ctx))
        args->hr = composition_renderer_init(target, gl_info);
    /* Raw GL operations on the private context must not use Wine's application
     * state cache. Restore its actual context before releasing the acquisition. */
    if (!wined3d_context_gl_set_gl_context(context_gl)) args->hr = E_FAIL;
    if (SUCCEEDED(args->hr))
    {
        SetLastError(0);
        if (!NtUserSetCompositionPixelFormat(target->window, target->dc, context_gl->pixel_format))
        {
            error = GetLastError();
            args->hr = error ? HRESULT_FROM_WIN32(error) : E_FAIL;
        }
    }
done:
    context_release(&context_gl->c);
}

HRESULT CDECL wined3d_composition_target_bind_device(struct wined3d_composition_target *target,
        struct wined3d_device *device)
{
    struct wined3d_composition_target candidate = {0};
    struct composition_target_init args;

    if (target->retired) return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    if (target->device) return target->device == device ? S_OK : WINED3DERR_INVALIDCALL;
    if (!composition_supported(device)) return WINED3DERR_NOTAVAILABLE;
    candidate.device = device;
    candidate.window = target->window;
    candidate.dc = target->dc;
    args.target = &candidate;
    args.hr = E_FAIL;
    wined3d_cs_execute(device->cs, composition_target_init, &args);
    if (FAILED(args.hr))
    {
        wined3d_cs_execute(device->cs, composition_target_cleanup, &candidate);
        return args.hr;
    }
    wined3d_device_incref(device);
    *target = candidate;
    return S_OK;
}

HRESULT CDECL wined3d_composition_target_create(struct wined3d_device *device, HWND window,
        BOOL topmost, struct wined3d_composition_target **out)
{
    struct wined3d_composition_target *target;
    DWORD error;
    HRESULT hr;

    TRACE("device %p, window %p, topmost %#x, out %p.\n", device, window, topmost, out);

    *out = NULL;
    if (!(target = calloc(1, sizeof(*target)))) return E_OUTOFMEMORY;
    target->window = window;
    SetLastError(0);
    if (!(target->dc = NtUserCreateCompositionDC(window, 0, topmost)))
    {
        error = GetLastError();
        free(target);
        return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    if (device && FAILED(hr = wined3d_composition_target_bind_device(target, device)))
    {
        DeleteDC(target->dc);
        free(target);
        return hr;
    }
    *out = target;
    return S_OK;
}

HRESULT CDECL wined3d_composition_target_retire(struct wined3d_composition_target *target)
{
    DWORD error;

    target->retired = TRUE;
    if (!target->dc) return S_OK;
    /* Presentation and cleanup are synchronous command-stream operations.
     * Deleting the DC detaches the native plane and signals its update event,
     * even while an old scene still holds this backend object. */
    if (target->device) wined3d_cs_execute(target->device->cs, composition_target_cleanup, target);
    SetLastError(0);
    if (!DeleteDC(target->dc))
    {
        error = GetLastError();
        return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    target->dc = NULL;
    return S_OK;
}

void CDECL wined3d_composition_target_destroy(struct wined3d_composition_target *target)
{
    if (FAILED(wined3d_composition_target_retire(target))) WARN("Failed to retire target %p.\n", target);
    if (target->device) wined3d_device_decref(target->device);
    free(target);
}

HRESULT CDECL wined3d_composition_target_get_update_event(struct wined3d_composition_target *target, HANDLE *event)
{
    DWORD error;

    SetLastError(0);
    *event = NULL;
    if (target->retired) return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    if ((*event = NtUserGetCompositionUpdateEvent(target->window, target->dc))) return S_OK;
    error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

HRESULT CDECL wined3d_composition_target_clear(struct wined3d_composition_target *target)
{
    DWORD error;

    SetLastError(0);
    if (target->retired) return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
    if (NtUserClearCompositionDC(target->window, target->dc)) return S_OK;
    error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

struct composition_present
{
    struct wined3d_composition_target *target;
    const struct wined3d_composition_primitive *primitives;
    const float *vertices;
    unsigned int primitive_count, vertex_count;
    BOOL stretch;
    HRESULT hr;
};

static HRESULT composition_draw(struct composition_present *args, const struct wined3d_gl_info *gl_info,
        const SIZE *size, const RGNDATA *data)
{
    struct wined3d_composition_target *target = args->target;
    const struct wined3d_composition_primitive *primitive;
    const RECT *rects = (const RECT *)data->Buffer;
    const float *vertices = args->vertices;
    struct wined3d_texture_gl *texture_gl;
    float quad[24];
    RECT bounds = {0, 0, size->cx, size->cy}, rect;
    unsigned int i, j;
    HRESULT hr = E_FAIL;

    if (args->stretch)
    {
        const float positions[] = {0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1,
                0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 1, 1};
        memcpy(quad, positions, sizeof(quad));
        for (i = 0; i < 6; ++i)
        {
            quad[4 * i] *= size->cx;
            quad[4 * i + 1] *= size->cy;
        }
        vertices = quad;
    }
    GL_EXTCALL(glBufferData(GL_ARRAY_BUFFER, (size_t)args->vertex_count * 4 * sizeof(float), vertices, GL_STREAM_DRAW));
    GL_EXTCALL(glUniform2f(target->size_location, size->cx, size->cy));
    gl_info->gl_ops.gl.p_glViewport(0, 0, size->cx, size->cy);
    gl_info->gl_ops.gl.p_glDisable(GL_SCISSOR_TEST);
    gl_info->gl_ops.gl.p_glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl_info->gl_ops.gl.p_glClear(GL_COLOR_BUFFER_BIT);
    gl_info->gl_ops.gl.p_glEnable(GL_SCISSOR_TEST);
    if (gl_info->gl_ops.gl.p_glGetError() != GL_NO_ERROR) goto done;
    for (i = 0; i < args->primitive_count; ++i)
    {
        primitive = &args->primitives[i];
        texture_gl = wined3d_texture_gl(primitive->image->texture);
        GL_EXTCALL(glWaitSync(primitive->image->sync, 0, GL_TIMEOUT_IGNORED));
        gl_info->gl_ops.gl.p_glBindTexture(GL_TEXTURE_2D, texture_gl->texture_rgb.name);
        GL_EXTCALL(glBindSampler(0, target->samplers[!!primitive->linear_filter]));
        GL_EXTCALL(glUniform1i(target->alpha_location, primitive->ignore_alpha));
        for (j = 0; j < data->rdh.nCount; ++j)
        {
            if (!IntersectRect(&rect, &bounds, &rects[j])) continue;
            gl_info->gl_ops.gl.p_glScissor(rect.left, size->cy - rect.bottom,
                    rect.right - rect.left, rect.bottom - rect.top);
            gl_info->gl_ops.gl.p_glDrawArrays(GL_TRIANGLES, primitive->start_vertex, primitive->vertex_count);
        }
        if (gl_info->gl_ops.gl.p_glGetError() != GL_NO_ERROR) goto done;
    }
    if (SwapBuffers(target->dc)) hr = S_OK;
done:
    /* A persistent private context must not keep a caller's last image alive. */
    gl_info->gl_ops.gl.p_glBindTexture(GL_TEXTURE_2D, 0);
    return hr;
}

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
    if (target->retired) return;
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
    if (!(context = context_acquire(target->device, NULL, 0))) goto done;
    context_gl = wined3d_context_gl(context);
    gl_info = context_gl->gl_info;
    args->hr = E_FAIL;
    if (context_gl->valid)
    {
        if (wglMakeCurrent(target->dc, target->gl_ctx))
            args->hr = composition_draw(args, gl_info, &size, data);
        if (!wined3d_context_gl_set_gl_context(context_gl)) args->hr = E_FAIL;
    }
    context_release(&context_gl->c);
done:
    free(data);
    DeleteObject(region);
}

HRESULT CDECL wined3d_composition_target_present(struct wined3d_composition_target *target,
        struct wined3d_composition_image *image, BOOL ignore_alpha)
{
    struct wined3d_composition_primitive primitive = {image, ignore_alpha, TRUE, 0, 6};
    struct composition_present args = {target, &primitive, NULL, 1, 6, TRUE, E_FAIL};
    struct wined3d_resource *resource = &image->texture->resource;

    if (resource->device != target->device) return WINED3DERR_INVALIDCALL;
    if (resource->format->id != WINED3DFMT_B8G8R8A8_UNORM && resource->format->id != WINED3DFMT_R8G8B8A8_UNORM)
        return WINED3DERR_NOTAVAILABLE;
    wined3d_cs_execute(target->device->cs, composition_present, &args);
    return args.hr;
}

HRESULT CDECL wined3d_composition_validate_primitives(
        unsigned int primitive_count, const struct wined3d_composition_primitive *primitives,
        unsigned int vertex_count, const float *vertices)
{
    const struct wined3d_composition_primitive *primitive;
    struct wined3d_resource *resource;
    unsigned int i;
    size_t j, bytes = (size_t)vertex_count * 4 * sizeof(float);

    if ((primitive_count && !primitives) || (vertex_count && !vertices)) return E_POINTER;
    if (vertex_count > INT_MAX || bytes / (4 * sizeof(float)) != vertex_count || bytes > PTRDIFF_MAX)
        return E_INVALIDARG;
    for (i = 0; i < primitive_count; ++i)
    {
        primitive = &primitives[i];
        if (!primitive->image) return E_POINTER;
        if (!primitive->vertex_count || primitive->vertex_count % 3
                || primitive->start_vertex > vertex_count
                || primitive->vertex_count > vertex_count - primitive->start_vertex)
            return E_INVALIDARG;
        resource = &primitive->image->texture->resource;
        if ((resource->format->id != WINED3DFMT_B8G8R8A8_UNORM && resource->format->id != WINED3DFMT_R8G8B8A8_UNORM)
                || wined3d_texture_gl(primitive->image->texture)->target != GL_TEXTURE_2D)
            return WINED3DERR_NOTAVAILABLE;
    }
    for (j = 0; j < (size_t)vertex_count * 4; ++j)
        if (!isfinite(vertices[j])) return E_INVALIDARG;
    return S_OK;
}

HRESULT CDECL wined3d_composition_target_present_primitives(struct wined3d_composition_target *target,
        unsigned int primitive_count, const struct wined3d_composition_primitive *primitives,
        unsigned int vertex_count, const float *vertices)
{
    struct composition_present args = {target, primitives, vertices, primitive_count, vertex_count, FALSE, E_FAIL};
    unsigned int i;
    HRESULT hr;

    if (FAILED(hr = wined3d_composition_validate_primitives(primitive_count, primitives, vertex_count, vertices)))
        return hr;
    for (i = 0; i < primitive_count; ++i)
        if (primitives[i].image->texture->resource.device != target->device) return WINED3DERR_INVALIDCALL;
    if (!primitive_count) return wined3d_composition_target_clear(target);
    wined3d_cs_execute(target->device->cs, composition_present, &args);
    return args.hr;
}
