/* WinRT Windows.Globalization.DateTimeFormatting.DateTimeFormatter implementation
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(locale);

enum formatter_kind
{
    FORMATTER_LONG_DATE,
    FORMATTER_LONG_TIME,
    FORMATTER_SHORT_DATE,
    FORMATTER_SHORT_TIME,
};

struct formatter_descriptor
{
    const WCHAR *template;
    const WCHAR *pattern;
    YearFormat year;
    MonthFormat month;
    DayOfWeekFormat day_of_week;
    DayFormat day;
    HourFormat hour;
    MinuteFormat minute;
    SecondFormat second;
    DWORD flags;
    BOOL date;
};

static const struct formatter_descriptor formatter_descriptors[] =
{
    {L"longdate", L"{month.full} {day.integer}, {year.full}", YearFormat_Full,
            MonthFormat_Full, DayOfWeekFormat_None, DayFormat_Default, HourFormat_None,
            MinuteFormat_None, SecondFormat_None, DATE_LONGDATE, TRUE},
    {L"longtime", L"{hour.integer}:{minute.integer(2)}:{second.integer(2)}",
            YearFormat_None, MonthFormat_None, DayOfWeekFormat_None, DayFormat_None,
            HourFormat_Default, MinuteFormat_Default, SecondFormat_Default, 0, FALSE},
    {L"shortdate", L"{year.full}-{month.integer(2)}-{day.integer(2)}", YearFormat_Full,
            MonthFormat_Numeric, DayOfWeekFormat_None, DayFormat_Default, HourFormat_None,
            MinuteFormat_None, SecondFormat_None, DATE_SHORTDATE, TRUE},
    {L"shorttime", L"{hour.integer}:{minute.integer(2)}", YearFormat_None,
            MonthFormat_None, DayOfWeekFormat_None, DayFormat_None, HourFormat_Default,
            MinuteFormat_Default, SecondFormat_None, TIME_NOSECONDS, FALSE},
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

struct date_time_formatter
{
    IDateTimeFormatter IDateTimeFormatter_iface;
    IDateTimeFormatter2 IDateTimeFormatter2_iface;
    struct weak_reference_source weak_reference_source;
    IVectorView_HSTRING *languages;
    IVectorView_HSTRING *patterns;
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    WCHAR region[LOCALE_NAME_MAX_LENGTH];
    enum formatter_kind kind;
};

struct date_time_formatter_factory
{
    IActivationFactory IActivationFactory_iface;
    IDateTimeFormatterFactory IDateTimeFormatterFactory_iface;
    IDateTimeFormatterStatics IDateTimeFormatterStatics_iface;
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

static inline struct date_time_formatter *impl_from_IDateTimeFormatter(IDateTimeFormatter *iface)
{
    return CONTAINING_RECORD(iface, struct date_time_formatter, IDateTimeFormatter_iface);
}

static inline struct date_time_formatter *impl_from_IDateTimeFormatter2(IDateTimeFormatter2 *iface)
{
    return CONTAINING_RECORD(iface, struct date_time_formatter, IDateTimeFormatter2_iface);
}

static inline struct date_time_formatter_factory *factory_from_IActivationFactory(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct date_time_formatter_factory, IActivationFactory_iface);
}

static inline struct date_time_formatter_factory *factory_from_IDateTimeFormatterFactory(
        IDateTimeFormatterFactory *iface)
{
    return CONTAINING_RECORD(iface, struct date_time_formatter_factory, IDateTimeFormatterFactory_iface);
}

static inline struct date_time_formatter_factory *factory_from_IDateTimeFormatterStatics(
        IDateTimeFormatterStatics *iface)
{
    return CONTAINING_RECORD(iface, struct date_time_formatter_factory, IDateTimeFormatterStatics_iface);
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
    return InterlockedIncrement(&impl_from_IWeakReference(source->weak_reference)->strong_ref);
}

static ULONG weak_reference_strong_release(struct weak_reference_source *source)
{
    struct weak_reference *weak = impl_from_IWeakReference(source->weak_reference);
    ULONG ref = InterlockedDecrement(&weak->strong_ref);

    if (!ref) IWeakReference_Release(source->weak_reference);
    return ref;
}

static HRESULT create_hstring(const WCHAR *value, HSTRING *out)
{
    if (!out) return E_POINTER;
    return WindowsCreateString(value, wcslen(value), out);
}

static HRESULT WINAPI formatter_QueryInterface(IDateTimeFormatter *iface, REFIID iid, void **out)
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IDateTimeFormatter))
        *out = &impl->IDateTimeFormatter_iface;
    else if (IsEqualGUID(iid, &IID_IDateTimeFormatter2))
        *out = &impl->IDateTimeFormatter2_iface;
    else if (IsEqualGUID(iid, &IID_IWeakReferenceSource))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
        return E_NOINTERFACE;

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI formatter_AddRef(IDateTimeFormatter *iface)
{
    return weak_reference_strong_add_ref(&impl_from_IDateTimeFormatter(iface)->weak_reference_source);
}

static ULONG WINAPI formatter_Release(IDateTimeFormatter *iface)
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface);
    ULONG ref = weak_reference_strong_release(&impl->weak_reference_source);

    if (!ref)
    {
        IVectorView_HSTRING_Release(impl->patterns);
        IVectorView_HSTRING_Release(impl->languages);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI formatter_GetIids(IDateTimeFormatter *iface, ULONG *count, IID **iids)
{
    TRACE("iface %p, count %p, iids %p.\n", iface, count, iids);
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc(3 * sizeof(**iids)))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IDateTimeFormatter;
    (*iids)[1] = IID_IWeakReferenceSource;
    (*iids)[2] = IID_IDateTimeFormatter2;
    *count = 3;
    return S_OK;
}

static HRESULT WINAPI formatter_GetRuntimeClassName(IDateTimeFormatter *iface, HSTRING *class_name)
{
    TRACE("iface %p, class_name %p.\n", iface, class_name);
    return create_hstring(RuntimeClass_Windows_Globalization_DateTimeFormatting_DateTimeFormatter,
            class_name);
}

static HRESULT WINAPI formatter_GetTrustLevel(IDateTimeFormatter *iface, TrustLevel *trust_level)
{
    TRACE("iface %p, trust_level %p.\n", iface, trust_level);
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI formatter_get_Languages(IDateTimeFormatter *iface, IVectorView_HSTRING **value)
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface);

    if (!value) return E_POINTER;
    *value = impl->languages;
    IVectorView_HSTRING_AddRef(*value);
    return S_OK;
}

static HRESULT WINAPI formatter_get_GeographicRegion(IDateTimeFormatter *iface, HSTRING *value)
{
    return create_hstring(impl_from_IDateTimeFormatter(iface)->region, value);
}

static HRESULT WINAPI formatter_get_Calendar(IDateTimeFormatter *iface, HSTRING *value)
{
    return create_hstring(L"GregorianCalendar", value);
}

static HRESULT WINAPI formatter_get_Clock(IDateTimeFormatter *iface, HSTRING *value)
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface);
    WCHAR clock[2];

    if (!GetLocaleInfoEx(impl->locale, LOCALE_ITIME, clock, ARRAY_SIZE(clock))) return E_FAIL;
    return create_hstring(clock[0] == '0' ? L"12HourClock" : L"24HourClock", value);
}

static HRESULT WINAPI formatter_get_NumeralSystem(IDateTimeFormatter *iface, HSTRING *value)
{
    return create_hstring(L"Latn", value);
}

static HRESULT WINAPI formatter_put_NumeralSystem(IDateTimeFormatter *iface, HSTRING value)
{
    const WCHAR *buffer = WindowsGetStringRawBuffer(value, NULL);
    UINT32 length = WindowsGetStringLen(value);

    TRACE("iface %p, value %s.\n", iface, debugstr_hstring(value));
    if (length == 4 && CompareStringOrdinal(buffer, length, L"Latn", 4, TRUE) == CSTR_EQUAL)
        return S_OK;
    return E_INVALIDARG;
}

static HRESULT WINAPI formatter_get_Patterns(IDateTimeFormatter *iface, IVectorView_HSTRING **value)
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface);

    if (!value) return E_POINTER;
    *value = impl->patterns;
    IVectorView_HSTRING_AddRef(*value);
    return S_OK;
}

static HRESULT WINAPI formatter_get_Template(IDateTimeFormatter *iface, HSTRING *value)
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface);
    return create_hstring(formatter_descriptors[impl->kind].template, value);
}

static HRESULT WINAPI formatter_Format(IDateTimeFormatter *iface, DateTime value, HSTRING *result)
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface);
    const struct formatter_descriptor *descriptor = &formatter_descriptors[impl->kind];
    FILETIME utc, local;
    SYSTEMTIME time;
    ULARGE_INTEGER ticks;
    WCHAR *buffer;
    int length;
    HRESULT hr;

    TRACE("iface %p, value %I64d, result %p.\n", iface, value.UniversalTime, result);
    if (!result) return E_POINTER;
    *result = NULL;
    if (value.UniversalTime < 0) return E_INVALIDARG;

    ticks.QuadPart = value.UniversalTime;
    utc.dwLowDateTime = ticks.LowPart;
    utc.dwHighDateTime = ticks.HighPart;
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &time))
        return E_INVALIDARG;

    if (descriptor->date)
        length = GetDateFormatEx(impl->locale, descriptor->flags, &time, NULL, NULL, 0, NULL);
    else
        length = GetTimeFormatEx(impl->locale, descriptor->flags, &time, NULL, NULL, 0);
    if (!length) return HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_INVALID_DATA);
    if (!(buffer = malloc(length * sizeof(*buffer)))) return E_OUTOFMEMORY;

    if (descriptor->date)
        length = GetDateFormatEx(impl->locale, descriptor->flags, &time, NULL, buffer, length, NULL);
    else
        length = GetTimeFormatEx(impl->locale, descriptor->flags, &time, NULL, buffer, length);
    if (!length)
        hr = HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_INVALID_DATA);
    else
        hr = WindowsCreateString(buffer, length - 1, result);
    free(buffer);
    return hr;
}

#define FORMATTER_ENUM_GETTER(name, type, field) \
    static HRESULT WINAPI formatter_get_##name(IDateTimeFormatter *iface, type *value) \
    { \
        struct date_time_formatter *impl = impl_from_IDateTimeFormatter(iface); \
        if (!value) return E_POINTER; \
        *value = formatter_descriptors[impl->kind].field; \
        return S_OK; \
    }

FORMATTER_ENUM_GETTER(IncludeYear, YearFormat, year)
FORMATTER_ENUM_GETTER(IncludeMonth, MonthFormat, month)
FORMATTER_ENUM_GETTER(IncludeDayOfWeek, DayOfWeekFormat, day_of_week)
FORMATTER_ENUM_GETTER(IncludeDay, DayFormat, day)
FORMATTER_ENUM_GETTER(IncludeHour, HourFormat, hour)
FORMATTER_ENUM_GETTER(IncludeMinute, MinuteFormat, minute)
FORMATTER_ENUM_GETTER(IncludeSecond, SecondFormat, second)

static HRESULT WINAPI formatter_get_ResolvedLanguage(IDateTimeFormatter *iface, HSTRING *value)
{
    return create_hstring(impl_from_IDateTimeFormatter(iface)->locale, value);
}

static HRESULT WINAPI formatter_get_ResolvedGeographicRegion(IDateTimeFormatter *iface, HSTRING *value)
{
    return create_hstring(impl_from_IDateTimeFormatter(iface)->region, value);
}

static const struct IDateTimeFormatterVtbl formatter_vtbl =
{
    formatter_QueryInterface,
    formatter_AddRef,
    formatter_Release,
    formatter_GetIids,
    formatter_GetRuntimeClassName,
    formatter_GetTrustLevel,
    formatter_get_Languages,
    formatter_get_GeographicRegion,
    formatter_get_Calendar,
    formatter_get_Clock,
    formatter_get_NumeralSystem,
    formatter_put_NumeralSystem,
    formatter_get_Patterns,
    formatter_get_Template,
    formatter_Format,
    formatter_get_IncludeYear,
    formatter_get_IncludeMonth,
    formatter_get_IncludeDayOfWeek,
    formatter_get_IncludeDay,
    formatter_get_IncludeHour,
    formatter_get_IncludeMinute,
    formatter_get_IncludeSecond,
    formatter_get_ResolvedLanguage,
    formatter_get_ResolvedGeographicRegion,
};

static HRESULT WINAPI formatter2_QueryInterface(IDateTimeFormatter2 *iface, REFIID iid, void **out)
{
    return IDateTimeFormatter_QueryInterface(&impl_from_IDateTimeFormatter2(iface)->IDateTimeFormatter_iface,
            iid, out);
}

static ULONG WINAPI formatter2_AddRef(IDateTimeFormatter2 *iface)
{
    return IDateTimeFormatter_AddRef(&impl_from_IDateTimeFormatter2(iface)->IDateTimeFormatter_iface);
}

static ULONG WINAPI formatter2_Release(IDateTimeFormatter2 *iface)
{
    return IDateTimeFormatter_Release(&impl_from_IDateTimeFormatter2(iface)->IDateTimeFormatter_iface);
}

static HRESULT WINAPI formatter2_GetIids(IDateTimeFormatter2 *iface, ULONG *count, IID **iids)
{
    return IDateTimeFormatter_GetIids(&impl_from_IDateTimeFormatter2(iface)->IDateTimeFormatter_iface,
            count, iids);
}

static HRESULT WINAPI formatter2_GetRuntimeClassName(IDateTimeFormatter2 *iface, HSTRING *class_name)
{
    return IDateTimeFormatter_GetRuntimeClassName(
            &impl_from_IDateTimeFormatter2(iface)->IDateTimeFormatter_iface, class_name);
}

static HRESULT WINAPI formatter2_GetTrustLevel(IDateTimeFormatter2 *iface, TrustLevel *trust_level)
{
    return IDateTimeFormatter_GetTrustLevel(&impl_from_IDateTimeFormatter2(iface)->IDateTimeFormatter_iface,
            trust_level);
}

static HRESULT WINAPI formatter2_FormatUsingTimeZone(IDateTimeFormatter2 *iface, DateTime value,
        HSTRING time_zone_id, HSTRING *result)
{
    FIXME("iface %p, value %I64d, time_zone_id %s, result %p stub!\n", iface,
            value.UniversalTime, debugstr_hstring(time_zone_id), result);
    if (!result) return E_POINTER;
    *result = NULL;
    return E_NOTIMPL;
}

static const struct IDateTimeFormatter2Vtbl formatter2_vtbl =
{
    formatter2_QueryInterface,
    formatter2_AddRef,
    formatter2_Release,
    formatter2_GetIids,
    formatter2_GetRuntimeClassName,
    formatter2_GetTrustLevel,
    formatter2_FormatUsingTimeZone,
};

static HRESULT formatter_create(enum formatter_kind kind, IDateTimeFormatter **out)
{
    struct date_time_formatter *impl;
    HSTRING language = NULL, pattern = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IDateTimeFormatter_iface.lpVtbl = &formatter_vtbl;
    impl->IDateTimeFormatter2_iface.lpVtbl = &formatter2_vtbl;
    impl->kind = kind;

    if (!GetUserDefaultLocaleName(impl->locale, ARRAY_SIZE(impl->locale)))
    {
        hr = E_FAIL;
        goto failed;
    }
    if (!GetLocaleInfoEx(impl->locale, LOCALE_SISO3166CTRYNAME, impl->region, ARRAY_SIZE(impl->region)))
        wcscpy(impl->region, L"ZZ");
    if (FAILED(hr = WindowsCreateString(impl->locale, wcslen(impl->locale), &language))) goto failed;
    if (FAILED(hr = hstring_vector_create(&language, 1, &impl->languages))) goto failed;
    language = NULL;
    if (FAILED(hr = WindowsCreateString(formatter_descriptors[kind].pattern,
            wcslen(formatter_descriptors[kind].pattern), &pattern))) goto failed;
    if (FAILED(hr = hstring_vector_create(&pattern, 1, &impl->patterns))) goto failed;
    pattern = NULL;
    if (FAILED(hr = weak_reference_source_init(&impl->weak_reference_source,
            (IUnknown *)&impl->IDateTimeFormatter_iface))) goto failed;

    *out = &impl->IDateTimeFormatter_iface;
    return S_OK;

failed:
    WindowsDeleteString(pattern);
    WindowsDeleteString(language);
    if (impl->patterns) IVectorView_HSTRING_Release(impl->patterns);
    if (impl->languages) IVectorView_HSTRING_Release(impl->languages);
    free(impl);
    return hr;
}

static HRESULT WINAPI factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    struct date_time_formatter_factory *impl = factory_from_IActivationFactory(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_IDateTimeFormatterFactory))
        *out = &impl->IDateTimeFormatterFactory_iface;
    else if (IsEqualGUID(iid, &IID_IDateTimeFormatterStatics))
        *out = &impl->IDateTimeFormatterStatics_iface;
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
    if (!(*iids = CoTaskMemAlloc(3 * sizeof(**iids)))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IDateTimeFormatterFactory;
    (*iids)[2] = IID_IDateTimeFormatterStatics;
    *count = 3;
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
    TRACE("iface %p, instance %p.\n", iface, instance);
    if (!instance) return E_POINTER;
    *instance = NULL;
    return E_NOTIMPL;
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

#define FACTORY_DELEGATE(type, prefix) \
    static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID iid, void **out) \
    { \
        return IActivationFactory_QueryInterface(&factory_from_##type(iface)->IActivationFactory_iface, \
                iid, out); \
    } \
    static ULONG WINAPI prefix##_AddRef(type *iface) \
    { \
        return IActivationFactory_AddRef(&factory_from_##type(iface)->IActivationFactory_iface); \
    } \
    static ULONG WINAPI prefix##_Release(type *iface) \
    { \
        return IActivationFactory_Release(&factory_from_##type(iface)->IActivationFactory_iface); \
    } \
    static HRESULT WINAPI prefix##_GetIids(type *iface, ULONG *count, IID **iids) \
    { \
        return IActivationFactory_GetIids(&factory_from_##type(iface)->IActivationFactory_iface, \
                count, iids); \
    } \
    static HRESULT WINAPI prefix##_GetRuntimeClassName(type *iface, HSTRING *class_name) \
    { \
        return IActivationFactory_GetRuntimeClassName( \
                &factory_from_##type(iface)->IActivationFactory_iface, class_name); \
    } \
    static HRESULT WINAPI prefix##_GetTrustLevel(type *iface, TrustLevel *trust_level) \
    { \
        return IActivationFactory_GetTrustLevel(&factory_from_##type(iface)->IActivationFactory_iface, \
                trust_level); \
    }

FACTORY_DELEGATE(IDateTimeFormatterFactory, formatter_factory)
FACTORY_DELEGATE(IDateTimeFormatterStatics, formatter_statics)

static HRESULT formatter_factory_not_implemented(IDateTimeFormatter **result)
{
    if (!result) return E_POINTER;
    *result = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI formatter_factory_CreateDateTimeFormatter(IDateTimeFormatterFactory *iface,
        HSTRING format_template, IDateTimeFormatter **result)
{
    FIXME("iface %p, format_template %s, result %p stub!\n", iface,
            debugstr_hstring(format_template), result);
    return formatter_factory_not_implemented(result);
}

static HRESULT WINAPI formatter_factory_CreateDateTimeFormatterLanguages(IDateTimeFormatterFactory *iface,
        HSTRING format_template, IIterable_HSTRING *languages, IDateTimeFormatter **result)
{
    FIXME("iface %p, format_template %s, languages %p, result %p stub!\n", iface,
            debugstr_hstring(format_template), languages, result);
    return formatter_factory_not_implemented(result);
}

static HRESULT WINAPI formatter_factory_CreateDateTimeFormatterContext(IDateTimeFormatterFactory *iface,
        HSTRING format_template, IIterable_HSTRING *languages, HSTRING geographic_region,
        HSTRING calendar, HSTRING clock, IDateTimeFormatter **result)
{
    FIXME("iface %p, format_template %s, languages %p, geographic_region %s, calendar %s, "
            "clock %s, result %p stub!\n", iface, debugstr_hstring(format_template), languages,
            debugstr_hstring(geographic_region), debugstr_hstring(calendar), debugstr_hstring(clock), result);
    return formatter_factory_not_implemented(result);
}

static HRESULT WINAPI formatter_factory_CreateDateTimeFormatterDate(IDateTimeFormatterFactory *iface,
        YearFormat year, MonthFormat month, DayFormat day, DayOfWeekFormat day_of_week,
        IDateTimeFormatter **result)
{
    FIXME("iface %p, year %u, month %u, day %u, day_of_week %u, result %p stub!\n", iface,
            year, month, day, day_of_week, result);
    return formatter_factory_not_implemented(result);
}

static HRESULT WINAPI formatter_factory_CreateDateTimeFormatterTime(IDateTimeFormatterFactory *iface,
        HourFormat hour, MinuteFormat minute, SecondFormat second, IDateTimeFormatter **result)
{
    FIXME("iface %p, hour %u, minute %u, second %u, result %p stub!\n", iface,
            hour, minute, second, result);
    return formatter_factory_not_implemented(result);
}

static HRESULT WINAPI formatter_factory_CreateDateTimeFormatterDateTimeLanguages(
        IDateTimeFormatterFactory *iface, YearFormat year, MonthFormat month, DayFormat day,
        DayOfWeekFormat day_of_week, HourFormat hour, MinuteFormat minute, SecondFormat second,
        IIterable_HSTRING *languages, IDateTimeFormatter **result)
{
    FIXME("iface %p, formats %u/%u/%u/%u/%u/%u/%u, languages %p, result %p stub!\n",
            iface, year, month, day, day_of_week, hour, minute, second, languages, result);
    return formatter_factory_not_implemented(result);
}

static HRESULT WINAPI formatter_factory_CreateDateTimeFormatterDateTimeContext(
        IDateTimeFormatterFactory *iface, YearFormat year, MonthFormat month, DayFormat day,
        DayOfWeekFormat day_of_week, HourFormat hour, MinuteFormat minute, SecondFormat second,
        IIterable_HSTRING *languages, HSTRING geographic_region, HSTRING calendar, HSTRING clock,
        IDateTimeFormatter **result)
{
    FIXME("iface %p, formats %u/%u/%u/%u/%u/%u/%u, languages %p, region %s, calendar %s, "
            "clock %s, result %p stub!\n", iface, year, month, day, day_of_week, hour, minute,
            second, languages, debugstr_hstring(geographic_region), debugstr_hstring(calendar),
            debugstr_hstring(clock), result);
    return formatter_factory_not_implemented(result);
}

static const struct IDateTimeFormatterFactoryVtbl formatter_factory_vtbl =
{
    formatter_factory_QueryInterface,
    formatter_factory_AddRef,
    formatter_factory_Release,
    formatter_factory_GetIids,
    formatter_factory_GetRuntimeClassName,
    formatter_factory_GetTrustLevel,
    formatter_factory_CreateDateTimeFormatter,
    formatter_factory_CreateDateTimeFormatterLanguages,
    formatter_factory_CreateDateTimeFormatterContext,
    formatter_factory_CreateDateTimeFormatterDate,
    formatter_factory_CreateDateTimeFormatterTime,
    formatter_factory_CreateDateTimeFormatterDateTimeLanguages,
    formatter_factory_CreateDateTimeFormatterDateTimeContext,
};

#define FORMATTER_STATIC_GETTER(name, kind) \
    static HRESULT WINAPI formatter_statics_get_##name(IDateTimeFormatterStatics *iface, \
            IDateTimeFormatter **value) \
    { \
        TRACE("iface %p, value %p.\n", iface, value); \
        return formatter_create(kind, value); \
    }

FORMATTER_STATIC_GETTER(LongDate, FORMATTER_LONG_DATE)
FORMATTER_STATIC_GETTER(LongTime, FORMATTER_LONG_TIME)
FORMATTER_STATIC_GETTER(ShortDate, FORMATTER_SHORT_DATE)
FORMATTER_STATIC_GETTER(ShortTime, FORMATTER_SHORT_TIME)

static const struct IDateTimeFormatterStaticsVtbl formatter_statics_vtbl =
{
    formatter_statics_QueryInterface,
    formatter_statics_AddRef,
    formatter_statics_Release,
    formatter_statics_GetIids,
    formatter_statics_GetRuntimeClassName,
    formatter_statics_GetTrustLevel,
    formatter_statics_get_LongDate,
    formatter_statics_get_LongTime,
    formatter_statics_get_ShortDate,
    formatter_statics_get_ShortTime,
};

static struct date_time_formatter_factory factory =
{
    {&factory_vtbl},
    {&formatter_factory_vtbl},
    {&formatter_statics_vtbl},
    1,
};

IActivationFactory *date_time_formatter_factory = &factory.IActivationFactory_iface;
