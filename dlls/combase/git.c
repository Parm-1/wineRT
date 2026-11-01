/*
 * Implementation of the StdGlobalInterfaceTable object
 *
 * The GlobalInterfaceTable (GIT) object is used to marshal interfaces between
 * threading apartments (contexts). When you want to pass an interface but not
 * as a parameter, it wouldn't get marshalled automatically, so you can use this
 * object to insert the interface into a table, and you get back a cookie.
 * Then when it's retrieved, it'll be unmarshalled into the right apartment.
 *
 * Copyright 2003 Mike Hearn <mike@theoretic.com>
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

#include <assert.h>
#include <stdlib.h>

#define COBJMACROS
#include "objbase.h"
#include "ctxtcall.h"
#include "combase_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

struct git_entry
{
    struct list entry;
    LONG refs;
    DWORD cookie;
    IID iid;
    struct apartment *apartment;
    IContextCallback *context;
    ULONG_PTR context_token;
    IUnknown *object;
    IStream *stream;
    unsigned int active_gets, owner_calls;
    BOOL revoked;
};

static struct list git_entries = LIST_INIT(git_entries);
static DWORD next_cookie = 0xf100;

static CRITICAL_SECTION git_cs;
static CRITICAL_SECTION_DEBUG git_cs_debug =
{
    0, 0, &git_cs,
    { &git_cs_debug.ProcessLocksList, &git_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": global interface table") }
};
static CRITICAL_SECTION git_cs = { &git_cs_debug, -1, 0, 0, 0, 0 };

/* The registry owns one reference.
 * Method references keep the context and entry alive after apartment teardown. */
static void git_entry_release(struct git_entry *entry)
{
    if (!InterlockedDecrement(&entry->refs))
    {
        assert(!entry->object && !entry->stream && !entry->apartment);
        if (entry->context) IContextCallback_Release(entry->context);
        free(entry);
    }
}

static struct git_entry *git_find_entry(DWORD cookie, BOOL include_revoked)
{
    struct git_entry *entry;

    LIST_FOR_EACH_ENTRY(entry, &git_entries, struct git_entry, entry)
        if (entry->cookie == cookie && (include_revoked || !entry->revoked)) return entry;
    return NULL;
}

struct git_resources
{
    struct apartment *apartment;
    IUnknown *object;
    IStream *stream;
};

/* Called with git_cs held. Resource release is always outside the lock. */
static BOOL git_detach_entry(struct git_entry *entry, struct git_resources *resources)
{
    if (!entry->apartment) return FALSE;
    assert(!entry->owner_calls);
    resources->apartment = entry->apartment;
    resources->object = entry->object;
    resources->stream = entry->stream;
    entry->apartment = NULL;
    entry->object = NULL;
    entry->stream = NULL;
    entry->revoked = TRUE;
    list_remove(&entry->entry);
    return TRUE;
}

static HRESULT git_release_resources(const struct git_resources *resources)
{
    HRESULT hr = S_OK;

    if (resources->stream)
    {
        hr = release_marshal_data(resources->stream, resources->apartment);
        IStream_Release(resources->stream);
    }
    if (resources->object) IUnknown_Release(resources->object);
    return hr;
}

void apartment_revoke_global_interfaces(struct apartment *apt)
{
    struct git_entry *entry;
    struct git_resources resources;
    BOOL found;

    for (;;)
    {
        found = FALSE;
        EnterCriticalSection(&git_cs);
        LIST_FOR_EACH_ENTRY(entry, &git_entries, struct git_entry, entry)
        {
            if (entry->apartment != apt) continue;
            found = git_detach_entry(entry, &resources);
            break;
        }
        LeaveCriticalSection(&git_cs);
        if (!found) break;
        git_release_resources(&resources);
        git_entry_release(entry);
    }
}

static HRESULT git_call_context(struct git_entry *entry, ULONG_PTR current_token,
        PFNCONTEXTCALL callback, ComCallData *data)
{
    if (current_token == entry->context_token) return callback(data);
    return IContextCallback_ContextCallback(entry->context, callback, data, &IID_IContextCallback, 5, NULL);
}

static void git_finish_get(struct git_entry *entry)
{
    EnterCriticalSection(&git_cs);
    assert(entry->active_gets);
    --entry->active_gets;
    LeaveCriticalSection(&git_cs);
    git_entry_release(entry);
}

static HRESULT git_marshal_object(struct git_entry *entry, IMarshal *marshal, IStream **result)
{
    static const LARGE_INTEGER zero;
    IStream *stream;
    HRESULT hr;

    if (FAILED(hr = CreateStreamOnHGlobal(NULL, TRUE, &stream))) return hr;
    hr = marshal_interface(marshal, stream, &entry->iid, entry->object, MSHCTX_INPROC, NULL, MSHLFLAGS_TABLESTRONG);
    if (hr != S_OK)
    {
        IStream_Release(stream);
        return hr;
    }
    /* Seeking to zero cannot fail for this privately created memory stream. */
    IStream_Seek(stream, zero, STREAM_SEEK_SET, NULL);
    *result = stream;
    return S_OK;
}

