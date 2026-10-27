/*
 * Windows.Foundation.Diagnostics implementation
 *
 * Copyright 2026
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

#include <limits.h>
#include <stdlib.h>
#include <wchar.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "winstring.h"
#include "activation.h"
#include "weakreference.h"
#include "wmistr.h"
#include "evntrace.h"
#include "evntprov.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Diagnostics
#include "windows.foundation.diagnostics.h"
#undef Size

#include "wine/debug.h"
#include "wine/list.h"
#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(winrttracing);

/* LoggingSession limits its name independently of the larger ETW limit. */
#define MAX_SESSION_NAME 64
#define MAX_TRACE_FILE_NAME 1024

struct session_channel
{
    struct list entry;
    IWeakReference *reference;
    ULONGLONG identity;
    UCHAR level;
};

struct session_provider
{
    struct list entry;
    GUID id;
    struct list channels;
};

struct session_trace_properties
{
    EVENT_TRACE_PROPERTIES properties;
    WCHAR name[MAX_SESSION_NAME + 1];
    WCHAR file_name[MAX_TRACE_FILE_NAME + 1];
};

struct logging_session
{
    ILoggingSession ILoggingSession_iface;
    IClosable IClosable_iface;
    LONG ref;
    HSTRING name;
    GUID id;
    TRACEHANDLE handle;
    BOOL closed;
    SRWLOCK handle_lock;
    SRWLOCK channels_lock;
    struct list providers;
    struct session_trace_properties trace;
};

struct logging_session_factory
{
    IActivationFactory IActivationFactory_iface;
    ILoggingSessionFactory ILoggingSessionFactory_iface;
    LONG ref;
};

static inline struct logging_session *impl_from_ILoggingSession(ILoggingSession *iface)
{
    return CONTAINING_RECORD(iface, struct logging_session, ILoggingSession_iface);
}

static inline struct logging_session *impl_from_IClosable(IClosable *iface)
{
    return CONTAINING_RECORD(iface, struct logging_session, IClosable_iface);
}

static void session_channel_free(struct session_channel *channel)
{
    list_remove(&channel->entry);
    IWeakReference_Release(channel->reference);
    free(channel);
}

static void session_provider_free(struct session_provider *provider)
{
    struct session_channel *channel, *next;

    LIST_FOR_EACH_ENTRY_SAFE(channel, next, &provider->channels, struct session_channel, entry)
        session_channel_free(channel);
    list_remove(&provider->entry);
    free(provider);
}

static void session_close(struct logging_session *impl)
{
    struct session_provider *provider, *next;
    TRACEHANDLE handle;

    /* Keep the trace handle alive through all concurrent controller calls. */
    AcquireSRWLockExclusive(&impl->handle_lock);
    handle = impl->handle;
    impl->handle = 0;
    impl->closed = TRUE;
    LIST_FOR_EACH_ENTRY_SAFE(provider, next, &impl->providers, struct session_provider, entry)
        session_provider_free(provider);
    ReleaseSRWLockExclusive(&impl->handle_lock);

    /* Stopping the trace may wait for callbacks. Closed sessions are already
     * visible to reentrant calls, and neither session lock is held here. */
    if (handle) ControlTraceW(handle, NULL, &impl->trace.properties, EVENT_TRACE_CONTROL_STOP);
}

static HRESULT WINAPI session_QueryInterface(ILoggingSession *iface, REFIID iid, void **out)
{
    struct logging_session *impl = impl_from_ILoggingSession(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_ILoggingSession))
        *out = &impl->ILoggingSession_iface;
    else if (IsEqualGUID(iid, &IID_IClosable))
        *out = &impl->IClosable_iface;
    else
        return E_NOINTERFACE;
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI session_AddRef(ILoggingSession *iface)
{
    return InterlockedIncrement(&impl_from_ILoggingSession(iface)->ref);
}

static ULONG WINAPI session_Release(ILoggingSession *iface)
{
    struct logging_session *impl = impl_from_ILoggingSession(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        session_close(impl);
        WindowsDeleteString(impl->name);
        free(impl);
        InterlockedDecrement(&winrttracing_object_count);
    }
    return ref;
}

