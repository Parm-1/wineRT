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
#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "winstring.h"
#include "bcrypt.h"
#include "evntprov.h"
#include "weakreference.h"
#include "roapi.h"
#include "activation.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Diagnostics
#include "windows.foundation.diagnostics.h"
#undef Size

#include "wine/debug.h"
#include "wine/list.h"
#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(winrttracing);

typedef ITypedEventHandler_ILoggingChannel_IInspectable logging_enabled_handler_iface;
typedef __x_ABI_CWindows_CFoundation_CDiagnostics_CILoggingActivity logging_activity_iface;
typedef __x_ABI_CWindows_CFoundation_CDiagnostics_CILoggingFields logging_fields_iface;
typedef __x_ABI_CWindows_CFoundation_CDiagnostics_CILoggingOptions logging_options_iface;

struct weak_reference
{
    IWeakReference IWeakReference_iface;
    IUnknown *object;
    LONG strong_ref;
    LONG weak_ref;
};

struct weak_reference_source
{
    IWeakReferenceSource IWeakReferenceSource_iface;
    IWeakReference *weak_reference;
};

struct logging_channel_factory
{
    IActivationFactory IActivationFactory_iface;
    ILoggingChannelFactory ILoggingChannelFactory_iface;
    ILoggingChannelFactory2 ILoggingChannelFactory2_iface;
    LONG ref;
};

struct logging_event_handler
{
    struct list entry;
    LONG ref;
    EventRegistrationToken token;
    IAgileReference *reference;
};

struct logging_channel
{
    ILoggingChannel ILoggingChannel_iface;
    ILoggingChannel2 ILoggingChannel2_iface;
    ILoggingTarget ILoggingTarget_iface;
    IClosable IClosable_iface;
    struct weak_reference_source weak_reference_source;
    HSTRING name;
    GUID id;
    BOOL legacy;
    BYTE *traits;
    ULONG traits_size;
    REGHANDLE registration;
    BOOL enabled;
    LoggingLevel level;
    ULONGLONG any_keyword, all_keyword;
    ULONGLONG excluded_sessions[5];
    SRWLOCK lock;
    struct list handlers;
    unsigned int handler_count;
    LONGLONG next_token;
};

static inline struct weak_reference *impl_from_IWeakReference(IWeakReference *iface)
{
    return CONTAINING_RECORD(iface, struct weak_reference, IWeakReference_iface);
}

static inline struct weak_reference_source *impl_from_IWeakReferenceSource(
        IWeakReferenceSource *iface)
{
    return CONTAINING_RECORD(iface, struct weak_reference_source, IWeakReferenceSource_iface);
}

static inline struct logging_channel *impl_from_ILoggingChannel(ILoggingChannel *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel, ILoggingChannel_iface);
}

static inline struct logging_channel *impl_from_ILoggingChannel2(ILoggingChannel2 *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel, ILoggingChannel2_iface);
}

static inline struct logging_channel *impl_from_ILoggingTarget(ILoggingTarget *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel, ILoggingTarget_iface);
}

static inline struct logging_channel *impl_from_IClosable(IClosable *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel, IClosable_iface);
}

static inline struct logging_channel_factory *channel_factory_from_IActivationFactory(
        IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel_factory, IActivationFactory_iface);
}

static inline struct logging_channel_factory *channel_factory_from_ILoggingChannelFactory(
        ILoggingChannelFactory *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel_factory,
            ILoggingChannelFactory_iface);
}

static inline struct logging_channel_factory *channel_factory_from_ILoggingChannelFactory2(
        ILoggingChannelFactory2 *iface)
{
    return CONTAINING_RECORD(iface, struct logging_channel_factory,
            ILoggingChannelFactory2_iface);
}

