/*
 * Tests for Windows.Globalization.NumberFormatting.NumeralSystemTranslator.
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
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "roapi.h"
#include "winstring.h"
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Globalization_NumberFormatting
#include "windows.globalization.h"
#include "initguid.h"
#include "weakreference.h"

#include "wine/test.h"

static void test_translation(INumeralSystemTranslator *translator)
{
    static const struct { const WCHAR *name; WCHAR zero; } systems[] =
    {
        {L"Arab", 0x0660}, {L"ArabExt", 0x06f0}, {L"Bali", 0x1b50},
        {L"Beng", 0x09e6}, {L"Cham", 0xaa50}, {L"Deva", 0x0966},
        {L"FullWide", 0xff10}, {L"Gujr", 0x0ae6}, {L"Guru", 0x0a66},
        {L"Java", 0xa9d0}, {L"Kali", 0xa900}, {L"Khmr", 0x17e0},
        {L"Knda", 0x0ce6}, {L"Lana", 0x1a80}, {L"LanaTham", 0x1a90},
        {L"Laoo", 0x0ed0}, {L"Latn", 0x0030}, {L"Lepc", 0x1c40},
        {L"Limb", 0x1946}, {L"Mlym", 0x0d66}, {L"Mong", 0x1810},
        {L"Mtei", 0xabf0}, {L"Mymr", 0x1040}, {L"MymrShan", 0x1090},
        {L"Nkoo", 0x07c0}, {L"Olck", 0x1c50}, {L"Orya", 0x0b66},
        {L"Saur", 0xa8d0}, {L"Sund", 0x1bb0}, {L"Talu", 0x19d0},
        {L"TamlDec", 0x0be6}, {L"Telu", 0x0c66}, {L"Thai", 0x0e50},
        {L"Tibt", 0x0f20}, {L"Vaii", 0xa620},
    };
    static const WCHAR arabic[] = {0x0661, 0x066c, 0x0662, 0x0663, 0x0664, ' ',
                                  0x0662, 0x066b, 0x0665, ' ', 0x0661, 0x0660, 0x066a, ' ',
                                  0x066a, 0x0661, 0x0660, ' ', 0x0661, 0x0609, ' ', 0x0609, 0x0661, 0};
    static const WCHAR sample[] = L"1,234 2.5 10% %10 1\x2030 \x2030" L"1";
    HSTRING value, result, current;
    HSTRING_HEADER header;
    WCHAR input[11];
    const WCHAR *buffer;
    UINT32 length;
    unsigned int i, j;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(systems); ++i)
    {
        winetest_push_context("%s", wine_dbgstr_w(systems[i].name));
        hr = WindowsCreateString(systems[i].name, wcslen(systems[i].name), &value);
        ok(hr == S_OK, "CreateString returned %#lx.\n", hr);
        hr = INumeralSystemTranslator_put_NumeralSystem(translator, value);
        ok(hr == S_OK, "put_NumeralSystem returned %#lx.\n", hr);
        WindowsDeleteString(value);
        current = NULL;
        hr = INumeralSystemTranslator_get_NumeralSystem(translator, &current);
        ok(hr == S_OK, "get_NumeralSystem returned %#lx.\n", hr);
        ok(!wcscmp(WindowsGetStringRawBuffer(current, NULL), systems[i].name), "Unexpected system.\n");
        WindowsDeleteString(current);

        wcscpy(input, L"0123456789");
        hr = WindowsCreateStringReference(input, 10, &header, &value);
        ok(hr == S_OK, "CreateStringReference returned %#lx.\n", hr);
        result = NULL;
        hr = INumeralSystemTranslator_TranslateNumerals(translator, value, &result);
        ok(hr == S_OK, "TranslateNumerals returned %#lx.\n", hr);
        WindowsDeleteString(value);
        /* The input reference is gone; the output must own its contents. */
        memset(input, 0, sizeof(input));
        buffer = WindowsGetStringRawBuffer(result, &length);
        ok(length == 10, "Unexpected length %u.\n", length);
        if (length == 10)
            for (j = 0; j < 10; ++j)
                ok(buffer[j] == systems[i].zero + j, "Digit %u is %#x.\n", j, buffer[j]);
        WindowsDeleteString(result);
        winetest_pop_context();
    }

    WindowsCreateString(L"Arab", 4, &value);
    hr = INumeralSystemTranslator_put_NumeralSystem(translator, value);
    ok(hr == S_OK, "put_NumeralSystem returned %#lx.\n", hr);
    WindowsDeleteString(value);
    WindowsCreateString(sample, ARRAY_SIZE(sample) - 1, &value);
    result = NULL;
    hr = INumeralSystemTranslator_TranslateNumerals(translator, value, &result);
    ok(hr == S_OK, "TranslateNumerals returned %#lx.\n", hr);
    buffer = WindowsGetStringRawBuffer(result, &length);
    ok(length == ARRAY_SIZE(arabic) - 1 && !memcmp(buffer, arabic, sizeof(arabic)),
       "Unexpected contextual Arabic translation %s.\n", wine_dbgstr_wn(buffer, length));
    WindowsDeleteString(result);
    WindowsDeleteString(value);

    WindowsCreateString(L"latn", 4, &value);
    hr = INumeralSystemTranslator_put_NumeralSystem(translator, value);
    ok(hr == S_OK, "Case-insensitive setter returned %#lx.\n", hr);
    WindowsDeleteString(value);
    WindowsCreateString(L"invalid", 7, &value);
    hr = INumeralSystemTranslator_put_NumeralSystem(translator, value);
    ok(hr == E_INVALIDARG, "Invalid setter returned %#lx.\n", hr);
    WindowsDeleteString(value);
    hr = INumeralSystemTranslator_put_NumeralSystem(translator, NULL);
    ok(hr == E_INVALIDARG, "Empty setter returned %#lx.\n", hr);
    current = NULL;
    hr = INumeralSystemTranslator_get_NumeralSystem(translator, &current);
    ok(hr == S_OK, "get_NumeralSystem returned %#lx.\n", hr);
    ok(!wcscmp(WindowsGetStringRawBuffer(current, NULL), L"Latn"), "Setter changed state on failure.\n");
    WindowsDeleteString(current);
    result = (void *)0xdeadbeef;
    hr = INumeralSystemTranslator_TranslateNumerals(translator, NULL, &result);
    ok(hr == S_OK && !result, "Empty translation returned %#lx, %p.\n", hr, result);
    if (SUCCEEDED(hr)) WindowsDeleteString(result);
}

