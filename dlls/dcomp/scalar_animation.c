/* Scalar key storage shared by WinRT animation objects and composition sampling. */
#define COBJMACROS
#define CONST_VTABLE
#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_Foundation
#include <stdlib.h>
#include <math.h>
#include <stddef.h>
#include <windows.h>
#include <objbase.h>
#include <winstring.h>
#include <windows.ui.composition.h>

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013)
#endif

struct scalar_key
{
    float progress, value;
    ICompositionEasingFunction *easing;
};

struct scalar_animation
{
    IScalarKeyFrameAnimation scalar;
    IKeyFrameAnimation keyframe;
    ICompositionObject object;
    IClosable closable;
    LONG refs;
    BOOL closed;
    SRWLOCK lock;
    IUnknown *owner;
    struct scalar_key *keys;
    size_t count;
    TimeSpan delay, duration;
    INT32 iterations;
    AnimationIterationBehavior iteration;
    AnimationStopBehavior stop;
};

static struct scalar_animation *from_scalar(IScalarKeyFrameAnimation *iface)
{
    return CONTAINING_RECORD(iface, struct scalar_animation, scalar);
}

static struct scalar_animation *from_keyframe(IKeyFrameAnimation *iface)
{
    return CONTAINING_RECORD(iface, struct scalar_animation, keyframe);
}

static struct scalar_animation *from_object(ICompositionObject *iface)
{
    return CONTAINING_RECORD(iface, struct scalar_animation, object);
}

static struct scalar_animation *from_closable(IClosable *iface)
{
    return CONTAINING_RECORD(iface, struct scalar_animation, closable);
}

static void close_animation(struct scalar_animation *animation)
{
    struct scalar_key *keys;
    IUnknown *owner;
    size_t count, i;

    AcquireSRWLockExclusive(&animation->lock);
    animation->closed = TRUE;
    keys = animation->keys;
    count = animation->count;
    owner = animation->owner;
    animation->keys = NULL;
    animation->count = 0;
    animation->owner = NULL;
    ReleaseSRWLockExclusive(&animation->lock);
    for (i = 0; i < count; ++i)
        if (keys[i].easing) ICompositionEasingFunction_Release(keys[i].easing);
    free(keys);
    if (owner) IUnknown_Release(owner);
}

static ULONG retain(struct scalar_animation *animation)
{
    return InterlockedIncrement(&animation->refs);
}

static ULONG release(struct scalar_animation *animation)
{
    ULONG refs = InterlockedDecrement(&animation->refs);

    if (!refs)
    {
        close_animation(animation);
        free(animation);
    }
    return refs;
}

static HRESULT query(struct scalar_animation *animation, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IScalarKeyFrameAnimation)
            || IsEqualGUID(iid, &IID_IAgileObject))
        *out = &animation->scalar;
    else if (IsEqualGUID(iid, &IID_IKeyFrameAnimation))
        *out = &animation->keyframe;
    else if (IsEqualGUID(iid, &IID_ICompositionObject))
        *out = &animation->object;
    else if (IsEqualGUID(iid, &IID_IClosable))
        *out = &animation->closable;
    else
        return E_NOINTERFACE;
    retain(animation);
    return S_OK;
}

static HRESULT get_iids(ULONG *count, IID **iids)
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = CoTaskMemAlloc(4 * sizeof(**iids));
    if (!*iids) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IScalarKeyFrameAnimation;
    (*iids)[1] = IID_IKeyFrameAnimation;
    (*iids)[2] = IID_ICompositionObject;
    (*iids)[3] = IID_IClosable;
    *count = 4;
    return S_OK;
}

#define INSPECTABLE(prefix, type, convert) \
static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID iid, void **out) \
{ return query(convert(iface), iid, out); } \
static ULONG WINAPI prefix##_AddRef(type *iface) { return retain(convert(iface)); } \
static ULONG WINAPI prefix##_Release(type *iface) { return release(convert(iface)); } \
static HRESULT WINAPI prefix##_GetIids(type *iface, ULONG *count, IID **iids) \
{ (void)iface; return get_iids(count, iids); } \
static HRESULT WINAPI prefix##_GetRuntimeClassName(type *iface, HSTRING *name) \
{ static const WCHAR value[] = L"Windows.UI.Composition.ScalarKeyFrameAnimation"; \
  (void)iface; if (!name) return E_POINTER; \
  return WindowsCreateString(value, ARRAY_SIZE(value) - 1, name); } \
static HRESULT WINAPI prefix##_GetTrustLevel(type *iface, TrustLevel *level) \
{ (void)iface; if (!level) return E_POINTER; *level = BaseTrust; return S_OK; }

INSPECTABLE(scalar, IScalarKeyFrameAnimation, from_scalar)
INSPECTABLE(keyframe, IKeyFrameAnimation, from_keyframe)
INSPECTABLE(object, ICompositionObject, from_object)
INSPECTABLE(closable, IClosable, from_closable)

