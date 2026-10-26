/* WinRT Windows.Globalization.NumberFormatting.NumeralSystemTranslator implementation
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

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(locale);

struct numeral_system
{
    const WCHAR *name;
    WCHAR zero;
    BOOL arabic_symbols;
};

static const struct numeral_system numeral_systems[] =
{
    {L"Arab",     0x0660, TRUE},
    {L"ArabExt",  0x06f0, TRUE},
    {L"Bali",     0x1b50, FALSE},
    {L"Beng",     0x09e6, FALSE},
    {L"Cham",     0xaa50, FALSE},
    {L"Deva",     0x0966, FALSE},
    {L"FullWide", 0xff10, FALSE},
    {L"Gujr",     0x0ae6, FALSE},
    {L"Guru",     0x0a66, FALSE},
    {L"Java",     0xa9d0, FALSE},
    {L"Kali",     0xa900, FALSE},
    {L"Khmr",     0x17e0, FALSE},
    {L"Knda",     0x0ce6, FALSE},
    {L"Lana",     0x1a80, FALSE},
    {L"LanaTham", 0x1a90, FALSE},
    {L"Laoo",     0x0ed0, FALSE},
    {L"Latn",     0x0030, FALSE},
    {L"Lepc",     0x1c40, FALSE},
    {L"Limb",     0x1946, FALSE},
    {L"Mlym",     0x0d66, FALSE},
    {L"Mong",     0x1810, FALSE},
    {L"Mtei",     0xabf0, FALSE},
    {L"Mymr",     0x1040, FALSE},
    {L"MymrShan", 0x1090, FALSE},
    {L"Nkoo",     0x07c0, FALSE},
    {L"Olck",     0x1c50, FALSE},
    {L"Orya",     0x0b66, FALSE},
    {L"Saur",     0xa8d0, FALSE},
    {L"Sund",     0x1bb0, FALSE},
    {L"Talu",     0x19d0, FALSE},
    {L"TamlDec",  0x0be6, FALSE},
    {L"Telu",     0x0c66, FALSE},
    {L"Thai",     0x0e50, FALSE},
    {L"Tibt",     0x0f20, FALSE},
    {L"Vaii",     0xa620, FALSE},
};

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

struct numeral_system_translator
{
    INumeralSystemTranslator INumeralSystemTranslator_iface;
    struct weak_reference_source weak_reference_source;
    IVectorView_HSTRING *languages;
    HSTRING resolved_language;
    const struct numeral_system *system;
    SRWLOCK lock;
};

struct numeral_system_translator_factory
{
    IActivationFactory IActivationFactory_iface;
    INumeralSystemTranslatorFactory INumeralSystemTranslatorFactory_iface;
    LONG ref;
};

static inline struct weak_reference *impl_from_IWeakReference(IWeakReference *iface)
{
    return CONTAINING_RECORD(iface, struct weak_reference, IWeakReference_iface);
}

static inline struct weak_reference_source *impl_from_IWeakReferenceSource(IWeakReferenceSource *iface)
{
    return CONTAINING_RECORD(iface, struct weak_reference_source, IWeakReferenceSource_iface);
}

static inline struct numeral_system_translator *impl_from_INumeralSystemTranslator(
        INumeralSystemTranslator *iface)
{
    return CONTAINING_RECORD(iface, struct numeral_system_translator, INumeralSystemTranslator_iface);
}

static inline struct numeral_system_translator_factory *factory_from_IActivationFactory(
        IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct numeral_system_translator_factory, IActivationFactory_iface);
}

static inline struct numeral_system_translator_factory *factory_from_INumeralSystemTranslatorFactory(
        INumeralSystemTranslatorFactory *iface)
{
    return CONTAINING_RECORD(iface, struct numeral_system_translator_factory,
            INumeralSystemTranslatorFactory_iface);
}

static HRESULT WINAPI weak_reference_QueryInterface(IWeakReference *iface, REFIID iid, void **out)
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

    if (!ref) free(impl);
    return ref;
}

static HRESULT WINAPI weak_reference_Resolve(IWeakReference *iface, REFIID iid, IInspectable **out)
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

    if (!ref) IWeakReference_Release(source->weak_reference);
    return ref;
}

static const struct numeral_system *find_numeral_system(HSTRING value)
{
    const WCHAR *buffer = WindowsGetStringRawBuffer(value, NULL);
    UINT32 length = WindowsGetStringLen(value);
    unsigned int i;

    if (!length) return NULL;
    for (i = 0; i < ARRAY_SIZE(numeral_systems); ++i)
    {
        UINT32 name_length = wcslen(numeral_systems[i].name);
        if (length == name_length && CompareStringOrdinal(buffer, length,
                numeral_systems[i].name, name_length, TRUE) == CSTR_EQUAL)
            return &numeral_systems[i];
    }
    return NULL;
}

static const struct numeral_system *default_numeral_system(const WCHAR *locale)
{
    static const struct numeral_system latin = {L"Latn", '0', FALSE};
    WCHAR digits[32];
    unsigned int i;

    if (GetLocaleInfoEx(locale, LOCALE_SNATIVEDIGITS, digits, ARRAY_SIZE(digits)))
    {
        for (i = 0; i < ARRAY_SIZE(numeral_systems); ++i)
            if (numeral_systems[i].zero == digits[0]) return &numeral_systems[i];
    }
    return &latin;
}

static HRESULT WINAPI translator_QueryInterface(INumeralSystemTranslator *iface, REFIID iid,
        void **out)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) ||
            IsEqualGUID(iid, &IID_INumeralSystemTranslator))
        *out = iface;
    else if (IsEqualGUID(iid, &IID_IWeakReferenceSource))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
        return E_NOINTERFACE;

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI translator_AddRef(INumeralSystemTranslator *iface)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);
    return weak_reference_strong_add_ref(&impl->weak_reference_source);
}

static ULONG WINAPI translator_Release(INumeralSystemTranslator *iface)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);
    ULONG ref = weak_reference_strong_release(&impl->weak_reference_source);

    if (!ref)
    {
        IVectorView_HSTRING_Release(impl->languages);
        WindowsDeleteString(impl->resolved_language);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI translator_GetIids(INumeralSystemTranslator *iface, ULONG *count, IID **iids)
{
    TRACE("iface %p, count %p, iids %p.\n", iface, count, iids);

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = CoTaskMemAlloc(2 * sizeof(**iids));
    if (!*iids) return E_OUTOFMEMORY;
    (*iids)[0] = IID_INumeralSystemTranslator;
    (*iids)[1] = IID_IWeakReferenceSource;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI translator_GetRuntimeClassName(INumeralSystemTranslator *iface,
        HSTRING *class_name)
{
    TRACE("iface %p, class_name %p.\n", iface, class_name);
    if (!class_name) return E_POINTER;
    return WindowsCreateString(RuntimeClass_Windows_Globalization_NumberFormatting_NumeralSystemTranslator,
            wcslen(RuntimeClass_Windows_Globalization_NumberFormatting_NumeralSystemTranslator), class_name);
}

static HRESULT WINAPI translator_GetTrustLevel(INumeralSystemTranslator *iface,
        TrustLevel *trust_level)
{
    TRACE("iface %p, trust_level %p.\n", iface, trust_level);
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI translator_get_Languages(INumeralSystemTranslator *iface,
        IVectorView_HSTRING **value)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);

    TRACE("iface %p, value %p.\n", iface, value);
    if (!value) return E_POINTER;
    *value = impl->languages;
    IVectorView_HSTRING_AddRef(*value);
    return S_OK;
}

static HRESULT WINAPI translator_get_ResolvedLanguage(INumeralSystemTranslator *iface,
        HSTRING *value)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);

    TRACE("iface %p, value %p.\n", iface, value);
    if (!value) return E_POINTER;
    return WindowsDuplicateString(impl->resolved_language, value);
}

static HRESULT WINAPI translator_get_NumeralSystem(INumeralSystemTranslator *iface, HSTRING *value)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);
    const struct numeral_system *system;

    TRACE("iface %p, value %p.\n", iface, value);
    if (!value) return E_POINTER;

    AcquireSRWLockShared(&impl->lock);
    system = impl->system;
    ReleaseSRWLockShared(&impl->lock);
    return WindowsCreateString(system->name, wcslen(system->name), value);
}

static HRESULT WINAPI translator_put_NumeralSystem(INumeralSystemTranslator *iface, HSTRING value)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);
    const struct numeral_system *system;

    TRACE("iface %p, value %s.\n", iface, debugstr_hstring(value));
    if (!(system = find_numeral_system(value))) return E_INVALIDARG;

    AcquireSRWLockExclusive(&impl->lock);
    impl->system = system;
    ReleaseSRWLockExclusive(&impl->lock);
    return S_OK;
}

static BOOL is_latin_digit(WCHAR ch)
{
    return ch >= '0' && ch <= '9';
}

static HRESULT WINAPI translator_TranslateNumerals(INumeralSystemTranslator *iface, HSTRING value,
        HSTRING *result)
{
    struct numeral_system_translator *impl = impl_from_INumeralSystemTranslator(iface);
    const struct numeral_system *system;
    const WCHAR *input;
    WCHAR *output;
    HSTRING_BUFFER buffer;
    UINT32 length, i;
    HRESULT hr;

    TRACE("iface %p, value %s, result %p.\n", iface, debugstr_hstring(value), result);
    if (!result) return E_POINTER;
    *result = NULL;

    input = WindowsGetStringRawBuffer(value, &length);
    if (!length) return WindowsCreateString(NULL, 0, result);
    if (FAILED(hr = WindowsPreallocateStringBuffer(length, &output, &buffer))) return hr;

    AcquireSRWLockShared(&impl->lock);
    system = impl->system;
    ReleaseSRWLockShared(&impl->lock);

    for (i = 0; i < length; ++i)
    {
        WCHAR ch = input[i];

        if (is_latin_digit(ch))
            output[i] = system->zero + ch - '0';
        else if (system->arabic_symbols && ch == '.' && i + 1 < length && is_latin_digit(input[i + 1]))
            output[i] = 0x066b;
        else if (system->arabic_symbols && ch == ',' && i + 1 < length && is_latin_digit(input[i + 1]))
            output[i] = 0x066c;
        else if (system->arabic_symbols && ch == '%' &&
                ((i && is_latin_digit(input[i - 1])) || (i + 1 < length && is_latin_digit(input[i + 1]))))
            output[i] = 0x066a;
        else if (system->arabic_symbols && ch == 0x2030 &&
                ((i && is_latin_digit(input[i - 1])) || (i + 1 < length && is_latin_digit(input[i + 1]))))
            output[i] = 0x0609;
        else
            output[i] = ch;
    }

    output[length] = 0;
    if (FAILED(hr = WindowsPromoteStringBuffer(buffer, result))) WindowsDeleteStringBuffer(buffer);
    return hr;
}

static const struct INumeralSystemTranslatorVtbl translator_vtbl =
{
    translator_QueryInterface,
    translator_AddRef,
    translator_Release,
    /* IInspectable methods */
    translator_GetIids,
    translator_GetRuntimeClassName,
    translator_GetTrustLevel,
    /* INumeralSystemTranslator methods */
    translator_get_Languages,
    translator_get_ResolvedLanguage,
    translator_get_NumeralSystem,
    translator_put_NumeralSystem,
    translator_TranslateNumerals,
};

