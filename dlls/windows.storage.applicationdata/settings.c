/* WinRT ApplicationData local settings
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
#include "objbase.h"
#include "roapi.h"
#include "sddl.h"
#include "winreg.h"
#include "winternl.h"
#include "wine/appmodel.h"

#define SETTING_NAME_MAX 255
#define ENCODED_NAME_MAX (SETTING_NAME_MAX * 4)
#define SETTING_DATA_MAX (8 * 1024)

/* Keep the registry record format stable across both store versions.
 * Derive the payload length from the registry value size. */
enum setting_type
{
    SETTING_BOOLEAN = 1,
    SETTING_STRING,
    SETTING_UINT32,
    SETTING_DATETIME,
};

struct setting_record
{
    DWORD type;
    union
    {
        BYTE boolean_value;
        UINT32 uint32_value;
        WCHAR string_value[SETTING_DATA_MAX / sizeof(WCHAR)];
        /* Use bytes so the 64-bit value does not realign the registry record. */
        BYTE datetime_value[sizeof(DateTime)];
    } data;
};

C_ASSERT( offsetof(struct setting_record, data) == sizeof(DWORD) );

struct settings_values
{
    IPropertySet IPropertySet_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IObservableMap_HSTRING_IInspectable IObservableMap_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    LONG ref;
    HKEY key;
    HANDLE mutex;
};

struct settings_container
{
    IApplicationDataContainer IApplicationDataContainer_iface;
    LONG ref;
    HSTRING name;
    IPropertySet *values;
};

HRESULT settings_get_iids( ULONG *count, IID **iids, const IID *const *supported, ULONG size )
{
    IID *result;
    ULONG i;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(result = CoTaskMemAlloc( size * sizeof(*result) ))) return E_OUTOFMEMORY;
    for (i = 0; i < size; ++i) result[i] = *supported[i];
    *count = size;
    *iids = result;
    return S_OK;
}

static void encode_name_unit( WCHAR ch, WCHAR *name )
{
    static const WCHAR digits[] = L"0123456789abcdef";

    ch = RtlUpcaseUnicodeChar( ch );
    name[0] = digits[ch >> 12];
    name[1] = digits[(ch >> 8) & 0xf];
    name[2] = digits[(ch >> 4) & 0xf];
    name[3] = digits[ch & 0xf];
}

/* Fold with the ordinal case table before encoding the code units. */
static HRESULT encode_name( HSTRING key, WCHAR name[ENCODED_NAME_MAX + 1] )
{
    UINT32 length, i;
    const WCHAR *text = WindowsGetStringRawBuffer( key, &length );

    if (!length || length > SETTING_NAME_MAX) return E_INVALIDARG;
    for (i = 0; i < length; ++i)
    {
        if (!text[i]) return E_INVALIDARG;
        encode_name_unit( text[i], name + 4 * i );
    }
    name[4 * length] = 0;
    return S_OK;
}

static HRESULT encode_value( IInspectable *value, struct setting_record *record, DWORD *size )
{
    IPropertyValue *property;
    PropertyType type;
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    hr = IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&property );
    if (hr == E_NOINTERFACE) return E_INVALIDARG;
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = IPropertyValue_get_Type( property, &type )))
    {
        if (type == PropertyType_Boolean)
        {
            boolean value;

            if (SUCCEEDED(hr = IPropertyValue_GetBoolean( property, &value )))
            {
                record->type = SETTING_BOOLEAN;
                record->data.boolean_value = !!value;
                *size = offsetof(struct setting_record, data) + sizeof(BYTE);
            }
        }
        else if (type == PropertyType_UInt32)
        {
            if (SUCCEEDED(hr = IPropertyValue_GetUInt32( property, &record->data.uint32_value )))
            {
                record->type = SETTING_UINT32;
                *size = offsetof(struct setting_record, data) + sizeof(record->data.uint32_value);
            }
        }
        else if (type == PropertyType_DateTime)
        {
            DateTime value;

            if (SUCCEEDED(hr = IPropertyValue_GetDateTime( property, &value )))
            {
                record->type = SETTING_DATETIME;
                memcpy( record->data.datetime_value, &value, sizeof(value) );
                *size = offsetof(struct setting_record, data) + sizeof(value);
            }
        }
        else if (type == PropertyType_String)
        {
            HSTRING value;

            if (SUCCEEDED(hr = IPropertyValue_GetString( property, &value )))
            {
                UINT32 length;
                const WCHAR *text = WindowsGetStringRawBuffer( value, &length );

                if (length > ARRAY_SIZE(record->data.string_value)) hr = E_INVALIDARG;
                else
                {
                    record->type = SETTING_STRING;
                    memcpy( record->data.string_value, text, length * sizeof(WCHAR) );
                    *size = offsetof(struct setting_record, data) + length * sizeof(WCHAR);
                }
                WindowsDeleteString( value );
            }
        }
        else hr = E_NOTIMPL;
    }
    IPropertyValue_Release( property );
    return hr;
}

