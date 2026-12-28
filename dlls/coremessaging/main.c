/* WinRT CoreMessaging Implementation
 *
 * Copyright (C) 2024 Mohamad Al-Jaf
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

#include "initguid.h"
#include "private.h"
#include "dispatcherqueue.h"
#include "objbase.h"
#include "roerrorapi.h"
#include "winternl.h"

WINE_DEFAULT_DEBUG_CHANNEL(messaging);

DEFINE_GUID(IID_IExportMessageSessionPrivate, 0xbbba0bd0, 0x9e1a, 0x4ce1, 0x82, 0x3e, 0x18, 0x11, 0x1b, 0x3d, 0x08, 0x37);
DEFINE_GUID(IID_IExportMessageSessionPrivate2, 0x84b02fd3, 0xb2e6, 0x4824, 0xba, 0x70, 0x2d, 0xb6, 0x5a, 0x64, 0x22, 0xfe);
DEFINE_GUID(IID_IExportMessageSession, 0x4b2edab9, 0x129b, 0x4733, 0xbe, 0x15, 0x35, 0x68, 0x53, 0xd5, 0x5a, 0xce);
DEFINE_GUID(IID_IMessageLoopExtensions, 0x50e345cc, 0xb3ef, 0x4d17, 0x89, 0x2d, 0xd4, 0xcf, 0xbf, 0xcc, 0x69, 0xfe);
DEFINE_GUID(IID_IMessageConversationHost, 0x6dfae6da, 0x7941, 0x4c1e, 0xa5, 0x65, 0xc1, 0x81, 0x61, 0xb3, 0x00, 0x18);
DEFINE_GUID(IID_IUIExportDispatcherQueueInterop, 0x8dfddcea, 0x6bfd, 0x4323, 0x83, 0x2b, 0x17, 0x58, 0x1d, 0x16, 0xac, 0x52);
DEFINE_GUID(IID_IExportMessageSessionFeatures, 0xda3f325f, 0xb84e, 0x456a, 0xab, 0x0a, 0x54, 0x8f, 0xf2, 0x73, 0xcb, 0xec);
DEFINE_GUID(IID_IExportMessageSessionStable, 0x710a0204, 0x4683, 0x4f67, 0x9c, 0x69, 0x43, 0x2a, 0xf5, 0xba, 0x36, 0x83);
DEFINE_GUID(IID_IExportMessagePort, 0xfcd9d50d, 0x0902, 0x4a2d, 0xac, 0x94, 0xb9, 0x5c, 0x33, 0x16, 0xf6, 0xa0);
DEFINE_GUID(IID_IMessageRegistrar, 0x37a94c05, 0x1aa6, 0x4cea, 0x90, 0x49, 0x08, 0x3b, 0xba, 0x05, 0x5c, 0xec);

struct core_ui_interface;

typedef HRESULT (WINAPI *core_ui_method)(struct core_ui_interface *iface);
typedef HRESULT (WINAPI *core_ui_message_callback)(void *context, const void *message, int size);

struct core_ui_scope_id
{
    ULONGLONG first, second;
};

struct core_ui_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct core_ui_interface *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(struct core_ui_interface *iface);
    ULONG (WINAPI *Release)(struct core_ui_interface *iface);
    core_ui_method methods[64];
};

struct core_ui_message_session_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct core_ui_interface *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(struct core_ui_interface *iface);
    ULONG (WINAPI *Release)(struct core_ui_interface *iface);
    HRESULT (WINAPI *GetMessageRegistrar)(struct core_ui_interface *iface, void **registrar);
    core_ui_method method_4;
    HRESULT (WINAPI *GetMessageLoopExtensions)(struct core_ui_interface *iface, void **loop);
    core_ui_method methods_6_to_7[2];
    HRESULT (WINAPI *CreatePort)(struct core_ui_interface *iface, void *security_descriptor, void **port);
    core_ui_method methods_9_to_11[3];
    HRESULT (WINAPI *CreateEndpoint)(struct core_ui_interface *iface, core_ui_message_callback callback,
            void *context, void *port, ULONGLONG *endpoint);
    HRESULT (WINAPI *CreateEndpointLegacy)(struct core_ui_interface *iface,
            core_ui_message_callback callback, void *context, void *port, ULONGLONG *endpoint);
    core_ui_method methods_14_to_19[6];
    HRESULT (WINAPI *CloseEndpoint)(struct core_ui_interface *iface, ULONGLONG endpoint);
    HRESULT (WINAPI *CloseEndpointLegacy)(struct core_ui_interface *iface, ULONGLONG endpoint);
    core_ui_method methods_22_to_36[15];
    HRESULT (WINAPI *JoinConversationAsServer)(struct core_ui_interface *iface,
            const WCHAR *name, const WCHAR *participant, IUnknown *port,
            struct core_ui_scope_id scope, UINT owner, UINT server_style,
            UINT connection_mode, void *host, UINT *id, void **conversation);
    core_ui_method methods_38_to_41[4];
    HRESULT (WINAPI *JoinConversationAsEagerClient)(struct core_ui_interface *iface,
            const WCHAR *name, const WCHAR *participant, struct core_ui_scope_id scope,
            UINT owner, UINT server_style, UINT connection_mode, void *host,
            UINT *id, ULONGLONG *cookie, void **conversation);
    core_ui_method methods_43_to_66[24];
};

struct core_ui_message_registrar_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct core_ui_interface *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(struct core_ui_interface *iface);
    ULONG (WINAPI *Release)(struct core_ui_interface *iface);
    HRESULT (WINAPI *FindEndpoint)(struct core_ui_interface *iface, const WCHAR *name,
            UINT32 scope, ULONGLONG *endpoint);
    core_ui_method FindProcessEndpoint;
    HRESULT (WINAPI *PublishEndpoint)(struct core_ui_interface *iface, const WCHAR *name,
            ULONGLONG endpoint, UINT32 scope);
    HRESULT (WINAPI *RevokeEndpoint)(struct core_ui_interface *iface, const WCHAR *name, UINT32 scope);
    core_ui_method methods_7_to_66[60];
};

struct core_ui_interface
{
    const void *lpVtbl;
};

struct core_ui_session
{
    struct core_ui_interface IUnknown_iface;
    struct core_ui_interface IExportMessageSession_iface;
    struct core_ui_interface IExportMessageSessionPrivate_iface;
    struct core_ui_interface IExportMessageSessionPrivate2_iface;
    struct core_ui_interface IUIExportDispatcherQueueInterop_iface;
    struct core_ui_interface IExportMessageSessionFeatures_iface;
    struct core_ui_interface IExportMessageSessionStable_iface;
    LONG ref;
    DWORD owner_tid;
    SRWLOCK loop_lock;
    struct core_ui_loop *loop;
};

struct core_ui_loop_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct core_ui_interface *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(struct core_ui_interface *iface);
    ULONG (WINAPI *Release)(struct core_ui_interface *iface);
    core_ui_method methods_3_to_4[2];
    HRESULT (WINAPI *GetIsRunning)(struct core_ui_interface *iface, BOOLEAN *running);
    core_ui_method methods_6_to_9[4];
    HRESULT (WINAPI *GetThreadID)(struct core_ui_interface *iface, DWORD *tid);
    HRESULT (WINAPI *GetDispatchingThreadID)(struct core_ui_interface *iface, DWORD *tid);
    core_ui_method methods_12_to_66[55];
};

struct core_ui_loop
{
    struct core_ui_interface IUnknown_iface;
    struct core_ui_interface IMessageLoopExtensions_iface;
    LONG ref, valid;
    DWORD owner_tid;
};

struct core_ui_port
{
    struct core_ui_interface IUnknown_iface;
    struct core_ui_interface IExportMessagePort_iface;
    LONG ref;
    HANDLE handle;
};

struct core_ui_registrar
{
    struct core_ui_interface IUnknown_iface;
    struct core_ui_interface IMessageRegistrar_iface;
    LONG ref;
};

struct core_ui_endpoint_target
{
    LONG ref;
    core_ui_message_callback callback;
    void *context;
    struct core_ui_interface *port;
};

struct core_ui_endpoint
{
    struct core_ui_endpoint *next;
    ULONGLONG id;
    struct core_ui_endpoint_target *target;
};

struct core_ui_registration
{
    struct core_ui_registration *next;
    WCHAR *name;
    UINT32 scope;
    struct core_ui_endpoint_target *target;
};

struct core_ui_conversation_item
{
    struct core_ui_conversation_item *next;
    UINT peer_id;
    UINT item_id;
    const void *data;
};

struct core_ui_conversation
{
    struct core_ui_conversation *next;
    struct core_ui_interface IUnknown_iface;
    struct core_ui_interface IExportMessageConversation_iface;
    LONG ref;
    UINT id;
    ULONGLONG cookie;
    IUnknown *host;
    WCHAR *name;
    struct core_ui_scope_id scope;
    BOOL server;
    BOOL connected;
    struct core_ui_conversation *peer;
    struct core_ui_conversation_item *items;
    UINT next_item;
};

struct core_ui_conversation_callback
{
    IUnknown *host;
    UINT kind;
    UINT first;
    UINT second;
    UINT third;
};

struct core_ui_message_conversation_vtbl
{
    HRESULT (WINAPI *QueryInterface)(struct core_ui_interface *iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(struct core_ui_interface *iface);
    ULONG (WINAPI *Release)(struct core_ui_interface *iface);
    HRESULT (WINAPI *AllocateItemForPeer)(struct core_ui_interface *iface, UINT peer_id,
            const void *data, UINT *item_id);
    core_ui_method AllocateItemForPeerWithCustomID;
    HRESULT (WINAPI *SetItemData)(struct core_ui_interface *iface, UINT peer_id, UINT item_id,
            const void *data);
    HRESULT (WINAPI *RemoveItem)(struct core_ui_interface *iface, UINT peer_id, UINT item_id,
            BOOL flush, void **data);
    HRESULT (WINAPI *GetItem)(struct core_ui_interface *iface, UINT peer_id, UINT item_id,
            void **data);
    core_ui_method methods_8_to_66[59];
};

static const struct core_ui_vtbl core_ui_conversation_identity_vtbl;
static const struct core_ui_message_conversation_vtbl core_ui_message_conversation_vtbl;
static SRWLOCK core_ui_conversation_lock = SRWLOCK_INIT;
static UINT core_ui_next_conversation_id;
static ULONGLONG core_ui_next_conversation_cookie;
static struct core_ui_conversation *core_ui_conversations;

#define CORE_UI_CONVERSATION_CONNECTED 1
#define CORE_UI_CONVERSATION_DISCONNECTED 2
#define CORE_UI_E_ITEM_NOT_FOUND ((HRESULT)0x87b20805)

static const struct core_ui_vtbl core_ui_identity_vtbl, core_ui_message_session_private_vtbl,
        core_ui_message_session_private2_vtbl, core_ui_dispatcher_queue_interop_vtbl,
        core_ui_message_session_features_vtbl, core_ui_loop_identity_vtbl;
static const struct core_ui_message_session_vtbl core_ui_message_session_vtbl;
static const struct core_ui_loop_vtbl core_ui_loop_vtbl;
static INIT_ONCE core_ui_tls_once = INIT_ONCE_STATIC_INIT;
static DWORD core_ui_tls_index = TLS_OUT_OF_INDEXES;
static struct core_ui_registrar core_ui_registrar_singleton;
static const struct core_ui_vtbl core_ui_port_identity_vtbl;
static const struct core_ui_vtbl core_ui_message_port_vtbl;
static const struct core_ui_vtbl core_ui_registrar_identity_vtbl;
static const struct core_ui_message_registrar_vtbl core_ui_message_registrar_vtbl;
static SRWLOCK core_ui_endpoint_lock = SRWLOCK_INIT;
static struct core_ui_endpoint *core_ui_endpoints;
static struct core_ui_registration *core_ui_registrations;
static ULONGLONG core_ui_next_endpoint;

#define CORE_UI_E_REGISTRATION_EXISTS ((HRESULT)0x87b20803)
#define CORE_UI_E_ENDPOINT_NOT_FOUND ((HRESULT)0x87b20806)
#define CORE_UI_E_REGISTRATION_NOT_FOUND ((HRESULT)0x87b20809)
#define CORE_UI_E_CONTEXT_CLOSED ((HRESULT)0x87b10201)
#define CORE_UI_SUPPORTED_REGISTRATION_SCOPE 2

static struct core_ui_session *core_ui_session_from_iface(struct core_ui_interface *iface)
{
    if (iface->lpVtbl == &core_ui_identity_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_session, IUnknown_iface);
    if (iface->lpVtbl == &core_ui_message_session_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_session, IExportMessageSession_iface);
    if (iface->lpVtbl == &core_ui_message_session_private_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_session, IExportMessageSessionPrivate_iface);
    if (iface->lpVtbl == &core_ui_message_session_private2_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_session, IExportMessageSessionPrivate2_iface);
    if (iface->lpVtbl == &core_ui_dispatcher_queue_interop_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_session, IUIExportDispatcherQueueInterop_iface);
    if (iface->lpVtbl == &core_ui_message_session_features_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_session, IExportMessageSessionFeatures_iface);
    return CONTAINING_RECORD(iface, struct core_ui_session, IExportMessageSessionStable_iface);
}

static const char *core_ui_interface_name(struct core_ui_interface *iface)
{
    struct core_ui_session *session = core_ui_session_from_iface(iface);
    if (iface == &session->IUnknown_iface) return "IUnknown";
    if (iface == &session->IExportMessageSession_iface) return "IExportMessageSession";
    if (iface == &session->IExportMessageSessionPrivate_iface) return "IExportMessageSessionPrivate";
    if (iface == &session->IExportMessageSessionPrivate2_iface) return "IExportMessageSessionPrivate2";
    if (iface == &session->IUIExportDispatcherQueueInterop_iface) return "IUIExportDispatcherQueueInterop";
    if (iface == &session->IExportMessageSessionFeatures_iface) return "IExportMessageSessionFeatures";
    return "IExportMessageSessionStable";
}

static struct core_ui_loop *core_ui_loop_from_iface(struct core_ui_interface *iface)
{
    if (iface->lpVtbl == &core_ui_loop_identity_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_loop, IUnknown_iface);
    return CONTAINING_RECORD(iface, struct core_ui_loop, IMessageLoopExtensions_iface);
}

static ULONG WINAPI core_ui_loop_AddRef(struct core_ui_interface *iface)
{
    return InterlockedIncrement(&core_ui_loop_from_iface(iface)->ref);
}

static ULONG WINAPI core_ui_loop_Release(struct core_ui_interface *iface)
{
    struct core_ui_loop *loop = core_ui_loop_from_iface(iface);
    ULONG ref = InterlockedDecrement(&loop->ref);

    if (!ref) free(loop);
    return ref;
}

static HRESULT WINAPI core_ui_loop_QueryInterface(struct core_ui_interface *iface, REFIID iid, void **out)
{
    struct core_ui_loop *loop = core_ui_loop_from_iface(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown)) *out = &loop->IUnknown_iface;
    else if (IsEqualGUID(iid, &IID_IMessageLoopExtensions)) *out = &loop->IMessageLoopExtensions_iface;
    else return E_NOINTERFACE;
    core_ui_loop_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI core_ui_loop_method(struct core_ui_interface *iface)
{
    FIXME("iface %p, caller %p, dispatch contract not implemented.\n", iface, __builtin_return_address(0));
    return E_NOTIMPL;
}

static HRESULT WINAPI core_ui_loop_GetThreadID(struct core_ui_interface *iface, DWORD *value)
{
    struct core_ui_loop *loop = core_ui_loop_from_iface(iface);

    if (!value) return S_OK;
    if (!InterlockedCompareExchange(&loop->valid, 0, 0)) return CORE_UI_E_CONTEXT_CLOSED;
    *value = loop->owner_tid;
    return S_OK;
}

static HRESULT WINAPI core_ui_loop_GetDispatchingThreadID(struct core_ui_interface *iface, DWORD *value)
{
    struct core_ui_loop *loop = core_ui_loop_from_iface(iface);

    if (!value) return S_OK;
    if (!InterlockedCompareExchange(&loop->valid, 0, 0)) return E_NOTIMPL;
    /* The unimplemented Run and Wait operations cannot enter dispatch. */
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI core_ui_loop_GetIsRunning(struct core_ui_interface *iface, BOOLEAN *value)
{
    struct core_ui_loop *loop = core_ui_loop_from_iface(iface);

    if (!value) return S_OK;
    if (!InterlockedCompareExchange(&loop->valid, 0, 0)) return E_NOTIMPL;
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI core_ui_session_GetMessageLoopExtensions(struct core_ui_interface *iface, void **out)
{
    struct core_ui_session *session = core_ui_session_from_iface(iface);
    struct core_ui_loop *loop;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockExclusive(&session->loop_lock);
    if (!(loop = session->loop))
    {
        if (!(loop = calloc(1, sizeof(*loop))))
        {
            ReleaseSRWLockExclusive(&session->loop_lock);
            return E_OUTOFMEMORY;
        }
        loop->IUnknown_iface.lpVtbl = &core_ui_loop_identity_vtbl;
        loop->IMessageLoopExtensions_iface.lpVtbl = &core_ui_loop_vtbl;
        loop->ref = loop->valid = 1;
        loop->owner_tid = session->owner_tid;
        session->loop = loop;
    }
    *out = &loop->IMessageLoopExtensions_iface;
    core_ui_loop_AddRef(*out);
    ReleaseSRWLockExclusive(&session->loop_lock);
    TRACE("iface %p, loop %p, owner TID %lu.\n", iface, *out, loop->owner_tid);
    return S_OK;
}

static ULONG WINAPI core_ui_session_AddRef(struct core_ui_interface *iface)
{
    ULONG ref = InterlockedIncrement(&core_ui_session_from_iface(iface)->ref);

    TRACE("iface %p (%s), ref %lu.\n", iface, core_ui_interface_name(iface), ref);
    return ref;
}

static ULONG WINAPI core_ui_session_Release(struct core_ui_interface *iface)
{
    struct core_ui_session *session = core_ui_session_from_iface(iface);
    const char *name = core_ui_interface_name(iface);
    ULONG ref = InterlockedDecrement(&session->ref);

    TRACE("iface %p (%s), ref %lu.\n", iface, name, ref);
    if (!ref)
    {
        if (session->loop)
        {
            InterlockedExchange(&session->loop->valid, 0);
            core_ui_loop_Release(&session->loop->IUnknown_iface);
        }
        free(session);
    }
    return ref;
}

static HRESULT WINAPI core_ui_session_QueryInterface(struct core_ui_interface *iface, REFIID iid, void **out)
{
    struct core_ui_session *session = core_ui_session_from_iface(iface);
    TRACE("iface %p (%s), iid %s, out %p.\n", iface, core_ui_interface_name(iface), debugstr_guid(iid), out);

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID(iid, &IID_IUnknown))
        *out = &session->IUnknown_iface;
    else if (IsEqualGUID(iid, &IID_IExportMessageSession))
        *out = &session->IExportMessageSession_iface;
    else if (IsEqualGUID(iid, &IID_IExportMessageSessionPrivate))
        *out = &session->IExportMessageSessionPrivate_iface;
    else if (IsEqualGUID(iid, &IID_IExportMessageSessionPrivate2))
        *out = &session->IExportMessageSessionPrivate2_iface;
    else if (IsEqualGUID(iid, &IID_IUIExportDispatcherQueueInterop))
        *out = &session->IUIExportDispatcherQueueInterop_iface;
    else if (IsEqualGUID(iid, &IID_IExportMessageSessionFeatures))
        *out = &session->IExportMessageSessionFeatures_iface;
    else if (IsEqualGUID(iid, &IID_IExportMessageSessionStable))
        *out = &session->IExportMessageSessionStable_iface;
    else
    {
        FIXME("iface %p (%s), unsupported iid %s.\n", iface, core_ui_interface_name(iface), debugstr_guid(iid));
        return E_NOINTERFACE;
    }

    core_ui_session_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI core_ui_session_method(struct core_ui_interface *iface)
{
    FIXME("iface %p (%s), caller %p, method contract not implemented.\n", iface,
            core_ui_interface_name(iface), __builtin_return_address(0));
    return E_NOTIMPL;
}

static HRESULT WINAPI core_ui_conversation_method(struct core_ui_interface *iface)
{
    FIXME("iface %p, conversation method not implemented.\n", iface);
    return E_NOTIMPL;
}

static struct core_ui_conversation *core_ui_conversation_from_iface(struct core_ui_interface *iface)
{
    if (iface->lpVtbl == &core_ui_conversation_identity_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_conversation, IUnknown_iface);
    return CONTAINING_RECORD(iface, struct core_ui_conversation, IExportMessageConversation_iface);
}

static ULONG WINAPI core_ui_conversation_AddRef(struct core_ui_interface *iface)
{
    struct core_ui_conversation *conversation = core_ui_conversation_from_iface(iface);
    ULONG ref = InterlockedIncrement(&conversation->ref);

    TRACE("iface %p (conversation), ref %lu.\n", iface, ref);
    return ref;
}

static DWORD WINAPI core_ui_conversation_callback_thread(void *arg)
{
    struct core_ui_conversation_callback *callback = arg;
    void *context = NULL;
    HRESULT hr;

    if (callback->kind == CORE_UI_CONVERSATION_CONNECTED)
    {
        typedef HRESULT (WINAPI *connected_fn)(IUnknown *, UINT, UINT, UINT, void **);
        connected_fn connected = (connected_fn)(*(void ***)callback->host)[4];

        hr = connected(callback->host, callback->first, callback->second, callback->third, &context);
    }
    else
    {
        typedef HRESULT (WINAPI *disconnected_fn)(IUnknown *, UINT, void *, BYTE);
        disconnected_fn disconnected = (disconnected_fn)(*(void ***)callback->host)[5];

        hr = disconnected(callback->host, callback->first, NULL, (BYTE)callback->third);
    }
    TRACE("conversation callback kind %u, host %p, hr %#lx.\n", callback->kind,
            callback->host, hr);
    IUnknown_Release(callback->host);
    free(callback);
    return 0;
}

static void core_ui_conversation_queue_callback(IUnknown *host, UINT kind, UINT first,
        UINT second, UINT third)
{
    struct core_ui_conversation_callback *callback;
    HANDLE thread;

    if (!(callback = calloc(1, sizeof(*callback)))) return;
    callback->host = host;
    callback->kind = kind;
    callback->first = first;
    callback->second = second;
    callback->third = third;
    IUnknown_AddRef(host);
    if (!(thread = CreateThread(NULL, 0, core_ui_conversation_callback_thread, callback, 0, NULL)))
    {
        IUnknown_Release(host);
        free(callback);
        return;
    }
    CloseHandle(thread);
}

static ULONG WINAPI core_ui_conversation_Release(struct core_ui_interface *iface)
{
    struct core_ui_conversation *conversation = core_ui_conversation_from_iface(iface);
    struct core_ui_conversation_item *item, *next;
    struct core_ui_conversation **cursor;
    struct core_ui_conversation *peer, *notify = NULL;
    ULONG ref;

    AcquireSRWLockExclusive(&core_ui_conversation_lock);
    ref = InterlockedDecrement(&conversation->ref);
    if (!ref)
    {
        for (cursor = &core_ui_conversations; *cursor; cursor = &(*cursor)->next)
        {
            if (*cursor != conversation) continue;
            *cursor = conversation->next;
            break;
        }
        if ((peer = conversation->peer))
        {
            peer->peer = NULL;
            peer->connected = FALSE;
            if (conversation->connected && !conversation->server)
            {
                core_ui_conversation_AddRef(&peer->IUnknown_iface);
                notify = peer;
            }
        }
    }
    ReleaseSRWLockExclusive(&core_ui_conversation_lock);

    TRACE("iface %p (conversation), ref %lu.\n", iface, ref);
    if (!ref)
    {
        if (notify)
        {
            core_ui_conversation_queue_callback(notify->host,
                    CORE_UI_CONVERSATION_DISCONNECTED, conversation->id, 0, 0);
            core_ui_conversation_Release(&notify->IUnknown_iface);
        }
        for (item = conversation->items; item; item = next)
        {
            next = item->next;
            free(item);
        }
        if (conversation->host)
        {
            IUnknown_Release(conversation->host);
            IUnknown_Release(conversation->host);
        }
        free(conversation->name);
        free(conversation);
    }
    return ref;
}

static HRESULT WINAPI core_ui_conversation_QueryInterface(struct core_ui_interface *iface,
        REFIID iid, void **out)
{
    struct core_ui_conversation *conversation = core_ui_conversation_from_iface(iface);

    TRACE("iface %p (conversation), iid %s, out %p.\n", iface, debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown)) return E_NOINTERFACE;

    *out = &conversation->IUnknown_iface;
    core_ui_conversation_AddRef(*out);
    return S_OK;
}