static HRESULT WINAPI session_GetIids(ILoggingSession *iface, ULONG *count, IID **iids)
{
    IID *values;

    *count = 0;
    *iids = NULL;
    if (!(values = CoTaskMemAlloc(2 * sizeof(*values)))) return E_OUTOFMEMORY;
    values[0] = IID_ILoggingSession;
    values[1] = IID_IClosable;
    *iids = values;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI session_GetRuntimeClassName(ILoggingSession *iface, HSTRING *name)
{
    *name = NULL;
    return WindowsCreateString(RuntimeClass_Windows_Foundation_Diagnostics_LoggingSession,
            wcslen(RuntimeClass_Windows_Foundation_Diagnostics_LoggingSession), name);
}

static HRESULT WINAPI session_GetTrustLevel(ILoggingSession *iface, TrustLevel *level)
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI session_get_Name(ILoggingSession *iface, HSTRING *name)
{
    return WindowsDuplicateString(impl_from_ILoggingSession(iface)->name, name);
}

static HRESULT WINAPI session_SaveToFileAsync(ILoggingSession *iface,
        __x_ABI_CWindows_CStorage_CIStorageFolder *folder, HSTRING name,
        __FIAsyncOperation_1_Windows__CStorage__CStorageFile **operation)
{
    FIXME("iface %p, folder %p, name %s, operation %p stub.\n", iface, folder,
            debugstr_hstring(name), operation);
    if (!operation) return E_POINTER;
    *operation = NULL;
    return E_NOTIMPL;
}

static struct session_provider *session_find_provider(struct logging_session *impl, const GUID *id)
{
    struct session_provider *provider;

    LIST_FOR_EACH_ENTRY(provider, &impl->providers, struct session_provider, entry)
        if (IsEqualGUID(&provider->id, id)) return provider;
    return NULL;
}

static struct session_channel *session_find_channel(struct session_provider *provider,
        IWeakReference *reference)
{
    struct session_channel *channel;

    LIST_FOR_EACH_ENTRY(channel, &provider->channels, struct session_channel, entry)
        if (channel->reference == reference) return channel;
    return NULL;
}

static void session_prune_channels(struct session_provider *provider)
{
    struct session_channel *channel, *next;

    LIST_FOR_EACH_ENTRY_SAFE(channel, next, &provider->channels, struct session_channel, entry)
        if (!logging_channel_reference_is_alive(channel->reference)) session_channel_free(channel);
}

/* Build an independent packet before changing the requested subscription. */
static HRESULT session_create_filter(struct session_provider *provider, struct session_channel *target,
        UCHAR level, BOOL remove, EVENT_FILTER_DESCRIPTOR *descriptor, UCHAR *maximum)
{
    struct session_channel *channel;
    EVENT_FILTER_HEADER *header;
    BYTE *data;
    unsigned int count = 0;
    USHORT entries;
    BOOL present = FALSE;
    SIZE_T size;

    *maximum = 0;
    memset(descriptor, 0, sizeof(*descriptor));
    LIST_FOR_EACH_ENTRY(channel, &provider->channels, struct session_channel, entry)
    {
        if (channel == target) present = TRUE;
        if (channel != target || !remove) ++count;
    }
    if (!present && !remove) ++count;
    if (!count) return S_OK;
    if (count > USHRT_MAX) return E_OUTOFMEMORY;
    size = sizeof(*header) + sizeof(entries) + count * (sizeof(UCHAR) + sizeof(ULONGLONG));
    if (!(header = calloc(1, size))) return E_OUTOFMEMORY;
    header->Id = 2;
    header->Size = size;
    descriptor->Ptr = (ULONG_PTR)header;
    descriptor->Size = size;
    descriptor->Type = EVENT_FILTER_TYPE_SCHEMATIZED;
    entries = count;
    data = (BYTE *)(header + 1);
    memcpy(data, &entries, sizeof(entries));
    data += sizeof(entries);
    LIST_FOR_EACH_ENTRY(channel, &provider->channels, struct session_channel, entry)
    {
        UCHAR value = channel == target ? level : channel->level;

        if (channel == target && remove) continue;
        *data++ = value;
        memcpy(data, &channel->identity, sizeof(channel->identity));
        data += sizeof(channel->identity);
        if (value > *maximum) *maximum = value;
    }
    if (!present && !remove)
    {
        *data++ = level;
        memcpy(data, &target->identity, sizeof(target->identity));
        if (level > *maximum) *maximum = level;
    }
    return S_OK;
}

static HRESULT session_change_channel(struct logging_session *impl, ILoggingChannel *iface,
        LoggingLevel level, BOOL remove)
{
    ENABLE_TRACE_PARAMETERS parameters = {0};
    EVENT_FILTER_DESCRIPTOR descriptor = {0};
    struct session_provider *provider = NULL;
    struct session_channel *channel, *new_channel = NULL;
    IWeakReference *reference;
    BOOL new_provider = FALSE;
    GUID id;
    UCHAR maximum;
    HRESULT hr;

    if ((unsigned int)level > LoggingLevel_Critical) return E_INVALIDARG;
    if (FAILED(hr = logging_channel_get_session_reference(iface, &id, &reference))) return hr;

    ILoggingSession_AddRef(&impl->ILoggingSession_iface);
    AcquireSRWLockShared(&impl->handle_lock);
    if (impl->closed)
    {
        hr = remove ? S_OK : E_UNEXPECTED;
        goto done;
    }
    AcquireSRWLockExclusive(&impl->channels_lock);
    provider = session_find_provider(impl, &id);
    if (!provider)
    {
        if (remove) goto unlock_channels;
        if (!(provider = calloc(1, sizeof(*provider))))
        {
            hr = E_OUTOFMEMORY;
            goto unlock_channels;
        }
        provider->id = id;
        list_init(&provider->channels);
        list_add_tail(&impl->providers, &provider->entry);
        new_provider = TRUE;
    }
    channel = session_find_channel(provider, reference);
    if (remove && !channel) goto unlock_channels;
    session_prune_channels(provider);
    if (!channel)
    {
        if (!(new_channel = calloc(1, sizeof(*new_channel))))
        {
            hr = E_OUTOFMEMORY;
            goto unlock_channels;
        }
        new_channel->reference = reference;
        new_channel->identity = (ULONG_PTR)iface;
        channel = new_channel;
    }
    if (FAILED(hr = session_create_filter(provider, channel, 5 - level, remove, &descriptor, &maximum)))
        goto unlock_channels;
    if (remove)
        session_channel_free(channel);
    else
    {
        channel->level = 5 - level;
        if (new_channel)
        {
            list_add_tail(&provider->channels, &channel->entry);
            new_channel = NULL;
            reference = NULL;
        }
    }
    if (list_empty(&provider->channels)) session_provider_free(provider);
    ReleaseSRWLockExclusive(&impl->channels_lock);

    parameters.Version = 2;
    parameters.SourceId = impl->id;
    parameters.EnableFilterDesc = descriptor.Size ? &descriptor : NULL;
    parameters.FilterDescCount = descriptor.Size ? 1 : 0;
    /* The controller consumes a snapshot, not the mutable channel collection.
     * Timeout zero permits concurrent controller calls; Close waits for all of
     * them through handle_lock. Native public methods ignore controller errors. */
    EnableTraceEx2(impl->handle, &id, descriptor.Size ? EVENT_CONTROL_CODE_ENABLE_PROVIDER :
            EVENT_CONTROL_CODE_DISABLE_PROVIDER, maximum, 0, 0, 0, &parameters);
    goto done;

unlock_channels:
    free(new_channel);
    if (new_provider && provider) session_provider_free(provider);
    ReleaseSRWLockExclusive(&impl->channels_lock);
done:
    ReleaseSRWLockShared(&impl->handle_lock);
    free((void *)(ULONG_PTR)descriptor.Ptr);
    if (reference) IWeakReference_Release(reference);
    ILoggingSession_Release(&impl->ILoggingSession_iface);
    return hr;
}

static HRESULT WINAPI session_AddLoggingChannel(ILoggingSession *iface, ILoggingChannel *channel)
{
    return session_change_channel(impl_from_ILoggingSession(iface), channel, LoggingLevel_Verbose, FALSE);
}

static HRESULT WINAPI session_AddLoggingChannelWithLevel(ILoggingSession *iface,
        ILoggingChannel *channel, LoggingLevel level)
{
    return session_change_channel(impl_from_ILoggingSession(iface), channel, level, FALSE);
}

static HRESULT WINAPI session_RemoveLoggingChannel(ILoggingSession *iface, ILoggingChannel *channel)
{
    return session_change_channel(impl_from_ILoggingSession(iface), channel, LoggingLevel_Verbose, TRUE);
}

static const struct ILoggingSessionVtbl session_vtbl =
{
    session_QueryInterface,
    session_AddRef,
    session_Release,
    session_GetIids,
    session_GetRuntimeClassName,
    session_GetTrustLevel,
    session_get_Name,
    session_SaveToFileAsync,
    session_AddLoggingChannel,
    session_AddLoggingChannelWithLevel,
    session_RemoveLoggingChannel,
};

static HRESULT WINAPI closable_QueryInterface(IClosable *iface, REFIID iid, void **out)
{
    return session_QueryInterface(&impl_from_IClosable(iface)->ILoggingSession_iface, iid, out);
}

static ULONG WINAPI closable_AddRef(IClosable *iface)
{
    return session_AddRef(&impl_from_IClosable(iface)->ILoggingSession_iface);
}

static ULONG WINAPI closable_Release(IClosable *iface)
{
    return session_Release(&impl_from_IClosable(iface)->ILoggingSession_iface);
}

static HRESULT WINAPI closable_GetIids(IClosable *iface, ULONG *count, IID **iids)
{
    return session_GetIids(&impl_from_IClosable(iface)->ILoggingSession_iface, count, iids);
}

static HRESULT WINAPI closable_GetRuntimeClassName(IClosable *iface, HSTRING *name)
{
    return session_GetRuntimeClassName(&impl_from_IClosable(iface)->ILoggingSession_iface, name);
}

static HRESULT WINAPI closable_GetTrustLevel(IClosable *iface, TrustLevel *level)
{
    return session_GetTrustLevel(&impl_from_IClosable(iface)->ILoggingSession_iface, level);
}

static HRESULT WINAPI closable_Close(IClosable *iface)
{
    IClosable_AddRef(iface);
    session_close(impl_from_IClosable(iface));
    IClosable_Release(iface);
    return S_OK;
}

static const struct IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    closable_Close,
};

