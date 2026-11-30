/* WinRT solid-color sprites connected to public DirectComposition targets. */
#define COBJMACROS
#define CONST_VTABLE
#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_System
#include <stdlib.h>
#include <math.h>
#include <windows.h>
#include <objbase.h>
#include <winstring.h>
#include <windows.ui.composition.h>
#include <windows.system.h>
#include <d3d11.h>
#include <dcomp.h>
#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

typedef __x_ABI_CWindows_CUI_CColor Color;
typedef __x_ABI_CWindows_CFoundation_CNumerics_CVector2 Vec2;
typedef __x_ABI_CWindows_CFoundation_CNumerics_CVector3 Vec3;
typedef __x_ABI_CWindows_CFoundation_CNumerics_CQuaternion Quat;
typedef __x_ABI_CWindows_CFoundation_CNumerics_CMatrix4x4 Mat4;
BOOL dcomp_compositor_is_closed(ICompositor *);
HRESULT dcomp_compositor_get_queue(ICompositor *, IDispatcherQueue **);
HRESULT WINAPI DCompositionCreateDevice3(IUnknown *, REFIID, void **);
HRESULT WINAPI dcomp_open_shared_resource(IDCompositionDesktopDevice *, HANDLE, REFGUID, void **);
void dcomp_sprite_invalidate(ICompositor *);
HRESULT dcomp_sprite_set_layout(IDCompositionVisual2 *, const D2D_MATRIX_3X2_F *,
        float, float, float, float, float, float, float, float);

static SRWLOCK graph_lock;
struct sprite
{
    ISpriteVisual iface;
    IVisual visual;
    IVisual2 visual2;
    IContainerVisual container;
    ICompositionObject object;
    IClosable closable;
    IVisualCollection children;
    LONG refs;
    BOOL closed;
    ICompositor *owner;
    ICompositionBrush *brush;
    Vec2 size, anchor;
    Vec2 relative_size;
    Vec3 offset, scale, center;
    Vec3 relative_offset;
    struct sprite *transform_parent, *next;
    FLOAT opacity;
    boolean visible;
};
struct sprite_target
{
    ICompositionTarget iface;
    IClosable closable;
    IDispatcherQueueHandler work;
    LONG refs;
    BOOL closed, queued;
    SRWLOCK render_lock;
    struct sprite_target *next;
    ICompositor *owner;
    IDispatcherQueue *queue;
    struct sprite *root;
    ID3D11Device *d3d;
    ID3D11DeviceContext *context;
    IDCompositionDesktopDevice *device;
    IDCompositionTarget *target;
    IDCompositionVisual2 *visual;
    IDCompositionSurface *surface;
};
static struct sprite_target *targets;
static struct sprite *sprites;
static const IVisualVtbl visual_vtable;
static const IID desktop_device_iid={0x5f4633fe,0x1e08,0x4cb8,{0x8c,0x75,0xce,0x24,0x33,0x3f,0x56,0x02}};
static const IID texture_iid={0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};
static const IID surface_iid={0xcafcb56c,0x6ac3,0x4889,{0xbf,0x47,0x9e,0x23,0xbb,0xd2,0x60,0xec}};

#define FROM(name,type,field) static struct sprite *name(type *iface) { return CONTAINING_RECORD(iface,struct sprite,field); }
FROM(from_sprite,ISpriteVisual,iface)
FROM(from_visual,IVisual,visual)
FROM(from_visual2,IVisual2,visual2)
FROM(from_container,IContainerVisual,container)
FROM(from_object,ICompositionObject,object)
FROM(from_close,IClosable,closable)
FROM(from_children,IVisualCollection,children)
static BOOL sprite_closed(struct sprite *s) { return s->closed || dcomp_compositor_is_closed(s->owner); }
static ULONG sprite_retain(struct sprite *s)
{
    ULONG refs;
    AcquireSRWLockExclusive(&graph_lock); refs=++s->refs; ReleaseSRWLockExclusive(&graph_lock);
    return refs;
}
static ULONG sprite_release(struct sprite *s)
{
    struct sprite **entry, *other;
    ULONG refs;
    AcquireSRWLockExclusive(&graph_lock);
    refs=--s->refs;
    if(!refs)
    {
        for(entry=&sprites;*entry && *entry!=s;entry=&(*entry)->next) {}
        if(*entry) *entry=s->next;
        for(other=sprites;other;other=other->next)
            if(other->transform_parent==s) other->transform_parent=NULL;
    }
    ReleaseSRWLockExclusive(&graph_lock);
    if(!refs)
    {
        dcomp_sprite_invalidate(s->owner);
        if(s->brush) ICompositionBrush_Release(s->brush);
        ICompositor_Release(s->owner);
        free(s);
    }
    return refs;
}
static HRESULT sprite_query(struct sprite *s,REFIID iid,void **out)
{
    if(!out) return E_POINTER;
    *out=NULL;
    if(IsEqualGUID(iid,&IID_IUnknown)||IsEqualGUID(iid,&IID_IInspectable)||IsEqualGUID(iid,&IID_IAgileObject)||IsEqualGUID(iid,&IID_ISpriteVisual)) *out=&s->iface;
    else if(IsEqualGUID(iid,&IID_IVisual)) *out=&s->visual;
    else if(IsEqualGUID(iid,&IID_IVisual2)) *out=&s->visual2;
    else if(IsEqualGUID(iid,&IID_IContainerVisual)) *out=&s->container;
    else if(IsEqualGUID(iid,&IID_ICompositionObject)) *out=&s->object;
    else if(IsEqualGUID(iid,&IID_IClosable)) *out=&s->closable;
    else { TRACE("sprite %p rejects IID %s\n", s, debugstr_guid(iid)); return E_NOINTERFACE; }
    sprite_retain(s); return S_OK;
}
static HRESULT sprite_iids(ULONG *count,IID **out)
{
    static const IID *ids[]={&IID_ISpriteVisual,&IID_IVisual,&IID_IVisual2,&IID_IContainerVisual,&IID_ICompositionObject,&IID_IClosable};
    UINT i;
    if(!count||!out) return E_POINTER;
    *count=0; *out=CoTaskMemAlloc(sizeof(IID)*ARRAY_SIZE(ids));
    if(!*out) return E_OUTOFMEMORY;
    for(i=0;i<ARRAY_SIZE(ids);i++) (*out)[i]=*ids[i];
    *count=ARRAY_SIZE(ids); return S_OK;
}
#define BASE_IMPL(prefix,type,from) \
static HRESULT WINAPI prefix##_QueryInterface(type *i,REFIID id,void **o) { return sprite_query(from(i),id,o); } \
static ULONG WINAPI prefix##_AddRef(type *i) { return sprite_retain(from(i)); } \
static ULONG WINAPI prefix##_Release(type *i) { return sprite_release(from(i)); } \
static HRESULT WINAPI prefix##_GetIids(type *i,ULONG *n,IID **o) { (void)i; return sprite_iids(n,o); } \
static HRESULT WINAPI prefix##_GetRuntimeClassName(type *i,HSTRING *o) { const WCHAR *n=L"Windows.UI.Composition.SpriteVisual"; (void)i; if(!o) return E_POINTER; return WindowsCreateString(n,lstrlenW(n),o); } \
static HRESULT WINAPI prefix##_GetTrustLevel(type *i,TrustLevel *o) { (void)i; if(!o) return E_POINTER; *o=BaseTrust; return S_OK; }
#define BASE(p) p##_QueryInterface,p##_AddRef,p##_Release,p##_GetIids,p##_GetRuntimeClassName,p##_GetTrustLevel
BASE_IMPL(sprite,ISpriteVisual,from_sprite)
BASE_IMPL(visual,IVisual,from_visual)
BASE_IMPL(visual2,IVisual2,from_visual2)
BASE_IMPL(container,IContainerVisual,from_container)
BASE_IMPL(object,ICompositionObject,from_object)
BASE_IMPL(close,IClosable,from_close)

