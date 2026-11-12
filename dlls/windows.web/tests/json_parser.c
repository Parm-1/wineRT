/*
 * Copyright (C) 2026 Wine contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#define COBJMACROS
#include <stdarg.h>
#include <float.h>
#include <math.h>
#include <locale.h>
#include <string.h>
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_Data_Json
#include "windows.data.json.h"
#include "wine/test.h"

static HRESULT parse( IJsonValueStatics *statics, const WCHAR *text, IJsonValue **value )
{
    HSTRING input = NULL;
    HRESULT hr;
    hr = WindowsCreateString( text, wcslen(text), &input );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    hr = IJsonValueStatics_Parse( statics, input, value );
    WindowsDeleteString( input );
    return hr;
}

static void check_empty_array( IJsonArray *array )
{
    DOUBLE number = 123;
    HRESULT hr;
    /* Success and Array type alone would miss an inserted numeric zero. */
    hr = IJsonArray_GetNumberAt( array, 0, &number );
    ok( hr == E_BOUNDS, "Index zero returned %#lx, number %g.\n", hr, number );
}

static void test_containers( IJsonValueStatics *statics )
{
    static const WCHAR *empty_arrays[] = {L"[]", L"[ ]", L"[\t\n\r ]", L" \r[ \t] \n"};
    static const WCHAR *empty_objects[] = {L"{}", L"{ }", L"{\t\n\r }", L" \r{ \t} \n"};
    IJsonValue *value, *child;
    IJsonArray *array, *nested;
    IJsonObject *object;
    HSTRING name;
    DOUBLE number = 0;
    HRESULT hr;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(empty_arrays); ++i)
    {
        winetest_push_context( "empty array %u", i );
        value = NULL;
        hr = parse( statics, empty_arrays[i], &value );
        ok( hr == S_OK, "Parse returned %#lx.\n", hr );
        if (SUCCEEDED(hr) && value)
        {
            array = NULL;
            hr = IJsonValue_GetArray( value, &array );
            ok( hr == S_OK, "GetArray returned %#lx.\n", hr );
            if (SUCCEEDED(hr) && array) { check_empty_array( array ); IJsonArray_Release( array ); }
            IJsonValue_Release( value );
        }
        winetest_pop_context();
    }
    hr = WindowsCreateString( L"missing", 7, &name );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    for (i = 0; i < ARRAY_SIZE(empty_objects); ++i)
    {
        winetest_push_context( "empty object %u", i );
        value = NULL;
        hr = parse( statics, empty_objects[i], &value );
        ok( hr == S_OK, "Parse returned %#lx.\n", hr );
        if (SUCCEEDED(hr) && value)
        {
            object = NULL;
            hr = IJsonValue_GetObject( value, &object );
            ok( hr == S_OK, "GetObject returned %#lx.\n", hr );
            if (SUCCEEDED(hr) && object)
            {
                child = NULL;
                hr = IJsonObject_GetNamedValue( object, name, &child );
                ok( hr == WEB_E_JSON_VALUE_NOT_FOUND, "Missing key returned %#lx.\n", hr );
                if (SUCCEEDED(hr) && child) IJsonValue_Release( child );
                IJsonObject_Release( object );
            }
            IJsonValue_Release( value );
        }
        winetest_pop_context();
    }
    WindowsDeleteString( name );

    value = NULL;
    hr = parse( statics, L"[ [ \t], { \r\n} ]", &value );
    ok( hr == S_OK, "Nested Parse returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && value)
    {
        array = NULL;
        hr = IJsonValue_GetArray( value, &array );
        ok( hr == S_OK, "GetArray returned %#lx.\n", hr );
        if (SUCCEEDED(hr) && array)
        {
            nested = NULL; object = NULL;
            hr = IJsonArray_GetArrayAt( array, 0, &nested );
            ok( hr == S_OK, "Nested array returned %#lx.\n", hr );
            if (SUCCEEDED(hr) && nested) { check_empty_array( nested ); IJsonArray_Release( nested ); }
            hr = IJsonArray_GetObjectAt( array, 1, &object );
            ok( hr == S_OK, "Nested object returned %#lx.\n", hr );
            if (SUCCEEDED(hr) && object) IJsonObject_Release( object );
            hr = IJsonArray_GetNumberAt( array, 2, &number );
            ok( hr == E_BOUNDS, "Index two returned %#lx.\n", hr );
            IJsonArray_Release( array );
        }
        IJsonValue_Release( value );
    }

    value = NULL;
    hr = parse( statics, L"{\"x\": [ \t]}", &value );
    ok( hr == S_OK, "Named nested Parse returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && value)
    {
        object = NULL;
        hr = IJsonValue_GetObject( value, &object );
        ok( hr == S_OK, "GetObject returned %#lx.\n", hr );
        if (SUCCEEDED(hr) && object)
        {
            hr = WindowsCreateString( L"x", 1, &name );
            ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
            array = NULL;
            hr = IJsonObject_GetNamedArray( object, name, &array );
            ok( hr == S_OK, "GetNamedArray returned %#lx.\n", hr );
            if (SUCCEEDED(hr) && array) { check_empty_array( array ); IJsonArray_Release( array ); }
            WindowsDeleteString( name );
            IJsonObject_Release( object );
        }
        IJsonValue_Release( value );
    }
}

static void test_numbers_and_errors( IJsonValueStatics *statics )
{
    static const struct { const WCHAR *text; DOUBLE number; } numbers[] =
    {
        {L"0", 0}, {L"-0", -0.0}, {L"-12", -12}, {L"1.25", 1.25}, {L"2e3", 2000},
        {L" -2.5E-2 \r\n", -0.025}, {L"1E+2", 100}, {L"0.1", 0.1},
        {L"1.7976931348623157e308", DBL_MAX}, {L"2.2250738585072014e-308", DBL_MIN},
        {L"4.9406564584124654e-324", 0x1p-1074}, {L"-4.9406564584124654e-324", -0x1p-1074},
        {L"9007199254740993", 9007199254740992.0},
    };
    static const WCHAR *invalid[] =
    {
        L"", L" \t\r\n", L"{\"x\":}", L"{\"x\": \t}", L"[true,,false]", L"[,1]",
        L"[1,]", L"{\"x\":1,}", L"[", L"{", L"x", L"-", L"[1 2]",
        L"null x", L"true x", L"12 x", L"\"owned\" x", L"[] x", L"{} x",
        L"{\"x\":[\"owned\",true,1]} x",
        L"+1", L"01", L"-01", L".5", L"-.5", L"1.", L"1.e2", L"1e", L"1e+", L"1e-",
        L"1d2", L"1D2", L"inf", L"-Infinity", L"nan", L"NaN", L"0x1", L"0x1p2",
        L"\v1", L"\f1", L"1\v", L"1\f", L"\x00a0" L"1", L"1\x00a0", L"1\x2003",
        L"[01]", L"[1.e2]", L"[1e+]", L"{\"x\":+1}", L"[1:2]",
    };
    IJsonValue *value;
    JsonValueType type = JsonValueType_Null;
    DOUBLE number = 0;
    HRESULT hr;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(numbers); ++i)
    {
        winetest_push_context( "number %u", i );
        value = NULL;
        hr = parse( statics, numbers[i].text, &value );
        ok( hr == S_OK, "Parse returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) ok( !!value, "Parse returned NULL.\n" );
        if (SUCCEEDED(hr) && value)
        {
            hr = IJsonValue_get_ValueType( value, &type );
            ok( hr == S_OK && type == JsonValueType_Number, "Type returned %#lx, %u.\n", hr, type );
            hr = IJsonValue_GetNumber( value, &number );
            ok( hr == S_OK && number == numbers[i].number, "GetNumber returned %#lx, %g.\n", hr, number );
            if (!strcmp(winetest_platform, "wine") && !numbers[i].number)
                ok( !!signbit(number) == !!signbit(numbers[i].number), "Zero sign was lost.\n" );
            IJsonValue_Release( value );
        }
        winetest_pop_context();
    }
    for (i = 0; i < ARRAY_SIZE(invalid); ++i)
    {
        winetest_push_context( "invalid %u", i );
        value = NULL;
        hr = parse( statics, invalid[i], &value );
        ok( hr == WEB_E_INVALID_JSON_STRING, "Parse returned %#lx.\n", hr );
        /* Only a successful Parse establishes ownership. Failure output
         * behavior has no bound native JsonValue evidence; do not touch it. */
        if (SUCCEEDED(hr) && value) IJsonValue_Release( value );
        winetest_pop_context();
    }
}


/* Error categories and untouched failure outputs below are provisional Wine
 * policy. They do not claim measured native Windows behavior. */
static void test_number_boundaries( IJsonValueStatics *statics )
{
    static const WCHAR *range[] =
    {
        L"1.7976931348623158e+3080", L"2.2250738585072014e-3080",
        L"1e309", L"-1e309", L"1e-9999",
    };
    static const struct { const WCHAR *text; UINT32 length; } raw[] =
    {
        {L"\0", 1}, {L"\0" L"1", 2}, {L"1\0", 2}, {L"1\0" L"2", 3},
        {L"1 \0", 3}, {L"1e\0" L"2", 4}, {L"[\0]", 3}, {L"[1\0]", 4},
        {L"[1,\0" L"2]", 6}, {L"{\"x\":1\0}", 8}, {L"[]\0", 3},
        {L"null\0", 5}, {L"\"a\0b\"", 5}, {L"\"\\u00\0" L"0\"", 8},
    };
    static const double expected[] = {0, 100, -0.25, 0x1p-1074};
    IJsonValue *value;
    IJsonArray *array;
    HSTRING input;
    DOUBLE number;
    HRESULT hr;
    unsigned int i;

    /* Explicit source length excludes the following nonnumeric code unit. */
    hr = WindowsCreateString( L"12x", 2, &input );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        value = NULL;
        hr = IJsonValueStatics_Parse( statics, input, &value );
        ok( hr == S_OK && value, "Bounded Parse returned %#lx, %p.\n", hr, value );
        if (SUCCEEDED(hr) && value)
        {
            number = 0;
            hr = IJsonValue_GetNumber( value, &number );
            ok( hr == S_OK && number == 12, "GetNumber returned %#lx, %g.\n", hr, number );
            IJsonValue_Release( value );
        }
        WindowsDeleteString( input );
    }
    value = NULL;
    hr = parse( statics, L"[0,1e+2,-0.25,4.9406564584124654e-324]", &value );
    ok( hr == S_OK && value, "Array Parse returned %#lx, %p.\n", hr, value );
    if (SUCCEEDED(hr) && value)
    {
        array = NULL;
        hr = IJsonValue_GetArray( value, &array );
        ok( hr == S_OK && array, "GetArray returned %#lx, %p.\n", hr, array );
        if (SUCCEEDED(hr) && array)
        {
            for (i = 0; i < ARRAY_SIZE(expected); ++i)
            {
                number = -1;
                hr = IJsonArray_GetNumberAt( array, i, &number );
                ok( hr == S_OK && number == expected[i], "Index %u returned %#lx, %.17g.\n", i, hr, number );
            }
            hr = IJsonArray_GetNumberAt( array, ARRAY_SIZE(expected), &number );
            ok( hr == E_BOUNDS, "Unexpected array element, hr %#lx.\n", hr );
            IJsonArray_Release( array );
        }
        IJsonValue_Release( value );
    }
    for (i = 0; i < ARRAY_SIZE(raw); ++i)
    {
        winetest_push_context( "raw NUL %u", i );
        hr = WindowsCreateString( raw[i].text, raw[i].length, &input );
        ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            value = NULL;
            hr = IJsonValueStatics_Parse( statics, input, &value );
            ok( hr == WEB_E_INVALID_JSON_STRING, "Parse returned %#lx.\n", hr );
            if (SUCCEEDED(hr) && value) IJsonValue_Release( value );
            WindowsDeleteString( input );
        }
        winetest_pop_context();
    }
    if (strcmp(winetest_platform, "wine")) return;
    for (i = 0; i < ARRAY_SIZE(range); ++i)
    {
        winetest_push_context( "range %u", i );
        value = (IJsonValue *)0xdeadbeef;
        hr = parse( statics, range[i], &value );
        ok( hr == WEB_E_INVALID_JSON_NUMBER, "Parse returned %#lx.\n", hr );
        if (FAILED(hr)) ok( value == (IJsonValue *)0xdeadbeef, "Failure changed output %p.\n", value );
        else if (value && value != (IJsonValue *)0xdeadbeef) IJsonValue_Release( value );
        winetest_pop_context();
    }
    value = (IJsonValue *)0xdeadbeef;
    hr = IJsonValueStatics_Parse( statics, NULL, &value );
    ok( hr == WEB_E_INVALID_JSON_STRING && value == (IJsonValue *)0xdeadbeef,
            "NULL input returned %#lx, %p.\n", hr, value );
    if (SUCCEEDED(hr) && value && value != (IJsonValue *)0xdeadbeef) IJsonValue_Release( value );
    hr = parse( statics, L"1", NULL );
    ok( hr == E_POINTER, "NULL output returned %#lx.\n", hr );
}