static BOOL valid_record( const struct setting_record *record, DWORD type, DWORD bytes )
{
    if (type != REG_BINARY || bytes < offsetof(struct setting_record, data)) return FALSE;
    bytes -= offsetof(struct setting_record, data);
    if (record->type == SETTING_BOOLEAN) return bytes == sizeof(BYTE) && record->data.boolean_value <= 1;
    if (record->type == SETTING_UINT32) return bytes == sizeof(record->data.uint32_value);
    if (record->type == SETTING_DATETIME) return bytes == sizeof(record->data.datetime_value);
    return record->type == SETTING_STRING && !(bytes % sizeof(WCHAR)) && bytes <= SETTING_DATA_MAX;
}

static HRESULT read_value( HKEY key, const WCHAR *name, struct setting_record *record, DWORD *size )
{
    DWORD bytes = sizeof(*record), type;
    LONG status;

    status = RegQueryValueExW( key, name, NULL, &type, (BYTE *)record, &bytes );
    if (status == ERROR_FILE_NOT_FOUND) return E_BOUNDS;
    if (status == ERROR_MORE_DATA) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (status) return HRESULT_FROM_WIN32( status );
    if (!valid_record( record, type, bytes )) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    *size = bytes - offsetof(struct setting_record, data);
    return S_OK;
}

static HRESULT box_value( const struct setting_record *record, DWORD size, IInspectable **result )
{
    const WCHAR *class_name = RuntimeClass_Windows_Foundation_PropertyValue;
    IPropertyValueStatics *statics;
    HSTRING_HEADER header;
    HSTRING clsid, text;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateStringReference( class_name, wcslen(class_name), &header, &clsid ))) return hr;
    if (FAILED(hr = RoGetActivationFactory( clsid, &IID_IPropertyValueStatics, (void **)&statics ))) return hr;
    if (record->type == SETTING_BOOLEAN)
        hr = IPropertyValueStatics_CreateBoolean( statics, record->data.boolean_value, result );
    else if (record->type == SETTING_UINT32)
        hr = IPropertyValueStatics_CreateUInt32( statics, record->data.uint32_value, result );
    else if (record->type == SETTING_DATETIME)
    {
        DateTime value;

        memcpy( &value, record->data.datetime_value, sizeof(value) );
        hr = IPropertyValueStatics_CreateDateTime( statics, value, result );
    }
    else if (SUCCEEDED(hr = WindowsCreateString( record->data.string_value, size / sizeof(WCHAR), &text )))
    {
        hr = IPropertyValueStatics_CreateString( statics, text, result );
        WindowsDeleteString( text );
    }
    IPropertyValueStatics_Release( statics );
    return hr;
}

/* A single registry operation publishes the entire value, so even an
 * abandoned lock leaves either the previous or the new complete record. */
static HRESULT lock_values( HANDLE mutex )
{
    DWORD wait = WaitForSingleObject( mutex, INFINITE );

    if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) return S_OK;
    return HRESULT_FROM_WIN32( wait == WAIT_FAILED ? GetLastError() : ERROR_GEN_FAILURE );
}

static inline struct settings_values *impl_from_IPropertySet( IPropertySet *iface )
{
    return CONTAINING_RECORD( iface, struct settings_values, IPropertySet_iface );
}

