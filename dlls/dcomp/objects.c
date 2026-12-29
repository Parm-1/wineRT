/*
 * Static DirectComposition transform and clip objects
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
#include <string.h>
#include <math.h>
#include <float.h>
#include <limits.h>
#include "dcomp_private.h"
#include "objects.h"
#include "wine/list.h"

struct dcomp_object
{
    /* Every public interface has this address and one COM identity. */
    union
    {
        IUnknown IUnknown_iface;
        IDCompositionTranslateTransform translate;
        IDCompositionScaleTransform scale;
        IDCompositionRotateTransform rotate;
        IDCompositionSkewTransform skew;
        IDCompositionMatrixTransform matrix;
        IDCompositionTransform group;
        IDCompositionRectangleClip clip;
        IDCompositionEffectGroup effect_group;
        IDCompositionMatrixTransform3D matrix3d;
    } iface;
    LONG refs;
    enum dcomp_object_type type;
    struct list entry;
    IDCompositionDevice *device;
    float pending[16], committed[16];
    unsigned int child_count;
    struct dcomp_object **children;
    double resolved[6];
    HRESULT resolve_error;
};

static struct list objects = LIST_INIT(objects);
static const IDCompositionTranslateTransformVtbl translate_vtbl;
static const IDCompositionScaleTransformVtbl scale_vtbl;
static const IDCompositionRotateTransformVtbl rotate_vtbl;
static const IDCompositionSkewTransformVtbl skew_vtbl;
static const IDCompositionMatrixTransformVtbl matrix_vtbl;
static const IDCompositionTransformVtbl group_vtbl;
static const IDCompositionRectangleClipVtbl clip_vtbl;
static const IDCompositionEffectGroupVtbl effect_group_vtbl;
static const IDCompositionMatrixTransform3DVtbl matrix3d_vtbl;

static const GUID *const object_iids[] =
{
    &IID_IDCompositionTranslateTransform, &IID_IDCompositionScaleTransform, &IID_IDCompositionRotateTransform,
    &IID_IDCompositionSkewTransform, &IID_IDCompositionMatrixTransform, &IID_IDCompositionTransform,
    &IID_IDCompositionRectangleClip, &IID_IDCompositionEffectGroup, &IID_IDCompositionMatrixTransform3D,
};

ULONG dcomp_object_addref(struct dcomp_object *object)
{
    return InterlockedIncrement(&object->refs);
}

ULONG dcomp_object_release(struct dcomp_object *object)
{
    struct list garbage = LIST_INIT(garbage), *entry;
    struct dcomp_object *current, *child;
    ULONG refs;
    unsigned int i;

    /* A capture must not discover a zero-reference object on the shared list.
     * Transform groups are immutable and effects only reference transforms.
     * Drain it iteratively without allocating or releasing devices under lock. */
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    if (!(refs = InterlockedDecrement(&object->refs)))
    {
        list_remove(&object->entry);
        list_add_tail(&garbage, &object->entry);
    }
    for (entry = garbage.next; entry != &garbage; entry = entry->next)
    {
        current = LIST_ENTRY(entry, struct dcomp_object, entry);
        for (i = 0; i < current->child_count; ++i)
        {
            child = current->children[i];
            if (!InterlockedDecrement(&child->refs))
            {
                list_remove(&child->entry);
                list_add_tail(&garbage, &child->entry);
            }
        }
    }
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    while ((entry = list_head(&garbage)))
    {
        current = LIST_ENTRY(entry, struct dcomp_object, entry);
        list_remove(entry);
        IDCompositionDevice_Release(current->device);
        free(current->children);
        free(current);
    }
    return refs;
}