static HRESULT translator_create(IVectorView_HSTRING *languages, const WCHAR *resolved_language,
        INumeralSystemTranslator **out)
{
    struct numeral_system_translator *impl;
    HRESULT hr;

    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->INumeralSystemTranslator_iface.lpVtbl = &translator_vtbl;
    impl->languages = languages;
    IVectorView_HSTRING_AddRef(languages);
    InitializeSRWLock(&impl->lock);

    if (FAILED(hr = WindowsCreateString(resolved_language, wcslen(resolved_language),
            &impl->resolved_language)))
        goto failed;
    impl->system = default_numeral_system(resolved_language);
    if (FAILED(hr = weak_reference_source_init(&impl->weak_reference_source,
            (IUnknown *)&impl->INumeralSystemTranslator_iface)))
        goto failed;

    *out = &impl->INumeralSystemTranslator_iface;
    return S_OK;

failed:
    WindowsDeleteString(impl->resolved_language);
    IVectorView_HSTRING_Release(impl->languages);
    free(impl);
    return hr;
}

static HRESULT collect_languages(IIterable_HSTRING *iterable, HSTRING **out_values,
        SIZE_T *out_count)
{
    IIterator_HSTRING *iterator = NULL;
    HSTRING *values = NULL;
    SIZE_T count = 0, capacity = 0;
    boolean has_current;
    HRESULT hr;

    if (FAILED(hr = IIterable_HSTRING_First(iterable, &iterator))) return hr;
    if (FAILED(hr = IIterator_HSTRING_get_HasCurrent(iterator, &has_current))) goto failed;

    while (has_current)
    {
        HSTRING value = NULL;

        if (FAILED(hr = IIterator_HSTRING_get_Current(iterator, &value))) goto failed;
        if (!WindowsGetStringLen(value))
        {
            WindowsDeleteString(value);
            hr = E_INVALIDARG;
            goto failed;
        }
        if (count == capacity)
        {
            SIZE_T new_capacity;
            HSTRING *new_values;

            if (capacity > (SIZE_T)-1 / 2 / sizeof(*values) || count == UINT_MAX)
            {
                WindowsDeleteString(value);
                hr = E_OUTOFMEMORY;
                goto failed;
            }
            new_capacity = capacity ? capacity * 2 : 4;
            new_values = realloc(values, new_capacity * sizeof(*new_values));
            if (!new_values)
            {
                WindowsDeleteString(value);
                hr = E_OUTOFMEMORY;
                goto failed;
            }
            values = new_values;
            capacity = new_capacity;
        }
        values[count++] = value;
        if (FAILED(hr = IIterator_HSTRING_MoveNext(iterator, &has_current))) goto failed;
    }

    IIterator_HSTRING_Release(iterator);
    *out_values = values;
    *out_count = count;
    return S_OK;

failed:
    if (iterator) IIterator_HSTRING_Release(iterator);
    while (count) WindowsDeleteString(values[--count]);
    free(values);
    return hr;
}

