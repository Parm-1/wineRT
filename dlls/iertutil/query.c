/*
 * Windows.Foundation.WwwFormUrlDecoder implementation
 *
 * Copyright 2026 Parminder Singh
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include <stdint.h>

#include "private.h"
#include "shlwapi.h"
#include "initguid.h"
#include "weakref.h"

WINE_DEFAULT_DEBUG_CHANNEL(iertutil);

struct decoder_entry
{
    IWwwFormUrlDecoderEntry IWwwFormUrlDecoderEntry_iface;
    LONG ref;
    HSTRING name;
    HSTRING value;
};

struct decoder
{
    IWwwFormUrlDecoderRuntimeClass IWwwFormUrlDecoderRuntimeClass_iface;
    IVectorView_IWwwFormUrlDecoderEntry IVectorView_iface;
    IIterable_IWwwFormUrlDecoderEntry IIterable_iface;
    struct weak_reference_source weak_source;
    UINT32 size;
    IWwwFormUrlDecoderEntry **entries;
};

struct decoder_iterator
{
    IIterator_IWwwFormUrlDecoderEntry IIterator_iface;
    LONG ref;
    struct decoder *decoder;
    SRWLOCK lock;
    UINT32 index;
};

static HRESULT inspectable_get_iids(ULONG count, const IID *src, ULONG *iid_count, IID **iids)
{
    IID *copy;

    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    *iids = NULL;
    if (!(copy = CoTaskMemAlloc(count * sizeof(*copy)))) return E_OUTOFMEMORY;
    memcpy(copy, src, count * sizeof(*copy));
    *iid_count = count;
    *iids = copy;
    return S_OK;
}

static HRESULT inspectable_get_class_name(const WCHAR *name, HSTRING *class_name)
{
    if (!class_name) return E_POINTER;
    *class_name = NULL;
    return WindowsCreateString(name, wcslen(name), class_name);
}

static HRESULT inspectable_get_trust_level(TrustLevel *trust_level)
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static inline struct decoder_entry *entry_from_iface(IWwwFormUrlDecoderEntry *iface)
{
    return CONTAINING_RECORD(iface, struct decoder_entry, IWwwFormUrlDecoderEntry_iface);
}

static HRESULT WINAPI entry_QueryInterface(IWwwFormUrlDecoderEntry *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject)
            || IsEqualGUID(iid, &IID_IWwwFormUrlDecoderEntry))
    {
        IWwwFormUrlDecoderEntry_AddRef(iface);
        *out = iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI entry_AddRef(IWwwFormUrlDecoderEntry *iface)
{
    return InterlockedIncrement(&entry_from_iface(iface)->ref);
}

static ULONG WINAPI entry_Release(IWwwFormUrlDecoderEntry *iface)
{
    struct decoder_entry *entry = entry_from_iface(iface);
    ULONG ref = InterlockedDecrement(&entry->ref);

    if (!ref)
    {
        WindowsDeleteString(entry->name);
        WindowsDeleteString(entry->value);
        free(entry);
    }
    return ref;
}

static HRESULT WINAPI entry_GetIids(IWwwFormUrlDecoderEntry *iface, ULONG *count, IID **iids)
{
    return inspectable_get_iids(1, &IID_IWwwFormUrlDecoderEntry, count, iids);
}

static HRESULT WINAPI entry_GetRuntimeClassName(IWwwFormUrlDecoderEntry *iface, HSTRING *name)
{
    return inspectable_get_class_name(RuntimeClass_Windows_Foundation_WwwFormUrlDecoderEntry, name);
}

static HRESULT WINAPI entry_GetTrustLevel(IWwwFormUrlDecoderEntry *iface, TrustLevel *level)
{
    return inspectable_get_trust_level(level);
}

static HRESULT WINAPI entry_get_Name(IWwwFormUrlDecoderEntry *iface, HSTRING *value)
{
    if (!value) return E_POINTER;
    *value = NULL;
    return WindowsDuplicateString(entry_from_iface(iface)->name, value);
}

static HRESULT WINAPI entry_get_Value(IWwwFormUrlDecoderEntry *iface, HSTRING *value)
{
    if (!value) return E_POINTER;
    *value = NULL;
    return WindowsDuplicateString(entry_from_iface(iface)->value, value);
}

static const IWwwFormUrlDecoderEntryVtbl entry_vtbl =
{
    entry_QueryInterface,
    entry_AddRef,
    entry_Release,
    entry_GetIids,
    entry_GetRuntimeClassName,
    entry_GetTrustLevel,
    entry_get_Name,
    entry_get_Value,
};

static HRESULT unescape_component(HSTRING input, HSTRING *value)
{
    const WCHAR *raw_buffer;
    UINT32 i, input_length;
    DWORD output_length;
    WCHAR *buffer;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;

    raw_buffer = WindowsGetStringRawBuffer(input, &input_length);
    for (i = 0; i < input_length; ++i)
        if (!raw_buffer[i]) return E_INVALIDARG;

    if (input_length == UINT32_MAX) return E_OUTOFMEMORY;
    output_length = input_length + 1;
    if (!(buffer = malloc((SIZE_T)output_length * sizeof(*buffer)))) return E_OUTOFMEMORY;

    hr = UrlUnescapeW((WCHAR *)raw_buffer, buffer, &output_length, URL_UNESCAPE_URI_COMPONENT);
    if (SUCCEEDED(hr)) hr = WindowsCreateString(buffer, output_length, value);

    free(buffer);
    return hr;
}

static HRESULT decode_component(const WCHAR *input, UINT32 length, HSTRING *value)
{
    HSTRING encoded = NULL;
    WCHAR *buffer;
    UINT32 i;
    HRESULT hr;

    if (length == UINT32_MAX) return E_OUTOFMEMORY;
    if (!(buffer = malloc(((SIZE_T)length + 1) * sizeof(*buffer)))) return E_OUTOFMEMORY;
    for (i = 0; i < length; ++i) buffer[i] = input[i] == '+' ? ' ' : input[i];
    buffer[length] = 0;
    hr = WindowsCreateString(buffer, length, &encoded);
    free(buffer);
    if (FAILED(hr)) return hr;
    hr = unescape_component(encoded, value);
    WindowsDeleteString(encoded);
    return hr;
}

static HRESULT entry_create(const WCHAR *name, UINT32 name_length, const WCHAR *value,
        UINT32 value_length, IWwwFormUrlDecoderEntry **out)
{
    struct decoder_entry *entry;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(entry = calloc(1, sizeof(*entry)))) return E_OUTOFMEMORY;
    entry->IWwwFormUrlDecoderEntry_iface.lpVtbl = &entry_vtbl;
    entry->ref = 1;
    if (FAILED(hr = decode_component(name, name_length, &entry->name))
            || FAILED(hr = decode_component(value, value_length, &entry->value)))
    {
        IWwwFormUrlDecoderEntry_Release(&entry->IWwwFormUrlDecoderEntry_iface);
        return hr;
    }
    *out = &entry->IWwwFormUrlDecoderEntry_iface;
    return S_OK;
}

static const WCHAR *find_char(const WCHAR *string, const WCHAR *end, WCHAR value)
{
    while (string < end && *string != value) ++string;
    return string;
}

static inline struct decoder *decoder_from_iface(IWwwFormUrlDecoderRuntimeClass *iface)
{
    return CONTAINING_RECORD(iface, struct decoder, IWwwFormUrlDecoderRuntimeClass_iface);
}

static inline struct decoder *decoder_from_vector(IVectorView_IWwwFormUrlDecoderEntry *iface)
{
    return CONTAINING_RECORD(iface, struct decoder, IVectorView_iface);
}

static inline struct decoder *decoder_from_iterable(IIterable_IWwwFormUrlDecoderEntry *iface)
{
    return CONTAINING_RECORD(iface, struct decoder, IIterable_iface);
}

static HRESULT WINAPI decoder_QueryInterface(IWwwFormUrlDecoderRuntimeClass *iface, REFIID iid,
        void **out)
{
    struct decoder *decoder = decoder_from_iface(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject)
            || IsEqualGUID(iid, &IID_IWwwFormUrlDecoderRuntimeClass))
        *out = iface;
    else if (IsEqualGUID(iid, &IID_IWeakReferenceSource))
        *out = &decoder->weak_source.IWeakReferenceSource_iface;
    else if (IsEqualGUID(iid, &IID_IVectorView_IWwwFormUrlDecoderEntry))
        *out = &decoder->IVectorView_iface;
    else if (IsEqualGUID(iid, &IID_IIterable_IWwwFormUrlDecoderEntry))
        *out = &decoder->IIterable_iface;
    else
        return E_NOINTERFACE;

    IWwwFormUrlDecoderRuntimeClass_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI decoder_AddRef(IWwwFormUrlDecoderRuntimeClass *iface)
{
    return weak_reference_strong_add_ref(&decoder_from_iface(iface)->weak_source);
}

static ULONG WINAPI decoder_Release(IWwwFormUrlDecoderRuntimeClass *iface)
{
    struct decoder *decoder = decoder_from_iface(iface);
    ULONG ref = weak_reference_strong_release(&decoder->weak_source);
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < decoder->size; ++i)
            IWwwFormUrlDecoderEntry_Release(decoder->entries[i]);
        free(decoder->entries);
        free(decoder);
    }
    return ref;
}

static HRESULT WINAPI decoder_GetIids(IWwwFormUrlDecoderRuntimeClass *iface, ULONG *count,
        IID **iids)
{
    const IID ids[] = {IID_IWwwFormUrlDecoderRuntimeClass, IID_IWeakReferenceSource,
            IID_IIterable_IWwwFormUrlDecoderEntry, IID_IVectorView_IWwwFormUrlDecoderEntry};

    return inspectable_get_iids(ARRAY_SIZE(ids), ids, count, iids);
}

static HRESULT WINAPI decoder_GetRuntimeClassName(IWwwFormUrlDecoderRuntimeClass *iface,
        HSTRING *name)
{
    return inspectable_get_class_name(RuntimeClass_Windows_Foundation_WwwFormUrlDecoder, name);
}

static HRESULT WINAPI decoder_GetTrustLevel(IWwwFormUrlDecoderRuntimeClass *iface,
        TrustLevel *level)
{
    return inspectable_get_trust_level(level);
}

static HRESULT WINAPI decoder_GetFirstValueByName(IWwwFormUrlDecoderRuntimeClass *iface,
        HSTRING name, HSTRING *value)
{
    struct decoder *decoder = decoder_from_iface(iface);
    INT32 order;
    UINT32 i;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    for (i = 0; i < decoder->size; ++i)
    {
        struct decoder_entry *entry = entry_from_iface(decoder->entries[i]);

        if (FAILED(hr = WindowsCompareStringOrdinal(entry->name, name, &order))) return hr;
        if (!order) return WindowsDuplicateString(entry->value, value);
    }
    return E_INVALIDARG;
}

static const IWwwFormUrlDecoderRuntimeClassVtbl decoder_vtbl =
{
    decoder_QueryInterface,
    decoder_AddRef,
    decoder_Release,
    decoder_GetIids,
    decoder_GetRuntimeClassName,
    decoder_GetTrustLevel,
    decoder_GetFirstValueByName,
};

static HRESULT WINAPI vector_QueryInterface(IVectorView_IWwwFormUrlDecoderEntry *iface,
        REFIID iid, void **out)
{
    return decoder_QueryInterface(&decoder_from_vector(iface)->IWwwFormUrlDecoderRuntimeClass_iface,
            iid, out);
}

static ULONG WINAPI vector_AddRef(IVectorView_IWwwFormUrlDecoderEntry *iface)
{
    return decoder_AddRef(&decoder_from_vector(iface)->IWwwFormUrlDecoderRuntimeClass_iface);
}

static ULONG WINAPI vector_Release(IVectorView_IWwwFormUrlDecoderEntry *iface)
{
    return decoder_Release(&decoder_from_vector(iface)->IWwwFormUrlDecoderRuntimeClass_iface);
}

static HRESULT WINAPI vector_GetIids(IVectorView_IWwwFormUrlDecoderEntry *iface, ULONG *count,
        IID **iids)
{
    return decoder_GetIids(&decoder_from_vector(iface)->IWwwFormUrlDecoderRuntimeClass_iface,
            count, iids);
}

static HRESULT WINAPI vector_GetRuntimeClassName(IVectorView_IWwwFormUrlDecoderEntry *iface,
        HSTRING *name)
{
    return decoder_GetRuntimeClassName(
            &decoder_from_vector(iface)->IWwwFormUrlDecoderRuntimeClass_iface, name);
}

static HRESULT WINAPI vector_GetTrustLevel(IVectorView_IWwwFormUrlDecoderEntry *iface,
        TrustLevel *level)
{
    return decoder_GetTrustLevel(&decoder_from_vector(iface)->IWwwFormUrlDecoderRuntimeClass_iface,
            level);
}

static HRESULT WINAPI vector_GetAt(IVectorView_IWwwFormUrlDecoderEntry *iface, UINT32 index,
        IWwwFormUrlDecoderEntry **value)
{
    struct decoder *decoder = decoder_from_vector(iface);

    if (!value) return E_POINTER;
    *value = NULL;
    if (index >= decoder->size) return E_BOUNDS;
    IWwwFormUrlDecoderEntry_AddRef(*value = decoder->entries[index]);
    return S_OK;
}

static HRESULT WINAPI vector_get_Size(IVectorView_IWwwFormUrlDecoderEntry *iface, UINT32 *value)
{
    if (!value) return E_POINTER;
    *value = decoder_from_vector(iface)->size;
    return S_OK;
}

static HRESULT WINAPI vector_IndexOf(IVectorView_IWwwFormUrlDecoderEntry *iface,
        IWwwFormUrlDecoderEntry *entry, UINT32 *index, boolean *found)
{
    struct decoder *decoder = decoder_from_vector(iface);
    UINT32 i;

    if (!index || !found) return E_POINTER;
    for (i = 0; i < decoder->size; ++i)
        if (decoder->entries[i] == entry) break;
    *found = i < decoder->size;
    *index = *found ? i : 0;
    return S_OK;
}

static HRESULT WINAPI vector_GetMany(IVectorView_IWwwFormUrlDecoderEntry *iface,
        UINT32 start, UINT32 capacity, IWwwFormUrlDecoderEntry **items, UINT32 *count)
{
    struct decoder *decoder = decoder_from_vector(iface);
    UINT32 i;

    if (!count || (capacity && !items)) return E_POINTER;
    *count = 0;
    if (start >= decoder->size) return E_BOUNDS;
    for (i = start; i < decoder->size && *count < capacity; ++i)
    {
        IWwwFormUrlDecoderEntry_AddRef(decoder->entries[i]);
        items[(*count)++] = decoder->entries[i];
    }
    return S_OK;
}

static const IVectorView_IWwwFormUrlDecoderEntryVtbl vector_vtbl =
{
    vector_QueryInterface,
    vector_AddRef,
    vector_Release,
    vector_GetIids,
    vector_GetRuntimeClassName,
    vector_GetTrustLevel,
    vector_GetAt,
    vector_get_Size,
    vector_IndexOf,
    vector_GetMany,
};

static inline struct decoder_iterator *iterator_from_iface(
        IIterator_IWwwFormUrlDecoderEntry *iface)
{
    return CONTAINING_RECORD(iface, struct decoder_iterator, IIterator_iface);
}

static HRESULT WINAPI iterator_QueryInterface(IIterator_IWwwFormUrlDecoderEntry *iface,
        REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IInspectable)
            && !IsEqualGUID(iid, &IID_IAgileObject)
            && !IsEqualGUID(iid, &IID_IIterator_IWwwFormUrlDecoderEntry))
        return E_NOINTERFACE;
    IIterator_IWwwFormUrlDecoderEntry_AddRef(iface);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI iterator_AddRef(IIterator_IWwwFormUrlDecoderEntry *iface)
{
    return InterlockedIncrement(&iterator_from_iface(iface)->ref);
}

static ULONG WINAPI iterator_Release(IIterator_IWwwFormUrlDecoderEntry *iface)
{
    struct decoder_iterator *iterator = iterator_from_iface(iface);
    ULONG ref = InterlockedDecrement(&iterator->ref);

    if (!ref)
    {
        decoder_Release(&iterator->decoder->IWwwFormUrlDecoderRuntimeClass_iface);
        free(iterator);
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids(IIterator_IWwwFormUrlDecoderEntry *iface, ULONG *count,
        IID **iids)
{
    return inspectable_get_iids(1, &IID_IIterator_IWwwFormUrlDecoderEntry, count, iids);
}

static HRESULT WINAPI iterator_GetRuntimeClassName(IIterator_IWwwFormUrlDecoderEntry *iface,
        HSTRING *name)
{
    if (!name) return E_POINTER;
    *name = NULL;
    return S_OK;
}

static HRESULT WINAPI iterator_GetTrustLevel(IIterator_IWwwFormUrlDecoderEntry *iface,
        TrustLevel *level)
{
    return inspectable_get_trust_level(level);
}

static HRESULT WINAPI iterator_get_Current(IIterator_IWwwFormUrlDecoderEntry *iface,
        IWwwFormUrlDecoderEntry **value)
{
    struct decoder_iterator *iterator = iterator_from_iface(iface);
    HRESULT hr = S_OK;

    AcquireSRWLockShared(&iterator->lock);
    if (iterator->index >= iterator->decoder->size)
    {
        if (value) *value = NULL;
        hr = E_BOUNDS;
    }
    else if (!value)
        hr = E_POINTER;
    else
        IWwwFormUrlDecoderEntry_AddRef(*value = iterator->decoder->entries[iterator->index]);
    ReleaseSRWLockShared(&iterator->lock);
    return hr;
}

static HRESULT WINAPI iterator_get_HasCurrent(IIterator_IWwwFormUrlDecoderEntry *iface,
        boolean *value)
{
    struct decoder_iterator *iterator = iterator_from_iface(iface);

    if (!value) return E_POINTER;
    AcquireSRWLockShared(&iterator->lock);
    *value = iterator->index < iterator->decoder->size;
    ReleaseSRWLockShared(&iterator->lock);
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext(IIterator_IWwwFormUrlDecoderEntry *iface, boolean *value)
{
    struct decoder_iterator *iterator = iterator_from_iface(iface);

    if (!value) return E_POINTER;
    AcquireSRWLockExclusive(&iterator->lock);
    if (iterator->index < iterator->decoder->size) ++iterator->index;
    *value = iterator->index < iterator->decoder->size;
    ReleaseSRWLockExclusive(&iterator->lock);
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany(IIterator_IWwwFormUrlDecoderEntry *iface, UINT32 capacity,
        IWwwFormUrlDecoderEntry **items, UINT32 *count)
{
    struct decoder_iterator *iterator = iterator_from_iface(iface);
    HRESULT hr;

    if (!count || (capacity && !items)) return E_POINTER;
    if (!capacity)
    {
        *count = 0;
        return S_OK;
    }
    AcquireSRWLockExclusive(&iterator->lock);
    if (iterator->index >= iterator->decoder->size)
    {
        *count = 0;
        ReleaseSRWLockExclusive(&iterator->lock);
        return S_OK;
    }
    hr = vector_GetMany(&iterator->decoder->IVectorView_iface, iterator->index, capacity,
            items, count);
    if (SUCCEEDED(hr)) iterator->index += *count;
    ReleaseSRWLockExclusive(&iterator->lock);
    return hr;
}

static const IIterator_IWwwFormUrlDecoderEntryVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static HRESULT WINAPI iterable_QueryInterface(IIterable_IWwwFormUrlDecoderEntry *iface,
        REFIID iid, void **out)
{
    return decoder_QueryInterface(&decoder_from_iterable(iface)->IWwwFormUrlDecoderRuntimeClass_iface,
            iid, out);
}

static ULONG WINAPI iterable_AddRef(IIterable_IWwwFormUrlDecoderEntry *iface)
{
    return decoder_AddRef(&decoder_from_iterable(iface)->IWwwFormUrlDecoderRuntimeClass_iface);
}

static ULONG WINAPI iterable_Release(IIterable_IWwwFormUrlDecoderEntry *iface)
{
    return decoder_Release(&decoder_from_iterable(iface)->IWwwFormUrlDecoderRuntimeClass_iface);
}

static HRESULT WINAPI iterable_GetIids(IIterable_IWwwFormUrlDecoderEntry *iface, ULONG *count,
        IID **iids)
{
    return decoder_GetIids(&decoder_from_iterable(iface)->IWwwFormUrlDecoderRuntimeClass_iface,
            count, iids);
}

static HRESULT WINAPI iterable_GetRuntimeClassName(IIterable_IWwwFormUrlDecoderEntry *iface,
        HSTRING *name)
{
    return decoder_GetRuntimeClassName(
            &decoder_from_iterable(iface)->IWwwFormUrlDecoderRuntimeClass_iface, name);
}

static HRESULT WINAPI iterable_GetTrustLevel(IIterable_IWwwFormUrlDecoderEntry *iface,
        TrustLevel *level)
{
    return decoder_GetTrustLevel(&decoder_from_iterable(iface)->IWwwFormUrlDecoderRuntimeClass_iface,
            level);
}

static HRESULT WINAPI iterable_First(IIterable_IWwwFormUrlDecoderEntry *iface,
        IIterator_IWwwFormUrlDecoderEntry **value)
{
    struct decoder *decoder = decoder_from_iterable(iface);
    struct decoder_iterator *iterator;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!(iterator = calloc(1, sizeof(*iterator)))) return E_OUTOFMEMORY;
    iterator->IIterator_iface.lpVtbl = &iterator_vtbl;
    iterator->ref = 1;
    InitializeSRWLock(&iterator->lock);
    decoder_AddRef(&decoder->IWwwFormUrlDecoderRuntimeClass_iface);
    iterator->decoder = decoder;
    *value = &iterator->IIterator_iface;
    return S_OK;
}

static const IIterable_IWwwFormUrlDecoderEntryVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    iterable_First,
};

HRESULT www_form_url_decoder_create(HSTRING query, IWwwFormUrlDecoderRuntimeClass **out)
{
    const WCHAR *raw, *segment, *end, *equals;
    struct decoder *decoder;
    UINT32 length, count = 0, i = 0;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    raw = WindowsGetStringRawBuffer(query, &length);
    if (length)
    {
        if (*raw == '?') ++raw, --length;
        /* Every separator starts a new field, including a trailing empty one. */
        count = 1;
        for (i = 0; i < length; ++i)
        {
            if (raw[i] != '&') continue;
            if (count == UINT32_MAX) return E_OUTOFMEMORY;
            ++count;
        }
    }

    if (!(decoder = calloc(1, sizeof(*decoder)))) return E_OUTOFMEMORY;
    decoder->IWwwFormUrlDecoderRuntimeClass_iface.lpVtbl = &decoder_vtbl;
    decoder->IVectorView_iface.lpVtbl = &vector_vtbl;
    decoder->IIterable_iface.lpVtbl = &iterable_vtbl;
    if (FAILED(hr = weak_reference_source_init(&decoder->weak_source,
            (IUnknown *)&decoder->IWwwFormUrlDecoderRuntimeClass_iface)))
    {
        free(decoder);
        return hr;
    }
    if (count && !(decoder->entries = calloc(count, sizeof(*decoder->entries))))
    {
        decoder_Release(&decoder->IWwwFormUrlDecoderRuntimeClass_iface);
        return E_OUTOFMEMORY;
    }

    for (segment = raw, end = raw + length, i = 0; i < count; ++i)
    {
        const WCHAR *next = find_char(segment, end, '&');
        UINT32 name_length, value_length;

        equals = find_char(segment, next, '=');
        name_length = equals - segment;
        value_length = equals < next ? next - equals - 1 : 0;
        hr = entry_create(segment, name_length, equals < next ? equals + 1 : next,
                value_length, &decoder->entries[i]);
        if (FAILED(hr)) break;
        segment = next < end ? next + 1 : end;
    }
    decoder->size = i;
    if (FAILED(hr))
    {
        decoder_Release(&decoder->IWwwFormUrlDecoderRuntimeClass_iface);
        return hr;
    }
    *out = &decoder->IWwwFormUrlDecoderRuntimeClass_iface;
    return S_OK;
}