static HRESULT object_query(struct dcomp_object *object, REFIID iid, void **out)
{
    BOOL supported;

    if (!out) return E_POINTER;
    *out = NULL;
    supported = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, object_iids[object->type]);
    if (object->type == DCOMP_OBJECT_CLIP)
        supported |= IsEqualGUID(iid, &IID_IDCompositionClip);
    else if (object->type == DCOMP_OBJECT_EFFECT_GROUP)
        supported |= IsEqualGUID(iid, &IID_IDCompositionEffect);
    else if (object->type == DCOMP_OBJECT_MATRIX3D)
        supported |= IsEqualGUID(iid, &IID_IDCompositionTransform3D) || IsEqualGUID(iid, &IID_IDCompositionEffect);
    else
        supported |= IsEqualGUID(iid, &IID_IDCompositionTransform)
                || IsEqualGUID(iid, &IID_IDCompositionTransform3D) || IsEqualGUID(iid, &IID_IDCompositionEffect);
    if (!supported) return E_NOINTERFACE;
    dcomp_object_addref(object);
    *out = &object->iface.IUnknown_iface;
    return S_OK;
}

BOOL dcomp_object_has_device(struct dcomp_object *object, IDCompositionDevice *device)
{
    return object->device == device;
}

struct dcomp_object *dcomp_transform_from_iface(IDCompositionTransform *iface)
{
    const void *vtbl;

    if (!iface) return NULL;
    vtbl = iface->lpVtbl;
    if (vtbl != &translate_vtbl && vtbl != &scale_vtbl && vtbl != &rotate_vtbl
            && vtbl != &skew_vtbl && vtbl != &matrix_vtbl && vtbl != &group_vtbl
            && vtbl != &matrix3d_vtbl) return NULL;
    return (struct dcomp_object *)iface;
}

struct dcomp_object *dcomp_clip_from_iface(IDCompositionClip *iface)
{
    if (!iface || (const void *)iface->lpVtbl != &clip_vtbl) return NULL;
    return (struct dcomp_object *)iface;
}

struct dcomp_object *dcomp_effect_from_iface(IDCompositionEffect *iface)
{
    if (!iface || (const void *)iface->lpVtbl != &effect_group_vtbl) return NULL;
    return (struct dcomp_object *)iface;
}

static HRESULT set_value(struct dcomp_object *object, unsigned int index, float value)
{
    if (!isfinite(value)) return E_INVALIDARG;
    if (object->type == DCOMP_OBJECT_CLIP)
    {
        /* Rounded geometry is not supported by the current hard-rectangle
         * scene path. Never silently discard a requested corner radius. */
        if (index >= 4 && value != 0.0f) return E_NOTIMPL;
        if (value > 2097152.0f) value = 2097152.0f;
        if (value < -2097152.0f) value = -2097152.0f;
    }
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    object->pending[index] = value;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return S_OK;
}

#define DEFINE_OBJECT_IUNKNOWN(name, type) \
static HRESULT WINAPI name##_QueryInterface(type *iface, REFIID iid, void **out) \
{ return object_query((struct dcomp_object *)iface, iid, out); } \
static ULONG WINAPI name##_AddRef(type *iface) \
{ return dcomp_object_addref((struct dcomp_object *)iface); } \
static ULONG WINAPI name##_Release(type *iface) \
{ return dcomp_object_release((struct dcomp_object *)iface); }

#define DEFINE_OBJECT_PROPERTY(name, type, method, index) \
static HRESULT WINAPI name##_##method(type *iface, float value) \
{ return set_value((struct dcomp_object *)iface, index, value); } \
static HRESULT WINAPI name##_##method##Animation(type *iface, IDCompositionAnimation *animation) \
{ return E_NOTIMPL; }

DEFINE_OBJECT_IUNKNOWN(translate, IDCompositionTranslateTransform)
DEFINE_OBJECT_PROPERTY(translate, IDCompositionTranslateTransform, SetOffsetX, 0)
DEFINE_OBJECT_PROPERTY(translate, IDCompositionTranslateTransform, SetOffsetY, 1)