#define PROPERTY_OBSERVED(name,type,field,trace) \
static HRESULT WINAPI visual_get_##name(IVisual *i,type *o) \
{ struct sprite *s=from_visual(i); HRESULT hr=S_OK; if(!o) return E_POINTER; memset(o,0,sizeof(*o)); AcquireSRWLockShared(&graph_lock); if(sprite_closed(s)) hr=RO_E_CLOSED; else *o=s->field; ReleaseSRWLockShared(&graph_lock); return hr; } \
static HRESULT WINAPI visual_put_##name(IVisual *i,type v) \
{ struct sprite *s=from_visual(i); AcquireSRWLockExclusive(&graph_lock); if(sprite_closed(s)) { ReleaseSRWLockExclusive(&graph_lock); return RO_E_CLOSED; } s->field=v; ReleaseSRWLockExclusive(&graph_lock); trace; dcomp_sprite_invalidate(s->owner); return S_OK; }
#define PROPERTY(name,type,field) PROPERTY_OBSERVED(name,type,field,(void)0)
PROPERTY(AnchorPoint,Vec2,anchor)
PROPERTY(CenterPoint,Vec3,center)
PROPERTY(IsVisible,boolean,visible)
PROPERTY(Offset,Vec3,offset)
PROPERTY(Scale,Vec3,scale)
PROPERTY_OBSERVED(Size,Vec2,size,TRACE("sprite visual %p set size %.4g,%.4g.\n", i, v.X, v.Y))
#define RELATIVE_PROPERTY(name,type,field,trace) \
static HRESULT WINAPI visual2_get_##name(IVisual2 *i,type *o) \
{ struct sprite *s=from_visual2(i); HRESULT hr=S_OK; if(!o) return E_POINTER; memset(o,0,sizeof(*o)); AcquireSRWLockShared(&graph_lock); if(sprite_closed(s)) hr=RO_E_CLOSED; else *o=s->field; ReleaseSRWLockShared(&graph_lock); return hr; } \
static HRESULT WINAPI visual2_put_##name(IVisual2 *i,type v) \
{ struct sprite *s=from_visual2(i); AcquireSRWLockExclusive(&graph_lock); if(sprite_closed(s)) { ReleaseSRWLockExclusive(&graph_lock); return RO_E_CLOSED; } s->field=v; ReleaseSRWLockExclusive(&graph_lock); trace; dcomp_sprite_invalidate(s->owner); return S_OK; }
RELATIVE_PROPERTY(RelativeOffsetAdjustment,Vec3,relative_offset,(void)0)
RELATIVE_PROPERTY(RelativeSizeAdjustment,Vec2,relative_size,
        TRACE("sprite visual %p set relative size %.4g,%.4g.\n", &s->visual, v.X, v.Y))