static HRESULT resolve_language(IIterable_HSTRING *iterable, WCHAR *resolved)
{
    IIterator_HSTRING *iterator = NULL;
    boolean has_current;
    BOOL found = FALSE;
    HRESULT hr;

    if (FAILED(hr = IIterable_HSTRING_First(iterable, &iterator))) return hr;
    if (FAILED(hr = IIterator_HSTRING_get_HasCurrent(iterator, &has_current))) goto done;

    while (has_current)
    {
        HSTRING value = NULL;

        if (FAILED(hr = IIterator_HSTRING_get_Current(iterator, &value))) goto done;
        if (!found && GetLocaleInfoEx(WindowsGetStringRawBuffer(value, NULL), LOCALE_SNAME,
                resolved, LOCALE_NAME_MAX_LENGTH) && resolved[0])
            found = TRUE;
        WindowsDeleteString(value);
        if (FAILED(hr = IIterator_HSTRING_MoveNext(iterator, &has_current))) goto done;
    }

    if (!found && !GetUserDefaultLocaleName(resolved, LOCALE_NAME_MAX_LENGTH)) hr = E_FAIL;

done:
    IIterator_HSTRING_Release(iterator);
    return hr;
}

static HRESULT translator_create_default(INumeralSystemTranslator **out)
{
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    IVectorView_HSTRING *languages;
    HSTRING value;
    HRESULT hr;

    if (!GetUserDefaultLocaleName(locale, ARRAY_SIZE(locale))) return E_FAIL;
    if (FAILED(hr = WindowsCreateString(locale, wcslen(locale), &value))) return hr;
    if (FAILED(hr = hstring_vector_create(&value, 1, &languages)))
    {
        WindowsDeleteString(value);
        return hr;
    }

    hr = translator_create(languages, locale, out);
    IVectorView_HSTRING_Release(languages);
    return hr;
}

