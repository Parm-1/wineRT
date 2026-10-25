/*
 * Composition swapchains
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "dxgi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(dxgi);

struct composition_image
{
    IWineDXGICompositionImage IWineDXGICompositionImage_iface;
    LONG refcount;
    ID3D11Texture2D *texture;
    struct dxgi_device *device;
    struct wined3d_composition_image *wined3d_image;
    struct list copies;
};

struct composition_image_copy
{
    struct list entry;
    struct dxgi_device *device;
    IWineDXGICompositionImage *image;
};

static struct composition_image *image_from_iface(IWineDXGICompositionImage *iface)
{
    return CONTAINING_RECORD(iface, struct composition_image, IWineDXGICompositionImage_iface);
}

static HRESULT STDMETHODCALLTYPE image_QueryInterface(IWineDXGICompositionImage *iface, REFIID iid, void **object)
{
    if (!object) return E_POINTER;
    *object = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IWineDXGICompositionImage))
        return E_NOINTERFACE;
    IWineDXGICompositionImage_AddRef(iface);
    *object = iface;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE image_AddRef(IWineDXGICompositionImage *iface)
{
    return InterlockedIncrement(&image_from_iface(iface)->refcount);
}

static ULONG STDMETHODCALLTYPE image_Release(IWineDXGICompositionImage *iface)
{
    struct composition_image *image = image_from_iface(iface);
    struct composition_image_copy *copy, *next;
    ULONG refcount = InterlockedDecrement(&image->refcount);

    if (!refcount)
    {
        wined3d_mutex_lock();
        wined3d_composition_image_destroy(image->wined3d_image);
        wined3d_mutex_unlock();
        LIST_FOR_EACH_ENTRY_SAFE(copy, next, &image->copies, struct composition_image_copy, entry)
        {
            IWineDXGICompositionImage_Release(copy->image);
            free(copy);
        }
        ID3D11Texture2D_Release(image->texture);
        IWineDXGIDevice_Release(&image->device->IWineDXGIDevice_iface);
        free(image);
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE image_get_resource(IWineDXGICompositionImage *iface, REFIID iid, void **resource)
{
    if (!resource) return E_POINTER;
    *resource = NULL;
    return ID3D11Texture2D_QueryInterface(image_from_iface(iface)->texture, iid, resource);
}

static const struct IWineDXGICompositionImageVtbl image_vtbl =
{
    image_QueryInterface,
    image_AddRef,
    image_Release,
    image_get_resource,
};

static HRESULT composition_image_create(ID3D11Texture2D *texture, IDXGIDevice *device,
        IWineDXGICompositionImage **out)
{
    struct composition_image *image;
    struct dxgi_resource *resource;
    IDXGIResource1 *dxgi_resource;
    HRESULT hr;

    if (!(image = calloc(1, sizeof(*image)))) return E_OUTOFMEMORY;
    if (FAILED(hr = ID3D11Texture2D_QueryInterface(texture, &IID_IDXGIResource1, (void **)&dxgi_resource)))
    {
        free(image);
        return hr;
    }
    if (!(resource = unsafe_impl_from_IDXGIResource1(dxgi_resource)))
        hr = E_NOINTERFACE;
    else if (device && resource->device != device)
        hr = E_INVALIDARG;
    else
    {
        hr = wined3d_composition_image_create(wined3d_texture_from_resource(resource->wined3d_resource),
                &image->wined3d_image);
        if (SUCCEEDED(hr))
        {
            image->device = CONTAINING_RECORD(resource->device, struct dxgi_device, IWineDXGIDevice_iface);
            IWineDXGIDevice_AddRef(&image->device->IWineDXGIDevice_iface);
        }
    }
    IDXGIResource1_Release(dxgi_resource);
    if (FAILED(hr))
    {
        free(image);
        return hr;
    }
    image->IWineDXGICompositionImage_iface.lpVtbl = &image_vtbl;
    image->refcount = 1;
    list_init(&image->copies);
    ID3D11Texture2D_AddRef(image->texture = texture);
    *out = &image->IWineDXGICompositionImage_iface;
    return S_OK;
}

/* Called under the wined3d mutex, before entering the destination command
 * stream. GL texture names and fences cannot cross unrelated share groups.
 * Stage once per immutable image and destination device; ordinary same-device
 * presentation keeps its original GPU-only path. */
