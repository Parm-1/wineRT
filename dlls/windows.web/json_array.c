/* WinRT Windows.Data.Json.JsonArray Implementation
 *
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

struct json_array
{
    IJsonArray IJsonArray_iface;
    IJsonValue IJsonValue_iface;
    LONG ref;
    IJsonValue **elements;
    ULONG capacity;
    ULONG length;
};

static inline struct json_array *impl_from_IJsonArray( IJsonArray *iface )
{
    return CONTAINING_RECORD( iface, struct json_array, IJsonArray_iface );
}

HRESULT json_array_push( IJsonArray *iface, IJsonValue *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (impl->length == impl->capacity)
    {
        UINT32 capacity = max( 32, impl->capacity * 3 / 2 );
        IJsonValue **new = impl->elements;
        if (!(new = realloc( new, capacity * sizeof(*new) ))) return E_OUTOFMEMORY;
        impl->elements = new;
        impl->capacity = capacity;
    }

    impl->elements[impl->length++] = value;
    IJsonValue_AddRef( value );
    return S_OK;
}

static HRESULT WINAPI json_array_QueryInterface( IJsonArray *iface, REFIID iid, void **out )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IJsonArray ))
    {
        *out = &impl->IJsonArray_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IJsonValue ))
    {
        *out = &impl->IJsonValue_iface;
        IJsonArray_AddRef( iface );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI json_array_AddRef( IJsonArray *iface )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI json_array_Release( IJsonArray *iface )
{
    struct json_array *impl = impl_from_IJsonArray( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        for (UINT32 i = 0; i < impl->length; i++)
            IJsonValue_Release( impl->elements[i] );

        free( impl->elements );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI json_array_GetIids( IJsonArray *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_array_GetRuntimeClassName( IJsonArray *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_array_GetTrustLevel( IJsonArray *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI json_array_GetObjectAt( IJsonArray *iface, UINT32 index, IJsonObject **value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (index >= impl->length) return E_BOUNDS;

    return IJsonValue_GetObject( impl->elements[index], value );
}

static HRESULT WINAPI json_array_GetArrayAt( IJsonArray *iface, UINT32 index, IJsonArray **value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (index >= impl->length) return E_BOUNDS;

    return IJsonValue_GetArray( impl->elements[index], value );
}

static HRESULT WINAPI json_array_GetStringAt( IJsonArray *iface, UINT32 index, HSTRING *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (index >= impl->length) return E_BOUNDS;

    return IJsonValue_GetString( impl->elements[index], value );
}

static HRESULT WINAPI json_array_GetNumberAt( IJsonArray *iface, UINT32 index, DOUBLE *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (index >= impl->length) return E_BOUNDS;

    return IJsonValue_GetNumber( impl->elements[index], value );
}

static HRESULT WINAPI json_array_GetBooleanAt( IJsonArray *iface, UINT32 index, boolean *value )
{
    struct json_array *impl = impl_from_IJsonArray( iface );

    TRACE( "iface %p, index %u, value %p\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    if (index >= impl->length) return E_BOUNDS;

    return IJsonValue_GetBoolean( impl->elements[index], value );
}

static const struct IJsonArrayVtbl json_array_vtbl =
{
    json_array_QueryInterface,
    json_array_AddRef,
    json_array_Release,
    /* IInspectable methods */
    json_array_GetIids,
    json_array_GetRuntimeClassName,
    json_array_GetTrustLevel,
    /* IJsonArray methods */
    json_array_GetObjectAt,
    json_array_GetArrayAt,
    json_array_GetStringAt,
    json_array_GetNumberAt,
    json_array_GetBooleanAt,
};

/* Match the existing object value interface. Native wrong-type/null-output
 * semantics have not been qualified. */
DEFINE_IINSPECTABLE_( json_array_value, IJsonValue, struct json_array, array_impl_from_IJsonValue,
        IJsonValue_iface, &impl->IJsonArray_iface )

static HRESULT WINAPI json_array_value_get_ValueType( IJsonValue *iface, JsonValueType *value )
{
    if (!value) return E_POINTER;
    *value = JsonValueType_Array;
    return S_OK;
}

static HRESULT WINAPI json_array_value_Stringify( IJsonValue *iface, HSTRING *value )
{
    return json_stringify( iface, value );
}