static HRESULT translator_create_with_languages(IIterable_HSTRING *iterable,
        INumeralSystemTranslator **out)
{
    WCHAR resolved[LOCALE_NAME_MAX_LENGTH];
    IVectorView_HSTRING *languages = NULL;
    HSTRING *values = NULL;
    SIZE_T count = 0, i;
    HRESULT hr;

    if (!iterable) return E_INVALIDARG;
    if (FAILED(hr = collect_languages(iterable, &values, &count))) return hr;
    if (FAILED(hr = resolve_language(iterable, resolved))) goto failed;
    if (!count)
    {
        hr = E_INVALIDARG;
        goto failed;
    }
    if (FAILED(hr = hstring_vector_create(values, count, &languages))) goto failed;
    free(values);
    values = NULL;

    hr = translator_create(languages, resolved, out);
    IVectorView_HSTRING_Release(languages);
    return hr;

failed:
    for (i = 0; i < count; ++i) WindowsDeleteString(values[i]);
    free(values);
    return hr;
}

static HRESULT WINAPI factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    struct numeral_system_translator_factory *impl = factory_from_IActivationFactory(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_INumeralSystemTranslatorFactory))
        *out = &impl->INumeralSystemTranslatorFactory_iface;
    else
        return E_NOINTERFACE;

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI factory_AddRef(IActivationFactory *iface)
{
    return InterlockedIncrement(&factory_from_IActivationFactory(iface)->ref);
}