static HRESULT WINAPI values_QueryInterface( IPropertySet *iface, REFIID iid, void **out )
{
    struct settings_values *impl = impl_from_IPropertySet( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IPropertySet ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IMap_HSTRING_IInspectable ))
        *out = &impl->IMap_HSTRING_IInspectable_iface;
    else if (IsEqualGUID( iid, &IID_IObservableMap_HSTRING_IInspectable ))
        *out = &impl->IObservableMap_HSTRING_IInspectable_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable ))
        *out = &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    else return E_NOINTERFACE;

    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI values_AddRef( IPropertySet *iface )
{
    struct settings_values *impl = impl_from_IPropertySet( iface );

    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI values_Release( IPropertySet *iface )
{
    struct settings_values *impl = impl_from_IPropertySet( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        RegCloseKey( impl->key );
        CloseHandle( impl->mutex );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI values_GetIids( IPropertySet *iface, ULONG *count, IID **iids )
{
    static const IID *const supported[] =
    {
        &IID_IPropertySet,
        &IID_IMap_HSTRING_IInspectable,
        &IID_IObservableMap_HSTRING_IInspectable,
        &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
    };

    return settings_get_iids( count, iids, supported, ARRAY_SIZE(supported) );
}

static HRESULT WINAPI values_GetRuntimeClassName( IPropertySet *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI values_GetTrustLevel( IPropertySet *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

static const IPropertySetVtbl values_vtbl =
{
    values_QueryInterface,
    values_AddRef,
    values_Release,
    values_GetIids,
    values_GetRuntimeClassName,
    values_GetTrustLevel,
};

DEFINE_IINSPECTABLE( map, IMap_HSTRING_IInspectable, struct settings_values, IPropertySet_iface )

static HRESULT WINAPI map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **result )
{
    struct settings_values *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    WCHAR name[ENCODED_NAME_MAX + 1];
    struct setting_record record;
    DWORD size;
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = NULL;
    if (FAILED(hr = encode_name( key, name ))) return hr;
    if (FAILED(hr = read_value( impl->key, name, &record, &size ))) return hr;
    return box_value( &record, size, result );
}

static HRESULT WINAPI map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct settings_values *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    DWORD count;
    LONG status;

    if (!size) return E_POINTER;
    *size = 0;
    status = RegQueryInfoKeyW( impl->key, NULL, NULL, NULL, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL );
    if (!status) *size = count;
    return HRESULT_FROM_WIN32( status );
}

static HRESULT WINAPI map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *found )
{
    struct settings_values *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    WCHAR name[ENCODED_NAME_MAX + 1];
    struct setting_record record;
    DWORD size;
    HRESULT hr;

    if (!found) return E_POINTER;
    *found = FALSE;
    if (FAILED(hr = encode_name( key, name ))) return hr;
    hr = read_value( impl->key, name, &record, &size );
    if (hr == E_BOUNDS) return S_OK;
    if (SUCCEEDED(hr)) *found = TRUE;
    return hr;
}

static HRESULT WINAPI map_GetView( IMap_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value,
                                 boolean *replaced )
{
    struct settings_values *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct setting_record record, previous;
    WCHAR name[ENCODED_NAME_MAX + 1];
    DWORD size, previous_size;
    HRESULT hr;

    if (!replaced) return E_POINTER;
    *replaced = FALSE;
    if (FAILED(hr = encode_name( key, name ))) return hr;
    /* Calling the caller's COM object can re-enter the map. */
    if (FAILED(hr = encode_value( value, &record, &size ))) return hr;
    if (FAILED(hr = lock_values( impl->mutex ))) return hr;
    hr = read_value( impl->key, name, &previous, &previous_size );
    if (SUCCEEDED(hr) || hr == E_BOUNDS)
    {
        hr = HRESULT_FROM_WIN32( RegSetValueExW( impl->key, name, 0, REG_BINARY, (const BYTE *)&record, size ) );
        /* LocalSettings reports TRUE for both insertion and overwrite. */
        if (SUCCEEDED(hr)) *replaced = TRUE;
    }
    ReleaseMutex( impl->mutex );
    return hr;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct settings_values *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    WCHAR name[ENCODED_NAME_MAX + 1];
    struct setting_record record;
    DWORD size;
    HRESULT hr;

    if (FAILED(hr = encode_name( key, name ))) return hr;
    if (FAILED(hr = lock_values( impl->mutex ))) return hr;
    if (SUCCEEDED(hr = read_value( impl->key, name, &record, &size )))
        hr = HRESULT_FROM_WIN32( RegDeleteValueW( impl->key, name ) );
    ReleaseMutex( impl->mutex );
    return hr;
}

static HRESULT WINAPI map_Clear( IMap_HSTRING_IInspectable *iface )
{
    return E_NOTIMPL;
}

static const IMap_HSTRING_IInspectableVtbl map_vtbl =
{
    map_QueryInterface,
    map_AddRef,
    map_Release,
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    map_Lookup,
    map_get_Size,
    map_HasKey,
    map_GetView,
    map_Insert,
    map_Remove,
    map_Clear,
};

DEFINE_IINSPECTABLE( observable, IObservableMap_HSTRING_IInspectable, struct settings_values, IPropertySet_iface )

static HRESULT WINAPI observable_add_MapChanged( IObservableMap_HSTRING_IInspectable *iface,
                                                IMapChangedEventHandler_HSTRING_IInspectable *handler,
                                                EventRegistrationToken *token )
{
    if (!token) return E_POINTER;
    token->value = 0;
    return E_NOTIMPL;
}

static HRESULT WINAPI observable_remove_MapChanged( IObservableMap_HSTRING_IInspectable *iface,
                                                   EventRegistrationToken token )
{
    return E_NOTIMPL;
}

static const IObservableMap_HSTRING_IInspectableVtbl observable_vtbl =
{
    observable_QueryInterface,
    observable_AddRef,
    observable_Release,
    observable_GetIids,
    observable_GetRuntimeClassName,
    observable_GetTrustLevel,
    observable_add_MapChanged,
    observable_remove_MapChanged,
};

DEFINE_IINSPECTABLE( iterable, IIterable_IKeyValuePair_HSTRING_IInspectable, struct settings_values, IPropertySet_iface )

static HRESULT WINAPI iterable_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                     IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static const IIterable_IKeyValuePair_HSTRING_IInspectableVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    iterable_First,
};

static inline struct settings_container *impl_from_IApplicationDataContainer( IApplicationDataContainer *iface )
{
    return CONTAINING_RECORD( iface, struct settings_container, IApplicationDataContainer_iface );
}

static HRESULT WINAPI container_QueryInterface( IApplicationDataContainer *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IAgileObject ) && !IsEqualGUID( iid, &IID_IApplicationDataContainer ))
        return E_NOINTERFACE;
    *out = iface;
    IApplicationDataContainer_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI container_AddRef( IApplicationDataContainer *iface )
{
    struct settings_container *impl = impl_from_IApplicationDataContainer( iface );

    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI container_Release( IApplicationDataContainer *iface )
{
    struct settings_container *impl = impl_from_IApplicationDataContainer( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->name );
        IPropertySet_Release( impl->values );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI container_GetIids( IApplicationDataContainer *iface, ULONG *count, IID **iids )
{
    static const IID *const supported[] = {&IID_IApplicationDataContainer};

    return settings_get_iids( count, iids, supported, ARRAY_SIZE(supported) );
}

static HRESULT WINAPI container_GetRuntimeClassName( IApplicationDataContainer *iface, HSTRING *value )
{
    const WCHAR *name = RuntimeClass_Windows_Storage_ApplicationDataContainer;

    if (!value) return E_POINTER;
    *value = NULL;
    return WindowsCreateString( name, wcslen(name), value );
}

static HRESULT WINAPI container_GetTrustLevel( IApplicationDataContainer *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI container_get_Name( IApplicationDataContainer *iface, HSTRING *value )
{
    struct settings_container *impl = impl_from_IApplicationDataContainer( iface );

    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl->name, value );
}

static HRESULT WINAPI container_get_Locality( IApplicationDataContainer *iface, ApplicationDataLocality *value )
{
    if (!value) return E_POINTER;
    *value = ApplicationDataLocality_Local;
    return S_OK;
}

static HRESULT WINAPI container_get_Values( IApplicationDataContainer *iface, IPropertySet **value )
{
    struct settings_container *impl = impl_from_IApplicationDataContainer( iface );

    if (!value) return E_POINTER;
    *value = impl->values;
    IPropertySet_AddRef( *value );
    return S_OK;
}

static HRESULT create_container( HKEY key, HANDLE mutex, HSTRING name, IApplicationDataContainer **value );

static BOOL key_missing( LONG status )
{
    return status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
}

/* Registry subkeys preserve the case-insensitive namespace. Escape both the
 * separator and the escape character so a name always denotes one child. */
static HRESULT child_key_name( HSTRING name, WCHAR *key )
{
    UINT32 i, length, pos = 0;
    const WCHAR *text = WindowsGetStringRawBuffer( name, &length );

    if (!length || length > SETTING_NAME_MAX) return E_INVALIDARG;
    for (i = 0; i < length; ++i)
    {
        if (!text[i]) return E_INVALIDARG;
        if (text[i] == '\\' || text[i] == '%')
        {
            key[pos++] = '%';
            key[pos++] = text[i] == '%' ? 'p' : 'b';
        }
        else key[pos++] = text[i];
    }
    key[pos] = 0;
    return S_OK;
}

#define SETTINGS_ACCESS (KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_ENUMERATE_SUB_KEYS)

/* Read the spelling of the first creation, including on a case-insensitive
 * reopen. Keeping the name in the key leaves the property count unchanged. */
static HRESULT child_name( HKEY child, HSTRING *name )
{
    union
    {
        KEY_BASIC_INFORMATION info;
        BYTE buffer[sizeof(KEY_BASIC_INFORMATION) + SETTING_NAME_MAX * 2 * sizeof(WCHAR)];
    } data;
    WCHAR text[SETTING_NAME_MAX];
    ULONG size, i, length = 0;
    NTSTATUS status;

    if ((status = NtQueryKey( child, KeyBasicInformation, &data, sizeof(data), &size )))
        return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );

    size = data.info.NameLength / sizeof(WCHAR);
    if (!size) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    for (i = 0; i < size; ++i)
    {
        WCHAR ch = data.info.Name[i];

        if (!ch || length == ARRAY_SIZE(text)) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        if (ch == '%')
        {
            if (++i == size) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
            if (data.info.Name[i] == 'p') ch = '%';
            else if (data.info.Name[i] == 'b') ch = '\\';
            else return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        }
        text[length++] = ch;
    }
    return WindowsCreateString( text, length, name );
}

static HRESULT open_child( HANDLE mutex, HKEY parent, const WCHAR *key, BOOL create,
                           IApplicationDataContainer **result )
{
    HANDLE copy;
    HSTRING name;
    HKEY child;
    LONG status;
    HRESULT hr;

    if (create)
        status = RegCreateKeyExW( parent, key, 0, NULL, 0, SETTINGS_ACCESS, NULL, &child, NULL );
    else status = RegOpenKeyExW( parent, key, 0, SETTINGS_ACCESS, &child );
    if (status) return HRESULT_FROM_WIN32( status );

    if (SUCCEEDED(hr = child_name( child, &name )))
    {
        if (!DuplicateHandle( GetCurrentProcess(), mutex, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS ))
            hr = HRESULT_FROM_WIN32( GetLastError() );
        else
        {
            hr = create_container( child, copy, name, result );
            if (SUCCEEDED(hr)) return hr;
            CloseHandle( copy );
        }
        WindowsDeleteString( name );
    }
    RegCloseKey( child );
    return hr;
}

static HRESULT WINAPI container_get_Containers( IApplicationDataContainer *iface,
                                               IMapView_HSTRING_ApplicationDataContainer **value )
{
    struct settings_container *container = impl_from_IApplicationDataContainer( iface );
    struct settings_values *values = impl_from_IPropertySet( container->values );
    IApplicationDataContainer **children = NULL;
    WCHAR key[SETTING_NAME_MAX * 2 + 1];
    DWORD count = 0, length, i = 0;
    HKEY parent;
    LONG status;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = lock_values( values->mutex ))) return hr;
    status = RegOpenKeyExW( values->key, L"Containers", 0, KEY_READ, &parent );
    if (!status)
    {
        status = RegQueryInfoKeyW( parent, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL, NULL, NULL, NULL );
        if (status) hr = HRESULT_FROM_WIN32( status );
        else if (count && !(children = calloc( count, sizeof(*children) ))) hr = E_OUTOFMEMORY;
        else for (i = 0; i < count; ++i)
        {
            length = ARRAY_SIZE(key);
            status = RegEnumKeyExW( parent, i, key, &length, NULL, NULL, NULL, NULL );
            if (status)
            {
                hr = HRESULT_FROM_WIN32( status );
                break;
            }
            if (FAILED(hr = open_child( values->mutex, parent, key, FALSE, &children[i] ))) break;
        }
        RegCloseKey( parent );
    }
    else if (!key_missing( status )) hr = HRESULT_FROM_WIN32( status );
    ReleaseMutex( values->mutex );

    if (SUCCEEDED(hr)) hr = settings_create_view( children, count, value );
    while (i)
    {
        --i;
        IApplicationDataContainer_Release( children[i] );
    }
    free( children );
    return hr;
}