#define DEFINE_SCALE_PROPERTY(method, index) \
static HRESULT WINAPI scale_##method(IDCompositionScaleTransform *iface, float value) \
{ return set_value((struct dcomp_object *)iface, index, value); } \
static HRESULT WINAPI scale_##method##Animation(IDCompositionScaleTransform *iface, \
        IDCompositionAnimation *animation) \
{ return animation ? E_NOTIMPL : E_INVALIDARG; }

DEFINE_OBJECT_IUNKNOWN(scale, IDCompositionScaleTransform)
DEFINE_SCALE_PROPERTY(SetScaleX, 0)
DEFINE_SCALE_PROPERTY(SetScaleY, 1)
DEFINE_SCALE_PROPERTY(SetCenterX, 2)
DEFINE_SCALE_PROPERTY(SetCenterY, 3)

#undef DEFINE_SCALE_PROPERTY

DEFINE_OBJECT_IUNKNOWN(rotate, IDCompositionRotateTransform)
DEFINE_OBJECT_PROPERTY(rotate, IDCompositionRotateTransform, SetAngle, 0)
DEFINE_OBJECT_PROPERTY(rotate, IDCompositionRotateTransform, SetCenterX, 1)
DEFINE_OBJECT_PROPERTY(rotate, IDCompositionRotateTransform, SetCenterY, 2)

DEFINE_OBJECT_IUNKNOWN(skew, IDCompositionSkewTransform)
DEFINE_OBJECT_PROPERTY(skew, IDCompositionSkewTransform, SetAngleX, 0)
DEFINE_OBJECT_PROPERTY(skew, IDCompositionSkewTransform, SetAngleY, 1)
DEFINE_OBJECT_PROPERTY(skew, IDCompositionSkewTransform, SetCenterX, 2)
DEFINE_OBJECT_PROPERTY(skew, IDCompositionSkewTransform, SetCenterY, 3)

DEFINE_OBJECT_IUNKNOWN(matrix, IDCompositionMatrixTransform)

DEFINE_OBJECT_IUNKNOWN(group, IDCompositionTransform)

DEFINE_OBJECT_IUNKNOWN(clip, IDCompositionRectangleClip)
DEFINE_OBJECT_IUNKNOWN(effect_group, IDCompositionEffectGroup)
DEFINE_OBJECT_IUNKNOWN(matrix3d, IDCompositionMatrixTransform3D)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetLeft, 0)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetTop, 1)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetRight, 2)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetBottom, 3)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetTopLeftRadiusX, 4)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetTopLeftRadiusY, 5)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetTopRightRadiusX, 6)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetTopRightRadiusY, 7)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetBottomLeftRadiusX, 8)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetBottomLeftRadiusY, 9)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetBottomRightRadiusX, 10)
DEFINE_OBJECT_PROPERTY(clip, IDCompositionRectangleClip, SetBottomRightRadiusY, 11)

#undef DEFINE_OBJECT_PROPERTY
#undef DEFINE_OBJECT_IUNKNOWN

static HRESULT WINAPI effect_group_SetOpacityAnimation(IDCompositionEffectGroup *iface,
        IDCompositionAnimation *animation)
{
    return animation ? E_NOTIMPL : E_INVALIDARG;
}

static HRESULT WINAPI effect_group_SetOpacity(IDCompositionEffectGroup *iface, float opacity)
{
    return set_value((struct dcomp_object *)iface, 0, opacity);
}

static HRESULT WINAPI effect_group_SetTransform3D(IDCompositionEffectGroup *iface,
        IDCompositionTransform3D *transform)
{
    struct dcomp_object *group = (struct dcomp_object *)iface, *old;
    struct dcomp_object *child = dcomp_transform_from_iface((IDCompositionTransform *)transform);

    if (transform && (!child || child->device != group->device)) return E_INVALIDARG;
    if (child) dcomp_object_addref(child);
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    old = group->children[0];
    group->children[0] = child;
    group->child_count = !!child;
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    if (old) dcomp_object_release(old);
    return S_OK;
}

