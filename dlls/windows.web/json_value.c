/* WinRT Windows.Data.Json.JsonValue Implementation
 *
 * Copyright (C) 2024 Mohamad Al-Jaf
 * Copyright (C) 2026 Olivia Ryan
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

#include "private.h"
#include <float.h>
#include <locale.h>
#include <math.h>
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

struct json_value_statics
{
    IActivationFactory IActivationFactory_iface;
    IJsonValueStatics IJsonValueStatics_iface;
    LONG ref;
};

static inline struct json_value_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct json_value_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct json_value_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IJsonValueStatics ))
    {
        *out = &impl->IJsonValueStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct json_value_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct json_value_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

struct json_value
{
    IJsonValue IJsonValue_iface;
    LONG ref;

    JsonValueType json_value_type;
    union
    {
        boolean boolean_value;
        HSTRING string_value;
        double number_value;
        IJsonArray *array_value;
        IJsonObject *object_value;
    };
};

static inline struct json_value *impl_from_IJsonValue( IJsonValue *iface )
{
    return CONTAINING_RECORD( iface, struct json_value, IJsonValue_iface );
}

static HRESULT WINAPI json_value_QueryInterface( IJsonValue *iface, REFIID iid, void **out )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IJsonValue ))
    {
        *out = &impl->IJsonValue_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI json_value_AddRef( IJsonValue *iface )
{
    struct json_value *impl = impl_from_IJsonValue( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI json_value_Release( IJsonValue *iface )
{
    struct json_value *impl = impl_from_IJsonValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->json_value_type == JsonValueType_String)
            WindowsDeleteString( impl->string_value );
        else if (impl->json_value_type == JsonValueType_Array)
            IJsonArray_Release( impl->array_value );
        else if (impl->json_value_type == JsonValueType_Object)
            IJsonObject_Release( impl->object_value );

        free( impl );
    }
    return ref;
}

static HRESULT WINAPI json_value_GetIids( IJsonValue *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_value_GetRuntimeClassName( IJsonValue *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_value_GetTrustLevel( IJsonValue *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_value_get_ValueType( IJsonValue *iface, JsonValueType *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;

    *value = impl->json_value_type;
    return S_OK;
}

static HRESULT WINAPI json_value_Stringify( IJsonValue *iface, HSTRING *value )
{
    return json_stringify( iface, value );
}

static HRESULT WINAPI json_value_GetString( IJsonValue *iface, HSTRING *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (impl->json_value_type != JsonValueType_String) return E_ILLEGAL_METHOD_CALL;
    if (!value) return E_POINTER;

    return WindowsDuplicateString( impl->string_value, value );
}

static HRESULT WINAPI json_value_GetNumber( IJsonValue *iface, DOUBLE *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (impl->json_value_type != JsonValueType_Number) return E_ILLEGAL_METHOD_CALL;
    if (!value) return E_POINTER;

    *value = impl->number_value;
    return S_OK;
}

static HRESULT WINAPI json_value_GetBoolean( IJsonValue *iface, boolean *value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (impl->json_value_type != JsonValueType_Boolean) return E_ILLEGAL_METHOD_CALL;
    if (!value) return E_POINTER;

    *value = impl->boolean_value;
    return S_OK;
}

static HRESULT WINAPI json_value_GetArray( IJsonValue *iface, IJsonArray **value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    if (impl->json_value_type != JsonValueType_Array) return E_ILLEGAL_METHOD_CALL;

    IJsonArray_AddRef( impl->array_value );
    *value = impl->array_value;
    return S_OK;
}

static HRESULT WINAPI json_value_GetObject( IJsonValue *iface, IJsonObject **value )
{
    struct json_value *impl = impl_from_IJsonValue( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_POINTER;
    if (impl->json_value_type != JsonValueType_Object) return E_ILLEGAL_METHOD_CALL;

    IJsonObject_AddRef( impl->object_value );
    *value = impl->object_value;
    return S_OK;
}

static const struct IJsonValueVtbl json_value_vtbl =
{
    json_value_QueryInterface,
    json_value_AddRef,
    json_value_Release,
    /* IInspectable methods */
    json_value_GetIids,
    json_value_GetRuntimeClassName,
    json_value_GetTrustLevel,
    /* IJsonValue methods */
    json_value_get_ValueType,
    json_value_Stringify,
    json_value_GetString,
    json_value_GetNumber,
    json_value_GetBoolean,
    json_value_GetArray,
    json_value_GetObject,
};