static HRESULT WINAPI scalar_InsertKeyFrameWithEasingFunction(IScalarKeyFrameAnimation *iface,
        FLOAT progress, FLOAT value, ICompositionEasingFunction *easing)
{
    struct scalar_animation *animation = from_scalar(iface);
    ICompositionEasingFunction *old = NULL;
    struct scalar_key *keys;
    size_t i;

    if (!isfinite(progress) || progress < 0 || progress > 1 || !isfinite(value))
        return E_INVALIDARG;
    if (easing)
    {
        ILinearEasingFunction *linear = NULL;
        HRESULT hr = ICompositionEasingFunction_QueryInterface(easing,
                &IID_ILinearEasingFunction, (void **)&linear);

        if (FAILED(hr)) return E_NOTIMPL;
        ILinearEasingFunction_Release(linear);
        ICompositionEasingFunction_AddRef(easing);
    }
    AcquireSRWLockExclusive(&animation->lock);
    if (animation->closed)
    {
        ReleaseSRWLockExclusive(&animation->lock);
        if (easing) ICompositionEasingFunction_Release(easing);
        return RO_E_CLOSED;
    }
    for (i = 0; i < animation->count && animation->keys[i].progress < progress; ++i) {}
    if (i < animation->count && animation->keys[i].progress == progress)
        old = animation->keys[i].easing;
    else
    {
        if (animation->count >= (size_t)0x7fffffff
                || animation->count >= (size_t)-1 / sizeof(*keys) - 1
                || !(keys = realloc(animation->keys,
                (animation->count + 1) * sizeof(*keys))))
        {
            ReleaseSRWLockExclusive(&animation->lock);
            if (easing) ICompositionEasingFunction_Release(easing);
            return E_OUTOFMEMORY;
        }
        animation->keys = keys;
        memmove(keys + i + 1, keys + i, (animation->count - i) * sizeof(*keys));
        ++animation->count;
    }
    animation->keys[i] = (struct scalar_key){progress, value, easing};
    ReleaseSRWLockExclusive(&animation->lock);
    if (old) ICompositionEasingFunction_Release(old);
    return S_OK;
}

static HRESULT WINAPI scalar_InsertKeyFrame(IScalarKeyFrameAnimation *iface, FLOAT key, FLOAT value)
{
    return scalar_InsertKeyFrameWithEasingFunction(iface, key, value, NULL);
}

#define PROPERTY(name, type, field, invalid) \
static HRESULT WINAPI keyframe_get_##name(IKeyFrameAnimation *iface, type *out) \
{ struct scalar_animation *a = from_keyframe(iface); if (!out) return E_POINTER; \
  memset(out, 0, sizeof(*out)); AcquireSRWLockShared(&a->lock); \
  if (a->closed) { ReleaseSRWLockShared(&a->lock); return RO_E_CLOSED; } \
  *out = a->field; ReleaseSRWLockShared(&a->lock); return S_OK; } \
static HRESULT WINAPI keyframe_put_##name(IKeyFrameAnimation *iface, type value) \
{ struct scalar_animation *a = from_keyframe(iface); if (invalid) return E_INVALIDARG; \
  AcquireSRWLockExclusive(&a->lock); \
  if (a->closed) { ReleaseSRWLockExclusive(&a->lock); return RO_E_CLOSED; } \
  a->field = value; ReleaseSRWLockExclusive(&a->lock); return S_OK; }

PROPERTY(DelayTime, TimeSpan, delay, value.Duration < 0)
PROPERTY(Duration, TimeSpan, duration, value.Duration <= 0)
PROPERTY(IterationBehavior, AnimationIterationBehavior, iteration, value < 0 || value > 1)
PROPERTY(IterationCount, INT32, iterations, value < 1)
PROPERTY(StopBehavior, AnimationStopBehavior, stop, value < 0 || value > 2)

static HRESULT WINAPI keyframe_get_KeyFrameCount(IKeyFrameAnimation *iface, INT32 *out)
{
    struct scalar_animation *animation = from_keyframe(iface);

    if (!out) return E_POINTER;
    *out = 0;
    AcquireSRWLockShared(&animation->lock);
    if (animation->closed)
    {
        ReleaseSRWLockShared(&animation->lock);
        return RO_E_CLOSED;
    }
    *out = animation->count;
    ReleaseSRWLockShared(&animation->lock);
    return S_OK;
}

static HRESULT WINAPI keyframe_InsertExpressionKeyFrame(IKeyFrameAnimation *iface, FLOAT key,
        HSTRING value)
{
    (void)iface;
    (void)key;
    (void)value;
    return E_NOTIMPL;
}

static HRESULT WINAPI keyframe_InsertExpressionKeyFrameWithEasingFunction(IKeyFrameAnimation *iface,
        FLOAT key, HSTRING value, ICompositionEasingFunction *easing)
{
    (void)iface;
    (void)key;
    (void)value;
    (void)easing;
    return E_NOTIMPL;
}

#define INSPECTABLE_VTABLE(prefix) prefix##_QueryInterface, prefix##_AddRef, prefix##_Release, \
    prefix##_GetIids, prefix##_GetRuntimeClassName, prefix##_GetTrustLevel

