/* WinRT Windows.Data.Json.JsonObject Implementation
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
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

struct json_object
{
    IJsonObject IJsonObject_iface;
    IJsonValue IJsonValue_iface;
    IJsonObjectWithDefaultValues IJsonObjectWithDefaultValues_iface;
    LONG ref;
    IMap_HSTRING_IInspectable *members;
};

static inline struct json_object *impl_from_IJsonObject( IJsonObject *iface )
{
    return CONTAINING_RECORD( iface, struct json_object, IJsonObject_iface );
}

static HRESULT WINAPI json_object_QueryInterface( IJsonObject *iface, REFIID iid, void **out )
{
    struct json_object *impl = impl_from_IJsonObject( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IJsonObject ))
    {
        *out = &impl->IJsonObject_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IJsonObjectWithDefaultValues ))
    {
        *out = &impl->IJsonObjectWithDefaultValues_iface;
        IJsonObject_AddRef( iface );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IJsonValue ))
    {
        *out = &impl->IJsonValue_iface;
        IJsonObject_AddRef( iface );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI json_object_AddRef( IJsonObject *iface )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI json_object_Release( IJsonObject *iface )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_HSTRING_IInspectable_Release( impl->members );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI json_object_GetIids( IJsonObject *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_object_GetRuntimeClassName( IJsonObject *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_object_GetTrustLevel( IJsonObject *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_object_GetNamedValue( IJsonObject *iface, HSTRING name, IJsonValue **value )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    boolean exists;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;

    hr = IMap_HSTRING_IInspectable_HasKey( impl->members, name, &exists );
    if (FAILED(hr) || !exists) return WEB_E_JSON_VALUE_NOT_FOUND;

    return IMap_HSTRING_IInspectable_Lookup( impl->members, name, (IInspectable **)value );
}

static HRESULT WINAPI json_object_SetNamedValue( IJsonObject *iface, HSTRING name, IJsonValue *value )
{
    struct json_object *impl = impl_from_IJsonObject( iface );
    boolean dummy;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    return IMap_HSTRING_IInspectable_Insert( impl->members, name, (IInspectable *)value, &dummy );
}

static HRESULT WINAPI json_object_GetNamedObject( IJsonObject *iface, HSTRING name, IJsonObject **value )
{
    IJsonValue *internal_value;
    JsonValueType value_type;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = IJsonObject_GetNamedValue( iface, name, &internal_value )))
        return hr;

    hr = IJsonValue_get_ValueType( internal_value, &value_type );
    if (SUCCEEDED(hr))
        hr = value_type == JsonValueType_Object ? IJsonValue_GetObject( internal_value, value ) : E_ILLEGAL_METHOD_CALL;
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedArray( IJsonObject *iface, HSTRING name, IJsonArray **value )
{
    IJsonValue *internal_value;
    JsonValueType value_type;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = IJsonObject_GetNamedValue( iface, name, &internal_value )))
        return hr;

    hr = IJsonValue_get_ValueType( internal_value, &value_type );
    if (SUCCEEDED(hr))
        hr = value_type == JsonValueType_Array ? IJsonValue_GetArray( internal_value, value ) : E_ILLEGAL_METHOD_CALL;
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedString( IJsonObject *iface, HSTRING name, HSTRING *value )
{
    IJsonValue *internal_value;
    JsonValueType value_type;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = IJsonObject_GetNamedValue( iface, name, &internal_value )))
        return hr;

    hr = IJsonValue_get_ValueType( internal_value, &value_type );
    if (SUCCEEDED(hr))
        hr = value_type == JsonValueType_String ? IJsonValue_GetString( internal_value, value ) : E_ILLEGAL_METHOD_CALL;
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedNumber( IJsonObject *iface, HSTRING name, DOUBLE *value )
{
    IJsonValue *internal_value;
    JsonValueType value_type;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = IJsonObject_GetNamedValue( iface, name, &internal_value )))
        return hr;

    hr = IJsonValue_get_ValueType( internal_value, &value_type );
    if (SUCCEEDED(hr))
        hr = value_type == JsonValueType_Number ? IJsonValue_GetNumber( internal_value, value ) : E_ILLEGAL_METHOD_CALL;
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_GetNamedBoolean( IJsonObject *iface, HSTRING name, boolean *value )
{
    IJsonValue *internal_value;
    JsonValueType value_type;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    if (FAILED(hr = IJsonObject_GetNamedValue( iface, name, &internal_value )))
        return hr;

    hr = IJsonValue_get_ValueType( internal_value, &value_type );
    if (SUCCEEDED(hr))
        hr = value_type == JsonValueType_Boolean ? IJsonValue_GetBoolean( internal_value, value ) : E_ILLEGAL_METHOD_CALL;
    IJsonValue_Release( internal_value );
    return hr;
}

DEFINE_IINSPECTABLE( json_object_defaults, IJsonObjectWithDefaultValues, struct json_object, IJsonObject_iface )

DEFINE_IINSPECTABLE_( json_object_value, IJsonValue, struct json_object, object_impl_from_IJsonValue,
        IJsonValue_iface, &impl->IJsonObject_iface )

static HRESULT WINAPI json_object_value_get_ValueType( IJsonValue *iface, JsonValueType *value )
{
    if (!value) return E_POINTER;
    *value = JsonValueType_Object;
    return S_OK;
}

static HRESULT WINAPI json_object_value_Stringify( IJsonValue *iface, HSTRING *value )
{
    return json_stringify( iface, value );
}

static HRESULT WINAPI json_object_value_GetString( IJsonValue *iface, HSTRING *value )
{
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetNumber( IJsonValue *iface, DOUBLE *value )
{
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetBoolean( IJsonValue *iface, boolean *value )
{
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetArray( IJsonValue *iface, IJsonArray **value )
{
    if (!value) return E_POINTER;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_object_value_GetObject( IJsonValue *iface, IJsonObject **value )
{
    struct json_object *impl = object_impl_from_IJsonValue( iface );

    if (!value) return E_POINTER;
    IJsonObject_AddRef( &impl->IJsonObject_iface );
    *value = &impl->IJsonObject_iface;
    return S_OK;
}

static const struct IJsonValueVtbl json_object_value_vtbl =
{
    json_object_value_QueryInterface,
    json_object_value_AddRef,
    json_object_value_Release,
    json_object_value_GetIids,
    json_object_value_GetRuntimeClassName,
    json_object_value_GetTrustLevel,
    json_object_value_get_ValueType,
    json_object_value_Stringify,
    json_object_value_GetString,
    json_object_value_GetNumber,
    json_object_value_GetBoolean,
    json_object_value_GetArray,
    json_object_value_GetObject,
};

/* Lookup holds the map lock until it has acquired the value reference. Do not
 * split this into HasKey/Lookup, or release the value before converting it. */
