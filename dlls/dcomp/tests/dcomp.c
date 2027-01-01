/*
 * Public DirectComposition contract tests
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

#define COBJMACROS
#include <math.h>
#include "initguid.h"
#include "d3d11.h"
#include "dcomp.h"
#include "winternl.h"
#include "wine/test.h"

static HRESULT (WINAPI *pDCompositionCreateDevice)(IDXGIDevice *, REFIID, void **);
static HRESULT (WINAPI *pDCompositionCreateDevice2)(IUnknown *, REFIID, void **);

#ifdef __x86_64__
static const GUID IID_IDCompositionDeviceInternal2 =
        {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};

struct dcomp_device_internal2_vtbl
{
    IUnknownVtbl base;
    HRESULT (WINAPI *HintSize)(IUnknown *iface, UINT width, UINT height);
};
#endif

#define check_identity(object, iid) check_identity_(__LINE__, (IUnknown *)(object), iid, TRUE)
#define observe_identity(object, iid) check_identity_(__LINE__, (IUnknown *)(object), iid, FALSE)
static void check_identity_(unsigned int line, IUnknown *object, REFIID iid, BOOL required)
{
    IUnknown *identity = NULL, *iface = NULL, *other = NULL;
    HRESULT hr;

    hr = IUnknown_QueryInterface(object, &IID_IUnknown, (void **)&identity);
    ok_(__FILE__, line)(hr == S_OK && identity, "IUnknown returned %#lx, %p.\n", hr, identity);
    hr = IUnknown_QueryInterface(object, iid, (void **)&iface);
    /* A factory-provided interface is reflexively queryable. Availability of
     * an abstract base IID is recorded for native comparison, not inferred
     * solely from the C++ inheritance declaration. */
    if (!required)
    {
        trace("Abstract interface %s returned %#lx.\n", wine_dbgstr_guid(iid), hr);
        if (hr == E_NOINTERFACE)
        {
            ok_(__FILE__, line)(!iface, "Failed query returned %p.\n", iface);
            if (identity) IUnknown_Release(identity);
            return;
        }
    }
    ok_(__FILE__, line)(hr == S_OK && iface, "%s returned %#lx, %p.\n", wine_dbgstr_guid(iid), hr, iface);
    if (iface)
    {
        hr = IUnknown_QueryInterface(iface, &IID_IUnknown, (void **)&other);
        ok_(__FILE__, line)(hr == S_OK && other == identity, "Got identity %p, expected %p, hr %#lx.\n",
                other, identity, hr);
        if (other) IUnknown_Release(other);
        IUnknown_Release(iface);
    }
    if (identity) IUnknown_Release(identity);
}

static void check_transform_identity(void *object, REFIID iid)
{
    trace("Factory interface %s.\n", wine_dbgstr_guid(iid));
    check_identity(object, iid);
    observe_identity(object, &IID_IDCompositionTransform);
    observe_identity(object, &IID_IDCompositionTransform3D);
    observe_identity(object, &IID_IDCompositionEffect);
}

static IDCompositionVisual *create_visual(IDCompositionDevice *device)
{
    IDCompositionVisual *visual = NULL;
    HRESULT hr;

    hr = IDCompositionDevice_CreateVisual(device, &visual);
    ok(hr == S_OK && visual, "CreateVisual returned %#lx, %p.\n", hr, visual);
    return SUCCEEDED(hr) ? visual : NULL;
}