static void test_number_locale( IJsonValueStatics *statics )
{
    int (__cdecl *configure)(int);
    char *(__cdecl *numeric_locale)(int, const char *);
    double (__cdecl *ambient_wcstod)(const WCHAR *, WCHAR **);
    HMODULE module;
    IJsonValue *value;
    char *saved, *current;
    const WCHAR *text = L"1.5";
    WCHAR *end;
    double number;
    int previous;
    HRESULT hr;

    /* The Wine implementation uses UCRT. The test's own MSVCRT locale would
     * not exercise that dependency; alter only UCRT's current-thread locale. */
    if (strcmp(winetest_platform, "wine")) return;
    module = LoadLibraryW( L"ucrtbase.dll" );
    ok( !!module, "Could not load UCRT.\n" );
    if (!module) return;
    configure = (void *)GetProcAddress( module, "_configthreadlocale" );
    numeric_locale = (void *)GetProcAddress( module, "setlocale" );
    ambient_wcstod = (void *)GetProcAddress( module, "wcstod" );
    ok( configure && numeric_locale && ambient_wcstod, "Missing UCRT locale exports.\n" );
    if (!configure || !numeric_locale || !ambient_wcstod) { FreeLibrary( module ); return; }
    previous = configure( _ENABLE_PER_THREAD_LOCALE );
    ok( previous != -1, "Could not enable thread locale.\n" );
    if (previous == -1) { FreeLibrary( module ); return; }
    current = numeric_locale( LC_NUMERIC, NULL );
    saved = current ? malloc( strlen(current) + 1 ) : NULL;
    ok( !!saved, "Could not save numeric locale.\n" );
    if (!saved) { configure( previous ); FreeLibrary( module ); return; }
    strcpy( saved, current );
    if (!numeric_locale( LC_NUMERIC, "de-DE" )) win_skip( "Comma numeric locale is unavailable.\n" );
    else
    {
        number = ambient_wcstod( text, &end );
        ok( number == 1 && end == text + 1, "Ambient comma control returned %g, offset %Id.\n", number, end - text );
        value = NULL;
        hr = parse( statics, text, &value );
        ok( hr == S_OK && value, "C-locale Parse returned %#lx, %p.\n", hr, value );
        if (SUCCEEDED(hr) && value)
        {
            number = 0;
            hr = IJsonValue_GetNumber( value, &number );
            ok( hr == S_OK && number == 1.5, "GetNumber returned %#lx, %g.\n", hr, number );
            IJsonValue_Release( value );
        }
        number = ambient_wcstod( text, &end );
        ok( number == 1 && end == text + 1, "Parse changed ambient locale: %g, offset %Id.\n", number, end - text );
        value = NULL;
        hr = parse( statics, L"1,5", &value );
        ok( hr == WEB_E_INVALID_JSON_STRING, "Comma Parse returned %#lx.\n", hr );
        if (SUCCEEDED(hr) && value) IJsonValue_Release( value );
    }
    current = numeric_locale( LC_NUMERIC, saved );
    ok( !!current, "Could not restore numeric locale.\n" );
    free( saved );
    configure( previous );
    FreeLibrary( module );
}

