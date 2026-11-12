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
#include "windows.foundation.h"
#define WIDL_using_Windows_Data_Json
#include "windows.data.json.h"
#include "wine/test.h"

struct test_value
{
    IJsonValue IJsonValue_iface;
    LONG ref;
    IJsonValue *backing;
    IJsonValue *replacement;
    IJsonObject *object;
    HSTRING name;
    JsonValueType type;
    unsigned int replace_phase, type_calls, conversion_calls, replacements;
    HRESULT type_result, conversion_result;
};

static struct test_value *impl_from_IJsonValue( IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct test_value, IJsonValue_iface );
}

static HRESULT WINAPI value_QueryInterface( IJsonValue *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IJsonValue ) || IsEqualGUID( iid, &IID_IAgileObject ))
    {
        *out = iface;
        IJsonValue_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI value_AddRef( IJsonValue *iface )
{
    struct test_value *value = impl_from_IJsonValue( iface );
    return InterlockedIncrement( &value->ref );
}

static ULONG WINAPI value_Release( IJsonValue *iface )
{
    struct test_value *value = impl_from_IJsonValue( iface );
    LONG ref = InterlockedDecrement( &value->ref );
    ok( ref >= 0, "Reference underflow %ld.\n", ref );
    /* Keep the stack storage and separately owned backing value available after
     * the final release, so a lifetime violation fails without an allocator race. */
    return ref;
}

static HRESULT WINAPI value_GetIids( IJsonValue *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI value_GetRuntimeClassName( IJsonValue *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI value_GetTrustLevel( IJsonValue *iface, TrustLevel *level )
{
    return E_NOTIMPL;
}

static void replace_value( struct test_value *value, unsigned int phase )
{
    HRESULT hr;
    ok( value->ref > 0, "Called phase %u after final release.\n", phase );
    if (value->replace_phase != phase) return;
    ++value->replacements;
    hr = IJsonObject_SetNamedValue( value->object, value->name, value->replacement );
    ok( hr == S_OK, "Replacement returned %#lx.\n", hr );
    ok( value->ref > 0, "Value lost its last reference during phase %u.\n", phase );
}

static HRESULT WINAPI value_get_ValueType( IJsonValue *iface, JsonValueType *type )
{
    struct test_value *value = impl_from_IJsonValue( iface );
    ++value->type_calls;
    replace_value( value, 1 );
    *type = value->type;
    return value->type_result;
}

static HRESULT WINAPI value_Stringify( IJsonValue *iface, HSTRING *text )
{
    return E_NOTIMPL;
}

#define DEFINE_GETTER(name, type) \
static HRESULT WINAPI value_Get##name( IJsonValue *iface, type *out ) \
{ \
    struct test_value *value = impl_from_IJsonValue( iface ); \
    ++value->conversion_calls; \
    replace_value( value, 2 ); \
    if (FAILED(value->conversion_result)) return value->conversion_result; \
    return IJsonValue_Get##name( value->backing, out ); \
}
DEFINE_GETTER(String, HSTRING)
DEFINE_GETTER(Number, DOUBLE)
DEFINE_GETTER(Boolean, boolean)
DEFINE_GETTER(Array, IJsonArray *)
DEFINE_GETTER(Object, IJsonObject *)
#undef DEFINE_GETTER

static const IJsonValueVtbl value_vtbl =
{
    value_QueryInterface, value_AddRef, value_Release,
    value_GetIids, value_GetRuntimeClassName, value_GetTrustLevel,
    value_get_ValueType, value_Stringify, value_GetString, value_GetNumber,
    value_GetBoolean, value_GetArray, value_GetObject,
};

static IJsonValue *parse( IJsonValueStatics *statics, const WCHAR *text )
{
    IJsonValue *value = NULL;
    HSTRING input;
    HRESULT hr;
    hr = WindowsCreateString( text, wcslen(text), &input );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = IJsonValueStatics_Parse( statics, input, &value );
    ok( hr == S_OK, "Parse returned %#lx.\n", hr );
    WindowsDeleteString( input );
    return value;
}

static void test_lifetime( IJsonValueStatics *statics )
{
    static const struct { JsonValueType type; const WCHAR *text; } cases[] =
    {
        {JsonValueType_Object, L"{}"}, {JsonValueType_Array, L"[]"},
        {JsonValueType_String, L"\"retained\""}, {JsonValueType_Number, L"13"},
        {JsonValueType_Boolean, L"true"},
    };
    IJsonValue *container, *backing, *replacement;
    IJsonObject *object, *result_object;
    IJsonArray *result_array;
    struct test_value value;
    HSTRING name, text;
    DOUBLE number;
    boolean flag;
    HRESULT hr, expected;
    unsigned int i, mode;

    /* Custom-value acceptance, callback order and reference counts below test
     * Wine's implementation only. Native lifetime behavior is unmeasured, so
     * never expose the stack fixture to a native implementation. */
    if (strcmp( winetest_platform, "wine" ))
    {
        skip( "Wine-specific JSON value ownership test.\n" );
        return;
    }

    hr = WindowsCreateString( L"value", 5, &name );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    replacement = parse( statics, L"null" );
    if (!replacement) goto done;
    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        backing = parse( statics, cases[i].text );
        if (!backing) continue;
        /* Replacement in either callback selects the dangerous interleaving
         * without a thread scheduler. Wrong type and failed conversion also
         * verify that the lookup reference is released on error paths.
         * Modes 4-7 fail the type query after writing matching/mismatching
         * enums, with and without replacement during that failed query. */
        for (mode = 0; mode < 8; ++mode)
        {
            winetest_push_context( "type %u, mode %u", cases[i].type, mode );
            container = parse( statics, L"{}" );
            if (!container) { winetest_pop_context(); continue; }
            object = NULL;
            hr = IJsonValue_GetObject( container, &object );
            ok( hr == S_OK, "GetObject returned %#lx.\n", hr );
            IJsonValue_Release( container );
            if (!object) { winetest_pop_context(); continue; }
            memset( &value, 0, sizeof(value) );
            value.IJsonValue_iface.lpVtbl = &value_vtbl;
            value.ref = 1;
            value.backing = backing;
            value.replacement = replacement;
            value.object = object;
            value.name = name;
            value.type = mode == 2 || mode == 5 || mode == 7 ? JsonValueType_Null : cases[i].type;
            value.replace_phase = mode < 2 ? mode + 1 : mode >= 6 ? 1 : 0;
            value.type_result = mode >= 4 ? E_ABORT : S_OK;
            value.conversion_result = mode == 3 ? E_FAIL : S_OK;
            hr = IJsonObject_SetNamedValue( object, name, &value.IJsonValue_iface );
            ok( hr == S_OK, "SetNamedValue returned %#lx.\n", hr );
            IJsonValue_Release( &value.IJsonValue_iface ); /* The map is the sole owner. */
            expected = mode >= 4 ? E_ABORT : mode == 2 ? E_ILLEGAL_METHOD_CALL : mode == 3 ? E_FAIL : S_OK;
            result_object = NULL; result_array = NULL; text = NULL;
            number = 0; flag = FALSE;
            switch (cases[i].type)
            {
            case JsonValueType_Object:
                hr = IJsonObject_GetNamedObject( object, name, &result_object );
                if (SUCCEEDED(hr)) ok( !!result_object, "Missing object result.\n" );
                if (result_object) IJsonObject_Release( result_object );
                break;
            case JsonValueType_Array:
                hr = IJsonObject_GetNamedArray( object, name, &result_array );
                if (SUCCEEDED(hr)) ok( !!result_array, "Missing array result.\n" );
                if (result_array) IJsonArray_Release( result_array );
                break;
            case JsonValueType_String:
                hr = IJsonObject_GetNamedString( object, name, &text );
                if (SUCCEEDED(hr)) ok( !wcscmp(WindowsGetStringRawBuffer(text, NULL), L"retained"), "Wrong string.\n" );
                WindowsDeleteString( text );
                break;
            case JsonValueType_Number:
                hr = IJsonObject_GetNamedNumber( object, name, &number );
                if (SUCCEEDED(hr)) ok( number == 13, "Wrong number %g.\n", number );
                break;
            case JsonValueType_Boolean:
                hr = IJsonObject_GetNamedBoolean( object, name, &flag );
                if (SUCCEEDED(hr)) ok( flag, "Wrong Boolean.\n" );
                break;
            default: hr = E_UNEXPECTED; break;
            }
            ok( hr == expected, "Getter returned %#lx, expected %#lx.\n", hr, expected );
            ok( value.type_calls == 1, "Type calls %u.\n", value.type_calls );
            ok( value.conversion_calls == (mode != 2 && mode < 4), "Conversion calls %u.\n", value.conversion_calls );
            ok( value.replacements == (mode < 2 || mode >= 6), "Replacements %u.\n", value.replacements );
            ok( value.ref == (mode >= 2 && mode < 6), "References after getter %ld.\n", value.ref );
            IJsonObject_Release( object );
            ok( !value.ref, "Leaked %ld references.\n", value.ref );
            winetest_pop_context();
        }
        IJsonValue_Release( backing );
    }
    IJsonValue_Release( replacement );
done:
    WindowsDeleteString( name );
}

START_TEST(json_lifetime)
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
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "Activation returned %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "Windows.Data.Json.JsonValue runtimeclass not registered, skipping tests.\n" );
        RoUninitialize();
        return;
    }
    if (statics)
    {
        test_lifetime( statics );
        IJsonValueStatics_Release( statics );
    }
    RoUninitialize();
}