static HRESULT json_object_defaults_lookup( IJsonObjectWithDefaultValues *iface, HSTRING name, IJsonValue **value )
{
    struct json_object *impl = impl_from_IJsonObjectWithDefaultValues( iface );
    return IMap_HSTRING_IInspectable_Lookup( impl->members, name, (IInspectable **)value );
}

static HRESULT WINAPI json_object_defaults_GetNamedValueOrDefault( IJsonObjectWithDefaultValues *iface,
        HSTRING name, IJsonValue *default_value, IJsonValue **value )
{
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %p, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    hr = json_object_defaults_lookup( iface, name, value );
    if (hr != E_BOUNDS) return hr;
    if (default_value) IJsonValue_AddRef( default_value );
    *value = default_value;
    return S_OK;
}

static HRESULT WINAPI json_object_defaults_GetNamedObjectOrDefault( IJsonObjectWithDefaultValues *iface,
        HSTRING name, IJsonObject *default_value, IJsonObject **value )
{
    IJsonValue *internal_value;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %p, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    hr = json_object_defaults_lookup( iface, name, &internal_value );
    if (hr == E_BOUNDS)
    {
        if (default_value) IJsonObject_AddRef( default_value );
        *value = default_value;
        return S_OK;
    }
    if (FAILED(hr)) return hr;
    hr = IJsonValue_GetObject( internal_value, value );
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_defaults_GetNamedStringOrDefault( IJsonObjectWithDefaultValues *iface,
        HSTRING name, HSTRING default_value, HSTRING *value )
{
    IJsonValue *internal_value;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %p, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    hr = json_object_defaults_lookup( iface, name, &internal_value );
    if (hr == E_BOUNDS)
    {
        return WindowsDuplicateString( default_value, value );
    }
    if (FAILED(hr)) return hr;
    hr = IJsonValue_GetString( internal_value, value );
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_defaults_GetNamedArrayOrDefault( IJsonObjectWithDefaultValues *iface,
        HSTRING name, IJsonArray *default_value, IJsonArray **value )
{
    IJsonValue *internal_value;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %p, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    hr = json_object_defaults_lookup( iface, name, &internal_value );
    if (hr == E_BOUNDS)
    {
        if (default_value) IJsonArray_AddRef( default_value );
        *value = default_value;
        return S_OK;
    }
    if (FAILED(hr)) return hr;
    hr = IJsonValue_GetArray( internal_value, value );
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_defaults_GetNamedNumberOrDefault( IJsonObjectWithDefaultValues *iface,
        HSTRING name, DOUBLE default_value, DOUBLE *value )
{
    IJsonValue *internal_value;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %g, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    hr = json_object_defaults_lookup( iface, name, &internal_value );
    if (hr == E_BOUNDS)
    {
        *value = default_value;
        return S_OK;
    }
    if (FAILED(hr)) return hr;
    hr = IJsonValue_GetNumber( internal_value, value );
    IJsonValue_Release( internal_value );
    return hr;
}

static HRESULT WINAPI json_object_defaults_GetNamedBooleanOrDefault( IJsonObjectWithDefaultValues *iface,
        HSTRING name, boolean default_value, boolean *value )
{
    IJsonValue *internal_value;
    HRESULT hr;

    TRACE( "iface %p, name %s, default_value %u, value %p.\n", iface, debugstr_hstring( name ), default_value, value );

    if (!value) return E_POINTER;
    hr = json_object_defaults_lookup( iface, name, &internal_value );
    if (hr == E_BOUNDS)
    {
        *value = default_value;
        return S_OK;
    }
    if (FAILED(hr)) return hr;
    hr = IJsonValue_GetBoolean( internal_value, value );
    IJsonValue_Release( internal_value );
    return hr;
}

static const struct IJsonObjectWithDefaultValuesVtbl json_object_defaults_vtbl =
{
    json_object_defaults_QueryInterface,
    json_object_defaults_AddRef,
    json_object_defaults_Release,
    json_object_defaults_GetIids,
    json_object_defaults_GetRuntimeClassName,
    json_object_defaults_GetTrustLevel,
    json_object_defaults_GetNamedValueOrDefault,
    json_object_defaults_GetNamedObjectOrDefault,
    json_object_defaults_GetNamedStringOrDefault,
    json_object_defaults_GetNamedArrayOrDefault,
    json_object_defaults_GetNamedNumberOrDefault,
    json_object_defaults_GetNamedBooleanOrDefault,
};

static const struct IJsonObjectVtbl json_object_vtbl =
{
    json_object_QueryInterface,
    json_object_AddRef,
    json_object_Release,
    /* IInspectable methods */
    json_object_GetIids,
    json_object_GetRuntimeClassName,
    json_object_GetTrustLevel,
    /* IJsonObject methods */
    json_object_GetNamedValue,
    json_object_SetNamedValue,
    json_object_GetNamedObject,
    json_object_GetNamedArray,
    json_object_GetNamedString,
    json_object_GetNamedNumber,
    json_object_GetNamedBoolean,
};

/* HSTRINGs are duplicated before foreign callbacks, and remain owned until
 * sorting/cleanup. Compare UTF-16 code units; only equality affects JSON. */
static int json_compare_keys( HSTRING left, HSTRING right )
{
    UINT32 left_length, right_length, i;
    const WCHAR *a = WindowsGetStringRawBuffer( left, &left_length );
    const WCHAR *b = WindowsGetStringRawBuffer( right, &right_length );

    for (i = 0; i < min( left_length, right_length ); ++i)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    if (left_length == right_length) return 0;
    return left_length < right_length ? -1 : 1;
}

static void json_sift_keys( HSTRING *keys, UINT32 root, UINT32 count )
{
    UINT32 child;
    HSTRING swap;

    /* root < count / 2 guarantees root * 2 + 1 does not overflow. */
    while (root < count / 2)
    {
        child = root * 2 + 1;
        if (child + 1 < count && json_compare_keys( keys[child], keys[child + 1] ) < 0) ++child;
        if (json_compare_keys( keys[root], keys[child] ) >= 0) break;
        swap = keys[root]; keys[root] = keys[child]; keys[child] = swap;
        root = child;
    }
}

static BOOL json_unique_keys( HSTRING *keys, UINT32 count )
{
    UINT32 start, end, i;
    HSTRING swap;

    /* Deterministic in-place heapsort: O(n log n) comparisons even for
     * adversarial keys, no hashing or callback-dependent comparator. */
    for (start = count / 2; start; ) json_sift_keys( keys, --start, count );
    for (end = count; end > 1; )
    {
        --end;
        swap = keys[0]; keys[0] = keys[end]; keys[end] = swap;
        json_sift_keys( keys, 0, end );
    }
    for (i = 1; i < count; ++i) if (!json_compare_keys( keys[i - 1], keys[i] )) return FALSE;
    return TRUE;
}

static HRESULT json_write_foreign_object( struct json_writer *writer, IJsonObject *object )
{
    IMap_HSTRING_IJsonValue *map = NULL;
    IMapView_HSTRING_IJsonValue *view = NULL;
    IIterable_IKeyValuePair_HSTRING_IJsonValue *iterable = NULL;
    IIterator_IKeyValuePair_HSTRING_IJsonValue *iterator = NULL;
    IKeyValuePair_HSTRING_IJsonValue *pair = NULL;
    IJsonValue *value = NULL;
    HSTRING key = NULL, *keys = NULL;
    struct json_path path;
    UINT32 size = ~0u, final_size = ~0u, i, key_count = 0;
    boolean more = FALSE, current = FALSE;
    HRESULT hr;

    if (FAILED(hr = json_write_enter( writer, (IUnknown *)object, &path ))) return hr;
    hr = IJsonObject_QueryInterface( object, &IID_IMap_HSTRING_IJsonValue, (void **)&map );
    if (FAILED(hr)) { map = NULL; goto done; }
    if (!map) { hr = E_FAIL; goto done; }
    hr = IMap_HSTRING_IJsonValue_GetView( map, &view );
    if (FAILED(hr)) { view = NULL; goto done; }
    if (!view) { hr = E_FAIL; goto done; }
    if (FAILED(hr = IMapView_HSTRING_IJsonValue_get_Size( view, &size ))) goto done;
    /* Each nonempty member requires at least 5 units including its separator
     * (empty key, colon, one-digit value), plus one brace. No size ceiling
     * beyond output representability and allocation arithmetic is imposed. */
    if (writer->length > ~0u - 2 || (size && size > (~0u - writer->length - 1) / 5) ||
            (SIZE_T)size > (SIZE_T)-1 / sizeof(*keys))
    { hr = E_OUTOFMEMORY; goto done; }
    if (size && !(keys = calloc( size, sizeof(*keys) ))) { hr = E_OUTOFMEMORY; goto done; }
    hr = IMapView_HSTRING_IJsonValue_QueryInterface( view,
            &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue, (void **)&iterable );
    if (FAILED(hr)) { iterable = NULL; goto done; }
    if (!iterable) { hr = E_FAIL; goto done; }
    hr = IIterable_IKeyValuePair_HSTRING_IJsonValue_First( iterable, &iterator );
    if (FAILED(hr)) { iterator = NULL; goto done; }
    if (!iterator) { hr = E_FAIL; goto done; }
    if (FAILED(hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_HasCurrent( iterator, &more ))) goto done;
    if (FAILED(hr = json_write( writer, L"{", 1 ))) goto done;
    for (i = 0; i < size; ++i)
    {
        if (!more) { hr = E_FAIL; goto done; }
        hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_Current( iterator, &pair );
        if (FAILED(hr)) { pair = NULL; goto done; }
        if (!pair) { hr = E_FAIL; goto done; }
        hr = IKeyValuePair_HSTRING_IJsonValue_get_Key( pair, &key );
        if (FAILED(hr)) { key = NULL; goto done; }
        hr = WindowsDuplicateString( key, &keys[i] );
        WindowsDeleteString( key ); key = NULL;
        if (FAILED(hr)) { keys[i] = NULL; goto done; }
        ++key_count;
        hr = IKeyValuePair_HSTRING_IJsonValue_get_Value( pair, &value );
        if (FAILED(hr)) { value = NULL; goto done; }
        if (!value) { hr = E_FAIL; goto done; }
        if (i && FAILED(hr = json_write( writer, L",", 1 ))) goto done;
        if (FAILED(hr = json_write_string( writer, keys[i] ))) goto done;
        if (FAILED(hr = json_write( writer, L":", 1 ))) goto done;
        hr = json_write_value( writer, value );
        IJsonValue_Release( value ); value = NULL;
        IKeyValuePair_HSTRING_IJsonValue_Release( pair ); pair = NULL;
        if (FAILED(hr)) goto done;
        more = current = FALSE;
        if (FAILED(hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_MoveNext( iterator, &more ))) goto done;
        if (FAILED(hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_HasCurrent( iterator, &current ))) goto done;
        if (!!current != !!more) { hr = E_FAIL; goto done; }
    }
    /* An endless iterator cannot extend the captured size. A mutable view may
     * report invalidation here; propagate it rather than retrying. Equal sizes
     * alone do not establish an arbitrary foreign implementation's atomicity. */
    if (more) { hr = E_FAIL; goto done; }
    if (!json_unique_keys( keys, key_count )) { hr = E_FAIL; goto done; }
    if (FAILED(hr = IMapView_HSTRING_IJsonValue_get_Size( view, &final_size ))) goto done;
    if (final_size != size) { hr = E_FAIL; goto done; }
    hr = json_write( writer, L"}", 1 );
done:
    if (value) IJsonValue_Release( value );
    WindowsDeleteString( key );
    for (i = 0; i < key_count; ++i) WindowsDeleteString( keys[i] );
    free( keys );
    if (pair) IKeyValuePair_HSTRING_IJsonValue_Release( pair );
    if (iterator) IIterator_IKeyValuePair_HSTRING_IJsonValue_Release( iterator );
    if (iterable) IIterable_IKeyValuePair_HSTRING_IJsonValue_Release( iterable );
    if (view) IMapView_HSTRING_IJsonValue_Release( view );
    if (map) IMap_HSTRING_IJsonValue_Release( map );
    json_write_leave( writer, &path );
    return hr;
}

HRESULT json_write_object( struct json_writer *writer, IJsonObject *object )
{
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable = NULL;
    IIterator_IKeyValuePair_HSTRING_IInspectable *iterator = NULL;
    IMapView_HSTRING_IInspectable *view = NULL;
    IKeyValuePair_HSTRING_IInspectable *pair;
    struct json_object *impl;
    struct json_path path;
    IInspectable *inspectable;
    IJsonValue *value;
    HSTRING key;
    boolean more;
    UINT32 size;
    HRESULT hr;
    BOOL first = TRUE;

    /* Never interpret a foreign object's storage as our private struct. */
    if (object->lpVtbl != &json_object_vtbl) return json_write_foreign_object( writer, object );
    impl = impl_from_IJsonObject( object );
    if (FAILED(hr = json_write_enter( writer, (IUnknown *)object, &path ))) return hr;
    if (FAILED(hr = IMap_HSTRING_IInspectable_GetView( impl->members, &view ))) goto done;
    if (FAILED(hr = IMapView_HSTRING_IInspectable_QueryInterface( view,
            &IID_IIterable_IKeyValuePair_HSTRING_IInspectable, (void **)&iterable ))) goto done;
    if (FAILED(hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator ))) goto done;
    if (FAILED(hr = json_write( writer, L"{", 1 ))) goto done;
    if (FAILED(hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &more ))) goto done;
    while (more)
    {
        pair = NULL; inspectable = NULL; value = NULL; key = NULL;
        hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &pair );
        if (SUCCEEDED(hr)) hr = IKeyValuePair_HSTRING_IInspectable_get_Key( pair, &key );
        if (SUCCEEDED(hr)) hr = IKeyValuePair_HSTRING_IInspectable_get_Value( pair, &inspectable );
        if (SUCCEEDED(hr)) hr = inspectable ? IInspectable_QueryInterface( inspectable,
                &IID_IJsonValue, (void **)&value ) : E_NOTIMPL;
        if (SUCCEEDED(hr) && !first) hr = json_write( writer, L",", 1 );
        if (SUCCEEDED(hr)) hr = json_write_string( writer, key );
        if (SUCCEEDED(hr)) hr = json_write( writer, L":", 1 );
        if (SUCCEEDED(hr)) hr = json_write_value( writer, value );
        if (value) IJsonValue_Release( value );
        if (inspectable) IInspectable_Release( inspectable );
        WindowsDeleteString( key );
        if (pair) IKeyValuePair_HSTRING_IInspectable_Release( pair );
        if (FAILED(hr)) goto done;
        first = FALSE;
        /* Includes changes made by value getters and reference callbacks. */
        if (FAILED(hr = IIterator_IKeyValuePair_HSTRING_IInspectable_MoveNext( iterator, &more ))) goto done;
    }
    /* The snapshot serial is authoritative even for an empty object. */
    hr = IMapView_HSTRING_IInspectable_get_Size( view, &size );
    if (SUCCEEDED(hr)) hr = json_write( writer, L"}", 1 );
done:
    if (iterator) IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
    if (iterable) IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    if (view) IMapView_HSTRING_IInspectable_Release( view );
    json_write_leave( writer, &path );
    return hr;
}