static struct core_ui_conversation_item *core_ui_conversation_find_item(
        struct core_ui_conversation *conversation, UINT peer_id, UINT item_id,
        struct core_ui_conversation_item ***previous)
{
    struct core_ui_conversation_item **cursor;

    for (cursor = &conversation->items; *cursor; cursor = &(*cursor)->next)
    {
        if ((*cursor)->peer_id != peer_id || (*cursor)->item_id != item_id) continue;
        if (previous) *previous = cursor;
        return *cursor;
    }
    return NULL;
}

static HRESULT WINAPI core_ui_conversation_AllocateItemForPeer(struct core_ui_interface *iface,
        UINT peer_id, const void *data, UINT *item_id)
{
    struct core_ui_conversation *conversation = core_ui_conversation_from_iface(iface);
    struct core_ui_conversation_item *item;

    TRACE("conversation %p, peer %u, data %p, item %p.\n", conversation, peer_id, data, item_id);
    if (!item_id) return E_POINTER;
    if (!(item = calloc(1, sizeof(*item)))) return E_OUTOFMEMORY;
    item->peer_id = peer_id;
    item->data = data;

    AcquireSRWLockExclusive(&core_ui_conversation_lock);
    item->item_id = conversation->next_item++;
    if (!item->item_id) item->item_id = conversation->next_item++;
    item->next = conversation->items;
    conversation->items = item;
    *item_id = item->item_id;
    ReleaseSRWLockExclusive(&core_ui_conversation_lock);
    return S_OK;
}