static HRESULT WINAPI weak_reference_QueryInterface(IWeakReference *iface, REFIID iid,
        void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IWeakReference))
    {
        *out = iface;
        IWeakReference_AddRef(iface);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI weak_reference_AddRef(IWeakReference *iface)
{
    return InterlockedIncrement(&impl_from_IWeakReference(iface)->weak_ref);
}

static ULONG WINAPI weak_reference_Release(IWeakReference *iface)
{
    struct weak_reference *impl = impl_from_IWeakReference(iface);
    ULONG ref = InterlockedDecrement(&impl->weak_ref);

    if (!ref)
    {
        free(impl);
        InterlockedDecrement(&winrttracing_object_count);
    }
    return ref;
}

static HRESULT WINAPI weak_reference_Resolve(IWeakReference *iface, REFIID iid,
        IInspectable **out)
{
    struct weak_reference *impl = impl_from_IWeakReference(iface);
    LONG ref;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    do
    {
        if (!(ref = ReadNoFence(&impl->strong_ref))) return S_OK;
    } while (ref != InterlockedCompareExchange(&impl->strong_ref, ref + 1, ref));

    hr = IUnknown_QueryInterface(impl->object, iid, (void **)out);
    IUnknown_Release(impl->object);
    return hr;
}

static const struct IWeakReferenceVtbl weak_reference_vtbl =
{
    weak_reference_QueryInterface,
    weak_reference_AddRef,
    weak_reference_Release,
    weak_reference_Resolve,
};

static HRESULT WINAPI weak_reference_source_QueryInterface(IWeakReferenceSource *iface,
        REFIID iid, void **out)
{
    struct weak_reference *weak = impl_from_IWeakReference(
            impl_from_IWeakReferenceSource(iface)->weak_reference);
    return IUnknown_QueryInterface(weak->object, iid, out);
}

static ULONG WINAPI weak_reference_source_AddRef(IWeakReferenceSource *iface)
{
    struct weak_reference *weak = impl_from_IWeakReference(
            impl_from_IWeakReferenceSource(iface)->weak_reference);
    return IUnknown_AddRef(weak->object);
}

static ULONG WINAPI weak_reference_source_Release(IWeakReferenceSource *iface)
{
    struct weak_reference *weak = impl_from_IWeakReference(
            impl_from_IWeakReferenceSource(iface)->weak_reference);
    return IUnknown_Release(weak->object);
}

static HRESULT WINAPI weak_reference_source_GetWeakReference(IWeakReferenceSource *iface,
        IWeakReference **out)
{
    struct weak_reference_source *impl = impl_from_IWeakReferenceSource(iface);

    if (!out) return E_POINTER;
    *out = impl->weak_reference;
    IWeakReference_AddRef(*out);
    return S_OK;
}

static const struct IWeakReferenceSourceVtbl weak_reference_source_vtbl =
{
    weak_reference_source_QueryInterface,
    weak_reference_source_AddRef,
    weak_reference_source_Release,
    weak_reference_source_GetWeakReference,
};

static HRESULT weak_reference_source_init(struct weak_reference_source *source, IUnknown *object)
{
    struct weak_reference *weak;

    if (!(weak = calloc(1, sizeof(*weak)))) return E_OUTOFMEMORY;
    weak->IWeakReference_iface.lpVtbl = &weak_reference_vtbl;
    weak->object = object;
    weak->strong_ref = 1;
    weak->weak_ref = 1;
    source->IWeakReferenceSource_iface.lpVtbl = &weak_reference_source_vtbl;
    source->weak_reference = &weak->IWeakReference_iface;
    InterlockedIncrement(&winrttracing_object_count);
    return S_OK;
}

static ULONG weak_reference_strong_add_ref(struct weak_reference_source *source)
{
    struct weak_reference *weak = impl_from_IWeakReference(source->weak_reference);
    return InterlockedIncrement(&weak->strong_ref);
}

static ULONG weak_reference_strong_release(struct weak_reference_source *source)
{
    struct weak_reference *weak = impl_from_IWeakReference(source->weak_reference);
    ULONG ref = InterlockedDecrement(&weak->strong_ref);

    return ref;
}

static void logging_handler_release(struct logging_event_handler *entry)
{
    if (!InterlockedDecrement(&entry->ref))
    {
        IAgileReference_Release(entry->reference);
        free(entry);
    }
}

static void logging_channel_close(struct logging_channel *impl)
{
    REGHANDLE registration;

    AcquireSRWLockExclusive(&impl->lock);
    registration = impl->registration;
    impl->registration = 0;
    ReleaseSRWLockExclusive(&impl->lock);

    /* Unregister can wait for or reenter a provider callback. */
    if (registration) EventUnregister(registration);
}

static void logging_channel_destroy(struct logging_channel *impl)
{
    struct logging_event_handler *entry, *next;
    IWeakReference *weak = impl->weak_reference_source.weak_reference;

    logging_channel_close(impl);
    LIST_FOR_EACH_ENTRY_SAFE(entry, next, &impl->handlers, struct logging_event_handler, entry)
    {
        list_remove(&entry->entry);
        logging_handler_release(entry);
    }
    WindowsDeleteString(impl->name);
    free(impl->traits);
    /* The callback context must survive until provider unregistration finishes. */
    free(impl);
    IWeakReference_Release(weak);
}

static void logging_channel_notify(struct logging_channel *impl)
{
    struct logging_event_handler *local[8], **snapshot = local, *entry;
    logging_enabled_handler_iface *handler;
    unsigned int capacity = ARRAY_SIZE(local), count, i;
    SIZE_T size;
    HRESULT hr;

    for (;;)
    {
        AcquireSRWLockShared(&impl->lock);
        count = impl->handler_count;
        if (count <= capacity)
        {
            i = 0;
            LIST_FOR_EACH_ENTRY(entry, &impl->handlers, struct logging_event_handler, entry)
            {
                InterlockedIncrement(&entry->ref);
                snapshot[i++] = entry;
            }
            ReleaseSRWLockShared(&impl->lock);
            break;
        }
        ReleaseSRWLockShared(&impl->lock);
        if (snapshot != local) free(snapshot);
        size = (SIZE_T)count * sizeof(*snapshot);
        if (size / sizeof(*snapshot) != count || !(snapshot = malloc(size)))
        {
            WARN("Unable to snapshot %u logging event handlers.\n", count);
            return;
        }
        capacity = count;
    }

    /* Entry references pin agile references without invoking foreign AddRef
     * under the list lock. Removing an entry does not invalidate this snapshot. */
    for (i = 0; i < count; ++i)
    {
        entry = snapshot[i];
        hr = IAgileReference_Resolve(entry->reference,
                &IID_ITypedEventHandler_ILoggingChannel_IInspectable, (void **)&handler);
        if (SUCCEEDED(hr))
        {
            hr = ITypedEventHandler_ILoggingChannel_IInspectable_Invoke(handler,
                    &impl->ILoggingChannel_iface, NULL);
            ITypedEventHandler_ILoggingChannel_IInspectable_Release(handler);
        }
        if (FAILED(hr)) WARN("LoggingEnabled handler failed, hr %#lx.\n", hr);
        logging_handler_release(entry);
    }
    if (snapshot != local) free(snapshot);
}

static void logging_channel_filter_sessions(struct logging_channel *impl,
        const EVENT_FILTER_DESCRIPTOR *filter, ULONGLONG *excluded)
{
    const BYTE *data, *entry;
    EVENT_FILTER_HEADER header;
    ULONG remaining, size, i;
    ULONGLONG identity;
    USHORT count;
    UCHAR level;

    if (!filter || filter->Type != EVENT_FILTER_TYPE_SCHEMATIZED || !filter->Ptr) return;
    data = (const BYTE *)(ULONG_PTR)filter->Ptr;
    remaining = filter->Size;
    while (remaining >= sizeof(header))
    {
        memcpy(&header, data, sizeof(header));
        if (header.Size < sizeof(header) || header.Size > remaining) break;
        if (header.Id == 2 && !header.Version)
        {
            /* WinRT session filters contain a count followed by packed pairs of
             * ETW severity and canonical channel identity. Never dereference the
             * identity; an attached channel need not remain alive. */
            size = header.Size - sizeof(header);
            entry = data + sizeof(header);
            level = 0;
            if (size >= sizeof(count))
            {
                memcpy(&count, entry, sizeof(count));
                entry += sizeof(count);
                size -= sizeof(count);
                if (count <= size / (sizeof(*entry) + sizeof(identity)))
                {
                    while (count--)
                    {
                        memcpy(&identity, entry + 1, sizeof(identity));
                        if (identity == (ULONG_PTR)&impl->ILoggingChannel_iface && *entry > level)
                            level = *entry;
                        entry += 1 + sizeof(identity);
                    }
                }
            }
            for (i = 0; i < 5; ++i)
                if (5 - i > level) excluded[i] |= header.InstanceId;
        }
        if (!header.NextOffset || header.NextOffset < header.Size || header.NextOffset > remaining) break;
        data += header.NextOffset;
        remaining -= header.NextOffset;
    }
}

static void WINAPI logging_channel_enable(const GUID *source, ULONG control, UCHAR level,
        ULONGLONG any_keyword, ULONGLONG all_keyword, EVENT_FILTER_DESCRIPTOR *filter, void *context)
{
    struct weak_reference *weak = context;
    struct logging_channel *impl;
    ULONGLONG excluded[5] = {0};
    LONG ref;

    if (control != 0 && control != 1) return;
    do
    {
        if (!(ref = ReadNoFence(&weak->strong_ref))) return;
    } while (ref != InterlockedCompareExchange(&weak->strong_ref, ref + 1, ref));
    impl = CONTAINING_RECORD(weak->object, struct logging_channel, ILoggingChannel_iface);

    if (control) logging_channel_filter_sessions(impl, filter, excluded);
    AcquireSRWLockExclusive(&impl->lock);
    impl->enabled = control != 0;
    impl->level = !control ? LoggingLevel_Critical : level && level < 5 ? 5 - level : LoggingLevel_Verbose;
    impl->any_keyword = any_keyword;
    impl->all_keyword = all_keyword;
    memcpy(impl->excluded_sessions, excluded, sizeof(excluded));
    ReleaseSRWLockExclusive(&impl->lock);
    logging_channel_notify(impl);
    ILoggingChannel_Release(&impl->ILoggingChannel_iface);
}

static BOOL logging_channel_is_enabled_locked(struct logging_channel *impl, LoggingLevel level,
        ULONGLONG keyword)
{
    return impl->enabled && (INT32)level >= (INT32)impl->level && (!keyword ||
            ((keyword & impl->any_keyword) && (keyword & impl->all_keyword) == impl->all_keyword));
}

static BOOL logging_channel_is_enabled(struct logging_channel *impl, LoggingLevel level,
        ULONGLONG keyword)
{
    BOOL enabled;

    AcquireSRWLockShared(&impl->lock);
    enabled = logging_channel_is_enabled_locked(impl, level, keyword);
    ReleaseSRWLockShared(&impl->lock);
    return enabled;
}

#include "pshpack1.h"
#define DEFINE_METADATA(var, name, fields) \
    static const struct { WORD size; BYTE tags; char data[sizeof(name "\0" fields) - 1]; } var = \
            { sizeof(name "\0" fields) + 2, 0, name "\0" fields }
#define MESSAGE_FIELDS "StringMessage\0\x16"
#define PAIR_FIELDS "StringValue\0\x16IntegerValue\0\x07"
DEFINE_METADATA(message_verbose, "LogMsgVerbose", MESSAGE_FIELDS);
DEFINE_METADATA(message_information, "LogMsgInformation", MESSAGE_FIELDS);
DEFINE_METADATA(message_warning, "LogMsgWarning", MESSAGE_FIELDS);
DEFINE_METADATA(message_error, "LogMsgError", MESSAGE_FIELDS);
DEFINE_METADATA(message_critical, "LogMsgCritical", MESSAGE_FIELDS);
DEFINE_METADATA(pair_verbose, "LogStringIntPairVerbose", PAIR_FIELDS);
DEFINE_METADATA(pair_information, "LogStringIntPairInformation", PAIR_FIELDS);
DEFINE_METADATA(pair_warning, "LogStringIntPairWarning", PAIR_FIELDS);
DEFINE_METADATA(pair_error, "LogStringIntPairError", PAIR_FIELDS);
DEFINE_METADATA(pair_critical, "LogStringIntPairCritical", PAIR_FIELDS);
#undef PAIR_FIELDS
#undef MESSAGE_FIELDS
#undef DEFINE_METADATA
#include "poppack.h"

#define METADATA_ENTRY(var) { &var, sizeof(var) }
static const struct
{
    const void *data;
    ULONG size;
} event_metadata[2][5] =
{
    { METADATA_ENTRY(message_verbose), METADATA_ENTRY(message_information), METADATA_ENTRY(message_warning),
      METADATA_ENTRY(message_error), METADATA_ENTRY(message_critical) },
    { METADATA_ENTRY(pair_verbose), METADATA_ENTRY(pair_information), METADATA_ENTRY(pair_warning),
      METADATA_ENTRY(pair_error), METADATA_ENTRY(pair_critical) },
};
#undef METADATA_ENTRY

static HRESULT logging_channel_write(struct logging_channel *impl, HSTRING text, LoggingLevel level,
        const INT32 *value)
{
    EVENT_DESCRIPTOR descriptor = {0};
    EVENT_DATA_DESCRIPTOR data[5] = {{0}};
    REGHANDLE registration = 0;
    ULONGLONG excluded = 0;
    const WCHAR *string, *name;
    UINT32 length;
    USHORT bytes;
    ULONG count, status;
    HRESULT hr;
    BOOL pair = value != NULL, enabled;

    AcquireSRWLockShared(&impl->lock);
    enabled = logging_channel_is_enabled_locked(impl, level, pair ? 2 : 1);
    if (enabled && (unsigned int)level <= LoggingLevel_Critical)
    {
        registration = impl->registration;
        excluded = impl->excluded_sessions[level];
    }
    ReleaseSRWLockShared(&impl->lock);
    if (!enabled) return S_OK;
    if ((unsigned int)level > LoggingLevel_Critical) return E_INVALIDARG;
    ILoggingChannel_AddRef(&impl->ILoggingChannel_iface);

    descriptor.Level = 5 - level;
    descriptor.Keyword = pair ? 2 : 1;
    string = WindowsGetStringRawBuffer(text, &length);
    if (impl->legacy)
    {
        descriptor.Id = descriptor.Level + (pair ? 5 : 0);
        name = WindowsGetStringRawBuffer(impl->name, NULL);
        data[0].Ptr = (ULONG_PTR)name;
        data[0].Size = (wcslen(name) + 1) * sizeof(WCHAR);
        data[1].Ptr = (ULONG_PTR)string;
        data[1].Size = (wcslen(string) + 1) * sizeof(WCHAR);
        count = 2;
    }
    else
    {
        descriptor.Channel = 11;
        data[0].Ptr = (ULONG_PTR)impl->traits;
        data[0].Size = impl->traits_size;
        data[0].Reserved = 2;
        data[1].Ptr = (ULONG_PTR)event_metadata[pair][level].data;
        data[1].Size = event_metadata[pair][level].size;
        data[1].Reserved = 1;
        /* Windows narrows both the count and descriptor to the 16-bit byte length. */
        bytes = (USHORT)(length * sizeof(WCHAR));
        data[2].Ptr = (ULONG_PTR)&bytes;
        data[2].Size = sizeof(bytes);
        data[3].Ptr = (ULONG_PTR)string;
        data[3].Size = bytes;
        count = 4;
    }
    if (pair)
    {
        data[count].Ptr = (ULONG_PTR)value;
        data[count++].Size = sizeof(*value);
    }
    status = EventWriteEx(registration, &descriptor, excluded, 0, NULL, NULL, count, data);
    hr = HRESULT_FROM_WIN32(status);
    ILoggingChannel_Release(&impl->ILoggingChannel_iface);
    return hr;
}


static HRESULT logging_channel_query_interface(struct logging_channel *impl, REFIID iid,
        void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_ILoggingChannel))
        *out = &impl->ILoggingChannel_iface;
    else if (IsEqualGUID(iid, &IID_ILoggingChannel2))
        *out = &impl->ILoggingChannel2_iface;
    else if (IsEqualGUID(iid, &IID_ILoggingTarget))
        *out = &impl->ILoggingTarget_iface;
    else if (IsEqualGUID(iid, &IID_IClosable))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID(iid, &IID_IWeakReferenceSource))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
        return E_NOINTERFACE;

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static HRESULT logging_channel_get_iids(struct logging_channel *impl, ULONG *count, IID **iids)
{
    IID *values;

    *count = 0;
    *iids = NULL;
    if (!(values = CoTaskMemAlloc(5 * sizeof(*values)))) return E_OUTOFMEMORY;
    values[0] = IID_ILoggingChannel;
    values[1] = IID_IWeakReferenceSource;
    values[2] = IID_ILoggingChannel2;
    values[3] = IID_ILoggingTarget;
    values[4] = IID_IClosable;
    *count = 5;
    *iids = values;
    return S_OK;
}