static ULONG WINAPI factory_Release(IActivationFactory *iface)
{
    return InterlockedDecrement(&factory_from_IActivationFactory(iface)->ref);
}

static HRESULT WINAPI factory_GetIids(IActivationFactory *iface, ULONG *count, IID **iids)
{
    TRACE("iface %p, count %p, iids %p.\n", iface, count, iids);
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = CoTaskMemAlloc(2 * sizeof(**iids));
    if (!*iids) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_INumeralSystemTranslatorFactory;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *class_name)
{
    TRACE("iface %p, class_name %p.\n", iface, class_name);
    if (!class_name) return E_POINTER;
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *trust_level)
{
    TRACE("iface %p, trust_level %p.\n", iface, trust_level);
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance(IActivationFactory *iface, IInspectable **instance)
{
    INumeralSystemTranslator *translator;
    HRESULT hr;

    TRACE("iface %p, instance %p.\n", iface, instance);
    if (!instance) return E_POINTER;
    *instance = NULL;
    if (SUCCEEDED(hr = translator_create_default(&translator)))
        *instance = (IInspectable *)translator;
    return hr;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

static HRESULT WINAPI translator_factory_QueryInterface(INumeralSystemTranslatorFactory *iface,
        REFIID iid, void **out)
{
    struct numeral_system_translator_factory *impl = factory_from_INumeralSystemTranslatorFactory(iface);
    return IActivationFactory_QueryInterface(&impl->IActivationFactory_iface, iid, out);
}

static ULONG WINAPI translator_factory_AddRef(INumeralSystemTranslatorFactory *iface)
{
    struct numeral_system_translator_factory *impl = factory_from_INumeralSystemTranslatorFactory(iface);
    return IActivationFactory_AddRef(&impl->IActivationFactory_iface);
}

static ULONG WINAPI translator_factory_Release(INumeralSystemTranslatorFactory *iface)
{
    struct numeral_system_translator_factory *impl = factory_from_INumeralSystemTranslatorFactory(iface);
    return IActivationFactory_Release(&impl->IActivationFactory_iface);
}

static HRESULT WINAPI translator_factory_GetIids(INumeralSystemTranslatorFactory *iface,
        ULONG *count, IID **iids)
{
    struct numeral_system_translator_factory *impl = factory_from_INumeralSystemTranslatorFactory(iface);
    return IActivationFactory_GetIids(&impl->IActivationFactory_iface, count, iids);
}

static HRESULT WINAPI translator_factory_GetRuntimeClassName(INumeralSystemTranslatorFactory *iface,
        HSTRING *class_name)
{
    struct numeral_system_translator_factory *impl = factory_from_INumeralSystemTranslatorFactory(iface);
    return IActivationFactory_GetRuntimeClassName(&impl->IActivationFactory_iface, class_name);
}

static HRESULT WINAPI translator_factory_GetTrustLevel(INumeralSystemTranslatorFactory *iface,
        TrustLevel *trust_level)
{
    struct numeral_system_translator_factory *impl = factory_from_INumeralSystemTranslatorFactory(iface);
    return IActivationFactory_GetTrustLevel(&impl->IActivationFactory_iface, trust_level);
}

static HRESULT WINAPI translator_factory_Create(INumeralSystemTranslatorFactory *iface,
        IIterable_HSTRING *languages, INumeralSystemTranslator **result)
{
    TRACE("iface %p, languages %p, result %p.\n", iface, languages, result);
    if (!result) return E_POINTER;
    *result = NULL;
    return translator_create_with_languages(languages, result);
}

static const struct INumeralSystemTranslatorFactoryVtbl translator_factory_vtbl =
{
    translator_factory_QueryInterface,
    translator_factory_AddRef,
    translator_factory_Release,
    translator_factory_GetIids,
    translator_factory_GetRuntimeClassName,
    translator_factory_GetTrustLevel,
    translator_factory_Create,
};

static struct numeral_system_translator_factory factory =
{
    {&factory_vtbl},
    {&translator_factory_vtbl},
    1,
};

IActivationFactory *numeral_system_translator_factory = &factory.IActivationFactory_iface;