static HRESULT session_create(HSTRING name, ILoggingSession **out)
{
    struct logging_session *impl;
    EVENT_TRACE_PROPERTIES *properties;
    UINT32 length;
    const WCHAR *text;
    ULONG status;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    text = WindowsGetStringRawBuffer(name, &length);
    if (length > MAX_SESSION_NAME) return E_INVALIDARG;
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->ILoggingSession_iface.lpVtbl = &session_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->ref = 1;
    InitializeSRWLock(&impl->handle_lock);
    InitializeSRWLock(&impl->channels_lock);
    list_init(&impl->providers);
    if (FAILED(hr = WindowsDuplicateString(name, &impl->name))) goto failed;
    if (FAILED(hr = CoCreateGuid(&impl->id))) goto failed;
    properties = &impl->trace.properties;
    properties->Wnode.BufferSize = sizeof(impl->trace);
    properties->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    properties->Wnode.Guid = impl->id;
    properties->BufferSize = 64;
    properties->MinimumBuffers = 4;
    properties->MaximumBuffers = 4;
    properties->LogFileMode = EVENT_TRACE_BUFFERING_MODE | EVENT_TRACE_PRIVATE_LOGGER_MODE |
            EVENT_TRACE_PRIVATE_IN_PROC | EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING;
    properties->LoggerNameOffset = offsetof(struct session_trace_properties, name);
    status = StartTraceW(&impl->handle, text, properties);
    if (status)
    {
        hr = HRESULT_FROM_WIN32(status);
        goto failed;
    }
    InterlockedIncrement(&winrttracing_object_count);
    *out = &impl->ILoggingSession_iface;
    return S_OK;

failed:
    WindowsDeleteString(impl->name);
    free(impl);
    return hr;
}