static HRESULT WINAPI visual2_get_ParentForTransform(IVisual2 *i,IVisual **out)
{
    struct sprite *s=from_visual2(i); HRESULT hr=S_OK;
    if(!out) return E_POINTER; *out=NULL;
    AcquireSRWLockExclusive(&graph_lock);
    if(sprite_closed(s)) hr=RO_E_CLOSED;
    else if(s->transform_parent)
    {
        ++s->transform_parent->refs;
        *out=&s->transform_parent->visual;
    }
    ReleaseSRWLockExclusive(&graph_lock); return hr;
}
static HRESULT WINAPI visual2_put_ParentForTransform(IVisual2 *i,IVisual *value)
{
    struct sprite *s=from_visual2(i), *parent=NULL; HRESULT hr=S_OK;
    if(value)
    {
        if(value->lpVtbl!=&visual_vtable) return E_NOTIMPL;
        parent=from_visual(value);
    }
    AcquireSRWLockExclusive(&graph_lock);
    if(sprite_closed(s)) hr=RO_E_CLOSED;
    else if(parent && parent->owner!=s->owner) hr=E_ACCESSDENIED;
    else s->transform_parent=parent;
    ReleaseSRWLockExclusive(&graph_lock);
    if(SUCCEEDED(hr)) dcomp_sprite_invalidate(s->owner);
    return hr;
}
static HRESULT WINAPI visual_get_Opacity(IVisual *i,FLOAT *out)
{
    struct sprite *s=from_visual(i); HRESULT hr=S_OK;
    if(!out) return E_POINTER; *out=0;
    AcquireSRWLockShared(&graph_lock); if(sprite_closed(s)) hr=RO_E_CLOSED; else *out=s->opacity; ReleaseSRWLockShared(&graph_lock); return hr;
}
static HRESULT WINAPI visual_put_Opacity(IVisual *i,FLOAT value)
{
    struct sprite *s=from_visual(i);
    if(!isfinite(value)) return E_INVALIDARG;
    AcquireSRWLockExclusive(&graph_lock);
    if(sprite_closed(s)) { ReleaseSRWLockExclusive(&graph_lock); return RO_E_CLOSED; }
    s->opacity=value<0?0:value>1?1:value;
    ReleaseSRWLockExclusive(&graph_lock);
    TRACE("sprite visual %p set opacity input %.4g.\n", i, value);
    dcomp_sprite_invalidate(s->owner); return S_OK;
}
static HRESULT unsupported_sprite(struct sprite *s)
{
    HRESULT hr; AcquireSRWLockShared(&graph_lock); hr=sprite_closed(s)?RO_E_CLOSED:E_NOTIMPL; ReleaseSRWLockShared(&graph_lock); return hr;
}
#define DEFAULT_PROPERTY(name,type,init) \
static HRESULT WINAPI visual_get_##name(IVisual *i,type *out) \
{ type value=init; HRESULT hr=unsupported_sprite(from_visual(i)); if(!out) return E_POINTER; memset(out,0,sizeof(*out)); if(hr==RO_E_CLOSED) return hr; *out=value; return S_OK; } \
static HRESULT WINAPI visual_put_##name(IVisual *i,type value) \
{ type def=init; HRESULT hr=unsupported_sprite(from_visual(i)); if(hr==RO_E_CLOSED) return hr; return memcmp(&value,&def,sizeof(value))?E_NOTIMPL:S_OK; }
DEFAULT_PROPERTY(BackfaceVisibility,CompositionBackfaceVisibility,0)
DEFAULT_PROPERTY(BorderMode,CompositionBorderMode,0)
DEFAULT_PROPERTY(CompositeMode,CompositionCompositeMode,0)
DEFAULT_PROPERTY(RotationAngle,FLOAT,0)
DEFAULT_PROPERTY(RotationAngleInDegrees,FLOAT,0)
static const Quat identity_quat={0,0,0,1};
static const Vec3 default_axis={0,0,1};
static const Mat4 identity_matrix={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
DEFAULT_PROPERTY(Orientation,Quat,identity_quat)
DEFAULT_PROPERTY(RotationAxis,Vec3,default_axis)
DEFAULT_PROPERTY(TransformMatrix,Mat4,identity_matrix)
static HRESULT WINAPI visual_get_Clip(IVisual *i,ICompositionClip **o)
{ HRESULT hr=unsupported_sprite(from_visual(i)); if(!o) return E_POINTER; *o=NULL; return hr==RO_E_CLOSED?hr:S_OK; }
static HRESULT WINAPI visual_put_Clip(IVisual *i,ICompositionClip *v)
{ HRESULT hr=unsupported_sprite(from_visual(i)); return hr==RO_E_CLOSED?hr:v?E_NOTIMPL:S_OK; }
static HRESULT WINAPI visual_get_Parent(IVisual *i,IContainerVisual **o)
{ HRESULT hr=unsupported_sprite(from_visual(i)); if(!o) return E_POINTER; *o=NULL; return hr==RO_E_CLOSED?hr:S_OK; }
static HRESULT WINAPI sprite_get_Brush(ISpriteVisual *i,ICompositionBrush **out)
{
    struct sprite *s=from_sprite(i); HRESULT hr=S_OK;
    if(!out) return E_POINTER; *out=NULL;
    AcquireSRWLockShared(&graph_lock);
    if(sprite_closed(s)) hr=RO_E_CLOSED;
    else if((*out=s->brush)) ICompositionBrush_AddRef(*out);
    ReleaseSRWLockShared(&graph_lock); return hr;
}
static HRESULT WINAPI sprite_put_Brush(ISpriteVisual *i,ICompositionBrush *brush)
{
    struct sprite *s=from_sprite(i);
    ICompositionObject *object=NULL; ICompositor *owner=NULL;
    ICompositionColorBrush *color=NULL; ICompositionBrush *old; Color value;
    HRESULT hr=S_OK;
    if(brush)
    {
        hr=ICompositionBrush_QueryInterface(brush,&IID_ICompositionObject,(void **)&object);
        if(SUCCEEDED(hr)) hr=ICompositionObject_get_Compositor(object,&owner);
        if(SUCCEEDED(hr) && owner!=s->owner) hr=E_ACCESSDENIED;
        if(SUCCEEDED(hr)) hr=ICompositionBrush_QueryInterface(brush,&IID_ICompositionColorBrush,(void **)&color);
        if(SUCCEEDED(hr)) hr=ICompositionColorBrush_get_Color(color,&value);
        if(color) ICompositionColorBrush_Release(color);
        if(owner) ICompositor_Release(owner);
        if(object) ICompositionObject_Release(object);
        if(FAILED(hr)) return hr;
        ICompositionBrush_AddRef(brush);
    }
    AcquireSRWLockExclusive(&graph_lock);
    if(sprite_closed(s)) { ReleaseSRWLockExclusive(&graph_lock); if(brush) ICompositionBrush_Release(brush); return RO_E_CLOSED; }
    old=s->brush; s->brush=brush; ReleaseSRWLockExclusive(&graph_lock);
    if(old) ICompositionBrush_Release(old);
    dcomp_sprite_invalidate(s->owner); return S_OK;
}
static HRESULT WINAPI object_get_Compositor(ICompositionObject *i,ICompositor **out)
{
    struct sprite *s=from_object(i); HRESULT hr=S_OK;
    if(!out) return E_POINTER; *out=NULL;
    AcquireSRWLockShared(&graph_lock); if(sprite_closed(s)) hr=RO_E_CLOSED;
    else { *out=s->owner; ICompositor_AddRef(*out); }
    ReleaseSRWLockShared(&graph_lock); return hr;
}
static HRESULT WINAPI object_get_Dispatcher(ICompositionObject *i,__x_ABI_CWindows_CUI_CCore_CICoreDispatcher **o)
{ if(!o) return E_POINTER; *o=NULL; return unsupported_sprite(from_object(i)); }
static HRESULT WINAPI object_get_Properties(ICompositionObject *i,ICompositionPropertySet **o)
{ if(!o) return E_POINTER; *o=NULL; return unsupported_sprite(from_object(i)); }
static HRESULT WINAPI object_StartAnimation(ICompositionObject *i,HSTRING n,ICompositionAnimation *a)
{ (void)n; (void)a; return unsupported_sprite(from_object(i)); }
static HRESULT WINAPI object_StopAnimation(ICompositionObject *i,HSTRING n)
{ (void)n; return unsupported_sprite(from_object(i)); }
static HRESULT WINAPI close_Close(IClosable *i)
{
    struct sprite *s=from_close(i); ICompositionBrush *old;
    AcquireSRWLockExclusive(&graph_lock); s->closed=TRUE; old=s->brush; s->brush=NULL; ReleaseSRWLockExclusive(&graph_lock);
    if(old) ICompositionBrush_Release(old);
    dcomp_sprite_invalidate(s->owner); return S_OK;
}
static HRESULT WINAPI children_QueryInterface(IVisualCollection *i,REFIID id,void **out)
{
    if(!out) return E_POINTER; *out=NULL;
    if(!IsEqualGUID(id,&IID_IUnknown)&&!IsEqualGUID(id,&IID_IInspectable)&&!IsEqualGUID(id,&IID_IAgileObject)&&!IsEqualGUID(id,&IID_IVisualCollection)) return E_NOINTERFACE;
    *out=i; sprite_retain(from_children(i)); return S_OK;
}
static ULONG WINAPI children_AddRef(IVisualCollection *i) { return sprite_retain(from_children(i)); }
static ULONG WINAPI children_Release(IVisualCollection *i) { return sprite_release(from_children(i)); }
static HRESULT WINAPI children_GetIids(IVisualCollection *i,ULONG *n,IID **o)
{ (void)i; if(!n||!o) return E_POINTER; *n=0; *o=CoTaskMemAlloc(sizeof(IID)); if(!*o) return E_OUTOFMEMORY; **o=IID_IVisualCollection; *n=1; return S_OK; }
static HRESULT WINAPI children_GetRuntimeClassName(IVisualCollection *i,HSTRING *o)
{ const WCHAR *n=L"Windows.UI.Composition.VisualCollection"; (void)i; if(!o) return E_POINTER; return WindowsCreateString(n,lstrlenW(n),o); }
static HRESULT WINAPI children_GetTrustLevel(IVisualCollection *i,TrustLevel *o)
{ (void)i; if(!o) return E_POINTER; *o=BaseTrust; return S_OK; }
static HRESULT WINAPI children_get_Count(IVisualCollection *i,INT32 *o)
{ HRESULT hr=unsupported_sprite(from_children(i)); if(!o) return E_POINTER; *o=0; return hr==RO_E_CLOSED?hr:S_OK; }
static HRESULT WINAPI children_InsertAbove(IVisualCollection *i,IVisual *a,IVisual *b)
{ (void)a; (void)b; return unsupported_sprite(from_children(i)); }
static HRESULT WINAPI children_InsertBelow(IVisualCollection *i,IVisual *a,IVisual *b)
{ return children_InsertAbove(i,a,b); }
static HRESULT WINAPI children_InsertAtTop(IVisualCollection *i,IVisual *a)
{ (void)a; return unsupported_sprite(from_children(i)); }
static HRESULT WINAPI children_InsertAtBottom(IVisualCollection *i,IVisual *a)
{ return children_InsertAtTop(i,a); }
static HRESULT WINAPI children_Remove(IVisualCollection *i,IVisual *a)
{ return children_InsertAtTop(i,a); }
static HRESULT WINAPI children_RemoveAll(IVisualCollection *i)
{ HRESULT hr=unsupported_sprite(from_children(i)); return hr==RO_E_CLOSED?hr:S_OK; }
static HRESULT WINAPI container_get_Children(IContainerVisual *i,IVisualCollection **out)
{
    struct sprite *s=from_container(i); HRESULT hr=S_OK;
    if(!out) return E_POINTER; *out=NULL;
    AcquireSRWLockExclusive(&graph_lock); if(sprite_closed(s)) hr=RO_E_CLOSED;
    else { *out=&s->children; ++s->refs; }
    ReleaseSRWLockExclusive(&graph_lock); return hr;
}
static const ISpriteVisualVtbl sprite_vtable={BASE(sprite),sprite_get_Brush,sprite_put_Brush};
static const IVisualVtbl visual_vtable={BASE(visual),
    visual_get_AnchorPoint,visual_put_AnchorPoint,visual_get_BackfaceVisibility,visual_put_BackfaceVisibility,
    visual_get_BorderMode,visual_put_BorderMode,visual_get_CenterPoint,visual_put_CenterPoint,
    visual_get_Clip,visual_put_Clip,visual_get_CompositeMode,visual_put_CompositeMode,
    visual_get_IsVisible,visual_put_IsVisible,visual_get_Offset,visual_put_Offset,
    visual_get_Opacity,visual_put_Opacity,visual_get_Orientation,visual_put_Orientation,visual_get_Parent,
    visual_get_RotationAngle,visual_put_RotationAngle,visual_get_RotationAngleInDegrees,visual_put_RotationAngleInDegrees,
    visual_get_RotationAxis,visual_put_RotationAxis,visual_get_Scale,visual_put_Scale,
    visual_get_Size,visual_put_Size,visual_get_TransformMatrix,visual_put_TransformMatrix};
static const IContainerVisualVtbl container_vtable={BASE(container),container_get_Children};
static const IVisual2Vtbl visual2_vtable={BASE(visual2),visual2_get_ParentForTransform,
    visual2_put_ParentForTransform,visual2_get_RelativeOffsetAdjustment,visual2_put_RelativeOffsetAdjustment,
    visual2_get_RelativeSizeAdjustment,visual2_put_RelativeSizeAdjustment};
static const ICompositionObjectVtbl object_vtable={BASE(object),object_get_Compositor,object_get_Dispatcher,object_get_Properties,object_StartAnimation,object_StopAnimation};
static const IClosableVtbl close_vtable={BASE(close),close_Close};
static const IVisualCollectionVtbl children_vtable={BASE(children),children_get_Count,children_InsertAbove,children_InsertAtBottom,children_InsertAtTop,children_InsertBelow,children_Remove,children_RemoveAll};
HRESULT dcomp_sprite_create(ICompositor *owner,ISpriteVisual **out)
{
    struct sprite *s;
    if(!out) return E_POINTER; *out=NULL;
    if(!(s=calloc(1,sizeof(*s)))) return E_OUTOFMEMORY;
    s->iface.lpVtbl=&sprite_vtable; s->visual.lpVtbl=&visual_vtable; s->visual2.lpVtbl=&visual2_vtable;
    s->container.lpVtbl=&container_vtable; s->object.lpVtbl=&object_vtable;
    s->closable.lpVtbl=&close_vtable; s->children.lpVtbl=&children_vtable;
    s->refs=1; s->owner=owner; ICompositor_AddRef(owner);
    s->scale=(Vec3){1,1,1}; s->opacity=1; s->visible=TRUE;
    AcquireSRWLockExclusive(&graph_lock); s->next=sprites; sprites=s; ReleaseSRWLockExclusive(&graph_lock);
    *out=&s->iface; return S_OK;
}

static struct sprite_target *from_target(ICompositionTarget *i) { return CONTAINING_RECORD(i,struct sprite_target,iface); }
static struct sprite_target *from_target_close(IClosable *i) { return CONTAINING_RECORD(i,struct sprite_target,closable); }
static struct sprite_target *from_work(IDispatcherQueueHandler *i) { return CONTAINING_RECORD(i,struct sprite_target,work); }
static ULONG target_retain(struct sprite_target *t)
{ ULONG n; AcquireSRWLockExclusive(&graph_lock); n=++t->refs; ReleaseSRWLockExclusive(&graph_lock); return n; }
static ULONG target_release(struct sprite_target *t)
{
    struct sprite_target **entry; ULONG n;
    AcquireSRWLockExclusive(&graph_lock); n=--t->refs;
    if(!n) { for(entry=&targets;*entry && *entry!=t;entry=&(*entry)->next) {} if(*entry) *entry=t->next; }
    ReleaseSRWLockExclusive(&graph_lock);
    if(!n)
    {
        if(t->target) IDCompositionTarget_SetRoot(t->target,NULL);
        if(t->device) IDCompositionDesktopDevice_Commit(t->device);
        if(t->root) sprite_release(t->root);
        if(t->surface) IDCompositionSurface_Release(t->surface);
        if(t->visual) IDCompositionVisual2_Release(t->visual);
        if(t->target) IDCompositionTarget_Release(t->target);
        if(t->device) IDCompositionDesktopDevice_Release(t->device);
        if(t->context) ID3D11DeviceContext_Release(t->context);
        if(t->d3d) ID3D11Device_Release(t->d3d);
        if(t->queue) IDispatcherQueue_Release(t->queue);
        ICompositor_Release(t->owner); free(t);
    }
    return n;
}
static HRESULT target_query(struct sprite_target *t,REFIID id,void **out)
{
    if(!out) return E_POINTER; *out=NULL;
    if(IsEqualGUID(id,&IID_IUnknown)||IsEqualGUID(id,&IID_IInspectable)||IsEqualGUID(id,&IID_IAgileObject)||IsEqualGUID(id,&IID_ICompositionTarget)) *out=&t->iface;
    else if(IsEqualGUID(id,&IID_IClosable)) *out=&t->closable;
    else return E_NOINTERFACE;
    target_retain(t); return S_OK;
}
#define TARGET_BASE(p,type,from) \
static HRESULT WINAPI p##_QueryInterface(type *i,REFIID id,void **o) { return target_query(from(i),id,o); } \
static ULONG WINAPI p##_AddRef(type *i) { return target_retain(from(i)); } \
static ULONG WINAPI p##_Release(type *i) { return target_release(from(i)); } \
static HRESULT WINAPI p##_GetIids(type *i,ULONG *n,IID **o) { (void)i; if(!n||!o) return E_POINTER; *n=0; *o=CoTaskMemAlloc(2*sizeof(IID)); if(!*o) return E_OUTOFMEMORY; (*o)[0]=IID_ICompositionTarget; (*o)[1]=IID_IClosable; *n=2; return S_OK; } \
static HRESULT WINAPI p##_GetRuntimeClassName(type *i,HSTRING *o) { const WCHAR *n=L"Windows.UI.Composition.Desktop.DesktopWindowTarget"; (void)i; if(!o) return E_POINTER; return WindowsCreateString(n,lstrlenW(n),o); } \
static HRESULT WINAPI p##_GetTrustLevel(type *i,TrustLevel *o) { (void)i; if(!o) return E_POINTER; *o=BaseTrust; return S_OK; }
TARGET_BASE(target,ICompositionTarget,from_target)
TARGET_BASE(target_close,IClosable,from_target_close)
static HRESULT target_schedule(struct sprite_target *t)
{
    boolean queued=FALSE; HRESULT hr;
    AcquireSRWLockExclusive(&graph_lock);
    if(t->queued) { ReleaseSRWLockExclusive(&graph_lock); return S_OK; }
    t->queued=TRUE; ReleaseSRWLockExclusive(&graph_lock);
    hr=IDispatcherQueue_TryEnqueue(t->queue,&t->work,&queued);
    if(FAILED(hr)||!queued)
    {
        AcquireSRWLockExclusive(&graph_lock); t->queued=FALSE; ReleaseSRWLockExclusive(&graph_lock);
        return FAILED(hr)?hr:RO_E_CLOSED;
    }
    return S_OK;
}
void dcomp_sprite_invalidate(ICompositor *owner)
{
    struct sprite_target *t,**snapshot; SIZE_T count=0,i=0;
    AcquireSRWLockExclusive(&graph_lock);
    for(t=targets;t;t=t->next) if(t->owner==owner) ++count;
    snapshot=count?malloc(count*sizeof(*snapshot)):NULL;
    if(count&&!snapshot) { ReleaseSRWLockExclusive(&graph_lock); ERR("Cannot allocate sprite invalidation snapshot.\n"); return; }
    for(t=targets;t;t=t->next) if(t->owner==owner) { ++t->refs; snapshot[i++]=t; }
    ReleaseSRWLockExclusive(&graph_lock);
    for(i=0;i<count;i++) { HRESULT hr=target_schedule(snapshot[i]); if(FAILED(hr)) WARN("Sprite scheduling failed %#lx.\n",hr); target_release(snapshot[i]); }
    free(snapshot);
}
static HRESULT WINAPI target_get_Root(ICompositionTarget *i,IVisual **out)
{
    struct sprite_target *t=from_target(i); HRESULT hr=S_OK;
    if(!out) return E_POINTER; *out=NULL;
    AcquireSRWLockExclusive(&graph_lock);
    if(t->closed||dcomp_compositor_is_closed(t->owner)) hr=RO_E_CLOSED;
    else if(t->root) { ++t->root->refs; *out=&t->root->visual; }
    ReleaseSRWLockExclusive(&graph_lock); return hr;
}
static HRESULT WINAPI target_put_Root(ICompositionTarget *i,IVisual *value)
{
    struct sprite_target *t=from_target(i); struct sprite *s=NULL,*old;
    if(value) { if(value->lpVtbl!=&visual_vtable) return E_NOTIMPL; s=from_visual(value); }
    AcquireSRWLockExclusive(&graph_lock);
    if(t->closed||dcomp_compositor_is_closed(t->owner)|| (s&&sprite_closed(s))) { ReleaseSRWLockExclusive(&graph_lock); return RO_E_CLOSED; }
    if(s && s->owner!=t->owner) { ReleaseSRWLockExclusive(&graph_lock); return E_ACCESSDENIED; }
    if(s) ++s->refs;
    old=t->root; t->root=s; ReleaseSRWLockExclusive(&graph_lock);
    if(old) sprite_release(old);
    return target_schedule(t);
}
static HRESULT WINAPI target_close_Close(IClosable *i)
{
    struct sprite_target *t=from_target_close(i); struct sprite *old;
    AcquireSRWLockExclusive(&graph_lock); t->closed=TRUE; old=t->root; t->root=NULL; ReleaseSRWLockExclusive(&graph_lock);
    if(old) sprite_release(old);
    return target_schedule(t);
}
static const ICompositionTargetVtbl target_vtable={BASE(target),target_get_Root,target_put_Root};
static const IClosableVtbl target_close_vtable={BASE(target_close),target_close_Close};
static HRESULT target_render_locked(struct sprite_target *t)
{
    struct sprite state={0}; ICompositionColorBrush *brush=NULL;
    IVisual *root_visual=NULL;
    Color color; ID3D11Texture2D *texture=NULL; IDXGISurface *draw=NULL;
    POINT offset; D3D11_BOX box; D2D_MATRIX_3X2_F matrix={0};
    UINT alpha,pixel; HRESULT hr; BOOL shown=FALSE, root_present, copied=FALSE;
    if(!t->target) return S_OK;
    AcquireSRWLockShared(&graph_lock);
    root_present=!!t->root;
    if(!t->closed && !dcomp_compositor_is_closed(t->owner) && t->root && !sprite_closed(t->root))
    { copied=TRUE; root_visual=&t->root->visual; state=*t->root; if(state.brush) ICompositionBrush_AddRef(state.brush); }
    ReleaseSRWLockShared(&graph_lock);
    if(state.brush)
    {
        hr=ICompositionBrush_QueryInterface(state.brush,&IID_ICompositionColorBrush,(void **)&brush);
        ICompositionBrush_Release(state.brush);
        if(FAILED(hr)) return hr;
        hr=ICompositionColorBrush_get_Color(brush,&color); ICompositionColorBrush_Release(brush);
        if(FAILED(hr)) return hr;
        shown=state.visible && (state.size.X>0 || state.relative_size.X>0)
            && (state.size.Y>0 || state.relative_size.Y>0) && state.opacity>0;
    }
    if(!shown)
    {
        TRACE("sprite target %p empty render: root %u, copied %u, brush %u, visible %u.\n",
                t, root_present, copied, !!state.brush, state.visible);
        TRACE("sprite target %p layout visual %p size %.4g,%.4g relative %.4g,%.4g opacity %.4g.\n",
                t, root_visual, state.size.X, state.size.Y, state.relative_size.X,
                state.relative_size.Y, state.opacity);
        hr=IDCompositionTarget_SetRoot(t->target,NULL);
        return FAILED(hr)?hr:IDCompositionDesktopDevice_Commit(t->device);
    }
    if(state.scale.X<=0 || state.scale.Y<=0 || state.offset.Z || state.relative_offset.Z
        || state.scale.Z!=1 || state.transform_parent) return E_NOTIMPL;
    alpha=(UINT)(color.A*state.opacity+0.5f);
    pixel=(alpha<<24)|(((color.R*alpha+127)/255)<<16)|(((color.G*alpha+127)/255)<<8)|((color.B*alpha+127)/255);
    hr=IDCompositionSurface_BeginDraw(t->surface,NULL,&surface_iid,(void **)&draw,&offset);
    if(FAILED(hr)) return hr;
    hr=IDXGISurface_QueryInterface(draw,&texture_iid,(void **)&texture);
    if(SUCCEEDED(hr))
    {
        box=(D3D11_BOX){offset.x,offset.y,0,offset.x+1,offset.y+1,1};
        ID3D11DeviceContext_UpdateSubresource(t->context,(ID3D11Resource *)texture,0,&box,&pixel,4,0);
        ID3D11DeviceContext_Flush(t->context);
        ID3D11Texture2D_Release(texture);
    }
    IDXGISurface_Release(draw);
    { HRESULT end=IDCompositionSurface_EndDraw(t->surface); if(SUCCEEDED(hr)) hr=end; }
    if(FAILED(hr)) return hr;
    matrix._11=state.scale.X; matrix._22=state.scale.Y;
    matrix._31=state.offset.X+state.center.X*(1-state.scale.X);
    matrix._32=state.offset.Y+state.center.Y*(1-state.scale.Y);
    hr=dcomp_sprite_set_layout(t->visual,&matrix,state.size.X,state.size.Y,
        state.relative_size.X,state.relative_size.Y,state.relative_offset.X,state.relative_offset.Y,
        state.anchor.X,state.anchor.Y);
    if(SUCCEEDED(hr)) hr=IDCompositionVisual2_SetContent(t->visual,(IUnknown *)t->surface);
    if(SUCCEEDED(hr)) hr=IDCompositionTarget_SetRoot(t->target,(IDCompositionVisual *)t->visual);
    if(SUCCEEDED(hr)) hr=IDCompositionDesktopDevice_Commit(t->device);
    TRACE("sprite target %p pixel %#x size %.1f,%.1f commit path hr %#lx.\n",
            t, pixel, state.size.X,state.size.Y,hr);
    return hr;
}
static HRESULT target_render(struct sprite_target *t)
{
    HRESULT hr;
    AcquireSRWLockExclusive(&t->render_lock);
    hr=target_render_locked(t);
    ReleaseSRWLockExclusive(&t->render_lock);
    return hr;
}
static HRESULT WINAPI work_QueryInterface(IDispatcherQueueHandler *i,REFIID id,void **o)
{
    if(!o) return E_POINTER; *o=NULL;
    if(!IsEqualGUID(id,&IID_IUnknown)&&!IsEqualGUID(id,&IID_IAgileObject)&&!IsEqualGUID(id,&IID_IDispatcherQueueHandler)) return E_NOINTERFACE;
    *o=i; target_retain(from_work(i)); return S_OK;
}
static ULONG WINAPI work_AddRef(IDispatcherQueueHandler *i) { return target_retain(from_work(i)); }
static ULONG WINAPI work_Release(IDispatcherQueueHandler *i) { return target_release(from_work(i)); }
static HRESULT WINAPI work_Invoke(IDispatcherQueueHandler *i)
{
    struct sprite_target *t=from_work(i); HRESULT hr;
    AcquireSRWLockExclusive(&graph_lock); t->queued=FALSE; ReleaseSRWLockExclusive(&graph_lock);
    hr=target_render(t); if(FAILED(hr)) WARN("Sprite render failed %#lx.\n",hr); return hr;
}
static const IDispatcherQueueHandlerVtbl work_vtable={work_QueryInterface,work_AddRef,work_Release,work_Invoke};
static HRESULT sprite_target_create(ICompositor *owner,HWND hwnd,BOOL topmost,HANDLE shared,
        struct sprite_target **out)
{
    struct sprite_target *t; HRESULT hr; D3D_FEATURE_LEVEL level;
    if(!out) return E_POINTER; *out=NULL;
    if(!(t=calloc(1,sizeof(*t)))) return E_OUTOFMEMORY;
    t->iface.lpVtbl=&target_vtable; t->closable.lpVtbl=&target_close_vtable; t->work.lpVtbl=&work_vtable;
    t->refs=1; t->owner=owner; ICompositor_AddRef(owner);
    hr=dcomp_compositor_get_queue(owner,&t->queue);
    if(SUCCEEDED(hr)) hr=D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,NULL,0,D3D11_SDK_VERSION,&t->d3d,&level,&t->context);
    if(SUCCEEDED(hr)) hr=DCompositionCreateDevice3((IUnknown *)t->d3d,&desktop_device_iid,(void **)&t->device);
    if(SUCCEEDED(hr))
        hr=shared?dcomp_open_shared_resource(t->device,shared,&IID_IDCompositionTarget,(void **)&t->target):
                IDCompositionDesktopDevice_CreateTargetForHwnd(t->device,hwnd,topmost,&t->target);
    if(SUCCEEDED(hr)) hr=IDCompositionDesktopDevice_CreateVisual(t->device,&t->visual);
    if(SUCCEEDED(hr)) hr=IDCompositionDesktopDevice_CreateSurface(t->device,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&t->surface);
    if(FAILED(hr)) { target_release(t); return hr; }
    AcquireSRWLockExclusive(&graph_lock); t->next=targets; targets=t; ReleaseSRWLockExclusive(&graph_lock);
    *out=t; return S_OK;
}
HRESULT dcomp_sprite_target_create(ICompositor *owner,HWND hwnd,BOOL topmost,IInspectable **out)
{
    struct sprite_target *t; HRESULT hr;
    if(!out) return E_POINTER; *out=NULL;
    if(!IsWindow(hwnd)) return E_INVALIDARG;
    hr=sprite_target_create(owner,hwnd,topmost,NULL,&t);
    if(SUCCEEDED(hr)) *out=(IInspectable *)&t->iface;
    return hr;
}

