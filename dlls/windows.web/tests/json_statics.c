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

static HRESULT parse( IJsonObjectStatics *statics, const WCHAR *text, IJsonObject **object )
{
    HSTRING input = NULL;
    HRESULT hr;

    hr = WindowsCreateString( text, wcslen(text), &input );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    hr = IJsonObjectStatics_Parse( statics, input, object );
    WindowsDeleteString( input );
    return hr;
}

static void test_parse( IJsonObjectStatics *statics )
{
    static const WCHAR *valid[] = {L"{}", L"{\"n\":13}", L" \r{\"child\":{\"n\":7},\"a\":[true]}\n"};
    static const WCHAR *invalid[] = {L"", L"{", L"{\"n\":}", L"{}tail", L"null", L"true", L"13", L"\"x\"", L"[]"};
    IJsonObject *object, *child;
    IJsonArray *array;
    HSTRING name = NULL;
    boolean flag = FALSE;
    DOUBLE number;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(valid); ++i)
    {
        winetest_push_context( "valid %u", i );
        object = NULL;
        hr = parse( statics, valid[i], &object );
        ok( hr == S_OK, "Parse returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) ok( !!object, "Missing object.\n" );
        if (SUCCEEDED(hr) && object)
        {
            /* The Parse wrapper and input string have already been released. */
            if (i == 1)
            {
                hr = WindowsCreateString( L"n", 1, &name );
                ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
                number = 0;
                hr = IJsonObject_GetNamedNumber( object, name, &number );
                ok( hr == S_OK && number == 13, "GetNamedNumber returned %#lx, %g.\n", hr, number );
                WindowsDeleteString( name );
            }
            if (i == 2)
            {
                hr = WindowsCreateString( L"child", 5, &name );
                ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
                child = NULL;
                hr = IJsonObject_GetNamedObject( object, name, &child );
                ok( hr == S_OK, "GetNamedObject returned %#lx.\n", hr );
                if (SUCCEEDED(hr)) ok( !!child, "Missing child.\n" );
                else child = NULL;
                WindowsDeleteString( name );
                hr = WindowsCreateString( L"a", 1, &name );
                ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
                array = NULL;
                hr = IJsonObject_GetNamedArray( object, name, &array );
                ok( hr == S_OK, "GetNamedArray returned %#lx.\n", hr );
                if (SUCCEEDED(hr)) ok( !!array, "Missing array.\n" );
                else array = NULL;
                WindowsDeleteString( name );
                IJsonObject_Release( object );
                object = NULL;
                if (child)
                {
                    hr = WindowsCreateString( L"n", 1, &name );
                    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
                    number = 0;
                    hr = IJsonObject_GetNamedNumber( child, name, &number );
                    ok( hr == S_OK && number == 7, "Child returned %#lx, %g.\n", hr, number );
                    WindowsDeleteString( name );
                    IJsonObject_Release( child );
                }
                if (array)
                {
                    hr = IJsonArray_GetBooleanAt( array, 0, &flag );
                    ok( hr == S_OK && flag, "Array returned %#lx, %u.\n", hr, flag );
                    IJsonArray_Release( array );
                }
            }
            if (object) IJsonObject_Release( object );
        }
        winetest_pop_context();
    }
    for (i = 0; i < ARRAY_SIZE(invalid); ++i)
    {
        winetest_push_context( "invalid %u", i );
        object = NULL;
        hr = parse( statics, invalid[i], &object );
        ok( hr == WEB_E_INVALID_JSON_STRING, "Parse returned %#lx.\n", hr );
        /* Native failure-output mutation is unmeasured. Never consume failed outputs. */
        if (!strcmp(winetest_platform, "wine")) ok( !object, "Unsafe Wine output %p.\n", object );
        if (SUCCEEDED(hr) && object) IJsonObject_Release( object );
        winetest_pop_context();
    }
    if (!strcmp(winetest_platform, "wine"))
    {
        /* Provisional Wine safety and stub policies, not native parity tests. */
        object = (IJsonObject *)0xdeadbeef;
        hr = IJsonObjectStatics_Parse( statics, NULL, &object );
        ok( hr == WEB_E_INVALID_JSON_STRING && !object, "NULL input returned %#lx, %p.\n", hr, object );
        hr = IJsonObjectStatics_Parse( statics, NULL, NULL );
        ok( hr == E_POINTER, "NULL output returned %#lx.\n", hr );
        object = NULL;
        hr = parse( statics, L"1e9999", &object );
        ok( hr == WEB_E_INVALID_JSON_NUMBER && !object, "Overflow returned %#lx, %p.\n", hr, object );
        if (SUCCEEDED(hr) && object) IJsonObject_Release( object );
        object = NULL;
        flag = FALSE;
        hr = IJsonObjectStatics_TryParse( statics, NULL, &object, &flag );
        ok( hr == E_NOTIMPL, "TryParse returned %#lx.\n", hr );
        if (SUCCEEDED(hr) && object) IJsonObject_Release( object );
    }
}

