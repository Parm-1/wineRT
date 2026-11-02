/*
 * A stub manager is an object that controls interface stubs. It is
 * identified by an OID (object identifier) and acts as the network
 * identity of the object. There can be many stub managers in a
 * process or apartment.
 *
 * Copyright 2002 Marcus Meissner
 * Copyright 2004 Mike Hearn for CodeWeavers
 * Copyright 2004 Robert Shearman (for CodeWeavers)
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

#define COBJMACROS

#include <assert.h>
#include <stdarg.h>
#include <limits.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#define USE_COM_CONTEXT_DEF
#include "objbase.h"
#include "comsvcs.h"
#include "rpc.h"

#include "wine/debug.h"
#include "wine/exception.h"

#include "initguid.h"
#include "dcom.h"
#include "combase_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

static struct list retired_managers = LIST_INIT(retired_managers);
static CRITICAL_SECTION retired_cs;
static CRITICAL_SECTION_DEBUG retired_cs_debug =
{
    0, 0, &retired_cs,
    { &retired_cs_debug.ProcessLocksList, &retired_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": retired identities") }
};
static CRITICAL_SECTION retired_cs = { &retired_cs_debug, -1, 0, 0, 0, 0 };

/* generates an ipid in the following format (similar to native version):
 * Data1 = apartment-local ipid counter
 * Data2 = apartment creator thread ID, or 0 for an MTA.
 * Data3 = process ID
 * Data4 = random value
 */
static inline HRESULT generate_ipid(struct stub_manager *m, IPID *ipid)
{
    HRESULT hr;
    hr = UuidCreate(ipid);
    if (FAILED(hr))
    {
        ERR("couldn't create IPID for stub manager %p\n", m);
        UuidCreateNil(ipid);
        return hr;
    }

    ipid->Data1 = InterlockedIncrement(&m->apt->ipidc);
    ipid->Data2 = !m->apt->multi_threaded ? (USHORT)m->apt->tid : 0;
    ipid->Data3 = (USHORT)GetCurrentProcessId();
    return S_OK;
}

/* Create outside the manager lock, then publish one stub per interface and flags. */
HRESULT stub_manager_new_ifstub(struct stub_manager *m, IRpcStubBuffer *sb, REFIID iid, DWORD dest_context,
        void *dest_context_data, MSHLFLAGS flags, struct ifstub **result)
{
    struct ifstub *stub, *existing;
    HRESULT hr;

    *result = NULL;
    if (!(stub = calloc(1, sizeof(*stub)))) return E_OUTOFMEMORY;
    if (FAILED(hr = IUnknown_QueryInterface(m->object, iid, (void **)&stub->iface))) goto done;
    if (FAILED(hr = rpc_create_serverchannel(dest_context, dest_context_data, &stub->chan))) goto done;

    stub->stubbuffer = sb;
    if (sb) IRpcStubBuffer_AddRef(sb);
    stub->flags = flags;
    stub->iid = *iid;
    if (flags & MSHLFLAGSP_REMUNKNOWN)
        stub->ipid = m->oxid_info.ipidRemUnknown;
    else if (FAILED(hr = generate_ipid(m, &stub->ipid))) goto done;

    EnterCriticalSection(&m->lock);
    if (m->disconnected)
        hr = CO_E_OBJNOTCONNECTED;
    else
    {
        LIST_FOR_EACH_ENTRY(existing, &m->ifstubs, struct ifstub, entry)
        {
            if (IsEqualIID(iid, &existing->iid) && flags == existing->flags)
            {
                *result = existing;
                break;
            }
        }
        if (!*result && SUCCEEDED(hr = m->retired ? S_OK : rpc_register_interface(iid)))
        {
            stub->registered = !m->retired;
            list_add_head(&m->ifstubs, &stub->entry);
            if (flags & MSHLFLAGS_NORMAL) m->norm_refs++;
            *result = stub;
            stub = NULL;
        }
    }
    LeaveCriticalSection(&m->lock);

done:
    if (stub)
    {
        if (stub->stubbuffer) IRpcStubBuffer_Release(stub->stubbuffer);
        if (stub->chan) IRpcChannelBuffer_Release(stub->chan);
        if (stub->iface) IUnknown_Release(stub->iface);
        free(stub);
    }
    return hr;
}

static void stub_manager_delete_ifstub(struct stub_manager *m, struct ifstub *ifstub)
{
    TRACE("m=%p, m->oid=%s, ipid=%s\n", m, wine_dbgstr_longlong(m->oid), debugstr_guid(&ifstub->ipid));

    list_remove(&ifstub->entry);

    if (ifstub->registered)
        rpc_unregister_interface(&ifstub->iid, TRUE);

    if (ifstub->stubbuffer) IRpcStubBuffer_Release(ifstub->stubbuffer);
    IUnknown_Release(ifstub->iface);
    IRpcChannelBuffer_Release(ifstub->chan);

    free(ifstub);
}

static struct ifstub *stub_manager_ipid_to_ifstub(struct stub_manager *m, const IPID *ipid)
{
    struct ifstub *result = NULL, *ifstub;

    EnterCriticalSection(&m->lock);
    LIST_FOR_EACH_ENTRY(ifstub, &m->ifstubs, struct ifstub, entry)
    {
        if (IsEqualGUID(ipid, &ifstub->ipid))
        {
            result = ifstub;
            break;
        }
    }
    LeaveCriticalSection(&m->lock);

    return result;
}