static HRESULT WINAPI core_ui_conversation_SetItemData(struct core_ui_interface *iface,
        UINT peer_id, UINT item_id, const void *data)
{
    struct core_ui_conversation *conversation = core_ui_conversation_from_iface(iface);
    struct core_ui_conversation_item *item;

    AcquireSRWLockExclusive(&core_ui_conversation_lock);
    item = core_ui_conversation_find_item(conversation, peer_id, item_id, NULL);
    if (item) item->data = data;
    ReleaseSRWLockExclusive(&core_ui_conversation_lock);
    return item ? S_OK : CORE_UI_E_ITEM_NOT_FOUND;
}

static HRESULT WINAPI core_ui_conversation_RemoveItem(struct core_ui_interface *iface,
        UINT peer_id, UINT item_id, BOOL flush, void **data)
{
    struct core_ui_conversation *conversation = core_ui_conversation_from_iface(iface);
    struct core_ui_conversation_item **previous;
    struct core_ui_conversation_item *item;

    (void)flush;
    if (!data) return E_POINTER;
    *data = NULL;
    AcquireSRWLockExclusive(&core_ui_conversation_lock);
    item = core_ui_conversation_find_item(conversation, peer_id, item_id, &previous);
    if (item) *previous = item->next;
    ReleaseSRWLockExclusive(&core_ui_conversation_lock);
    if (!item) return CORE_UI_E_ITEM_NOT_FOUND;
    *data = (void *)item->data;
    free(item);
    return S_OK;
}

