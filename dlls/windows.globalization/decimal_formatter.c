/* WinRT Windows.Globalization.NumberFormatting.DecimalFormatter implementation
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include "private.h"
#include "winnls.h"
#include <math.h>
#include <stdio.h>
#include <locale.h>

struct decimal_formatter
{
    INumberFormatter INumberFormatter_iface;
    INumberFormatter2 INumberFormatter2_iface;
    INumberFormatterOptions INumberFormatterOptions_iface;
    LONG ref;
    INumeralSystemTranslator *translator;
    HSTRING region;
    WCHAR decimal[16], separator[16], negative[16];
    unsigned int group, repeat;
    SRWLOCK lock;
    INT32 integer_digits;
    INT32 fraction_digits;
    boolean grouped;
    boolean decimal_point_always;
};

struct decimal_formatter_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct decimal_formatter *impl_from_INumberFormatter(INumberFormatter *iface)
{
    return CONTAINING_RECORD(iface, struct decimal_formatter, INumberFormatter_iface);
}

static inline struct decimal_formatter_factory *factory_from_IActivationFactory(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct decimal_formatter_factory, IActivationFactory_iface);
}

static HRESULT WINAPI formatter_QueryInterface(INumberFormatter *iface, REFIID iid, void **out)
{
    struct decimal_formatter *impl = impl_from_INumberFormatter(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_INumberFormatter))
        *out = &impl->INumberFormatter_iface;
    else if (IsEqualGUID(iid, &IID_INumberFormatter2))
        *out = &impl->INumberFormatter2_iface;
    else if (IsEqualGUID(iid, &IID_INumberFormatterOptions))
        *out = &impl->INumberFormatterOptions_iface;
    else
        return E_NOINTERFACE;

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI formatter_AddRef(INumberFormatter *iface)
{
    return InterlockedIncrement(&impl_from_INumberFormatter(iface)->ref);
}

static ULONG WINAPI formatter_Release(INumberFormatter *iface)
{
    struct decimal_formatter *impl = impl_from_INumberFormatter(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        INumeralSystemTranslator_Release(impl->translator);
        WindowsDeleteString(impl->region);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI formatter_GetIids(INumberFormatter *iface, ULONG *count, IID **iids)
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = CoTaskMemAlloc(3 * sizeof(**iids));
    if (!*iids) return E_OUTOFMEMORY;
    (*iids)[0] = IID_INumberFormatter;
    (*iids)[1] = IID_INumberFormatter2;
    (*iids)[2] = IID_INumberFormatterOptions;
    *count = 3;
    return S_OK;
}

static HRESULT WINAPI formatter_GetRuntimeClassName(INumberFormatter *iface, HSTRING *name)
{
    const WCHAR *class_name = RuntimeClass_Windows_Globalization_NumberFormatting_DecimalFormatter;
    if (!name) return E_POINTER;
    return WindowsCreateString(class_name, wcslen(class_name), name);
}

static HRESULT WINAPI formatter_GetTrustLevel(INumberFormatter *iface, TrustLevel *level)
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

/* The significand contains only digits. The decimal point can be outside
 * the significand, in which case we have to supply the missing zeros. */