struct shared_target;
struct shared_target_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct shared_target *,REFIID,void **);
    ULONG (WINAPI *AddRef)(struct shared_target *);
    ULONG (WINAPI *Release)(struct shared_target *);
    HRESULT (WINAPI *GetRoot)(struct shared_target *,IUnknown **);
    HRESULT (WINAPI *SetRoot)(struct shared_target *,IUnknown *);
};
struct shared_target
{
    const struct shared_target_vtbl *lpVtbl;
    LONG refs;
    struct sprite_target *state;
};
static const IID shared_target_iid={0xa1bea8ba,0xd726,0x4663,{0x81,0x29,0x6b,0x5e,0x79,0x27,0xff,0xa6}};
static ULONG WINAPI shared_target_AddRef(struct shared_target *s)
{ return InterlockedIncrement(&s->refs); }
static HRESULT WINAPI shared_target_QueryInterface(struct shared_target *s,REFIID iid,void **out)
{
    if(!out) return E_POINTER; *out=NULL;
    if(!IsEqualGUID(iid,&IID_IUnknown)&&!IsEqualGUID(iid,&shared_target_iid)) return E_NOINTERFACE;
    *out=s; shared_target_AddRef(s); return S_OK;
}
static ULONG WINAPI shared_target_Release(struct shared_target *s)
{
    ULONG refs=InterlockedDecrement(&s->refs);
    if(!refs)
    {
        struct sprite_target *t=s->state;
        struct sprite *root;
        HRESULT hr;
        /* The public endpoint ends now; queued work owns only inert render state. */
        AcquireSRWLockExclusive(&t->render_lock);
        AcquireSRWLockExclusive(&graph_lock);
        t->closed=TRUE; root=t->root; t->root=NULL;
        ReleaseSRWLockExclusive(&graph_lock);
        hr=IDCompositionTarget_SetRoot(t->target,NULL);
        if(SUCCEEDED(hr)) hr=IDCompositionDesktopDevice_Commit(t->device);
        if(FAILED(hr)) WARN("Shared target detach failed %#lx.\n",hr);
        IDCompositionTarget_Release(t->target); t->target=NULL;
        ReleaseSRWLockExclusive(&t->render_lock);
        if(root) sprite_release(root);
        target_release(t);
        free(s);
    }
    return refs;
}
static HRESULT WINAPI shared_target_GetRoot(struct shared_target *s,IUnknown **out)
{ return target_get_Root(&s->state->iface,(IVisual **)out); }
static HRESULT WINAPI shared_target_SetRoot(struct shared_target *s,IUnknown *value)
{
    IVisual *visual=NULL; HRESULT hr;
    if(value)
    {
        hr=IUnknown_QueryInterface(value,&IID_IVisual,(void **)&visual);
        TRACE("shared target %p state %p root %p visual %p query hr %#lx.\n",
                s, s->state, value, visual, hr);
        if(FAILED(hr)) return hr;
    }
    hr=target_put_Root(&s->state->iface,visual);
    TRACE("shared target %p state %p root %p put hr %#lx.\n", s, s->state, value, hr);
    if(visual) IVisual_Release(visual);
    return hr;
}
static const struct shared_target_vtbl shared_target_vtable={shared_target_QueryInterface,shared_target_AddRef,
    shared_target_Release,shared_target_GetRoot,shared_target_SetRoot};
HRESULT dcomp_sprite_shared_target_create(ICompositor *owner,HANDLE handle,IUnknown **out)
{
    struct shared_target *s; HRESULT hr;
    if(!out) return E_POINTER; *out=NULL;
    if(!handle) return E_HANDLE;
    if(dcomp_compositor_is_closed(owner)) return RO_E_CLOSED;
    if(!(s=calloc(1,sizeof(*s)))) return E_OUTOFMEMORY;
    hr=sprite_target_create(owner,NULL,FALSE,handle,&s->state);
    if(FAILED(hr)) { free(s); return hr; }
    s->lpVtbl=&shared_target_vtable; s->refs=1;
    *out=(IUnknown *)s; return S_OK;
}