static HRESULT WINAPI core_ui_conversation_GetItem(struct core_ui_interface *iface,
        UINT peer_id, UINT item_id, void **data)
{
    struct core_ui_conversation *conversation = core_ui_conversation_from_iface(iface);
    struct core_ui_conversation_item *item;

    if (!data) return E_POINTER;
    *data = NULL;
    AcquireSRWLockShared(&core_ui_conversation_lock);
    item = core_ui_conversation_find_item(conversation, peer_id, item_id, NULL);
    if (item) *data = (void *)item->data;
    ReleaseSRWLockShared(&core_ui_conversation_lock);
    return item ? S_OK : CORE_UI_E_ITEM_NOT_FOUND;
}

static BOOL core_ui_scope_supported(struct core_ui_scope_id scope)
{
    return (UINT)scope.second == 1;
}

static HRESULT WINAPI core_ui_session_JoinConversationAsEagerClient(struct core_ui_interface *iface,
        const WCHAR *name, const WCHAR *participant, struct core_ui_scope_id scope,
        UINT owner, UINT server_style, UINT connection_mode, void *host, UINT *id,
        ULONGLONG *cookie, void **out)
{
    struct core_ui_conversation *conversation, *server = NULL;
    IUnknown *host_interface;
    size_t name_size;

    TRACE("iface %p (%s), name %s, participant %s, scope %#I64x/%#I64x, owner %u, style %u, "
            "mode %u, host %p, id %p, cookie %p, out %p.\n", iface, core_ui_interface_name(iface),
            debugstr_w(name), debugstr_w(participant), scope.first, scope.second, owner,
            server_style, connection_mode, host, id, cookie, out);
    if (!id || !cookie || !out) return E_POINTER;
    *id = 0;
    *cookie = 0;
    *out = NULL;
    if (!host) return E_POINTER;
    if (!name || !participant || !core_ui_scope_supported(scope)) return E_INVALIDARG;
    if (owner != 3 || server_style != 2 || connection_mode) return E_NOTIMPL;
    if (FAILED(IUnknown_QueryInterface((IUnknown *)host, &IID_IMessageConversationHost,
            (void **)&host_interface))) return E_NOINTERFACE;
    if (!(conversation = calloc(1, sizeof(*conversation))))
    {
        IUnknown_Release(host_interface);
        return E_OUTOFMEMORY;
    }
    name_size = (wcslen(name) + 1) * sizeof(*name);
    if (!(conversation->name = malloc(name_size)))
    {
        IUnknown_Release(host_interface);
        free(conversation);
        return E_OUTOFMEMORY;
    }
    memcpy(conversation->name, name, name_size);

    conversation->IUnknown_iface.lpVtbl = &core_ui_conversation_identity_vtbl;
    conversation->IExportMessageConversation_iface.lpVtbl = &core_ui_message_conversation_vtbl;
    conversation->ref = 1;
    conversation->scope = scope;
    conversation->next_item = 0x80200000;
    conversation->host = host_interface;
    IUnknown_AddRef(conversation->host);
    AcquireSRWLockExclusive(&core_ui_conversation_lock);
    conversation->id = ++core_ui_next_conversation_id;
    conversation->cookie = ++core_ui_next_conversation_cookie;
    conversation->next = core_ui_conversations;
    core_ui_conversations = conversation;
    for (server = core_ui_conversations; server; server = server->next)
    {
        if (server == conversation || !server->server || server->connected || !server->name) continue;
        if (server->scope.first != scope.first || server->scope.second != scope.second) continue;
        if (wcscmp(server->name, name)) continue;
        break;
    }
    if (server)
    {
        conversation->peer = server;
        server->peer = conversation;
        conversation->connected = TRUE;
        server->connected = TRUE;
        core_ui_conversation_AddRef(&server->IUnknown_iface);
    }
    ReleaseSRWLockExclusive(&core_ui_conversation_lock);

    *id = conversation->id;
    *cookie = conversation->cookie;
    *out = &conversation->IExportMessageConversation_iface;
    if (server)
    {
        core_ui_conversation_queue_callback(server->host, CORE_UI_CONVERSATION_CONNECTED,
                GetCurrentProcessId(), conversation->id, 0x80000001);
        core_ui_conversation_queue_callback(conversation->host, CORE_UI_CONVERSATION_CONNECTED,
                GetCurrentProcessId(), server->id, 0x80000001);
        core_ui_conversation_Release(&server->IUnknown_iface);
    }
    return S_OK;
}

static HRESULT WINAPI core_ui_session_JoinConversationAsServer(struct core_ui_interface *iface,
        const WCHAR *name, const WCHAR *participant, IUnknown *port,
        struct core_ui_scope_id scope, UINT owner, UINT server_style,
        UINT connection_mode, void *host, UINT *id, void **out)
{
    struct core_ui_conversation *conversation;
    IUnknown *port_interface, *host_interface;
    size_t name_size;
    HRESULT hr;

    TRACE("iface %p (%s), name %s, participant %s, port %p, scope %#I64x/%#I64x, owner %u, "
            "style %u, mode %u, host %p, id %p, out %p.\n", iface, core_ui_interface_name(iface),
            debugstr_w(name), debugstr_w(participant), port, scope.first, scope.second, owner,
            server_style, connection_mode, host, id, out);
    if (!id || !out) return E_POINTER;
    *id = 0;
    *out = NULL;
    if (!name || !participant || !port || !host || !core_ui_scope_supported(scope))
        return E_INVALIDARG;
    if (owner != 3 || server_style != 2 || connection_mode) return E_NOTIMPL;
    hr = IUnknown_QueryInterface(port, &IID_IExportMessagePort, (void **)&port_interface);
    if (FAILED(hr)) return hr;
    IUnknown_Release(port_interface);
    hr = IUnknown_QueryInterface((IUnknown *)host, &IID_IMessageConversationHost,
            (void **)&host_interface);
    if (FAILED(hr)) return E_NOINTERFACE;
    if (!(conversation = calloc(1, sizeof(*conversation))))
    {
        IUnknown_Release(host_interface);
        return E_OUTOFMEMORY;
    }
    name_size = (wcslen(name) + 1) * sizeof(*name);
    if (!(conversation->name = malloc(name_size)))
    {
        IUnknown_Release(host_interface);
        free(conversation);
        return E_OUTOFMEMORY;
    }
    memcpy(conversation->name, name, name_size);

    conversation->IUnknown_iface.lpVtbl = &core_ui_conversation_identity_vtbl;
    conversation->IExportMessageConversation_iface.lpVtbl = &core_ui_message_conversation_vtbl;
    conversation->ref = 1;
    conversation->server = TRUE;
    conversation->scope = scope;
    conversation->next_item = 0x80200000;
    conversation->host = host_interface;
    IUnknown_AddRef(conversation->host);
    AcquireSRWLockExclusive(&core_ui_conversation_lock);
    conversation->id = ++core_ui_next_conversation_id;
    conversation->next = core_ui_conversations;
    core_ui_conversations = conversation;
    ReleaseSRWLockExclusive(&core_ui_conversation_lock);

    *id = conversation->id;
    *out = &conversation->IExportMessageConversation_iface;
    return S_OK;
}