static HRESULT image_get_on_device(struct composition_image *image, struct dxgi_device *device,
        struct wined3d_composition_image **out)
{
    struct composition_image_copy *copy;
    ID3D11Device *src_device, *dst_device;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *staging = NULL, *texture = NULL;
    D3D11_MAPPED_SUBRESOURCE mapped;
    D3D11_SUBRESOURCE_DATA data;
    D3D11_TEXTURE2D_DESC desc;
    HRESULT hr;

    if (image->device == device)
    {
        *out = image->wined3d_image;
        return S_OK;
    }
    LIST_FOR_EACH_ENTRY(copy, &image->copies, struct composition_image_copy, entry)
    {
        if (copy->device != device) continue;
        *out = image_from_iface(copy->image)->wined3d_image;
        return S_OK;
    }
    if (!(copy = calloc(1, sizeof(*copy)))) return E_OUTOFMEMORY;
    if (FAILED(hr = IWineDXGIDevice_QueryInterface(&device->IWineDXGIDevice_iface,
            &IID_ID3D11Device, (void **)&dst_device)))
    {
        free(copy);
        return hr;
    }
    ID3D11Texture2D_GetDevice(image->texture, &src_device);
    ID3D11Device_GetImmediateContext(src_device, &context);
    ID3D11Texture2D_GetDesc(image->texture, &desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(hr = ID3D11Device_CreateTexture2D(src_device, &desc, NULL, &staging))) goto done;
    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)staging, (ID3D11Resource *)image->texture);
    if (FAILED(hr = ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped)))
        goto done;
    /* Map waits for the producing GPU copy. CreateTexture2D consumes the CPU
     * data before Unmap; preserve row pitch and format without color conversion. */
    data.pSysMem = mapped.pData;
    data.SysMemPitch = mapped.RowPitch;
    data.SysMemSlicePitch = 0;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    hr = ID3D11Device_CreateTexture2D(dst_device, &desc, &data, &texture);
    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
    if (FAILED(hr)) goto done;
    if (FAILED(hr = composition_image_create(texture, (IDXGIDevice *)&device->IWineDXGIDevice_iface, &copy->image)))
        goto done;
    copy->device = device;
    list_add_tail(&image->copies, &copy->entry);
    *out = image_from_iface(copy->image)->wined3d_image;
done:
    if (texture) ID3D11Texture2D_Release(texture);
    if (staging) ID3D11Texture2D_Release(staging);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(src_device);
    ID3D11Device_Release(dst_device);
    if (FAILED(hr)) free(copy);
    return hr;
}

/* This is a factory operation, not QI across the image and resource identities. */
static HRESULT acquire_image(IWineDXGICompositionImage *image, REFIID iid, void **frame)
{
    if (IsEqualGUID(iid, &IID_IWineDXGICompositionImage))
        return IWineDXGICompositionImage_QueryInterface(image, iid, frame);
    return IWineDXGICompositionImage_get_resource(image, iid, frame);
}

struct composition_target
{
    IWineDXGICompositionTarget5 IWineDXGICompositionTarget5_iface;
    LONG refcount;
    struct dxgi_device *device;
    struct wined3d_composition_target *wined3d_target;
};

static struct composition_target *target_from_iface(IWineDXGICompositionTarget5 *iface)
{
    return CONTAINING_RECORD(iface, struct composition_target, IWineDXGICompositionTarget5_iface);
}

static HRESULT STDMETHODCALLTYPE target_QueryInterface(IWineDXGICompositionTarget5 *iface, REFIID iid, void **object)
{
    if (!object) return E_POINTER;
    *object = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IWineDXGICompositionTarget)
            && !IsEqualGUID(iid, &IID_IWineDXGICompositionTarget2)
            && !IsEqualGUID(iid, &IID_IWineDXGICompositionTarget3)
            && !IsEqualGUID(iid, &IID_IWineDXGICompositionTarget4)
            && !IsEqualGUID(iid, &IID_IWineDXGICompositionTarget5))
        return E_NOINTERFACE;
    IWineDXGICompositionTarget5_AddRef(iface);
    *object = iface;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE target_AddRef(IWineDXGICompositionTarget5 *iface)
{
    return InterlockedIncrement(&target_from_iface(iface)->refcount);
}

