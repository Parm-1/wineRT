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
#define WIDL_using_Windows_Foundation_Collections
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
    check_refusal( object_value, E_NOINTERFACE );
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


/* Independent public ABI fixtures. Root, view, iterator and pair have distinct
 * controlling identities, refcounts and allocations. Each child pins its
 * parent; a pair also owns its captured key/value independent of iteration. */
enum collection_stage
{
    C_NONE, C_IDENTITY, C_COLLECTION_QI, C_VIEW, C_INITIAL_SIZE, C_ITERABLE,
    C_FIRST, C_HAS_CURRENT, C_CURRENT, C_KEY, C_VALUE, C_NEXT, C_FINAL_SIZE,
    C_GET_AT, C_GET_CONTAINER, C_PRIMITIVE
};

struct public_collection
{
    IUnknown identity;
    IJsonValue value;
    IJsonObject object;
    IJsonArray array;
    IMap_HSTRING_IJsonValue map;
    IIterable_IKeyValuePair_HSTRING_IJsonValue map_iterable;
    IVector_IJsonValue vector;
    IIterable_IJsonValue vector_iterable;
    LONG refs;
    JsonValueType type;
    UINT32 size, count, version, current_calls, next_calls, at_calls, stringify_calls;
    UINT32 live_views, live_iterators, live_pairs, view_refs, iterator_refs, pair_refs;
    UINT32 iterable_qis, iterable_firsts, release_mutations;
    HSTRING keys[4], string;
    IJsonValue *values[4];
    enum collection_stage fail, null_output;
    HRESULT failure;
    BOOL endless, contradict, final_resize, repeat, mutate_pair_release;
};

struct collection_view
{
    IUnknown identity;
    IMapView_HSTRING_IJsonValue map;
    IIterable_IKeyValuePair_HSTRING_IJsonValue iterable;
    IVectorView_IJsonValue vector;
    IIterable_IJsonValue vector_iterable;
    LONG refs;
    struct public_collection *owner;
    UINT32 version, size_calls;
};

struct collection_iterator
{
    IUnknown identity;
    IIterator_IKeyValuePair_HSTRING_IJsonValue pairs;
    IIterator_IJsonValue values;
    LONG refs;
    struct collection_view *view;
    UINT32 position;
};

struct collection_pair
{
    IUnknown identity;
    IKeyValuePair_HSTRING_IJsonValue pair;
    LONG refs;
    struct collection_view *view;
    HSTRING key;
    IJsonValue *value;
};

static HRESULT collection_status( struct public_collection *c, enum collection_stage stage )
{
    ok( c->refs > 1, "Callback %u without retained root, refs %ld.\n", stage, c->refs );
    return c->fail == stage ? c->failure : S_OK;
}

static HRESULT collection_query( struct public_collection *c, REFIID iid, void **out )
{
    enum collection_stage stage = C_NONE;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown)) { *out = &c->identity; stage = C_IDENTITY; }
    else if (IsEqualGUID(iid, &IID_IInspectable) || IsEqualGUID(iid, &IID_IJsonValue)) *out = &c->value;
    else if (IsEqualGUID(iid, &IID_IJsonObject) && c->type == JsonValueType_Object) *out = &c->object;
    else if (IsEqualGUID(iid, &IID_IJsonArray) && c->type == JsonValueType_Array) *out = &c->array;
    else if (IsEqualGUID(iid, &IID_IMap_HSTRING_IJsonValue) && c->type == JsonValueType_Object)
    { *out = &c->map; stage = C_COLLECTION_QI; }
    else if (IsEqualGUID(iid, &IID_IVector_IJsonValue) && c->type == JsonValueType_Array)
    { *out = &c->vector; stage = C_COLLECTION_QI; }
    else if (IsEqualGUID(iid, &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue) && c->type == JsonValueType_Object)
        *out = &c->map_iterable;
    else if (IsEqualGUID(iid, &IID_IIterable_IJsonValue) && c->type == JsonValueType_Array)
    { *out = &c->vector_iterable; ++c->iterable_qis; }
    else return E_NOINTERFACE;
    if (stage && c->fail == stage) { *out = (void *)0xdeadbeef; return c->failure; }
    if (stage && c->null_output == stage) { *out = NULL; return S_OK; }
    InterlockedIncrement( &c->refs );
    return S_OK;
}

