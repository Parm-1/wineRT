/* Composition capability discovery for the queue-bound WinRT runtime. */
#define COBJMACROS
#define CONST_VTABLE
#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_System
#include <stdlib.h>
#include <windows.h>
#include <objbase.h>
#include <winstring.h>
#include <activation.h>
#include <windows.ui.composition.h>
#include <windows.system.h>

HRESULT WINAPI GetDispatcherQueueForCurrentThread(IDispatcherQueue **out);
typedef __FITypedEventHandler_2_Windows__CUI__CComposition__CCompositionCapabilities_IInspectable Handler;
struct subscription { struct subscription *next; Handler *handler; INT64 token; };
struct capabilities
{
    ICompositionCapabilities iface;
    LONG refs;
    SRWLOCK lock;
    IDispatcherQueue *queue;
    struct subscription *subscriptions;
};
static LONG64 next_token;
static const WCHAR class_name[] = L"Windows.UI.Composition.CompositionCapabilities";
static const IID activation_iid = {0x35,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static struct capabilities *from_iface(ICompositionCapabilities *iface)
{ return CONTAINING_RECORD(iface, struct capabilities, iface); }
static HRESULT WINAPI caps_QueryInterface(ICompositionCapabilities *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IInspectable)
            && !IsEqualGUID(iid, &IID_IAgileObject) && !IsEqualGUID(iid, &IID_ICompositionCapabilities))
        return E_NOINTERFACE;
    *out = iface;
    InterlockedIncrement(&from_iface(iface)->refs);
    return S_OK;
}
static ULONG WINAPI caps_AddRef(ICompositionCapabilities *iface)
{ return InterlockedIncrement(&from_iface(iface)->refs); }
static ULONG WINAPI caps_Release(ICompositionCapabilities *iface)
{
    struct capabilities *caps = from_iface(iface);
    ULONG refs = InterlockedDecrement(&caps->refs);
    if (!refs)
    {
        struct subscription *s, *next;
        for (s = caps->subscriptions; s; s = next)
        { next = s->next; s->handler->lpVtbl->Release(s->handler); free(s); }
        IDispatcherQueue_Release(caps->queue);
        free(caps);
    }
    return refs;
}
static HRESULT one_iid(REFIID iid, ULONG *count, IID **out)
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    *out = CoTaskMemAlloc(sizeof(**out));
    if (!*out) return E_OUTOFMEMORY;
    **out = *iid;
    *count = 1;
    return S_OK;
}
#define METADATA(prefix, type, iid) \
static HRESULT WINAPI prefix##_GetIids(type *iface, ULONG *count, IID **out) \
{ (void)iface; return one_iid(iid, count, out); } \
static HRESULT WINAPI prefix##_GetRuntimeClassName(type *iface, HSTRING *out) \
{ (void)iface; if (!out) return E_POINTER; return WindowsCreateString(class_name, ARRAY_SIZE(class_name)-1, out); } \
static HRESULT WINAPI prefix##_GetTrustLevel(type *iface, TrustLevel *out) \
{ (void)iface; if (!out) return E_POINTER; *out = BaseTrust; return S_OK; }
METADATA(caps, ICompositionCapabilities, &IID_ICompositionCapabilities)
static HRESULT WINAPI caps_AreEffectsSupported(ICompositionCapabilities *iface, boolean *out)
{
    (void)iface;
    if (!out) return E_POINTER;
    /* compositor_runtime.c cannot create an effect factory yet. This is a
     * runtime capability, independent of the adapter's raw shader support.
     * No capability transition exists until that implementation is added. */
    *out = FALSE;
    return S_OK;
}
static HRESULT WINAPI caps_AreEffectsFast(ICompositionCapabilities *iface, boolean *out)
{ return caps_AreEffectsSupported(iface, out); }
static HRESULT WINAPI caps_add_Changed(ICompositionCapabilities *iface, Handler *handler, EventRegistrationToken *token)
{
    struct capabilities *caps = from_iface(iface);
    struct subscription *s;
    if (!handler) return E_INVALIDARG;
    if (!token) return E_POINTER;
    s = malloc(sizeof(*s));
    if (!s) return E_OUTOFMEMORY;
    s->handler = handler;
    handler->lpVtbl->AddRef(handler);
    do s->token = InterlockedIncrement64(&next_token); while (!s->token);
    AcquireSRWLockExclusive(&caps->lock);
    s->next = caps->subscriptions;
    caps->subscriptions = s;
    token->value = s->token;
    ReleaseSRWLockExclusive(&caps->lock);
    return S_OK;
}
static HRESULT WINAPI caps_remove_Changed(ICompositionCapabilities *iface, EventRegistrationToken token)
{
    struct capabilities *caps = from_iface(iface);
    struct subscription **link, *s = NULL;
    AcquireSRWLockExclusive(&caps->lock);
    for (link = &caps->subscriptions; *link; link = &(*link)->next)
    {
        if ((*link)->token != token.value) continue;
        s = *link;
        *link = s->next;
        break;
    }
    ReleaseSRWLockExclusive(&caps->lock);
    if (s) { s->handler->lpVtbl->Release(s->handler); free(s); }
    return S_OK;
}
#define BASE(prefix) prefix##_QueryInterface, prefix##_AddRef, prefix##_Release, \
    prefix##_GetIids, prefix##_GetRuntimeClassName, prefix##_GetTrustLevel