static ULONG STDMETHODCALLTYPE target_Release(IWineDXGICompositionTarget5 *iface)
{
    struct composition_target *target = target_from_iface(iface);
    ULONG refcount = InterlockedDecrement(&target->refcount);

    if (!refcount)
    {
        wined3d_mutex_lock();
        wined3d_composition_target_destroy(target->wined3d_target);
        wined3d_mutex_unlock();
        if (target->device) IWineDXGIDevice_Release(&target->device->IWineDXGIDevice_iface);
        free(target);
    }
    return refcount;
}

static HRESULT target_bind_device(struct composition_target *target, struct dxgi_device *device)
{
    HRESULT hr;

    if (target->device)
        return wined3d_composition_target_bind_device(target->wined3d_target, target->device->wined3d_device);
    if (FAILED(hr = wined3d_composition_target_bind_device(target->wined3d_target, device->wined3d_device)))
        return hr;
    target->device = device;
    IWineDXGIDevice_AddRef(&device->IWineDXGIDevice_iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_present(IWineDXGICompositionTarget5 *iface,
        IWineDXGICompositionImage *image, DXGI_ALPHA_MODE alpha_mode)
{
    struct composition_target *target = target_from_iface(iface);
    struct wined3d_composition_image *local;
    D3D11_TEXTURE2D_DESC desc;
    HRESULT hr;

    if (!image) return E_POINTER;
    if (image->lpVtbl != &image_vtbl) return E_NOINTERFACE;
    if (alpha_mode != DXGI_ALPHA_MODE_PREMULTIPLIED && alpha_mode != DXGI_ALPHA_MODE_IGNORE)
        return E_NOTIMPL;
    ID3D11Texture2D_GetDesc(image_from_iface(image)->texture, &desc);
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
        return DXGI_ERROR_UNSUPPORTED;
    wined3d_mutex_lock();
    if (SUCCEEDED(hr = target_bind_device(target, image_from_iface(image)->device))
            && SUCCEEDED(hr = image_get_on_device(image_from_iface(image), target->device, &local)))
        hr = wined3d_composition_target_present(target->wined3d_target, local, alpha_mode == DXGI_ALPHA_MODE_IGNORE);
    wined3d_mutex_unlock();
    return hr;
}

static HRESULT STDMETHODCALLTYPE target_get_update_event(IWineDXGICompositionTarget5 *iface, HANDLE *event)
{
    HRESULT hr;

    if (!event) return E_POINTER;
    *event = NULL;
    wined3d_mutex_lock();
    hr = wined3d_composition_target_get_update_event(target_from_iface(iface)->wined3d_target, event);
    wined3d_mutex_unlock();
    return hr;
}

static HRESULT STDMETHODCALLTYPE target_clear(IWineDXGICompositionTarget5 *iface)
{
    HRESULT hr;

    wined3d_mutex_lock();
    hr = wined3d_composition_target_clear(target_from_iface(iface)->wined3d_target);
    wined3d_mutex_unlock();
    return hr;
}

static HRESULT STDMETHODCALLTYPE target_present_primitives(IWineDXGICompositionTarget5 *iface,
        UINT primitive_count, const wine_dxgi_composition_primitive *primitives,
        UINT vertex_count, const float *vertices)
{
    struct composition_target *target = target_from_iface(iface);
    struct wined3d_composition_primitive *draws = NULL;
    HRESULT hr = S_OK;
    unsigned int i;

    if ((primitive_count && !primitives) || (vertex_count && !vertices)) return E_POINTER;
    if (primitive_count && !(draws = calloc(primitive_count, sizeof(*draws)))) return E_OUTOFMEMORY;
    for (i = 0; i < primitive_count; ++i)
    {
        if (!primitives[i].image) { hr = E_POINTER; break; }
        if (primitives[i].image->lpVtbl != &image_vtbl) { hr = E_NOINTERFACE; break; }
        if (primitives[i].alpha_mode != DXGI_ALPHA_MODE_PREMULTIPLIED
                && primitives[i].alpha_mode != DXGI_ALPHA_MODE_IGNORE) { hr = E_NOTIMPL; break; }
        draws[i].image = image_from_iface(primitives[i].image)->wined3d_image;
        draws[i].ignore_alpha = primitives[i].alpha_mode == DXGI_ALPHA_MODE_IGNORE;
        draws[i].linear_filter = primitives[i].linear_filter;
        draws[i].start_vertex = primitives[i].start_vertex;
        draws[i].vertex_count = primitives[i].vertex_count;
    }
    if (SUCCEEDED(hr))
    {
        wined3d_mutex_lock();
        hr = wined3d_composition_validate_primitives(primitive_count, draws, vertex_count, vertices);
        if (SUCCEEDED(hr) && primitive_count)
            hr = target_bind_device(target, image_from_iface(primitives[0].image)->device);
        for (i = 0; SUCCEEDED(hr) && i < primitive_count; ++i)
            hr = image_get_on_device(image_from_iface(primitives[i].image), target->device, &draws[i].image);
        if (SUCCEEDED(hr))
            hr = wined3d_composition_target_present_primitives(target->wined3d_target,
                    primitive_count, draws, vertex_count, vertices);
        wined3d_mutex_unlock();
    }
    free(draws);
    return hr;
}

static HRESULT STDMETHODCALLTYPE target_retire(IWineDXGICompositionTarget5 *iface)
{
    HRESULT hr;

    wined3d_mutex_lock();
    hr = wined3d_composition_target_retire(target_from_iface(iface)->wined3d_target);
    wined3d_mutex_unlock();
    return hr;
}

static const struct IWineDXGICompositionTarget5Vtbl target_vtbl =
{
    target_QueryInterface,
    target_AddRef,
    target_Release,
    target_present,
    target_get_update_event,
    target_clear,
    target_present_primitives,
    target_retire,
};

static struct dxgi_device *device_from_iface(IWineDXGICompositionDevice2 *iface)
{
    return CONTAINING_RECORD(iface, struct dxgi_device, IWineDXGICompositionDevice2_iface);
}

static HRESULT STDMETHODCALLTYPE composition_device_QueryInterface(IWineDXGICompositionDevice2 *iface,
        REFIID iid, void **object)
{
    if (!object) return E_POINTER;
    return IWineDXGIDevice_QueryInterface(&device_from_iface(iface)->IWineDXGIDevice_iface, iid, object);
}

static ULONG STDMETHODCALLTYPE composition_device_AddRef(IWineDXGICompositionDevice2 *iface)
{
    return IWineDXGIDevice_AddRef(&device_from_iface(iface)->IWineDXGIDevice_iface);
}

static ULONG STDMETHODCALLTYPE composition_device_Release(IWineDXGICompositionDevice2 *iface)
{
    return IWineDXGIDevice_Release(&device_from_iface(iface)->IWineDXGIDevice_iface);
}

static HRESULT composition_target_create(struct dxgi_device *device,
        HWND window, BOOL topmost, IWineDXGICompositionTarget **out)
{
    struct composition_target *target;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(target = calloc(1, sizeof(*target)))) return E_OUTOFMEMORY;
    wined3d_mutex_lock();
    hr = wined3d_composition_target_create(device ? device->wined3d_device : NULL,
            window, topmost, &target->wined3d_target);
    wined3d_mutex_unlock();
    if (FAILED(hr))
    {
        free(target);
        return hr;
    }
    target->IWineDXGICompositionTarget5_iface.lpVtbl = &target_vtbl;
    target->refcount = 1;
    target->device = device;
    if (device) IWineDXGIDevice_AddRef(&device->IWineDXGIDevice_iface);
    *out = (IWineDXGICompositionTarget *)&target->IWineDXGICompositionTarget5_iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE composition_device_create_target(IWineDXGICompositionDevice2 *iface,
        HWND window, BOOL topmost, IWineDXGICompositionTarget **out)
{
    return composition_target_create(device_from_iface(iface), window, topmost, out);
}

static HRESULT STDMETHODCALLTYPE composition_device_create_image(IWineDXGICompositionDevice2 *iface,
        IUnknown *resource, IWineDXGICompositionImage **out)
{
    struct dxgi_device *device = device_from_iface(iface);
    ID3D11Texture2D *texture;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!resource) return E_INVALIDARG;
    if (FAILED(hr = IUnknown_QueryInterface(resource, &IID_ID3D11Texture2D, (void **)&texture))) return hr;
    wined3d_mutex_lock();
    hr = composition_image_create(texture, (IDXGIDevice *)&device->IWineDXGIDevice_iface, out);
    wined3d_mutex_unlock();
    ID3D11Texture2D_Release(texture);
    return hr;
}

static const struct IWineDXGICompositionDevice2Vtbl composition_device_vtbl =
{
    composition_device_QueryInterface,
    composition_device_AddRef,
    composition_device_Release,
    composition_device_create_target,
    composition_device_create_image,
};

void dxgi_composition_device_init(struct dxgi_device *device)
{
    device->IWineDXGICompositionDevice2_iface.lpVtbl = &composition_device_vtbl;
}

static struct dxgi_factory *factory_from_iface(IWineDXGICompositionFactory *iface)
{
    return CONTAINING_RECORD(iface, struct dxgi_factory, IWineDXGICompositionFactory_iface);
}

static HRESULT STDMETHODCALLTYPE composition_factory_QueryInterface(IWineDXGICompositionFactory *iface,
        REFIID iid, void **object)
{
    if (!object) return E_POINTER;
    return IWineDXGIFactory_QueryInterface(&factory_from_iface(iface)->IWineDXGIFactory_iface, iid, object);
}

static ULONG STDMETHODCALLTYPE composition_factory_AddRef(IWineDXGICompositionFactory *iface)
{
    return IWineDXGIFactory_AddRef(&factory_from_iface(iface)->IWineDXGIFactory_iface);
}

static ULONG STDMETHODCALLTYPE composition_factory_Release(IWineDXGICompositionFactory *iface)
{
    return IWineDXGIFactory_Release(&factory_from_iface(iface)->IWineDXGIFactory_iface);
}

static HRESULT STDMETHODCALLTYPE composition_factory_create_target(IWineDXGICompositionFactory *iface,
        HWND window, BOOL topmost, IWineDXGICompositionTarget **out)
{
    return composition_target_create(NULL, window, topmost, out);
}

static const struct IWineDXGICompositionFactoryVtbl composition_factory_vtbl =
{
    composition_factory_QueryInterface,
    composition_factory_AddRef,
    composition_factory_Release,
    composition_factory_create_target,
};

void dxgi_composition_factory_init(struct dxgi_factory *factory)
{
    factory->IWineDXGICompositionFactory_iface.lpVtbl = &composition_factory_vtbl;
}

struct frame_subscription
{
    IWineDXGICompositionSubscription IWineDXGICompositionSubscription_iface;
    LONG refcount;
    struct list entry;
    struct d3d11_swapchain *swapchain;
    HANDLE event;
};

static struct frame_subscription *subscription_from_iface(IWineDXGICompositionSubscription *iface)
{
    return CONTAINING_RECORD(iface, struct frame_subscription, IWineDXGICompositionSubscription_iface);
}

static HRESULT STDMETHODCALLTYPE subscription_QueryInterface(IWineDXGICompositionSubscription *iface,
        REFIID iid, void **object)
{
    if (!object) return E_POINTER;
    *object = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IWineDXGICompositionSubscription))
        return E_NOINTERFACE;
    IWineDXGICompositionSubscription_AddRef(iface);
    *object = iface;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE subscription_AddRef(IWineDXGICompositionSubscription *iface)
{
    return InterlockedIncrement(&subscription_from_iface(iface)->refcount);
}