START_TEST(json_statics)
{
    IActivationFactory *factory = NULL, *factory2 = NULL;
    IJsonObjectStatics *statics = NULL, *statics2 = NULL;
    IUnknown *identity = NULL, *identity2 = NULL;
    IInspectable *inspectable = NULL;
    IAgileObject *agile = NULL;
    IJsonObject *object = NULL;
    IJsonObjectWithDefaultValues *defaults = NULL;
    HSTRING name = NULL;
    DOUBLE number = 0;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = WindowsCreateString( L"Windows.Data.Json.JsonObject", 28, &name );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = RoGetActivationFactory( name, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "Activation returned %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG) win_skip( "JsonObject is not registered.\n" );
    if (FAILED(hr) || !factory) { factory = NULL; goto done; }
    hr = IActivationFactory_QueryInterface( factory, &IID_IJsonObjectStatics, (void **)&statics );
    ok( hr == S_OK && statics, "Statics QI returned %#lx, %p.\n", hr, statics );
    if (FAILED(hr) || !statics) { statics = NULL; goto done; }
    hr = IActivationFactory_QueryInterface( factory, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK && identity, "Identity QI returned %#lx.\n", hr );
    if (FAILED(hr)) identity = NULL;
    hr = IJsonObjectStatics_QueryInterface( statics, &IID_IUnknown, (void **)&identity2 );
    ok( hr == S_OK && identity2 == identity, "Statics identity returned %#lx, %p != %p.\n", hr, identity2, identity );
    if (SUCCEEDED(hr) && identity2) IUnknown_Release( identity2 );
    hr = IJsonObjectStatics_QueryInterface( statics, &IID_IInspectable, (void **)&inspectable );
    ok( hr == S_OK && inspectable, "Inspectable QI returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && inspectable)
    {
        identity2 = NULL;
        hr = IInspectable_QueryInterface( inspectable, &IID_IUnknown, (void **)&identity2 );
        ok( hr == S_OK && identity2 == identity, "Inspectable identity returned %#lx, %p.\n", hr, identity2 );
        if (SUCCEEDED(hr) && identity2) IUnknown_Release( identity2 );
        IInspectable_Release( inspectable );
    }
    hr = IJsonObjectStatics_QueryInterface( statics, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK && agile, "Agile QI returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && agile) IAgileObject_Release( agile );
    hr = IJsonObjectStatics_QueryInterface( statics, &IID_IJsonObjectStatics, (void **)&statics2 );
    ok( hr == S_OK && statics2 == statics, "Statics self QI returned %#lx, %p.\n", hr, statics2 );
    if (SUCCEEDED(hr) && statics2) IJsonObjectStatics_Release( statics2 );
    hr = IJsonObjectStatics_QueryInterface( statics, &IID_IActivationFactory, (void **)&factory2 );
    ok( hr == S_OK && factory2 == factory, "Factory QI returned %#lx, %p.\n", hr, factory2 );
    if (SUCCEEDED(hr) && factory2) IActivationFactory_Release( factory2 );
    object = NULL;
    hr = IJsonObjectStatics_QueryInterface( statics, &IID_IJsonObject, (void **)&object );
    ok( hr == E_NOINTERFACE && !object, "Unsupported QI returned %#lx, %p.\n", hr, object );
    if (SUCCEEDED(hr) && object) IJsonObject_Release( object );
    if (identity) { IUnknown_Release( identity ); identity = NULL; }
    IActivationFactory_Release( factory ); factory = NULL;
    test_parse( statics );
    object = NULL;
    hr = parse( statics, L"{\"n\":19}", &object );
    ok( hr == S_OK && object, "Final Parse returned %#lx, %p.\n", hr, object );
    IJsonObjectStatics_Release( statics ); statics = NULL;
    if (SUCCEEDED(hr) && object)
    {
        /* Parsed object remains independent of the caller's factory references. */
        hr = IJsonObject_QueryInterface( object, &IID_IJsonObjectWithDefaultValues, (void **)&defaults );
        ok( hr == S_OK && defaults, "Defaults regression QI returned %#lx.\n", hr );
        if (FAILED(hr)) defaults = NULL;
        hr = WindowsCreateString( L"missing", 7, &name );
        ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
        if (defaults)
        {
            hr = IJsonObjectWithDefaultValues_GetNamedNumberOrDefault( defaults, name, 23, &number );
            ok( hr == S_OK && number == 23, "Fallback returned %#lx, %g.\n", hr, number );
            IJsonObjectWithDefaultValues_Release( defaults );
        }
        WindowsDeleteString( name );
        hr = WindowsCreateString( L"n", 1, &name );
        ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
        number = 0;
        hr = IJsonObject_GetNamedNumber( object, name, &number );
        ok( hr == S_OK && number == 19, "Retained object returned %#lx, %g.\n", hr, number );
        WindowsDeleteString( name );
        IJsonObject_Release( object );
    }
done:
    if (identity) IUnknown_Release( identity );
    if (statics) IJsonObjectStatics_Release( statics );
    if (factory) IActivationFactory_Release( factory );
    RoUninitialize();
}