static HRESULT logging_channel_get_runtime_class_name(HSTRING *class_name)
{
    *class_name = NULL;
    return WindowsCreateString(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannel,
            wcslen(RuntimeClass_Windows_Foundation_Diagnostics_LoggingChannel), class_name);
}

static HRESULT WINAPI channel_QueryInterface(ILoggingChannel *iface, REFIID iid, void **out)
{
    return logging_channel_query_interface(impl_from_ILoggingChannel(iface), iid, out);
}

static ULONG WINAPI channel_AddRef(ILoggingChannel *iface)
{
    return weak_reference_strong_add_ref(&impl_from_ILoggingChannel(iface)->weak_reference_source);
}

static ULONG WINAPI channel_Release(ILoggingChannel *iface)
{
    struct logging_channel *impl = impl_from_ILoggingChannel(iface);
    ULONG ref = weak_reference_strong_release(&impl->weak_reference_source);

    if (!ref) logging_channel_destroy(impl);
    return ref;
}

static HRESULT WINAPI channel_GetIids(ILoggingChannel *iface, ULONG *count, IID **iids)
{
    return logging_channel_get_iids(impl_from_ILoggingChannel(iface), count, iids);
}

static HRESULT WINAPI channel_GetRuntimeClassName(ILoggingChannel *iface, HSTRING *class_name)
{
    return logging_channel_get_runtime_class_name(class_name);
}