START_TEST(numeral)
{
    IActivationFactory *factory = NULL;
    INumeralSystemTranslatorFactory *translator_factory = NULL;
    INumeralSystemTranslator *translator = NULL;
    IWeakReferenceSource *weak_source = NULL;
    IWeakReference *weak = NULL;
    IVectorView_HSTRING *languages = NULL;
    IInspectable *instance = NULL, *resolved = NULL;
    HSTRING name, value = NULL;
    UINT32 size = 0, retained_size = 0;
    TrustLevel trust = FullTrust;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize returned %#lx.\n", hr);
    WindowsCreateString(RuntimeClass_Windows_Globalization_NumberFormatting_NumeralSystemTranslator,
                        wcslen(RuntimeClass_Windows_Globalization_NumberFormatting_NumeralSystemTranslator), &name);
    hr = RoGetActivationFactory(name, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Activation factory returned %#lx.\n", hr);
    WindowsDeleteString(name);
    if (FAILED(hr)) goto done;
    hr = IActivationFactory_QueryInterface(factory, &IID_INumeralSystemTranslatorFactory, (void **)&translator_factory);
    ok(hr == S_OK, "Factory QI returned %#lx.\n", hr);
    if (translator_factory) INumeralSystemTranslatorFactory_Release(translator_factory);
    hr = IActivationFactory_ActivateInstance(factory, &instance);
    ok(hr == S_OK, "ActivateInstance returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IInspectable_QueryInterface(instance, &IID_INumeralSystemTranslator, (void **)&translator);
    ok(hr == S_OK, "Translator QI returned %#lx.\n", hr);
    IInspectable_Release(instance);
    if (FAILED(hr)) goto done;

    hr = INumeralSystemTranslator_GetRuntimeClassName(translator, &value);
    ok(hr == S_OK, "Class name returned %#lx.\n", hr);
    ok(!wcscmp(WindowsGetStringRawBuffer(value, NULL), RuntimeClass_Windows_Globalization_NumberFormatting_NumeralSystemTranslator),
       "Unexpected runtime class name.\n");
    WindowsDeleteString(value);
    hr = INumeralSystemTranslator_GetTrustLevel(translator, &trust);
    ok(hr == S_OK && trust == BaseTrust, "GetTrustLevel returned %#lx, %d.\n", hr, trust);
    hr = INumeralSystemTranslator_get_Languages(translator, &languages);
    ok(hr == S_OK, "get_Languages returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IVectorView_HSTRING_get_Size(languages, &size);
        ok(hr == S_OK && size, "Language size returned %#lx, %u.\n", hr, size);
    }
    test_translation(translator);

    hr = INumeralSystemTranslator_QueryInterface(translator, &IID_IWeakReferenceSource, (void **)&weak_source);
    ok(hr == S_OK, "Weak source QI returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IWeakReferenceSource_GetWeakReference(weak_source, &weak);
        ok(hr == S_OK, "GetWeakReference returned %#lx.\n", hr);
        IWeakReferenceSource_Release(weak_source);
    }
    if (weak)
    {
        hr = IWeakReference_Resolve(weak, &IID_INumeralSystemTranslator, &resolved);
        ok(hr == S_OK && resolved == (IInspectable *)translator, "Live Resolve returned %#lx, %p.\n", hr, resolved);
        if (resolved) IInspectable_Release(resolved);
    }
    INumeralSystemTranslator_Release(translator);
    if (weak)
    {
        resolved = (void *)0xdeadbeef;
        hr = IWeakReference_Resolve(weak, &IID_INumeralSystemTranslator, &resolved);
        ok(hr == S_OK && !resolved, "Expired Resolve returned %#lx, %p.\n", hr, resolved);
        IWeakReference_Release(weak);
    }
    if (languages)
    {
        hr = IVectorView_HSTRING_get_Size(languages, &retained_size);
        ok(hr == S_OK && retained_size == size, "Retained language view returned %#lx, %u.\n", hr, retained_size);
        IVectorView_HSTRING_Release(languages);
    }

done:
    if (factory) IActivationFactory_Release(factory);
    RoUninitialize();
}