static ULONG STDMETHODCALLTYPE subscription_Release(IWineDXGICompositionSubscription *iface)
{
    struct frame_subscription *subscription = subscription_from_iface(iface);
    ULONG refcount = InterlockedDecrement(&subscription->refcount);

    if (!refcount)
    {
        struct d3d11_swapchain *swapchain = subscription->swapchain;

        wined3d_mutex_lock();
        list_remove(&subscription->entry);
        CloseHandle(subscription->event);
        wined3d_mutex_unlock();
        free(subscription);
        IDXGISwapChain4_Release(&swapchain->IDXGISwapChain4_iface);
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE subscription_get_event(IWineDXGICompositionSubscription *iface, HANDLE *event)
{
    struct frame_subscription *subscription = subscription_from_iface(iface);
    HANDLE handle;

    if (!event) return E_POINTER;
    *event = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), subscription->event, GetCurrentProcess(),
            &handle, SYNCHRONIZE, FALSE, 0))
        return HRESULT_FROM_WIN32(GetLastError());
    *event = handle;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE subscription_acquire_frame(IWineDXGICompositionSubscription *iface,
        REFIID iid, void **frame, UINT64 *sequence)
{
    struct frame_subscription *subscription = subscription_from_iface(iface);
    struct d3d11_swapchain *swapchain = subscription->swapchain;
    HRESULT hr = S_FALSE;

    if (frame) *frame = NULL;
    if (sequence) *sequence = 0;
    if (!frame || !sequence) return E_POINTER;

    wined3d_mutex_lock();
    if (swapchain->presented_image
            && SUCCEEDED(hr = acquire_image(swapchain->presented_image, iid, frame)))
    {
        if (ResetEvent(subscription->event))
            *sequence = swapchain->frame_sequence;
        else
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            IUnknown_Release((IUnknown *)*frame);
            *frame = NULL;
        }
    }
    wined3d_mutex_unlock();
    return hr;
}

