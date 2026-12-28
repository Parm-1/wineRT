/* Tests for Windows.Globalization.NumberFormatting.DecimalFormatter
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#include <math.h>
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "roapi.h"
#include "winstring.h"
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Globalization_NumberFormatting
#include "windows.globalization.h"
#include "wine/test.h"

static void check_string_(int line, HRESULT hr, HSTRING str, const WCHAR *expected)
{
    const WCHAR *value;

    ok_(__FILE__, line)(hr == S_OK, "Formatting returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    value = WindowsGetStringRawBuffer(str, NULL);
    ok_(__FILE__, line)(WindowsGetStringLen(str) == wcslen(expected) && !wcscmp(value, expected),
                       "Got %s, expected %s.\n", wine_dbgstr_w(value), wine_dbgstr_w(expected));
    WindowsDeleteString(str);
}

#define check_format(call, expected) do { hr = (call); check_string_(__LINE__, hr, str, expected); } while (0)

static void test_en_us(INumberFormatter *formatter, INumberFormatter2 *formatter2, INumberFormatterOptions *options)
{
    HSTRING str, system;
    HRESULT hr;

    check_format(INumberFormatter_FormatInt(formatter, -7, &str), L"-7.00");
    check_format(INumberFormatter2_FormatUInt(formatter2, 42, &str), L"42.00");
    check_format(INumberFormatter2_FormatDouble(formatter2, 12.5, &str), L"12.50");
    check_format(INumberFormatter2_FormatUInt(formatter2, ~(UINT64)0, &str), L"18446744073709551615.00");
    check_format(INumberFormatter2_FormatInt(formatter2, MINLONGLONG, &str), L"-9223372036854775808.00");
    check_format(INumberFormatter2_FormatDouble(formatter2, -0.0, &str), L"0.00");
    check_format(INumberFormatter2_FormatDouble(formatter2, 1e-12, &str), L"0.000000000001");
    check_format(INumberFormatter2_FormatDouble(formatter2, 1.0 / 3, &str), L"0.33333333333333331");
    check_format(INumberFormatter2_FormatDouble(formatter2, NAN, &str), L"NaN");
    check_format(INumberFormatter2_FormatDouble(formatter2, -INFINITY, &str), L"-\x221e");

    hr = INumberFormatterOptions_put_FractionDigits(options, 0);
    ok(hr == S_OK, "put_FractionDigits returned %#lx.\n", hr);
    check_format(INumberFormatter2_FormatInt(formatter2, -7, &str), L"-7");
    check_format(INumberFormatter2_FormatUInt(formatter2, 42, &str), L"42");
    check_format(INumberFormatter2_FormatDouble(formatter2, 12.5, &str), L"12.5");

    hr = INumberFormatterOptions_put_IntegerDigits(options, 0);
    ok(hr == S_OK, "put_IntegerDigits returned %#lx.\n", hr);
    check_format(INumberFormatter2_FormatDouble(formatter2, 0.25, &str), L".25");
    check_format(INumberFormatter2_FormatDouble(formatter2, 0.0, &str), L"0");

    hr = INumberFormatterOptions_put_IntegerDigits(options, 4);
    ok(hr == S_OK, "put_IntegerDigits returned %#lx.\n", hr);
    hr = INumberFormatterOptions_put_FractionDigits(options, 2);
    ok(hr == S_OK, "put_FractionDigits returned %#lx.\n", hr);
    check_format(INumberFormatter_FormatDouble(formatter, 12.375, &str), L"0012.375");
    hr = INumberFormatterOptions_put_IsGrouped(options, TRUE);
    ok(hr == S_OK, "put_IsGrouped returned %#lx.\n", hr);
    check_format(INumberFormatter2_FormatInt(formatter2, -7, &str), L"-0,007.00");
    check_format(INumberFormatter2_FormatDouble(formatter2, 1234567.25, &str), L"1,234,567.25");

    hr = INumberFormatterOptions_put_FractionDigits(options, 0);
    ok(hr == S_OK, "put_FractionDigits returned %#lx.\n", hr);
    hr = INumberFormatterOptions_put_IsDecimalPointAlwaysDisplayed(options, TRUE);
    ok(hr == S_OK, "put_IsDecimalPointAlwaysDisplayed returned %#lx.\n", hr);
    check_format(INumberFormatter_FormatUInt(formatter, 2, &str), L"0,002.");

    WindowsCreateString(L"FullWide", 8, &system);
    hr = INumberFormatterOptions_put_NumeralSystem(options, system);
    ok(hr == S_OK, "put_NumeralSystem returned %#lx.\n", hr);
    WindowsDeleteString(system);
    check_format(INumberFormatter2_FormatInt(formatter2, 42, &str), L"\xff10,\xff10\xff14\xff12.");
}

START_TEST(decimal)
{
    const WCHAR *class_name = RuntimeClass_Windows_Globalization_NumberFormatting_DecimalFormatter;
    INumberFormatterOptions *options = NULL;
    INumberFormatter2 *formatter2 = NULL;
    INumberFormatter *formatter = NULL;
    IInspectable *instance;
    HSTRING name, language;
    INT32 digits = -1;
    boolean value = TRUE;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    WindowsCreateString(class_name, wcslen(class_name), &name);
    hr = RoActivateInstance(name, &instance);
    WindowsDeleteString(name);
    ok(hr == S_OK, "RoActivateInstance returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    hr = IInspectable_QueryInterface(instance, &IID_INumberFormatter, (void **)&formatter);
    ok(hr == S_OK, "INumberFormatter returned %#lx.\n", hr);
    hr = IInspectable_QueryInterface(instance, &IID_INumberFormatter2, (void **)&formatter2);
    ok(hr == S_OK, "INumberFormatter2 returned %#lx.\n", hr);
    hr = IInspectable_QueryInterface(instance, &IID_INumberFormatterOptions, (void **)&options);
    ok(hr == S_OK, "INumberFormatterOptions returned %#lx.\n", hr);
    IInspectable_Release(instance);
    if (!formatter || !formatter2 || !options) goto done;

    hr = INumberFormatterOptions_put_IntegerDigits(options, -1);
    ok(hr == E_INVALIDARG, "Negative integer digits returned %#lx.\n", hr);
    hr = INumberFormatterOptions_put_FractionDigits(options, -1);
    ok(hr == E_INVALIDARG, "Negative fraction digits returned %#lx.\n", hr);
    hr = INumberFormatterOptions_get_IntegerDigits(options, &digits);
    ok(hr == S_OK && digits == 1, "IntegerDigits returned %#lx, %d.\n", hr, digits);
    hr = INumberFormatterOptions_get_FractionDigits(options, &digits);
    ok(hr == S_OK && digits == 2, "FractionDigits returned %#lx, %d.\n", hr, digits);
    hr = INumberFormatterOptions_get_IsGrouped(options, &value);
    ok(hr == S_OK && !value, "IsGrouped returned %#lx, %u.\n", hr, value);
    hr = INumberFormatterOptions_get_IsDecimalPointAlwaysDisplayed(options, &value);
    ok(hr == S_OK && !value, "IsDecimalPointAlwaysDisplayed returned %#lx, %u.\n", hr, value);

    hr = INumberFormatterOptions_get_ResolvedLanguage(options, &language);
    ok(hr == S_OK, "ResolvedLanguage returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        if (!wcsicmp(WindowsGetStringRawBuffer(language, NULL), L"en-US"))
            test_en_us(formatter, formatter2, options);
        else
            skip("Skipping en-US decimal output checks.\n");
        WindowsDeleteString(language);
    }

done:
    if (options) INumberFormatterOptions_Release(options);
    if (formatter2) INumberFormatter2_Release(formatter2);
    if (formatter) INumberFormatter_Release(formatter);
    RoUninitialize();
}