static void commit(IDCompositionDevice *device)
{
    HRESULT hr;

    hr = IDCompositionDevice_Commit(device);
    ok(hr == S_OK, "Commit returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = IDCompositionDevice_WaitForCommitCompletion(device);
    ok(hr == S_OK, "WaitForCommitCompletion returned %#lx.\n", hr);
}

static void test_visuals(IDCompositionDevice *device, IDCompositionDevice *other)
{
    IDCompositionVisual *parent, *second, *child, *sibling;
    D2D_MATRIX_3X2_F matrix = {.m11 = 1.0f, .m22 = 1.0f};
    D2D_RECT_F rect = {0, 0, 64, 64};
    HRESULT hr;

    parent = create_visual(device);
    second = create_visual(device);
    child = create_visual(other);
    sibling = create_visual(device);
    if (!parent || !second || !child || !sibling) goto done;
    check_identity(parent, &IID_IDCompositionVisual);

    hr = IDCompositionVisual_AddVisual(parent, child, FALSE, NULL);
    ok(hr == S_OK, "Adding a different creator's child returned %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(second, child, FALSE, NULL);
    ok(FAILED(hr), "Adding a child with another parent returned %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveVisual(parent, sibling);
    ok(FAILED(hr), "Removing a nonchild returned %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(second, sibling, TRUE, child);
    ok(FAILED(hr), "Using a reference outside the parent returned %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(parent, sibling, TRUE, child);
    ok(hr == S_OK, "Adding a child relative to its sibling returned %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveAllVisuals(parent);
    ok(hr == S_OK, "RemoveAllVisuals returned %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(second, child, FALSE, NULL);
    ok(hr == S_OK, "Reparenting the removed child returned %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveVisual(second, child);
    ok(hr == S_OK, "RemoveVisual returned %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveVisual(second, child);
    ok(FAILED(hr), "Removing an already removed child returned %#lx.\n", hr);

    hr = IDCompositionVisual_SetOffsetX(parent, 12.5f);
    ok(hr == S_OK, "SetOffsetX returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetOffsetY(parent, -4.0f);
    ok(hr == S_OK, "SetOffsetY returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetOffsetX(parent, NAN);
    ok(FAILED(hr), "NaN offset returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetOffsetY(parent, INFINITY);
    ok(FAILED(hr), "Infinite offset returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetTransform(parent, &matrix);
    ok(hr == S_OK, "SetTransform returned %#lx.\n", hr);
    matrix.m11 = NAN;
    hr = IDCompositionVisual_SetTransform(parent, &matrix);
    ok(FAILED(hr), "NaN matrix returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetClip(parent, &rect);
    ok(hr == S_OK, "SetClip returned %#lx.\n", hr);
    rect.right = -INFINITY;
    hr = IDCompositionVisual_SetClip(parent, &rect);
    ok(FAILED(hr), "Infinite clip returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetTransformObject(parent, NULL);
    ok(hr == S_OK, "Resetting the transform returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetClipObject(parent, NULL);
    ok(hr == S_OK, "Resetting the clip returned %#lx.\n", hr);
    commit(device);
    commit(other);

done:
    if (parent) IDCompositionVisual_Release(parent);
    if (second) IDCompositionVisual_Release(second);
    if (child) IDCompositionVisual_Release(child);
    if (sibling) IDCompositionVisual_Release(sibling);
}

static void test_effect_group(IDCompositionDevice *device, IDCompositionDevice *other)
{
    IDCompositionMatrixTransform3D *matrix = NULL, *foreign = NULL;
    IDCompositionEffectGroup *group = NULL;
    IDCompositionVisual *visual;
    D3DMATRIX value = {0};
    HRESULT hr;

    if (!(visual = create_visual(device))) return;
    hr = IDCompositionDevice_CreateEffectGroup(device, &group);
    ok(hr == S_OK && group, "CreateEffectGroup returned %#lx.\n", hr);
    if (!group) goto done;
    check_identity(group, &IID_IDCompositionEffectGroup);
    check_identity(group, &IID_IDCompositionEffect);
    hr = IDCompositionEffectGroup_SetOpacity(group, 0.5f);
    ok(hr == S_OK, "Setting opacity returned %#lx.\n", hr);
    hr = IDCompositionEffectGroup_SetOpacity(group, NAN);
    ok(hr == E_INVALIDARG, "Setting NaN opacity returned %#lx.\n", hr);
    hr = IDCompositionDevice_CreateMatrixTransform3D(device, &matrix);
    ok(hr == S_OK && matrix, "CreateMatrixTransform3D returned %#lx.\n", hr);
    hr = IDCompositionDevice_CreateMatrixTransform3D(other, &foreign);
    ok(hr == S_OK && foreign, "Creating foreign matrix returned %#lx.\n", hr);
    if (!matrix || !foreign) goto done;
    check_identity(matrix, &IID_IDCompositionMatrixTransform3D);
    check_identity(matrix, &IID_IDCompositionTransform3D);
    check_identity(matrix, &IID_IDCompositionEffect);
    value.m[0][0] = value.m[1][1] = value.m[2][2] = value.m[3][3] = 1.0f;
    hr = IDCompositionMatrixTransform3D_SetMatrix(matrix, &value);
    ok(hr == S_OK, "Setting identity returned %#lx.\n", hr);
    hr = IDCompositionMatrixTransform3D_SetMatrixElement(matrix, 3, 0, 5.0f);
    ok(hr == S_OK, "Setting translation returned %#lx.\n", hr);
    hr = IDCompositionMatrixTransform3D_SetMatrixElement(matrix, 4, 0, 1.0f);
    ok(hr == E_INVALIDARG, "Invalid matrix row returned %#lx.\n", hr);
    hr = IDCompositionEffectGroup_SetTransform3D(group, (IDCompositionTransform3D *)matrix);
    ok(hr == S_OK, "Binding matrix returned %#lx.\n", hr);
    IDCompositionMatrixTransform3D_Release(matrix);
    matrix = NULL;
    hr = IDCompositionEffectGroup_SetTransform3D(group, (IDCompositionTransform3D *)foreign);
    ok(hr == E_INVALIDARG, "Binding foreign matrix returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetEffect(visual, (IDCompositionEffect *)group);
    ok(hr == S_OK, "Setting effect returned %#lx.\n", hr);
    IDCompositionEffectGroup_Release(group);
    group = NULL;
    commit(device);
    hr = IDCompositionVisual_SetEffect(visual, NULL);
    ok(hr == S_OK, "Clearing effect returned %#lx.\n", hr);
    commit(device);

done:
    if (foreign) IDCompositionMatrixTransform3D_Release(foreign);
    if (matrix) IDCompositionMatrixTransform3D_Release(matrix);
    if (group) IDCompositionEffectGroup_Release(group);
    IDCompositionVisual_Release(visual);
}

static void test_objects(IDCompositionDevice *device, IDCompositionDevice *other)
{
    IDCompositionTranslateTransform *translate = NULL;
    IDCompositionScaleTransform *scale = NULL;
    IDCompositionRotateTransform *rotate = NULL;
    IDCompositionSkewTransform *skew = NULL;
    IDCompositionMatrixTransform *matrix = NULL, *foreign_matrix = NULL;
    IDCompositionRectangleClip *clip = NULL, *foreign_clip = NULL;
    IDCompositionTransform *group = NULL, *members[2];
    IDCompositionVisual *first, *second;
    D2D_MATRIX_3X2_F values = {.m11 = 0.75f, .m12 = 0.25f, .m21 = -0.125f, .m22 = 1.0f, .dx = 8, .dy = 16};
    D2D_RECT_F rect = {0, 0, 32, 64};
    HRESULT hr;

    first = create_visual(device);
    second = create_visual(device);
    if (!first || !second) goto done;

    hr = IDCompositionDevice_CreateTranslateTransform(device, &translate);
    ok(hr == S_OK && translate, "CreateTranslateTransform returned %#lx, %p.\n", hr, translate);
    if (translate)
    {
        check_transform_identity(translate, &IID_IDCompositionTranslateTransform);
        hr = IDCompositionTranslateTransform_SetOffsetX(translate, 12.0f);
        ok(hr == S_OK, "Translation returned %#lx.\n", hr);
        hr = IDCompositionTranslateTransform_SetOffsetY(translate, -8.0f);
        ok(hr == S_OK, "Translation returned %#lx.\n", hr);
        hr = IDCompositionTranslateTransform_SetOffsetX(translate, NAN);
        ok(FAILED(hr), "NaN translation returned %#lx.\n", hr);
    }
    hr = IDCompositionDevice_CreateScaleTransform(device, NULL);
    ok(hr == E_INVALIDARG, "Null scale transform output returned %#lx.\n", hr);
    hr = IDCompositionDevice_CreateScaleTransform(device, &scale);
    ok(hr == S_OK && scale, "CreateScaleTransform returned %#lx, %p.\n", hr, scale);
    if (scale)
    {
        check_transform_identity(scale, &IID_IDCompositionScaleTransform);
        hr = IDCompositionScaleTransform_SetScaleXAnimation(scale, NULL);
        ok(hr == E_INVALIDARG, "Null ScaleX animation returned %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetScaleYAnimation(scale, NULL);
        ok(hr == E_INVALIDARG, "Null ScaleY animation returned %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetCenterXAnimation(scale, NULL);
        ok(hr == E_INVALIDARG, "Null CenterX animation returned %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetCenterYAnimation(scale, NULL);
        ok(hr == E_INVALIDARG, "Null CenterY animation returned %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetScaleX(scale, 0.5f);
        ok(hr == S_OK, "Scaling returned %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetScaleY(scale, -1.0f);
        ok(hr == S_OK, "Scaling returned %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetCenterX(scale, 32.0f);
        ok(hr == S_OK, "Scale center returned %#lx.\n", hr);
        hr = IDCompositionScaleTransform_SetScaleX(scale, INFINITY);
        ok(FAILED(hr), "Infinite scale returned %#lx.\n", hr);
    }
    hr = IDCompositionDevice_CreateRotateTransform(device, &rotate);
    ok(hr == S_OK && rotate, "CreateRotateTransform returned %#lx, %p.\n", hr, rotate);
    if (rotate)
    {
        check_transform_identity(rotate, &IID_IDCompositionRotateTransform);
        hr = IDCompositionRotateTransform_SetAngle(rotate, 450.0f);
        ok(hr == S_OK, "Wrapped rotation returned %#lx.\n", hr);
        hr = IDCompositionRotateTransform_SetCenterY(rotate, 12.0f);
        ok(hr == S_OK, "Rotation center returned %#lx.\n", hr);
        hr = IDCompositionRotateTransform_SetAngle(rotate, INFINITY);
        ok(FAILED(hr), "Infinite rotation returned %#lx.\n", hr);
    }
    hr = IDCompositionDevice_CreateSkewTransform(device, &skew);
    ok(hr == S_OK && skew, "CreateSkewTransform returned %#lx, %p.\n", hr, skew);
    if (skew)
    {
        check_transform_identity(skew, &IID_IDCompositionSkewTransform);
        hr = IDCompositionSkewTransform_SetAngleX(skew, 380.0f);
        ok(hr == S_OK, "Wrapped skew returned %#lx.\n", hr);
        hr = IDCompositionSkewTransform_SetCenterY(skew, 32.0f);
        ok(hr == S_OK, "Skew center returned %#lx.\n", hr);
        hr = IDCompositionSkewTransform_SetAngleX(skew, NAN);
        ok(FAILED(hr), "NaN skew returned %#lx.\n", hr);
    }
    hr = IDCompositionDevice_CreateMatrixTransform(device, &matrix);
    ok(hr == S_OK && matrix, "CreateMatrixTransform returned %#lx, %p.\n", hr, matrix);
    if (matrix)
    {
        check_transform_identity(matrix, &IID_IDCompositionMatrixTransform);
        hr = IDCompositionMatrixTransform_SetMatrix(matrix, &values);
        ok(hr == S_OK, "SetMatrix returned %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 2, 1, 24.0f);
        ok(hr == S_OK, "Setting row2,column1 returned %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 3, 0, 1.0f);
        ok(FAILED(hr), "Invalid row returned %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 0, 2, 1.0f);
        ok(FAILED(hr), "Invalid column returned %#lx.\n", hr);
        hr = IDCompositionMatrixTransform_SetMatrixElement(matrix, 0, 0, NAN);
        ok(FAILED(hr), "NaN matrix element returned %#lx.\n", hr);
    }
    hr = IDCompositionDevice_CreateRectangleClip(device, &clip);
    ok(hr == S_OK && clip, "CreateRectangleClip returned %#lx, %p.\n", hr, clip);
    if (clip)
    {
        check_identity(clip, &IID_IDCompositionRectangleClip);
        observe_identity(clip, &IID_IDCompositionClip);
        hr = IDCompositionRectangleClip_SetLeft(clip, -8.0f);
        ok(hr == S_OK, "Clip left returned %#lx.\n", hr);
        hr = IDCompositionRectangleClip_SetRight(clip, 32.0f);
        ok(hr == S_OK, "Clip right returned %#lx.\n", hr);
        hr = IDCompositionRectangleClip_SetTopLeftRadiusX(clip, 0.0f);
        ok(hr == S_OK, "Zero clip radius returned %#lx.\n", hr);
        hr = IDCompositionRectangleClip_SetLeft(clip, -INFINITY);
        ok(FAILED(hr), "Infinite clip left returned %#lx.\n", hr);
        hr = IDCompositionVisual_SetClipObject(first, (IDCompositionClip *)clip);
        ok(hr == S_OK, "Binding a clip returned %#lx.\n", hr);
        hr = IDCompositionVisual_SetClipObject(second, (IDCompositionClip *)clip);
        ok(hr == S_OK, "Sharing a clip returned %#lx.\n", hr);
    }
    hr = IDCompositionDevice_CreateMatrixTransform(other, &foreign_matrix);
    ok(hr == S_OK && foreign_matrix, "Foreign matrix factory returned %#lx, %p.\n", hr, foreign_matrix);
    if (foreign_matrix)
    {
        hr = IDCompositionVisual_SetTransformObject(first, (IDCompositionTransform *)foreign_matrix);
        ok(FAILED(hr), "Binding a foreign creator's transform returned %#lx.\n", hr);
    }
    hr = IDCompositionDevice_CreateRectangleClip(other, &foreign_clip);
    ok(hr == S_OK && foreign_clip, "Foreign clip factory returned %#lx, %p.\n", hr, foreign_clip);
    if (foreign_clip)
    {
        hr = IDCompositionVisual_SetClipObject(first, (IDCompositionClip *)foreign_clip);
        ok(FAILED(hr), "Binding a foreign creator's clip returned %#lx.\n", hr);
    }
    if (translate && matrix)
    {
        members[0] = (IDCompositionTransform *)translate;
        members[1] = (IDCompositionTransform *)matrix;
        hr = IDCompositionDevice_CreateTransformGroup(device, members, ARRAY_SIZE(members), &group);
        ok(hr == S_OK && group, "CreateTransformGroup returned %#lx, %p.\n", hr, group);
        if (group)
        {
            check_transform_identity(group, &IID_IDCompositionTransform);
            members[0] = members[1] = NULL;
            hr = IDCompositionVisual_SetTransformObject(first, group);
            ok(hr == S_OK, "Binding a group returned %#lx.\n", hr);
            hr = IDCompositionVisual_SetTransformObject(second, group);
            ok(hr == S_OK, "Sharing a group returned %#lx.\n", hr);
            IDCompositionTransform_Release(group);
            group = NULL;
            hr = IDCompositionTranslateTransform_SetOffsetX(translate, 32.0f);
            ok(hr == S_OK, "Changing a retained group member returned %#lx.\n", hr);
        }
    }
    commit(device);
    hr = IDCompositionVisual_SetTransform(first, &values);
    ok(hr == S_OK, "Replacing an object with a matrix returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetClip(first, &rect);
    ok(hr == S_OK, "Replacing an object with a rectangle returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetTransformObject(first, NULL);
    ok(hr == S_OK, "Resetting an inline matrix returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetClipObject(first, NULL);
    ok(hr == S_OK, "Resetting an inline clip returned %#lx.\n", hr);
    commit(device);

done:
    if (first) IDCompositionVisual_Release(first);
    if (second) IDCompositionVisual_Release(second);
    if (group) IDCompositionTransform_Release(group);
    if (translate) IDCompositionTranslateTransform_Release(translate);
    if (scale) IDCompositionScaleTransform_Release(scale);
    if (rotate) IDCompositionRotateTransform_Release(rotate);
    if (skew) IDCompositionSkewTransform_Release(skew);
    if (matrix) IDCompositionMatrixTransform_Release(matrix);
    if (foreign_matrix) IDCompositionMatrixTransform_Release(foreign_matrix);
    if (clip) IDCompositionRectangleClip_Release(clip);
    if (foreign_clip) IDCompositionRectangleClip_Release(foreign_clip);
}

static IDXGISurface *begin_surface_draw(IDCompositionSurface *surface, ID3D11Device *device,
        IDXGIDevice *dxgi_device, const RECT *rect, DWORD color)
{
    unsigned int width = rect ? rect->right - rect->left : 16, height = rect ? rect->bottom - rect->top : 16;
    ID3D11Texture2D *texture = NULL;
    ID3D11DeviceContext *context;
    IUnknown *owner = NULL, *identity = NULL;
    D3D11_TEXTURE2D_DESC desc;
    IDXGISurface *update = NULL;
    DWORD pixels[16 * 16];
    unsigned int i;
    D3D11_BOX box;
    POINT offset;
    BOOL fits, matches;
    HRESULT hr;

    hr = IDCompositionSurface_BeginDraw(surface, rect, &IID_IDXGISurface, (void **)&update, &offset);
    ok(hr == S_OK && update, "BeginDraw returned %#lx, %p.\n", hr, update);
    if (FAILED(hr) || !update) return NULL;
    hr = IDXGISurface_GetDevice(update, &IID_IUnknown, (void **)&owner);
    ok(hr == S_OK && owner, "Update device returned %#lx, %p.\n", hr, owner);
    hr = IDXGIDevice_QueryInterface(dxgi_device, &IID_IUnknown, (void **)&identity);
    matches = hr == S_OK && owner && owner == identity;
    ok(matches, "Update device identity %p, expected %p, hr %#lx.\n", owner, identity, hr);
    if (owner) IUnknown_Release(owner);
    if (identity) IUnknown_Release(identity);
    if (!matches) goto failed;
    hr = IDXGISurface_QueryInterface(update, &IID_ID3D11Texture2D, (void **)&texture);
    ok(hr == S_OK && texture, "Update texture returned %#lx, %p.\n", hr, texture);
    if (!texture) goto failed;
    ID3D11Texture2D_GetDesc(texture, &desc);
    /* Native implementations may use an atlas. Neither the returned offset
     * nor the backing texture's size must equal the requested rectangle. */
    fits = offset.x >= 0 && offset.y >= 0 && (UINT)offset.x <= desc.Width && (UINT)offset.y <= desc.Height
            && width <= desc.Width - offset.x && height <= desc.Height - offset.y;
    ok(fits, "Update %ux%u at %s does not fit texture %ux%u.\n",
            width, height, wine_dbgstr_point(&offset), desc.Width, desc.Height);
    if (!fits) goto failed;
    ID3D11Device_GetImmediateContext(device, &context);
    box = (D3D11_BOX){offset.x, offset.y, 0, offset.x + width, offset.y + height, 1};
    /* Initialize every pixel, including when only API state is being tested. */
    for (i = 0; i < ARRAY_SIZE(pixels); ++i) pixels[i] = color;
    ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)texture, 0, &box, pixels, 16 * sizeof(*pixels), 0);
    ID3D11DeviceContext_Release(context);
    if (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM)
    {
        RECT dirty = {offset.x, offset.y, offset.x + 1, offset.y + 1};
        IDXGISurface1 *surface1;
        HDC dc = NULL;

        hr = IDXGISurface_QueryInterface(update, &IID_IDXGISurface1, (void **)&surface1);
        ok(hr == S_OK, "Querying IDXGISurface1 returned %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IDXGISurface1_GetDC(surface1, FALSE, &dc);
            ok(hr == S_OK && dc, "GetDC returned %#lx, %p.\n", hr, dc);
            if (SUCCEEDED(hr))
            {
                hr = IDXGISurface1_ReleaseDC(surface1, &dirty);
                ok(hr == S_OK, "ReleaseDC returned %#lx.\n", hr);
            }
            IDXGISurface1_Release(surface1);
        }
    }
    ID3D11Texture2D_Release(texture);
    return update;

failed:
    if (texture) ID3D11Texture2D_Release(texture);
    IDXGISurface_Release(update);
    IDCompositionSurface_EndDraw(surface);
    return NULL;
}

static COLORREF get_screen_color(POINT point)
{
    HDC dc = GetDC(NULL);
    COLORREF color = GetPixel(dc, point.x, point.y);

    ReleaseDC(NULL, dc);
    return color;
}

static COLORREF wait_for_color(POINT point, COLORREF expected)
{
    DWORD start = GetTickCount();
    COLORREF color;
    MSG msg;

    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        if ((color = get_screen_color(point)) == expected) break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
    } while (GetTickCount() - start < 1000);
    return color;
}

static void check_target_color(HWND window, POINT point, COLORREF expected)
{
    DWORD start = GetTickCount();
    COLORREF color;
    MSG msg;

    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
    } while (GetTickCount() - start < 200);
    color = get_screen_color(point);
    if (WindowFromPoint(point) != window) skip("Test window is obscured.\n");
    else ok(color == expected, "Expected committed color %#lx, got %#lx.\n", expected, color);
}

static void check_target_repaint(HWND window)
{
    POINT point = {8, 8};
    COLORREF color;

    ClientToScreen(window, &point);
    color = wait_for_color(point, RGB(0, 255, 0));
    if (color != RGB(0, 255, 0) || WindowFromPoint(point) != window)
    {
        skip("Cannot observe the committed surface, color %#lx.\n", color);
        return;
    }

    /* A background erase should not require a new composition commit. */
    ok(RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW),
            "RedrawWindow failed, error %lu.\n", GetLastError());
    GdiFlush();
    check_target_color(window, point, RGB(0, 255, 0));
}

static void test_target_release(IDCompositionDevice *device, ID3D11Device *d3d_device,
        IDXGIDevice *dxgi_device)
{
    IDCompositionVisual *visuals[2] = {0};
    IDCompositionTarget *targets[2] = {0};
    IDCompositionSurface *surface = NULL;
    IDXGISurface *update;
    HWND windows[2] = {0};
    unsigned int i;
    HRESULT hr;

    hr = IDCompositionDevice_CreateSurface(device, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "CreateSurface returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    if (!(update = begin_surface_draw(surface, d3d_device, dxgi_device, NULL, 0xff00ff00))) goto done;
    IDXGISurface_Release(update);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "EndDraw returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    for (i = 0; i < ARRAY_SIZE(targets); ++i)
    {
        windows[i] = CreateWindowA("static", "", WS_POPUP | WS_VISIBLE | SS_NOTIFY, 32 * i, 0, 16, 16,
                NULL, NULL, NULL, NULL);
        ok(!!windows[i], "Failed to create window, error %lu.\n", GetLastError());
        if (!windows[i] || !(visuals[i] = create_visual(device))) goto done;
        UpdateWindow(windows[i]);
        hr = IDCompositionVisual_SetContent(visuals[i], (IUnknown *)surface);
        ok(hr == S_OK, "SetContent returned %#lx.\n", hr);
        hr = IDCompositionDevice_CreateTargetForHwnd(device, windows[i], FALSE, &targets[i]);
        ok(hr == S_OK, "CreateTargetForHwnd returned %#lx.\n", hr);
        if (FAILED(hr)) goto done;
        hr = IDCompositionTarget_SetRoot(targets[i], visuals[i]);
        ok(hr == S_OK, "SetRoot returned %#lx.\n", hr);
    }
    commit(device);
    check_target_repaint(windows[1]);

    /* Removing one target must leave the other usable. Release the last
     * target before waiting for its outstanding commit. */
    IDCompositionTarget_Release(targets[0]);
    targets[0] = NULL;
    hr = IDCompositionVisual_SetOffsetX(visuals[1], 1.0f);
    ok(hr == S_OK, "SetOffsetX returned %#lx.\n", hr);
    hr = IDCompositionDevice_Commit(device);
    ok(hr == S_OK, "Commit returned %#lx.\n", hr);
    IDCompositionTarget_Release(targets[1]);
    targets[1] = NULL;
    hr = IDCompositionDevice_WaitForCommitCompletion(device);
    ok(hr == S_OK, "WaitForCommitCompletion returned %#lx.\n", hr);

    hr = IDCompositionDevice_CreateTargetForHwnd(device, windows[0], FALSE, &targets[0]);
    ok(hr == S_OK, "Recreating the target returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IDCompositionTarget_SetRoot(targets[0], visuals[0]);
    ok(hr == S_OK, "Rebinding the root returned %#lx.\n", hr);
    commit(device);

done:
    for (i = 0; i < ARRAY_SIZE(targets); ++i)
    {
        if (targets[i]) IDCompositionTarget_Release(targets[i]);
        if (visuals[i]) IDCompositionVisual_Release(visuals[i]);
        if (windows[i]) DestroyWindow(windows[i]);
    }
    IDCompositionSurface_Release(surface);
}

#ifdef __x86_64__
struct surface_partner_vtbl
{
    IDCompositionSurfaceVtbl base;
    void *unimplemented[2];
    HRESULT (WINAPI *HasValidPixels)(IDCompositionSurface *, BOOL *);
    HRESULT (WINAPI *Resize)(IDCompositionSurface *, UINT, UINT);
};

/* The last committed image is green and 8x8. Returning to that client
 * size after a new commit must not bring back the earlier image. */
static void check_target_resize(IDCompositionDevice *device, ID3D11Device *d3d_device,
        IDXGIDevice *dxgi_device, IDCompositionSurface *surface)
{
    const struct surface_partner_vtbl *vtbl = (const struct surface_partner_vtbl *)surface->lpVtbl;
    IDCompositionTarget *target = NULL;
    IDCompositionVisual *visual;
    IDXGISurface *update;
    POINT point = {4, 4};
    COLORREF color;
    HWND window;
    HRESULT hr;

    window = CreateWindowExA(WS_EX_NOREDIRECTIONBITMAP, "static", "", WS_POPUP | WS_VISIBLE | SS_NOTIFY,
            32, 32, 8, 8, NULL, NULL, NULL, NULL);
    ok(!!window, "Failed to create window, error %lu.\n", GetLastError());
    if (!window) return;
    if (!(visual = create_visual(device))) goto done;
    hr = IDCompositionDevice_CreateTargetForHwnd(device, window, TRUE, &target);
    ok(hr == S_OK, "CreateTargetForHwnd returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)surface);
    ok(hr == S_OK, "SetContent returned %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(target, visual);
    ok(hr == S_OK, "SetRoot returned %#lx.\n", hr);
    commit(device);
    ClientToScreen(window, &point);
    color = wait_for_color(point, RGB(0, 255, 0));
    if (color != RGB(0, 255, 0) || WindowFromPoint(point) != window)
    {
        skip("Cannot observe the original surface, color %#lx.\n", color);
        goto done;
    }

    ok(SetWindowPos(window, NULL, 0, 0, 16, 16, SWP_NOMOVE | SWP_NOZORDER), "Failed to enlarge window.\n");
    commit(device);
    hr = vtbl->Resize(surface, 16, 16);
    ok(hr == S_OK, "Resize returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    if (!(update = begin_surface_draw(surface, d3d_device, dxgi_device, NULL, 0xffff0000))) goto done;
    IDXGISurface_Release(update);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "EndDraw returned %#lx.\n", hr);
    commit(device);
    color = wait_for_color(point, RGB(255, 0, 0));
    if (WindowFromPoint(point) != window)
    {
        skip("Test window is obscured.\n");
        goto done;
    }
    ok(color == RGB(255, 0, 0), "Expected red after resize, got %#lx.\n", color);

    /* Shrink only the window. The surface and visual are unchanged. */
    ok(SetWindowPos(window, NULL, 0, 0, 8, 8, SWP_NOMOVE | SWP_NOZORDER), "Failed to shrink window.\n");
    check_target_color(window, point, RGB(255, 0, 0));

done:
    if (target) IDCompositionTarget_Release(target);
    if (visual) IDCompositionVisual_Release(visual);
    DestroyWindow(window);
}

static void test_surface_resize(IDCompositionDevice *device, ID3D11Device *d3d_device, IDXGIDevice *dxgi_device)
{
    static const GUID iid_surface_partner =
            {0x5680c979, 0x14c8, 0x48b5, {0x8b, 0x92, 0x32, 0x47, 0x37, 0x9f, 0xd9, 0x07}};
    static const RECT sizes[] = {{0, 0, 16, 16}, {0, 0, 16, 16}, {0, 0, 8, 8}};
    const struct surface_partner_vtbl *vtbl;
    IDCompositionSurface *surface, *partner = NULL;
    RECT partial = {0, 0, 4, 4};
    IDXGISurface *update;
    unsigned int i;
    POINT offset;
    BOOL valid;
    HRESULT hr;

    hr = IDCompositionDevice_CreateSurface(device, 8, 8, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "CreateSurface returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = IDCompositionSurface_QueryInterface(surface, &iid_surface_partner, (void **)&partner);
    if (hr == E_NOINTERFACE)
    {
        win_skip("Surface partner not supported.\n");
        IDCompositionSurface_Release(surface);
        return;
    }
    ok(hr == S_OK && partner == surface, "QueryInterface returned %#lx, %p, expected %p.\n", hr, partner, surface);
    IDCompositionSurface_Release(surface);
    if (!partner) return;

    vtbl = (const struct surface_partner_vtbl *)partner->lpVtbl;
    hr = vtbl->Resize(partner, 0, 8);
    ok(hr == E_INVALIDARG, "Resize returned %#lx.\n", hr);
    hr = vtbl->Resize(partner, 8, 0);
    ok(hr == E_INVALIDARG, "Resize returned %#lx.\n", hr);
    for (i = 0; i < ARRAY_SIZE(sizes); ++i)
    {
        winetest_push_context("Resize %u", i);
        hr = vtbl->Resize(partner, sizes[i].right, sizes[i].bottom);
        ok(hr == S_OK, "Resize returned %#lx.\n", hr);
        valid = TRUE;
        hr = vtbl->HasValidPixels(partner, &valid);
        ok(hr == S_OK && !valid, "HasValidPixels returned %#lx, %d.\n", hr, valid);

        /* Leave the first update queued across the same-size resize.
         * Commit the final reset before redrawing the smaller surface. */
        if (i == 2) commit(device);
        update = NULL;
        hr = IDCompositionSurface_BeginDraw(partner, &partial, &IID_IDXGISurface, (void **)&update, &offset);
        ok(hr == E_INVALIDARG && !update, "Partial draw returned %#lx, %p.\n", hr, update);
        if (SUCCEEDED(hr)) IDCompositionSurface_EndDraw(partner);
        if (update) IDXGISurface_Release(update);
        if ((update = begin_surface_draw(partner, d3d_device, dxgi_device, &sizes[i], 0xff00ff00)))
        {
            hr = vtbl->Resize(partner, 8, 8);
            ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, "Resize during draw returned %#lx.\n", hr);
            IDXGISurface_Release(update);
            hr = IDCompositionSurface_EndDraw(partner);
            ok(hr == S_OK, "EndDraw returned %#lx.\n", hr);
        }
        if (i) commit(device);
        if (i == 2)
        {
            update = NULL;
            hr = IDCompositionSurface_BeginDraw(partner, &sizes[1], &IID_IDXGISurface, (void **)&update, &offset);
            ok(hr == E_INVALIDARG && !update, "Draw outside new bounds returned %#lx, %p.\n", hr, update);
            if (SUCCEEDED(hr)) IDCompositionSurface_EndDraw(partner);
            if (update) IDXGISurface_Release(update);
        }
        winetest_pop_context();
    }
    check_target_resize(device, d3d_device, dxgi_device, partner);
    IDCompositionSurface_Release(partner);
}
#endif

static void check_repeated_draw(IDCompositionSurface *surface, BOOL supported)
{
    IDXGISurface *first = NULL, *second = NULL;
    POINT offset, repeated;
    HRESULT hr;

    hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_IDXGISurface, (void **)&first, &offset);
    ok(hr == S_OK && first, "BeginDraw returned %#lx, %p.\n", hr, first);
    if (FAILED(hr)) return;
    hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_IDXGISurface, (void **)&second, &repeated);
    if (supported)
    {
        ok(hr == S_OK && second, "Repeated BeginDraw returned %#lx, %p.\n", hr, second);
        if (SUCCEEDED(hr))
            ok(offset.x == repeated.x && offset.y == repeated.y, "Got offsets %s and %s.\n",
                    wine_dbgstr_point(&offset), wine_dbgstr_point(&repeated));
    }
    else
        ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED && !second,
                "Repeated BeginDraw returned %#lx, %p.\n", hr, second);
    if (second) IDXGISurface_Release(second);
    if (first) IDXGISurface_Release(first);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "EndDraw returned %#lx.\n", hr);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED, "Repeated EndDraw returned %#lx.\n", hr);
}

static void test_surfaces(IDCompositionDevice *device, IDCompositionDevice *other,
        ID3D11Device *d3d_device, IDXGIDevice *dxgi_device)
{
    IDCompositionSurface *surface = NULL, *second = NULL, *foreign = NULL, *floating = NULL;
    IDCompositionVisual *visual = NULL;
    IDXGISurface *update = NULL, *unexpected = NULL;
    DXGI_SURFACE_DESC desc;
    RECT partial = {4, 4, 12, 12};
    POINT offset;
    HRESULT hr;

    hr = IDCompositionDevice_CreateSurface(device, 16, 16, DXGI_FORMAT_R16G16B16A16_FLOAT,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &floating);
    todo_wine ok(hr == S_OK && floating, "Float16 surface returned %#lx, %p.\n", hr, floating);
    if (floating) IDCompositionSurface_Release(floating);
    hr = IDCompositionDevice_CreateSurface(device, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK && surface, "BGRA surface returned %#lx, %p.\n", hr, surface);
    if (!surface) return;
    check_identity(surface, &IID_IDCompositionSurface);
    hr = IDCompositionDevice_CreateSurface(device, 16, 16, DXGI_FORMAT_R8G8B8A8_UNORM,
            DXGI_ALPHA_MODE_IGNORE, &second);
    ok(hr == S_OK && second, "RGBA surface returned %#lx, %p.\n", hr, second);
    hr = IDCompositionDevice_CreateSurface(other, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_UNSPECIFIED, &foreign);
    ok(hr == S_OK && foreign, "Other creator's surface returned %#lx, %p.\n", hr, foreign);
    visual = create_visual(device);
    if (!second || !foreign || !visual) goto done;
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)surface);
    ok(hr == S_OK, "Binding a surface returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)foreign);
    ok(FAILED(hr), "Binding another creator's surface returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetContent(visual, NULL);
    ok(hr == S_OK, "Clearing surface content returned %#lx.\n", hr);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED, "Idle EndDraw returned %#lx.\n", hr);
    hr = IDCompositionSurface_BeginDraw(surface, &partial, &IID_IDXGISurface, (void **)&unexpected, &offset);
    ok(FAILED(hr), "Partial initial draw returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        if (unexpected) IDXGISurface_Release(unexpected);
        unexpected = NULL;
        IDCompositionSurface_EndDraw(surface);
    }
    if (!(update = begin_surface_draw(surface, d3d_device, dxgi_device, NULL, 0))) goto done;
    IDXGISurface_Release(update);
    update = NULL;
    hr = IDCompositionSurface_BeginDraw(second, NULL, &IID_IDXGISurface, (void **)&unexpected, &offset);
    ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, "Second active surface returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        if (unexpected) IDXGISurface_Release(unexpected);
        unexpected = NULL;
        IDCompositionSurface_EndDraw(second);
    }
    hr = IDCompositionSurface_ResumeDraw(surface);
    ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, "Active ResumeDraw returned %#lx.\n", hr);
    hr = IDCompositionSurface_SuspendDraw(surface);
    ok(hr == S_OK, "SuspendDraw returned %#lx.\n", hr);
    hr = IDCompositionSurface_SuspendDraw(surface);
    ok(hr == DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED, "Repeated SuspendDraw returned %#lx.\n", hr);
    if ((update = begin_surface_draw(second, d3d_device, dxgi_device, NULL, 0)))
    {
        IDXGISurface_Release(update);
        update = NULL;
        hr = IDCompositionSurface_EndDraw(second);
        ok(hr == S_OK, "Second surface EndDraw returned %#lx.\n", hr);
    }
    hr = IDCompositionSurface_ResumeDraw(surface);
    ok(hr == S_OK, "ResumeDraw returned %#lx.\n", hr);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "EndDraw returned %#lx.\n", hr);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED, "Repeated EndDraw returned %#lx.\n", hr);
    commit(device);
    if (!(update = begin_surface_draw(surface, d3d_device, dxgi_device, &partial, 0))) goto done;
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "Partial EndDraw returned %#lx.\n", hr);
    check_repeated_draw(surface, FALSE);
    IDCompositionSurface_Release(surface);
    surface = NULL;
    /* The returned interface still has its caller-owned reference. This does
     * not assert anything about the lifetime or contents of native atlas data. */
    hr = IDXGISurface_GetDesc(update, &desc);
    ok(hr == S_OK, "Retained update GetDesc returned %#lx.\n", hr);
    commit(device);

done:
    if (update) IDXGISurface_Release(update);
    if (visual) IDCompositionVisual_Release(visual);
    if (foreign) IDCompositionSurface_Release(foreign);
    if (second) IDCompositionSurface_Release(second);
    if (surface) IDCompositionSurface_Release(surface);
}

static void draw_d2d_surface(IDCompositionSurface *surface, ID2D1Device *device)
{
    ID2D1DeviceContext *context = NULL;
    ID2D1Device *owner = NULL;
    ID2D1Image *target = NULL;
    ID2D1Bitmap1 *bitmap = NULL;
    IUnknown *identity = NULL, *expected = NULL;
    D2D1_COLOR_F color = {0.0f, 1.0f, 0.0f, 1.0f};
    D2D1_RECT_F rect;
    D2D1_SIZE_U size;
    POINT offset;
    BOOL valid;
    HRESULT hr;

    hr = IDCompositionSurface_BeginDraw(surface, NULL, &IID_ID2D1DeviceContext, (void **)&context, &offset);
    ok(hr == S_OK && context, "D2D BeginDraw returned %#lx, %p.\n", hr, context);
    if (FAILED(hr) || !context) return;
    ID2D1DeviceContext_GetDevice(context, &owner);
    ok(!!owner, "Missing D2D device.\n");
    if (owner)
    {
        hr = ID2D1Device_QueryInterface(owner, &IID_IUnknown, (void **)&identity);
        ok(hr == S_OK, "Device identity returned %#lx.\n", hr);
        hr = ID2D1Device_QueryInterface(device, &IID_IUnknown, (void **)&expected);
        ok(hr == S_OK && identity == expected, "Got D2D identity %p, expected %p, hr %#lx.\n", identity, expected, hr);
        ID2D1Device_Release(owner);
    }
    ID2D1DeviceContext_GetTarget(context, &target);
    ok(!!target, "Missing selected drawing target.\n");
    if (target)
    {
        hr = ID2D1Image_QueryInterface(target, &IID_ID2D1Bitmap1, (void **)&bitmap);
        ok(hr == S_OK && bitmap, "Target bitmap returned %#lx, %p.\n", hr, bitmap);
        if (bitmap)
        {
            size = ID2D1Bitmap1_GetPixelSize(bitmap);
            valid = offset.x >= 0 && offset.y >= 0 && (UINT64)offset.x + 16 <= size.width
                    && (UINT64)offset.y + 16 <= size.height;
            ok(valid, "Update offset %ld,%ld outside %u,%u.\n",
                    offset.x, offset.y, size.width, size.height);
            /* BeginDraw has already selected the target and begun the D2D batch.
             * Initialize the entire update rectangle, honoring atlas offsets. */
            if (valid)
            {
                rect = (D2D1_RECT_F){offset.x, offset.y, offset.x + 16, offset.y + 16};
                ID2D1DeviceContext_PushAxisAlignedClip(context, &rect, D2D1_ANTIALIAS_MODE_ALIASED);
                ID2D1DeviceContext_Clear(context, &color);
                ID2D1DeviceContext_PopAxisAlignedClip(context);
            }
            ID2D1Bitmap1_Release(bitmap);
        }
        ID2D1Image_Release(target);
    }
    if (identity) IUnknown_Release(identity);
    if (expected) IUnknown_Release(expected);
    ID2D1DeviceContext_Release(context);
    hr = IDCompositionSurface_EndDraw(surface);
    ok(hr == S_OK, "D2D EndDraw returned %#lx.\n", hr);
}

#ifdef __x86_64__
static void test_device_internal2(IDXGIDevice *dxgi_device)
{
    static const struct
    {
        UINT width, height;
    }
    cases[] = {{0, 0}, {1, 1}, {500, 400}, {506, 64}, {~0u, ~0u}};
    const struct dcomp_device_internal2_vtbl *vtbl;
    IUnknown *internal = NULL, *internal2 = NULL;
    IUnknown *identity = NULL, *internal_identity = NULL;
    IDCompositionDevice *device = NULL, *retained = NULL;
    IDCompositionSurface *surface = NULL;
    BOOL valid = FALSE;
    DWORD last_error;
    ULONG refs;
    HRESULT hr;
    unsigned int i;

    if (!pDCompositionCreateDevice2)
    {
        win_skip("DCompositionCreateDevice2 is unavailable.\n");
        return;
    }

    hr = pDCompositionCreateDevice2((IUnknown *)dxgi_device, &IID_IDCompositionDevice, (void **)&device);
    ok(hr == S_OK && device, "DCompositionCreateDevice2 returned %#lx, %p.\n", hr, device);
    if (FAILED(hr) || !device) goto done;

    hr = IDCompositionDevice_QueryInterface(device, &IID_IDCompositionDeviceInternal2, (void **)&internal);
    ok(hr == S_OK && internal, "IDCompositionDeviceInternal2 returned %#lx, %p.\n", hr, internal);
    if (FAILED(hr) || !internal) goto done;
    vtbl = (const struct dcomp_device_internal2_vtbl *)internal->lpVtbl;

    hr = IUnknown_QueryInterface((IUnknown *)device, &IID_IUnknown, (void **)&identity);
    ok(hr == S_OK && identity, "Public identity returned %#lx, %p.\n", hr, identity);
    hr = IUnknown_QueryInterface(internal, &IID_IUnknown, (void **)&internal_identity);
    ok(hr == S_OK && internal_identity == identity, "Internal identity %p, expected %p, hr %#lx.\n",
            internal_identity, identity, hr);
    hr = IUnknown_QueryInterface(internal, &IID_IDCompositionDeviceInternal2, (void **)&internal2);
    ok(hr == S_OK && internal2 == internal, "Reflexive query returned %#lx, %p, expected %p.\n",
            hr, internal2, internal);

    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        SetLastError(0x5a5aa5a5);
        hr = vtbl->HintSize(internal, cases[i].width, cases[i].height);
        last_error = GetLastError();
        ok(hr == S_OK, "HintSize(%u, %u) returned %#lx.\n", cases[i].width, cases[i].height, hr);
        ok(last_error == 0x5a5aa5a5, "HintSize changed last error to %#lx.\n", last_error);
    }

    hr = IDCompositionDevice_CreateSurface(device, 64, 64, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK && surface, "CreateSurface returned %#lx, %p.\n", hr, surface);
    if (surface)
    {
        SetLastError(0x5a5aa5a5);
        hr = vtbl->HintSize(internal, 32, 32);
        last_error = GetLastError();
        ok(hr == S_OK, "Post-surface HintSize returned %#lx.\n", hr);
        ok(last_error == 0x5a5aa5a5, "Post-surface HintSize changed last error to %#lx.\n", last_error);
    }
    hr = IDCompositionDevice_Commit(device);
    ok(hr == S_OK, "Commit returned %#lx.\n", hr);
    hr = IDCompositionDevice_CheckDeviceState(device, &valid);
    ok(hr == S_OK && valid, "CheckDeviceState returned %#lx, valid %u.\n", hr, valid);

    if (surface) IDCompositionSurface_Release(surface);
    surface = NULL;
    if (internal2) IUnknown_Release(internal2);
    internal2 = NULL;
    if (internal_identity) IUnknown_Release(internal_identity);
    internal_identity = NULL;
    if (identity) IUnknown_Release(identity);
    identity = NULL;
    refs = IDCompositionDevice_Release(device);
    device = NULL;
    ok(refs != 0, "Internal interface did not retain the device.\n");

    SetLastError(0x5a5aa5a5);
    hr = vtbl->HintSize(internal, 500, 400);
    last_error = GetLastError();
    ok(hr == S_OK, "Retained HintSize returned %#lx.\n", hr);
    ok(last_error == 0x5a5aa5a5, "Retained HintSize changed last error to %#lx.\n", last_error);
    hr = IUnknown_QueryInterface(internal, &IID_IDCompositionDevice, (void **)&retained);
    ok(hr == S_OK && retained, "Retained public device returned %#lx, %p.\n", hr, retained);

done:
    if (retained) IDCompositionDevice_Release(retained);
    if (surface) IDCompositionSurface_Release(surface);
    if (internal2) IUnknown_Release(internal2);
    if (internal_identity) IUnknown_Release(internal_identity);
    if (identity) IUnknown_Release(identity);
    if (internal) IUnknown_Release(internal);
    if (device) IDCompositionDevice_Release(device);
}
#endif

static void test_device2(IDXGIDevice *dxgi_device)
{
    ID2D1Factory1 *factory = NULL;
    ID2D1Device *d2d_device = NULL;
    IDCompositionDevice *device = NULL, *empty = NULL;
    IDCompositionDevice2 *device2 = NULL, *empty2 = NULL;
    IDCompositionDevice3 *device3 = NULL;
    IDCompositionSurfaceFactory *surface_factory = NULL;
    IDCompositionSurface *surface = NULL, *dxgi_surface = NULL;
    IDCompositionVisual2 *visual = NULL, *visual3 = NULL;
    ID2D1DeviceContext *context = NULL;
    POINT offset;
    HRESULT hr;

    if (!pDCompositionCreateDevice2)
    {
        win_skip("DCompositionCreateDevice2 is unavailable.\n");
        return;
    }
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &IID_ID2D1Factory1, NULL, (void **)&factory);
    ok(hr == S_OK && factory, "D2D factory returned %#lx, %p.\n", hr, factory);
    if (FAILED(hr) || !factory) goto done;
    hr = ID2D1Factory1_CreateDevice(factory, dxgi_device, &d2d_device);
    ok(hr == S_OK && d2d_device, "D2D device returned %#lx, %p.\n", hr, d2d_device);
    if (FAILED(hr) || !d2d_device) goto done;

    hr = pDCompositionCreateDevice2((IUnknown *)d2d_device, &IID_IDCompositionDevice, (void **)&device);
    ok(hr == S_OK && device, "DCompositionCreateDevice2 returned %#lx, %p.\n", hr, device);
    if (FAILED(hr) || !device) goto done;
    check_identity(device, &IID_IDCompositionDevice);
    check_identity(device, &IID_IDCompositionDevice2);
    check_identity(device, &IID_IDCompositionDevice3);
    check_identity(device, &IID_IDCompositionDesktopDevice);
    hr = IDCompositionDevice_QueryInterface(device, &IID_IDCompositionDevice3, (void **)&device3);
    ok(hr == S_OK && device3, "Device3 interface returned %#lx, %p.\n", hr, device3);
    if (device3)
    {
        hr = IDCompositionDevice3_CreateVisual(device3, &visual3);
        ok(hr == S_OK && visual3, "Device3 visual returned %#lx, %p.\n", hr, visual3);
        if (visual3) check_identity(visual3, &IID_IDCompositionVisual2);
    }
    hr = IDCompositionDevice_QueryInterface(device, &IID_IDCompositionDevice2, (void **)&device2);
    ok(hr == S_OK && device2, "Device2 interface returned %#lx, %p.\n", hr, device2);
    if (!device2) goto done;
    hr = IDCompositionDevice2_CreateVisual(device2, &visual);
    ok(hr == S_OK && visual, "Visual2 returned %#lx, %p.\n", hr, visual);
    if (visual)
    {
        check_identity(visual, &IID_IDCompositionVisual2);
        check_identity(visual, &IID_IDCompositionVisual);
    }
    hr = IDCompositionDevice_CreateSurface(device, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK && surface, "Implicit D2D surface returned %#lx, %p.\n", hr, surface);
    if (surface) draw_d2d_surface(surface, d2d_device);
    commit(device);

    hr = IDCompositionDevice2_CreateSurfaceFactory(device2, (IUnknown *)dxgi_device, &surface_factory);
    ok(hr == S_OK && surface_factory, "DXGI surface factory returned %#lx, %p.\n", hr, surface_factory);
    if (!surface_factory) goto done;
    check_identity(surface_factory, &IID_IDCompositionSurfaceFactory);
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &dxgi_surface);
    ok(hr == S_OK && dxgi_surface, "DXGI factory surface returned %#lx, %p.\n", hr, dxgi_surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    surface_factory = NULL;
    if (dxgi_surface)
    {
        hr = IDCompositionSurface_BeginDraw(dxgi_surface, NULL, &IID_ID2D1DeviceContext, (void **)&context, &offset);
        ok(hr == E_INVALIDARG, "DXGI factory accepted a D2D update, hr %#lx.\n", hr);
        if (SUCCEEDED(hr)) IDCompositionSurface_EndDraw(dxgi_surface);
        if (context) ID2D1DeviceContext_Release(context);
        check_repeated_draw(dxgi_surface, TRUE);
    }

    hr = pDCompositionCreateDevice2(NULL, &IID_IDCompositionDevice, (void **)&empty);
    ok(hr == S_OK && empty, "Unassociated device returned %#lx, %p.\n", hr, empty);
    if (!empty) goto done;
    if (surface) IDCompositionSurface_Release(surface);
    surface = NULL;
    hr = IDCompositionDevice_CreateSurface(empty, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == E_INVALIDARG, "Unassociated direct surface returned %#lx.\n", hr);
    if (surface) { IDCompositionSurface_Release(surface); surface = NULL; }
    hr = IDCompositionDevice_QueryInterface(empty, &IID_IDCompositionDevice2, (void **)&empty2);
    ok(hr == S_OK && empty2, "Unassociated Device2 returned %#lx, %p.\n", hr, empty2);
    if (!empty2) goto done;
    hr = IDCompositionDevice2_CreateSurfaceFactory(empty2, (IUnknown *)d2d_device, &surface_factory);
    ok(hr == S_OK && surface_factory, "D2D surface factory returned %#lx, %p.\n", hr, surface_factory);
    if (!surface_factory) goto done;
    hr = IDCompositionSurfaceFactory_CreateSurface(surface_factory, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK && surface, "Explicit D2D surface returned %#lx, %p.\n", hr, surface);
    IDCompositionSurfaceFactory_Release(surface_factory);
    surface_factory = NULL;
    if (surface) draw_d2d_surface(surface, d2d_device);
    commit(empty);

done:
    if (surface) IDCompositionSurface_Release(surface);
    if (dxgi_surface) IDCompositionSurface_Release(dxgi_surface);
    if (surface_factory) IDCompositionSurfaceFactory_Release(surface_factory);
    if (visual3) IDCompositionVisual2_Release(visual3);
    if (visual) IDCompositionVisual2_Release(visual);
    if (empty2) IDCompositionDevice2_Release(empty2);
    if (empty) IDCompositionDevice_Release(empty);
    if (device3) IDCompositionDevice3_Release(device3);
    if (device2) IDCompositionDevice2_Release(device2);
    if (device) IDCompositionDevice_Release(device);
    if (d2d_device) ID2D1Device_Release(d2d_device);
    if (factory) ID2D1Factory1_Release(factory);
}

#ifdef __x86_64__
static BOOL (WINAPI *get_pointer_info)(UINT32, POINTER_INFO *);
static BOOL (WINAPI *get_pointer_transform)(UINT32, UINT32, INPUT_TRANSFORM *);
static HWND sink_window;
static unsigned int sink_edges, ordinary_edges, pointer_edges, activation_requests;
static unsigned int pointer_wheels, mouse_wheels;
static POINT origin;

static LRESULT CALLBACK input_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (hwnd == sink_window && msg == WM_MOUSEACTIVATE) activation_requests++;
    if (hwnd == sink_window && msg == WM_POINTERWHEEL)
    {
        ok(!mouse_wheels, "Got pointer wheel after mouse wheel.\n");
        pointer_wheels++;
    }
    if (hwnd == sink_window && msg == WM_MOUSEWHEEL) mouse_wheels++;
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUP)
    {
        UINT32 id = GET_POINTERID_WPARAM(wp);
        INPUT_TRANSFORM transform;
        POINTER_INFO info;
        BOOL ret;

        if (hwnd == sink_window) sink_edges |= msg == WM_POINTERDOWN ? 1 : 2;
        else pointer_edges |= msg == WM_POINTERDOWN ? 1 : 2;
        ret = get_pointer_info(id, &info);
        ok(ret, "GetPointerInfo failed, error %lu.\n", GetLastError());
        if (ret)
        {
            ok(info.hwndTarget == hwnd, "Got target %p, expected %p.\n", info.hwndTarget, hwnd);
            ok(!!(info.pointerFlags & POINTER_FLAG_HASTRANSFORM) == (hwnd == sink_window),
                    "Got flags %#x for window %p.\n", info.pointerFlags, hwnd);
        }
        ret = get_pointer_transform(id, 1, &transform);
        if (hwnd != sink_window)
        {
            ok(!ret, "Ordinary input reused a composition transform.\n");
            return 0;
        }
        ok(ret, "GetPointerInputTransform failed, error %lu.\n", GetLastError());
        if (ret)
        {
            INPUT_TRANSFORM expected = {0};

            expected._11 = 2.0f;
            expected._22 = 1.5f;
            expected._33 = expected._44 = 1.0f;
            expected._41 = origin.x + 3.5f;
            expected._42 = origin.y + 5.25f;
            ok(!memcmp(&transform, &expected, sizeof(expected)),
                    "Got scale %g,%g and translation %g,%g for origin %ld,%ld.\n",
                    transform._11, transform._22, transform._41, transform._42, origin.x, origin.y);
        }
        return 0;
    }
    if (hwnd != sink_window && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP))
    {
        ordinary_edges |= msg == WM_LBUTTONDOWN ? 1 : 2;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void click_target(HWND hwnd, HWND hit, BOOL redirected)
{
    INPUT events[2] = {{0}};
    POINT point = {40, 32};
    DWORD start;
    MSG msg;

    ClientToScreen(hwnd, &point);
    if (WindowFromPoint(point) != hit)
    {
        skip("Test window is obscured.\n");
        return;
    }
    SetCursorPos(point.x, point.y);
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
    sink_edges = ordinary_edges = pointer_edges = 0;
    events[0].type = events[1].type = INPUT_MOUSE;
    events[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    events[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    ok(SendInput(2, events, sizeof(INPUT)) == 2, "SendInput failed, error %lu.\n", GetLastError());
    start = GetTickCount();
    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        if ((sink_edges | ordinary_edges) == 3) break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
    } while (GetTickCount() - start < 2000);
    ok(sink_edges == (redirected ? 3 : 0) && ordinary_edges == (redirected ? 0 : 3)
            && pointer_edges == ordinary_edges, "Redirected %d, sink %#x, mouse %#x, pointer %#x.\n",
            redirected, sink_edges, ordinary_edges, pointer_edges);
}

static void test_sink_wheel(HWND hwnd)
{
    POINT point = {40, 32};
    INPUT input = {0};
    DWORD start;
    BOOL ret;
    MSG msg;

    ClientToScreen(hwnd, &point);
    if (WindowFromPoint(point) != hwnd)
    {
        skip("Test window is obscured.\n");
        return;
    }
    SetCursorPos(point.x, point.y);
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);

    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    input.mi.mouseData = -WHEEL_DELTA;
    pointer_wheels = mouse_wheels = 0;
    ok(SendInput(1, &input, sizeof(input)) == 1, "SendInput failed, error %lu.\n", GetLastError());
    start = GetTickCount();
    do
    {
        ret = PeekMessageA(&msg, NULL, WM_MOUSEWHEEL, WM_MOUSEWHEEL, PM_NOREMOVE);
        if (ret) break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
    } while (GetTickCount() - start < 2000);
    ok(ret, "Missing wheel message.\n");
    ok(!pointer_wheels && !mouse_wheels, "Unexpected wheel delivery while peeking.\n");
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
    ok(pointer_wheels == 1 && mouse_wheels == 1, "Got %u pointer and %u mouse wheel messages.\n",
            pointer_wheels, mouse_wheels);
}

/* Exercise the private x64 composition sink ABI with a message-only recipient.
 * Only enable ordinary mouse promotion after checking the sink. */
static void test_input_transform(IDCompositionDevice *device)
{
    static const GUID restricted_iid =
            {0x2c4eef28, 0x1bc0, 0x4736, {0xb7, 0xdd, 0xb6, 0x26, 0x92, 0xf9, 0xbd, 0x67}};
    struct restricted_visual_vtbl
    {
        void *unused[35];
        HRESULT (WINAPI *set_input_sink)(IUnknown *, HANDLE);
    };
    struct
    {
        UINT64 size;
        struct { UINT type, reserved; UINT64 hwnd; BYTE padding[40]; } records[4];
    } descriptor = {0};
    NTSTATUS (WINAPI *create_sink)(const void *, HANDLE *);
    NTSTATUS (WINAPI *close_sink)(HANDLE);
    BOOL (WINAPI *enable_mouse_in_pointer)(BOOL);
    D2D_MATRIX_3X2_F matrix = {.m11 = 2, .m22 = 1.5f, .dx = 3.5f, .dy = 5.25f};
    HMODULE win32u = GetModuleHandleA("win32u.dll"), user32 = GetModuleHandleA("user32.dll");
    WNDCLASSA cls = {.lpfnWndProc = input_proc, .lpszClassName = "dcomp_input"};
    IDCompositionSurface *surface = NULL;
    IDCompositionTarget *target = NULL;
    IDCompositionVisual *visual = NULL;
    IUnknown *restricted = NULL;
    HWND parent, child, cover;
    HANDLE sink = NULL;
    NTSTATUS status;
    unsigned int i;
    POINT saved;
    HRESULT hr;

    if (!win32u || !GetProcAddress(win32u, "NtWineDCompAttach")) return;
    create_sink = (void *)GetProcAddress(win32u, "NtCreateCompositionInputSink");
    close_sink = (void *)GetProcAddress(win32u, "NtCloseCompositionInputSink");
    enable_mouse_in_pointer = (void *)GetProcAddress(user32, "EnableMouseInPointer");
    get_pointer_info = (void *)GetProcAddress(user32, "GetPointerInfo");
    get_pointer_transform = (void *)GetProcAddress(user32, "GetPointerInputTransform");
    ok(create_sink && close_sink && get_pointer_info && get_pointer_transform, "Missing pointer APIs.\n");
    if (!create_sink || !close_sink || !get_pointer_info || !get_pointer_transform) return;

    cls.hInstance = GetModuleHandleA(NULL);
    if (!RegisterClassA(&cls))
    {
        ok(0, "RegisterClass failed, error %lu.\n", GetLastError());
        return;
    }
    GetCursorPos(&saved);
    parent = CreateWindowA(cls.lpszClassName, "", WS_POPUP | WS_VISIBLE, 40, 40, 200, 160,
            NULL, NULL, cls.hInstance, NULL);
    child = CreateWindowA(cls.lpszClassName, "", WS_CHILD | WS_VISIBLE, 12, 17, 150, 120,
            parent, NULL, cls.hInstance, NULL);
    sink_window = CreateWindowExA(WS_EX_NOACTIVATE, cls.lpszClassName, "", WS_POPUP, 0, 0, 0, 0,
            HWND_MESSAGE, NULL, cls.hInstance, NULL);
    ok(parent && child && sink_window, "Failed to create windows, error %lu.\n", GetLastError());
    if (!parent || !child || !sink_window) goto done;
    descriptor.size = sizeof(descriptor);
    for (i = 0; i < ARRAY_SIZE(descriptor.records); ++i)
    {
        descriptor.records[i].type = 2;
        descriptor.records[i].hwnd = (UINT_PTR)sink_window;
    }
    status = create_sink(&descriptor, &sink);
    ok(!status, "Got status %#lx.\n", status);
    if (status) goto done;
    if (!(visual = create_visual(device))) goto done;
    hr = IDCompositionVisual_QueryInterface(visual, &restricted_iid, (void **)&restricted);
    ok(hr == S_OK, "QueryInterface returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = ((const struct restricted_visual_vtbl *)restricted->lpVtbl)->set_input_sink(restricted, sink);
    ok(hr == S_OK, "SetInputSink returned %#lx.\n", hr);
    hr = IDCompositionVisual_SetTransform(visual, &matrix);
    ok(hr == S_OK, "SetTransform returned %#lx.\n", hr);
    hr = IDCompositionDevice_CreateSurface(device, 32, 32, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    ok(hr == S_OK, "CreateSurface returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)surface);
    ok(hr == S_OK, "SetContent returned %#lx.\n", hr);
    hr = IDCompositionDevice_CreateTargetForHwnd(device, child, FALSE, &target);
    ok(hr == S_OK, "CreateTargetForHwnd returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IDCompositionTarget_SetRoot(target, visual);
    ok(hr == S_OK, "SetRoot returned %#lx.\n", hr);
    commit(device);
    SetForegroundWindow(parent);
    SetFocus(parent);
    ClientToScreen(child, &origin);
    click_target(child, child, TRUE);
    test_sink_wheel(child);
    ok(!activation_requests, "Got %u activation requests for the sink.\n", activation_requests);
    ok(GetForegroundWindow() == parent, "Foreground window changed to %p.\n", GetForegroundWindow());
    ok(GetFocus() == parent, "Focus changed to %p.\n", GetFocus());
    if (!enable_mouse_in_pointer || !enable_mouse_in_pointer(TRUE))
    {
        ok(0, "Failed to enable mouse-in-pointer.\n");
        goto done;
    }
    SetCapture(parent);
    ok(GetCapture() == parent, "Failed to capture the pointer.\n");
    click_target(child, child, FALSE);
    ok(ReleaseCapture(), "ReleaseCapture failed, error %lu.\n", GetLastError());
    click_target(child, child, TRUE);
    test_sink_wheel(child);

    /* Keep the hit window and pointer position fixed while moving the visual
     * away from the pointer and back across it. */
    hr = IDCompositionVisual_SetOffsetX(visual, 80.0f);
    ok(hr == S_OK, "SetOffsetX returned %#lx.\n", hr);
    commit(device);
    click_target(child, child, FALSE);
    hr = IDCompositionVisual_SetOffsetX(visual, 0.0f);
    ok(hr == S_OK, "SetOffsetX returned %#lx.\n", hr);
    commit(device);
    click_target(child, child, TRUE);

    cover = CreateWindowA(cls.lpszClassName, "", WS_CHILD | WS_VISIBLE, 0, 0, 180, 140,
            parent, NULL, cls.hInstance, NULL);
    ok(cover && BringWindowToTop(cover), "Failed to cover target, error %lu.\n", GetLastError());
    if (cover)
    {
        click_target(child, cover, FALSE);
        ok(DestroyWindow(cover), "DestroyWindow failed, error %lu.\n", GetLastError());
        click_target(child, child, TRUE);
    }
    ok(!activation_requests, "Got %u activation requests for the sink.\n", activation_requests);
    ok(GetForegroundWindow() == parent, "Foreground window changed to %p.\n", GetForegroundWindow());
done:
    if (target) IDCompositionTarget_Release(target);
    if (surface) IDCompositionSurface_Release(surface);
    if (restricted) IUnknown_Release(restricted);
    if (visual) IDCompositionVisual_Release(visual);
    if (sink && sink != INVALID_HANDLE_VALUE) close_sink(sink);
    if (sink_window) DestroyWindow(sink_window);
    if (parent) DestroyWindow(parent);
    SetCursorPos(saved.x, saved.y);
    UnregisterClassA(cls.lpszClassName, cls.hInstance);
}
#endif

static void test_surface_handle(HMODULE module)
{
    HRESULT (WINAPI *create_surface_handle)(DWORD, SECURITY_ATTRIBUTES *, HANDLE *);
    HANDLE handle = INVALID_HANDLE_VALUE;
    HRESULT hr;

    if (!(create_surface_handle = (void *)GetProcAddress(module, "DCompositionCreateSurfaceHandle")))
    {
        win_skip("DCompositionCreateSurfaceHandle is unavailable.\n");
        return;
    }

    hr = create_surface_handle(COMPOSITIONOBJECT_ALL_ACCESS, NULL, &handle);
    todo_wine ok(hr == S_OK, "Got hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        ok(handle && handle != INVALID_HANDLE_VALUE, "Got handle %p.\n", handle);
        if (handle && handle != INVALID_HANDLE_VALUE)
            ok(CloseHandle(handle), "Failed to close handle, error %lu.\n", GetLastError());
    }
    else if (hr == E_NOTIMPL)
        ok(!handle, "Got handle %p on failure.\n", handle);
}

START_TEST(dcomp)
{
    IDCompositionDesktopDevice *desktop = NULL;
    ID3D11Device *d3d_device = NULL;
    IDXGIDevice *dxgi_device = NULL;
    IDCompositionDevice *device = NULL, *other = NULL;
    HMODULE module;
    HRESULT hr, init;

    if (!(module = LoadLibraryA("dcomp.dll")))
    {
        win_skip("DirectComposition is unavailable.\n");
        return;
    }
    pDCompositionCreateDevice = (void *)GetProcAddress(module, "DCompositionCreateDevice");
    pDCompositionCreateDevice2 = (void *)GetProcAddress(module, "DCompositionCreateDevice2");
    if (!pDCompositionCreateDevice)
    {
        win_skip("DCompositionCreateDevice is unavailable.\n");
        FreeLibrary(module);
        return;
    }
    init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = pDCompositionCreateDevice(NULL, &IID_IDCompositionDesktopDevice, (void **)&desktop);
    ok(hr == E_NOINTERFACE && !desktop, "Desktop device returned %#lx, %p.\n", hr, desktop);
    if (desktop) IDCompositionDesktopDevice_Release(desktop);
    test_surface_handle(module);
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            NULL, 0, D3D11_SDK_VERSION, &d3d_device, NULL, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                NULL, 0, D3D11_SDK_VERSION, &d3d_device, NULL, NULL);
    if (FAILED(hr))
    {
        win_skip("No Direct3D11 device, hr %#lx.\n", hr);
        goto done;
    }
    hr = ID3D11Device_QueryInterface(d3d_device, &IID_IDXGIDevice, (void **)&dxgi_device);
    ok(hr == S_OK && dxgi_device, "DXGI device returned %#lx, %p.\n", hr, dxgi_device);
    if (!dxgi_device) goto done;
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&device);
    ok(hr == S_OK && device, "DCompositionCreateDevice returned %#lx, %p.\n", hr, device);
    if (!device) goto done;
    check_identity(device, &IID_IDCompositionDevice);
    hr = pDCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&other);
    ok(hr == S_OK && other, "Second composition device returned %#lx, %p.\n", hr, other);
    if (!other) goto done;
    test_visuals(device, other);
    test_objects(device, other);
    test_effect_group(device, other);
    test_surfaces(device, other, d3d_device, dxgi_device);
    test_target_release(device, d3d_device, dxgi_device);
    test_device2(dxgi_device);
#ifdef __x86_64__
    test_surface_resize(device, d3d_device, dxgi_device);
    test_device_internal2(dxgi_device);
    test_input_transform(device);
#endif

done:
    if (other) IDCompositionDevice_Release(other);
    if (device) IDCompositionDevice_Release(device);
    if (dxgi_device) IDXGIDevice_Release(dxgi_device);
    if (d3d_device) ID3D11Device_Release(d3d_device);
    if (SUCCEEDED(init)) CoUninitialize();
    FreeLibrary(module);
}