static struct core_ui_registrar *core_ui_registrar_from_iface(struct core_ui_interface *iface)
{
    if (iface->lpVtbl == &core_ui_registrar_identity_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_registrar, IUnknown_iface);
    return CONTAINING_RECORD(iface, struct core_ui_registrar, IMessageRegistrar_iface);
}

static const char *core_ui_registrar_interface_name(struct core_ui_interface *iface)
{
    if (iface->lpVtbl == &core_ui_registrar_identity_vtbl) return "IUnknown";
    if (iface->lpVtbl == &core_ui_message_registrar_vtbl) return "IMessageRegistrar";
    return "unknown";
}

static ULONG WINAPI core_ui_registrar_AddRef(struct core_ui_interface *iface)
{
    struct core_ui_registrar *registrar = core_ui_registrar_from_iface(iface);
    ULONG ref = InterlockedIncrement(&registrar->ref);

    TRACE("iface %p (%s), ref %lu.\n", iface, core_ui_registrar_interface_name(iface), ref);
    return ref;
}

static ULONG WINAPI core_ui_registrar_Release(struct core_ui_interface *iface)
{
    struct core_ui_registrar *registrar = core_ui_registrar_from_iface(iface);
    ULONG ref = InterlockedDecrement(&registrar->ref);

    TRACE("iface %p (%s), ref %lu.\n", iface, core_ui_registrar_interface_name(iface), ref);
    return ref;
}