static HRESULT WINAPI container_CreateContainer( IApplicationDataContainer *iface, HSTRING name,
                                                ApplicationDataCreateDisposition disposition,
                                                IApplicationDataContainer **value )
{
    struct settings_container *container = impl_from_IApplicationDataContainer( iface );
    struct settings_values *values = impl_from_IPropertySet( container->values );
    WCHAR key[SETTING_NAME_MAX * 2 + 1];
    BOOL create = disposition == ApplicationDataCreateDisposition_Always;
    HKEY parent;
    LONG status;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!create && disposition != ApplicationDataCreateDisposition_Existing) return E_INVALIDARG;
    if (FAILED(hr = child_key_name( name, key ))) return hr;
    if (FAILED(hr = lock_values( values->mutex ))) return hr;
    if (create)
        status = RegCreateKeyExW( values->key, L"Containers", 0, NULL, 0, KEY_CREATE_SUB_KEY, NULL, &parent, NULL );
    else status = RegOpenKeyExW( values->key, L"Containers", 0, KEY_READ, &parent );
    if (!status)
    {
        hr = open_child( values->mutex, parent, key, create, value );
        RegCloseKey( parent );
    }
    else hr = HRESULT_FROM_WIN32( status );
    ReleaseMutex( values->mutex );
    return hr;
}

