/*
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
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

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "appmodel.h"
#include "winstring.h"

#include "wine/test.h"

HRESULT WINAPI GetFontFallbackLanguageList(const WCHAR *, size_t, WCHAR *, size_t *);
HRESULT WINAPI GetApplicationLanguages(const WCHAR *, WCHAR, HSTRING *);
DWORD WINAPI GetUserLanguages(WCHAR, HSTRING *);
HRESULT WINAPI LanguageListAsMuiForm(WCHAR, HSTRING, WCHAR, HSTRING *);

static void test_GetFontFallbackLanguageList(void)
{
    size_t required_size;
    WCHAR buffer[128];
    HRESULT hr;

    /* Parameter checks */
    required_size = 0xdeadbeef;
    hr = GetFontFallbackLanguageList(NULL, ARRAY_SIZE(buffer), buffer, &required_size);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(required_size != 0xdeadbeef, "Got unexpected size %Iu.\n", required_size);

    hr = GetFontFallbackLanguageList(L"en-US", 0, buffer, &required_size);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    required_size = 0;
    hr = GetFontFallbackLanguageList(L"en-US", 1, buffer, &required_size);
    ok(hr == E_NOT_SUFFICIENT_BUFFER, "Got unexpected hr %#lx.\n", hr);
    ok(required_size > 0, "Got unexpected size %Iu.\n", required_size);

    hr = GetFontFallbackLanguageList(L"en-US", ARRAY_SIZE(buffer), NULL, &required_size);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    if (0) /* Crashes on Windows */
    {
    hr = GetFontFallbackLanguageList(L"en-US", ARRAY_SIZE(buffer), buffer, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    }

    hr = GetFontFallbackLanguageList(L"deadbeef", ARRAY_SIZE(buffer), buffer, &required_size);
    todo_wine
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Normal call */
    required_size = 0;
    hr = GetFontFallbackLanguageList(L"en-US", ARRAY_SIZE(buffer), buffer, &required_size);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(!wcsncmp(buffer, L"en-US", wcslen(L"en-US")), "Got unexpected %s.\n", wine_dbgstr_w(buffer));
    ok(required_size >= (wcslen(L"en-US") + 1), "Got unexpected size %Iu.\n", required_size);
}

static void test_GetUserLanguages(void)
{
    HSTRING usrlangs = NULL;
    const WCHAR *langs;
    int count = 0;
    HRESULT hr;

    hr = GetUserLanguages(';', &usrlangs);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    todo_wine
    ok(!!usrlangs, "Unexpected pointer.\n");
    if (!usrlangs) return;

    langs = WindowsGetStringRawBuffer(usrlangs, NULL);

    for (WCHAR *p = wcstok(wcsdup(langs), L";"); p; p = wcstok(NULL, L";")) count++;
    todo_wine ok(count > 0, "Got count=%d.\n", count);
    WindowsDeleteString(usrlangs);
}

static void test_GetApplicationLanguages(void)
{
    HSTRING first = (HSTRING)(ULONG_PTR)0xdeadbeef, second = NULL;
    const WCHAR *first_value, *second_value;
    UINT32 first_length, second_length;
    HRESULT hr;

    hr = GetApplicationLanguages(NULL, ';', NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = GetApplicationLanguages(NULL, ';', &first);
    ok(hr == HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE), "Got unexpected hr %#lx.\n", hr);
    ok(!first, "Got unexpected string %p.\n", first);

    hr = GetApplicationLanguages(L"invalid-package-name", ';', &first);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(!!first, "Expected a language string.\n");
    if (FAILED(hr) || !first) return;

    first_value = WindowsGetStringRawBuffer(first, &first_length);
    ok(!!first_length, "Expected a nonempty language string.\n");
    ok(IsValidLocaleName(first_value), "Got invalid locale %s.\n", wine_dbgstr_w(first_value));

    hr = GetApplicationLanguages(L"invalid-package-name", ',', &second);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(!!second, "Expected a second language string.\n");
    if (SUCCEEDED(hr) && second)
    {
        second_value = WindowsGetStringRawBuffer(second, &second_length);
        ok(first_length == second_length && !wcsncmp(first_value, second_value, first_length),
           "Got language %s, expected %s.\n", wine_dbgstr_w(second_value), wine_dbgstr_w(first_value));
    }

    WindowsDeleteString(second);
    WindowsDeleteString(first);
}

static void test_LanguageListAsMuiForm(void)
{
    static const WCHAR embedded[] = {'e','n','-','U','S',0,'f','r','-','F','R'};
    HSTRING input = NULL, output = (HSTRING)(ULONG_PTR)0xdeadbeef;
    const WCHAR *value;
    UINT32 length, i, separators;
    HRESULT hr;

    hr = LanguageListAsMuiForm(';', NULL, ';', NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = LanguageListAsMuiForm(';', NULL, ';', &output);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);
    ok(!output, "Got unexpected string %p.\n", output);

    hr = WindowsCreateString(L"_;--", wcslen(L"_;--"), &input);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    output = (HSTRING)(ULONG_PTR)0xdeadbeef;
    hr = LanguageListAsMuiForm(';', input, ';', &output);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    ok(!output, "Got unexpected string %p.\n", output);
    WindowsDeleteString(input);

    hr = WindowsCreateString(L"en-US;en-US", wcslen(L"en-US;en-US"), &input);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = LanguageListAsMuiForm(';', input, ';', &output);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(!!output, "Expected a language string.\n");
    value = WindowsGetStringRawBuffer(output, &length);
    ok(!!length, "Expected a nonempty language string.\n");
    ok(!wcschr(value, ';'), "Got duplicate language list %s.\n", wine_dbgstr_w(value));
    ok(IsValidLocaleName(value), "Got invalid locale %s.\n", wine_dbgstr_w(value));
    WindowsDeleteString(output);
    WindowsDeleteString(input);

    hr = WindowsCreateString(L"_;en-US;;fr-FR;en-US", wcslen(L"_;en-US;;fr-FR;en-US"), &input);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = LanguageListAsMuiForm(';', input, ',', &output);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    value = WindowsGetStringRawBuffer(output, &length);
    separators = 0;
    for (i = 0; i < length; ++i) if (value[i] == ',') ++separators;
    ok(separators == 1, "Got %u separators in %s.\n", separators, wine_dbgstr_w(value));
    WindowsDeleteString(output);
    WindowsDeleteString(input);

    hr = WindowsCreateString(embedded, ARRAY_SIZE(embedded), &input);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = LanguageListAsMuiForm(0, input, ';', &output);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    value = WindowsGetStringRawBuffer(output, &length);
    separators = 0;
    for (i = 0; i < length; ++i) if (value[i] == ';') ++separators;
    ok(separators == 1, "Got %u separators in %s.\n", separators, wine_dbgstr_wn(value, length));
    WindowsDeleteString(output);
    WindowsDeleteString(input);

    hr = WindowsCreateString(L"en-US;fr-FR", wcslen(L"en-US;fr-FR"), &input);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = LanguageListAsMuiForm(';', input, 0, &output);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    value = WindowsGetStringRawBuffer(output, &length);
    separators = 0;
    for (i = 0; i < length; ++i) if (!value[i]) ++separators;
    ok(separators == 2, "Got %u null separators.\n", separators);
    ok(length && !value[length - 1], "Expected a null-terminated multi-string.\n");
    WindowsDeleteString(output);
    WindowsDeleteString(input);
}

START_TEST(bcp47langs)
{
    test_GetFontFallbackLanguageList();
    test_GetUserLanguages();
    test_GetApplicationLanguages();
    test_LanguageListAsMuiForm();
}
