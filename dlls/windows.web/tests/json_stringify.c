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
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_Data_Json
#include "windows.data.json.h"
#include "wine/test.h"

static BOOL make_string( const WCHAR *text, UINT32 length, HSTRING *out )
{
    HRESULT hr = WindowsCreateString( text, length, out );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    return SUCCEEDED(hr);
}

static IJsonValue *parse( IJsonValueStatics *statics, const WCHAR *text )
{
    IJsonValue *value = NULL;
    HSTRING input;
    HRESULT hr;
    if (!make_string( text, wcslen(text), &input )) return NULL;
    hr = IJsonValueStatics_Parse( statics, input, &value );
    WindowsDeleteString( input );
    ok( hr == S_OK && value, "Parse returned %#lx, %p.\n", hr, value );
    return SUCCEEDED(hr) ? value : NULL;
}

static void check_text( IJsonValue *value, const WCHAR *expected )
{
    const WCHAR *text;
    HSTRING output = NULL;
    UINT32 length;
    HRESULT hr;

    /* Independent literal checks for the provisional Wine convention. These
     * valid JSON spellings are not a native byte-format oracle. */
    if (strcmp(winetest_platform, "wine")) return;
    hr = IJsonValue_Stringify( value, &output );
    ok( hr == S_OK, "Stringify returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        text = WindowsGetStringRawBuffer( output, &length );
        ok( length == wcslen(expected) && !memcmp( text, expected, length * sizeof(*text) ),
                "Unexpected JSON %s.\n", wine_dbgstr_wn(text, length) );
        WindowsDeleteString( output );
    }
}