static HRESULT WINAPI container_DeleteContainer( IApplicationDataContainer *iface, HSTRING name )
{
    struct settings_container *container = impl_from_IApplicationDataContainer( iface );
    struct settings_values *values = impl_from_IPropertySet( container->values );
    WCHAR key[SETTING_NAME_MAX * 2 + 1];
    HKEY parent;
    LONG status;
    HRESULT hr;

    if (FAILED(hr = child_key_name( name, key ))) return hr;
    if (FAILED(hr = lock_values( values->mutex ))) return hr;
    status = RegOpenKeyExW( values->key, L"Containers", 0, KEY_WRITE | KEY_ENUMERATE_SUB_KEYS, &parent );
    if (!status)
    {
        status = RegDeleteTreeW( parent, key );
        RegCloseKey( parent );
    }
    ReleaseMutex( values->mutex );
    return key_missing( status ) ? S_OK : HRESULT_FROM_WIN32( status );
}

static const IApplicationDataContainerVtbl container_vtbl =
{
    container_QueryInterface,
    container_AddRef,
    container_Release,
    container_GetIids,
    container_GetRuntimeClassName,
    container_GetTrustLevel,
    container_get_Name,
    container_get_Locality,
    container_get_Values,
    container_get_Containers,
    container_CreateContainer,
    container_DeleteContainer,
};