#define COLLECTION_COMMON(prefix, type, member) \
static struct public_collection *prefix##_impl( type *iface ) \
{ return CONTAINING_RECORD(iface, struct public_collection, member); } \
static HRESULT WINAPI prefix##_QueryInterface( type *iface, REFIID iid, void **out ) \
{ return collection_query(prefix##_impl(iface), iid, out); } \
static ULONG WINAPI prefix##_AddRef( type *iface ) \
{ return InterlockedIncrement(&prefix##_impl(iface)->refs); } \
static ULONG WINAPI prefix##_Release( type *iface ) \
{ return InterlockedDecrement(&prefix##_impl(iface)->refs); } \
static HRESULT WINAPI prefix##_GetIids( type *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; } \
static HRESULT WINAPI prefix##_GetRuntimeClassName( type *iface, HSTRING *name ) { return E_NOTIMPL; } \
static HRESULT WINAPI prefix##_GetTrustLevel( type *iface, TrustLevel *level ) { return E_NOTIMPL; }
#define COLLECTION_INSPECTABLE(prefix) prefix##_QueryInterface, prefix##_AddRef, prefix##_Release, \
    prefix##_GetIids, prefix##_GetRuntimeClassName, prefix##_GetTrustLevel

static HRESULT WINAPI ci_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{ return collection_query(CONTAINING_RECORD(iface, struct public_collection, identity), iid, out); }
static ULONG WINAPI ci_AddRef( IUnknown *iface )
{ return InterlockedIncrement(&CONTAINING_RECORD(iface, struct public_collection, identity)->refs); }
static ULONG WINAPI ci_Release( IUnknown *iface )
{ return InterlockedDecrement(&CONTAINING_RECORD(iface, struct public_collection, identity)->refs); }
static const IUnknownVtbl ci_vtbl = {ci_QueryInterface, ci_AddRef, ci_Release};

COLLECTION_COMMON(cv, IJsonValue, value)
static HRESULT WINAPI cv_get_ValueType( IJsonValue *iface, JsonValueType *out )
{ *out = cv_impl(iface)->type; return S_OK; }
static HRESULT WINAPI cv_Stringify( IJsonValue *iface, HSTRING *out )
{ ++cv_impl(iface)->stringify_calls; return E_UNEXPECTED; }
static HRESULT WINAPI cv_GetString( IJsonValue *iface, HSTRING *out )
{
    struct public_collection *c = cv_impl(iface);
    HRESULT hr = collection_status(c, C_PRIMITIVE);
    if (FAILED(hr)) { *out = (HSTRING)0xdeadbeef; return hr; }
    return WindowsDuplicateString(c->string, out);
}
static HRESULT WINAPI cv_GetNumber( IJsonValue *iface, DOUBLE *out )
{ HRESULT hr = collection_status(cv_impl(iface), C_PRIMITIVE); if (SUCCEEDED(hr)) *out = 0.5; return hr; }
static HRESULT WINAPI cv_GetBoolean( IJsonValue *iface, boolean *out )
{ HRESULT hr = collection_status(cv_impl(iface), C_PRIMITIVE); if (SUCCEEDED(hr)) *out = TRUE; return hr; }
static HRESULT WINAPI cv_GetArray( IJsonValue *iface, IJsonArray **out )
{
    struct public_collection *c = cv_impl(iface);
    HRESULT hr = collection_status(c, C_GET_CONTAINER);
    if (FAILED(hr)) { *out = (IJsonArray *)0xdeadbeef; return hr; }
    *out = NULL;
    if (c->null_output != C_GET_CONTAINER) { *out = &c->array; IJsonArray_AddRef(*out); }
    return S_OK;
}
static HRESULT WINAPI cv_GetObject( IJsonValue *iface, IJsonObject **out )
{
    struct public_collection *c = cv_impl(iface);
    HRESULT hr = collection_status(c, C_GET_CONTAINER);
    if (FAILED(hr)) { *out = (IJsonObject *)0xdeadbeef; return hr; }
    *out = NULL;
    if (c->null_output != C_GET_CONTAINER) { *out = &c->object; IJsonObject_AddRef(*out); }
    return S_OK;
}
static const IJsonValueVtbl cv_vtbl = {COLLECTION_INSPECTABLE(cv), cv_get_ValueType, cv_Stringify,
    cv_GetString, cv_GetNumber, cv_GetBoolean, cv_GetArray, cv_GetObject};

COLLECTION_COMMON(co, IJsonObject, object)
static HRESULT WINAPI co_GetNamedValue( IJsonObject *iface, HSTRING key, IJsonValue **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI co_SetNamedValue( IJsonObject *iface, HSTRING key, IJsonValue *value ) { return E_UNEXPECTED; }
static HRESULT WINAPI co_GetNamedObject( IJsonObject *iface, HSTRING key, IJsonObject **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI co_GetNamedArray( IJsonObject *iface, HSTRING key, IJsonArray **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI co_GetNamedString( IJsonObject *iface, HSTRING key, HSTRING *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI co_GetNamedNumber( IJsonObject *iface, HSTRING key, DOUBLE *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI co_GetNamedBoolean( IJsonObject *iface, HSTRING key, boolean *out ) { return E_UNEXPECTED; }
static const IJsonObjectVtbl co_vtbl = {COLLECTION_INSPECTABLE(co), co_GetNamedValue, co_SetNamedValue,
    co_GetNamedObject, co_GetNamedArray, co_GetNamedString, co_GetNamedNumber, co_GetNamedBoolean};

COLLECTION_COMMON(ca, IJsonArray, array)
static HRESULT WINAPI ca_GetObjectAt( IJsonArray *iface, UINT32 i, IJsonObject **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI ca_GetArrayAt( IJsonArray *iface, UINT32 i, IJsonArray **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI ca_GetStringAt( IJsonArray *iface, UINT32 i, HSTRING *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI ca_GetNumberAt( IJsonArray *iface, UINT32 i, DOUBLE *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI ca_GetBooleanAt( IJsonArray *iface, UINT32 i, boolean *out ) { return E_UNEXPECTED; }
static const IJsonArrayVtbl ca_vtbl = {COLLECTION_INSPECTABLE(ca), ca_GetObjectAt, ca_GetArrayAt,
    ca_GetStringAt, ca_GetNumberAt, ca_GetBooleanAt};


static ULONG view_addref( struct collection_view *v )
{ ++v->owner->view_refs; return InterlockedIncrement(&v->refs); }
static ULONG view_release( struct collection_view *v )
{
    struct public_collection *c = v->owner;
    ULONG refs = InterlockedDecrement(&v->refs);
    --c->view_refs;
    if (!refs) { --c->live_views; free(v); IUnknown_Release(&c->identity); }
    return refs;
}
static ULONG iterator_addref( struct collection_iterator *it )
{ ++it->view->owner->iterator_refs; return InterlockedIncrement(&it->refs); }
static ULONG iterator_release( struct collection_iterator *it )
{
    struct collection_view *v = it->view;
    struct public_collection *c = v->owner;
    ULONG refs = InterlockedDecrement(&it->refs);
    --c->iterator_refs;
    if (!refs) { --c->live_iterators; free(it); view_release(v); }
    return refs;
}
static ULONG pair_addref( struct collection_pair *p )
{ ++p->view->owner->pair_refs; return InterlockedIncrement(&p->refs); }
static ULONG pair_release( struct collection_pair *p )
{
    struct collection_view *v = p->view;
    struct public_collection *c = v->owner;
    ULONG refs = InterlockedDecrement(&p->refs);
    --c->pair_refs;
    if (!refs)
    {
        --c->live_pairs;
        if (p->value) IJsonValue_Release(p->value);
        WindowsDeleteString(p->key);
        /* Deterministic reentry while the owned view still pins the root. */
        if (c->mutate_pair_release)
        {
            c->mutate_pair_release = FALSE;
            c->size = c->count = 0;
            ++c->version; ++c->release_mutations;
        }
        free(p);
        view_release(v);
    }
    return refs;
}

static HRESULT view_query( struct collection_view *v, REFIID iid, void **out )
{
    struct public_collection *c = v->owner;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown)) *out = &v->identity;
    else if (IsEqualGUID(iid, &IID_IInspectable))
        *out = c->type == JsonValueType_Object ? (void *)&v->map : (void *)&v->vector;
    else if (IsEqualGUID(iid, &IID_IMapView_HSTRING_IJsonValue) && c->type == JsonValueType_Object) *out = &v->map;
    else if (IsEqualGUID(iid, &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue) && c->type == JsonValueType_Object)
    {
        if (c->fail == C_ITERABLE) { *out = (void *)0xdeadbeef; return c->failure; }
        if (c->null_output == C_ITERABLE) return S_OK;
        *out = &v->iterable;
    }
    else if (IsEqualGUID(iid, &IID_IVectorView_IJsonValue) && c->type == JsonValueType_Array) *out = &v->vector;
    else if (IsEqualGUID(iid, &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue) && c->type == JsonValueType_Object)
        *out = &c->map_iterable;
    else if (IsEqualGUID(iid, &IID_IIterable_IJsonValue) && c->type == JsonValueType_Array)
    { *out = &v->vector_iterable; ++c->iterable_qis; }
    else return E_NOINTERFACE;
    view_addref(v);
    return S_OK;
}
static HRESULT iterator_query( struct collection_iterator *it, REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown)) *out = &it->identity;
    else if (IsEqualGUID(iid, &IID_IInspectable))
        *out = it->view->owner->type == JsonValueType_Object ? (void *)&it->pairs : (void *)&it->values;
    else if (IsEqualGUID(iid, &IID_IIterator_IKeyValuePair_HSTRING_IJsonValue) &&
        it->view->owner->type == JsonValueType_Object) *out = &it->pairs;
    else if (IsEqualGUID(iid, &IID_IIterator_IJsonValue) && it->view->owner->type == JsonValueType_Array) *out = &it->values;
    else return E_NOINTERFACE;
    iterator_addref(it);
    return S_OK;
}
static HRESULT pair_query( struct collection_pair *p, REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown)) *out = &p->identity;
    else if (IsEqualGUID(iid, &IID_IInspectable) || IsEqualGUID(iid, &IID_IKeyValuePair_HSTRING_IJsonValue)) *out = &p->pair;
    else return E_NOINTERFACE;
    pair_addref(p);
    return S_OK;
}

#define CHILD_COMMON(prefix, type, kind, member) \
static struct collection_##kind *prefix##_impl( type *iface ) \
{ return CONTAINING_RECORD(iface, struct collection_##kind, member); } \
static HRESULT WINAPI prefix##_QueryInterface( type *iface, REFIID iid, void **out ) \
{ return kind##_query(prefix##_impl(iface), iid, out); } \
static ULONG WINAPI prefix##_AddRef( type *iface ) { return kind##_addref(prefix##_impl(iface)); } \
static ULONG WINAPI prefix##_Release( type *iface ) { return kind##_release(prefix##_impl(iface)); } \
static HRESULT WINAPI prefix##_GetIids( type *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; } \
static HRESULT WINAPI prefix##_GetRuntimeClassName( type *iface, HSTRING *name ) { return E_NOTIMPL; } \
static HRESULT WINAPI prefix##_GetTrustLevel( type *iface, TrustLevel *level ) { return E_NOTIMPL; }
#define CHILD_IDENTITY(prefix, kind) \
static HRESULT WINAPI prefix##_QueryInterface( IUnknown *iface, REFIID iid, void **out ) \
{ return kind##_query(CONTAINING_RECORD(iface, struct collection_##kind, identity), iid, out); } \
static ULONG WINAPI prefix##_AddRef( IUnknown *iface ) \
{ return kind##_addref(CONTAINING_RECORD(iface, struct collection_##kind, identity)); } \
static ULONG WINAPI prefix##_Release( IUnknown *iface ) \
{ return kind##_release(CONTAINING_RECORD(iface, struct collection_##kind, identity)); } \
static const IUnknownVtbl prefix##_vtbl = {prefix##_QueryInterface, prefix##_AddRef, prefix##_Release};
CHILD_IDENTITY(cvi, view)
CHILD_IDENTITY(cti, iterator)
CHILD_IDENTITY(cpi, pair)

static const IMapView_HSTRING_IJsonValueVtbl cmv_vtbl;
static const IIterable_IKeyValuePair_HSTRING_IJsonValueVtbl ce_vtbl;
static const IVectorView_IJsonValueVtbl cxv_vtbl;
static const IIterable_IJsonValueVtbl cve_vtbl;
static const IIterator_IKeyValuePair_HSTRING_IJsonValueVtbl ct_vtbl;
static const IIterator_IJsonValueVtbl ctv_vtbl;
static const IKeyValuePair_HSTRING_IJsonValueVtbl cp_vtbl;

static HRESULT make_view( struct public_collection *c, struct collection_view **out )
{
    struct collection_view *v = calloc(1, sizeof(*v));
    if (!v) return E_OUTOFMEMORY;
    v->identity.lpVtbl = &cvi_vtbl; v->map.lpVtbl = &cmv_vtbl;
    v->iterable.lpVtbl = &ce_vtbl; v->vector.lpVtbl = &cxv_vtbl; v->vector_iterable.lpVtbl = &cve_vtbl;
    v->refs = 1; v->owner = c; v->version = c->version;
    ++c->live_views; ++c->view_refs;
    IUnknown_AddRef(&c->identity);
    *out = v;
    return S_OK;
}
static HRESULT make_iterator( struct collection_view *v, struct collection_iterator **out )
{
    struct collection_iterator *it = calloc(1, sizeof(*it));
    if (!it) return E_OUTOFMEMORY;
    it->identity.lpVtbl = &cti_vtbl; it->pairs.lpVtbl = &ct_vtbl; it->values.lpVtbl = &ctv_vtbl;
    it->refs = 1; it->view = v;
    ++v->owner->live_iterators; ++v->owner->iterator_refs;
    view_addref(v);
    *out = it;
    return S_OK;
}
static HRESULT view_status( struct collection_view *v, enum collection_stage stage )
{
    ok( v->refs > 0 && v->owner->live_views, "View was not retained.\n" );
    if (v->version != v->owner->version) return E_CHANGED_STATE;
    return collection_status(v->owner, stage);
}
static HRESULT iterator_status( struct collection_iterator *it, enum collection_stage stage )
{
    ok( it->refs > 0 && it->view->owner->live_iterators, "Iterator was not retained.\n" );
    return view_status(it->view, stage);
}
static HRESULT make_pair( struct collection_iterator *it, struct collection_pair **out )
{
    struct public_collection *c = it->view->owner;
    struct collection_pair *p;
    HRESULT hr;
    if (it->position >= c->count || it->position >= ARRAY_SIZE(c->values)) return E_BOUNDS;
    if (!(p = calloc(1, sizeof(*p)))) return E_OUTOFMEMORY;
    hr = WindowsDuplicateString(c->keys[it->position], &p->key);
    if (FAILED(hr)) { free(p); return hr; }
    p->value = c->values[it->position];
    if (p->value) IJsonValue_AddRef(p->value);
    p->identity.lpVtbl = &cpi_vtbl; p->pair.lpVtbl = &cp_vtbl;
    p->refs = 1; p->view = it->view;
    ++c->live_pairs; ++c->pair_refs;
    view_addref(p->view);
    *out = p;
    return S_OK;
}

COLLECTION_COMMON(cm, IMap_HSTRING_IJsonValue, map)
static HRESULT WINAPI cm_Lookup( IMap_HSTRING_IJsonValue *iface, HSTRING key, IJsonValue **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI cm_get_Size( IMap_HSTRING_IJsonValue *iface, UINT32 *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI cm_HasKey( IMap_HSTRING_IJsonValue *iface, HSTRING key, boolean *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI cm_GetView( IMap_HSTRING_IJsonValue *iface, IMapView_HSTRING_IJsonValue **out )
{
    struct public_collection *c = cm_impl(iface);
    struct collection_view *v;
    HRESULT hr = collection_status(c, C_VIEW);
    if (FAILED(hr)) { *out = (IMapView_HSTRING_IJsonValue *)0xdeadbeef; return hr; }
    *out = NULL;
    if (c->null_output == C_VIEW) return S_OK;
    if (SUCCEEDED(hr = make_view(c, &v))) *out = &v->map;
    return hr;
}
static HRESULT WINAPI cm_Insert( IMap_HSTRING_IJsonValue *iface, HSTRING k, IJsonValue *v, boolean *b ) { return E_UNEXPECTED; }
static HRESULT WINAPI cm_Remove( IMap_HSTRING_IJsonValue *iface, HSTRING key ) { return E_UNEXPECTED; }
static HRESULT WINAPI cm_Clear( IMap_HSTRING_IJsonValue *iface ) { return E_UNEXPECTED; }
static const IMap_HSTRING_IJsonValueVtbl cm_vtbl = {COLLECTION_INSPECTABLE(cm), cm_Lookup, cm_get_Size,
    cm_HasKey, cm_GetView, cm_Insert, cm_Remove, cm_Clear};

static HRESULT collection_size( struct collection_view *v, UINT32 *out )
{
    HRESULT hr = view_status(v, v->size_calls++ ? C_FINAL_SIZE : C_INITIAL_SIZE);
    if (SUCCEEDED(hr)) *out = v->owner->size + (v->owner->final_resize && v->size_calls > 1);
    return hr;
}
CHILD_COMMON(cmv, IMapView_HSTRING_IJsonValue, view, map)
static HRESULT WINAPI cmv_Lookup( IMapView_HSTRING_IJsonValue *iface, HSTRING k, IJsonValue **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI cmv_get_Size( IMapView_HSTRING_IJsonValue *iface, UINT32 *out ) { return collection_size(cmv_impl(iface), out); }
static HRESULT WINAPI cmv_HasKey( IMapView_HSTRING_IJsonValue *iface, HSTRING k, boolean *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI cmv_Split( IMapView_HSTRING_IJsonValue *iface, IMapView_HSTRING_IJsonValue **a,
        IMapView_HSTRING_IJsonValue **b ) { return E_UNEXPECTED; }
static const IMapView_HSTRING_IJsonValueVtbl cmv_vtbl = {COLLECTION_INSPECTABLE(cmv), cmv_Lookup,
    cmv_get_Size, cmv_HasKey, cmv_Split};

CHILD_COMMON(ce, IIterable_IKeyValuePair_HSTRING_IJsonValue, view, iterable)
static HRESULT WINAPI ce_First( IIterable_IKeyValuePair_HSTRING_IJsonValue *iface,
        IIterator_IKeyValuePair_HSTRING_IJsonValue **out )
{
    struct collection_view *v = ce_impl(iface);
    struct collection_iterator *it;
    HRESULT hr = view_status(v, C_FIRST);
    if (FAILED(hr)) { *out = (IIterator_IKeyValuePair_HSTRING_IJsonValue *)0xdeadbeef; return hr; }
    *out = NULL;
    if (v->owner->null_output == C_FIRST) return S_OK;
    if (SUCCEEDED(hr = make_iterator(v, &it))) *out = &it->pairs;
    return hr;
}
static const IIterable_IKeyValuePair_HSTRING_IJsonValueVtbl ce_vtbl = {COLLECTION_INSPECTABLE(ce), ce_First};
COLLECTION_COMMON(cme, IIterable_IKeyValuePair_HSTRING_IJsonValue, map_iterable)
static HRESULT WINAPI cme_First( IIterable_IKeyValuePair_HSTRING_IJsonValue *iface,
        IIterator_IKeyValuePair_HSTRING_IJsonValue **out )
{
    struct collection_view *v;
    HRESULT hr = make_view(cme_impl(iface), &v);
    if (FAILED(hr)) { *out = NULL; return hr; }
    hr = ce_First(&v->iterable, out);
    view_release(v);
    return hr;
}
static const IIterable_IKeyValuePair_HSTRING_IJsonValueVtbl cme_vtbl = {COLLECTION_INSPECTABLE(cme), cme_First};


CHILD_COMMON(ct, IIterator_IKeyValuePair_HSTRING_IJsonValue, iterator, pairs)
static HRESULT WINAPI ct_get_Current( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface,
        IKeyValuePair_HSTRING_IJsonValue **out )
{
    struct collection_iterator *it = ct_impl(iface);
    struct collection_pair *p;
    HRESULT hr = iterator_status(it, C_CURRENT);
    ++it->view->owner->current_calls;
    if (FAILED(hr)) { *out = (IKeyValuePair_HSTRING_IJsonValue *)0xdeadbeef; return hr; }
    *out = NULL;
    if (it->view->owner->null_output == C_CURRENT) return S_OK;
    if (SUCCEEDED(hr = make_pair(it, &p))) *out = &p->pair;
    return hr;
}
static HRESULT iterator_has_current( struct collection_iterator *it, boolean *out )
{
    HRESULT hr = iterator_status(it, C_HAS_CURRENT);
    if (SUCCEEDED(hr)) *out = it->view->owner->endless || it->position < it->view->owner->count;
    return hr;
}
static HRESULT iterator_next( struct collection_iterator *it, boolean *out )
{
    struct public_collection *c = it->view->owner;
    HRESULT hr = iterator_status(it, C_NEXT);
    ++c->next_calls;
    if (SUCCEEDED(hr)) { ++it->position; *out = (c->endless || it->position < c->count) ^ c->contradict; }
    return hr;
}
static HRESULT WINAPI ct_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, boolean *out )
{ return iterator_has_current(ct_impl(iface), out); }
static HRESULT WINAPI ct_MoveNext( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, boolean *out )
{ return iterator_next(ct_impl(iface), out); }
static HRESULT WINAPI ct_GetMany( IIterator_IKeyValuePair_HSTRING_IJsonValue *iface, UINT32 n,
        IKeyValuePair_HSTRING_IJsonValue **out, UINT32 *count ) { return E_UNEXPECTED; }
static const IIterator_IKeyValuePair_HSTRING_IJsonValueVtbl ct_vtbl = {COLLECTION_INSPECTABLE(ct),
    ct_get_Current, ct_get_HasCurrent, ct_MoveNext, ct_GetMany};

CHILD_COMMON(cp, IKeyValuePair_HSTRING_IJsonValue, pair, pair)
static HRESULT WINAPI cp_get_Key( IKeyValuePair_HSTRING_IJsonValue *iface, HSTRING *out )
{
    struct collection_pair *p = cp_impl(iface);
    HRESULT hr = collection_status(p->view->owner, C_KEY);
    ok( p->refs > 0 && p->view->owner->live_pairs, "Pair not retained.\n" );
    if (FAILED(hr)) { *out = (HSTRING)0xdeadbeef; return hr; }
    return WindowsDuplicateString(p->key, out);
}
static HRESULT WINAPI cp_get_Value( IKeyValuePair_HSTRING_IJsonValue *iface, IJsonValue **out )
{
    struct collection_pair *p = cp_impl(iface);
    struct public_collection *c = p->view->owner;
    HRESULT hr = collection_status(c, C_VALUE);
    ok( p->refs > 0 && c->live_pairs, "Pair not retained.\n" );
    if (FAILED(hr)) { *out = (IJsonValue *)0xdeadbeef; return hr; }
    *out = c->null_output == C_VALUE ? NULL : p->value;
    if (*out) IJsonValue_AddRef(*out);
    return S_OK;
}
static const IKeyValuePair_HSTRING_IJsonValueVtbl cp_vtbl = {COLLECTION_INSPECTABLE(cp), cp_get_Key, cp_get_Value};

COLLECTION_COMMON(cx, IVector_IJsonValue, vector)
static HRESULT WINAPI cx_GetAt( IVector_IJsonValue *iface, UINT32 i, IJsonValue **out ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_get_Size( IVector_IJsonValue *iface, UINT32 *out ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_GetView( IVector_IJsonValue *iface, IVectorView_IJsonValue **out )
{
    struct public_collection *c = cx_impl(iface);
    struct collection_view *v;
    HRESULT hr = collection_status(c, C_VIEW);
    if (FAILED(hr)) { *out = (IVectorView_IJsonValue *)0xdeadbeef; return hr; }
    *out = NULL;
    if (c->null_output == C_VIEW) return S_OK;
    if (SUCCEEDED(hr = make_view(c, &v))) *out = &v->vector;
    return hr;
}
static HRESULT WINAPI cx_IndexOf( IVector_IJsonValue *iface, IJsonValue *v, UINT32 *i, BOOLEAN *b ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_SetAt( IVector_IJsonValue *iface, UINT32 i, IJsonValue *v ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_InsertAt( IVector_IJsonValue *iface, UINT32 i, IJsonValue *v ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_RemoveAt( IVector_IJsonValue *iface, UINT32 i ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_Append( IVector_IJsonValue *iface, IJsonValue *v ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_RemoveAtEnd( IVector_IJsonValue *iface ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_Clear( IVector_IJsonValue *iface ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_GetMany( IVector_IJsonValue *iface, UINT32 i, UINT32 n, IJsonValue **out, UINT32 *count ) { return E_UNEXPECTED; }
static HRESULT WINAPI cx_ReplaceAll( IVector_IJsonValue *iface, UINT32 n, IJsonValue **out ) { return E_UNEXPECTED; }
static const IVector_IJsonValueVtbl cx_vtbl = {COLLECTION_INSPECTABLE(cx), cx_GetAt, cx_get_Size, cx_GetView,
    cx_IndexOf, cx_SetAt, cx_InsertAt, cx_RemoveAt, cx_Append, cx_RemoveAtEnd, cx_Clear, cx_GetMany, cx_ReplaceAll};

static HRESULT view_get_at( struct collection_view *v, UINT32 i, IJsonValue **out )
{
    struct public_collection *c = v->owner;
    HRESULT hr = view_status(v, C_GET_AT);
    ++c->at_calls;
    if (FAILED(hr)) { *out = (IJsonValue *)0xdeadbeef; return hr; }
    if (i >= c->count || (!c->repeat && i >= ARRAY_SIZE(c->values))) return E_BOUNDS;
    *out = c->null_output == C_GET_AT ? NULL : c->values[c->repeat ? 0 : i];
    if (*out) IJsonValue_AddRef(*out);
    return S_OK;
}
CHILD_COMMON(cxv, IVectorView_IJsonValue, view, vector)
static HRESULT WINAPI cxv_GetAt( IVectorView_IJsonValue *iface, UINT32 i, IJsonValue **out )
{ return view_get_at(cxv_impl(iface), i, out); }
static HRESULT WINAPI cxv_get_Size( IVectorView_IJsonValue *iface, UINT32 *out ) { return collection_size(cxv_impl(iface), out); }
static HRESULT WINAPI cxv_IndexOf( IVectorView_IJsonValue *iface, IJsonValue *v, UINT32 *i, BOOLEAN *b ) { return E_UNEXPECTED; }
static HRESULT WINAPI cxv_GetMany( IVectorView_IJsonValue *iface, UINT32 i, UINT32 n, IJsonValue **out, UINT32 *count ) { return E_UNEXPECTED; }
static const IVectorView_IJsonValueVtbl cxv_vtbl = {COLLECTION_INSPECTABLE(cxv), cxv_GetAt, cxv_get_Size, cxv_IndexOf, cxv_GetMany};

/* The vector and view require this exact typed iterable ABI even though the
 * serializer chooses indexed GetAt. Its root/view controlling identities differ. */
static HRESULT value_first( struct collection_view *v, IIterator_IJsonValue **out )
{
    struct collection_iterator *it;
    HRESULT hr;
    ++v->owner->iterable_firsts;
    *out = NULL;
    if (SUCCEEDED(hr = make_iterator(v, &it))) *out = &it->values;
    return hr;
}
COLLECTION_COMMON(cxe, IIterable_IJsonValue, vector_iterable)
static HRESULT WINAPI cxe_First( IIterable_IJsonValue *iface, IIterator_IJsonValue **out )
{
    struct collection_view *v;
    HRESULT hr = make_view(cxe_impl(iface), &v);
    if (FAILED(hr)) { *out = NULL; return hr; }
    hr = value_first(v, out);
    view_release(v);
    return hr;
}
static const IIterable_IJsonValueVtbl cxe_vtbl = {COLLECTION_INSPECTABLE(cxe), cxe_First};
CHILD_COMMON(cve, IIterable_IJsonValue, view, vector_iterable)
static HRESULT WINAPI cve_First( IIterable_IJsonValue *iface, IIterator_IJsonValue **out )
{ return value_first(cve_impl(iface), out); }
static const IIterable_IJsonValueVtbl cve_vtbl = {COLLECTION_INSPECTABLE(cve), cve_First};
CHILD_COMMON(ctv, IIterator_IJsonValue, iterator, values)
static HRESULT WINAPI ctv_get_Current( IIterator_IJsonValue *iface, IJsonValue **out )
{ struct collection_iterator *it = ctv_impl(iface); return view_get_at(it->view, it->position, out); }
static HRESULT WINAPI ctv_get_HasCurrent( IIterator_IJsonValue *iface, boolean *out )
{ return iterator_has_current(ctv_impl(iface), out); }
static HRESULT WINAPI ctv_MoveNext( IIterator_IJsonValue *iface, boolean *out )
{ return iterator_next(ctv_impl(iface), out); }
static HRESULT WINAPI ctv_GetMany( IIterator_IJsonValue *iface, UINT32 n, IJsonValue **out, UINT32 *count ) { return E_UNEXPECTED; }
static const IIterator_IJsonValueVtbl ctv_vtbl = {COLLECTION_INSPECTABLE(ctv), ctv_get_Current,
    ctv_get_HasCurrent, ctv_MoveNext, ctv_GetMany};

static void init_collection( struct public_collection *c, JsonValueType type )
{
    memset(c, 0, sizeof(*c));
    c->identity.lpVtbl = &ci_vtbl; c->value.lpVtbl = &cv_vtbl;
    c->object.lpVtbl = &co_vtbl; c->array.lpVtbl = &ca_vtbl;
    c->map.lpVtbl = &cm_vtbl; c->map_iterable.lpVtbl = &cme_vtbl; c->vector.lpVtbl = &cx_vtbl; c->vector_iterable.lpVtbl = &cxe_vtbl;
    c->refs = 1; c->type = type; c->failure = E_ABORT;
}
static void check_collection_closed( struct public_collection *c )
{
    ok( c->refs == 1, "Root leaked %ld references, stage %u/%u.\n", c->refs, c->fail, c->null_output );
    ok( !c->live_views && !c->live_iterators && !c->live_pairs,
        "Live view/iterator/pair %u/%u/%u.\n", c->live_views, c->live_iterators, c->live_pairs );
    ok( !c->view_refs && !c->iterator_refs && !c->pair_refs,
        "Retained child refs %u/%u/%u.\n", c->view_refs, c->iterator_refs, c->pair_refs );
    ok( !c->stringify_calls, "Called foreign Stringify %u times.\n", c->stringify_calls );
}
/* Retain a pair after discarding its iterator and explicit view interfaces;
 * then retain a value iterator after discarding its view. This independently
 * exercises each object's parent pin and controlling identity. */
static void test_collection_lifetimes( struct public_collection *object, struct public_collection *array )
{
    IMapView_HSTRING_IJsonValue *map = NULL;
    IIterable_IKeyValuePair_HSTRING_IJsonValue *pairs = NULL;
    IIterator_IKeyValuePair_HSTRING_IJsonValue *it = NULL;
    IKeyValuePair_HSTRING_IJsonValue *pair = NULL;
    IVectorView_IJsonValue *vector = NULL;
    IIterable_IJsonValue *values = NULL;
    IIterator_IJsonValue *value_it = NULL;
    IJsonValue *value = NULL;
    IUnknown *view_id = NULL, *it_id = NULL, *pair_id = NULL, *id = NULL;
    HSTRING key = NULL;
    HRESULT hr;

    IJsonValue_AddRef(&object->value); IJsonValue_AddRef(&array->value);
    hr = IMap_HSTRING_IJsonValue_QueryInterface(&object->map,
        &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue, (void **)&pairs);
    ok( hr == S_OK && pairs == &object->map_iterable, "Map requires typed iterable, %#lx.\n", hr );
    if (FAILED(hr)) pairs = NULL;
    if (pairs) IIterable_IKeyValuePair_HSTRING_IJsonValue_Release(pairs);
    pairs = NULL;
    hr = IMap_HSTRING_IJsonValue_GetView(&object->map, &map);
    ok( hr == S_OK && map, "Independent map view failed %#lx.\n", hr );
    if (FAILED(hr)) map = NULL;
    if (!map) goto done;
    hr = IMapView_HSTRING_IJsonValue_QueryInterface(map, &IID_IUnknown, (void **)&view_id);
    if (FAILED(hr)) view_id = NULL;
    hr = IMapView_HSTRING_IJsonValue_QueryInterface(map,
        &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue, (void **)&pairs);
    ok( hr == S_OK && pairs, "View iterable failed %#lx.\n", hr );
    if (FAILED(hr)) { pairs = NULL; goto done; }
    hr = IIterable_IKeyValuePair_HSTRING_IJsonValue_First(pairs, &it);
    ok( hr == S_OK && it, "Independent iterator failed %#lx.\n", hr );
    if (FAILED(hr)) { it = NULL; goto done; }
    hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_QueryInterface(it, &IID_IUnknown, (void **)&it_id);
    if (FAILED(hr)) it_id = NULL;
    hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_Current(it, &pair);
    ok( hr == S_OK && pair, "Independent pair failed %#lx.\n", hr );
    if (FAILED(hr)) { pair = NULL; goto done; }
    hr = IKeyValuePair_HSTRING_IJsonValue_QueryInterface(pair, &IID_IUnknown, (void **)&pair_id);
    if (FAILED(hr)) pair_id = NULL;
    ok( view_id && it_id && pair_id && view_id != it_id && view_id != pair_id && it_id != pair_id &&
        view_id != &object->identity && it_id != &object->identity && pair_id != &object->identity,
        "View/iterator/pair identities were not independent.\n" );
    if (view_id) IUnknown_Release(view_id);
    view_id = NULL;
    if (it_id) IUnknown_Release(it_id);
    it_id = NULL;
    if (pair_id) IUnknown_Release(pair_id);
    pair_id = NULL;
    IMapView_HSTRING_IJsonValue_Release(map); map = NULL;
    IIterable_IKeyValuePair_HSTRING_IJsonValue_Release(pairs); pairs = NULL;
    IIterator_IKeyValuePair_HSTRING_IJsonValue_Release(it); it = NULL;
    ok( object->live_views == 1 && !object->live_iterators && object->live_pairs == 1 &&
        object->view_refs == 1, "Pair did not independently retain its view.\n" );
    hr = IKeyValuePair_HSTRING_IJsonValue_get_Key(pair, &key);
    ok( hr == S_OK, "Retained pair key returned %#lx.\n", hr );
    if (FAILED(hr)) key = NULL;
    hr = IKeyValuePair_HSTRING_IJsonValue_get_Value(pair, &value);
    ok( hr == S_OK && value == object->values[0], "Retained pair value failed %#lx.\n", hr );
    if (FAILED(hr)) value = NULL;
    if (value) IJsonValue_Release(value);
    value = NULL;
    WindowsDeleteString(key); key = NULL;
    IKeyValuePair_HSTRING_IJsonValue_Release(pair); pair = NULL;

    hr = IVector_IJsonValue_QueryInterface(&array->vector, &IID_IIterable_IJsonValue, (void **)&values);
    ok( hr == S_OK && values == &array->vector_iterable, "Vector requires value iterable, %#lx.\n", hr );
    if (FAILED(hr)) { values = NULL; goto done; }
    hr = IIterable_IJsonValue_QueryInterface(values, &IID_IUnknown, (void **)&id);
    ok( hr == S_OK && id == &array->identity, "Root iterable identity differs.\n" );
    if (FAILED(hr)) id = NULL;
    if (id) IUnknown_Release(id);
    id = NULL;
    IIterable_IJsonValue_Release(values); values = NULL;
    hr = IVector_IJsonValue_GetView(&array->vector, &vector);
    ok( hr == S_OK && vector, "Independent vector view failed %#lx.\n", hr );
    if (FAILED(hr)) { vector = NULL; goto done; }
    hr = IVectorView_IJsonValue_QueryInterface(vector, &IID_IUnknown, (void **)&view_id);
    if (FAILED(hr)) view_id = NULL;
    hr = IVectorView_IJsonValue_QueryInterface(vector, &IID_IIterable_IJsonValue, (void **)&values);
    ok( hr == S_OK && values, "Vector view requires value iterable, %#lx.\n", hr );
    if (FAILED(hr)) { values = NULL; goto done; }
    hr = IIterable_IJsonValue_QueryInterface(values, &IID_IUnknown, (void **)&id);
    ok( hr == S_OK && id == view_id && id != &array->identity, "View iterable identity differs.\n" );
    if (FAILED(hr)) id = NULL;
    if (id) IUnknown_Release(id);
    id = NULL;
    if (view_id) IUnknown_Release(view_id);
    view_id = NULL;
    hr = IIterable_IJsonValue_First(values, &value_it);
    ok( hr == S_OK && value_it, "Typed value First failed %#lx.\n", hr );
    if (FAILED(hr)) { value_it = NULL; goto done; }
    IVectorView_IJsonValue_Release(vector); vector = NULL;
    IIterable_IJsonValue_Release(values); values = NULL;
    ok( array->live_views == 1 && array->live_iterators == 1 && array->view_refs == 1,
        "Value iterator did not retain its view.\n" );
    hr = IIterator_IJsonValue_get_Current(value_it, &value);
    ok( hr == S_OK && value == array->values[0], "Retained value iterator failed %#lx.\n", hr );
    if (FAILED(hr)) value = NULL;
done:
    WindowsDeleteString(key);
    if (value) IJsonValue_Release(value);
    if (id) IUnknown_Release(id);
    if (view_id) IUnknown_Release(view_id);
    if (it_id) IUnknown_Release(it_id);
    if (pair_id) IUnknown_Release(pair_id);
    if (value_it) IIterator_IJsonValue_Release(value_it);
    if (values) IIterable_IJsonValue_Release(values);
    if (vector) IVectorView_IJsonValue_Release(vector);
    if (pair) IKeyValuePair_HSTRING_IJsonValue_Release(pair);
    if (it) IIterator_IKeyValuePair_HSTRING_IJsonValue_Release(it);
    if (pairs) IIterable_IKeyValuePair_HSTRING_IJsonValue_Release(pairs);
    if (map) IMapView_HSTRING_IJsonValue_Release(map);
    IJsonValue_Release(&array->value); IJsonValue_Release(&object->value);
    check_collection_closed(object); check_collection_closed(array);
    array->iterable_qis = array->iterable_firsts = array->at_calls = 0;
}

static void collection_case( IJsonValueStatics *statics, struct public_collection *c,
        const WCHAR *expected, HRESULT failure )
{
    IJsonValue *root = parse(statics, L"{}");
    IJsonObject *object = NULL;
    HSTRING key = NULL;
    HRESULT hr;
    c->current_calls = c->next_calls = c->at_calls = 0;
    c->iterable_qis = c->iterable_firsts = 0;
    if (!root) return;
    hr = IJsonValue_GetObject(root, &object);
    ok( hr == S_OK && object, "GetObject returned %#lx, %p.\n", hr, object );
    if (FAILED(hr)) object = NULL;
    if (!object || !make_string(L"foreign", 7, &key)) goto done;
    hr = IJsonObject_SetNamedValue(object, key, &c->value);
    ok( hr == S_OK, "Foreign insertion returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    if (expected) check_text(root, expected);
    else check_refusal(root, failure);
done:
    WindowsDeleteString(key);
    if (object) IJsonObject_Release(object);
    IJsonValue_Release(root);
    check_collection_closed(c);
    ok( !c->iterable_qis && !c->iterable_firsts, "Serializer invoked value iterable %u/%u.\n",
        c->iterable_qis, c->iterable_firsts );
}

static void collection_large_case( IJsonValueStatics *statics, struct public_collection *c )
{
    static const WCHAR prefix[] = L"{\"foreign\":[";
    IJsonValue *root = parse(statics, L"{}");
    IJsonObject *object = NULL;
    HSTRING key = NULL, output = NULL;
    const WCHAR *raw;
    UINT32 length, i, offset;
    BOOL valid = TRUE;
    HRESULT hr;
    c->at_calls = c->iterable_qis = c->iterable_firsts = 0;
    if (!root) return;
    hr = IJsonValue_GetObject(root, &object);
    if (FAILED(hr)) object = NULL;
    if (!object || !make_string(L"foreign", 7, &key)) goto done;
    hr = IJsonObject_SetNamedValue(object, key, &c->value);
    ok( hr == S_OK, "Large foreign insertion returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IJsonValue_Stringify(root, &output);
    ok( hr == S_OK && output, "65,536 item array returned %#lx, %p.\n", hr, output );
    if (FAILED(hr)) { output = NULL; goto done; }
    raw = WindowsGetStringRawBuffer(output, &length);
    ok( length == (ARRAY_SIZE(prefix) - 1) + 65536 * 5 - 1 + 2,
        "Large output length %u.\n", length );
    if (length == (ARRAY_SIZE(prefix) - 1) + 65536 * 5 - 1 + 2)
    {
        ok( !memcmp(raw, prefix, (ARRAY_SIZE(prefix) - 1) * sizeof(*raw)), "Wrong large prefix.\n" );
        offset = ARRAY_SIZE(prefix) - 1;
        for (i = 0; i < 65536; ++i)
        {
            if (i && raw[offset++] != ',') { valid = FALSE; break; }
            if (memcmp(raw + offset, L"true", 4 * sizeof(*raw))) { valid = FALSE; break; }
            offset += 4;
        }
        ok( valid && raw[offset] == ']' && raw[offset + 1] == '}',
            "Invalid large output at item %u.\n", i );
    }
    ok( c->at_calls == 65536, "GetAt called %u times.\n", c->at_calls );
done:
    WindowsDeleteString(output); WindowsDeleteString(key);
    if (object) IJsonObject_Release(object);
    IJsonValue_Release(root);
    check_collection_closed(c);
    ok( !c->iterable_qis && !c->iterable_firsts, "Indexed array unexpectedly used iterable.\n" );
}

static void test_public_collections( IJsonValueStatics *statics )
{
    static const enum collection_stage object_failures[] = {C_IDENTITY, C_COLLECTION_QI, C_VIEW,
        C_INITIAL_SIZE, C_ITERABLE, C_FIRST, C_HAS_CURRENT, C_CURRENT, C_KEY, C_VALUE, C_NEXT, C_FINAL_SIZE};
    static const enum collection_stage object_nulls[] = {C_IDENTITY, C_COLLECTION_QI, C_VIEW, C_ITERABLE,
        C_FIRST, C_CURRENT, C_VALUE};
    static const enum collection_stage array_failures[] = {C_IDENTITY, C_COLLECTION_QI, C_VIEW,
        C_INITIAL_SIZE, C_GET_AT, C_FINAL_SIZE, C_GET_CONTAINER};
    static const enum collection_stage array_nulls[] = {C_IDENTITY, C_COLLECTION_QI, C_VIEW, C_GET_AT};
    static const WCHAR escaped[] = {'k', 0, '"'};
    struct public_collection object, array, primitive, empty;
    IUnknown *a = NULL, *b = NULL;
    HSTRING key = NULL, key2 = NULL, escaped_key = NULL;
    unsigned int i;
    HRESULT hr;

    /* Native handling of caller-provided containers/errors is unmeasured. */
    if (strcmp(winetest_platform, "wine")) return;
    init_collection(&object, JsonValueType_Object);
    init_collection(&array, JsonValueType_Array);
    init_collection(&empty, JsonValueType_Array);
    init_collection(&primitive, JsonValueType_Boolean);
    if (!make_string(L"a", 1, &key) || !make_string(L"b", 1, &key2) ||
        !make_string(escaped, ARRAY_SIZE(escaped), &escaped_key)) goto done;
    object.keys[0] = key; object.keys[1] = key2;
    object.size = object.count = 1; object.values[0] = &array.value;
    array.size = array.count = 1; array.values[0] = &primitive.value;
    hr = IJsonObject_QueryInterface(&object.object, &IID_IUnknown, (void **)&a);
    ok( hr == S_OK && a == &object.identity, "Object identity failed %#lx, %p.\n", hr, a );
    if (FAILED(hr)) a = NULL;
    hr = IMap_HSTRING_IJsonValue_QueryInterface(&object.map, &IID_IUnknown, (void **)&b);
    ok( hr == S_OK && b == a, "Typed map controlling identity differs.\n" );
    if (FAILED(hr)) b = NULL;
    if (b) IUnknown_Release(b);
    if (a) IUnknown_Release(a);
    test_collection_lifetimes(&object, &array);
    collection_case(statics, &object, L"{\"foreign\":{\"a\":[true]}}", S_OK);
    collection_case(statics, &array, L"{\"foreign\":[true]}", S_OK);
    array.values[0] = &object.value;
    object.values[0] = &primitive.value;
    collection_case(statics, &array, L"{\"foreign\":[{\"a\":true}]}", S_OK);
    object.values[0] = &array.value; array.values[0] = &primitive.value;
    primitive.type = JsonValueType_String; /* NULL HSTRING is a valid empty string. */
    object.keys[0] = escaped_key;
    collection_case(statics, &object, L"{\"foreign\":{\"k\\u0000\\\"\":[\"\"]}}", S_OK);
    primitive.string = escaped_key; object.keys[0] = key;
    collection_case(statics, &object, L"{\"foreign\":{\"a\":[\"k\\u0000\\\"\"]}}", S_OK);
    primitive.string = NULL;
    object.keys[0] = NULL; primitive.type = JsonValueType_Number;
    collection_case(statics, &object, L"{\"foreign\":{\"\":[0.5]}}", S_OK);
    primitive.type = JsonValueType_Null;
    collection_case(statics, &array, L"{\"foreign\":[null]}", S_OK);
    primitive.type = JsonValueType_Boolean; object.keys[0] = key;
    collection_case(statics, &empty, L"{\"foreign\":[]}", S_OK);
    object.size = object.count = 0;
    collection_case(statics, &object, L"{\"foreign\":{}}", S_OK);
    object.size = object.count = 2;
    object.values[0] = object.values[1] = &empty.value;
    collection_case(statics, &object, L"{\"foreign\":{\"a\":[],\"b\":[]}}", S_OK);
    object.size = object.count = 1; object.values[0] = &array.value;
    array.values[0] = &object.value;
    collection_case(statics, &object, NULL, E_NOTIMPL); /* Explicit object-array cycle. */
    array.values[0] = &array.value;
    collection_case(statics, &array, NULL, E_NOTIMPL); /* Same identity, different subobject. */
    array.values[0] = &primitive.value;

    for (i = 0; i < ARRAY_SIZE(object_failures); ++i)
    {
        object.fail = object_failures[i];
        collection_case(statics, &object, NULL, E_ABORT);
    }
    object.fail = C_NONE;
    for (i = 0; i < ARRAY_SIZE(object_nulls); ++i)
    {
        object.null_output = object_nulls[i];
        collection_case(statics, &object, NULL, E_FAIL);
    }
    object.null_output = C_NONE;
    for (i = 0; i < ARRAY_SIZE(array_failures); ++i)
    {
        array.fail = array_failures[i];
        collection_case(statics, &array, NULL, E_ABORT);
    }
    array.fail = C_NONE;
    for (i = 0; i < ARRAY_SIZE(array_nulls); ++i)
    {
        array.null_output = array_nulls[i];
        collection_case(statics, &array, NULL, E_FAIL);
    }
    array.null_output = C_NONE;
    object.failure = array.failure = E_CHANGED_STATE;
    object.fail = C_FINAL_SIZE;
    collection_case(statics, &object, NULL, E_CHANGED_STATE);
    object.fail = C_NONE; array.fail = C_FINAL_SIZE;
    collection_case(statics, &array, NULL, E_CHANGED_STATE);
    array.fail = C_NONE;
    object.final_resize = TRUE;
    collection_case(statics, &object, NULL, E_FAIL);
    object.final_resize = FALSE; array.final_resize = TRUE;
    collection_case(statics, &array, NULL, E_FAIL);
    array.final_resize = FALSE;
    object.size = 2; /* Iterator exhausts before captured size. */
    collection_case(statics, &object, NULL, E_FAIL);
    object.size = 1; object.endless = TRUE;
    collection_case(statics, &object, NULL, E_FAIL);
    ok( object.current_calls == 1 && object.next_calls == 1,
        "Endless iterator was not bounded: %u/%u.\n", object.current_calls, object.next_calls );
    object.endless = FALSE; object.contradict = TRUE;
    collection_case(statics, &object, NULL, E_FAIL);
    object.contradict = FALSE;
    object.size = object.count = 2; object.keys[1] = key;
    collection_case(statics, &object, NULL, E_FAIL); /* Duplicate map key. */
    object.keys[0] = key2; object.keys[1] = escaped_key; object.keys[2] = NULL; object.keys[3] = key;
    object.size = object.count = 4;
    object.values[0] = object.values[1] = object.values[2] = object.values[3] = &primitive.value;
    collection_case(statics, &object, L"{\"foreign\":{\"b\":true,\"k\\u0000\\\"\":true,\"\":true,\"a\":true}}", S_OK);
    object.keys[0] = object.keys[2] = key; object.keys[1] = key2;
    object.size = object.count = 3;
    collection_case(statics, &object, NULL, E_FAIL); /* Nonadjacent duplicate, odd count. */
    object.keys[0] = key; object.keys[1] = key2; object.size = object.count = 1;
    object.values[0] = &array.value;
    array.size = 2;
    collection_case(statics, &array, NULL, E_BOUNDS);
    array.size = 1;
    primitive.fail = C_PRIMITIVE;
    collection_case(statics, &object, NULL, E_ABORT);
    primitive.fail = C_NONE;
    primitive.type = (JsonValueType)99;
    collection_case(statics, &array, NULL, E_NOTIMPL);
    primitive.type = JsonValueType_Boolean;
    object.mutate_pair_release = TRUE;
    collection_case(statics, &object, NULL, E_CHANGED_STATE);
    ok( object.release_mutations == 1 && !object.size && !object.count,
        "Release mutation count %u, size/count %u/%u.\n", object.release_mutations, object.size, object.count );
    object.size = object.count = 1;
    array.size = array.count = 65536; array.repeat = TRUE;
    collection_large_case(statics, &array);
    array.size = array.count = 1; array.repeat = FALSE;
    collection_case(statics, &object, L"{\"foreign\":{\"a\":[true]}}", S_OK); /* Recovery, no retained path. */
done:
    WindowsDeleteString(escaped_key); WindowsDeleteString(key2); WindowsDeleteString(key);
    ok( object.refs == 1 && array.refs == 1 && primitive.refs == 1 && empty.refs == 1,
        "Fixture refs %ld/%ld/%ld/%ld.\n", object.refs, array.refs, primitive.refs, empty.refs );
    ok( !object.stringify_calls && !array.stringify_calls && !primitive.stringify_calls && !empty.stringify_calls,
        "Foreign Stringify was invoked.\n" );
    check_collection_closed(&object); check_collection_closed(&array);
    check_collection_closed(&primitive); check_collection_closed(&empty);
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
            test_public_collections( statics );
            IJsonValueStatics_Release( statics );
        }
        else win_skip("JsonValue statics unavailable: %#lx.\n", hr);
    }
    RoUninitialize();
}