static const ICompositionCapabilitiesVtbl caps_vtable =
{ BASE(caps), caps_AreEffectsSupported, caps_AreEffectsFast, caps_add_Changed, caps_remove_Changed };

static IActivationFactory factory;
static ICompositionCapabilitiesStatics statics;
static LONG factory_refs = 1;
static HRESULT factory_query(REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &activation_iid)) *out = &factory;
    else if (IsEqualGUID(iid, &IID_ICompositionCapabilitiesStatics)) *out = &statics;
    else return E_NOINTERFACE;
    InterlockedIncrement(&factory_refs);
    return S_OK;
}
#define FACTORY_BASE(prefix, type) \
static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID iid, void **out) \
{ (void)iface; return factory_query(iid, out); } \
static ULONG WINAPI prefix##_AddRef(type *iface) \
{ (void)iface; return InterlockedIncrement(&factory_refs); } \
static ULONG WINAPI prefix##_Release(type *iface) \
{ (void)iface; return InterlockedDecrement(&factory_refs); } \
METADATA(prefix, type, &IID_ICompositionCapabilitiesStatics)
FACTORY_BASE(factory, IActivationFactory)
FACTORY_BASE(statics, ICompositionCapabilitiesStatics)
static HRESULT WINAPI factory_ActivateInstance(IActivationFactory *iface, IInspectable **out)
{ (void)iface; if (!out) return E_POINTER; *out = NULL; return E_NOTIMPL; }
static HRESULT WINAPI statics_GetForCurrentView(ICompositionCapabilitiesStatics *iface, ICompositionCapabilities **out)
{
    IDispatcherQueue *queue = NULL;
    struct capabilities *caps;
    HRESULT hr;
    (void)iface;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = GetDispatcherQueueForCurrentThread(&queue))) return hr;
    if (!queue) return E_ACCESSDENIED;
    caps = calloc(1, sizeof(*caps));
    if (!caps) { IDispatcherQueue_Release(queue); return E_OUTOFMEMORY; }
    caps->iface.lpVtbl = &caps_vtable;
    caps->refs = 1;
    caps->queue = queue;
    *out = &caps->iface;
    return S_OK;
}
static const IActivationFactoryVtbl factory_vtable = {BASE(factory), factory_ActivateInstance};
static const ICompositionCapabilitiesStaticsVtbl statics_vtable = {BASE(statics), statics_GetForCurrentView};
static IActivationFactory factory = {&factory_vtable};
static ICompositionCapabilitiesStatics statics = {&statics_vtable};
HRESULT dcomp_capabilities_get_factory(IActivationFactory **out)
{ return factory_query(&activation_iid, (void **)out); }