struct ifstub * stub_manager_find_ifstub(struct stub_manager *m, REFIID iid, MSHLFLAGS flags)
{
    struct ifstub  *result = NULL;
    struct ifstub  *ifstub;

    EnterCriticalSection(&m->lock);
    LIST_FOR_EACH_ENTRY( ifstub, &m->ifstubs, struct ifstub, entry )
    {
        if (IsEqualIID(iid, &ifstub->iid) && (ifstub->flags == flags))
        {
            result = ifstub;
            break;
        }
    }
    LeaveCriticalSection(&m->lock);

    return result;
}

static void stub_manager_delete(struct stub_manager *manager);

/* creates a new stub manager and adds it into the apartment. caller must
 * release stub manager when it is no longer required. the apartment and
 * external refs together take one implicit ref */
static struct stub_manager *new_stub_manager(struct apartment *apt, IUnknown *object, BOOL internal)
{
    struct stub_manager *sm, *existing;
    HRESULT hres;

    assert(apt);

    sm = calloc(1, sizeof(struct stub_manager));
    if (!sm) return NULL;

    list_init(&sm->ifstubs);
    list_init(&sm->retired_entry);

    InitializeCriticalSectionEx(&sm->lock, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);
    sm->lock.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": stub_manager");

    IUnknown_AddRef(object);
    sm->object = object;
    sm->apt    = apt;
    apartment_addref_storage(apt);
    sm->retired = apt->being_destroyed;
    sm->internal = internal;

    /* start off with 2 references because the stub is in the apartment
     * and the caller will also hold a reference */
    sm->refs   = 2;
    sm->apartment_ref = TRUE;
    sm->weakrefs = 0;

    sm->oxid_info.dwPid = GetCurrentProcessId();
    sm->oxid_info.dwTid = GetCurrentThreadId();
    /*
     * FIXME: this is a hack for marshalling IRemUnknown. In real
     * DCOM, the IPID of the IRemUnknown interface is generated like
     * any other and passed to the OXID resolver which then returns it
     * when queried. We don't have an OXID resolver yet so instead we
     * use a magic IPID reserved for IRemUnknown.
     */
    sm->oxid_info.ipidRemUnknown.Data1 = 0xffffffff;
    sm->oxid_info.ipidRemUnknown.Data2 = 0xffff;
    sm->oxid_info.ipidRemUnknown.Data3 = 0xffff;
    assert(sizeof(sm->oxid_info.ipidRemUnknown.Data4) == sizeof(apt->oxid));
    memcpy(sm->oxid_info.ipidRemUnknown.Data4, &apt->oxid, sizeof(OXID));
    sm->oxid_info.dwAuthnHint = RPC_C_AUTHN_LEVEL_NONE;
    sm->oxid_info.psa = NULL /* FIXME */;

    /* Yes, that's right, this starts at zero. that's zero EXTERNAL
     * refs, i.e., nobody has unmarshalled anything yet. We can't have
     * negative refs because the stub manager cannot be explicitly
     * killed, it has to die by somebody unmarshalling then releasing
     * the marshalled ifptr.
     */
    sm->extrefs = 0;
    sm->disconnected = FALSE;

    hres = IUnknown_QueryInterface(object, &IID_IExternalConnection, (void**)&sm->extern_conn);
    if(FAILED(hres))
        sm->extern_conn = NULL;

    EnterCriticalSection(&apt->cs);
    LIST_FOR_EACH_ENTRY(existing, &apt->stubmgrs, struct stub_manager, entry)
    {
        BOOL found;

        EnterCriticalSection(&existing->lock);
        found = existing->object == object && !existing->disconnected;
        LeaveCriticalSection(&existing->lock);
        if (!found) continue;
        ++existing->refs;
        LeaveCriticalSection(&apt->cs);
        stub_manager_delete(sm);
        return existing;
    }
    sm->oid = apt->oidc++;
    apt->object_table_initialized = TRUE;
    list_add_head(&apt->stubmgrs, &sm->entry);
    LeaveCriticalSection(&apt->cs);

    TRACE("Created new stub manager (oid=%s) at %p for object with IUnknown %p\n", wine_dbgstr_longlong(sm->oid), sm, object);
    
    return sm;
}

/* Mark before dropping the lock. No new interface can be published afterward. */
static BOOL stub_manager_disconnect_locked(struct stub_manager *m)
{
    if (m->disconnected) return FALSE;
    m->disconnected = TRUE;
    return TRUE;
}

static void stub_manager_finish_disconnect(struct stub_manager *m)
{
    struct ifstub *ifstub;

    LIST_FOR_EACH_ENTRY(ifstub, &m->ifstubs, struct ifstub, entry)
    {
        if (!ifstub->registered) continue;
        rpc_unregister_interface(&ifstub->iid, FALSE);
        ifstub->registered = FALSE;
    }
    disconnect_standard_marshal(m);
}

void stub_manager_disconnect(struct stub_manager *m, BOOL release_connections)
{
    BOOL disconnect;

    EnterCriticalSection(&m->lock);
    m->release_connections |= release_connections;
    disconnect = stub_manager_disconnect_locked(m);
    LeaveCriticalSection(&m->lock);
    if (disconnect) stub_manager_finish_disconnect(m);
}