static HRESULT WINAPI core_ui_registrar_QueryInterface(struct core_ui_interface *iface, REFIID iid, void **out)
{
    struct core_ui_registrar *registrar = core_ui_registrar_from_iface(iface);

    TRACE("iface %p (%s), iid %s, out %p.\n", iface, core_ui_registrar_interface_name(iface),
            debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID(iid, &IID_IUnknown))
        *out = &registrar->IUnknown_iface;
    else if (IsEqualGUID(iid, &IID_IMessageRegistrar))
        *out = &registrar->IMessageRegistrar_iface;
    else
    {
        FIXME("iface %p (%s), unsupported iid %s.\n", iface,
                core_ui_registrar_interface_name(iface), debugstr_guid(iid));
        return E_NOINTERFACE;
    }

    core_ui_registrar_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI core_ui_registrar_method(struct core_ui_interface *iface)
{
    FIXME("iface %p (%s), caller %p, method contract not implemented.\n", iface,
            core_ui_registrar_interface_name(iface), __builtin_return_address(0));
    return E_NOTIMPL;
}

static HRESULT WINAPI core_ui_session_GetMessageRegistrar(struct core_ui_interface *iface, void **out)
{
    TRACE("iface %p (%s), out %p.\n", iface, core_ui_interface_name(iface), out);
    if (!out) return E_POINTER;

    *out = &core_ui_registrar_singleton.IMessageRegistrar_iface;
    core_ui_registrar_AddRef(*out);
    return S_OK;
}

static struct core_ui_port *core_ui_port_from_iface(struct core_ui_interface *iface)
{
    if (iface->lpVtbl == &core_ui_port_identity_vtbl)
        return CONTAINING_RECORD(iface, struct core_ui_port, IUnknown_iface);
    return CONTAINING_RECORD(iface, struct core_ui_port, IExportMessagePort_iface);
}

static const char *core_ui_port_interface_name(struct core_ui_interface *iface)
{
    if (iface->lpVtbl == &core_ui_port_identity_vtbl) return "IUnknown";
    if (iface->lpVtbl == &core_ui_message_port_vtbl) return "IExportMessagePort";
    return "unknown";
}

static ULONG WINAPI core_ui_port_AddRef(struct core_ui_interface *iface)
{
    struct core_ui_port *port = core_ui_port_from_iface(iface);
    ULONG ref = InterlockedIncrement(&port->ref);

    TRACE("iface %p (%s), ref %lu.\n", iface, core_ui_port_interface_name(iface), ref);
    return ref;
}

static ULONG WINAPI core_ui_port_Release(struct core_ui_interface *iface)
{
    struct core_ui_port *port = core_ui_port_from_iface(iface);
    ULONG ref = InterlockedDecrement(&port->ref);

    TRACE("iface %p (%s), ref %lu.\n", iface, core_ui_port_interface_name(iface), ref);
    if (!ref)
    {
        if (port->handle) NtClose(port->handle);
        free(port);
    }
    return ref;
}

static HRESULT WINAPI core_ui_port_QueryInterface(struct core_ui_interface *iface, REFIID iid, void **out)
{
    struct core_ui_port *port = core_ui_port_from_iface(iface);

    TRACE("iface %p (%s), iid %s, out %p.\n", iface, core_ui_port_interface_name(iface),
            debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID(iid, &IID_IUnknown))
        *out = &port->IUnknown_iface;
    else if (IsEqualGUID(iid, &IID_IExportMessagePort))
        *out = &port->IExportMessagePort_iface;
    else
    {
        FIXME("iface %p (%s), unsupported iid %s.\n", iface, core_ui_port_interface_name(iface),
                debugstr_guid(iid));
        return E_NOINTERFACE;
    }

    core_ui_port_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI core_ui_port_method(struct core_ui_interface *iface)
{
    FIXME("iface %p (%s), caller %p, method contract not implemented.\n", iface,
            core_ui_port_interface_name(iface), __builtin_return_address(0));
    return E_NOTIMPL;
}

static HRESULT WINAPI core_ui_session_CreatePort(struct core_ui_interface *iface,
        void *security_descriptor, void **out)
{
    static const ULONG core_ui_alpc_port_flags = 0x00070000;
    ALPC_PORT_ATTRIBUTES port_attributes = {0};
    OBJECT_ATTRIBUTES object_attributes;
    WCHAR name_buffer[128];
    UNICODE_STRING name;
    struct core_ui_port *port;
    NTSTATUS status;
    HRESULT hr;
    GUID guid;
    int length;

    TRACE("iface %p (%s), security_descriptor %p, out %p.\n", iface,
            core_ui_interface_name(iface), security_descriptor, out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (!(port = calloc(1, sizeof(*port)))) return E_OUTOFMEMORY;

    if (FAILED(hr = CoCreateGuid(&guid)))
    {
        free(port);
        RoFailFastWithErrorContext(hr);
        return hr;
    }
    length = swprintf(name_buffer, ARRAY_SIZE(name_buffer),
            L"\\BaseNamedObjects\\[CoreUI]-PID(%lu)-TID(%lu) "
            L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(),
            (unsigned long)guid.Data1, (unsigned int)guid.Data2, (unsigned int)guid.Data3,
            (unsigned int)guid.Data4[0], (unsigned int)guid.Data4[1],
            (unsigned int)guid.Data4[2], (unsigned int)guid.Data4[3],
            (unsigned int)guid.Data4[4], (unsigned int)guid.Data4[5],
            (unsigned int)guid.Data4[6], (unsigned int)guid.Data4[7]);
    if (length < 0 || (size_t)length >= ARRAY_SIZE(name_buffer))
    {
        free(port);
        RoFailFastWithErrorContext(E_FAIL);
        return E_FAIL;
    }

    RtlInitUnicodeString(&name, name_buffer);
    InitializeObjectAttributes(&object_attributes, &name, 0, NULL, security_descriptor);
    port_attributes.Flags = core_ui_alpc_port_flags;
    port_attributes.SecurityQos.Length = sizeof(port_attributes.SecurityQos);
    port_attributes.SecurityQos.ImpersonationLevel = SecurityIdentification;
    port_attributes.SecurityQos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    port_attributes.SecurityQos.EffectiveOnly = TRUE;
    port_attributes.MaxMessageLength = 0xffff;

    status = NtAlpcCreatePort(&port->handle, &object_attributes, &port_attributes);
    if (status < 0)
    {
        hr = HRESULT_FROM_NT(status);
        if (port->handle) NtClose(port->handle);
        free(port);
        RoFailFastWithErrorContext(hr);
        return hr;
    }

    port->IUnknown_iface.lpVtbl = &core_ui_port_identity_vtbl;
    port->IExportMessagePort_iface.lpVtbl = &core_ui_message_port_vtbl;
    port->ref = 1;
    *out = &port->IExportMessagePort_iface;
    return S_OK;
}

static ULONGLONG core_ui_allocate_endpoint_id_locked(void)
{
    struct core_ui_endpoint *endpoint;
    ULONGLONG id;

    do
    {
        if (!(id = ++core_ui_next_endpoint)) continue;
        for (endpoint = core_ui_endpoints; endpoint && endpoint->id != id; endpoint = endpoint->next)
            ;
    } while (!id || endpoint);

    return id;
}

static void core_ui_endpoint_target_AddRef(struct core_ui_endpoint_target *target)
{
    InterlockedIncrement(&target->ref);
}

static void core_ui_endpoint_target_Release(struct core_ui_endpoint_target *target)
{
    if (!InterlockedDecrement(&target->ref))
    {
        core_ui_port_Release(target->port);
        free(target);
    }
}

static HRESULT WINAPI core_ui_session_CreateEndpoint(struct core_ui_interface *iface,
        core_ui_message_callback callback, void *context, void *message_port, ULONGLONG *out)
{
    struct core_ui_interface *port_iface = NULL;
    struct core_ui_endpoint_target *target;
    struct core_ui_endpoint *endpoint;
    HRESULT hr;

    TRACE("iface %p (%s), callback %p, context %p, message_port %p, out %p.\n", iface,
            core_ui_interface_name(iface), callback, context, message_port, out);
    if (!out) return E_POINTER;
    *out = 0;
    if (!callback || !message_port) return E_INVALIDARG;

    hr = IUnknown_QueryInterface((IUnknown *)message_port, &IID_IExportMessagePort,
            (void **)&port_iface);
    if (FAILED(hr)) return hr;
    if (port_iface->lpVtbl != &core_ui_message_port_vtbl)
    {
        IUnknown_Release((IUnknown *)port_iface);
        return E_NOINTERFACE;
    }

    if (!(target = calloc(1, sizeof(*target))))
    {
        core_ui_port_Release(port_iface);
        return E_OUTOFMEMORY;
    }
    if (!(endpoint = calloc(1, sizeof(*endpoint))))
    {
        core_ui_port_Release(port_iface);
        free(target);
        return E_OUTOFMEMORY;
    }
    target->ref = 1;
    target->callback = callback;
    target->context = context;
    target->port = port_iface;
    endpoint->target = target;

    AcquireSRWLockExclusive(&core_ui_endpoint_lock);
    endpoint->id = core_ui_allocate_endpoint_id_locked();
    endpoint->next = core_ui_endpoints;
    core_ui_endpoints = endpoint;
    *out = endpoint->id;
    ReleaseSRWLockExclusive(&core_ui_endpoint_lock);
    return S_OK;
}

static HRESULT WINAPI core_ui_session_CloseEndpoint(struct core_ui_interface *iface, ULONGLONG id)
{
    struct core_ui_endpoint **cursor, *endpoint = NULL;

    TRACE("iface %p (%s), endpoint %#I64x.\n", iface, core_ui_interface_name(iface), id);
    AcquireSRWLockExclusive(&core_ui_endpoint_lock);
    for (cursor = &core_ui_endpoints; *cursor; cursor = &(*cursor)->next)
    {
        if ((*cursor)->id != id) continue;
        endpoint = *cursor;
        *cursor = endpoint->next;
        break;
    }
    ReleaseSRWLockExclusive(&core_ui_endpoint_lock);

    if (!endpoint) return CORE_UI_E_ENDPOINT_NOT_FOUND;
    core_ui_endpoint_target_Release(endpoint->target);
    free(endpoint);
    return S_OK;
}

static HRESULT WINAPI core_ui_registrar_FindEndpoint(struct core_ui_interface *iface,
        const WCHAR *name, UINT32 scope, ULONGLONG *out)
{
    struct core_ui_registration *registration;
    struct core_ui_endpoint *endpoint = NULL;
    HRESULT hr = CORE_UI_E_REGISTRATION_NOT_FOUND;

    TRACE("iface %p (%s), name %s, scope %u, out %p.\n", iface,
            core_ui_registrar_interface_name(iface), debugstr_w(name), scope, out);
    if (out) *out = 0;
    if (scope != CORE_UI_SUPPORTED_REGISTRATION_SCOPE) return E_NOTIMPL;
    if (!name) return E_INVALIDARG;
    if (out && !(endpoint = calloc(1, sizeof(*endpoint)))) return E_OUTOFMEMORY;

    AcquireSRWLockExclusive(&core_ui_endpoint_lock);
    for (registration = core_ui_registrations; registration; registration = registration->next)
        if (registration->scope == scope && !wcscmp(registration->name, name)) break;
    if (registration)
    {
        hr = S_OK;
        if (out)
        {
            endpoint->id = core_ui_allocate_endpoint_id_locked();
            endpoint->target = registration->target;
            core_ui_endpoint_target_AddRef(endpoint->target);
            endpoint->next = core_ui_endpoints;
            core_ui_endpoints = endpoint;
            *out = endpoint->id;
            endpoint = NULL;
        }
    }
    ReleaseSRWLockExclusive(&core_ui_endpoint_lock);

    free(endpoint);
    return hr;
}

static HRESULT WINAPI core_ui_registrar_PublishEndpoint(struct core_ui_interface *iface,
        const WCHAR *name, ULONGLONG id, UINT32 scope)
{
    struct core_ui_registration *registration, *cursor;
    struct core_ui_endpoint *endpoint;
    size_t name_size;
    HRESULT hr = S_OK;

    TRACE("iface %p (%s), name %s, endpoint %#I64x, scope %u.\n", iface,
            core_ui_registrar_interface_name(iface), debugstr_w(name), id, scope);
    if (scope != CORE_UI_SUPPORTED_REGISTRATION_SCOPE) return E_NOTIMPL;
    if (!name) return E_INVALIDARG;

    name_size = (wcslen(name) + 1) * sizeof(*name);
    if (!(registration = calloc(1, sizeof(*registration)))) return E_OUTOFMEMORY;
    if (!(registration->name = malloc(name_size)))
    {
        free(registration);
        return E_OUTOFMEMORY;
    }
    memcpy(registration->name, name, name_size);
    registration->scope = scope;

    AcquireSRWLockExclusive(&core_ui_endpoint_lock);
    for (cursor = core_ui_registrations; cursor; cursor = cursor->next)
        if (cursor->scope == scope && !wcscmp(cursor->name, name)) break;
    if (cursor)
        hr = CORE_UI_E_REGISTRATION_EXISTS;
    else
    {
        for (endpoint = core_ui_endpoints; endpoint && endpoint->id != id; endpoint = endpoint->next)
            ;
        if (!endpoint)
            hr = CORE_UI_E_ENDPOINT_NOT_FOUND;
        else
        {
            registration->target = endpoint->target;
            core_ui_endpoint_target_AddRef(registration->target);
            registration->next = core_ui_registrations;
            core_ui_registrations = registration;
            registration = NULL;
        }
    }
    ReleaseSRWLockExclusive(&core_ui_endpoint_lock);

    if (registration)
    {
        free(registration->name);
        free(registration);
    }
    return hr;
}

static HRESULT WINAPI core_ui_registrar_RevokeEndpoint(struct core_ui_interface *iface,
        const WCHAR *name, UINT32 scope)
{
    struct core_ui_registration **cursor, *registration = NULL;

    TRACE("iface %p (%s), name %s, scope %u.\n", iface,
            core_ui_registrar_interface_name(iface), debugstr_w(name), scope);
    if (scope != CORE_UI_SUPPORTED_REGISTRATION_SCOPE) return E_NOTIMPL;
    if (!name) return E_INVALIDARG;

    AcquireSRWLockExclusive(&core_ui_endpoint_lock);
    for (cursor = &core_ui_registrations; *cursor; cursor = &(*cursor)->next)
    {
        if ((*cursor)->scope != scope || wcscmp((*cursor)->name, name)) continue;
        registration = *cursor;
        *cursor = registration->next;
        break;
    }
    ReleaseSRWLockExclusive(&core_ui_endpoint_lock);

    if (!registration) return CORE_UI_E_REGISTRATION_NOT_FOUND;
    core_ui_endpoint_target_Release(registration->target);
    free(registration->name);
    free(registration);
    return S_OK;
}

#define CORE_UI_METHODS_2 core_ui_session_method, core_ui_session_method
#define CORE_UI_METHODS_4 CORE_UI_METHODS_2, CORE_UI_METHODS_2
#define CORE_UI_METHODS_8 \
    CORE_UI_METHODS_4, CORE_UI_METHODS_4
#define CORE_UI_METHODS_16 CORE_UI_METHODS_8, CORE_UI_METHODS_8
#define CORE_UI_METHODS_32 CORE_UI_METHODS_16, CORE_UI_METHODS_16
#define CORE_UI_METHODS_64 \
    CORE_UI_METHODS_32, CORE_UI_METHODS_32
#define CORE_UI_PORT_METHODS_2 core_ui_port_method, core_ui_port_method
#define CORE_UI_PORT_METHODS_4 CORE_UI_PORT_METHODS_2, CORE_UI_PORT_METHODS_2
#define CORE_UI_PORT_METHODS_8 CORE_UI_PORT_METHODS_4, CORE_UI_PORT_METHODS_4
#define CORE_UI_PORT_METHODS_16 CORE_UI_PORT_METHODS_8, CORE_UI_PORT_METHODS_8
#define CORE_UI_PORT_METHODS_32 CORE_UI_PORT_METHODS_16, CORE_UI_PORT_METHODS_16
#define CORE_UI_PORT_METHODS_64 CORE_UI_PORT_METHODS_32, CORE_UI_PORT_METHODS_32
#define CORE_UI_REGISTRAR_METHODS_2 core_ui_registrar_method, core_ui_registrar_method
#define CORE_UI_REGISTRAR_METHODS_4 CORE_UI_REGISTRAR_METHODS_2, CORE_UI_REGISTRAR_METHODS_2
#define CORE_UI_REGISTRAR_METHODS_8 CORE_UI_REGISTRAR_METHODS_4, CORE_UI_REGISTRAR_METHODS_4
#define CORE_UI_REGISTRAR_METHODS_16 CORE_UI_REGISTRAR_METHODS_8, CORE_UI_REGISTRAR_METHODS_8
#define CORE_UI_REGISTRAR_METHODS_32 CORE_UI_REGISTRAR_METHODS_16, CORE_UI_REGISTRAR_METHODS_16
#define CORE_UI_REGISTRAR_METHODS_64 CORE_UI_REGISTRAR_METHODS_32, CORE_UI_REGISTRAR_METHODS_32
#define CORE_UI_VTBL_INIT \
    {core_ui_session_QueryInterface, core_ui_session_AddRef, core_ui_session_Release, {CORE_UI_METHODS_64}}

static const struct core_ui_vtbl core_ui_identity_vtbl = CORE_UI_VTBL_INIT;
static const struct core_ui_message_session_vtbl core_ui_message_session_vtbl =
{
    core_ui_session_QueryInterface,
    core_ui_session_AddRef,
    core_ui_session_Release,
    core_ui_session_GetMessageRegistrar,
    core_ui_session_method,
    core_ui_session_GetMessageLoopExtensions,
    {CORE_UI_METHODS_2},
    core_ui_session_CreatePort,
    {CORE_UI_METHODS_2, core_ui_session_method},
    core_ui_session_CreateEndpoint,
    core_ui_session_CreateEndpoint,
    {CORE_UI_METHODS_4, CORE_UI_METHODS_2},
    core_ui_session_CloseEndpoint,
    core_ui_session_CloseEndpoint,
    {CORE_UI_METHODS_8, CORE_UI_METHODS_4, CORE_UI_METHODS_2, core_ui_session_method},
    core_ui_session_JoinConversationAsServer,
    {CORE_UI_METHODS_4},
    core_ui_session_JoinConversationAsEagerClient,
    {CORE_UI_METHODS_16, CORE_UI_METHODS_8},
};
static const struct core_ui_vtbl core_ui_conversation_identity_vtbl =
{
    core_ui_conversation_QueryInterface, core_ui_conversation_AddRef, core_ui_conversation_Release,
    {[0 ... 63] = core_ui_conversation_method},
};
static const struct core_ui_message_conversation_vtbl core_ui_message_conversation_vtbl =
{
    core_ui_conversation_QueryInterface, core_ui_conversation_AddRef, core_ui_conversation_Release,
    core_ui_conversation_AllocateItemForPeer, core_ui_conversation_method,
    core_ui_conversation_SetItemData, core_ui_conversation_RemoveItem, core_ui_conversation_GetItem,
    {[0 ... 58] = core_ui_conversation_method},
};
static const struct core_ui_vtbl core_ui_message_session_private_vtbl = CORE_UI_VTBL_INIT;
static const struct core_ui_vtbl core_ui_message_session_private2_vtbl = CORE_UI_VTBL_INIT;
static const struct core_ui_vtbl core_ui_dispatcher_queue_interop_vtbl = CORE_UI_VTBL_INIT;
static const struct core_ui_vtbl core_ui_message_session_features_vtbl = CORE_UI_VTBL_INIT;
static const struct core_ui_vtbl core_ui_message_session_stable_vtbl = CORE_UI_VTBL_INIT;
static const struct core_ui_vtbl core_ui_port_identity_vtbl =
{
    core_ui_port_QueryInterface,
    core_ui_port_AddRef,
    core_ui_port_Release,
    {CORE_UI_PORT_METHODS_64},
};
static const struct core_ui_vtbl core_ui_message_port_vtbl =
{
    core_ui_port_QueryInterface,
    core_ui_port_AddRef,
    core_ui_port_Release,
    {CORE_UI_PORT_METHODS_64},
};
static const struct core_ui_vtbl core_ui_registrar_identity_vtbl =
{
    core_ui_registrar_QueryInterface,
    core_ui_registrar_AddRef,
    core_ui_registrar_Release,
    {CORE_UI_REGISTRAR_METHODS_64},
};
static const struct core_ui_message_registrar_vtbl core_ui_message_registrar_vtbl =
{
    core_ui_registrar_QueryInterface,
    core_ui_registrar_AddRef,
    core_ui_registrar_Release,
    core_ui_registrar_FindEndpoint,
    core_ui_registrar_method,
    core_ui_registrar_PublishEndpoint,
    core_ui_registrar_RevokeEndpoint,
    {CORE_UI_REGISTRAR_METHODS_32, CORE_UI_REGISTRAR_METHODS_16,
            CORE_UI_REGISTRAR_METHODS_8, CORE_UI_REGISTRAR_METHODS_4},
};

#define LOOP_STUBS_2 core_ui_loop_method, core_ui_loop_method
#define LOOP_STUBS_4 LOOP_STUBS_2, LOOP_STUBS_2
#define LOOP_STUBS_8 LOOP_STUBS_4, LOOP_STUBS_4
#define LOOP_STUBS_16 LOOP_STUBS_8, LOOP_STUBS_8
#define LOOP_STUBS_32 LOOP_STUBS_16, LOOP_STUBS_16

static const struct core_ui_vtbl core_ui_loop_identity_vtbl =
{
    core_ui_loop_QueryInterface, core_ui_loop_AddRef, core_ui_loop_Release,
    {LOOP_STUBS_32, LOOP_STUBS_32},
};

static const struct core_ui_loop_vtbl core_ui_loop_vtbl =
{
    core_ui_loop_QueryInterface, core_ui_loop_AddRef, core_ui_loop_Release,
    {LOOP_STUBS_2}, core_ui_loop_GetIsRunning, {LOOP_STUBS_4},
    core_ui_loop_GetThreadID, core_ui_loop_GetDispatchingThreadID,
    {LOOP_STUBS_32, LOOP_STUBS_16, LOOP_STUBS_4, LOOP_STUBS_2, core_ui_loop_method},
};

C_ASSERT(FIELD_OFFSET(struct core_ui_message_session_vtbl, GetMessageLoopExtensions) == 5 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct core_ui_message_session_vtbl, JoinConversationAsServer) == 37 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct core_ui_message_session_vtbl, JoinConversationAsEagerClient) == 42 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct core_ui_message_conversation_vtbl, GetItem) == 7 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct core_ui_loop_vtbl, GetThreadID) == 10 * sizeof(void *));
C_ASSERT(FIELD_OFFSET(struct core_ui_loop_vtbl, GetDispatchingThreadID) == 11 * sizeof(void *));