DEFINE_IINSPECTABLE( json_value_statics, IJsonValueStatics, struct json_value_statics, IActivationFactory_iface )

HRESULT json_write( struct json_writer *writer, const WCHAR *str, UINT32 length )
{
    UINT32 needed, capacity;
    WCHAR *buffer;

    if (length > ~(UINT32)0 - writer->length) return E_OUTOFMEMORY;
    needed = writer->length + length;
    if ((SIZE_T)needed > (SIZE_T)-1 / sizeof(*buffer)) return E_OUTOFMEMORY;
    if (needed > writer->capacity)
    {
        capacity = max( 64, writer->capacity );
        while (capacity < needed)
        {
            if (capacity > ~(UINT32)0 / 2) { capacity = needed; break; }
            capacity *= 2;
        }
        if ((SIZE_T)capacity > (SIZE_T)-1 / sizeof(*buffer)) capacity = needed;
        if (!(buffer = realloc( writer->buffer, (SIZE_T)capacity * sizeof(*buffer) ))) return E_OUTOFMEMORY;
        writer->buffer = buffer;
        writer->capacity = capacity;
    }
    if (length) memcpy( writer->buffer + writer->length, str, (SIZE_T)length * sizeof(*str) );
    writer->length = needed;
    return S_OK;
}

HRESULT json_write_string( struct json_writer *writer, HSTRING value )
{
    static const WCHAR hex[] = L"0123456789abcdef";
    const WCHAR *str;
    WCHAR escape[6];
    UINT32 length, i;
    HRESULT hr;

    str = WindowsGetStringRawBuffer( value, &length );
    if (FAILED(hr = json_write( writer, L"\"", 1 ))) return hr;
    for (i = 0; i < length; ++i)
    {
        WCHAR ch = str[i];
        if (ch == '"' || ch == '\\')
        {
            escape[0] = '\\';
            escape[1] = ch;
            hr = json_write( writer, escape, 2 );
        }
        else if (ch < 0x20 || (ch >= 0xd800 && ch <= 0xdfff))
        {
            /* Escape UTF-16 surrogate code units, including isolated ones. */
            escape[0] = '\\'; escape[1] = 'u';
            escape[2] = hex[ch >> 12]; escape[3] = hex[(ch >> 8) & 15];
            escape[4] = hex[(ch >> 4) & 15]; escape[5] = hex[ch & 15];
            hr = json_write( writer, escape, 6 );
        }
        else hr = json_write( writer, str + i, 1 );
        if (FAILED(hr)) return hr;
    }
    return json_write( writer, L"\"", 1 );
}

HRESULT json_write_enter( struct json_writer *writer, IUnknown *object, struct json_path *path )
{
    struct json_path *ancestor;
    HRESULT hr;

    /* A safety refusal, not a native depth or cycle HRESULT contract. */
    if (writer->depth == 256) return E_NOTIMPL;
    path->identity = NULL;
    if (FAILED(hr = IUnknown_QueryInterface( object, &IID_IUnknown, (void **)&path->identity ))) return hr;
    if (!path->identity) return E_FAIL;
    for (ancestor = writer->path; ancestor; ancestor = ancestor->parent)
    {
        if (ancestor->identity != path->identity) continue;
        IUnknown_Release( path->identity );
        return E_NOTIMPL;
    }
    path->parent = writer->path;
    writer->path = path;
    ++writer->depth;
    return S_OK;
}

void json_write_leave( struct json_writer *writer, struct json_path *path )
{
    writer->path = path->parent;
    --writer->depth;
    IUnknown_Release( path->identity );
}

static HRESULT json_write_number( struct json_writer *writer, double value )
{
    _locale_t locale;
    char *str;
    int length, actual, i;
    HRESULT hr = S_OK;
    WCHAR ch;

    C_ASSERT( DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024 );

    /* JSON has no nonfinite literals. Their native policy is unqualified. */
    if (!isfinite(value)) return E_NOTIMPL;
    if (!(locale = _create_locale( LC_NUMERIC, "C" ))) return E_OUTOFMEMORY;
    /* Binary64 needs at most 17 significant decimal digits to round trip.
     * This is valid JSON, not a claim about native's shortest formatting. */
    length = _scprintf_l( "%.17g", locale, value );
    if (length < 1) { _free_locale( locale ); return E_NOTIMPL; }
    if (!(str = malloc( (SIZE_T)length + 1 ))) { _free_locale( locale ); return E_OUTOFMEMORY; }
    actual = _snprintf_l( str, (SIZE_T)length + 1, "%.17g", locale, value );
    _free_locale( locale );
    if (actual != length) hr = E_NOTIMPL;
    for (i = 0; SUCCEEDED(hr) && i < length; ++i)
    {
        /* Refuse unexpected CRT output rather than emitting a non-JSON token. */
        if (!(str[i] >= '0' && str[i] <= '9') && str[i] != '-' && str[i] != '+' &&
            str[i] != '.' && str[i] != 'e' && str[i] != 'E') hr = E_NOTIMPL;
        else { ch = str[i]; hr = json_write( writer, &ch, 1 ); }
    }
    free( str );
    return hr;
}