/* caller must remove stub manager from apartment prior to calling this function */
static void stub_manager_delete(struct stub_manager *m)
{
    struct list *cursor;
    struct apartment *apt = m->apt;
    BOOL server_ref = m->server_ref;

    TRACE("destroying %p (oid=%s)\n", m, wine_dbgstr_longlong(m->oid));

    /* Publication happens at the end of apartment teardown. An unpublished
     * construction failure needs no registry lock under its caller's locks. */
    if (!list_empty(&m->retired_entry))
    {
        EnterCriticalSection(&retired_cs);
        list_remove(&m->retired_entry);
        LeaveCriticalSection(&retired_cs);
    }
    disconnect_standard_marshal(m);

    /* release every ifstub */
    while ((cursor = list_head(&m->ifstubs)))
    {
        struct ifstub *ifstub = LIST_ENTRY(cursor, struct ifstub, entry);
        stub_manager_delete_ifstub(m, ifstub);
    }

    if (m->extern_conn)
    {
        if (m->release_connections || apt->being_destroyed)
        {
            ULONG connections = !!m->extrefs + m->strongrefs;

            m->extrefs = 0;
            m->strongrefs = 0;
            while (connections--)
                IExternalConnection_ReleaseConnection(m->extern_conn, EXTCONN_STRONG, 0, FALSE);
        }
    }

    if (m->extern_conn) IExternalConnection_Release(m->extern_conn);

    CoTaskMemFree(m->oxid_info.psa);

    /* Some broken apps crash in object destructors. We have a test showing
     * that on winxp+ those crashes are caught and ignored. */
    __TRY
    {
        if (m->object) IUnknown_Release(m->object);
    }
    __EXCEPT_PAGE_FAULT
    {
        ERR("Got page fault when releasing stub!\n");
    }
    __ENDTRY

    m->lock.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection(&m->lock);

    free(m);
    if (server_ref) apartment_release_server_object();
    apartment_release_storage(apt);
}

/* increments the internal refcount */
static ULONG stub_manager_int_addref(struct stub_manager *m)
{
    ULONG refs;

    EnterCriticalSection(&m->apt->cs);
    refs = ++m->refs;
    LeaveCriticalSection(&m->apt->cs);

    TRACE("before %ld\n", refs - 1);

    return refs;
}

/* The caller keeps the apartment alive and protects a weak manager pointer
 * against deletion. Do not resurrect a manager already removed from the list. */
BOOL stub_manager_try_addref(struct stub_manager *m)
{
    BOOL alive;

    EnterCriticalSection(&m->apt->cs);
    EnterCriticalSection(&m->lock);
    if ((alive = m->refs && !m->disconnected)) ++m->refs;
    LeaveCriticalSection(&m->lock);
    LeaveCriticalSection(&m->apt->cs);
    return alive;
}

void stub_manager_release_apartment_ref(struct stub_manager *m)
{
    BOOL release;

    EnterCriticalSection(&m->apt->cs);
    release = m->apartment_ref;
    m->apartment_ref = FALSE;
    LeaveCriticalSection(&m->apt->cs);
    if (release) stub_manager_int_release(m);
}

/* Unlink before calling out. A manager used by an in-flight operation can
 * finish later; its metadata reference keeps the retired apartment valid. */
void apartment_disconnect_stub_managers(struct apartment *apt)
{
    struct stub_manager *manager;
    struct list *entry;
    BOOL release;

    for (;;)
    {
        EnterCriticalSection(&apt->cs);
        if (!(entry = list_head(&apt->stubmgrs)))
        {
            LeaveCriticalSection(&apt->cs);
            break;
        }
        manager = LIST_ENTRY(entry, struct stub_manager, entry);
        ++manager->refs;
        list_remove(entry);
        list_init(entry);
        release = manager->apartment_ref;
        manager->apartment_ref = FALSE;
        LeaveCriticalSection(&apt->cs);

        stub_manager_disconnect(manager, TRUE);
        if (release) stub_manager_int_release(manager);
        stub_manager_int_release(manager);
    }
}

void apartment_register_retired_stub_managers(struct apartment *apt)
{
    struct stub_manager *manager;

    /* Match the lookup lock order. No application code runs in this section. */
    EnterCriticalSection(&retired_cs);
    EnterCriticalSection(&apt->cs);
    LIST_FOR_EACH_ENTRY(manager, &apt->stubmgrs, struct stub_manager, entry)
    {
        assert(manager->retired);
        assert(list_empty(&manager->retired_entry));
        list_add_head(&retired_managers, &manager->retired_entry);
    }
    LeaveCriticalSection(&apt->cs);
    LeaveCriticalSection(&retired_cs);
}

/* decrements the internal refcount */
ULONG stub_manager_int_release(struct stub_manager *m)
{
    ULONG refs;
    struct apartment *apt = m->apt;
    BOOL release_server = FALSE;

    EnterCriticalSection(&apt->cs);
    refs = --m->refs;

    TRACE("after %ld\n", refs);

    /* remove from apartment so no other thread can access it... */
    if (!refs)
        list_remove(&m->entry);
    else if (refs == 1 && m->apartment_ref)
    {
        EnterCriticalSection(&m->lock);
        if (m->server_ref && !m->marshal && !m->extrefs && !m->strongrefs)
        {
            m->server_ref = FALSE;
            release_server = TRUE;
        }
        LeaveCriticalSection(&m->lock);
    }

    LeaveCriticalSection(&apt->cs);

    /* ... so now we can delete it without being inside the apartment critsec */
    if (!refs)
        stub_manager_delete(m);
    else if (release_server)
        apartment_release_server_object();

    return refs;
}

/* gets the stub manager associated with an object - caller must have
 * a reference to the apartment while a reference to the stub manager is held.
 * it must also call release on the stub manager when it is no longer needed */
