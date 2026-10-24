/*
 * DirectComposition rendering devices and surface factories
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
#include "surface.h"
#include "d2d1_3.h"

struct dcomp_surface_factory
{
    IDCompositionSurfaceFactory IDCompositionSurfaceFactory_iface;
    LONG refs;
    IDCompositionDevice *owner;
    struct dcomp_surface_device *state;
    struct dcomp_rendering_device *rendering;
};

static struct dcomp_surface_factory *impl_from_IDCompositionSurfaceFactory(IDCompositionSurfaceFactory *iface)
{
    return CONTAINING_RECORD(iface, struct dcomp_surface_factory, IDCompositionSurfaceFactory_iface);
}

static HRESULT d2d_get_dxgi_device(ID2D1Device *device, IDXGIDevice **out)
{
    D2D1_BITMAP_PROPERTIES1 properties = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED},
            96.0f, 96.0f, D2D1_BITMAP_OPTIONS_TARGET, NULL};
    ID2D1DeviceContext *context;
    ID2D1Bitmap1 *bitmap;
    ID2D1Device2 *device2;
    IDXGISurface *surface;
    HRESULT hr;

    hr = ID2D1Device_QueryInterface(device, &IID_ID2D1Device2, (void **)&device2);
    if (SUCCEEDED(hr))
    {
        hr = ID2D1Device2_GetDxgiDevice(device2, out);
        ID2D1Device2_Release(device2);
    }
    if (hr != E_NOINTERFACE && hr != D2DERR_INVALID_CALL) return hr;

    /* The original ID2D1Device has no DXGI getter. A target bitmap identifies
     * its actual allocation device without assuming a newer interface or
     * replacing the caller's device. This fallback is needed only at binding. */
    if (FAILED(hr = ID2D1Device_CreateDeviceContext(device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context))) return hr;
    hr = ID2D1DeviceContext_CreateBitmap(context, (D2D1_SIZE_U){1, 1}, NULL, 0, &properties, &bitmap);
    if (SUCCEEDED(hr))
    {
        if (SUCCEEDED(hr = ID2D1Bitmap1_GetSurface(bitmap, &surface)))
        {
            hr = IDXGISurface_GetDevice(surface, &IID_IDXGIDevice, (void **)out);
            IDXGISurface_Release(surface);
        }
        ID2D1Bitmap1_Release(bitmap);
    }
    ID2D1DeviceContext_Release(context);
    return hr;
}

void dcomp_rendering_device_addref(struct dcomp_rendering_device *device)
{
    InterlockedIncrement(&device->refs);
}

void dcomp_rendering_device_release(struct dcomp_rendering_device *device)
{
    if (!device || InterlockedDecrement(&device->refs)) return;
    if (device->identity) IUnknown_Release(device->identity);
    if (device->d2d) ID2D1Device_Release(device->d2d);
    if (device->dxgi) IDXGIDevice_Release(device->dxgi);
    free(device);
}

HRESULT dcomp_rendering_device_create(IUnknown *object, BOOL allow_d2d, struct dcomp_rendering_device **out)
{
    struct dcomp_rendering_device *device;
    HRESULT hr;

    *out = NULL;
    if (!object) return E_INVALIDARG;
    if (!(device = calloc(1, sizeof(*device)))) return E_OUTOFMEMORY;
    device->refs = 1;
    hr = IUnknown_QueryInterface(object, &IID_IDXGIDevice, (void **)&device->dxgi);
    if (hr == E_NOINTERFACE && allow_d2d)
    {
        if (SUCCEEDED(hr = IUnknown_QueryInterface(object, &IID_ID2D1Device, (void **)&device->d2d)))
            hr = d2d_get_dxgi_device(device->d2d, &device->dxgi);
    }
    if (SUCCEEDED(hr)) hr = IDXGIDevice_QueryInterface(device->dxgi, &IID_IUnknown, (void **)&device->identity);
    if (FAILED(hr))
    {
        dcomp_rendering_device_release(device);
        return hr;
    }
    *out = device;
    return S_OK;
}

static ULONG WINAPI factory_AddRef(IDCompositionSurfaceFactory *iface)
{
    return InterlockedIncrement(&impl_from_IDCompositionSurfaceFactory(iface)->refs);
}

static ULONG WINAPI factory_Release(IDCompositionSurfaceFactory *iface)
{
    struct dcomp_surface_factory *factory = impl_from_IDCompositionSurfaceFactory(iface);
    ULONG refs = InterlockedDecrement(&factory->refs);

    if (refs) return refs;
    dcomp_rendering_device_release(factory->rendering);
    IDCompositionDevice_Release(factory->owner);
    free(factory);
    return 0;
}

static HRESULT WINAPI factory_QueryInterface(IDCompositionSurfaceFactory *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IDCompositionSurfaceFactory)) return E_NOINTERFACE;
    factory_AddRef(iface);
    *out = iface;
    return S_OK;
}

static HRESULT WINAPI factory_CreateSurface(IDCompositionSurfaceFactory *iface, UINT width, UINT height,
        DXGI_FORMAT format, DXGI_ALPHA_MODE alpha, IDCompositionSurface **out)
{
    struct dcomp_surface_factory *factory = impl_from_IDCompositionSurfaceFactory(iface);
    HRESULT hr;

    factory_AddRef(iface);
    hr = dcomp_surface_create(factory->owner, factory->rendering, factory->state, iface,
            width, height, format, alpha, out);
    factory_Release(iface);
    return hr;
}

static HRESULT WINAPI factory_CreateVirtualSurface(IDCompositionSurfaceFactory *iface, UINT width, UINT height,
        DXGI_FORMAT format, DXGI_ALPHA_MODE alpha, IDCompositionVirtualSurface **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IDCompositionSurfaceFactoryVtbl factory_vtbl =
{
    factory_QueryInterface, factory_AddRef, factory_Release,
    factory_CreateSurface, factory_CreateVirtualSurface,
};

HRESULT dcomp_surface_factory_create(IDCompositionDevice *owner, struct dcomp_surface_device *state,
        IUnknown *rendering_device, IDCompositionSurfaceFactory **out)
{
    struct dcomp_surface_factory *factory;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!rendering_device) return E_INVALIDARG;
    if (!(factory = calloc(1, sizeof(*factory)))) return E_OUTOFMEMORY;
    if (FAILED(hr = dcomp_rendering_device_create(rendering_device, TRUE, &factory->rendering)))
    {
        free(factory);
        return hr;
    }
    factory->IDCompositionSurfaceFactory_iface.lpVtbl = &factory_vtbl;
    factory->refs = 1;
    factory->owner = owner;
    IDCompositionDevice_AddRef(owner);
    factory->state = state;
    *out = &factory->IDCompositionSurfaceFactory_iface;
    return S_OK;
}