HRESULT json_write_value( struct json_writer *writer, IJsonValue *value )
{
    IJsonObject *object = NULL;
    IJsonArray *array = NULL;
    JsonValueType type = -1;
    HSTRING string = NULL;
    double number = NAN;
    boolean boolean_value = FALSE;
    HRESULT hr;

    /* A null COM pointer is not evidence of a JsonValueType_Null value. */
    if (!value) return E_NOTIMPL;
    if (FAILED(hr = IJsonValue_get_ValueType( value, &type ))) return hr;
    switch (type)
    {
    case JsonValueType_Null:
        return json_write( writer, L"null", 4 );
    case JsonValueType_Boolean:
        if (FAILED(hr = IJsonValue_GetBoolean( value, &boolean_value ))) return hr;
        return boolean_value ? json_write( writer, L"true", 4 ) : json_write( writer, L"false", 5 );
    case JsonValueType_Number:
        if (FAILED(hr = IJsonValue_GetNumber( value, &number ))) return hr;
        return json_write_number( writer, number );
    case JsonValueType_String:
        if (FAILED(hr = IJsonValue_GetString( value, &string ))) return hr;
        hr = json_write_string( writer, string );
        WindowsDeleteString( string );
        return hr;
    case JsonValueType_Array:
        if (FAILED(hr = IJsonValue_GetArray( value, &array ))) return hr;
        hr = array ? json_write_array( writer, array ) : E_NOTIMPL;
        if (array) IJsonArray_Release( array );
        return hr;
    case JsonValueType_Object:
        if (FAILED(hr = IJsonValue_GetObject( value, &object ))) return hr;
        hr = object ? json_write_object( writer, object ) : E_NOTIMPL;
        if (object) IJsonObject_Release( object );
        return hr;
    default:
        return E_NOTIMPL;
    }
}

HRESULT json_stringify( IJsonValue *value, HSTRING *output )
{
    struct json_writer writer = {0};
    HSTRING result = NULL;
    HRESULT hr;

    if (!output) return E_POINTER;
    /* Safe Wine failure policy; native output mutation is not qualified. */
    *output = NULL;
    IJsonValue_AddRef( value );
    hr = json_write_value( &writer, value );
    if (SUCCEEDED(hr)) hr = WindowsCreateString( writer.buffer, writer.length, &result );
    free( writer.buffer );
    IJsonValue_Release( value );
    if (SUCCEEDED(hr)) *output = result;
    return hr;
}

struct json_buffer
{
    const WCHAR *str;
    UINT32 len;
};

static WCHAR json_buffer_next( struct json_buffer *json, const WCHAR *valid )
{
    WCHAR chr;

    if (!json->len) return 0;
    chr = *json->str;
    /* wcschr also matches the terminator of valid. A raw NUL is never a
     * JSON token or whitespace, and must remain for the parser to reject. */
    if (!chr || (valid && !wcschr( valid, chr ))) return 0;
    json->str++;
    json->len--;

    return chr;
}

static BOOL json_buffer_take( struct json_buffer *json, const WCHAR *str, BOOL skip )
{
    static const WCHAR valid_whitespace[] = L" \t\n\r";
    UINT32 len = wcslen( str );

    while (skip && json_buffer_next( json, valid_whitespace )) { /* nothing */ }
    if (json->len < len || wcsncmp( json->str, str, len )) return FALSE;
    json->str += len;
    json->len -= len;

    return TRUE;
}