static const struct IWineDXGICompositionSubscriptionVtbl subscription_vtbl =
{
    subscription_QueryInterface,
    subscription_AddRef,
    subscription_Release,
    subscription_get_event,
    subscription_acquire_frame,
};

static struct d3d11_swapchain *impl_from_IWineDXGICompositionSwapChain2(IWineDXGICompositionSwapChain2 *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_swapchain, IWineDXGICompositionSwapChain2_iface);
}

static HRESULT STDMETHODCALLTYPE composition_QueryInterface(IWineDXGICompositionSwapChain2 *iface,
        REFIID iid, void **object)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain2(iface);

    return IDXGISwapChain4_QueryInterface(&swapchain->IDXGISwapChain4_iface, iid, object);
}

static ULONG STDMETHODCALLTYPE composition_AddRef(IWineDXGICompositionSwapChain2 *iface)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain2(iface);

    return IDXGISwapChain4_AddRef(&swapchain->IDXGISwapChain4_iface);
}

static ULONG STDMETHODCALLTYPE composition_Release(IWineDXGICompositionSwapChain2 *iface)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain2(iface);

    return IDXGISwapChain4_Release(&swapchain->IDXGISwapChain4_iface);
}

static HRESULT STDMETHODCALLTYPE composition_get_frame(IWineDXGICompositionSwapChain2 *iface,
        REFIID iid, void **frame)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain2(iface);
    HRESULT hr = S_FALSE;

    TRACE("iface %p, iid %s, frame %p.\n", iface, debugstr_guid(iid), frame);

    if (!frame) return E_POINTER;
    *frame = NULL;
    wined3d_mutex_lock();
    if (swapchain->presented_image)
        hr = acquire_image(swapchain->presented_image, iid, frame);
    wined3d_mutex_unlock();
    return hr;
}