static HRESULT format_digits(struct decimal_formatter *impl, BOOL negative, const char *digits,
        int point, HSTRING *result)
{
    unsigned int group, separators = 0, integer, fraction, i;
    int count = strlen(digits), pos;
    const WCHAR *sign = negative ? impl->negative : L"";
    size_t sign_len = wcslen(sign), decimal_len, separator_len = wcslen(impl->separator);
    HSTRING_HEADER header;
    HSTRING str;
    UINT64 length;
    WCHAR *buffer, *ptr;
    HRESULT hr;

    while (count && digits[count - 1] == '0') --count;
    AcquireSRWLockShared(&impl->lock);
    integer = max(impl->integer_digits, point);
    fraction = max(impl->fraction_digits, count - point);
    decimal_len = fraction || impl->decimal_point_always ? wcslen(impl->decimal) : 0;
    group = impl->grouped ? impl->group : 0;
    ReleaseSRWLockShared(&impl->lock);
    if (!integer && !fraction) integer = 1;

    /* SGrouping uses 3;0 for repeated groups of three and 3;2;0 for
     * groups of two after the first group of three. */
    if (group && integer > group)
        separators = 1 + (integer - group - 1) / impl->repeat;

    length = (UINT64)integer + fraction + sign_len + decimal_len + (UINT64)separators * separator_len;
    if (length >= INT_MAX / sizeof(WCHAR)) return E_OUTOFMEMORY;
    if (!(buffer = malloc((length + 1) * sizeof(WCHAR)))) return E_OUTOFMEMORY;

    memcpy(buffer, sign, sign_len * sizeof(WCHAR));
    ptr = buffer + sign_len + integer + separators * separator_len;
    for (i = 0; i < integer; ++i)
    {
        if (group && i == group)
        {
            ptr -= separator_len;
            memcpy(ptr, impl->separator, separator_len * sizeof(WCHAR));
            group += impl->repeat;
        }
        pos = point - (int)i - 1;
        *--ptr = pos >= 0 && pos < count ? digits[pos] : '0';
    }

    ptr = buffer + length - fraction;
    memcpy(ptr - decimal_len, impl->decimal, decimal_len * sizeof(WCHAR));
    for (i = 0; i < fraction; ++i)
    {
        pos = point + (int)i;
        *ptr++ = pos >= 0 && pos < count ? digits[pos] : '0';
    }
    *ptr = 0;

    if (SUCCEEDED(hr = WindowsCreateStringReference(buffer, length, &header, &str)))
        hr = INumeralSystemTranslator_TranslateNumerals(impl->translator, str, result);
    free(buffer);
    return hr;
}

static HRESULT format_integer(INumberFormatter *iface, BOOL negative, UINT64 value, HSTRING *result)
{
    char digits[21], *ptr = digits + ARRAY_SIZE(digits) - 1;

    if (!result) return E_POINTER;
    *result = NULL;
    *ptr = 0;
    while (value)
    {
        *--ptr = '0' + value % 10;
        value /= 10;
    }
    return format_digits(impl_from_INumberFormatter(iface), negative, ptr, strlen(ptr), result);
}

static HRESULT WINAPI formatter_FormatInt(INumberFormatter *iface, INT64 value, HSTRING *result)
{
    return format_integer(iface, value < 0, value < 0 ? -(UINT64)value : value, result);
}

static HRESULT WINAPI formatter_FormatUInt(INumberFormatter *iface, UINT64 value, HSTRING *result)
{
    return format_integer(iface, FALSE, value, result);
}

static HRESULT WINAPI formatter_FormatDouble(INumberFormatter *iface, DOUBLE value, HSTRING *result)
{
    struct decimal_formatter *impl = impl_from_INumberFormatter(iface);
    char text[32], *exp;
    _locale_t locale;
    int len, point;

    if (!result) return E_POINTER;
    *result = NULL;
    if (isnan(value)) return WindowsCreateString(L"NaN", 3, result);
    if (isinf(value)) return value < 0 ? WindowsCreateString(L"-\x221e", 2, result)
                                      : WindowsCreateString(L"\x221e", 1, result);
    if (!value) return format_integer(iface, FALSE, 0, result);

    /* Keep 15 significant digits when they round trip, otherwise use 17.
     * Expand the exponent only when placing the localized separator. */
    if (!(locale = _create_locale(LC_NUMERIC, "C"))) return E_OUTOFMEMORY;
    len = _snprintf_l(text, sizeof(text), "%.14e", locale, fabs(value));
    if (len > 0 && len < (int)sizeof(text) && _strtod_l(text, NULL, locale) != fabs(value))
        len = _snprintf_l(text, sizeof(text), "%.16e", locale, fabs(value));
    _free_locale(locale);
    if (len < 1 || len >= (int)sizeof(text) || !(exp = strchr(text, 'e'))) return E_FAIL;
    point = atoi(exp + 1) + 1;
    *exp = 0;
    /* Remove the decimal point from the scientific representation. */
    text[1] = text[0];
    return format_digits(impl, value < 0, text + 1, point, result);
}