static HRESULT WINAPI json_array_value_GetString( IJsonValue *iface, HSTRING *value )
{
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_array_value_GetNumber( IJsonValue *iface, DOUBLE *value )
{
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_array_value_GetBoolean( IJsonValue *iface, boolean *value )
{
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI json_array_value_GetArray( IJsonValue *iface, IJsonArray **value )
{
    struct json_array *impl = array_impl_from_IJsonValue( iface );

    if (!value) return E_POINTER;
    IJsonArray_AddRef( &impl->IJsonArray_iface );
    *value = &impl->IJsonArray_iface;
    return S_OK;
}

static HRESULT WINAPI json_array_value_GetObject( IJsonValue *iface, IJsonObject **value )
{
    if (!value) return E_POINTER;
    return E_ILLEGAL_METHOD_CALL;
}

static const struct IJsonValueVtbl json_array_value_vtbl =
{
    json_array_value_QueryInterface,
    json_array_value_AddRef,
    json_array_value_Release,
    json_array_value_GetIids,
    json_array_value_GetRuntimeClassName,
    json_array_value_GetTrustLevel,
    json_array_value_get_ValueType,
    json_array_value_Stringify,
    json_array_value_GetString,
    json_array_value_GetNumber,
    json_array_value_GetBoolean,
    json_array_value_GetArray,
    json_array_value_GetObject,
};

static HRESULT json_write_foreign_array( struct json_writer *writer, IJsonArray *array )
{
    IVector_IJsonValue *vector = NULL;
    IVectorView_IJsonValue *view = NULL;
    IJsonValue *value = NULL;
    struct json_path path;
    UINT32 size = ~0u, final_size = ~0u, i;
    HRESULT hr;

    if (FAILED(hr = json_write_enter( writer, (IUnknown *)array, &path ))) return hr;
    hr = IJsonArray_QueryInterface( array, &IID_IVector_IJsonValue, (void **)&vector );
    if (FAILED(hr)) { vector = NULL; goto done; }
    if (!vector) { hr = E_FAIL; goto done; }
    hr = IVector_IJsonValue_GetView( vector, &view );
    if (FAILED(hr)) { view = NULL; goto done; }
    if (!view) { hr = E_FAIL; goto done; }
    if (FAILED(hr = IVectorView_IJsonValue_get_Size( view, &size ))) goto done;
    /* A nonempty array needs at least 2 * size + 1 UTF-16 units. This
     * rejects only outputs that cannot fit the writer's UINT32 length. */
    if (writer->length > ~0u - 2 || (size && size > (~0u - writer->length - 1) / 2))
    { hr = E_OUTOFMEMORY; goto done; }
    if (FAILED(hr = json_write( writer, L"[", 1 ))) goto done;
    for (i = 0; i < size; ++i)
    {
        hr = IVectorView_IJsonValue_GetAt( view, i, &value );
        if (FAILED(hr)) { value = NULL; goto done; }
        if (!value) { hr = E_FAIL; goto done; }
        if (i) hr = json_write( writer, L",", 1 );
        if (SUCCEEDED(hr)) hr = json_write_value( writer, value );
        IJsonValue_Release( value ); value = NULL;
        if (FAILED(hr)) goto done;
    }
    /* GetAt is bounded by the captured size. GetView/Size errors, including
     * E_CHANGED_STATE, are retained; equal sizes do not prove atomicity. */
    if (FAILED(hr = IVectorView_IJsonValue_get_Size( view, &final_size ))) goto done;
    if (final_size != size) { hr = E_FAIL; goto done; }
    hr = json_write( writer, L"]", 1 );
done:
    if (value) IJsonValue_Release( value );
    if (view) IVectorView_IJsonValue_Release( view );
    if (vector) IVector_IJsonValue_Release( vector );
    json_write_leave( writer, &path );
    return hr;
}

HRESULT json_write_array( struct json_writer *writer, IJsonArray *array )
{
    struct json_array *impl;
    struct json_path path;
    UINT32 i;
    HRESULT hr;

    /* Parsed arrays are only populated before publication. Foreign arrays
     * expose their elements through their typed public vector view. */
    if (array->lpVtbl != &json_array_vtbl) return json_write_foreign_array( writer, array );
    impl = impl_from_IJsonArray( array );
    if (FAILED(hr = json_write_enter( writer, (IUnknown *)array, &path ))) return hr;
    hr = json_write( writer, L"[", 1 );
    for (i = 0; SUCCEEDED(hr) && i < impl->length; ++i)
    {
        if (i) hr = json_write( writer, L",", 1 );
        if (SUCCEEDED(hr)) hr = json_write_value( writer, impl->elements[i] );
    }
    if (SUCCEEDED(hr)) hr = json_write( writer, L"]", 1 );
    json_write_leave( writer, &path );
    return hr;
}

struct json_array_statics
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct json_array_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct json_array_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct json_array_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct json_array_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct json_array_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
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
    struct json_array *impl;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IJsonArray_iface.lpVtbl = &json_array_vtbl;
    impl->IJsonValue_iface.lpVtbl = &json_array_value_vtbl;
    impl->ref = 1;

    *instance = (IInspectable *)&impl->IJsonArray_iface;
    return S_OK;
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

static struct json_array_statics json_array_statics =
{
    {&factory_vtbl},
    1,
};

IActivationFactory *json_array_factory = &json_array_statics.IActivationFactory_iface;