static HRESULT WINAPI channel_GetTrustLevel(ILoggingChannel *iface, TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI channel_get_Name(ILoggingChannel *iface, HSTRING *value)
{
    struct logging_channel *impl = impl_from_ILoggingChannel(iface);

    if (!value) return E_INVALIDARG;
    if (!impl->name)
    {
        *value = NULL;
        return S_OK;
    }
    return WindowsDuplicateString(impl->name, value);
}

static HRESULT WINAPI channel_get_Enabled(ILoggingChannel *iface, boolean *value)
{
    struct logging_channel *impl = impl_from_ILoggingChannel(iface);

    AcquireSRWLockShared(&impl->lock);
    *value = impl->enabled;
    ReleaseSRWLockShared(&impl->lock);
    return S_OK;
}

static HRESULT WINAPI channel_get_Level(ILoggingChannel *iface, LoggingLevel *value)
{
    struct logging_channel *impl = impl_from_ILoggingChannel(iface);

    AcquireSRWLockShared(&impl->lock);
    *value = impl->level;
    ReleaseSRWLockShared(&impl->lock);
    return S_OK;
}

static HRESULT WINAPI channel_LogMessage(ILoggingChannel *iface, HSTRING text)
{
    return logging_channel_write(impl_from_ILoggingChannel(iface), text, LoggingLevel_Verbose, NULL);
}

static HRESULT WINAPI channel_LogMessageWithLevel(ILoggingChannel *iface, HSTRING text,
        LoggingLevel level)
{
    return logging_channel_write(impl_from_ILoggingChannel(iface), text, level, NULL);
}

static HRESULT WINAPI channel_LogValuePair(ILoggingChannel *iface, HSTRING text, INT32 value)
{
    return logging_channel_write(impl_from_ILoggingChannel(iface), text, LoggingLevel_Verbose, &value);
}

static HRESULT WINAPI channel_LogValuePairWithLevel(ILoggingChannel *iface, HSTRING text,
        INT32 value, LoggingLevel level)
{
    return logging_channel_write(impl_from_ILoggingChannel(iface), text, level, &value);
}

static HRESULT WINAPI channel_add_LoggingEnabled(ILoggingChannel *iface,
        logging_enabled_handler_iface *handler, EventRegistrationToken *token)
{
    struct logging_channel *impl = impl_from_ILoggingChannel(iface);
    struct logging_event_handler *entry;
    IAgileReference *reference;
    HRESULT hr;

    if (!token) return E_POINTER;
    token->value = 0;
    if (!handler) return E_INVALIDARG;
    ILoggingChannel_AddRef(iface);
    hr = RoGetAgileReference(AGILEREFERENCE_DEFAULT, &IID_ITypedEventHandler_ILoggingChannel_IInspectable,
            (IUnknown *)handler, &reference);
    if (FAILED(hr)) goto done;
    if (!(entry = malloc(sizeof(*entry))))
    {
        IAgileReference_Release(reference);
        hr = E_OUTOFMEMORY;
        goto done;
    }
    entry->ref = 1;
    entry->reference = reference;
    AcquireSRWLockExclusive(&impl->lock);
    if (impl->handler_count == UINT_MAX || impl->next_token == LLONG_MAX)
    {
        ReleaseSRWLockExclusive(&impl->lock);
        logging_handler_release(entry);
        hr = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        goto done;
    }
    entry->token.value = ++impl->next_token;
    *token = entry->token;
    list_add_tail(&impl->handlers, &entry->entry);
    ++impl->handler_count;
    ReleaseSRWLockExclusive(&impl->lock);
    hr = S_OK;
done:
    ILoggingChannel_Release(iface);
    return hr;
}

static HRESULT WINAPI channel_remove_LoggingEnabled(ILoggingChannel *iface,
        EventRegistrationToken token)
{
    struct logging_channel *impl = impl_from_ILoggingChannel(iface);
    struct logging_event_handler *entry, *removed = NULL;

    ILoggingChannel_AddRef(iface);
    AcquireSRWLockExclusive(&impl->lock);
    LIST_FOR_EACH_ENTRY(entry, &impl->handlers, struct logging_event_handler, entry)
    {
        if (entry->token.value != token.value) continue;
        list_remove(&entry->entry);
        --impl->handler_count;
        removed = entry;
        break;
    }
    ReleaseSRWLockExclusive(&impl->lock);
    if (removed) logging_handler_release(removed);
    ILoggingChannel_Release(iface);
    return S_OK;
}

static const struct ILoggingChannelVtbl channel_vtbl =
{
    channel_QueryInterface,
    channel_AddRef,
    channel_Release,
    channel_GetIids,
    channel_GetRuntimeClassName,
    channel_GetTrustLevel,
    channel_get_Name,
    channel_get_Enabled,
    channel_get_Level,
    channel_LogMessage,
    channel_LogMessageWithLevel,
    channel_LogValuePair,
    channel_LogValuePairWithLevel,
    channel_add_LoggingEnabled,
    channel_remove_LoggingEnabled,
};

static HRESULT WINAPI channel2_QueryInterface(ILoggingChannel2 *iface, REFIID iid, void **out)
{
    return logging_channel_query_interface(impl_from_ILoggingChannel2(iface), iid, out);
}

static ULONG WINAPI channel2_AddRef(ILoggingChannel2 *iface)
{
    return weak_reference_strong_add_ref(&impl_from_ILoggingChannel2(iface)->weak_reference_source);
}

static ULONG WINAPI channel2_Release(ILoggingChannel2 *iface)
{
    struct logging_channel *impl = impl_from_ILoggingChannel2(iface);
    ULONG ref = weak_reference_strong_release(&impl->weak_reference_source);

    if (!ref) logging_channel_destroy(impl);
    return ref;
}

static HRESULT WINAPI channel2_GetIids(ILoggingChannel2 *iface, ULONG *count, IID **iids)
{
    return logging_channel_get_iids(impl_from_ILoggingChannel2(iface), count, iids);
}

static HRESULT WINAPI channel2_GetRuntimeClassName(ILoggingChannel2 *iface, HSTRING *class_name)
{
    return logging_channel_get_runtime_class_name(class_name);
}

static HRESULT WINAPI channel2_GetTrustLevel(ILoggingChannel2 *iface, TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI channel2_get_Id(ILoggingChannel2 *iface, GUID *value)
{
    *value = impl_from_ILoggingChannel2(iface)->id;
    return S_OK;
}

static const struct ILoggingChannel2Vtbl channel2_vtbl =
{
    channel2_QueryInterface,
    channel2_AddRef,
    channel2_Release,
    channel2_GetIids,
    channel2_GetRuntimeClassName,
    channel2_GetTrustLevel,
    channel2_get_Id,
};

static HRESULT WINAPI target_QueryInterface(ILoggingTarget *iface, REFIID iid, void **out)
{
    return logging_channel_query_interface(impl_from_ILoggingTarget(iface), iid, out);
}

static ULONG WINAPI target_AddRef(ILoggingTarget *iface)
{
    return weak_reference_strong_add_ref(&impl_from_ILoggingTarget(iface)->weak_reference_source);
}

static ULONG WINAPI target_Release(ILoggingTarget *iface)
{
    struct logging_channel *impl = impl_from_ILoggingTarget(iface);
    ULONG ref = weak_reference_strong_release(&impl->weak_reference_source);

    if (!ref) logging_channel_destroy(impl);
    return ref;
}

static HRESULT WINAPI target_GetIids(ILoggingTarget *iface, ULONG *count, IID **iids)
{
    return logging_channel_get_iids(impl_from_ILoggingTarget(iface), count, iids);
}

static HRESULT WINAPI target_GetRuntimeClassName(ILoggingTarget *iface, HSTRING *class_name)
{
    return logging_channel_get_runtime_class_name(class_name);
}

static HRESULT WINAPI target_GetTrustLevel(ILoggingTarget *iface, TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI target_IsEnabled(ILoggingTarget *iface, boolean *value)
{
    return channel_get_Enabled(&impl_from_ILoggingTarget(iface)->ILoggingChannel_iface, value);
}

static HRESULT WINAPI target_IsEnabledWithLevel(ILoggingTarget *iface, LoggingLevel level,
        boolean *value)
{
    *value = logging_channel_is_enabled(impl_from_ILoggingTarget(iface), level, 0);
    return S_OK;
}

static HRESULT WINAPI target_IsEnabledWithLevelAndKeywords(ILoggingTarget *iface, LoggingLevel level,
        INT64 keywords, boolean *value)
{
    *value = logging_channel_is_enabled(impl_from_ILoggingTarget(iface), level, keywords);
    return S_OK;
}

static HRESULT WINAPI target_LogEvent(ILoggingTarget *iface, HSTRING event_name)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI target_LogEventWithFields(ILoggingTarget *iface, HSTRING event_name,
        logging_fields_iface *fields)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI target_LogEventWithFieldsAndLevel(ILoggingTarget *iface,
        HSTRING event_name, logging_fields_iface *fields, LoggingLevel level)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI target_LogEventWithFieldsAndOptions(ILoggingTarget *iface,
        HSTRING event_name, logging_fields_iface *fields, LoggingLevel level,
        logging_options_iface *options)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI target_StartActivity(ILoggingTarget *iface, HSTRING start_event_name,
        logging_activity_iface **result)
{
    *result = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI target_StartActivityWithFields(ILoggingTarget *iface,
        HSTRING start_event_name, logging_fields_iface *fields, logging_activity_iface **result)
{
    *result = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI target_StartActivityWithFieldsAndLevel(ILoggingTarget *iface,
        HSTRING start_event_name, logging_fields_iface *fields, LoggingLevel level,
        logging_activity_iface **result)
{
    *result = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI target_StartActivityWithFieldsAndOptions(ILoggingTarget *iface,
        HSTRING start_event_name, logging_fields_iface *fields, LoggingLevel level,
        logging_options_iface *options, logging_activity_iface **result)
{
    *result = NULL;
    return E_NOTIMPL;
}

static const struct ILoggingTargetVtbl target_vtbl =
{
    target_QueryInterface,
    target_AddRef,
    target_Release,
    target_GetIids,
    target_GetRuntimeClassName,
    target_GetTrustLevel,
    target_IsEnabled,
    target_IsEnabledWithLevel,
    target_IsEnabledWithLevelAndKeywords,
    target_LogEvent,
    target_LogEventWithFields,
    target_LogEventWithFieldsAndLevel,
    target_LogEventWithFieldsAndOptions,
    target_StartActivity,
    target_StartActivityWithFields,
    target_StartActivityWithFieldsAndLevel,
    target_StartActivityWithFieldsAndOptions,
};

static HRESULT WINAPI closable_QueryInterface(IClosable *iface, REFIID iid, void **out)
{
    return logging_channel_query_interface(impl_from_IClosable(iface), iid, out);
}

static ULONG WINAPI closable_AddRef(IClosable *iface)
{
    return weak_reference_strong_add_ref(&impl_from_IClosable(iface)->weak_reference_source);
}

static ULONG WINAPI closable_Release(IClosable *iface)
{
    struct logging_channel *impl = impl_from_IClosable(iface);
    ULONG ref = weak_reference_strong_release(&impl->weak_reference_source);

    if (!ref) logging_channel_destroy(impl);
    return ref;
}

static HRESULT WINAPI closable_GetIids(IClosable *iface, ULONG *count, IID **iids)
{
    return logging_channel_get_iids(impl_from_IClosable(iface), count, iids);
}

static HRESULT WINAPI closable_GetRuntimeClassName(IClosable *iface, HSTRING *class_name)
{
    return logging_channel_get_runtime_class_name(class_name);
}

static HRESULT WINAPI closable_GetTrustLevel(IClosable *iface, TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI closable_Close(IClosable *iface)
{
    struct logging_channel *impl = impl_from_IClosable(iface);

    ILoggingChannel_AddRef(&impl->ILoggingChannel_iface);
    logging_channel_close(impl);
    ILoggingChannel_Release(&impl->ILoggingChannel_iface);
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

static HRESULT logging_channel_id_from_name(HSTRING name, GUID *id)
{
    static const BYTE namespace_bytes[] =
    {
        0x48, 0x2c, 0x2d, 0xb2, 0xc3, 0x90, 0x47, 0xc8,
        0x87, 0xf8, 0x1a, 0x15, 0xbf, 0xc1, 0x30, 0xfb
    };
    WCHAR stack[264], *buffer = stack;
    const WCHAR *text;
    BYTE digest[20];
    UINT32 length;
    ULONG bytes;
    NTSTATUS status;
    HRESULT hr = S_OK;

    text = WindowsGetStringRawBuffer(name, &length);
    if (length > INT_MAX || length > (UINT_MAX - sizeof(namespace_bytes)) / sizeof(WCHAR))
        return E_INVALIDARG;
    bytes = sizeof(namespace_bytes) + length * sizeof(WCHAR);
    if (bytes > sizeof(stack) && !(buffer = malloc(bytes))) return E_OUTOFMEMORY;
    memcpy(buffer, namespace_bytes, sizeof(namespace_bytes));
    if (length && !LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE | LCMAP_BYTEREV,
            text, length, (WCHAR *)((BYTE *)buffer + sizeof(namespace_bytes)), length,
            NULL, NULL, 0))
        hr = HRESULT_FROM_WIN32(GetLastError());
    else if ((status = BCryptHash(BCRYPT_SHA1_ALG_HANDLE, NULL, 0, (BYTE *)buffer, bytes,
            digest, sizeof(digest))))
        hr = HRESULT_FROM_NT(status);
    else
    {
        digest[7] = (digest[7] & 0x0f) | 0x50;
        memcpy(id, digest, sizeof(*id));
    }
    if (buffer != stack) free(buffer);
    return hr;
}

/* Sessions accept this runtime class, not arbitrary implementations of its interface.
 * Keep only a weak reference: attachment must not keep the channel registered. */
HRESULT logging_channel_get_session_reference(ILoggingChannel *channel, GUID *id,
        IWeakReference **reference)
{
    struct logging_channel *impl;

    if (!channel || channel->lpVtbl != &channel_vtbl) return E_INVALIDARG;
    impl = impl_from_ILoggingChannel(channel);
    *id = impl->id;
    *reference = impl->weak_reference_source.weak_reference;
    IWeakReference_AddRef(*reference);
    return S_OK;
}

BOOL logging_channel_reference_is_alive(IWeakReference *reference)
{
    /* Only references returned by logging_channel_get_session_reference reach here.
     * The retained control block survives the object, so no object is dereferenced. */
    return !!ReadNoFence(&impl_from_IWeakReference(reference)->strong_ref);
}

static HRESULT logging_channel_create(HSTRING name, BOOL legacy, ILoggingChannelOptions *options,
        const GUID *id, ILoggingChannel **out)
{
    static const char legacy_name[] = "Microsoft-Windows-Diagnostics-LoggingChannel";
    struct logging_channel *impl;
    const WCHAR *text;
    GUID group = {0}, null_group = {0};
    BOOL has_null;
    UINT32 length;
    ULONG status, name_size, extra;
    USHORT size;
    BYTE *traits;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = WindowsStringHasEmbeddedNull(name, &has_null))) return hr;
    if (has_null) return E_INVALIDARG;
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->ILoggingChannel_iface.lpVtbl = &channel_vtbl;
    impl->ILoggingChannel2_iface.lpVtbl = &channel2_vtbl;
    impl->ILoggingTarget_iface.lpVtbl = &target_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->legacy = legacy;
    impl->level = LoggingLevel_Critical;
    list_init(&impl->handlers);
    InitializeSRWLock(&impl->lock);
    if (FAILED(hr = WindowsDuplicateString(name, &impl->name))) goto failed;
    if (id) impl->id = *id;
    else if (FAILED(hr = logging_channel_id_from_name(name, &impl->id))) goto failed;

    if (options)
    {
        GUID value = {0};
        if (SUCCEEDED(ILoggingChannelOptions_get_Group(options, &value))) group = value;
    }
    extra = IsEqualGUID(&group, &null_group) ? 0 : 19;
    text = WindowsGetStringRawBuffer(name, &length);
    if (length > INT_MAX)
    {
        hr = E_INVALIDARG;
        goto failed;
    }
    if (legacy) name_size = sizeof(legacy_name);
    else if (!length) name_size = 1;
    else
    {
        name_size = WideCharToMultiByte(CP_UTF8, 0, text, length, NULL, 0, NULL, NULL);
        if (!name_size)
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            goto failed;
        }
        ++name_size;
    }
    if (name_size > USHRT_MAX - sizeof(USHORT) - extra)
    {
        hr = E_INVALIDARG;
        goto failed;
    }
    impl->traits_size = sizeof(USHORT) + name_size + extra;
    if (!(impl->traits = calloc(1, impl->traits_size)))
    {
        hr = E_OUTOFMEMORY;
        goto failed;
    }
    size = impl->traits_size;
    memcpy(impl->traits, &size, sizeof(size));
    traits = impl->traits + sizeof(size);
    if (legacy) memcpy(traits, legacy_name, sizeof(legacy_name));
    else if (length && !WideCharToMultiByte(CP_UTF8, 0, text, length,
            (char *)traits, name_size - 1, NULL, NULL))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto failed;
    }
    if (extra)
    {
        traits += name_size;
        size = 19;
        memcpy(traits, &size, sizeof(size));
        traits[2] = 1;
        memcpy(traits + 3, &group, sizeof(group));
    }
    if (FAILED(hr = weak_reference_source_init(&impl->weak_reference_source,
            (IUnknown *)&impl->ILoggingChannel_iface))) goto failed;
    status = EventRegister(&impl->id, logging_channel_enable,
            impl_from_IWeakReference(impl->weak_reference_source.weak_reference), &impl->registration);
    if (status)
    {
        hr = HRESULT_FROM_WIN32(status);
        ILoggingChannel_Release(&impl->ILoggingChannel_iface);
        return hr;
    }
    /* Traits are optional on older ETW implementations. Registration and writes
     * have different error contracts and must retain their failure status. */
    EventSetInformation(impl->registration, EventProviderSetTraits, impl->traits, impl->traits_size);
    *out = &impl->ILoggingChannel_iface;
    return S_OK;
failed:
    WindowsDeleteString(impl->name);
    free(impl->traits);
    free(impl);
    return hr;
}


static HRESULT channel_factory_query_interface(struct logging_channel_factory *impl, REFIID iid,
        void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_ILoggingChannelFactory))
        *out = &impl->ILoggingChannelFactory_iface;
    else if (IsEqualGUID(iid, &IID_ILoggingChannelFactory2))
        *out = &impl->ILoggingChannelFactory2_iface;
    else
        return E_NOINTERFACE;
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static HRESULT WINAPI channel_factory_QueryInterface(IActivationFactory *iface, REFIID iid,
        void **out)
{
    return channel_factory_query_interface(channel_factory_from_IActivationFactory(iface), iid,
            out);
}

static ULONG WINAPI channel_factory_AddRef(IActivationFactory *iface)
{
    return InterlockedIncrement(&channel_factory_from_IActivationFactory(iface)->ref);
}

static ULONG WINAPI channel_factory_Release(IActivationFactory *iface)
{
    return InterlockedDecrement(&channel_factory_from_IActivationFactory(iface)->ref);
}

static HRESULT WINAPI channel_factory_GetIids(IActivationFactory *iface, ULONG *count, IID **iids)
{
    IID *values;

    *count = 0;
    *iids = NULL;
    if (!(values = CoTaskMemAlloc(3 * sizeof(*values)))) return E_OUTOFMEMORY;
    values[0] = IID_IActivationFactory;
    values[1] = IID_ILoggingChannelFactory;
    values[2] = IID_ILoggingChannelFactory2;
    *iids = values;
    *count = 3;
    return S_OK;
}

static HRESULT WINAPI channel_factory_GetRuntimeClassName(IActivationFactory *iface,
        HSTRING *class_name)
{
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI channel_factory_GetTrustLevel(IActivationFactory *iface,
        TrustLevel *trust_level)
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI channel_factory_ActivateInstance(IActivationFactory *iface,
        IInspectable **instance)
{
    *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl channel_factory_vtbl =
{
    channel_factory_QueryInterface,
    channel_factory_AddRef,
    channel_factory_Release,
    channel_factory_GetIids,
    channel_factory_GetRuntimeClassName,
    channel_factory_GetTrustLevel,
    channel_factory_ActivateInstance,
};

static HRESULT WINAPI channel_factory_interface_QueryInterface(ILoggingChannelFactory *iface,
        REFIID iid, void **out)
{
    return channel_factory_query_interface(channel_factory_from_ILoggingChannelFactory(iface), iid,
            out);
}

static ULONG WINAPI channel_factory_interface_AddRef(ILoggingChannelFactory *iface)
{
    return InterlockedIncrement(&channel_factory_from_ILoggingChannelFactory(iface)->ref);
}

static ULONG WINAPI channel_factory_interface_Release(ILoggingChannelFactory *iface)
{
    return InterlockedDecrement(&channel_factory_from_ILoggingChannelFactory(iface)->ref);
}

static HRESULT WINAPI channel_factory_interface_GetIids(ILoggingChannelFactory *iface,
        ULONG *count, IID **iids)
{
    return IActivationFactory_GetIids(&channel_factory_from_ILoggingChannelFactory(iface)->
            IActivationFactory_iface, count, iids);
}

static HRESULT WINAPI channel_factory_interface_GetRuntimeClassName(ILoggingChannelFactory *iface,
        HSTRING *class_name)
{
    return IActivationFactory_GetRuntimeClassName(&channel_factory_from_ILoggingChannelFactory(iface)->
            IActivationFactory_iface, class_name);
}

static HRESULT WINAPI channel_factory_interface_GetTrustLevel(ILoggingChannelFactory *iface,
        TrustLevel *trust_level)
{
    return IActivationFactory_GetTrustLevel(&channel_factory_from_ILoggingChannelFactory(iface)->
            IActivationFactory_iface, trust_level);
}

static HRESULT WINAPI channel_factory_interface_Create(ILoggingChannelFactory *iface,
        HSTRING name, ILoggingChannel **result)
{
    static const GUID legacy_provider =
            {0x4bd2826e, 0x54a1, 0x4ba9, {0xbf, 0x63, 0x92, 0xb7, 0x3e, 0xa1, 0xac, 0x4a}};

    return logging_channel_create(name, TRUE, NULL, &legacy_provider, result);
}

static const struct ILoggingChannelFactoryVtbl channel_factory_interface_vtbl =
{
    channel_factory_interface_QueryInterface,
    channel_factory_interface_AddRef,
    channel_factory_interface_Release,
    channel_factory_interface_GetIids,
    channel_factory_interface_GetRuntimeClassName,
    channel_factory_interface_GetTrustLevel,
    channel_factory_interface_Create,
};

static HRESULT WINAPI channel_factory2_QueryInterface(ILoggingChannelFactory2 *iface, REFIID iid,
        void **out)
{
    return channel_factory_query_interface(channel_factory_from_ILoggingChannelFactory2(iface), iid,
            out);
}

static ULONG WINAPI channel_factory2_AddRef(ILoggingChannelFactory2 *iface)
{
    return InterlockedIncrement(&channel_factory_from_ILoggingChannelFactory2(iface)->ref);
}

static ULONG WINAPI channel_factory2_Release(ILoggingChannelFactory2 *iface)
{
    return InterlockedDecrement(&channel_factory_from_ILoggingChannelFactory2(iface)->ref);
}

static HRESULT WINAPI channel_factory2_GetIids(ILoggingChannelFactory2 *iface, ULONG *count,
        IID **iids)
{
    return IActivationFactory_GetIids(&channel_factory_from_ILoggingChannelFactory2(iface)->
            IActivationFactory_iface, count, iids);
}

static HRESULT WINAPI channel_factory2_GetRuntimeClassName(ILoggingChannelFactory2 *iface,
        HSTRING *class_name)
{
    return IActivationFactory_GetRuntimeClassName(&channel_factory_from_ILoggingChannelFactory2(iface)->
            IActivationFactory_iface, class_name);
}

static HRESULT WINAPI channel_factory2_GetTrustLevel(ILoggingChannelFactory2 *iface,
        TrustLevel *trust_level)
{
    return IActivationFactory_GetTrustLevel(&channel_factory_from_ILoggingChannelFactory2(iface)->
            IActivationFactory_iface, trust_level);
}

static HRESULT WINAPI channel_factory2_CreateWithOptions(ILoggingChannelFactory2 *iface,
        HSTRING name, ILoggingChannelOptions *options, ILoggingChannel **result)
{
    return logging_channel_create(name, FALSE, options, NULL, result);
}

static HRESULT WINAPI channel_factory2_CreateWithOptionsAndId(ILoggingChannelFactory2 *iface,
        HSTRING name, ILoggingChannelOptions *options, GUID id, ILoggingChannel **result)
{
    return logging_channel_create(name, FALSE, options, &id, result);
}

static const struct ILoggingChannelFactory2Vtbl channel_factory2_vtbl =
{
    channel_factory2_QueryInterface,
    channel_factory2_AddRef,
    channel_factory2_Release,
    channel_factory2_GetIids,
    channel_factory2_GetRuntimeClassName,
    channel_factory2_GetTrustLevel,
    channel_factory2_CreateWithOptions,
    channel_factory2_CreateWithOptionsAndId,
};

static struct logging_channel_factory channel_factory =
{
    {&channel_factory_vtbl},
    {&channel_factory_interface_vtbl},
    {&channel_factory2_vtbl},
    1,
};

IActivationFactory *logging_channel_factory = &channel_factory.IActivationFactory_iface;

BOOL logging_channel_factory_can_unload(void)
{
    return InterlockedCompareExchange(&channel_factory.ref, 0, 0) == 1;
}