static BOOL fold_legacy_name( WCHAR *name, DWORD length )
{
    DWORD i, j;

    if (!length || length > ENCODED_NAME_MAX || length % 4) return FALSE;
    for (i = 0; i < length; i += 4)
    {
        WCHAR ch = 0;

        for (j = 0; j < 4; ++j)
        {
            WCHAR digit = name[i + j];

            ch <<= 4;
            if (digit >= '0' && digit <= '9') ch |= digit - '0';
            else if (digit >= 'a' && digit <= 'f') ch |= digit - 'a' + 10;
            else return FALSE;
        }
        if (!ch) return FALSE;
        encode_name_unit( ch, name + i );
    }
    name[length] = 0;
    return TRUE;
}

/* A v1 store has no ordering information to resolve conflicting aliases. */
static HRESULT migrate_values( HKEY legacy, HKEY staging )
{
    WCHAR name[ENCODED_NAME_MAX + 1];
    struct setting_record record, previous;
    DWORD index, length, type, bytes, previous_size;
    LONG status;
    HRESULT hr;

    for (index = 0;; ++index)
    {
        length = ARRAY_SIZE(name);
        bytes = sizeof(record);
        status = RegEnumValueW( legacy, index, name, &length, NULL, &type, (BYTE *)&record, &bytes );
        if (status == ERROR_NO_MORE_ITEMS) return S_OK;
        if (status == ERROR_MORE_DATA) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        if (status) return HRESULT_FROM_WIN32( status );
        if (!fold_legacy_name( name, length ) || !valid_record( &record, type, bytes ))
            return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );

        hr = read_value( staging, name, &previous, &previous_size );
        if (SUCCEEDED(hr))
        {
            if (bytes != offsetof(struct setting_record, data) + previous_size ||
                memcmp( &record, &previous, bytes ))
                return HRESULT_FROM_WIN32( ERROR_DUP_NAME );
        }
        else
        {
            if (hr != E_BOUNDS) return hr;
            status = RegSetValueExW( staging, name, 0, REG_BINARY, (const BYTE *)&record, bytes );
            if (status) return HRESULT_FROM_WIN32( status );
        }
    }
}