static const struct INumberFormatterVtbl formatter_vtbl =
{
    formatter_QueryInterface,
    formatter_AddRef,
    formatter_Release,
    formatter_GetIids,
    formatter_GetRuntimeClassName,
    formatter_GetTrustLevel,
    formatter_FormatInt,
    formatter_FormatUInt,
    formatter_FormatDouble,
};

DEFINE_IINSPECTABLE(formatter2, INumberFormatter2, struct decimal_formatter, INumberFormatter_iface)

static HRESULT WINAPI formatter2_FormatInt(INumberFormatter2 *iface, INT64 value, HSTRING *result)
{
    struct decimal_formatter *impl = impl_from_INumberFormatter2(iface);
    return formatter_FormatInt(&impl->INumberFormatter_iface, value, result);
}

static HRESULT WINAPI formatter2_FormatUInt(INumberFormatter2 *iface, UINT64 value, HSTRING *result)
{
    struct decimal_formatter *impl = impl_from_INumberFormatter2(iface);
    return formatter_FormatUInt(&impl->INumberFormatter_iface, value, result);
}

static HRESULT WINAPI formatter2_FormatDouble(INumberFormatter2 *iface, DOUBLE value, HSTRING *result)
{
    struct decimal_formatter *impl = impl_from_INumberFormatter2(iface);
    return formatter_FormatDouble(&impl->INumberFormatter_iface, value, result);
}

static const struct INumberFormatter2Vtbl formatter2_vtbl =
{
    formatter2_QueryInterface,
    formatter2_AddRef,
    formatter2_Release,
    formatter2_GetIids,
    formatter2_GetRuntimeClassName,
    formatter2_GetTrustLevel,
    formatter2_FormatInt,
    formatter2_FormatUInt,
    formatter2_FormatDouble,
};

DEFINE_IINSPECTABLE(options, INumberFormatterOptions, struct decimal_formatter, INumberFormatter_iface)

static HRESULT WINAPI options_get_Languages(INumberFormatterOptions *iface, IVectorView_HSTRING **value)
{
    struct decimal_formatter *impl = impl_from_INumberFormatterOptions(iface);
    return INumeralSystemTranslator_get_Languages(impl->translator, value);
}

static HRESULT WINAPI options_get_GeographicRegion(INumberFormatterOptions *iface, HSTRING *value)
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString(impl_from_INumberFormatterOptions(iface)->region, value);
}

#define DEFINE_OPTION(name, type, member, invalid) \
static HRESULT WINAPI options_get_##name(INumberFormatterOptions *iface, type *value) \
{ \
    struct decimal_formatter *impl = impl_from_INumberFormatterOptions(iface); \
    if (!value) return E_POINTER; \
    AcquireSRWLockShared(&impl->lock); \
    *value = impl->member; \
    ReleaseSRWLockShared(&impl->lock); \
    return S_OK; \
} \
static HRESULT WINAPI options_put_##name(INumberFormatterOptions *iface, type value) \
{ \
    struct decimal_formatter *impl = impl_from_INumberFormatterOptions(iface); \
    if (invalid) return E_INVALIDARG; \
    AcquireSRWLockExclusive(&impl->lock); \
    impl->member = value; \
    ReleaseSRWLockExclusive(&impl->lock); \
    return S_OK; \
}

DEFINE_OPTION(IntegerDigits, INT32, integer_digits, value < 0)
DEFINE_OPTION(FractionDigits, INT32, fraction_digits, value < 0)
DEFINE_OPTION(IsGrouped, boolean, grouped, FALSE)
DEFINE_OPTION(IsDecimalPointAlwaysDisplayed, boolean, decimal_point_always, FALSE)
#undef DEFINE_OPTION

static HRESULT WINAPI options_get_NumeralSystem(INumberFormatterOptions *iface, HSTRING *value)
{
    struct decimal_formatter *impl = impl_from_INumberFormatterOptions(iface);
    return INumeralSystemTranslator_get_NumeralSystem(impl->translator, value);
}

static HRESULT WINAPI options_put_NumeralSystem(INumberFormatterOptions *iface, HSTRING value)
{
    struct decimal_formatter *impl = impl_from_INumberFormatterOptions(iface);
    return INumeralSystemTranslator_put_NumeralSystem(impl->translator, value);
}