struct git_get_data
{
    struct git_entry *entry;
    const IID *iid;
    void **object;
    IStream *stream;
    BOOL local;
};

static HRESULT WINAPI git_get_callback(ComCallData *data)
{
    struct git_get_data *params = data->pUserDefined;
    struct git_entry *entry = params->entry;
    IStream *stream = NULL;
    IMarshal *marshal;
    HRESULT hr;

    EnterCriticalSection(&git_cs);
    if (entry->revoked || !entry->apartment)
    {
        LeaveCriticalSection(&git_cs);
        return E_INVALIDARG;
    }
    if (!params->local && entry->stream)
    {
        hr = IStream_Clone(entry->stream, &params->stream);
        LeaveCriticalSection(&git_cs);
        return hr;
    }
    ++entry->owner_calls;
    LeaveCriticalSection(&git_cs);

    if (params->local)
        hr = IUnknown_QueryInterface(entry->object, params->iid, params->object);
    else
    {
        hr = CoGetStandardMarshal(&entry->iid, entry->object, MSHCTX_INPROC, NULL, MSHLFLAGS_TABLESTRONG, &marshal);
        if (SUCCEEDED(hr))
        {
            hr = git_marshal_object(entry, marshal, &stream);
            IMarshal_Release(marshal);
        }
    }

    EnterCriticalSection(&git_cs);
    --entry->owner_calls;
    if (stream)
    {
        if (entry->revoked)
            hr = E_INVALIDARG;
        else
        {
            /* Concurrent first gets may marshal independently. Publish once;
             * release a losing packet in this context without holding git_cs. */
            if (!entry->stream)
            {
                entry->stream = stream;
                stream = NULL;
            }
            hr = IStream_Clone(entry->stream, &params->stream);
        }
    }
    LeaveCriticalSection(&git_cs);
    if (stream)
    {
        CoReleaseMarshalData(stream);
        IStream_Release(stream);
    }
    return hr;
}

static HRESULT WINAPI git_QueryInterface(IGlobalInterfaceTable *iface, REFIID iid, void **obj)
{
    if (!obj) return E_INVALIDARG;
    *obj = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IGlobalInterfaceTable))
        return E_NOINTERFACE;
    *obj = iface;
    return S_OK;
}

static ULONG WINAPI git_AddRef(IGlobalInterfaceTable *iface)
{
    return 1;
}

static ULONG WINAPI git_Release(IGlobalInterfaceTable *iface)
{
    return 1;
}

static HRESULT WINAPI git_RegisterInterfaceInGlobal(IGlobalInterfaceTable *iface, IUnknown *object,
        REFIID iid, DWORD *cookie)
{
    struct git_entry *entry;
    struct apartment *apt;
    IUnknown *no_marshal;
    IMarshal *marshal;
    HRESULT hr;

    TRACE("%p, %s, %p.\n", object, debugstr_guid(iid), cookie);
    if (!object) return E_INVALIDARG;
    if (!(apt = apartment_get_current_or_mta())) return CO_E_NOTINITIALIZED;
    if (apt->being_destroyed)
    {
        apartment_release(apt);
        return CO_E_NOTINITIALIZED;
    }
    if (!(entry = calloc(1, sizeof(*entry))))
    {
        apartment_release(apt);
        return E_OUTOFMEMORY;
    }
    entry->refs = 1;
    entry->iid = *iid;
    if (FAILED(hr = CoGetObjectContext(&IID_IContextCallback, (void **)&entry->context))) goto failed;
    if (FAILED(hr = CoGetContextToken(&entry->context_token))) goto failed;
    if (FAILED(hr = IUnknown_QueryInterface(object, iid, (void **)&entry->object))) goto failed;

    if (IUnknown_QueryInterface(entry->object, &IID_INoMarshal, (void **)&no_marshal) == S_OK)
    {
        IUnknown_Release(no_marshal);
        hr = CO_E_NOT_SUPPORTED;
        goto failed;
    }
    hr = IUnknown_QueryInterface(entry->object, &IID_IMarshal, (void **)&marshal);
    if (hr == S_OK)
    {
        hr = git_marshal_object(entry, marshal, &entry->stream);
        IMarshal_Release(marshal);
        if (hr != S_OK) goto failed;
        IUnknown_Release(entry->object);
        entry->object = NULL;
    }
    rpc_start_remoting(apt);
    EnterCriticalSection(&git_cs);
    while (!next_cookie || git_find_entry(next_cookie, TRUE)) ++next_cookie;
    entry->cookie = next_cookie++;
    entry->apartment = apt;
    list_add_tail(&git_entries, &entry->entry);
    *cookie = entry->cookie;
    LeaveCriticalSection(&git_cs);
    apartment_release(apt);
    return S_OK;

failed:
    if (entry->stream)
    {
        CoReleaseMarshalData(entry->stream);
        IStream_Release(entry->stream);
        entry->stream = NULL;
    }
    if (entry->object)
    {
        IUnknown_Release(entry->object);
        entry->object = NULL;
    }
    git_entry_release(entry);
    apartment_release(apt);
    return hr;
}