static void test_string_escapes( IJsonValueStatics *statics )
{
    static const struct { const WCHAR *text, *decoded; UINT32 length; } valid[] =
    {
        {L"\"\\\"\"", L"\"", 1},
        {L"\"\\\\\"", L"\\", 1},
        {L"\"\\/\"", L"/", 1},
        {L"\"\\b\"", L"\b", 1},
        {L"\"\\f\"", L"\f", 1},
        {L"\"\\n\"", L"\n", 1},
        {L"\"\\r\"", L"\r", 1},
        {L"\"\\t\"", L"\t", 1},
        {L"\"\\u005c\"", L"\\", 1},
        {L"\"\\u0000A\\u00e9\\u4E2d\\uD834\\uDD1E\"", L"\0A\x00e9\x4e2d\xd834\xdd1e", 6},
        {L"\"raw \x00e9\x4e2d\"", L"raw \x00e9\x4e2d", 6},
    };
    static const WCHAR *invalid[] =
    {
        L"\"\\q\"", L"\"\\x41\"", L"\"\\'\"", L"\"\\U0041\"",
        L"{\"\\q\":1}", L"{\"\\x41\":1}", L"{\"\\'\":1}", L"{\"\\U0041\":1}",
        L"\"trailing\\", L"{\"trailing\\",
        L"\"trailing\\\"", L"{\"trailing\\\":1}",
        L"\"\\u\"", L"\"\\u123\"", L"\"\\u12g4\"",
        L"{\"\\u\":1}", L"{\"\\u123\":1}", L"{\"\\u12g4\":1}",
        L"[\"owned\",\"\\q\"]", L"{\"owned\":\"value\",\"\\q\":1}",
    };
    WCHAR object_text[128];
    const WCHAR *buffer;
    IJsonValue *value;
    IJsonObject *object;
    HSTRING string, name;
    UINT32 length;
    DOUBLE number;
    HRESULT hr;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(valid); ++i)
    {
        winetest_push_context( "valid escape %u", i );
        value = NULL;
        hr = parse( statics, valid[i].text, &value );
        ok( hr == S_OK, "Parse returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) ok( !!value, "Parse returned NULL.\n" );
        if (SUCCEEDED(hr) && value)
        {
            string = NULL;
            hr = IJsonValue_GetString( value, &string );
            ok( hr == S_OK, "GetString returned %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                buffer = WindowsGetStringRawBuffer( string, &length );
                ok( length == valid[i].length && !memcmp( buffer, valid[i].decoded, length * sizeof(WCHAR) ),
                    "Decoded string %s has length %u, expected %u.\n",
                    wine_dbgstr_wn(buffer, length), length, valid[i].length );
                WindowsDeleteString( string );
            }
            IJsonValue_Release( value );
        }

        /* Reuse the same JSON string as a key and look it up by decoded
         * UTF-16 units, including any embedded NUL. */
        wcscpy( object_text, L"{" );
        wcscat( object_text, valid[i].text );
        wcscat( object_text, L":42}" );
        value = NULL;
        hr = parse( statics, object_text, &value );
        ok( hr == S_OK, "Key Parse returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) ok( !!value, "Key Parse returned NULL.\n" );
        if (SUCCEEDED(hr) && value)
        {
            object = NULL;
            hr = IJsonValue_GetObject( value, &object );
            ok( hr == S_OK, "GetObject returned %#lx.\n", hr );
            if (SUCCEEDED(hr)) ok( !!object, "GetObject returned NULL.\n" );
            if (SUCCEEDED(hr) && object)
            {
                name = NULL;
                hr = WindowsCreateString( valid[i].decoded, valid[i].length, &name );
                ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
                if (SUCCEEDED(hr))
                {
                    number = -1;
                    hr = IJsonObject_GetNamedNumber( object, name, &number );
                    ok( hr == S_OK && number == 42, "GetNamedNumber returned %#lx, %g.\n", hr, number );
                    WindowsDeleteString( name );
                }
                IJsonObject_Release( object );
            }
            IJsonValue_Release( value );
        }
        winetest_pop_context();
    }
    for (i = 0; i < ARRAY_SIZE(invalid); ++i)
    {
        winetest_push_context( "invalid escape %u", i );
        value = NULL;
        hr = parse( statics, invalid[i], &value );
        ok( hr == WEB_E_INVALID_JSON_STRING, "Parse returned %#lx.\n", hr );
        /* Failure does not establish output ownership. Native failure-output
         * behavior is unmeasured, so do not inspect or release that output. */
        if (SUCCEEDED(hr) && value) IJsonValue_Release( value );
        winetest_pop_context();
    }
}

START_TEST(json_parser)
{
    IJsonValueStatics *statics = NULL;
    HSTRING name;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = WindowsCreateString( L"Windows.Data.Json.JsonValue", 27, &name );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = RoGetActivationFactory( name, &IID_IJsonValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "Activation returned %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
        win_skip( "Windows.Data.Json.JsonValue runtimeclass not registered.\n" );
    if (SUCCEEDED(hr) && statics)
    {
        test_string_escapes( statics );
        test_containers( statics );
        test_numbers_and_errors( statics );
        test_number_boundaries( statics );
        test_number_locale( statics );
        IJsonValueStatics_Release( statics );
    }
    RoUninitialize();
}