static HRESULT STDMETHODCALLTYPE composition_subscribe(IWineDXGICompositionSwapChain2 *iface,
        IWineDXGICompositionSubscription **out)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain2(iface);
    struct frame_subscription *subscription;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(subscription = calloc(1, sizeof(*subscription)))) return E_OUTOFMEMORY;
    if (!(subscription->event = CreateEventW(NULL, TRUE, FALSE, NULL)))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        free(subscription);
        return hr;
    }
    subscription->IWineDXGICompositionSubscription_iface.lpVtbl = &subscription_vtbl;
    subscription->refcount = 1;
    subscription->swapchain = swapchain;

    wined3d_mutex_lock();
    if (swapchain->presented_image) SetEvent(subscription->event);
    IDXGISwapChain4_AddRef(&swapchain->IDXGISwapChain4_iface);
    list_add_tail(&swapchain->frame_subscriptions, &subscription->entry);
    wined3d_mutex_unlock();
    *out = &subscription->IWineDXGICompositionSubscription_iface;
    return S_OK;
}

static const struct IWineDXGICompositionSwapChain2Vtbl composition_vtbl =
{
    composition_QueryInterface,
    composition_AddRef,
    composition_Release,
    composition_get_frame,
    composition_subscribe,
};

void d3d11_composition_swapchain_init(struct d3d11_swapchain *swapchain)
{
    swapchain->IWineDXGICompositionSwapChain2_iface.lpVtbl = &composition_vtbl;
    list_init(&swapchain->frame_subscriptions);
}

