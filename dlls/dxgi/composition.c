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

static struct d3d11_swapchain *impl_from_IWineDXGICompositionSwapChain(IWineDXGICompositionSwapChain *iface)
{
    return CONTAINING_RECORD(iface, struct d3d11_swapchain, IWineDXGICompositionSwapChain_iface);
}

static HRESULT STDMETHODCALLTYPE composition_QueryInterface(IWineDXGICompositionSwapChain *iface,
        REFIID iid, void **object)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain(iface);

    return IDXGISwapChain4_QueryInterface(&swapchain->IDXGISwapChain4_iface, iid, object);
}

static ULONG STDMETHODCALLTYPE composition_AddRef(IWineDXGICompositionSwapChain *iface)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain(iface);

    return IDXGISwapChain4_AddRef(&swapchain->IDXGISwapChain4_iface);
}

static ULONG STDMETHODCALLTYPE composition_Release(IWineDXGICompositionSwapChain *iface)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain(iface);

    return IDXGISwapChain4_Release(&swapchain->IDXGISwapChain4_iface);
}

static HRESULT STDMETHODCALLTYPE composition_get_frame(IWineDXGICompositionSwapChain *iface,
        REFIID iid, void **frame)
{
    struct d3d11_swapchain *swapchain = impl_from_IWineDXGICompositionSwapChain(iface);
    HRESULT hr = S_FALSE;

    TRACE("iface %p, iid %s, frame %p.\n", iface, debugstr_guid(iid), frame);

    if (!frame) return E_POINTER;
    *frame = NULL;
    wined3d_mutex_lock();
    if (swapchain->presented_texture)
        hr = ID3D11Texture2D_QueryInterface(swapchain->presented_texture, iid, frame);
    wined3d_mutex_unlock();
    return hr;
}

static const struct IWineDXGICompositionSwapChainVtbl composition_vtbl =
{
    composition_QueryInterface,
    composition_AddRef,
    composition_Release,
    composition_get_frame,
};

void d3d11_composition_swapchain_init(struct d3d11_swapchain *swapchain)
{
    swapchain->IWineDXGICompositionSwapChain_iface.lpVtbl = &composition_vtbl;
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
    ID3D11Texture2D *back = NULL, *frame = NULL, *previous;
    ID3D11DeviceContext *context = NULL;
    ID3D11Device *device = NULL;
    D3D11_TEXTURE2D_DESC desc;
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
    if (FAILED(hr = wined3d_swapchain_present(swapchain->wined3d_swapchain, NULL, NULL, NULL, 0, 0))) goto done;
    unbind_back_buffer(context, back);
    previous = swapchain->presented_texture;
    swapchain->presented_texture = frame;
    frame = NULL;
    if (previous) ID3D11Texture2D_Release(previous);
    InterlockedIncrement(&swapchain->present_count);
done:
    if (frame) ID3D11Texture2D_Release(frame);
    if (back) ID3D11Texture2D_Release(back);
    if (context) ID3D11DeviceContext_Release(context);
    if (device) ID3D11Device_Release(device);
    wined3d_mutex_unlock();
    return hr;
}
