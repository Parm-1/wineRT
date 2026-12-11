/* Queue-bound WinRT compositor and linear easing ownership. */
#define COBJMACROS
#define CONST_VTABLE
#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_System
#include <stdlib.h>
#include <windows.h>
#include <objbase.h>
#include <winstring.h>
#include <activation.h>
#include <windows.ui.composition.h>
#include <windows.system.h>
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

HRESULT WINAPI GetDispatcherQueueForCurrentThread(IDispatcherQueue **out);
HRESULT dcomp_sprite_create(ICompositor *owner, ISpriteVisual **out);
HRESULT dcomp_scalar_animation_create(IUnknown *, IScalarKeyFrameAnimation **);
HRESULT dcomp_color_brush_create(ICompositor *, __x_ABI_CWindows_CUI_CColor,
        ICompositionColorBrush **);
HRESULT dcomp_scoped_batch_create(ICompositor *, IDispatcherQueue *, CompositionBatchTypes,
        ICompositionScopedBatch **);

HRESULT dcomp_sprite_target_create(ICompositor *, HWND, BOOL, IInspectable **);
typedef struct desktop_interop DesktopInterop;
typedef struct desktop_interop_vtbl
{
    HRESULT (WINAPI *QueryInterface)(DesktopInterop *, REFIID, void **);
    ULONG (WINAPI *AddRef)(DesktopInterop *);
    ULONG (WINAPI *Release)(DesktopInterop *);
    HRESULT (WINAPI *CreateDesktopWindowTarget)(DesktopInterop *, HWND, BOOL, IInspectable **);
    HRESULT (WINAPI *EnsureOnThread)(DesktopInterop *, DWORD);
} DesktopInteropVtbl;
struct desktop_interop { const DesktopInteropVtbl *lpVtbl; };
static const IID desktop_interop_iid={0x29e691fa,0x4567,0x4dca,{0xb3,0x19,0xd0,0xf2,0x07,0xeb,0x68,0x07}};

struct compositor
{
    ICompositor iface;
    DesktopInterop desktop;
    DWORD thread_id;
    IClosable closable;
    LONG refs;
    SRWLOCK lock;
    BOOL closed;
    IDispatcherQueue *queue;
};

struct linear_easing
{
    ILinearEasingFunction iface;
    LONG refs;
    ICompositor *owner;
};

static struct compositor *from_compositor(ICompositor *iface)
{
    return CONTAINING_RECORD(iface, struct compositor, iface);
}

static struct compositor *from_closable(IClosable *iface)
{
    return CONTAINING_RECORD(iface, struct compositor, closable);
}

HRESULT dcomp_compositor_get_queue(ICompositor *iface, IDispatcherQueue **out)
{
    struct compositor *compositor = from_compositor(iface);
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&compositor->lock);
    if (compositor->closed) hr = RO_E_CLOSED;
    else
    {
        IDispatcherQueue_AddRef(compositor->queue);
        *out = compositor->queue;
    }
    ReleaseSRWLockShared(&compositor->lock);
    return hr;
}

BOOL dcomp_compositor_is_closed(ICompositor *iface)
{
    struct compositor *compositor = from_compositor(iface);
    BOOL closed;

    AcquireSRWLockShared(&compositor->lock);
    closed = compositor->closed;
    ReleaseSRWLockShared(&compositor->lock);
    return closed;
}

static ULONG compositor_retain(struct compositor *compositor)
{
    return InterlockedIncrement(&compositor->refs);
}

static void compositor_close(struct compositor *compositor)
{
    IDispatcherQueue *queue;

    AcquireSRWLockExclusive(&compositor->lock);
    compositor->closed = TRUE;
    queue = compositor->queue;
    compositor->queue = NULL;
    ReleaseSRWLockExclusive(&compositor->lock);
    if (queue) IDispatcherQueue_Release(queue);
}

static ULONG compositor_release(struct compositor *compositor)
{
    ULONG refs = InterlockedDecrement(&compositor->refs);

    if (!refs)
    {
        compositor_close(compositor);
        free(compositor);
    }
    return refs;
}

static HRESULT compositor_query(struct compositor *compositor, REFIID iid, void **out)
{
    TRACE("compositor %p, iid %s, out %p.\n", compositor, debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_ICompositor))
        *out = &compositor->iface;
    else if (IsEqualGUID(iid, &desktop_interop_iid))
        *out = &compositor->desktop;
    else if (IsEqualGUID(iid, &IID_IClosable))
        *out = &compositor->closable;
    else
        return E_NOINTERFACE;
    compositor_retain(compositor);
    return S_OK;
}