static struct stub_manager *get_stub_manager_for_identity(struct apartment *apt, IUnknown *object,
        BOOL alloc, BOOL internal)
{
    struct stub_manager *result = NULL, *m;

    EnterCriticalSection(&apt->cs);
    LIST_FOR_EACH_ENTRY(m, &apt->stubmgrs, struct stub_manager, entry)
    {
        BOOL found;

        EnterCriticalSection(&m->lock);
        found = m->object == object && !m->disconnected;
        LeaveCriticalSection(&m->lock);
        if (found)
        {
            result = m;
            stub_manager_int_addref(result);
            break;
        }
    }
    LeaveCriticalSection(&apt->cs);

    if (result)
    {
        TRACE("found %p for object %p\n", result, object);
    }
    else if (alloc)
    {
        TRACE("not found, creating new stub manager...\n");
        result = new_stub_manager(apt, object, internal);
    }
    else
    {
        TRACE("not found for object %p\n", object);
    }

    return result;
}

static struct stub_manager *get_stub_manager_for_object(struct apartment *apt, IUnknown *obj,
        BOOL alloc, BOOL internal)
{
    struct stub_manager *manager;
    IUnknown *identity;
    HRESULT hr;

    if (FAILED(hr = IUnknown_QueryInterface(obj, &IID_IUnknown, (void **)&identity)))
    {
        ERR("QueryInterface(IID_IUnknown) failed: %#lx\n", hr);
        return NULL;
    }
    manager = get_stub_manager_for_identity(apt, identity, alloc, internal);
    IUnknown_Release(identity);
    return manager;
}

void stub_manager_disconnect_object(struct apartment *apt, IUnknown *object)
{
    struct stub_manager *manager;
    IUnknown *identity;

    if (FAILED(IUnknown_QueryInterface(object, &IID_IUnknown, (void **)&identity))) return;
    if ((manager = get_stub_manager_for_identity(apt, identity, FALSE, FALSE)))
    {
        stub_manager_disconnect(manager, FALSE);
        stub_manager_release_apartment_ref(manager);
        stub_manager_int_release(manager);
    }
    /* Destruction can call the surrogate. Keep the argument's canonical
     * reference alive until that call has returned. */
    IUnknown_Release(identity);
}

struct stub_manager *get_stub_manager_from_object(struct apartment *apt, IUnknown *object, BOOL alloc)
{
    return get_stub_manager_for_object(apt, object, alloc, FALSE);
}

struct stub_manager *get_internal_stub_manager(struct apartment *apt, IUnknown *object)
{
    return get_stub_manager_for_object(apt, object, TRUE, TRUE);
}

/* Called with the manager lock held. Counter updates cannot call user code. */
void stub_manager_addref_server_object(struct stub_manager *manager)
{
    if (!manager->internal && !manager->server_ref)
    {
        manager->server_ref = TRUE;
        apartment_addref_server_object();
    }
}

/* gets the stub manager associated with an object id - caller must have
 * a reference to the apartment while a reference to the stub manager is held.
 * it must also call release on the stub manager when it is no longer needed */
struct stub_manager * get_stub_manager(struct apartment *apt, OID oid)
{
    struct stub_manager *result = NULL, *m;

    EnterCriticalSection(&apt->cs);
    LIST_FOR_EACH_ENTRY(m, &apt->stubmgrs, struct stub_manager, entry)
    {
        if (m->oid == oid)
        {
            result = m;
            stub_manager_int_addref(result);
            break;
        }
    }
    LeaveCriticalSection(&apt->cs);

    if (result)
        TRACE("found %p for oid %s\n", result, wine_dbgstr_longlong(oid));
    else
        TRACE("not found for oid %s\n", wine_dbgstr_longlong(oid));

    return result;
}

/* RPC references share one connection. Each table-strong entry or explicit
 * lock has its own connection; weak entries have none. */
ULONG stub_manager_ext_addref(struct stub_manager *m, ULONG refs, MSHLFLAGS flags)
{
    ULONG rc, connections = 0;

    EnterCriticalSection(&m->apt->cs);
    EnterCriticalSection(&m->lock);

    if (m->disconnected)
    {
        LeaveCriticalSection(&m->lock);
        LeaveCriticalSection(&m->apt->cs);
        return 0;
    }

    refs = min(refs, ULONG_MAX - 1 - m->extrefs - m->strongrefs - m->weakrefs);
    if (!m->apartment_ref && refs)
    {
        m->apartment_ref = TRUE;
        ++m->refs;
    }

    if (flags == MSHLFLAGS_TABLEWEAK)
        m->weakrefs += refs;
    else
    {
        if (flags == MSHLFLAGS_TABLESTRONG)
        {
            m->strongrefs += refs;
            connections = refs;
        }
        else
        {
            connections = refs && !m->extrefs;
            m->extrefs += refs;
        }
        if (refs) stub_manager_addref_server_object(m);
    }
    rc = m->extrefs + m->strongrefs + m->weakrefs;

    LeaveCriticalSection(&m->lock);
    LeaveCriticalSection(&m->apt->cs);

    TRACE("added %lu refs to %p (oid %s), rc is now %lu\n", refs, m, wine_dbgstr_longlong(m->oid), rc);

    if (m->extern_conn)
        while (connections--)
            IExternalConnection_AddConnection(m->extern_conn, EXTCONN_STRONG, 0);

    return rc;
}