static void check_string_content( IJsonValueStatics *statics, IJsonValue *value,
        const WCHAR *expected, UINT32 expected_length )
{
    IJsonValue *parsed = NULL;
    HSTRING text = NULL, string = NULL;
    const WCHAR *raw;
    UINT32 length;
    HRESULT hr;

    hr = IJsonValue_Stringify( value, &text );
    ok( hr == S_OK, "Stringify returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IJsonValueStatics_Parse( statics, text, &parsed );
    ok( hr == S_OK && parsed, "Parse serialized string returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && parsed)
    {
        hr = IJsonValue_GetString( parsed, &string );
        ok( hr == S_OK, "GetString returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            raw = WindowsGetStringRawBuffer( string, &length );
            ok( length == expected_length && !memcmp(raw, expected, length * sizeof(*raw)),
                    "Serialized string content changed.\n" );
            WindowsDeleteString( string );
        }
        IJsonValue_Release( parsed );
    }
    WindowsDeleteString( text );
}

static void test_json( IJsonValueStatics *statics )
{
    static const WCHAR *texts[] = {L"null", L"true", L"false", L"0.5", L"\"text\"",
        L"[null,true,0.5,\"text\",{\"x\":[]}]"};
    static const WCHAR raw[] = {'a',0,'"','\\','\n',0xd800};
    IJsonValue *value;
    HSTRING input;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(texts); ++i)
    {
        value = parse( statics, texts[i] );
        if (!value) continue;
        check_text( value, texts[i] );
        IJsonValue_Release( value );
    }
    if (!make_string( raw, ARRAY_SIZE(raw), &input )) return;
    value = NULL;
    hr = IJsonValueStatics_CreateStringValue( statics, input, &value );
    WindowsDeleteString( input );
    ok( hr == S_OK && value, "CreateStringValue returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && value)
    {
        check_text( value, L"\"a\\u0000\\\"\\\\\\u000a\\ud800\"" );
        check_string_content( statics, value, raw, ARRAY_SIZE(raw) );
        IJsonValue_Release( value );
    }
}

/* JSON number grammar, independent of both the implementation's printf path
 * and CRT parsing, which also accepts non-JSON tokens such as +0.5 and 00.5. */
static BOOL is_json_number( const WCHAR *text, UINT32 length )
{
    UINT32 i = 0, start;

    if (i < length && text[i] == '-') ++i;
    if (i == length) return FALSE;
    if (text[i] == '0') ++i;
    else
    {
        if (text[i] < '1' || text[i] > '9') return FALSE;
        do { ++i; } while (i < length && text[i] >= '0' && text[i] <= '9');
    }
    if (i < length && text[i] == '.')
    {
        start = ++i;
        while (i < length && text[i] >= '0' && text[i] <= '9') ++i;
        if (i == start) return FALSE;
    }
    if (i < length && (text[i] == 'e' || text[i] == 'E'))
    {
        ++i;
        if (i < length && (text[i] == '+' || text[i] == '-')) ++i;
        start = i;
        while (i < length && text[i] >= '0' && text[i] <= '9') ++i;
        if (i == start) return FALSE;
    }
    return i == length;
}

static void test_number_grammar(void)
{
    static const WCHAR *valid[] = {L"0", L"-0", L"0.5", L"-42.5", L"1e+2", L"1E-2"};
    static const WCHAR *invalid[] = {L"", L"-", L"+0.5", L"00.5", L"01", L".5", L"1.",
        L"1e", L"1e+", L" 1", L"1 ", L"NaN", L"Infinity"};
    static const WCHAR embedded_nul[] = {'1', 0, '2'};
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(valid); ++i)
        ok( is_json_number(valid[i], wcslen(valid[i])), "Rejected valid number %s.\n", wine_dbgstr_w(valid[i]) );
    for (i = 0; i < ARRAY_SIZE(invalid); ++i)
        ok( !is_json_number(invalid[i], wcslen(invalid[i])), "Accepted invalid number %s.\n", wine_dbgstr_w(invalid[i]) );
    ok( !is_json_number(embedded_nul, ARRAY_SIZE(embedded_nul)), "Accepted embedded NUL in number.\n" );
}

static void test_numbers( IJsonValueStatics *statics )
{
    const double numbers[] = {DBL_MAX, DBL_MIN, 0x1p-1074, 0.1, -0.0, -42.5};
    IJsonValue *value;
    HSTRING text;
    const WCHAR *raw;
    WCHAR *end;
    UINT32 length;
    _locale_t locale = _create_locale( LC_NUMERIC, "C" );
    double result;
    unsigned int i;
    HRESULT hr;

    ok( !!locale, "C locale allocation failed.\n" );
    if (!locale) return;

    for (i = 0; i < ARRAY_SIZE(numbers); ++i)
    {
        value = NULL; text = NULL;
        hr = IJsonValueStatics_CreateNumberValue( statics, numbers[i], &value );
        ok( hr == S_OK && value, "CreateNumberValue returned %#lx.\n", hr );
        if (FAILED(hr) || !value) continue;
        hr = IJsonValue_Stringify( value, &text );
        ok( hr == S_OK, "Stringify number %u returned %#lx.\n", i, hr );
        if (SUCCEEDED(hr))
        {
            raw = WindowsGetStringRawBuffer( text, &length );
            ok( is_json_number(raw, length), "Number %u is not a JSON number: %s.\n",
                    i, wine_dbgstr_wn(raw, length) );
            result = _wcstod_l( raw, &end, locale );
            ok( end == raw + length && result == numbers[i],
                    "Number %u did not round trip: %.17g.\n", i, result );
            /* No Windows byte-format or negative-zero-sign assertion, and no
             * dependency on the JSON parser's unqualified subnormal policy. */
            WindowsDeleteString( text );
        }
        IJsonValue_Release( value );
    }
    _free_locale( locale );
}

struct foreign_value
{
    IJsonValue IJsonValue_iface;
    LONG ref;
    HRESULT getter_hr;
    IJsonObject *mutate;
    HSTRING key;
    IJsonValue *replacement;
    JsonValueType type;
};

/* A public foreign container with deliberately no private Wine representation. */
static LONG array_ref = 1;
static HRESULT WINAPI array_QueryInterface( IJsonArray *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IInspectable) &&
            !IsEqualGUID(iid, &IID_IJsonArray)) return E_NOINTERFACE;
    *out = iface;
    IJsonArray_AddRef( iface );
    return S_OK;
}
static ULONG WINAPI array_AddRef( IJsonArray *iface ) { return InterlockedIncrement( &array_ref ); }
static ULONG WINAPI array_Release( IJsonArray *iface ) { return InterlockedDecrement( &array_ref ); }
static HRESULT WINAPI array_GetIids( IJsonArray *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI array_GetRuntimeClassName( IJsonArray *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI array_GetTrustLevel( IJsonArray *iface, TrustLevel *level ) { return E_NOTIMPL; }
static HRESULT WINAPI array_GetObjectAt( IJsonArray *iface, UINT32 index, IJsonObject **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI array_GetArrayAt( IJsonArray *iface, UINT32 index, IJsonArray **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI array_GetStringAt( IJsonArray *iface, UINT32 index, HSTRING *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI array_GetNumberAt( IJsonArray *iface, UINT32 index, DOUBLE *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI array_GetBooleanAt( IJsonArray *iface, UINT32 index, boolean *out ) { return E_UNEXPECTED; }
static const IJsonArrayVtbl array_vtbl =
{
    array_QueryInterface, array_AddRef, array_Release, array_GetIids, array_GetRuntimeClassName,
    array_GetTrustLevel, array_GetObjectAt, array_GetArrayAt, array_GetStringAt,
    array_GetNumberAt, array_GetBooleanAt
};
static IJsonArray foreign_array = {&array_vtbl};

static struct foreign_value *foreign_impl( IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct foreign_value, IJsonValue_iface );
}
static HRESULT WINAPI foreign_QueryInterface( IJsonValue *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IInspectable) &&
            !IsEqualGUID(iid, &IID_IJsonValue)) return E_NOINTERFACE;
    *out = iface;
    IJsonValue_AddRef( iface );
    return S_OK;
}
static ULONG WINAPI foreign_AddRef( IJsonValue *iface )
{
    return InterlockedIncrement( &foreign_impl(iface)->ref );
}
static ULONG WINAPI foreign_Release( IJsonValue *iface )
{
    return InterlockedDecrement( &foreign_impl(iface)->ref );
}
static HRESULT WINAPI foreign_GetIids( IJsonValue *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI foreign_GetRuntimeClassName( IJsonValue *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI foreign_GetTrustLevel( IJsonValue *iface, TrustLevel *level ) { return E_NOTIMPL; }
static HRESULT WINAPI foreign_get_ValueType( IJsonValue *iface, JsonValueType *type )
{
    *type = foreign_impl(iface)->type;
    return S_OK;
}
static HRESULT WINAPI foreign_Stringify( IJsonValue *iface, HSTRING *value ) { return E_UNEXPECTED; }
static HRESULT WINAPI foreign_GetString( IJsonValue *iface, HSTRING *value ) { return E_ILLEGAL_METHOD_CALL; }
static HRESULT WINAPI foreign_GetNumber( IJsonValue *iface, DOUBLE *value ) { return E_ILLEGAL_METHOD_CALL; }
static HRESULT WINAPI foreign_GetBoolean( IJsonValue *iface, boolean *value )
{
    struct foreign_value *impl = foreign_impl(iface);
    HRESULT hr;
    if (impl->mutate)
    {
        hr = IJsonObject_SetNamedValue( impl->mutate, impl->key, impl->replacement );
        if (FAILED(hr)) return hr;
    }
    if (FAILED(impl->getter_hr)) return impl->getter_hr;
    *value = TRUE;
    return S_OK;
}
static HRESULT WINAPI foreign_GetArray( IJsonValue *iface, IJsonArray **value )
{
    if (foreign_impl(iface)->type != JsonValueType_Array) return E_ILLEGAL_METHOD_CALL;
    IJsonArray_AddRef( &foreign_array );
    *value = &foreign_array;
    return S_OK;
}
static HRESULT WINAPI foreign_GetObject( IJsonValue *iface, IJsonObject **value ) { return E_ILLEGAL_METHOD_CALL; }
static const IJsonValueVtbl foreign_vtbl =
{
    foreign_QueryInterface, foreign_AddRef, foreign_Release, foreign_GetIids,
    foreign_GetRuntimeClassName, foreign_GetTrustLevel, foreign_get_ValueType,
    foreign_Stringify, foreign_GetString, foreign_GetNumber, foreign_GetBoolean,
    foreign_GetArray, foreign_GetObject
};

static void check_refusal( IJsonValue *value, HRESULT expected )
{
    HSTRING output, previous;
    HRESULT hr;

    if (!make_string( L"previous", 8, &previous )) return;
    output = previous;
    hr = IJsonValue_Stringify( value, &output );
    ok( hr == expected, "Expected %#lx, got %#lx.\n", expected, hr );
    ok( !output, "Failure exposed output.\n" );
    if (output && output != previous) WindowsDeleteString( output );
    WindowsDeleteString( previous );
}

static void test_object( IJsonValueStatics *statics )
{
    static const WCHAR escaped_key[] = {'k',0,'"'};
    struct foreign_value foreign = {{&foreign_vtbl}, 1, S_OK, NULL, NULL, NULL, JsonValueType_Boolean};
    IJsonValue *root = parse( statics, L"{}" ), *child = NULL, *replacement = NULL, *object_value = NULL;
    IJsonObject *object = NULL, *returned = NULL;
    IUnknown *identity1 = NULL, *identity2 = NULL;
    HSTRING key = NULL, key2 = NULL;
    JsonValueType type;
    HRESULT hr;

    if (!root) return;
    child = parse( statics, L"{\"n\":1}" );
    replacement = parse( statics, L"false" );
    hr = IJsonValue_GetObject( root, &object );
    if (FAILED(hr) || !object || !child || !replacement) goto done;
    hr = IJsonObject_QueryInterface( object, &IID_IJsonValue, (void **)&object_value );
    ok( hr == S_OK && object_value, "Object QI IJsonValue returned %#lx.\n", hr );
    if (FAILED(hr) || !object_value) goto done;
    IJsonValue_Release( root );
    root = NULL;
    hr = IJsonValue_get_ValueType( object_value, &type );
    ok( hr == S_OK && type == JsonValueType_Object, "Object type returned %#lx, %u.\n", hr, type );
    hr = IJsonValue_GetObject( object_value, &returned );
    ok( hr == S_OK && returned == object, "GetObject returned %#lx, %p.\n", hr, returned );
    if (SUCCEEDED(hr) && returned) IJsonObject_Release( returned );
    hr = IJsonObject_QueryInterface( object, &IID_IUnknown, (void **)&identity1 );
    ok( hr == S_OK, "Object identity failed %#lx.\n", hr );
    hr = IJsonValue_QueryInterface( object_value, &IID_IUnknown, (void **)&identity2 );
    ok( hr == S_OK && identity1 == identity2, "Controlling identities differ.\n" );
    if (!make_string( escaped_key, ARRAY_SIZE(escaped_key), &key )) goto done;
    hr = IJsonObject_SetNamedValue( object, key, child );
    ok( hr == S_OK, "SetNamedValue returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    check_text( object_value, L"{\"k\\u0000\\\"\":{\"n\":1}}" );
    if (!make_string( L"z", 1, &key2 )) goto done;
    hr = IJsonObject_SetNamedValue( object, key2, child );
    ok( hr == S_OK, "Shared child insertion returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    check_text( object_value, L"{\"k\\u0000\\\"\":{\"n\":1},\"z\":{\"n\":1}}" );
    /* The following are provisional Wine policies, not native assertions. */
    if (strcmp(winetest_platform, "wine")) goto done;
    hr = IJsonValue_Stringify( object_value, NULL );
    ok( hr == E_POINTER, "Null output returned %#lx.\n", hr );
    hr = IJsonObject_SetNamedValue( object, key2, object_value );
    ok( hr == S_OK, "Cycle insertion returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) check_refusal( object_value, E_NOTIMPL );
    hr = IJsonObject_SetNamedValue( object, key2, &foreign.IJsonValue_iface );
    ok( hr == S_OK, "Foreign insertion returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    check_text( object_value, L"{\"k\\u0000\\\"\":{\"n\":1},\"z\":true}" );
    foreign.getter_hr = E_ABORT;
    check_refusal( object_value, E_ABORT );
    foreign.getter_hr = S_OK;
    foreign.type = JsonValueType_Array;
    check_refusal( object_value, E_NOTIMPL );
    ok( array_ref == 1, "Foreign array retained %ld references.\n", array_ref );
    foreign.type = JsonValueType_Boolean;
    foreign.mutate = object; foreign.key = key2; foreign.replacement = replacement;
    check_refusal( object_value, E_CHANGED_STATE );
    foreign.mutate = NULL;
    ok( foreign.ref == 1, "Foreign value retained %ld references.\n", foreign.ref );
done:
    /* Break any test-owned self reference, including an earlier failure path. */
    if (object && key2 && replacement) IJsonObject_SetNamedValue( object, key2, replacement );
    if (identity2) IUnknown_Release( identity2 );
    if (identity1) IUnknown_Release( identity1 );
    WindowsDeleteString( key2 ); WindowsDeleteString( key );
    if (object_value) IJsonValue_Release( object_value );
    if (object) IJsonObject_Release( object );
    if (replacement) IJsonValue_Release( replacement );
    if (child) IJsonValue_Release( child );
    if (root) IJsonValue_Release( root );
    ok( foreign.ref == 1, "Foreign value leaked %ld references.\n", foreign.ref );
}

/* Takes ownership of array. Test both directions of the shared lifetime,
 * rather than relying on implementation-specific intermediate refcounts. */
static void check_array_value( IJsonArray *array, const WCHAR *expected )
{
    IJsonValue *value = NULL;
    IJsonArray *returned = NULL;
    IUnknown *a = NULL, *b = NULL;
    JsonValueType type = -1;
    HRESULT hr;

    hr = IJsonArray_QueryInterface( array, &IID_IJsonValue, (void **)&value );
    ok( hr == S_OK && value, "Array QI IJsonValue returned %#lx, %p.\n", hr, value );
    if (FAILED(hr) || !value) { IJsonArray_Release( array ); return; }
    hr = IJsonArray_QueryInterface( array, &IID_IUnknown, (void **)&a );
    ok( hr == S_OK && a, "Array identity returned %#lx, %p.\n", hr, a );
    if (FAILED(hr)) a = NULL;
    hr = IJsonValue_QueryInterface( value, &IID_IUnknown, (void **)&b );
    ok( hr == S_OK && b, "Value identity returned %#lx, %p.\n", hr, b );
    if (FAILED(hr)) b = NULL;
    if (a && b) ok( a == b, "Array controlling identities differ.\n" );
    if (b) IUnknown_Release( b );
    if (a) IUnknown_Release( a );
    hr = IJsonValue_QueryInterface( value, &IID_IJsonArray, (void **)&returned );
    ok( hr == S_OK && returned == array, "Reverse QI returned %#lx, %p != %p.\n", hr, returned, array );
    if (SUCCEEDED(hr) && returned) IJsonArray_Release( returned );
    returned = NULL;
    IJsonArray_Release( array ); /* value must retain the actual array. */
    hr = IJsonValue_get_ValueType( value, &type );
    ok( hr == S_OK && type == JsonValueType_Array, "Array type returned %#lx, %d.\n", hr, type );
    check_text( value, expected );
    hr = IJsonValue_GetArray( value, &returned );
    ok( hr == S_OK && returned == array, "GetArray returned %#lx, %p != %p.\n", hr, returned, array );
    if (FAILED(hr)) returned = NULL;
    IJsonValue_Release( value );
    if (!returned) return;
    value = NULL;
    hr = IJsonArray_QueryInterface( returned, &IID_IJsonValue, (void **)&value );
    ok( hr == S_OK && value, "Retained array QI returned %#lx, %p.\n", hr, value );
    if (SUCCEEDED(hr) && value)
    {
        type = -1;
        hr = IJsonValue_get_ValueType( value, &type );
        ok( hr == S_OK && type == JsonValueType_Array, "Retained array type returned %#lx, %d.\n", hr, type );
        check_text( value, expected );
        IJsonValue_Release( value );
    }
    IJsonArray_Release( returned );
}

static void test_array( IJsonValueStatics *statics )
{
    IInspectable *instance = NULL;
    IJsonArray *array = NULL, *nested = NULL;
    IJsonValue *root;
    HSTRING name;
    HRESULT hr;

    if (make_string( RuntimeClass_Windows_Data_Json_JsonArray,
            wcslen(RuntimeClass_Windows_Data_Json_JsonArray), &name ))
    {
        hr = RoActivateInstance( name, &instance );
        WindowsDeleteString( name );
        ok( hr == S_OK && instance, "Array activation returned %#lx, %p.\n", hr, instance );
        if (SUCCEEDED(hr) && instance)
        {
            hr = IInspectable_QueryInterface( instance, &IID_IJsonArray, (void **)&array );
            ok( hr == S_OK && array, "Activated array QI returned %#lx, %p.\n", hr, array );
            IInspectable_Release( instance );
            if (SUCCEEDED(hr) && array) check_array_value( array, L"[]" );
        }
    }

    root = parse( statics, L"[true,[],{\"n\":1}]" );
    if (!root) return;
    array = NULL;
    hr = IJsonValue_GetArray( root, &array );
    ok( hr == S_OK && array, "Parsed GetArray returned %#lx, %p.\n", hr, array );
    IJsonValue_Release( root );
    if (FAILED(hr) || !array) return;
    hr = IJsonArray_GetArrayAt( array, 1, &nested );
    ok( hr == S_OK && nested, "Nested GetArrayAt returned %#lx, %p.\n", hr, nested );
    if (SUCCEEDED(hr) && nested) check_array_value( nested, L"[]" );
    check_array_value( array, L"[true,[],{\"n\":1}]" );
}

static void test_array_policy( IJsonValueStatics *statics )
{
    IJsonValue *root, *value = NULL, *replacement = NULL;
    IJsonArray *array = NULL;
    IJsonObject *object = NULL, *wrong_object;
    HSTRING key = NULL, string;
    DOUBLE number;
    boolean flag;
    HRESULT hr;

    /* These null/wrong-type/output and cycle policies follow existing Wine
     * object-value behavior. Native behavior has not been qualified. */
    if (strcmp(winetest_platform, "wine")) return;
    root = parse( statics, L"[{\"back\":false}]" );
    if (!root) return;
    hr = IJsonValue_GetArray( root, &array );
    ok( hr == S_OK && array, "Policy GetArray returned %#lx, %p.\n", hr, array );
    if (FAILED(hr)) array = NULL;
    IJsonValue_Release( root );
    if (!array) return;
    hr = IJsonArray_QueryInterface( array, &IID_IJsonValue, (void **)&value );
    ok( hr == S_OK && value, "Policy array QI returned %#lx, %p.\n", hr, value );
    if (FAILED(hr)) value = NULL;
    if (!value) goto done;

    string = (HSTRING)0xdeadbeef;
    hr = IJsonValue_GetString( value, &string );
    ok( hr == E_ILLEGAL_METHOD_CALL && string == (HSTRING)0xdeadbeef,
            "Wrong GetString returned %#lx, %p.\n", hr, string );
    number = 42;
    hr = IJsonValue_GetNumber( value, &number );
    ok( hr == E_ILLEGAL_METHOD_CALL && number == 42, "Wrong GetNumber returned %#lx, %g.\n", hr, number );
    flag = 0x7f;
    hr = IJsonValue_GetBoolean( value, &flag );
    ok( hr == E_ILLEGAL_METHOD_CALL && flag == 0x7f, "Wrong GetBoolean returned %#lx, %u.\n", hr, flag );
    wrong_object = (IJsonObject *)0xdeadbeef;
    hr = IJsonValue_GetObject( value, &wrong_object );
    ok( hr == E_ILLEGAL_METHOD_CALL && wrong_object == (IJsonObject *)0xdeadbeef,
            "Wrong GetObject returned %#lx, %p.\n", hr, wrong_object );
    hr = IJsonValue_get_ValueType( value, NULL );
    ok( hr == E_POINTER, "Null ValueType returned %#lx.\n", hr );
    hr = IJsonValue_Stringify( value, NULL );
    ok( hr == E_POINTER, "Null Stringify returned %#lx.\n", hr );
    hr = IJsonValue_GetArray( value, NULL );
    ok( hr == E_POINTER, "Null GetArray returned %#lx.\n", hr );
    hr = IJsonValue_GetObject( value, NULL );
    ok( hr == E_POINTER, "Null GetObject returned %#lx.\n", hr );
    hr = IJsonValue_GetString( value, NULL );
    ok( hr == E_ILLEGAL_METHOD_CALL, "Null wrong GetString returned %#lx.\n", hr );
    hr = IJsonValue_GetNumber( value, NULL );
    ok( hr == E_ILLEGAL_METHOD_CALL, "Null wrong GetNumber returned %#lx.\n", hr );
    hr = IJsonValue_GetBoolean( value, NULL );
    ok( hr == E_ILLEGAL_METHOD_CALL, "Null wrong GetBoolean returned %#lx.\n", hr );

    replacement = parse( statics, L"false" );
    if (!replacement || !make_string( L"back", 4, &key )) goto done;
    hr = IJsonArray_GetObjectAt( array, 0, &object );
    ok( hr == S_OK && object, "Cycle GetObjectAt returned %#lx, %p.\n", hr, object );
    if (FAILED(hr)) object = NULL;
    if (!object) goto done;
    /* The existing member can be replaced during teardown without vector
     * mutation. This exercises the direct array identity, not a wrapper. */
    hr = IJsonObject_SetNamedValue( object, key, value );
    ok( hr == S_OK, "Array/object cycle insertion returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) check_refusal( value, E_NOTIMPL );
    hr = IJsonObject_SetNamedValue( object, key, replacement );
    ok( hr == S_OK, "Array/object cycle teardown returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) check_text( value, L"[{\"back\":false}]" );
done:
    if (object) IJsonObject_Release( object );
    WindowsDeleteString( key );
    if (replacement) IJsonValue_Release( replacement );
    if (value) IJsonValue_Release( value );
    IJsonArray_Release( array );
}

static void test_nonfinite( IJsonValueStatics *statics )
{
    const double numbers[] = {INFINITY, NAN};
    IJsonValue *value;
    unsigned int i;
    HRESULT hr;

    /* Explicit refusal policy only; native semantics have not been measured. */
    if (strcmp(winetest_platform, "wine")) return;
    for (i = 0; i < ARRAY_SIZE(numbers); ++i)
    {
        value = NULL;
        hr = IJsonValueStatics_CreateNumberValue( statics, numbers[i], &value );
        ok( hr == S_OK && value, "CreateNumberValue returned %#lx.\n", hr );
        if (FAILED(hr) || !value) continue;
        check_refusal( value, E_NOTIMPL );
        IJsonValue_Release( value );
    }
}

START_TEST(json_stringify)
{
    IJsonValueStatics *statics = NULL;
    HSTRING name;
    HRESULT hr;

    test_number_grammar();
    hr = RoInitialize( RO_INIT_MULTITHREADED );
    if (FAILED(hr)) { win_skip("RoInitialize returned %#lx.\n", hr); return; }
    if (make_string( RuntimeClass_Windows_Data_Json_JsonValue,
            wcslen(RuntimeClass_Windows_Data_Json_JsonValue), &name ))
    {
        hr = RoGetActivationFactory( name, &IID_IJsonValueStatics, (void **)&statics );
        WindowsDeleteString( name );
        if (SUCCEEDED(hr) && statics)
        {
            test_json( statics );
            test_numbers( statics );
            test_object( statics );
            test_array( statics );
            test_array_policy( statics );
            test_nonfinite( statics );
            IJsonValueStatics_Release( statics );
        }
        else win_skip("JsonValue statics unavailable: %#lx.\n", hr);
    }
    RoUninitialize();
}