static HRESULT get_iids(ULONG *count, IID **out, const IID *ids, ULONG n)
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    *out = CoTaskMemAlloc(n * sizeof(**out));
    if (!*out) return E_OUTOFMEMORY;
    memcpy(*out, ids, n * sizeof(**out));
    *count = n;
    return S_OK;
}

static HRESULT get_name(HSTRING *out, const WCHAR *name)
{
    if (!out) return E_POINTER;
    return WindowsCreateString(name, lstrlenW(name), out);
}

#define COMPOSITOR_BASE(prefix, type, from) \
static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID iid, void **out) \
{ return compositor_query(from(iface), iid, out); } \
static ULONG WINAPI prefix##_AddRef(type *iface) { return compositor_retain(from(iface)); } \
static ULONG WINAPI prefix##_Release(type *iface) { return compositor_release(from(iface)); } \
static HRESULT WINAPI prefix##_GetIids(type *iface, ULONG *count, IID **out) \
{ IID ids[] = {IID_ICompositor, IID_IClosable}; (void)iface; return get_iids(count, out, ids, 2); } \
static HRESULT WINAPI prefix##_GetRuntimeClassName(type *iface, HSTRING *out) \
{ (void)iface; return get_name(out, L"Windows.UI.Composition.Compositor"); } \
static HRESULT WINAPI prefix##_GetTrustLevel(type *iface, TrustLevel *out) \
{ (void)iface; if (!out) return E_POINTER; *out = BaseTrust; return S_OK; }

COMPOSITOR_BASE(compositor, ICompositor, from_compositor)
COMPOSITOR_BASE(closable, IClosable, from_closable)

#define BASE_VTABLE(prefix) prefix##_QueryInterface, prefix##_AddRef, prefix##_Release, \
    prefix##_GetIids, prefix##_GetRuntimeClassName, prefix##_GetTrustLevel

static HRESULT WINAPI closable_Close(IClosable *iface)
{
    compositor_close(from_closable(iface));
    return S_OK;
}

static const IClosableVtbl closable_vtable = {BASE_VTABLE(closable), closable_Close};

static struct compositor *from_desktop(DesktopInterop *iface)
{ return CONTAINING_RECORD(iface, struct compositor, desktop); }
static HRESULT WINAPI desktop_QueryInterface(DesktopInterop *i,REFIID id,void **out)
{ return compositor_query(from_desktop(i),id,out); }
static ULONG WINAPI desktop_AddRef(DesktopInterop *i) { return compositor_retain(from_desktop(i)); }
static ULONG WINAPI desktop_Release(DesktopInterop *i) { return compositor_release(from_desktop(i)); }
static HRESULT WINAPI desktop_CreateDesktopWindowTarget(DesktopInterop *i,HWND hwnd,BOOL top,IInspectable **out)
{ return dcomp_sprite_target_create(&from_desktop(i)->iface,hwnd,top,out); }
static HRESULT WINAPI desktop_EnsureOnThread(DesktopInterop *i,DWORD thread)
{
    struct compositor *c=from_desktop(i);
    if(dcomp_compositor_is_closed(&c->iface)) return RO_E_CLOSED;
    return thread==c->thread_id?S_OK:E_NOTIMPL;
}
static const DesktopInteropVtbl desktop_vtable={desktop_QueryInterface,desktop_AddRef,desktop_Release,desktop_CreateDesktopWindowTarget,desktop_EnsureOnThread};

static struct linear_easing *from_linear(ILinearEasingFunction *iface)
{
    return CONTAINING_RECORD(iface, struct linear_easing, iface);
}

static HRESULT WINAPI linear_QueryInterface(ILinearEasingFunction *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IInspectable)
            && !IsEqualGUID(iid, &IID_IAgileObject) && !IsEqualGUID(iid, &IID_ILinearEasingFunction)
            && !IsEqualGUID(iid, &IID_ICompositionEasingFunction))
        return E_NOINTERFACE;
    *out = iface;
    InterlockedIncrement(&from_linear(iface)->refs);
    return S_OK;
}

static ULONG WINAPI linear_AddRef(ILinearEasingFunction *iface)
{
    return InterlockedIncrement(&from_linear(iface)->refs);
}

static ULONG WINAPI linear_Release(ILinearEasingFunction *iface)
{
    struct linear_easing *easing = from_linear(iface);
    ULONG refs = InterlockedDecrement(&easing->refs);

    if (!refs)
    {
        ICompositor_Release(easing->owner);
        free(easing);
    }
    return refs;
}

static HRESULT WINAPI linear_GetIids(ILinearEasingFunction *iface, ULONG *count, IID **out)
{
    IID ids[] = {IID_ILinearEasingFunction, IID_ICompositionEasingFunction};
    (void)iface;
    return get_iids(count, out, ids, 2);
}