static const struct core_ui_session core_ui_session_template =
{
    {&core_ui_identity_vtbl},
    {&core_ui_message_session_vtbl},
    {&core_ui_message_session_private_vtbl},
    {&core_ui_message_session_private2_vtbl},
    {&core_ui_dispatcher_queue_interop_vtbl},
    {&core_ui_message_session_features_vtbl},
    {&core_ui_message_session_stable_vtbl},
    1,
    0,
    SRWLOCK_INIT,
    NULL,
};

static struct core_ui_registrar core_ui_registrar_singleton =
{
    {&core_ui_registrar_identity_vtbl},
    {&core_ui_message_registrar_vtbl},
    1,
};

static BOOL WINAPI core_ui_init_tls(INIT_ONCE *once, void *parameter, void **context)
{
    core_ui_tls_index = TlsAlloc();
    return core_ui_tls_index != TLS_OUT_OF_INDEXES;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    struct core_ui_session *session;

    if ((reason == DLL_THREAD_DETACH || (reason == DLL_PROCESS_DETACH && !reserved)) &&
            core_ui_tls_index != TLS_OUT_OF_INDEXES)
    {
        if ((session = TlsGetValue(core_ui_tls_index)))
        {
            TlsSetValue(core_ui_tls_index, NULL);
            core_ui_session_Release(&session->IUnknown_iface);
        }
        if (reason == DLL_PROCESS_DETACH) TlsFree(core_ui_tls_index);
    }
    return TRUE;
}