/* remove some external references */
ULONG stub_manager_ext_release(struct stub_manager *m, ULONG refs, MSHLFLAGS flags, BOOL last_unlock_releases)
{
    BOOL disconnect, release = FALSE;
    ULONG rc, connections = 0;

    EnterCriticalSection(&m->apt->cs);
    EnterCriticalSection(&m->lock);

    if (flags == MSHLFLAGS_TABLEWEAK)
    {
        refs = min(refs, m->weakrefs);
        m->weakrefs -= refs;
    }
    else if (flags == MSHLFLAGS_TABLESTRONG)
    {
        refs = min(refs, m->strongrefs);
        m->strongrefs -= refs;
        connections = refs;
    }
    else
    {
        refs = min(refs, m->extrefs);
        m->extrefs -= refs;
        connections = refs && !m->extrefs;
    }
    rc = m->extrefs + m->strongrefs;
    if (!last_unlock_releases)
        rc += m->weakrefs;

    disconnect = connections && !m->extrefs && !m->strongrefs && last_unlock_releases && !m->extern_conn;
    if (disconnect) disconnect = stub_manager_disconnect_locked(m);

    if (!rc && (!m->marshal || disconnect) && !(m->extern_conn && last_unlock_releases && m->weakrefs))
    {
        release = m->apartment_ref;
        m->apartment_ref = FALSE;
    }

    LeaveCriticalSection(&m->lock);
    LeaveCriticalSection(&m->apt->cs);

    TRACE("removed %lu refs from %p (oid %s), rc is now %lu\n", refs, m, wine_dbgstr_longlong(m->oid), rc);

    if (disconnect) stub_manager_finish_disconnect(m);
    if (m->extern_conn)
        while (connections--)
            IExternalConnection_ReleaseConnection(m->extern_conn, EXTCONN_STRONG, 0, last_unlock_releases);

    if (release) stub_manager_int_release(m);

    return rc;
}

/* gets the stub manager associated with an ipid - caller must have
 * a reference to the apartment while a reference to the stub manager is held.
 * it must also call release on the stub manager when it is no longer needed */
static struct stub_manager *get_stub_manager_from_ipid(struct apartment *apt, const IPID *ipid, struct ifstub **ifstub)
{
    struct stub_manager *result = NULL, *m;

    EnterCriticalSection(&apt->cs);
    LIST_FOR_EACH_ENTRY(m, &apt->stubmgrs, struct stub_manager, entry)
    {
        if ((*ifstub = stub_manager_ipid_to_ifstub(m, ipid)))
        {
            result = m;
            stub_manager_int_addref(result);
            break;
        }
    }
    LeaveCriticalSection(&apt->cs);

    if (result)
        TRACE("found %p for ipid %s\n", result, debugstr_guid(ipid));
    else
        TRACE("not found for ipid %s\n", debugstr_guid(ipid));

    return result;
}

struct stub_manager *get_stub_manager_from_stdobjref(struct apartment *apt, const STDOBJREF *stdobjref)
{
    struct stub_manager *m;
    struct ifstub *ifstub;

    /* Use the OID as a lookup hint, but identify the export by its IPID. */
    if ((m = get_stub_manager(apt, stdobjref->oid)))
    {
        if (stub_manager_ipid_to_ifstub(m, &stdobjref->ipid)) return m;
        stub_manager_int_release(m);
    }
    return get_stub_manager_from_ipid(apt, &stdobjref->ipid, &ifstub);
}

/* These identities can release their old packets, but cannot dispatch calls
 * in a later apartment which happens to reuse the original OXID. */
static struct stub_manager *find_retired_stub_manager(const IPID *ipid, const OXID *oxid)
{
    struct stub_manager *manager, *result = NULL;

    EnterCriticalSection(&retired_cs);
    LIST_FOR_EACH_ENTRY(manager, &retired_managers, struct stub_manager, retired_entry)
    {
        if (oxid && manager->apt->oxid != *oxid) continue;
        if (stub_manager_ipid_to_ifstub(manager, ipid) && stub_manager_try_addref(manager))
        {
            result = manager;
            break;
        }
    }
    LeaveCriticalSection(&retired_cs);
    return result;
}

struct stub_manager *get_retired_stub_manager(const STDOBJREF *stdobjref)
{
    return find_retired_stub_manager(&stdobjref->ipid, &stdobjref->oxid);
}

static HRESULT ipid_to_ifstub(const IPID *ipid, struct apartment **stub_apt,
                              struct stub_manager **stubmgr_ret, struct ifstub **ifstub)
{
    struct stub_manager *retired;

    if ((retired = find_retired_stub_manager(ipid, NULL)))
    {
        stub_manager_int_release(retired);
        *stub_apt = NULL;
        return RPC_E_DISCONNECTED;
    }
    /* FIXME: hack for IRemUnknown */
    if (ipid->Data2 == 0xffff)
        *stub_apt = apartment_findfromoxid(*(const OXID *)ipid->Data4);
    else if (!ipid->Data2 && (ipid->Data3 == (USHORT)GetCurrentProcessId()))
        *stub_apt = apartment_get_mta();
    else
        *stub_apt = apartment_findfromtid(ipid->Data2);
    if (!*stub_apt)
    {
        TRACE("Couldn't find apartment corresponding to TID 0x%04x, PID 0x%04x\n", ipid->Data2, ipid->Data3);
        return RPC_E_INVALID_OBJECT;
    }
    *stubmgr_ret = get_stub_manager_from_ipid(*stub_apt, ipid, ifstub);
    if (!*stubmgr_ret)
    {
        apartment_release(*stub_apt);
        *stub_apt = NULL;
        return RPC_E_INVALID_OBJECT;
    }
    return S_OK;
}

