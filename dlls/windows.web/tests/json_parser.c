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
        {L"0", 0}, {L"-12", -12}, {L"1.25", 1.25}, {L"2e3", 2000}, {L" -2.5E-2 \r\n", -0.025},
    };
    static const WCHAR *invalid[] =
    {
        L"", L" \t\r\n", L"{\"x\":}", L"{\"x\": \t}", L"[true,,false]", L"[,1]",
        L"[1,]", L"{\"x\":1,}", L"[", L"{", L"x", L"-", L"[1 2]",
        L"null x", L"true x", L"12 x", L"\"owned\" x", L"[] x", L"{} x",
        L"{\"x\":[\"owned\",true,1]} x",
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
        if (SUCCEEDED(hr) && value)
        {
            hr = IJsonValue_get_ValueType( value, &type );
            ok( hr == S_OK && type == JsonValueType_Number, "Type returned %#lx, %u.\n", hr, type );
            hr = IJsonValue_GetNumber( value, &number );
            ok( hr == S_OK && number == numbers[i].number, "GetNumber returned %#lx, %g.\n", hr, number );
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
        IJsonValueStatics_Release( statics );
    }
    RoUninitialize();
}
