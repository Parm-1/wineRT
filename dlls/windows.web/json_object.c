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