static void unbind_back_buffer(ID3D11DeviceContext *context, ID3D11Texture2D *back)
{
    ID3D11RenderTargetView *views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ID3D11DepthStencilView *depth_stencil;
    ID3D11Resource *resource;
    unsigned int i, count = 0;
    BOOL changed = FALSE;

    ID3D11DeviceContext_OMGetRenderTargets(context, ARRAY_SIZE(views), views, &depth_stencil);
    for (i = 0; i < ARRAY_SIZE(views); ++i)
    {
        if (!views[i]) continue;
        ID3D11RenderTargetView_GetResource(views[i], &resource);
        if (resource == (ID3D11Resource *)back)
        {
            ID3D11RenderTargetView_Release(views[i]);
            views[i] = NULL;
            changed = TRUE;
        }
        ID3D11Resource_Release(resource);
        if (views[i]) count = i + 1;
    }
    if (changed)
        ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(context, count, views,
                depth_stencil, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, NULL, NULL);
    for (i = 0; i < ARRAY_SIZE(views); ++i)
        if (views[i]) ID3D11RenderTargetView_Release(views[i]);
    if (depth_stencil) ID3D11DepthStencilView_Release(depth_stencil);
}

HRESULT d3d11_composition_swapchain_present(struct d3d11_swapchain *swapchain,
        unsigned int sync_interval, unsigned int flags, const DXGI_PRESENT_PARAMETERS *parameters)
{
    IWineDXGICompositionImage *image = NULL, *previous;
    ID3D11Texture2D *back = NULL, *frame = NULL;
    ID3D11DeviceContext *context = NULL;
    ID3D11Device *device = NULL;
    D3D11_TEXTURE2D_DESC desc;
    struct frame_subscription *subscription;
    HRESULT hr;

    if (sync_interval > 4) return DXGI_ERROR_INVALID_CALL;
    if (sync_interval || (flags & ~DXGI_PRESENT_TEST)) return E_NOTIMPL;
    if (parameters && (parameters->DirtyRectsCount || parameters->pScrollRect || parameters->pScrollOffset))
        return E_NOTIMPL;
    if (flags & DXGI_PRESENT_TEST) return S_OK;

    wined3d_mutex_lock();
    if (FAILED(hr = IDXGISwapChain4_GetBuffer(&swapchain->IDXGISwapChain4_iface, 0,
            &IID_ID3D11Texture2D, (void **)&back))) goto done;
    ID3D11Texture2D_GetDevice(back, &device);
    ID3D11Device_GetImmediateContext(device, &context);
    ID3D11Texture2D_GetDesc(back, &desc);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = desc.MiscFlags = 0;
    if (FAILED(hr = ID3D11Device_CreateTexture2D(device, &desc, NULL, &frame))) goto done;

    /* Retain independent storage before rotating the application buffers. The
     * copy and rotation are submitted to the same device command stream. */
    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)frame, (ID3D11Resource *)back);
    if (FAILED(hr = composition_image_create(frame, NULL, &image))) goto done;
    if (FAILED(hr = wined3d_swapchain_present(swapchain->wined3d_swapchain, NULL, NULL, NULL, 0, 0))) goto done;
    unbind_back_buffer(context, back);
    previous = swapchain->presented_image;
    swapchain->presented_image = image;
    ++swapchain->frame_sequence;
    image = NULL;
    if (previous) IWineDXGICompositionImage_Release(previous);
    InterlockedIncrement(&swapchain->present_count);
    /* Subscription state and the matching frame are published together. No
     * consumer code runs under the graphics lock or on the Present thread. */
    LIST_FOR_EACH_ENTRY(subscription, &swapchain->frame_subscriptions, struct frame_subscription, entry)
        SetEvent(subscription->event);
done:
    if (image) IWineDXGICompositionImage_Release(image);
    if (frame) ID3D11Texture2D_Release(frame);
    if (back) ID3D11Texture2D_Release(back);
    if (context) ID3D11DeviceContext_Release(context);
    if (device) ID3D11Device_Release(device);
    wined3d_mutex_unlock();
    return hr;
}