static HRESULT WINAPI matrix3d_SetMatrix(IDCompositionMatrixTransform3D *iface, const D3DMATRIX *matrix)
{
    struct dcomp_object *object = (struct dcomp_object *)iface;

    if (!matrix) return E_INVALIDARG;
    /* Validate individual setters separately from the opaque matrix copy. */
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    memcpy(object->pending, matrix, sizeof(*matrix));
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return S_OK;
}

static HRESULT WINAPI matrix3d_SetMatrixElementAnimation(IDCompositionMatrixTransform3D *iface,
        int row, int column, IDCompositionAnimation *animation)
{
    if ((unsigned int)row >= 4 || (unsigned int)column >= 4 || !animation) return E_INVALIDARG;
    return E_NOTIMPL;
}

static HRESULT WINAPI matrix3d_SetMatrixElement(IDCompositionMatrixTransform3D *iface,
        int row, int column, float value)
{
    if ((unsigned int)row >= 4 || (unsigned int)column >= 4) return E_INVALIDARG;
    return set_value((struct dcomp_object *)iface, 4 * row + column, value);
}

static const IDCompositionMatrixTransform3DVtbl matrix3d_vtbl =
{
    matrix3d_QueryInterface,
    matrix3d_AddRef,
    matrix3d_Release,
    matrix3d_SetMatrix,
    matrix3d_SetMatrixElementAnimation,
    matrix3d_SetMatrixElement,
};

static HRESULT WINAPI matrix_SetMatrix(IDCompositionMatrixTransform *iface, const D2D_MATRIX_3X2_F *matrix)
{
    struct dcomp_object *object = (struct dcomp_object *)iface;
    float values[6];
    unsigned int i;

    if (!matrix) return E_INVALIDARG;
    memcpy(values, matrix, sizeof(values));
    for (i = 0; i < ARRAY_SIZE(values); ++i) if (!isfinite(values[i])) return E_INVALIDARG;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    memcpy(object->pending, values, sizeof(values));
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    return S_OK;
}

static HRESULT WINAPI matrix_SetMatrixElement(IDCompositionMatrixTransform *iface, int row, int column, float value)
{
    if ((unsigned int)row >= 3 || (unsigned int)column >= 2) return E_INVALIDARG;
    return set_value((struct dcomp_object *)iface, row * 2 + column, value);
}

static HRESULT WINAPI matrix_SetMatrixElementAnimation(IDCompositionMatrixTransform *iface,
        int row, int column, IDCompositionAnimation *animation)
{
    return E_NOTIMPL;
}

static const IDCompositionTranslateTransformVtbl translate_vtbl =
{
    translate_QueryInterface,
    translate_AddRef,
    translate_Release,
    translate_SetOffsetXAnimation,
    translate_SetOffsetX,
    translate_SetOffsetYAnimation,
    translate_SetOffsetY,
};

static const IDCompositionScaleTransformVtbl scale_vtbl =
{
    scale_QueryInterface,
    scale_AddRef,
    scale_Release,
    scale_SetScaleXAnimation,
    scale_SetScaleX,
    scale_SetScaleYAnimation,
    scale_SetScaleY,
    scale_SetCenterXAnimation,
    scale_SetCenterX,
    scale_SetCenterYAnimation,
    scale_SetCenterY,
};

static const IDCompositionRotateTransformVtbl rotate_vtbl =
{
    rotate_QueryInterface,
    rotate_AddRef,
    rotate_Release,
    rotate_SetAngleAnimation,
    rotate_SetAngle,
    rotate_SetCenterXAnimation,
    rotate_SetCenterX,
    rotate_SetCenterYAnimation,
    rotate_SetCenterY,
};