static inline struct logging_session_factory *factory_from_IActivationFactory(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct logging_session_factory, IActivationFactory_iface);
}

static inline struct logging_session_factory *factory_from_ILoggingSessionFactory(ILoggingSessionFactory *iface)
{
    return CONTAINING_RECORD(iface, struct logging_session_factory, ILoggingSessionFactory_iface);
}

static HRESULT session_factory_query_interface(struct logging_session_factory *impl,
        REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_ILoggingSessionFactory))
        *out = &impl->ILoggingSessionFactory_iface;
    else
        return E_NOINTERFACE;
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static HRESULT WINAPI session_factory_QueryInterface(IActivationFactory *iface, REFIID iid,
        void **out)
{
    return session_factory_query_interface(factory_from_IActivationFactory(iface), iid, out);
}

static ULONG WINAPI session_factory_AddRef(IActivationFactory *iface)
{
    return InterlockedIncrement(&factory_from_IActivationFactory(iface)->ref);
}

static ULONG WINAPI session_factory_Release(IActivationFactory *iface)
{
    return InterlockedDecrement(&factory_from_IActivationFactory(iface)->ref);
}

static HRESULT WINAPI session_factory_GetIids(IActivationFactory *iface, ULONG *count, IID **iids)
{
    IID *values;

    *count = 0;
    *iids = NULL;
    if (!(values = CoTaskMemAlloc(2 * sizeof(*values)))) return E_OUTOFMEMORY;
    values[0] = IID_IActivationFactory;
    values[1] = IID_ILoggingSessionFactory;
    *iids = values;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI session_factory_GetRuntimeClassName(IActivationFactory *iface,
        HSTRING *class_name)
{
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI session_factory_GetTrustLevel(IActivationFactory *iface,
        TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI session_factory_ActivateInstance(IActivationFactory *iface,
        IInspectable **instance)
{
    *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl session_factory_vtbl =
{
    session_factory_QueryInterface,
    session_factory_AddRef,
    session_factory_Release,
    session_factory_GetIids,
    session_factory_GetRuntimeClassName,
    session_factory_GetTrustLevel,
    session_factory_ActivateInstance,
};

static HRESULT WINAPI session_factory_interface_QueryInterface(
        ILoggingSessionFactory *iface, REFIID iid, void **out)
{
    return session_factory_query_interface(
            factory_from_ILoggingSessionFactory(iface), iid, out);
}

static ULONG WINAPI session_factory_interface_AddRef(ILoggingSessionFactory *iface)
{
    return InterlockedIncrement(&factory_from_ILoggingSessionFactory(iface)->ref);
}

static ULONG WINAPI session_factory_interface_Release(ILoggingSessionFactory *iface)
{
    return InterlockedDecrement(&factory_from_ILoggingSessionFactory(iface)->ref);
}

static HRESULT WINAPI session_factory_interface_GetIids(ILoggingSessionFactory *iface,
        ULONG *count, IID **iids)
{
    return IActivationFactory_GetIids(&factory_from_ILoggingSessionFactory(iface)->
            IActivationFactory_iface, count, iids);
}

static HRESULT WINAPI session_factory_interface_GetRuntimeClassName(
        ILoggingSessionFactory *iface, HSTRING *class_name)
{
    return IActivationFactory_GetRuntimeClassName(&factory_from_ILoggingSessionFactory(iface)->
            IActivationFactory_iface, class_name);
}

static HRESULT WINAPI session_factory_interface_GetTrustLevel(ILoggingSessionFactory *iface,
        TrustLevel *trust_level)
{
    return IActivationFactory_GetTrustLevel(&factory_from_ILoggingSessionFactory(iface)->
            IActivationFactory_iface, trust_level);
}

static HRESULT WINAPI session_factory_interface_Create(ILoggingSessionFactory *iface,
        HSTRING name, ILoggingSession **result)
{
    return session_create(name, result);
}

static const struct ILoggingSessionFactoryVtbl session_factory_interface_vtbl =
{
    session_factory_interface_QueryInterface,
    session_factory_interface_AddRef,
    session_factory_interface_Release,
    session_factory_interface_GetIids,
    session_factory_interface_GetRuntimeClassName,
    session_factory_interface_GetTrustLevel,
    session_factory_interface_Create,
};

static struct logging_session_factory session_factory =
{
    {&session_factory_vtbl},
    {&session_factory_interface_vtbl},
    1,
};

IActivationFactory *logging_session_factory = &session_factory.IActivationFactory_iface;

BOOL logging_session_factory_can_unload(void)
{
    return InterlockedCompareExchange(&session_factory.ref, 0, 0) == 1;
}