static HRESULT parse_json_string( struct json_buffer *json, HSTRING *output )
{
    const WCHAR valid_hex_chars[] = L"abcdefABCDEF0123456789";
    WCHAR chr, *buf, *dst;
    HRESULT hr;

    /* validate and escape string, assuming string occupies remainder of buffer */

    if (!json->len) return WEB_E_INVALID_JSON_STRING;
    if (!(buf = calloc( json->len, sizeof( WCHAR )))) return E_OUTOFMEMORY;
    dst = buf;

    while (json->len && *json->str != '"')
    {
        if (json_buffer_take( json, L"\\\"", FALSE ))      *(dst++) = '"';
        else if (json_buffer_take( json, L"\\\\", FALSE )) *(dst++) = '\\';
        else if (json_buffer_take( json, L"\\/", FALSE ))  *(dst++) = '/';
        else if (json_buffer_take( json, L"\\b", FALSE ))  *(dst++) = '\b';
        else if (json_buffer_take( json, L"\\f", FALSE ))  *(dst++) = '\f';
        else if (json_buffer_take( json, L"\\n", FALSE ))  *(dst++) = '\n';
        else if (json_buffer_take( json, L"\\r", FALSE ))  *(dst++) = '\r';
        else if (json_buffer_take( json, L"\\t", FALSE ))  *(dst++) = '\t';
        else if (json_buffer_take( json, L"\\u", FALSE ))
        {
            for (int i = 0; i < 4; i++)
            {
                if (!(chr = json_buffer_next( json, valid_hex_chars )))
                {
                    free( buf );
                    return WEB_E_INVALID_JSON_STRING;
                }

                *dst <<= 4;
                if (chr >= 'A') *dst |= (chr & 0x7) + 9;
                else *dst |= chr & 0xf;
            }
            dst++;
        }
        else if (*json->str >= ' ' && *json->str != '\\')
        {
            *(dst++) = *(json->str++);
            json->len--;
        }
        else
        {
            free( buf );
            return WEB_E_INVALID_JSON_STRING;
        }
    }

    hr = WindowsCreateString( buf, dst - buf, output );
    free( buf );
    return hr;
}

static HRESULT parse_json_value( struct json_buffer *json, IJsonValue **value );

static HRESULT parse_json_array( struct json_buffer *json, IJsonArray **value )
{
    IJsonArray *array;
    IJsonValue *child;
    HRESULT hr;

    if (FAILED(hr = IActivationFactory_ActivateInstance( json_array_factory, (IInspectable **)&array ))) return hr;

    json_buffer_take( json, L"", TRUE );
    while (json->len && *json->str != ']')
    {
        if (FAILED(hr = parse_json_value( json, &child ))) break;
        hr = json_array_push( array, child );
        IJsonValue_Release( child );
        if (FAILED(hr) || !json_buffer_take( json, L",", TRUE )) break;
        if (json_buffer_take( json, L"]", TRUE ))
        {
            hr = WEB_E_INVALID_JSON_STRING;
            break;
        }
    }

    if (FAILED(hr)) IJsonArray_Release( array );
    else *value = array;
    return hr;
}

static HRESULT parse_json_key_value( struct json_buffer *json, HSTRING *key, IJsonValue **value )
{
    HSTRING name;
    HRESULT hr;

    if (!json_buffer_take( json, L"\"", TRUE )) return WEB_E_INVALID_JSON_STRING;
    if (FAILED(hr = parse_json_string( json, &name ))) return hr;

    if (!json_buffer_take( json, L"\"", FALSE )) hr = WEB_E_INVALID_JSON_STRING;
    else if (!json_buffer_take( json, L":", TRUE )) hr = WEB_E_INVALID_JSON_STRING;
    else hr = parse_json_value( json, value );

    if (FAILED(hr)) WindowsDeleteString( name );
    else *key = name;
    return hr;
}

static HRESULT parse_json_object( struct json_buffer *json, IJsonObject **value )
{
    IJsonObject *object;
    HRESULT hr;

    if (FAILED(hr = IActivationFactory_ActivateInstance( json_object_factory, (IInspectable**)&object ))) return hr;

    json_buffer_take( json, L"", TRUE );
    while (json->len && *json->str != '}')
    {
        IJsonValue *value;
        HSTRING key;

        if (FAILED(hr = parse_json_key_value( json, &key, &value ))) break;
        hr = IJsonObject_SetNamedValue( object, key, value );
        WindowsDeleteString( key );
        IJsonValue_Release( value );
        if (FAILED(hr) || !json_buffer_take( json, L",", TRUE )) break;
        if (json_buffer_take( json, L"}", TRUE ))
        {
            hr = WEB_E_INVALID_JSON_STRING;
            break;
        }
    }

    if (FAILED(hr)) IJsonObject_Release( object );
    else *value = object;
    return hr;
}