static const IDCompositionSkewTransformVtbl skew_vtbl =
{
    skew_QueryInterface,
    skew_AddRef,
    skew_Release,
    skew_SetAngleXAnimation,
    skew_SetAngleX,
    skew_SetAngleYAnimation,
    skew_SetAngleY,
    skew_SetCenterXAnimation,
    skew_SetCenterX,
    skew_SetCenterYAnimation,
    skew_SetCenterY,
};

static const IDCompositionMatrixTransformVtbl matrix_vtbl =
{
    matrix_QueryInterface,
    matrix_AddRef,
    matrix_Release,
    matrix_SetMatrix,
    matrix_SetMatrixElementAnimation,
    matrix_SetMatrixElement,
};

static const IDCompositionTransformVtbl group_vtbl =
{
    group_QueryInterface,
    group_AddRef,
    group_Release,
};

static const IDCompositionRectangleClipVtbl clip_vtbl =
{
    clip_QueryInterface,
    clip_AddRef,
    clip_Release,
    clip_SetLeftAnimation,
    clip_SetLeft,
    clip_SetTopAnimation,
    clip_SetTop,
    clip_SetRightAnimation,
    clip_SetRight,
    clip_SetBottomAnimation,
    clip_SetBottom,
    clip_SetTopLeftRadiusXAnimation,
    clip_SetTopLeftRadiusX,
    clip_SetTopLeftRadiusYAnimation,
    clip_SetTopLeftRadiusY,
    clip_SetTopRightRadiusXAnimation,
    clip_SetTopRightRadiusX,
    clip_SetTopRightRadiusYAnimation,
    clip_SetTopRightRadiusY,
    clip_SetBottomLeftRadiusXAnimation,
    clip_SetBottomLeftRadiusX,
    clip_SetBottomLeftRadiusYAnimation,
    clip_SetBottomLeftRadiusY,
    clip_SetBottomRightRadiusXAnimation,
    clip_SetBottomRightRadiusX,
    clip_SetBottomRightRadiusYAnimation,
    clip_SetBottomRightRadiusY,
};

static const IDCompositionEffectGroupVtbl effect_group_vtbl =
{
    effect_group_QueryInterface,
    effect_group_AddRef,
    effect_group_Release,
    effect_group_SetOpacityAnimation,
    effect_group_SetOpacity,
    effect_group_SetTransform3D,
};

static struct dcomp_object *allocate_object(IDCompositionDevice *device, enum dcomp_object_type type)
{
    struct dcomp_object *object;

    if (!(object = calloc(1, sizeof(*object)))) return NULL;
    object->type = type;
    object->refs = 1;
    object->device = device;
    switch (type)
    {
        case DCOMP_OBJECT_TRANSLATE: object->iface.translate.lpVtbl = &translate_vtbl; break;
        case DCOMP_OBJECT_SCALE: object->iface.scale.lpVtbl = &scale_vtbl; break;
        case DCOMP_OBJECT_ROTATE: object->iface.rotate.lpVtbl = &rotate_vtbl; break;
        case DCOMP_OBJECT_SKEW: object->iface.skew.lpVtbl = &skew_vtbl; break;
        case DCOMP_OBJECT_MATRIX:
            object->iface.matrix.lpVtbl = &matrix_vtbl;
            object->pending[0] = object->pending[3] = 1.0f;
            break;
        case DCOMP_OBJECT_GROUP: object->iface.group.lpVtbl = &group_vtbl; break;
        case DCOMP_OBJECT_CLIP:
            object->iface.clip.lpVtbl = &clip_vtbl;
            object->pending[0] = object->pending[1] = -2097152.0f;
            object->pending[2] = object->pending[3] = 2097152.0f;
            break;
        case DCOMP_OBJECT_EFFECT_GROUP:
            if (!(object->children = calloc(1, sizeof(*object->children))))
            {
                free(object);
                return NULL;
            }
            object->iface.effect_group.lpVtbl = &effect_group_vtbl;
            object->pending[0] = 1.0f;
            break;
        case DCOMP_OBJECT_MATRIX3D:
            object->iface.matrix3d.lpVtbl = &matrix3d_vtbl;
            object->pending[0] = object->pending[5] = object->pending[10] = object->pending[15] = 1.0f;
            break;
    }
    /* Scale factors intentionally start at zero, unlike a matrix transform. */
    memcpy(object->committed, object->pending, sizeof(object->committed));
    IDCompositionDevice_AddRef(device);
    return object;
}