static HRESULT WINAPI linear_GetRuntimeClassName(ILinearEasingFunction *iface, HSTRING *out)
{
    (void)iface;
    return get_name(out, L"Windows.UI.Composition.LinearEasingFunction");
}

static HRESULT WINAPI linear_GetTrustLevel(ILinearEasingFunction *iface, TrustLevel *out)
{
    (void)iface;
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static const ILinearEasingFunctionVtbl linear_vtable = {BASE_VTABLE(linear)};

static HRESULT WINAPI compositor_CreateScalarKeyFrameAnimation(ICompositor *iface,
        IScalarKeyFrameAnimation **out)
{
    struct compositor *compositor = from_compositor(iface);
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&compositor->lock);
    hr = compositor->closed ? RO_E_CLOSED : dcomp_scalar_animation_create((IUnknown *)iface, out);
    ReleaseSRWLockShared(&compositor->lock);
    return hr;
}

static HRESULT WINAPI compositor_CreateLinearEasingFunction(ICompositor *iface,
        ILinearEasingFunction **out)
{
    struct compositor *compositor = from_compositor(iface);
    struct linear_easing *easing;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&compositor->lock);
    if (compositor->closed)
    {
        ReleaseSRWLockShared(&compositor->lock);
        return RO_E_CLOSED;
    }
    if (!(easing = calloc(1, sizeof(*easing))))
    {
        ReleaseSRWLockShared(&compositor->lock);
        return E_OUTOFMEMORY;
    }
    easing->iface.lpVtbl = &linear_vtable;
    easing->refs = 1;
    easing->owner = iface;
    ICompositor_AddRef(iface);
    ReleaseSRWLockShared(&compositor->lock);
    *out = &easing->iface;
    return S_OK;
}

static HRESULT unsupported(ICompositor *iface, void **out)
{
    struct compositor *compositor = from_compositor(iface);
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&compositor->lock);
    hr = compositor->closed ? RO_E_CLOSED : E_NOTIMPL;
    ReleaseSRWLockShared(&compositor->lock);
    return hr;
}