static BOOL json_number_digit( WCHAR ch )
{
    return ch >= '0' && ch <= '9';
}

static HRESULT parse_json_number( struct json_buffer *json, double *value )
{
    UINT32 length = 0, digits;
    WCHAR *token, *end;
    _locale_t locale;
    double result;
    int error;
    HRESULT hr = S_OK;

    /* Recognize RFC 8259 number syntax within the explicit HSTRING length.
     * The CRT accepts additional spellings and must not select the token. */
    if (length < json->len && json->str[length] == '-') ++length;
    if (length == json->len) return WEB_E_INVALID_JSON_STRING;
    if (json->str[length] == '0') ++length;
    else
    {
        if (json->str[length] < '1' || json->str[length] > '9') return WEB_E_INVALID_JSON_STRING;
        do { ++length; } while (length < json->len && json_number_digit( json->str[length] ));
    }
    if (length < json->len && json->str[length] == '.')
    {
        digits = ++length;
        while (length < json->len && json_number_digit( json->str[length] )) ++length;
        if (length == digits) return WEB_E_INVALID_JSON_STRING;
    }
    if (length < json->len && (json->str[length] == 'e' || json->str[length] == 'E'))
    {
        ++length;
        if (length < json->len && (json->str[length] == '+' || json->str[length] == '-')) ++length;
        digits = length;
        while (length < json->len && json_number_digit( json->str[length] )) ++length;
        if (length == digits) return WEB_E_INVALID_JSON_STRING;
    }
    if (length < json->len && (!json->str[length] || !wcschr( L" \t\n\r,]}", json->str[length] )))
        return WEB_E_INVALID_JSON_STRING;

    if ((SIZE_T)length > (SIZE_T)-1 / sizeof(*token) - 1) return E_OUTOFMEMORY;
    if (!(token = malloc( ((SIZE_T)length + 1) * sizeof(*token) ))) return E_OUTOFMEMORY;
    memcpy( token, json->str, (SIZE_T)length * sizeof(*token) );
    token[length] = 0;
    if (!(locale = _create_locale( LC_NUMERIC, "C" ))) { free( token ); return E_OUTOFMEMORY; }
    errno = 0;
    result = _wcstod_l( token, &end, locale );
    error = errno;
    /* Provisional Wine error classification, not native HRESULT parity.
     * Preserve conversion errors (including underflow); do not publish a
     * nonfinite, partially converted, or failed numeric result. */
    if (end != token + length || error || !isfinite(result)) hr = WEB_E_INVALID_JSON_NUMBER;
    _free_locale( locale );
    free( token );
    if (FAILED(hr)) return hr;

    json->str += length;
    json->len -= length;
    *value = result;
    return S_OK;
}

static HRESULT parse_json_value( struct json_buffer *json, IJsonValue **value )
{
    struct json_value *impl;
    HRESULT hr = S_OK;

    if (!(impl = calloc( 1, sizeof( *impl ) ))) return E_OUTOFMEMORY;
    impl->IJsonValue_iface.lpVtbl = &json_value_vtbl;
    impl->ref = 1;

    if (json_buffer_take( json, L"null", TRUE ))
    {
        impl->json_value_type = JsonValueType_Null;
    }
    else if (json_buffer_take( json, L"true", TRUE ))
    {
        impl->boolean_value = TRUE;
        impl->json_value_type = JsonValueType_Boolean;
    }
    else if (json_buffer_take( json, L"false", TRUE ))
    {
        impl->boolean_value = FALSE;
        impl->json_value_type = JsonValueType_Boolean;
    }
    else if (json_buffer_take( json, L"\"", TRUE ))
    {
        if (SUCCEEDED(hr = parse_json_string( json, &impl->string_value )))
        {
            impl->json_value_type = JsonValueType_String;
            if (!json_buffer_take( json, L"\"", FALSE )) hr = WEB_E_INVALID_JSON_STRING;
        }
    }
    else if (json_buffer_take( json, L"[", TRUE ))
    {
        if (SUCCEEDED(hr = parse_json_array( json, &impl->array_value )))
        {
            impl->json_value_type = JsonValueType_Array;
            if (!json_buffer_take( json, L"]", TRUE )) hr = WEB_E_INVALID_JSON_STRING;
        }
    }
    else if (json_buffer_take( json, L"{", TRUE ))
    {
        if (SUCCEEDED(hr = parse_json_object( json, &impl->object_value )))
        {
            impl->json_value_type = JsonValueType_Object;
            if (!json_buffer_take( json, L"}", TRUE )) hr = WEB_E_INVALID_JSON_STRING;
        }
    }
    else
    {
        if (SUCCEEDED(hr = parse_json_number( json, &impl->number_value )))
            impl->json_value_type = JsonValueType_Number;
    }

    if (FAILED(hr)) IJsonValue_Release( &impl->IJsonValue_iface );
    else *value = &impl->IJsonValue_iface;
    return hr;
}