static const IScalarKeyFrameAnimationVtbl scalar_vtable =
{
    INSPECTABLE_VTABLE(scalar), scalar_InsertKeyFrame, scalar_InsertKeyFrameWithEasingFunction
};

static const IKeyFrameAnimationVtbl keyframe_vtable =
{
    INSPECTABLE_VTABLE(keyframe),
    keyframe_get_DelayTime, keyframe_put_DelayTime, keyframe_get_Duration,
    keyframe_put_Duration, keyframe_get_IterationBehavior,
    keyframe_put_IterationBehavior, keyframe_get_IterationCount,
    keyframe_put_IterationCount, keyframe_get_KeyFrameCount,
    keyframe_get_StopBehavior, keyframe_put_StopBehavior,
    keyframe_InsertExpressionKeyFrame, keyframe_InsertExpressionKeyFrameWithEasingFunction
};

static HRESULT WINAPI object_get_Compositor(ICompositionObject *iface, ICompositor **out)
{
    struct scalar_animation *animation = from_object(iface);
    IUnknown *owner;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&animation->lock);
    if (animation->closed)
    {
        ReleaseSRWLockShared(&animation->lock);
        return RO_E_CLOSED;
    }
    owner = animation->owner;
    IUnknown_AddRef(owner);
    ReleaseSRWLockShared(&animation->lock);
    hr = IUnknown_QueryInterface(owner, &IID_ICompositor, (void **)out);
    IUnknown_Release(owner);
    return hr;
}

static HRESULT WINAPI object_get_Dispatcher(ICompositionObject *iface,
        __x_ABI_CWindows_CUI_CCore_CICoreDispatcher **out)
{
    (void)iface;
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI object_get_Properties(ICompositionObject *iface,
        ICompositionPropertySet **out)
{
    (void)iface;
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI object_StartAnimation(ICompositionObject *iface, HSTRING name,
        ICompositionAnimation *animation)
{
    (void)iface;
    (void)name;
    (void)animation;
    return E_NOTIMPL;
}

static HRESULT WINAPI object_StopAnimation(ICompositionObject *iface, HSTRING name)
{
    (void)iface;
    (void)name;
    return E_NOTIMPL;
}

static HRESULT WINAPI closable_Close(IClosable *iface)
{
    close_animation(from_closable(iface));
    return S_OK;
}

static const ICompositionObjectVtbl object_vtable =
{
    INSPECTABLE_VTABLE(object), object_get_Compositor, object_get_Dispatcher,
    object_get_Properties, object_StartAnimation, object_StopAnimation
};

static const IClosableVtbl closable_vtable =
{
    INSPECTABLE_VTABLE(closable), closable_Close
};

HRESULT dcomp_scalar_animation_create(IUnknown *owner, IScalarKeyFrameAnimation **out)
{
    struct scalar_animation *animation;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!owner) return E_INVALIDARG;
    if (!(animation = calloc(1, sizeof(*animation)))) return E_OUTOFMEMORY;
    animation->scalar.lpVtbl = &scalar_vtable;
    animation->keyframe.lpVtbl = &keyframe_vtable;
    animation->object.lpVtbl = &object_vtable;
    animation->closable.lpVtbl = &closable_vtable;
    animation->refs = 1;
    animation->duration.Duration = 2500000;
    animation->iterations = 1;
    animation->owner = owner;
    IUnknown_AddRef(owner);
    *out = &animation->scalar;
    return S_OK;
}

/* Normalized sampling requires explicit endpoint keys and supported linear easing. */
HRESULT dcomp_scalar_animation_sample(IScalarKeyFrameAnimation *iface, float progress, float *out)
{
    struct scalar_animation *animation;
    size_t i;

    if (!iface || iface->lpVtbl != &scalar_vtable) return E_INVALIDARG;
    if (!out) return E_POINTER;
    if (!isfinite(progress) || progress < 0 || progress > 1) return E_INVALIDARG;
    animation = from_scalar(iface);
    AcquireSRWLockShared(&animation->lock);
    if (animation->closed)
    {
        ReleaseSRWLockShared(&animation->lock);
        return RO_E_CLOSED;
    }
    if (animation->count < 2 || animation->keys[0].progress != 0
            || animation->keys[animation->count - 1].progress != 1)
    {
        ReleaseSRWLockShared(&animation->lock);
        return E_NOTIMPL;
    }
    for (i = 1; i + 1 < animation->count && animation->keys[i].progress < progress; ++i) {}
    if (!animation->keys[i].easing)
    {
        ReleaseSRWLockShared(&animation->lock);
        return E_NOTIMPL;
    }
    *out = (double)animation->keys[i - 1].value
            + ((double)animation->keys[i].value - animation->keys[i - 1].value)
            * (((double)progress - animation->keys[i - 1].progress)
            / (animation->keys[i].progress - animation->keys[i - 1].progress));
    ReleaseSRWLockShared(&animation->lock);
    return S_OK;
}