#define STUB0(name, type) static HRESULT WINAPI compositor_##name(ICompositor *iface, type **out) \
{ TRACE("%s iface %p, out %p.\n", #name, iface, out); return unsupported(iface, (void **)out); }
#define STUB1(name, argtype, type) static HRESULT WINAPI compositor_##name(ICompositor *iface, \
        argtype arg, type **out) \
{ TRACE("%s iface %p, out %p.\n", #name, iface, out); (void)arg; return unsupported(iface, (void **)out); }

STUB0(CreateColorKeyFrameAnimation, IColorKeyFrameAnimation)

static HRESULT WINAPI compositor_CreateColorBrushWithColor(ICompositor *iface,
        __x_ABI_CWindows_CUI_CColor color, ICompositionColorBrush **out)
{
    struct compositor *compositor = from_compositor(iface);
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&compositor->lock);
    hr = compositor->closed ? RO_E_CLOSED : dcomp_color_brush_create(iface, color, out);
    ReleaseSRWLockShared(&compositor->lock);
    return hr;
}

static HRESULT WINAPI compositor_CreateColorBrush(ICompositor *iface, ICompositionColorBrush **out)
{
    const __x_ABI_CWindows_CUI_CColor transparent = {0, 0, 0, 0};

    return compositor_CreateColorBrushWithColor(iface, transparent, out);
}

STUB0(CreateContainerVisual, IContainerVisual)

static HRESULT WINAPI compositor_CreateCubicBezierEasingFunction(ICompositor *iface,
        __x_ABI_CWindows_CFoundation_CNumerics_CVector2 a,
        __x_ABI_CWindows_CFoundation_CNumerics_CVector2 b, ICubicBezierEasingFunction **out)
{
    (void)a;
    (void)b;
    return unsupported(iface, (void **)out);
}

STUB1(CreateEffectFactory, __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect *,
        ICompositionEffectFactory)

static HRESULT WINAPI compositor_CreateEffectFactoryWithProperties(ICompositor *iface,
        __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect *effect,
        __FIIterable_1_HSTRING *properties, ICompositionEffectFactory **out)
{
    (void)effect;
    (void)properties;
    return unsupported(iface, (void **)out);
}

STUB0(CreateExpressionAnimation, IExpressionAnimation)
STUB1(CreateExpressionAnimationWithExpression, HSTRING, IExpressionAnimation)
STUB0(CreateInsetClip, IInsetClip)

static HRESULT WINAPI compositor_CreateInsetClipWithInsets(ICompositor *iface, FLOAT left,
        FLOAT top, FLOAT right, FLOAT bottom, IInsetClip **out)
{
    (void)left;
    (void)top;
    (void)right;
    (void)bottom;
    return unsupported(iface, (void **)out);
}

STUB0(CreatePropertySet, ICompositionPropertySet)
STUB0(CreateQuaternionKeyFrameAnimation, IQuaternionKeyFrameAnimation)

static HRESULT WINAPI compositor_CreateScopedBatch(ICompositor *iface, CompositionBatchTypes type,
        ICompositionScopedBatch **out)
{
    struct compositor *compositor = from_compositor(iface);
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&compositor->lock);
    hr = compositor->closed ? RO_E_CLOSED
            : dcomp_scoped_batch_create(iface, compositor->queue, type, out);
    ReleaseSRWLockShared(&compositor->lock);
    return hr;
}

static HRESULT WINAPI compositor_CreateSpriteVisual(ICompositor *iface, ISpriteVisual **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (dcomp_compositor_is_closed(iface)) return RO_E_CLOSED;
    return dcomp_sprite_create(iface, out);
}
STUB0(CreateSurfaceBrush, ICompositionSurfaceBrush)
STUB1(CreateSurfaceBrushWithSurface, ICompositionSurface *, ICompositionSurfaceBrush)
STUB0(CreateTargetForCurrentView, ICompositionTarget)
STUB0(CreateVector2KeyFrameAnimation, IVector2KeyFrameAnimation)
STUB0(CreateVector3KeyFrameAnimation, IVector3KeyFrameAnimation)
STUB0(CreateVector4KeyFrameAnimation, IVector4KeyFrameAnimation)
STUB1(GetCommitBatch, CompositionBatchTypes, ICompositionCommitBatch)

static const ICompositorVtbl compositor_vtable =
{
    BASE_VTABLE(compositor), compositor_CreateColorKeyFrameAnimation, compositor_CreateColorBrush,
    compositor_CreateColorBrushWithColor, compositor_CreateContainerVisual,
    compositor_CreateCubicBezierEasingFunction, compositor_CreateEffectFactory,
    compositor_CreateEffectFactoryWithProperties, compositor_CreateExpressionAnimation,
    compositor_CreateExpressionAnimationWithExpression, compositor_CreateInsetClip,
    compositor_CreateInsetClipWithInsets, compositor_CreateLinearEasingFunction,
    compositor_CreatePropertySet, compositor_CreateQuaternionKeyFrameAnimation,
    compositor_CreateScalarKeyFrameAnimation, compositor_CreateScopedBatch,
    compositor_CreateSpriteVisual, compositor_CreateSurfaceBrush,
    compositor_CreateSurfaceBrushWithSurface, compositor_CreateTargetForCurrentView,
    compositor_CreateVector2KeyFrameAnimation, compositor_CreateVector3KeyFrameAnimation,
    compositor_CreateVector4KeyFrameAnimation, compositor_GetCommitBatch
};

struct compositor_factory_supports_switcher;

struct compositor_factory_supports_switcher_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct compositor_factory_supports_switcher *, REFIID, void **);
    ULONG (WINAPI *AddRef)(struct compositor_factory_supports_switcher *);
    ULONG (WINAPI *Release)(struct compositor_factory_supports_switcher *);
    HRESULT (WINAPI *GetIids)(struct compositor_factory_supports_switcher *, ULONG *, IID **);
    HRESULT (WINAPI *GetRuntimeClassName)(struct compositor_factory_supports_switcher *, HSTRING *);
    HRESULT (WINAPI *GetTrustLevel)(struct compositor_factory_supports_switcher *, TrustLevel *);
    HRESULT (WINAPI *get_SupportsSwitcher)(struct compositor_factory_supports_switcher *, boolean *);
};

struct compositor_factory_supports_switcher
{
    const struct compositor_factory_supports_switcher_vtbl *lpVtbl;
};

struct compositor_factory
{
    IActivationFactory activation;
    struct compositor_factory_supports_switcher switcher;
};

static LONG factory_refs = 1;
static const IID activation_factory_iid = {0x35, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const IID compositor_factory_supports_switcher_iid =
        {0xa4b0a797, 0x3753, 0x41ea, {0x98, 0xfc, 0xdd, 0xf4, 0x84, 0xf0, 0xd7, 0xda}};

static struct compositor_factory *factory_from_activation(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct compositor_factory, activation);
}

static struct compositor_factory *factory_from_switcher(
        struct compositor_factory_supports_switcher *iface)
{
    return CONTAINING_RECORD(iface, struct compositor_factory, switcher);
}

