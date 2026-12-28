/* Measured CoreUICall conversation-host adapter. */
#define COBJMACROS
#include <stdlib.h>
#include <windows.h>
#include <unknwn.h>
#include <stddef.h>

struct host;
struct face { const void *vtbl; struct host *owner; };
struct host
{
    struct face primary, secondary;
    LONG refs, busy;
    IUnknown *session, *receiver;
    unsigned char buffer[256];
};
static const GUID primary_iid={0x205d9071,0xdb4b,0x45a5,{0xae,0xdd,6,0x41,0x48,0x7b,0x8e,0x95}};
static const GUID secondary_iid={0x07ab7121,0x8053,0x46c0,{0x90,0x3f,0x99,0xf2,0x87,0xf9,0x45,0x1e}};
static ULONG WINAPI host_add(struct face *iface)
{ return InterlockedIncrement(&iface->owner->refs); }
static ULONG WINAPI host_release(struct face *iface)
{
    struct host *host=iface->owner;
    ULONG refs=InterlockedDecrement(&host->refs);
    if(!refs) { IUnknown_Release(host->receiver); IUnknown_Release(host->session); free(host); }
    return refs;
}
static HRESULT WINAPI host_qi(struct face *iface,REFIID iid,void **out)
{
    if(!out) return E_POINTER;
    if(IsEqualGUID(iid,&IID_IUnknown)||IsEqualGUID(iid,&primary_iid)) *out=&iface->owner->primary;
    else if(IsEqualGUID(iid,&secondary_iid)) *out=&iface->owner->secondary;
    else return E_NOINTERFACE;
    host_add(iface);
    return S_OK;
}
static HRESULT WINAPI host_allocate(struct face *iface,void *context,UINT mode,UINT size,void **out)
{
    struct host *host=iface->owner;
    void *buffer;
    (void)context; (void)mode;
    if(!out) return E_POINTER;
    if(size<sizeof(host->buffer)&&!InterlockedExchange(&host->busy,1)) buffer=host->buffer;
    else buffer=HeapAlloc(GetProcessHeap(),0,size);
    if(!buffer) return E_OUTOFMEMORY;
    *out=buffer;
    return S_OK;
}
static HRESULT WINAPI host_free(struct face *iface,void *context,UINT mode,void *buffer)
{
    (void)context; (void)mode;
    if(buffer==iface->owner->buffer) InterlockedExchange(&iface->owner->busy,0);
    else HeapFree(GetProcessHeap(),0,buffer);
    return S_OK;
}
static HRESULT WINAPI host_dispatch(struct face *iface,const UINT *descriptor,UINT mode,void *buffer,UINT size)
{
    typedef HRESULT (WINAPI *receive_fn)(IUnknown *,UINT,UINT,void *,UINT);
    IUnknown *receiver=iface->owner->receiver;
    const void *const *vtbl=*(const void *const **)receiver;
    HRESULT hr;
    if(mode!=2) return E_NOTIMPL;
    if(!descriptor) return E_POINTER;
    hr=((receive_fn)vtbl[8])(receiver,descriptor[0],descriptor[2],buffer,size);
    if(FAILED(hr)) return hr;
    return host_free(iface,NULL,0,buffer);
}
static HRESULT WINAPI host_notify(struct face *iface,const UINT *code)
{
    (void)iface;
    if(!code) return E_POINTER;
    /* Native treats this range as fatal; it is not a supported notification. */
    if(*code>=200&&*code<=299) return E_NOTIMPL;
    return S_OK;
}
static HRESULT WINAPI host_resume(struct face *iface)
{
    typedef HRESULT (WINAPI *get_fn)(IUnknown *,void **);
    typedef HRESULT (WINAPI *info_fn)(IUnknown *,void *);
    typedef HRESULT (WINAPI *resume_fn)(IUnknown *,UINT,UINT);
    IUnknown *session=iface->owner->session,*object=NULL;
    const void *const *vtbl=*(const void *const **)session;
    const void *const *object_vtbl;
    UINT info[7]={0};
    HRESULT hr=((get_fn)vtbl[4])(session,(void **)&object);
    if(SUCCEEDED(hr))
    {
        if(!object) return E_UNEXPECTED;
        object_vtbl=*(const void *const **)object;
        hr=((info_fn)object_vtbl[3])(object,info);
        if(SUCCEEDED(hr)) hr=((resume_fn)vtbl[28])(session,info[4],info[5]);
    }
    if(object) IUnknown_Release(object);
    return FAILED(hr)?hr:S_OK;
}
struct primary_vtbl
{
    HRESULT (WINAPI *qi)(struct face *,REFIID,void **);
    ULONG (WINAPI *add)(struct face *);
    ULONG (WINAPI *release)(struct face *);
    HRESULT (WINAPI *allocate)(struct face *,void *,UINT,UINT,void **);
    HRESULT (WINAPI *dispatch)(struct face *,const UINT *,UINT,void *,UINT);
    HRESULT (WINAPI *free_buffer)(struct face *,void *,UINT,void *);
    HRESULT (WINAPI *notify)(struct face *,const UINT *);
};
struct secondary_vtbl
{
    HRESULT (WINAPI *qi)(struct face *,REFIID,void **);
    ULONG (WINAPI *add)(struct face *);
    ULONG (WINAPI *release)(struct face *);
    HRESULT (WINAPI *notify)(struct face *,const UINT *);
    HRESULT (WINAPI *resume)(struct face *);
};
static const struct primary_vtbl primary={host_qi,host_add,host_release,host_allocate,host_dispatch,host_free,host_notify};
static const struct secondary_vtbl secondary={host_qi,host_add,host_release,host_notify,host_resume};
HRESULT WINAPI CoreUICallCreateConversationHost(IUnknown *session,IUnknown *receiver,void **first,void **second)
{
    struct host *host;
    if(!session||!receiver||(!first&&!second)) return E_POINTER;
    if(!(host=calloc(1,sizeof(*host)))) return E_OUTOFMEMORY;
    host->primary.vtbl=&primary; host->primary.owner=host;
    host->secondary.vtbl=&secondary; host->secondary.owner=host;
    host->session=session; host->receiver=receiver;
    IUnknown_AddRef(session); IUnknown_AddRef(receiver);
    if(first) { *first=&host->primary; ++host->refs; }
    if(second) { *second=&host->secondary; ++host->refs; }
    return S_OK;
}