HRESULT WINAPI CoreUICreateEx(DWORD flags, void **session)
{
    struct core_ui_session *object;
    TRACE("flags %#lx, session %p.\n", flags, session);

    if (!session) return E_POINTER;
    *session = NULL;
    if ((flags & ~7u) || (flags & 6u) == 6u) return E_INVALIDARG;
    if (flags) return E_NOTIMPL;

    if (!InitOnceExecuteOnce(&core_ui_tls_once, core_ui_init_tls, NULL, NULL)) return E_OUTOFMEMORY;
    if (!(object = TlsGetValue(core_ui_tls_index)))
    {
        if (!(object = malloc(sizeof(*object)))) return E_OUTOFMEMORY;
        *object = core_ui_session_template;
        object->owner_tid = GetCurrentThreadId();
        /* The owner thread holds one reference; explicit references may outlive it. */
        if (!TlsSetValue(core_ui_tls_index, object))
        {
            free(object);
            return E_OUTOFMEMORY;
        }
    }
    *session = &object->IExportMessageSession_iface;
    core_ui_session_AddRef(*session);
    return S_OK;
}

HRESULT WINAPI CoreUICreate(void **session)
{
    return CoreUICreateEx(0, session);
}

struct dispatcher_queue_controller_statics
{
    IActivationFactory IActivationFactory_iface;
    IDispatcherQueueControllerStatics IDispatcherQueueControllerStatics_iface;
    LONG ref;
};

static inline struct dispatcher_queue_controller_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct dispatcher_queue_controller_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct dispatcher_queue_controller_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IDispatcherQueueControllerStatics ))
    {
        *out = &impl->IDispatcherQueueControllerStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct dispatcher_queue_controller_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing ref to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct dispatcher_queue_controller_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing ref to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

struct dispatcher_queue_controller
{
    IDispatcherQueueController IDispatcherQueueController_iface;
    IDispatcherQueue *queue;
    LONG ref;
};

HRESULT dispatcher_queue_create(BOOL dedicated, UINT apartment, IDispatcherQueue **out);
HRESULT dispatcher_queue_shutdown(IDispatcherQueue *queue, IAsyncAction **out);
HRESULT dispatcher_queue_get_factory(IActivationFactory **out);

static inline struct dispatcher_queue_controller *impl_from_IDispatcherQueueController( IDispatcherQueueController *iface )
{
    return CONTAINING_RECORD( iface, struct dispatcher_queue_controller, IDispatcherQueueController_iface );
}

static HRESULT WINAPI dispatcher_queue_controller_QueryInterface( IDispatcherQueueController *iface, REFIID iid, void **out )
{
    struct dispatcher_queue_controller *impl = impl_from_IDispatcherQueueController( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IDispatcherQueueController ))
    {
        *out = &impl->IDispatcherQueueController_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI dispatcher_queue_controller_AddRef( IDispatcherQueueController *iface )
{
    struct dispatcher_queue_controller *impl = impl_from_IDispatcherQueueController( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing ref to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI dispatcher_queue_controller_Release( IDispatcherQueueController *iface )
{
    struct dispatcher_queue_controller *impl = impl_from_IDispatcherQueueController( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing ref to %lu.\n", iface, ref );

    if (!ref)
    {
        IDispatcherQueue_Release( impl->queue );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI dispatcher_queue_controller_GetIids( IDispatcherQueueController *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI dispatcher_queue_controller_GetRuntimeClassName( IDispatcherQueueController *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI dispatcher_queue_controller_GetTrustLevel( IDispatcherQueueController *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI dispatcher_queue_controller_get_DispatcherQueue( IDispatcherQueueController *iface, IDispatcherQueue **value )
{
    struct dispatcher_queue_controller *impl = impl_from_IDispatcherQueueController( iface );

    if (!value) return E_POINTER;
    *value = impl->queue;
    IDispatcherQueue_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI dispatcher_queue_controller_ShutdownQueueAsync( IDispatcherQueueController *iface, IAsyncAction **operation )
{
    struct dispatcher_queue_controller *impl = impl_from_IDispatcherQueueController( iface );

    return dispatcher_queue_shutdown( impl->queue, operation );
}

static const struct IDispatcherQueueControllerVtbl dispatcher_queue_controller_vtbl =
{
    dispatcher_queue_controller_QueryInterface,
    dispatcher_queue_controller_AddRef,
    dispatcher_queue_controller_Release,
    /* IInspectable methods */
    dispatcher_queue_controller_GetIids,
    dispatcher_queue_controller_GetRuntimeClassName,
    dispatcher_queue_controller_GetTrustLevel,
    /* IDispatcherQueueController methods */
    dispatcher_queue_controller_get_DispatcherQueue,
    dispatcher_queue_controller_ShutdownQueueAsync,
};

DEFINE_IINSPECTABLE( dispatcher_queue_controller_statics, IDispatcherQueueControllerStatics, struct dispatcher_queue_controller_statics, IActivationFactory_iface )

static HRESULT WINAPI dispatcher_queue_controller_statics_CreateOnDedicatedThread( IDispatcherQueueControllerStatics *iface, IDispatcherQueueController **result )
{
    DispatcherQueueOptions options = {sizeof(options), DQTYPE_THREAD_DEDICATED, DQTAT_COM_STA};

    TRACE( "iface %p, result %p.\n", iface, result );
    return CreateDispatcherQueueController( options, result );
}

static const struct IDispatcherQueueControllerStaticsVtbl dispatcher_queue_controller_statics_vtbl =
{
    dispatcher_queue_controller_statics_QueryInterface,
    dispatcher_queue_controller_statics_AddRef,
    dispatcher_queue_controller_statics_Release,
    /* IInspectable methods */
    dispatcher_queue_controller_statics_GetIids,
    dispatcher_queue_controller_statics_GetRuntimeClassName,
    dispatcher_queue_controller_statics_GetTrustLevel,
    /* IDispatcherQueueControllerStatics methods */
    dispatcher_queue_controller_statics_CreateOnDedicatedThread,
};

static struct dispatcher_queue_controller_statics dispatcher_queue_controller_statics =
{
    {&factory_vtbl},
    {&dispatcher_queue_controller_statics_vtbl},
    1,
};

static IActivationFactory *dispatcher_queue_controller_factory = &dispatcher_queue_controller_statics.IActivationFactory_iface;

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "classid %s, factory %p.\n", debugstr_hstring( classid ), factory );

    if (!factory) return E_POINTER;
    *factory = NULL;

    if (!wcscmp( name, RuntimeClass_Windows_System_DispatcherQueue ))
        return dispatcher_queue_get_factory( factory );

    if (!wcscmp( name, RuntimeClass_Windows_System_DispatcherQueueController ))
        IActivationFactory_QueryInterface( dispatcher_queue_controller_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI CreateDispatcherQueueController( DispatcherQueueOptions options, PDISPATCHERQUEUECONTROLLER *queue_controller )
{
    struct dispatcher_queue_controller *impl;
    HRESULT hr;

    FIXME( "options.dwSize = %lu, options.threadType = %d, options.apartmentType = %d, queue_controller %p semi-stub!\n",
            options.dwSize, options.threadType, options.apartmentType, queue_controller );

    if (!queue_controller) return E_POINTER;
    if (options.dwSize != sizeof( DispatcherQueueOptions )) return E_INVALIDARG;
    if (options.threadType != DQTYPE_THREAD_DEDICATED && options.threadType != DQTYPE_THREAD_CURRENT) return E_INVALIDARG;
    *queue_controller = NULL;
    if (!(impl = calloc( 1, sizeof( *impl ) ))) return E_OUTOFMEMORY;

    hr = dispatcher_queue_create( options.threadType == DQTYPE_THREAD_DEDICATED,
            options.apartmentType, &impl->queue );
    if (FAILED( hr ))
    {
        free( impl );
        return hr;
    }

    impl->IDispatcherQueueController_iface.lpVtbl = &dispatcher_queue_controller_vtbl;
    impl->ref = 1;

    *queue_controller = &impl->IDispatcherQueueController_iface;
    TRACE( "created IDispatcherQueueController %p.\n", *queue_controller );
    return S_OK;
}