static HRESULT ipid_to_stub_manager(const IPID *ipid, struct apartment **stub_apt, struct stub_manager **stub)
{
    struct ifstub *ifstub;
    return ipid_to_ifstub(ipid, stub_apt, stub, &ifstub);
}

/* gets the apartment, stub and channel of an object. the caller must
 * release the references to all objects (except iface) if the function
 * returned success, otherwise no references are returned. */
HRESULT ipid_get_dispatch_params(const IPID *ipid, struct apartment **stub_apt,
        struct stub_manager **manager, IRpcStubBuffer **stub, IRpcChannelBuffer **chan,
        IID *iid, IUnknown **iface)
{
    struct stub_manager *stubmgr;
    struct ifstub *ifstub;
    struct apartment *apt;
    HRESULT hr;

    hr = ipid_to_ifstub(ipid, &apt, &stubmgr, &ifstub);
    if (hr != S_OK) return RPC_E_DISCONNECTED;

    *stub = ifstub->stubbuffer;
    IRpcStubBuffer_AddRef(*stub);
    *chan = ifstub->chan;
    IRpcChannelBuffer_AddRef(*chan);
    *stub_apt = apt;
    *iid = ifstub->iid;
    *iface = ifstub->iface;

    if (manager)
        *manager = stubmgr;
    else
        stub_manager_int_release(stubmgr);
    return S_OK;
}

HRESULT ipid_get_dest_context(const IPID *ipid, MSHCTX *dest_context, void **dest_context_data)
{
    struct stub_manager *stubmgr;
    struct ifstub *ifstub;
    struct apartment *apt;
    void *data;
    HRESULT hr;
    DWORD ctx;

    hr = ipid_to_ifstub(ipid, &apt, &stubmgr, &ifstub);
    if (hr != S_OK) return RPC_E_DISCONNECTED;

    hr = IRpcChannelBuffer_GetDestCtx(ifstub->chan, &ctx, &data);
    if (SUCCEEDED(hr))
    {
        *dest_context = ctx;
        *dest_context_data = data;
    }

    stub_manager_int_release(stubmgr);
    apartment_release(apt);

    return hr;
}

/* returns TRUE if it is possible to unmarshal, FALSE otherwise. */
BOOL stub_manager_notify_unmarshal(struct stub_manager *m, const IPID *ipid)
{
    BOOL ret = TRUE;
    struct ifstub *ifstub;

    if (!(ifstub = stub_manager_ipid_to_ifstub(m, ipid)))
    {
        ERR("attempted unmarshal of unknown IPID %s\n", debugstr_guid(ipid));
        return FALSE;
    }

    EnterCriticalSection(&m->lock);

    /* track normal marshals so we can enforce rules whilst in-process */
    if (ifstub->flags & MSHLFLAGS_NORMAL)
    {
        if (m->norm_refs)
            m->norm_refs--;
        else
        {
            ERR("attempted invalid normal unmarshal, norm_refs is zero\n");
            ret = FALSE;
        }
    }

    LeaveCriticalSection(&m->lock);

    return ret;
}

/* handles refcounting for CoReleaseMarshalData */
void stub_manager_release_marshal_data(struct stub_manager *m, ULONG refs, const IPID *ipid, BOOL tableweak)
{
    struct ifstub *ifstub;

    if (!(ifstub = stub_manager_ipid_to_ifstub(m, ipid)))
        return;

    if (ifstub->flags & MSHLFLAGS_TABLEWEAK)
        stub_manager_ext_release(m, 1, MSHLFLAGS_TABLEWEAK, FALSE);
    else if (ifstub->flags & MSHLFLAGS_TABLESTRONG)
        stub_manager_ext_release(m, 1, MSHLFLAGS_TABLESTRONG, TRUE);
    else
        stub_manager_ext_release(m, refs, MSHLFLAGS_NORMAL, !tableweak);
}

/* is an ifstub table marshaled? */
BOOL stub_manager_is_table_marshaled(struct stub_manager *m, const IPID *ipid)
{
    struct ifstub *ifstub = stub_manager_ipid_to_ifstub(m, ipid);
 
    assert(ifstub);

    return ifstub->flags & (MSHLFLAGS_TABLESTRONG | MSHLFLAGS_TABLEWEAK);
}

/*****************************************************************************
 *
 * IRundown / IRemUnknown implementation
 *
 *
 * Note: this object is not related to the lifetime of a stub_manager, but it
 * interacts with stub managers.
 */

typedef struct
{
    IRundown IRundown_iface;
    LONG refs;
} Rundown;

static inline Rundown *impl_from_IRundown(IRundown *iface)
{
    return CONTAINING_RECORD(iface, Rundown, IRundown_iface);
}

