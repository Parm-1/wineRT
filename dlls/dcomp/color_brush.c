/* Solid-color WinRT brush state and composition-object ownership. */
#define COBJMACROS
#define CONST_VTABLE
#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_Foundation
#include <stdlib.h>
#include <windows.h>
#include <objbase.h>
#include <winstring.h>
#include <windows.ui.composition.h>

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013)
#endif

typedef __x_ABI_CWindows_CUI_CColor Color;
BOOL dcomp_compositor_is_closed(ICompositor *iface);
void dcomp_sprite_invalidate(ICompositor *owner);
struct color_brush
{
    ICompositionColorBrush color_iface;
    ICompositionBrush brush_iface;
    ICompositionObject object_iface;
    IClosable closable_iface;
    LONG refs;
    SRWLOCK lock;
    BOOL closed;
    Color color;
    ICompositor *owner;
};
static struct color_brush *from_color(ICompositionColorBrush *iface)
{ return CONTAINING_RECORD(iface, struct color_brush, color_iface); }
static struct color_brush *from_brush(ICompositionBrush *iface)
{ return CONTAINING_RECORD(iface, struct color_brush, brush_iface); }
static struct color_brush *from_object(ICompositionObject *iface)
{ return CONTAINING_RECORD(iface, struct color_brush, object_iface); }
static struct color_brush *from_closable(IClosable *iface)
{ return CONTAINING_RECORD(iface, struct color_brush, closable_iface); }
/* Caller holds the brush lock and therefore a stable owner reference. */
static BOOL is_closed(struct color_brush *brush)
{ return brush->closed || dcomp_compositor_is_closed(brush->owner); }
static void close_brush(struct color_brush *brush)
{
    ICompositor *owner;

    AcquireSRWLockExclusive(&brush->lock);
    brush->closed = TRUE;
    owner = brush->owner;
    brush->owner = NULL;
    ReleaseSRWLockExclusive(&brush->lock);
    if (owner) ICompositor_Release(owner);
}
static ULONG retain(struct color_brush *brush)
{ return InterlockedIncrement(&brush->refs); }
static ULONG release(struct color_brush *brush)
{
    ULONG refs = InterlockedDecrement(&brush->refs);

    if (!refs)
    {
        close_brush(brush);
        free(brush);
    }
    return refs;
}
static HRESULT query(struct color_brush *brush, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_ICompositionColorBrush))
        *out = &brush->color_iface;
    else if (IsEqualGUID(iid, &IID_ICompositionBrush))
        *out = &brush->brush_iface;
    else if (IsEqualGUID(iid, &IID_ICompositionObject))
        *out = &brush->object_iface;
    else if (IsEqualGUID(iid, &IID_IClosable))
        *out = &brush->closable_iface;
    else
        return E_NOINTERFACE;
    retain(brush);
    return S_OK;
}
static HRESULT get_iids(ULONG *count, IID **out)
{
    IID ids[] = {IID_ICompositionColorBrush, IID_ICompositionBrush, IID_ICompositionObject, IID_IClosable};

    if (!count || !out) return E_POINTER;
    *count = 0;
    *out = CoTaskMemAlloc(sizeof(ids));
    if (!*out) return E_OUTOFMEMORY;
    memcpy(*out, ids, sizeof(ids));
    *count = ARRAY_SIZE(ids);
    return S_OK;
}
#define INSPECTABLE(prefix, type, from) \
static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID iid, void **out) \
{ return query(from(iface), iid, out); } \
static ULONG WINAPI prefix##_AddRef(type *iface) { return retain(from(iface)); } \
static ULONG WINAPI prefix##_Release(type *iface) { return release(from(iface)); } \
static HRESULT WINAPI prefix##_GetIids(type *iface, ULONG *count, IID **out) \
{ (void)iface; return get_iids(count, out); } \
static HRESULT WINAPI prefix##_GetRuntimeClassName(type *iface, HSTRING *out) \
{ static const WCHAR name[] = L"Windows.UI.Composition.CompositionColorBrush"; \
  (void)iface; if (!out) return E_POINTER; return WindowsCreateString(name, ARRAY_SIZE(name) - 1, out); } \
