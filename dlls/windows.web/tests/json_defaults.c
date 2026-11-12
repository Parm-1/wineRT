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
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Data_Json
#include "windows.data.json.h"
#include "wine/test.h"

static HSTRING string( const WCHAR *text )
{
    HSTRING result = NULL;
    HRESULT hr = WindowsCreateString( text, wcslen(text), &result );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    return SUCCEEDED(hr) ? result : NULL;
}

static IJsonValue *parse( IJsonValueStatics *statics, const WCHAR *text )
{
    IJsonValue *value = NULL;
    HSTRING input = string( text );
    HRESULT hr = IJsonValueStatics_Parse( statics, input, &value );
    ok( hr == S_OK, "Parse returned %#lx for %s.\n", hr, wine_dbgstr_w(text) );
    if (SUCCEEDED(hr)) ok( !!value, "Parse returned a NULL value for %s.\n", wine_dbgstr_w(text) );
    WindowsDeleteString( input );
    return SUCCEEDED(hr) ? value : NULL;
}

static IJsonObject *parse_object( IJsonValueStatics *statics, const WCHAR *text )
{
    IJsonObject *object = NULL;
    IJsonValue *value = parse( statics, text );
    HRESULT hr;
    if (!value) return NULL;
    hr = IJsonValue_GetObject( value, &object );
    ok( hr == S_OK, "GetObject returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) ok( !!object, "GetObject returned a NULL object.\n" );
    IJsonValue_Release( value );
    return SUCCEEDED(hr) ? object : NULL;
}

static void test_defaults( IJsonValueStatics *statics )
{
    static const struct { const WCHAR *name; JsonValueType type; } keys[] =
    {
        { L"missing", -1 }, { L"obj", JsonValueType_Object }, { L"str", JsonValueType_String },
        { L"arr", JsonValueType_Array }, { L"num", JsonValueType_Number },
        { L"flag", JsonValueType_Boolean }, { L"nil", JsonValueType_Null },
    };
    IJsonObjectWithDefaultValues *defaults = NULL;
    IJsonObject *object, *obj;
    IJsonArray *array;
    IJsonValue *value;
    IUnknown *a = NULL, *b = NULL;
    HSTRING name, text, fallback = string( L"fallback" );
    JsonValueType type;
    DOUBLE number;
    boolean flag;
    HRESULT hr, hr_a, hr_b, expected;
    unsigned int i;

    object = parse_object( statics, L"{\"obj\":{},\"str\":\"ok\",\"arr\":[],\"num\":2,\"flag\":true,\"nil\":null}" );
    if (!object) goto done;
    hr = IJsonObject_QueryInterface( object, &IID_IJsonObjectWithDefaultValues, (void **)&defaults );
    ok( hr == S_OK, "defaults QI returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) ok( !!defaults, "defaults QI returned a NULL interface.\n" );
    if (FAILED(hr) || !defaults) { IJsonObject_Release( object ); goto done; }
    hr_a = IJsonObject_QueryInterface( object, &IID_IUnknown, (void **)&a );
    ok( hr_a == S_OK, "IUnknown QI returned %#lx.\n", hr_a );
    if (SUCCEEDED(hr_a)) ok( !!a, "IUnknown QI returned a NULL interface.\n" );
    hr_b = IJsonObjectWithDefaultValues_QueryInterface( defaults, &IID_IUnknown, (void **)&b );
    ok( hr_b == S_OK, "defaults IUnknown QI returned %#lx.\n", hr_b );
    if (SUCCEEDED(hr_b)) ok( !!b, "defaults IUnknown QI returned a NULL interface.\n" );
    if (SUCCEEDED(hr_a) && a && SUCCEEDED(hr_b) && b) ok( a == b, "noncanonical IUnknown identity.\n" );
    if (SUCCEEDED(hr_a) && a) IUnknown_Release( a );
    if (SUCCEEDED(hr_b) && b) IUnknown_Release( b );
    obj = NULL;
    hr = IJsonObjectWithDefaultValues_QueryInterface( defaults, &IID_IJsonObject, (void **)&obj );
    ok( hr == S_OK && obj == object, "object identity hr %#lx, %p != %p.\n", hr, obj, object );
    if (SUCCEEDED(hr) && obj) IJsonObject_Release( obj );
    IJsonObject_Release( object ); /* defaults is now the only external owner. */

    for (i = 0; i < ARRAY_SIZE(keys); ++i)
    {
        winetest_push_context( "%s", wine_dbgstr_w(keys[i].name) );
        name = string( keys[i].name );
        value = NULL;
        hr = IJsonObjectWithDefaultValues_GetNamedValueOrDefault( defaults, name, NULL, &value );
        ok( hr == S_OK && !!value == !!i, "value hr %#lx, value %p.\n", hr, value );
        if (SUCCEEDED(hr) && value)
        {
            type = -1;
            hr = IJsonValue_get_ValueType( value, &type );
            ok( hr == S_OK && type == keys[i].type, "type hr %#lx, type %d.\n", hr, type );
            IJsonValue_Release( value );
        }
        obj = NULL;
        expected = !i || keys[i].type == JsonValueType_Object ? S_OK : E_ILLEGAL_METHOD_CALL;
        hr = IJsonObjectWithDefaultValues_GetNamedObjectOrDefault( defaults, name, NULL, &obj );
        ok( hr == expected, "object hr %#lx, expected %#lx.\n", hr, expected );
        if (SUCCEEDED(hr)) { ok( !!obj == !!i, "object %p.\n", obj ); if (obj) IJsonObject_Release( obj ); }
        array = NULL;
        expected = !i || keys[i].type == JsonValueType_Array ? S_OK : E_ILLEGAL_METHOD_CALL;
        hr = IJsonObjectWithDefaultValues_GetNamedArrayOrDefault( defaults, name, NULL, &array );
        ok( hr == expected, "array hr %#lx, expected %#lx.\n", hr, expected );
        if (SUCCEEDED(hr)) { ok( !!array == !!i, "array %p.\n", array ); if (array) IJsonArray_Release( array ); }
        text = NULL;
        expected = !i || keys[i].type == JsonValueType_String ? S_OK : E_ILLEGAL_METHOD_CALL;
        hr = IJsonObjectWithDefaultValues_GetNamedStringOrDefault( defaults, name, fallback, &text );
        ok( hr == expected, "string hr %#lx, expected %#lx.\n", hr, expected );
        if (SUCCEEDED(hr))
        {
            ok( !wcscmp(WindowsGetStringRawBuffer(text, NULL), i ? L"ok" : L"fallback"), "string %s.\n", wine_dbgstr_hstring(text) );
            WindowsDeleteString( text );
        }
        number = -1;
        expected = !i || keys[i].type == JsonValueType_Number ? S_OK : E_ILLEGAL_METHOD_CALL;
        hr = IJsonObjectWithDefaultValues_GetNamedNumberOrDefault( defaults, name, 7.5, &number );
        ok( hr == expected, "number hr %#lx, expected %#lx.\n", hr, expected );
        if (SUCCEEDED(hr)) ok( number == (i ? 2 : 7.5), "number %g.\n", number );
        flag = FALSE;
        expected = !i || keys[i].type == JsonValueType_Boolean ? S_OK : E_ILLEGAL_METHOD_CALL;
        hr = IJsonObjectWithDefaultValues_GetNamedBooleanOrDefault( defaults, name, FALSE, &flag );
        ok( hr == expected, "boolean hr %#lx, expected %#lx.\n", hr, expected );
        if (SUCCEEDED(hr)) ok( flag == !!i, "flag %u.\n", flag );
        WindowsDeleteString( name );
        winetest_pop_context();
    }
    IJsonObjectWithDefaultValues_Release( defaults );
done:
    WindowsDeleteString( fallback );
}

static void test_ownership( IJsonValueStatics *statics )
{
    IJsonObjectWithDefaultValues *defaults = NULL;
    IJsonObject *object = parse_object( statics, L"{\"str\":\"retained\"}" ), *fallback_object, *obj = NULL;
    IJsonValue *fallback_value, *value = NULL, *array_value;
    IJsonArray *fallback_array, *array = NULL;
    WCHAR buffer[] = L"fallback";
    HSTRING_HEADER header;
    HSTRING name = string( L"missing" ), text = NULL, reference, key;
    DOUBLE number = 0;
    boolean flag = FALSE;
    HRESULT hr;

    if (!object) goto done;
    hr = IJsonObject_QueryInterface( object, &IID_IJsonObjectWithDefaultValues, (void **)&defaults );
    ok( hr == S_OK, "defaults QI returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) ok( !!defaults, "defaults QI returned a NULL interface.\n" );
    IJsonObject_Release( object );
    if (FAILED(hr) || !defaults) goto done;

    fallback_value = parse( statics, L"13" );
    if (fallback_value)
    {
        hr = IJsonObjectWithDefaultValues_GetNamedValueOrDefault( defaults, name, fallback_value, &value );
        ok( hr == S_OK && value == fallback_value, "value fallback hr %#lx, identity %p != %p.\n", hr, value, fallback_value );
        IJsonValue_Release( fallback_value );
        if (SUCCEEDED(hr) && value)
        {
            hr = IJsonValue_GetNumber( value, &number );
            ok( hr == S_OK && number == 13, "value after original release hr %#lx, number %g.\n", hr, number );
            IJsonValue_Release( value );
        }
    }
    fallback_object = parse_object( statics, L"{\"flag\":true}" );
    if (fallback_object)
    {
        hr = IJsonObjectWithDefaultValues_GetNamedObjectOrDefault( defaults, name, fallback_object, &obj );
        ok( hr == S_OK && obj == fallback_object, "object fallback hr %#lx.\n", hr );
        IJsonObject_Release( fallback_object );
        if (SUCCEEDED(hr) && obj)
        {
            key = string( L"flag" );
            hr = IJsonObject_GetNamedBoolean( obj, key, &flag );
            ok( hr == S_OK && flag, "object after original release hr %#lx, flag %u.\n", hr, flag );
            WindowsDeleteString( key ); IJsonObject_Release( obj );
        }
    }
    array_value = parse( statics, L"[13]" );
    if (array_value)
    {
        fallback_array = NULL;
        hr = IJsonValue_GetArray( array_value, &fallback_array );
        ok( hr == S_OK, "GetArray hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) ok( !!fallback_array, "GetArray returned a NULL array.\n" );
        IJsonValue_Release( array_value );
        if (SUCCEEDED(hr) && fallback_array)
        {
            hr = IJsonObjectWithDefaultValues_GetNamedArrayOrDefault( defaults, name, fallback_array, &array );
            ok( hr == S_OK && array == fallback_array, "array fallback hr %#lx.\n", hr );
            IJsonArray_Release( fallback_array );
            if (SUCCEEDED(hr) && array)
            {
                hr = IJsonArray_GetNumberAt( array, 0, &number );
                ok( hr == S_OK && number == 13, "array after original release hr %#lx, number %g.\n", hr, number );
                IJsonArray_Release( array );
            }
        }
    }
    hr = WindowsCreateStringReference( buffer, wcslen(buffer), &header, &reference );
    ok( hr == S_OK, "reference hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IJsonObjectWithDefaultValues_GetNamedStringOrDefault( defaults, name, reference, &text );
        ok( hr == S_OK, "reference fallback hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            buffer[0] = 'X';
            ok( !wcscmp(WindowsGetStringRawBuffer(text, NULL), L"fallback"), "fallback did not copy reference: %s.\n", wine_dbgstr_hstring(text) );
            WindowsDeleteString( text );
        }
    }
    text = NULL;
    hr = IJsonObjectWithDefaultValues_GetNamedStringOrDefault( defaults, name, NULL, &text );
    ok( hr == S_OK && !WindowsGetStringLen(text), "empty fallback hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) WindowsDeleteString( text );
    key = string( L"str" );
    text = NULL;
    hr = IJsonObjectWithDefaultValues_GetNamedStringOrDefault( defaults, key, NULL, &text );
    ok( hr == S_OK, "present string hr %#lx.\n", hr );
    WindowsDeleteString( key );
    IJsonObjectWithDefaultValues_Release( defaults );
    if (SUCCEEDED(hr))
    {
        ok( !wcscmp(WindowsGetStringRawBuffer(text, NULL), L"retained"), "present string did not survive owner release.\n" );
        WindowsDeleteString( text );
    }
done:
    WindowsDeleteString( name );
}

START_TEST(json_defaults)
{
    IJsonValueStatics *statics = NULL;
    HSTRING name;
    HRESULT hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize returned %#lx.\n", hr );
    name = string( L"Windows.Data.Json.JsonValue" );
    hr = RoGetActivationFactory( name, &IID_IJsonValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK, "statics activation returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) ok( !!statics, "statics activation returned a NULL interface.\n" );
    if (SUCCEEDED(hr) && statics)
    {
        test_defaults( statics );
        test_ownership( statics );
        IJsonValueStatics_Release( statics );
    }
    RoUninitialize();
}