static HRESULT WINAPI Rundown_QueryInterface(IRundown *iface, REFIID riid, void **ppv)
{
    TRACE("%p, %s, %p\n", iface, debugstr_guid(riid), ppv);

    if (IsEqualIID(riid, &IID_IUnknown) ||
        IsEqualIID(riid, &IID_IRemUnknown) ||
        IsEqualIID(riid, &IID_IRemUnknown2) ||
        IsEqualIID(riid, &IID_IRemUnknownN) ||
        IsEqualIID(riid, &IID_IRundown))
    {
        *ppv = iface;
        IRundown_AddRef(iface);
        return S_OK;
    }

    if (!IsEqualIID(riid, &IID_IExternalConnection))
        FIXME("No interface for iid %s\n", debugstr_guid(riid));

    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Rundown_AddRef(IRundown *iface)
{
    ULONG refs;
    Rundown *rundown = impl_from_IRundown(iface);

    refs = InterlockedIncrement(&rundown->refs);

    TRACE("%p before: %ld\n", iface, refs-1);
    return refs;
}

static ULONG WINAPI Rundown_Release(IRundown *iface)
{
    ULONG refs;
    Rundown *rundown = impl_from_IRundown(iface);

    refs = InterlockedDecrement(&rundown->refs);
    if (!refs)
        free(rundown);

    TRACE("%p after: %ld\n", iface, refs);
    return refs;
}

static HRESULT WINAPI Rundown_RemQueryInterface(IRundown *iface,
    REFIPID ripid, ULONG cRefs, USHORT cIids, IID *iids /* [size_is(cIids)] */,
    REMQIRESULT **ppQIResults /* [size_is(,cIids)] */)
{
    HRESULT hr;
    USHORT i;
    USHORT successful_qis = 0;
    struct apartment *apt;
    struct stub_manager *stubmgr;
    struct ifstub *ifstub;
    DWORD dest_context;
    void *dest_context_data;

    TRACE("%p, %s, %ld, %d, %p, %p.\n", iface, debugstr_guid(ripid), cRefs, cIids, iids, ppQIResults);

    hr = ipid_to_ifstub(ripid, &apt, &stubmgr, &ifstub);
    if (hr != S_OK) return hr;

    IRpcChannelBuffer_GetDestCtx(ifstub->chan, &dest_context, &dest_context_data);

    *ppQIResults = CoTaskMemAlloc(sizeof(REMQIRESULT) * cIids);

    for (i = 0; i < cIids; i++)
    {
        HRESULT hrobj = marshal_object(apt, &(*ppQIResults)[i].std, &iids[i],
                                       stubmgr->object, dest_context, dest_context_data, MSHLFLAGS_NORMAL);
        if (hrobj == S_OK)
            successful_qis++;
        (*ppQIResults)[i].hResult = hrobj;
    }

    stub_manager_int_release(stubmgr);
    apartment_release(apt);

    if (successful_qis == cIids)
        return S_OK; /* we got all requested interfaces */
    else if (successful_qis == 0)
        return E_NOINTERFACE; /* we didn't get any interfaces */
    else
        return S_FALSE; /* we got some interfaces */
}

static HRESULT WINAPI Rundown_RemAddRef(IRundown *iface,
    USHORT cInterfaceRefs,
    REMINTERFACEREF* InterfaceRefs /* [size_is(cInterfaceRefs)] */,
    HRESULT *pResults /* [size_is(cInterfaceRefs)] */)
{
    HRESULT hr = S_OK;
    USHORT i;

    TRACE("%p, %d, %p, %p\n", iface, cInterfaceRefs, InterfaceRefs, pResults);

    for (i = 0; i < cInterfaceRefs; i++)
    {
        struct apartment *apt;
        struct stub_manager *stubmgr;

        pResults[i] = ipid_to_stub_manager(&InterfaceRefs[i].ipid, &apt, &stubmgr);
        if (pResults[i] != S_OK)
        {
            hr = S_FALSE;
            continue;
        }

        stub_manager_ext_addref(stubmgr, InterfaceRefs[i].cPublicRefs, MSHLFLAGS_NORMAL);
        if (InterfaceRefs[i].cPrivateRefs)
            FIXME("Adding %ld refs securely not implemented\n", InterfaceRefs[i].cPrivateRefs);

        stub_manager_int_release(stubmgr);
        apartment_release(apt);
    }

    return hr;
}

static HRESULT WINAPI Rundown_RemRelease(IRundown *iface,
    USHORT cInterfaceRefs,
    REMINTERFACEREF* InterfaceRefs /* [size_is(cInterfaceRefs)] */)
{
    HRESULT hr = S_OK;
    USHORT i;

    TRACE("%p, %d, %p\n", iface, cInterfaceRefs, InterfaceRefs);

    for (i = 0; i < cInterfaceRefs; i++)
    {
        struct apartment *apt;
        struct stub_manager *stubmgr;

        hr = ipid_to_stub_manager(&InterfaceRefs[i].ipid, &apt, &stubmgr);
        if (hr != S_OK)
        {
            hr = E_INVALIDARG;
            /* FIXME: we should undo any changes already made in this function */
            break;
        }

        stub_manager_ext_release(stubmgr, InterfaceRefs[i].cPublicRefs, MSHLFLAGS_NORMAL, TRUE);
        if (InterfaceRefs[i].cPrivateRefs)
            FIXME("Releasing %ld refs securely not implemented\n", InterfaceRefs[i].cPrivateRefs);

        stub_manager_int_release(stubmgr);
        apartment_release(apt);
    }

    return hr;
}

static HRESULT WINAPI Rundown_RemQueryInterface2(IRundown *iface, REFIPID ripid,
        unsigned short cIids, IID *iids, HRESULT *phr, MInterfacePointer **ppMIF)
{
    FIXME("%p, %p, %hu, %p, %p, %p\n", iface, ripid, cIids, iids, phr, ppMIF);
    return E_NOTIMPL;
}

static HRESULT WINAPI Rundown_AcknowledgeMarshalingSets(IRundown *iface,
        WORD cMarshalingSets, DWORD64 *pMarshalingSets)
{
    FIXME("%p, %hu, %p\n", iface, cMarshalingSets, pMarshalingSets);
    return E_NOTIMPL;
}

static HRESULT WINAPI Rundown_RemChangeRef(IRundown *iface, DWORD flags,
        WORD cInterfaceRefs, REMINTERFACEREF InterfaceRefs[])
{
    FIXME("%p, %lu, %hu, %p\n", iface, flags, cInterfaceRefs, InterfaceRefs);
    return E_NOTIMPL;
}

static BOOL WINAPI init_process_secret(PINIT_ONCE init_once, void *param, void **ctx)
{
    GUID *secret = param;
    return SUCCEEDED(UuidCreate(secret));
}

void get_process_secret(GUID *process_secret)
{
    static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
    static GUID secret;

    InitOnceExecuteOnce(&init_once, init_process_secret, &secret, NULL);
    *process_secret = secret;
}

static HRESULT WINAPI Rundown_DoCallback(IRundown *iface, XAptCallback *pCallbackData)
{
    HRESULT (WINAPI *callback)(void *) = (void*)(ULONG_PTR)pCallbackData->pfnCallback;
    void *param = (void *)(ULONG_PTR)pCallbackData->pParam;
    IComThreadingInfo *cti = NULL;
    GUID thread_id, secret;
    IObjContext *context;
    HRESULT hr;

    TRACE("%p, %p\n", iface, pCallbackData);

    get_process_secret(&secret);
    if (!IsEqualIID(&secret, &pCallbackData->guidProcessSecret))
        return E_FAIL;
    if (FAILED((hr = CoGetContextToken((ULONG_PTR *)&context))))
        return hr;
    if (pCallbackData->pServerCtx != (ULONG_PTR)context)
    {
        ERR("context token doesn't match\n");
        return E_FAIL;
    }

    if (IsEqualIID(&IID_IEnterActivityWithNoLock, &pCallbackData->iid))
    {
        hr = IObjContext_QueryInterface(context, &IID_IComThreadingInfo, (void **)&cti);
        if (FAILED(hr))
            return hr;
        hr = IComThreadingInfo_GetCurrentLogicalThreadId(cti, &thread_id);
        if (SUCCEEDED(hr))
            hr = IComThreadingInfo_SetCurrentLogicalThreadId(cti, &IID_IEnterActivityWithNoLock);
        if (FAILED(hr))
        {
            IComThreadingInfo_Release(cti);
            return hr;
        }
    }

    hr = callback(param);

    if (cti)
    {
        IComThreadingInfo_SetCurrentLogicalThreadId(cti, &thread_id);
        IComThreadingInfo_Release(cti);
    }
    return hr;
}

static HRESULT WINAPI Rundown_DoNonreentrantCallback(IRundown *iface, XAptCallback *pCallbackData)
{
    FIXME("%p, %p\n", iface, pCallbackData);
    return IRundown_DoCallback(iface, pCallbackData);
}

static HRESULT WINAPI Rundown_GetInterfaceNameFromIPID(IRundown *iface,
        REFIPID ripid, HSTRING *interfaceName)
{
    FIXME("%p, %p %p\n", iface, ripid, interfaceName);
    return E_NOTIMPL;
}

static HRESULT WINAPI Rundown_RundownOid(IRundown *iface,
        DWORD cOid, OID aOid[], BYTE aRundownStatus[])
{
    FIXME("%p, %lu, %p %p\n", iface, cOid, aOid, aRundownStatus);
    return E_NOTIMPL;
}

static const IRundownVtbl Rundown_Vtbl =
{
    Rundown_QueryInterface,
    Rundown_AddRef,
    Rundown_Release,
    Rundown_RemQueryInterface,
    Rundown_RemAddRef,
    Rundown_RemRelease,
    Rundown_RemQueryInterface2,
    Rundown_AcknowledgeMarshalingSets,
    Rundown_RemChangeRef,
    Rundown_DoCallback,
    Rundown_DoNonreentrantCallback,
    Rundown_GetInterfaceNameFromIPID,
    Rundown_RundownOid
};

/* construct an IRundown object with one outstanding reference */
static HRESULT Rundown_Construct(IRundown **rundown)
{
    Rundown *object = malloc(sizeof(*object));

    if (!object)
        return E_OUTOFMEMORY;

    object->IRundown_iface.lpVtbl = &Rundown_Vtbl;
    object->refs = 1;

    *rundown = &object->IRundown_iface;
    return S_OK;
}

/* starts the IRemUnknown listener for the current apartment */
HRESULT start_apartment_remote_unknown(struct apartment *apt)
{
    IRundown *pRundown;
    HRESULT hr = S_OK;

    EnterCriticalSection(&apt->cs);
    if (!apt->remunk_exported)
    {
        /* create the IRundown object */
        hr = Rundown_Construct(&pRundown);
        if (hr == S_OK)
        {
            STDOBJREF stdobjref; /* dummy - not used */
            /* register it with the stub manager */
            hr = marshal_internal_object(apt, &stdobjref, &IID_IRundown, (IUnknown *)pRundown,
                    MSHCTX_DIFFERENTMACHINE, NULL, MSHLFLAGS_NORMAL|MSHLFLAGSP_REMUNKNOWN);
            /* release our reference to the object as the stub manager will manage the life cycle for us */
            IRundown_Release(pRundown);
            if (hr == S_OK)
                apt->remunk_exported = TRUE;
        }
    }
    LeaveCriticalSection(&apt->cs);
    return hr;
}