/* The mutex serializes migration with other opens and with v1 mutations. */
static HRESULT open_values( HKEY user, HKEY root, const WCHAR *legacy_path, HKEY *key )
{
    const REGSAM access = SETTINGS_ACCESS;
    HKEY staging, legacy;
    DWORD disposition;
    LONG status;
    HRESULT hr;

    status = RegOpenKeyExW( root, L"Values", 0, access, key );
    if (!key_missing( status )) return HRESULT_FROM_WIN32( status );

    /* A dead process may have left Staging behind. Open the object itself
     * and let NtDeleteKey reject a key with subkeys. */
    status = RegOpenKeyExW( root, L"Staging", REG_OPTION_OPEN_LINK, DELETE, &staging );
    if (!status)
    {
        status = RtlNtStatusToDosError( NtDeleteKey( staging ) );
        RegCloseKey( staging );
        if (status) return HRESULT_FROM_WIN32( status );
    }
    else if (!key_missing( status )) return HRESULT_FROM_WIN32( status );

    status = RegCreateKeyExW( root, L"Staging", 0, NULL, 0, KEY_WRITE | KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS | DELETE,
                             NULL, &staging, &disposition );
    if (status) return HRESULT_FROM_WIN32( status );
    if (disposition != REG_CREATED_NEW_KEY)
    {
        RegCloseKey( staging );
        return HRESULT_FROM_WIN32( ERROR_ALREADY_EXISTS );
    }

    status = RegOpenKeyExW( user, legacy_path, 0, KEY_QUERY_VALUE, &legacy );
    if (!status)
    {
        hr = migrate_values( legacy, staging );
        RegCloseKey( legacy );
    }
    else hr = key_missing( status ) ? S_OK : HRESULT_FROM_WIN32( status );

    if (SUCCEEDED(hr)) hr = HRESULT_FROM_WIN32( RegRenameKey( staging, NULL, L"Values" ) );
    if (FAILED(hr))
    {
        /* Preserve the migration error. A subsequent open can discard
         * this unpublished key if deletion fails here. */
        NtDeleteKey( staging );
        RegCloseKey( staging );
    }
    else *key = staging;
    return hr;
}