static HRESULT WINAPI prefix##_GetTrustLevel(type *iface, TrustLevel *out) \
{ (void)iface; if (!out) return E_POINTER; *out = BaseTrust; return S_OK; }
INSPECTABLE(color, ICompositionColorBrush, from_color)
INSPECTABLE(brush, ICompositionBrush, from_brush)
INSPECTABLE(object, ICompositionObject, from_object)
INSPECTABLE(closable, IClosable, from_closable)
static HRESULT WINAPI color_get_Color(ICompositionColorBrush *iface, Color *out)
{
    struct color_brush *brush = from_color(iface);
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    memset(out, 0, sizeof(*out));
    AcquireSRWLockShared(&brush->lock);
    if (is_closed(brush))
        hr = RO_E_CLOSED;
    else
        *out = brush->color;
    ReleaseSRWLockShared(&brush->lock);
    return hr;
}
static HRESULT WINAPI color_put_Color(ICompositionColorBrush *iface, Color value)
{
    struct color_brush *brush = from_color(iface);
    ICompositor *owner = NULL;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&brush->lock);
    if (is_closed(brush))
        hr = RO_E_CLOSED;
    else
    {
        brush->color = value;
        owner = brush->owner;
        ICompositor_AddRef(owner);
    }
    ReleaseSRWLockExclusive(&brush->lock);
    if (owner)
    {
        dcomp_sprite_invalidate(owner);
        ICompositor_Release(owner);
    }
    return hr;
}
static HRESULT WINAPI object_get_Compositor(ICompositionObject *iface, ICompositor **out)
{
    struct color_brush *brush = from_object(iface);
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&brush->lock);
    if (is_closed(brush))
        hr = RO_E_CLOSED;
    else
    {
        *out = brush->owner;
        ICompositor_AddRef(*out);
    }
    ReleaseSRWLockShared(&brush->lock);
    return hr;
}
static HRESULT unsupported(struct color_brush *brush)
{
    HRESULT hr;

    AcquireSRWLockShared(&brush->lock);
    hr = is_closed(brush) ? RO_E_CLOSED : E_NOTIMPL;
    ReleaseSRWLockShared(&brush->lock);
    return hr;
}
static HRESULT WINAPI object_get_Dispatcher(ICompositionObject *iface,
        __x_ABI_CWindows_CUI_CCore_CICoreDispatcher **out)
{ if (!out) return E_POINTER; *out = NULL; return unsupported(from_object(iface)); }
static HRESULT WINAPI object_get_Properties(ICompositionObject *iface, ICompositionPropertySet **out)
{ if (!out) return E_POINTER; *out = NULL; return unsupported(from_object(iface)); }
static HRESULT WINAPI object_StartAnimation(ICompositionObject *iface, HSTRING name,
        ICompositionAnimation *animation)
{ (void)name; (void)animation; return unsupported(from_object(iface)); }
static HRESULT WINAPI object_StopAnimation(ICompositionObject *iface, HSTRING name)
{ (void)name; return unsupported(from_object(iface)); }
static HRESULT WINAPI closable_Close(IClosable *iface)
{ close_brush(from_closable(iface)); return S_OK; }
#define BASE(prefix) prefix##_QueryInterface, prefix##_AddRef, prefix##_Release, \
    prefix##_GetIids, prefix##_GetRuntimeClassName, prefix##_GetTrustLevel
static const ICompositionColorBrushVtbl color_vtable =
{ BASE(color), color_get_Color, color_put_Color };
static const ICompositionBrushVtbl brush_vtable = {BASE(brush)};
static const ICompositionObjectVtbl object_vtable =
{ BASE(object), object_get_Compositor, object_get_Dispatcher, object_get_Properties,
        object_StartAnimation, object_StopAnimation };
static const IClosableVtbl closable_vtable = {BASE(closable), closable_Close};
HRESULT dcomp_color_brush_create(ICompositor *owner, Color color, ICompositionColorBrush **out)
{
    struct color_brush *brush;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!owner) return E_INVALIDARG;
    if (!(brush = calloc(1, sizeof(*brush)))) return E_OUTOFMEMORY;
    brush->color_iface.lpVtbl = &color_vtable;
    brush->brush_iface.lpVtbl = &brush_vtable;
    brush->object_iface.lpVtbl = &object_vtable;
    brush->closable_iface.lpVtbl = &closable_vtable;
    brush->refs = 1;
    brush->color = color;
    brush->owner = owner;
    ICompositor_AddRef(owner);
    *out = &brush->color_iface;
    return S_OK;
}