static HRESULT parse_json( HSTRING string, IJsonValue **value )
{
    IJsonValue *parsed;
    HRESULT hr;
    struct json_buffer json;
    json.str = WindowsGetStringRawBuffer( string, &json.len );

    if (FAILED(hr = parse_json_value( &json, &parsed ))) return hr;
    if (!json_buffer_take( &json, L"", TRUE ) || json.len)
    {
        IJsonValue_Release( parsed );
        return WEB_E_INVALID_JSON_STRING;
    }
    *value = parsed;
    return S_OK;
}

static HRESULT WINAPI json_value_statics_Parse( IJsonValueStatics *iface, HSTRING input, IJsonValue **value )
{
    HRESULT hr;

    TRACE( "iface %p, input %s, value %p\n", iface, debugstr_hstring( input ), value );

    if (!value) return E_POINTER;
    if (!input) return WEB_E_INVALID_JSON_STRING;

    if (SUCCEEDED(hr = parse_json( input, value )))
        TRACE( "created IJsonValue %p.\n", *value );

    return hr;
}

static HRESULT WINAPI json_value_statics_TryParse( IJsonValueStatics *iface, HSTRING input, IJsonValue **result, boolean *succeeded )
{
    FIXME( "iface %p, input %s, result %p, succeeded %p stub!\n", iface, debugstr_hstring( input ), result, succeeded );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_value_statics_CreateBooleanValue( IJsonValueStatics *iface, boolean input, IJsonValue **value )
{
    struct json_value *impl;

    TRACE( "iface %p, input %d, value %p\n", iface, input, value );

    if (!value) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonValue_iface.lpVtbl = &json_value_vtbl;
    impl->ref = 1;
    impl->json_value_type = JsonValueType_Boolean;
    impl->boolean_value = input != FALSE;

    *value = &impl->IJsonValue_iface;
    TRACE( "created IJsonValue %p.\n", *value );
    return S_OK;
}

static HRESULT WINAPI json_value_statics_CreateNumberValue( IJsonValueStatics *iface, DOUBLE input, IJsonValue **value )
{
    struct json_value *impl;

    TRACE( "iface %p, input %f, value %p\n", iface, input, value );

    if (!value) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonValue_iface.lpVtbl = &json_value_vtbl;
    impl->ref = 1;
    impl->json_value_type = JsonValueType_Number;
    impl->number_value = input;

    *value = &impl->IJsonValue_iface;
    TRACE( "created IJsonValue %p.\n", *value );
    return S_OK;
}

static HRESULT WINAPI json_value_statics_CreateStringValue( IJsonValueStatics *iface, HSTRING input, IJsonValue **value )
{
    struct json_value *impl;
    HRESULT hr;

    TRACE( "iface %p, input %s, value %p\n", iface, debugstr_hstring( input ), value );

    if (!value) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonValue_iface.lpVtbl = &json_value_vtbl;
    impl->ref = 1;
    impl->json_value_type = JsonValueType_String;
    if (FAILED(hr = WindowsDuplicateString( input, &impl->string_value )))
    {
        free( impl );
        return hr;
    }

    *value = &impl->IJsonValue_iface;
    TRACE( "created IJsonValue %p.\n", *value );
    return S_OK;
}

static const struct IJsonValueStaticsVtbl json_value_statics_vtbl =
{
    json_value_statics_QueryInterface,
    json_value_statics_AddRef,
    json_value_statics_Release,
    /* IInspectable methods */
    json_value_statics_GetIids,
    json_value_statics_GetRuntimeClassName,
    json_value_statics_GetTrustLevel,
    /* IJsonValueStatics methods */
    json_value_statics_Parse,
    json_value_statics_TryParse,
    json_value_statics_CreateBooleanValue,
    json_value_statics_CreateNumberValue,
    json_value_statics_CreateStringValue,
};

static struct json_value_statics json_value_statics =
{
    {&factory_vtbl},
    {&json_value_statics_vtbl},
    1,
};

IActivationFactory *json_value_factory = &json_value_statics.IActivationFactory_iface;