static HRESULT WINAPI git_revoke_callback(ComCallData *data)
{
    struct git_entry *entry = data->pUserDefined;
    struct git_resources resources;
    HRESULT hr;

    EnterCriticalSection(&git_cs);
    if (entry->revoked || !entry->apartment)
    {
        LeaveCriticalSection(&git_cs);
        return E_INVALIDARG;
    }
    if (entry->active_gets)
    {
        LeaveCriticalSection(&git_cs);
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    }
    git_detach_entry(entry, &resources);
    LeaveCriticalSection(&git_cs);
    hr = git_release_resources(&resources);
    git_entry_release(entry);
    return hr;
}

static HRESULT WINAPI git_RevokeInterfaceFromGlobal(IGlobalInterfaceTable *iface, DWORD cookie)
{
    struct git_entry *entry;
    struct apartment *apt;
    ULONG_PTR token;
    ComCallData data = {0};
    HRESULT hr;

    TRACE("%#lx.\n", cookie);
    EnterCriticalSection(&git_cs);
    if ((entry = git_find_entry(cookie, FALSE))) InterlockedIncrement(&entry->refs);
    LeaveCriticalSection(&git_cs);
    if (!entry) return E_INVALIDARG;
    if (!(apt = apartment_get_current_or_mta()))
    {
        git_entry_release(entry);
        return CO_E_NOTINITIALIZED;
    }
    if (SUCCEEDED(hr = CoGetContextToken(&token)))
    {
        /* Do not queue a callback behind the Get that prevents revocation. */
        EnterCriticalSection(&git_cs);
        if (entry->revoked || !entry->apartment) hr = E_INVALIDARG;
        else if (entry->active_gets) hr = HRESULT_FROM_WIN32(ERROR_BUSY);
        LeaveCriticalSection(&git_cs);
        if (SUCCEEDED(hr))
        {
            data.pUserDefined = entry;
            hr = git_call_context(entry, token, git_revoke_callback, &data);
        }
    }
    git_entry_release(entry);
    apartment_release(apt);
    return hr;
}

static HRESULT WINAPI git_GetInterfaceFromGlobal(IGlobalInterfaceTable *iface, DWORD cookie,
        REFIID iid, void **obj)
{
    struct git_entry *entry;
    struct apartment *apt;
    struct git_get_data params;
    ULONG_PTR token = 0;
    ComCallData data = {0};
    BOOL active = FALSE;
    HRESULT hr;

    TRACE("%#lx, %s, %p.\n", cookie, debugstr_guid(iid), obj);
    EnterCriticalSection(&git_cs);
    if ((entry = git_find_entry(cookie, FALSE))) InterlockedIncrement(&entry->refs);
    LeaveCriticalSection(&git_cs);
    if (!entry) return E_INVALIDARG;
    if (!(apt = apartment_get_current_or_mta()))
    {
        git_entry_release(entry);
        return CO_E_NOTINITIALIZED;
    }
    if (FAILED(hr = CoGetContextToken(&token))) goto done;
    params.entry = entry;
    params.iid = iid;
    params.object = obj;
    params.stream = NULL;
    params.local = FALSE;
    EnterCriticalSection(&git_cs);
    if (entry->revoked || !entry->apartment)
        hr = E_INVALIDARG;
    else
    {
        ++entry->active_gets;
        active = TRUE;
        if (token == entry->context_token && entry->object)
            params.local = TRUE;
        else if (entry->stream)
            hr = IStream_Clone(entry->stream, &params.stream);
    }
    LeaveCriticalSection(&git_cs);
    if (FAILED(hr)) goto done;
    if (!params.stream)
    {
        data.pUserDefined = &params;
        hr = git_call_context(entry, token, git_get_callback, &data);
    }
    if (params.stream)
    {
        hr = CoUnmarshalInterface(params.stream, iid, obj);
        IStream_Release(params.stream);
    }
done:
    if (active) git_finish_get(entry);
    else git_entry_release(entry);
    apartment_release(apt);
    return hr;
}

static const IGlobalInterfaceTableVtbl git_vtbl =
{
    git_QueryInterface,
    git_AddRef,
    git_Release,
    git_RegisterInterfaceInGlobal,
    git_RevokeInterfaceFromGlobal,
    git_GetInterfaceFromGlobal
};

static IGlobalInterfaceTable global_interface_table = { &git_vtbl };

HRESULT WINAPI global_interface_table_create(IClassFactory *iface, IUnknown *outer, REFIID iid, void **obj)
{
    return IGlobalInterfaceTable_QueryInterface(&global_interface_table, iid, obj);
}