struct json_object_statics
{
    IActivationFactory IActivationFactory_iface;
    IJsonObjectStatics IJsonObjectStatics_iface;
    LONG ref;
};

static inline struct json_object_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct json_object_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct json_object_statics *impl = impl_from_IActivationFactory( iface );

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

    if (IsEqualGUID( iid, &IID_IJsonObjectStatics ))
    {
        *out = &impl->IJsonObjectStatics_iface;
        IJsonObjectStatics_AddRef( &impl->IJsonObjectStatics_iface );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct json_object_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct json_object_statics *impl = impl_from_IActivationFactory( iface );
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
    IPropertySet *property_set;
    HSTRING property_set_class;
    struct json_object *impl;
    HSTRING_HEADER header;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonObject_iface.lpVtbl = &json_object_vtbl;
    impl->IJsonValue_iface.lpVtbl = &json_object_value_vtbl;
    impl->IJsonObjectWithDefaultValues_iface.lpVtbl = &json_object_defaults_vtbl;
    impl->ref = 1;

    WindowsCreateStringReference( RuntimeClass_Windows_Foundation_Collections_PropertySet, wcslen( RuntimeClass_Windows_Foundation_Collections_PropertySet ),
                                  &header, &property_set_class );
    if (FAILED(hr = RoActivateInstance( property_set_class, (IInspectable **)&property_set ))) goto failed;

    hr = IPropertySet_QueryInterface( property_set, &IID_IMap_HSTRING_IInspectable, (void **)&impl->members );
    IPropertySet_Release( property_set );
    if (FAILED(hr)) goto failed;

    *instance = (IInspectable *)&impl->IJsonObject_iface;
    return S_OK;

failed:
    free( impl );
    return hr;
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

DEFINE_IINSPECTABLE( json_object_statics, IJsonObjectStatics, struct json_object_statics, IActivationFactory_iface )

static HRESULT WINAPI json_object_statics_Parse( IJsonObjectStatics *iface, HSTRING input, IJsonObject **value )
{
    IJsonValueStatics *statics;
    IJsonValue *parsed = NULL;
    JsonValueType type;
    HRESULT hr;

    TRACE( "iface %p, input %s, value %p.\n", iface, debugstr_hstring( input ), value );

    /* Safe Wine failure policy; native output mutation is not yet qualified. */
    if (!value) return E_POINTER;
    *value = NULL;
    hr = IActivationFactory_QueryInterface( json_value_factory, &IID_IJsonValueStatics, (void **)&statics );
    if (FAILED(hr)) return hr;
    hr = IJsonValueStatics_Parse( statics, input, &parsed );
    IJsonValueStatics_Release( statics );
    if (FAILED(hr)) return hr;

    hr = IJsonValue_get_ValueType( parsed, &type );
    if (SUCCEEDED(hr))
        hr = type == JsonValueType_Object ? IJsonValue_GetObject( parsed, value ) : WEB_E_INVALID_JSON_STRING;
    /* GetObject acquires the returned object's reference before this release. */
    IJsonValue_Release( parsed );
    return hr;
}

static HRESULT WINAPI json_object_statics_TryParse( IJsonObjectStatics *iface, HSTRING input,
        IJsonObject **result, boolean *succeeded )
{
    FIXME( "iface %p, input %s, result %p, succeeded %p stub!\n", iface, debugstr_hstring( input ), result, succeeded );
    /* Failure-result object semantics remain unqualified. */
    return E_NOTIMPL;
}

static const struct IJsonObjectStaticsVtbl json_object_statics_vtbl =
{
    json_object_statics_QueryInterface,
    json_object_statics_AddRef,
    json_object_statics_Release,
    json_object_statics_GetIids,
    json_object_statics_GetRuntimeClassName,
    json_object_statics_GetTrustLevel,
    json_object_statics_Parse,
    json_object_statics_TryParse,
};

static struct json_object_statics json_object_statics =
{
    {&factory_vtbl},
    {&json_object_statics_vtbl},
    1,
};

IActivationFactory *json_object_factory = &json_object_statics.IActivationFactory_iface;