static HRESULT WINAPI options_get_ResolvedLanguage(INumberFormatterOptions *iface, HSTRING *value)
{
    struct decimal_formatter *impl = impl_from_INumberFormatterOptions(iface);
    return INumeralSystemTranslator_get_ResolvedLanguage(impl->translator, value);
}

static HRESULT WINAPI options_get_ResolvedGeographicRegion(INumberFormatterOptions *iface, HSTRING *value)
{
    if (!value) return E_POINTER;
    /* The default decimal pattern is independent of the requested region. */
    return WindowsCreateString(L"ZZ", 2, value);
}

static const struct INumberFormatterOptionsVtbl options_vtbl =
{
    options_QueryInterface,
    options_AddRef,
    options_Release,
    options_GetIids,
    options_GetRuntimeClassName,
    options_GetTrustLevel,
    options_get_Languages,
    options_get_GeographicRegion,
    options_get_IntegerDigits,
    options_put_IntegerDigits,
    options_get_FractionDigits,
    options_put_FractionDigits,
    options_get_IsGrouped,
    options_put_IsGrouped,
    options_get_IsDecimalPointAlwaysDisplayed,
    options_put_IsDecimalPointAlwaysDisplayed,
    options_get_NumeralSystem,
    options_put_NumeralSystem,
    options_get_ResolvedLanguage,
    options_get_ResolvedGeographicRegion,
};

static HRESULT WINAPI factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
            IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = iface;
    else
        return E_NOINTERFACE;
    IActivationFactory_AddRef(iface);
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
    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = CoTaskMemAlloc(sizeof(**iids));
    if (!*iids) return E_OUTOFMEMORY;
    **iids = IID_IActivationFactory;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *name)
{
    if (!name) return E_POINTER;
    *name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *level)
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance(IActivationFactory *iface, IInspectable **instance)
{
    struct decimal_formatter *impl;
    WCHAR region[LOCALE_NAME_MAX_LENGTH], grouping[16];
    IInspectable *translator;
    HRESULT hr;

    if (!instance) return E_POINTER;
    *instance = NULL;
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->INumberFormatter_iface.lpVtbl = &formatter_vtbl;
    impl->INumberFormatter2_iface.lpVtbl = &formatter2_vtbl;
    impl->INumberFormatterOptions_iface.lpVtbl = &options_vtbl;
    impl->ref = 1;
    impl->integer_digits = 1;
    impl->fraction_digits = 2;
    InitializeSRWLock(&impl->lock);

    if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SISO3166CTRYNAME, region, ARRAY_SIZE(region)) ||
        !GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, impl->decimal, ARRAY_SIZE(impl->decimal)) ||
        !GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, impl->separator, ARRAY_SIZE(impl->separator)) ||
        !GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SNEGATIVESIGN, impl->negative, ARRAY_SIZE(impl->negative)) ||
        !GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SGROUPING, grouping, ARRAY_SIZE(grouping)))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto failed;
    }

    if (grouping[0] >= '1' && grouping[0] <= '9')
    {
        impl->group = grouping[0] - '0';
        impl->repeat = impl->group;
        if (grouping[1] == ';' && grouping[2] >= '1' && grouping[2] <= '9')
            impl->repeat = grouping[2] - '0';
    }
    if (FAILED(hr = WindowsCreateString(region, wcslen(region), &impl->region))) goto failed;
    if (FAILED(hr = IActivationFactory_ActivateInstance(numeral_system_translator_factory, &translator)))
        goto failed;
    hr = IInspectable_QueryInterface(translator, &IID_INumeralSystemTranslator, (void **)&impl->translator);
    IInspectable_Release(translator);
    if (FAILED(hr)) goto failed;
    *instance = (IInspectable *)&impl->INumberFormatter_iface;
    return S_OK;

failed:
    WindowsDeleteString(impl->region);
    free(impl);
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

static struct decimal_formatter_factory decimal_factory = {{&factory_vtbl}, 1};
IActivationFactory *decimal_formatter_factory = &decimal_factory.IActivationFactory_iface;