static ULONG factory_retain(struct compositor_factory *factory)
{
    (void)factory;
    return InterlockedIncrement(&factory_refs);
}

static ULONG factory_release(struct compositor_factory *factory)
{
    (void)factory;
    return InterlockedDecrement(&factory_refs);
}

static HRESULT factory_query(struct compositor_factory *factory, REFIID iid, void **out)
{
    TRACE("factory %p, iid %s, out %p.\n", factory, debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject)
            || IsEqualGUID(iid, &activation_factory_iid))
        *out = &factory->activation;
    else if (IsEqualGUID(iid, &compositor_factory_supports_switcher_iid))
        *out = &factory->switcher;
    else
        return E_NOINTERFACE;
    factory_retain(factory);
    return S_OK;
}

static HRESULT WINAPI factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    return factory_query(factory_from_activation(iface), iid, out);
}

static ULONG WINAPI factory_AddRef(IActivationFactory *iface)
{
    return factory_retain(factory_from_activation(iface));
}

static ULONG WINAPI factory_Release(IActivationFactory *iface)
{
    return factory_release(factory_from_activation(iface));
}

static HRESULT WINAPI factory_GetIids(IActivationFactory *iface, ULONG *count, IID **out)
{
    (void)iface;
    return get_iids(count, out, &activation_factory_iid, 1);
}

static HRESULT WINAPI factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *out)
{
    (void)iface;
    return get_name(out, L"Windows.UI.Composition.Compositor");
}

static HRESULT WINAPI factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *out)
{
    (void)iface;
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance(IActivationFactory *iface, IInspectable **out)
{
    IDispatcherQueue *queue = NULL;
    struct compositor *compositor;
    HRESULT hr;

    TRACE("factory %p, out %p.\n", iface, out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = GetDispatcherQueueForCurrentThread(&queue))) return hr;
    if (!queue) return E_ACCESSDENIED;
    if (!(compositor = calloc(1, sizeof(*compositor))))
    {
        IDispatcherQueue_Release(queue);
        return E_OUTOFMEMORY;
    }
    compositor->iface.lpVtbl = &compositor_vtable;
    compositor->closable.lpVtbl = &closable_vtable;
    compositor->desktop.lpVtbl = &desktop_vtable;
    compositor->thread_id = GetCurrentThreadId();
    compositor->refs = 1;
    compositor->queue = queue;
    *out = (IInspectable *)&compositor->iface;
    return S_OK;
}

static const IActivationFactoryVtbl factory_vtable =
{
    BASE_VTABLE(factory), factory_ActivateInstance
};

static HRESULT WINAPI switcher_QueryInterface(struct compositor_factory_supports_switcher *iface,
        REFIID iid, void **out)
{
    return factory_query(factory_from_switcher(iface), iid, out);
}

static ULONG WINAPI switcher_AddRef(struct compositor_factory_supports_switcher *iface)
{
    return factory_retain(factory_from_switcher(iface));
}

static ULONG WINAPI switcher_Release(struct compositor_factory_supports_switcher *iface)
{
    return factory_release(factory_from_switcher(iface));
}

static HRESULT WINAPI switcher_GetIids(struct compositor_factory_supports_switcher *iface,
        ULONG *count, IID **out)
{
    (void)iface;
    return get_iids(count, out, &activation_factory_iid, 1);
}

static HRESULT WINAPI switcher_GetRuntimeClassName(
        struct compositor_factory_supports_switcher *iface, HSTRING *out)
{
    (void)iface;
    return get_name(out, L"Windows.UI.Composition.Compositor");
}

static HRESULT WINAPI switcher_GetTrustLevel(struct compositor_factory_supports_switcher *iface,
        TrustLevel *out)
{
    (void)iface;
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI switcher_get_SupportsSwitcher(
        struct compositor_factory_supports_switcher *iface, boolean *value)
{
    TRACE("factory %p, value %p.\n", factory_from_switcher(iface), value);
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static const struct compositor_factory_supports_switcher_vtbl switcher_vtable =
{
    switcher_QueryInterface, switcher_AddRef, switcher_Release, switcher_GetIids,
    switcher_GetRuntimeClassName, switcher_GetTrustLevel, switcher_get_SupportsSwitcher
};

static struct compositor_factory factory =
{
    {&factory_vtable},
    {&switcher_vtable}
};

HRESULT dcomp_compositor_get_factory(IActivationFactory **out)
{
    if (!out) return E_POINTER;
    *out = &factory.activation;
    IActivationFactory_AddRef(&factory.activation);
    return S_OK;
}