HRESULT dcomp_object_create(IDCompositionDevice *device, enum dcomp_object_type type, void **out)
{
    struct dcomp_object *object;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(object = allocate_object(device, type))) return E_OUTOFMEMORY;
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    list_add_tail(&objects, &object->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    *out = &object->iface.IUnknown_iface;
    return S_OK;
}

HRESULT dcomp_transform_group_create(IDCompositionDevice *device, IDCompositionTransform **members,
        unsigned int count, IDCompositionTransform **out)
{
    struct dcomp_object *object, *child;
    HRESULT hr = E_OUTOFMEMORY;
    unsigned int i;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!members || !count) return E_INVALIDARG;
    if (!(object = allocate_object(device, DCOMP_OBJECT_GROUP))) return E_OUTOFMEMORY;
    if (!(object->children = calloc(count, sizeof(*object->children)))) goto failed;
    hr = E_INVALIDARG;
    for (i = 0; i < count; ++i)
    {
        if (!(child = dcomp_transform_from_iface(members[i])) || child->device != device
                || child->type == DCOMP_OBJECT_MATRIX3D) goto failed;
        object->children[i] = child;
    }
    AcquireSRWLockExclusive(&dcomp_graph_lock);
    for (i = 0; i < count; ++i) dcomp_object_addref(object->children[i]);
    object->child_count = count;
    list_add_tail(&objects, &object->entry);
    ReleaseSRWLockExclusive(&dcomp_graph_lock);
    *out = &object->iface.group;
    return S_OK;
failed:
    free(object->children);
    IDCompositionDevice_Release(device);
    free(object);
    return hr;
}

static void multiply(double out[6], const double left[6], const double right[6])
{
    double result[6];

    result[0] = left[0] * right[0] + left[1] * right[2];
    result[1] = left[0] * right[1] + left[1] * right[3];
    result[2] = left[2] * right[0] + left[3] * right[2];
    result[3] = left[2] * right[1] + left[3] * right[3];
    result[4] = left[4] * right[0] + left[5] * right[2] + right[4];
    result[5] = left[4] * right[1] + left[5] * right[3] + right[5];
    memcpy(out, result, sizeof(result));
}