static HRESULT open_store( const WCHAR *family, HKEY *key, HANDLE *mutex )
{
    static const WCHAR legacy_prefix[] = L"Software\\Wine\\WinRT\\LocalSettings\\v1\\";
    static const WCHAR key_prefix[] = L"Software\\Wine\\WinRT\\LocalSettings\\v2\\";
    static const WCHAR mutex_prefix[] = L"Global\\Wine.WinRT.LocalSettings.v1.";
    /* 15 SID subauthorities, each at most 10 decimal digits and a separator. */
    WCHAR mutex_name[ARRAY_SIZE(mutex_prefix) + 184 + PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    WCHAR subkey[ARRAY_SIZE(key_prefix) + PACKAGE_FAMILY_NAME_MAX_LENGTH];
    WCHAR legacy_path[ARRAY_SIZE(legacy_prefix) + PACKAGE_FAMILY_NAME_MAX_LENGTH];
    struct { TOKEN_USER user; BYTE sid[SECURITY_MAX_SID_SIZE]; } identity;
    DWORD size;
    WCHAR *sid, *suffix;
    HKEY user, root;
    LONG status;
    HRESULT hr;

    if (!GetTokenInformation( GetCurrentProcessToken(), TokenUser, &identity, sizeof(identity), &size ) ||
        !ConvertSidToStringSidW( identity.user.User.Sid, &sid )) return HRESULT_FROM_WIN32( GetLastError() );

    /* Bind both handles to the primary user identified above. The registry
     * folds family casing, so the mutex must use one spelling too. */
    swprintf( mutex_name, ARRAY_SIZE(mutex_name), L"%ls%ls.%ls", mutex_prefix, sid, family );
    for (suffix = mutex_name + ARRAY_SIZE(mutex_prefix) - 1; *suffix; ++suffix)
        *suffix = RtlDowncaseUnicodeChar( *suffix );
    status = RegOpenKeyExW( HKEY_USERS, sid, 0, KEY_CREATE_SUB_KEY, &user );
    LocalFree( sid );
    if (status) return HRESULT_FROM_WIN32( status );

    *mutex = CreateMutexW( NULL, FALSE, mutex_name );
    if (!*mutex) hr = HRESULT_FROM_WIN32( GetLastError() );
    else if (SUCCEEDED(hr = lock_values( *mutex )))
    {
        swprintf( subkey, ARRAY_SIZE(subkey), L"%ls%ls", key_prefix, family );
        status = RegCreateKeyExW( user, subkey, 0, NULL, 0, KEY_CREATE_SUB_KEY, NULL, &root, NULL );
        hr = HRESULT_FROM_WIN32( status );
        if (!status)
        {
            swprintf( legacy_path, ARRAY_SIZE(legacy_path), L"%ls%ls", legacy_prefix, family );
            hr = open_values( user, root, legacy_path, key );
            RegCloseKey( root );
        }
        ReleaseMutex( *mutex );
    }
    if (FAILED(hr) && *mutex) CloseHandle( *mutex );
    RegCloseKey( user );
    return hr;
}

/* Take ownership of all three resources on success. */
static HRESULT create_container( HKEY key, HANDLE mutex, HSTRING name, IApplicationDataContainer **value )
{
    struct settings_container *container;
    struct settings_values *values;

    if (!(container = malloc( sizeof(*container) ))) return E_OUTOFMEMORY;
    if (!(values = malloc( sizeof(*values) )))
    {
        free( container );
        return E_OUTOFMEMORY;
    }
    values->key = key;
    values->mutex = mutex;
    container->name = name;
    values->IPropertySet_iface.lpVtbl = &values_vtbl;
    values->IMap_HSTRING_IInspectable_iface.lpVtbl = &map_vtbl;
    values->IObservableMap_HSTRING_IInspectable_iface.lpVtbl = &observable_vtbl;
    values->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterable_vtbl;
    values->ref = 1;

    container->IApplicationDataContainer_iface.lpVtbl = &container_vtbl;
    container->ref = 1;
    container->values = &values->IPropertySet_iface;
    *value = &container->IApplicationDataContainer_iface;
    return S_OK;
}

HRESULT application_data_create_local_settings( const WCHAR *family, IApplicationDataContainer **value )
{
    HANDLE mutex;
    HKEY key;
    HRESULT hr;

    if (FAILED(hr = open_store( family, &key, &mutex ))) return hr;
    if (FAILED(hr = create_container( key, mutex, NULL, value )))
    {
        RegCloseKey( key );
        CloseHandle( mutex );
    }
    return hr;
}