static void resolve_object(struct dcomp_object *object, IDCompositionDevice *device)
{
    const float *v = object->device == device ? object->pending : object->committed;
    double *m = object->resolved, angle, sine, cosine;
    unsigned int i;

    object->resolve_error = S_OK;
    memset(m, 0, sizeof(object->resolved));
    m[0] = m[3] = 1.0;
    switch (object->type)
    {
        case DCOMP_OBJECT_TRANSLATE: m[4] = v[0]; m[5] = v[1]; break;
        case DCOMP_OBJECT_SCALE:
            m[0] = v[0]; m[3] = v[1];
            m[4] = v[2] * (1.0 - v[0]); m[5] = v[3] * (1.0 - v[1]);
            break;
        case DCOMP_OBJECT_ROTATE:
            angle = fmod(v[0], 360.0) * (M_PI / 180.0);
            sine = sin(angle); cosine = cos(angle);
            m[0] = m[3] = cosine; m[1] = sine; m[2] = -sine;
            m[4] = v[1] * (1.0 - cosine) + v[2] * sine;
            m[5] = v[2] * (1.0 - cosine) - v[1] * sine;
            break;
        case DCOMP_OBJECT_SKEW:
            m[2] = tan(fmod(v[0], 360.0) * (M_PI / 180.0));
            m[1] = tan(fmod(v[1], 360.0) * (M_PI / 180.0));
            m[4] = -v[3] * m[2]; m[5] = -v[2] * m[1];
            break;
        case DCOMP_OBJECT_MATRIX:
            for (i = 0; i < 6; ++i) m[i] = v[i];
            break;
        case DCOMP_OBJECT_GROUP:
            for (i = 0; i < object->child_count; ++i)
            {
                if (FAILED(object->resolve_error = object->children[i]->resolve_error)) return;
                multiply(m, m, object->children[i]->resolved);
            }
            break;
        case DCOMP_OBJECT_MATRIX3D:
            /* A planar affine matrix fits the existing scene representation.
             * Do not silently flatten depth or perspective. */
            if (v[2] || v[3] || v[6] || v[7] || v[8] || v[9] || v[10] != 1.0f
                    || v[11] || v[14] || v[15] != 1.0f)
            {
                object->resolve_error = E_NOTIMPL;
                return;
            }
            m[0] = v[0]; m[1] = v[1];
            m[2] = v[4]; m[3] = v[5];
            m[4] = v[12]; m[5] = v[13];
            break;
        case DCOMP_OBJECT_CLIP:
        case DCOMP_OBJECT_EFFECT_GROUP:
            return;
    }
    /* Keep invalid arithmetic local to its object. An unattached transform
     * must not make another tree's commit fail. */
    for (i = 0; i < 6; ++i)
        if (!isfinite(m[i])) object->resolve_error = E_INVALIDARG;
}

HRESULT dcomp_objects_capture(IDCompositionDevice *device, struct dcomp_object_capture **out, unsigned int *count)
{
    struct dcomp_object_capture *capture;
    struct dcomp_object *object;
    unsigned int total = 0, i = 0;

    *out = NULL;
    *count = 0;
    LIST_FOR_EACH_ENTRY(object, &objects, struct dcomp_object, entry)
        if (object->device == device)
        {
            if (total == UINT_MAX) return E_OUTOFMEMORY;
            ++total;
        }
    if (total && !(capture = calloc(total, sizeof(*capture)))) return E_OUTOFMEMORY;
    if (!total) capture = NULL;
    LIST_FOR_EACH_ENTRY(object, &objects, struct dcomp_object, entry)
    {
        if (object->device == device)
        {
            capture[i].object = object;
            dcomp_object_addref(object);
            memcpy(capture[i++].values, object->pending, sizeof(object->pending));
        }
        /* Transform groups only depend on earlier transforms. An effect
         * binding is not a member of the 2D transform hierarchy. */
        resolve_object(object, device);
    }
    *out = capture;
    *count = total;
    return S_OK;
}

void dcomp_objects_adopt(const struct dcomp_object_capture *capture, unsigned int count)
{
    unsigned int i;

    for (i = 0; i < count; ++i)
        memcpy(capture[i].object->committed, capture[i].values, sizeof(capture[i].values));
}

void dcomp_objects_release_capture(struct dcomp_object_capture *capture, unsigned int count)
{
    unsigned int i;

    for (i = 0; i < count; ++i) dcomp_object_release(capture[i].object);
    free(capture);
}

HRESULT dcomp_transform_get_matrix(struct dcomp_object *object, float matrix[6])
{
    unsigned int i;

    if (FAILED(object->resolve_error)) return object->resolve_error;
    for (i = 0; i < 6; ++i)
        if (fabs(object->resolved[i]) > FLT_MAX) return E_INVALIDARG;
    for (i = 0; i < 6; ++i) matrix[i] = object->resolved[i];
    return S_OK;
}

void dcomp_clip_get_rect(struct dcomp_object *object, IDCompositionDevice *device, float rect[4])
{
    memcpy(rect, object->device == device ? object->pending : object->committed, 4 * sizeof(*rect));
}
