/*
 * Desktop FileSavePicker
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include "private.h"
#include "shlobj.h"
#include "shobjidl.h"
#include "knownfolders.h"
#include "picker_dialog.h"

#define WIDL_using_Windows_Storage_Pickers
#include "picker_file_types.h"

typedef __FIMap_2_HSTRING___FIVector_1_HSTRING choice_map;
typedef __FIIterable_1___FIKeyValuePair_2_HSTRING___FIVector_1_HSTRING choice_iterable;
typedef __FIIterator_1___FIKeyValuePair_2_HSTRING___FIVector_1_HSTRING choice_iterator;
typedef __FIKeyValuePair_2_HSTRING___FIVector_1_HSTRING choice_pair;

#define CALL(obj, method, ...) (obj)->lpVtbl->method( obj, ##__VA_ARGS__ )

struct file_save_picker
{
    IFileSavePicker IFileSavePicker_iface;
    IInitializeWithWindow IInitializeWithWindow_iface;
    LONG ref;
    HWND owner;
    PickerLocationId location;
    HSTRING settings_id, button_text, extension, name;
    IStorageFile *suggested_file;
    choice_map *choices;
};

static struct file_save_picker *impl_from_picker( IFileSavePicker *iface )
{
    return CONTAINING_RECORD( iface, struct file_save_picker, IFileSavePicker_iface );
}

static struct file_save_picker *impl_from_window( IInitializeWithWindow *iface )
{
    return CONTAINING_RECORD( iface, struct file_save_picker, IInitializeWithWindow_iface );
}

static HRESULT WINAPI picker_QueryInterface( IFileSavePicker *iface, REFIID iid, void **out )
{
    struct file_save_picker *impl = impl_from_picker( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IFileSavePicker ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IInitializeWithWindow ))
        *out = &impl->IInitializeWithWindow_iface;
    else return E_NOINTERFACE;
    IFileSavePicker_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI picker_AddRef( IFileSavePicker *iface )
{
    return InterlockedIncrement( &impl_from_picker( iface )->ref );
}

static ULONG WINAPI picker_Release( IFileSavePicker *iface )
{
    struct file_save_picker *impl = impl_from_picker( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->settings_id );
        WindowsDeleteString( impl->button_text );
        WindowsDeleteString( impl->extension );
        WindowsDeleteString( impl->name );
        if (impl->suggested_file) IStorageFile_Release( impl->suggested_file );
        CALL( impl->choices, Release );
        free( impl );
    }
    return ref;
}

static HRESULT get_iids( const IID *iids, ULONG count, ULONG *out_count, IID **out )
{
    if (!out_count || !out) return E_POINTER;
    *out_count = 0;
    if (!(*out = CoTaskMemAlloc( count * sizeof(**out) ))) return E_OUTOFMEMORY;
    memcpy( *out, iids, count * sizeof(**out) );
    *out_count = count;
    return S_OK;
}

static HRESULT WINAPI picker_GetIids( IFileSavePicker *iface, ULONG *count, IID **out )
{
    return get_iids( &IID_IFileSavePicker, 1, count, out );
}

static HRESULT get_class_name( HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Storage_Pickers_FileSavePicker,
            ARRAY_SIZE(RuntimeClass_Windows_Storage_Pickers_FileSavePicker) - 1, out );
}

static HRESULT WINAPI picker_GetRuntimeClassName( IFileSavePicker *iface, HSTRING *out )
{
    return get_class_name( out );
}

static HRESULT WINAPI picker_GetTrustLevel( IFileSavePicker *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT set_string( HSTRING *target, HSTRING value )
{
    HSTRING copy;
    BOOL has_nul;
    HRESULT hr;

    if (FAILED(hr = WindowsStringHasEmbeddedNull( value, &has_nul ))) return hr;
    if (has_nul) return E_INVALIDARG;
    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    WindowsDeleteString( *target );
    *target = copy;
    return S_OK;
}

#define STRING_PROPERTY(prop, field) \
static HRESULT WINAPI picker_get_##prop( IFileSavePicker *iface, HSTRING *out ) \
{ \
    if (!out) return E_POINTER; \
    return WindowsDuplicateString( impl_from_picker( iface )->field, out ); \
} \
static HRESULT WINAPI picker_put_##prop( IFileSavePicker *iface, HSTRING value ) \
{ \
    return set_string( &impl_from_picker( iface )->field, value ); \
}

STRING_PROPERTY( SettingsIdentifier, settings_id )
STRING_PROPERTY( CommitButtonText, button_text )
STRING_PROPERTY( DefaultFileExtension, extension )
STRING_PROPERTY( SuggestedFileName, name )

static HRESULT WINAPI picker_get_SuggestedStartLocation( IFileSavePicker *iface, PickerLocationId *out )
{
    if (!out) return E_POINTER;
    *out = impl_from_picker( iface )->location;
    return S_OK;
}

static HRESULT WINAPI picker_put_SuggestedStartLocation( IFileSavePicker *iface, PickerLocationId value )
{
    if (value < PickerLocationId_DocumentsLibrary || value > PickerLocationId_Unspecified) return E_INVALIDARG;
    impl_from_picker( iface )->location = value;
    return S_OK;
}

static HRESULT WINAPI picker_get_FileTypeChoices( IFileSavePicker *iface, choice_map **out )
{
    if (!out) return E_POINTER;
    *out = impl_from_picker( iface )->choices;
    CALL( *out, AddRef );
    return S_OK;
}

static HRESULT WINAPI picker_get_SuggestedSaveFile( IFileSavePicker *iface, IStorageFile **out )
{
    if (!out) return E_POINTER;
    if ((*out = impl_from_picker( iface )->suggested_file)) IStorageFile_AddRef( *out );
    return S_OK;
}

static HRESULT WINAPI picker_put_SuggestedSaveFile( IFileSavePicker *iface, IStorageFile *value )
{
    struct file_save_picker *impl = impl_from_picker( iface );
    IStorageFile *old = impl->suggested_file;

    if (value) IStorageFile_AddRef( value );
    impl->suggested_file = value;
    if (old) IStorageFile_Release( old );
    return S_OK;
}

static HRESULT filter_pattern( __FIVector_1_HSTRING *vector, WCHAR **out, WCHAR **first_extension )
{
    UINT32 i, count, length;
    size_t used = 0, add;
    HSTRING extension;
    const WCHAR *str;
    WCHAR *pattern = NULL, *new;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = CALL( vector, get_Size, &count ))) return hr;
    if (!count) return E_INVALIDARG;

    for (i = 0; i < count; ++i)
    {
        if (FAILED(hr = CALL( vector, GetAt, i, &extension ))) break;
        str = WindowsGetStringRawBuffer( extension, &length );
        if (length == 1 && str[0] == '*')
        {
            str = L".*";
            length = 2;
        }
        if (length < 2 || str[0] != '.' || wcslen( str ) != length || wcspbrk( str, L";/\\:?" ))
            hr = E_INVALIDARG;
        else
        {
            add = (size_t)length + (i ? 2 : 1);
            if (add > SIZE_MAX / sizeof(*pattern) - used - 1 ||
                !(new = realloc( pattern, (used + add + 1) * sizeof(*pattern) )))
                hr = E_OUTOFMEMORY;
            else
            {
                pattern = new;
                if (i) pattern[used++] = ';';
                pattern[used++] = '*';
                memcpy( pattern + used, str, (length + 1) * sizeof(*pattern) );
                used += length;
                if (first_extension && !i && wcscmp( str, L".*" ) &&
                    !(*first_extension = wcsdup( str + 1 ))) hr = E_OUTOFMEMORY;
            }
        }
        WindowsDeleteString( extension );
        if (FAILED(hr)) break;
    }
    if (FAILED(hr)) free( pattern );
    else *out = pattern;
    return hr;
}

static HRESULT picker_snapshot_filters( choice_map *map, COMDLG_FILTERSPEC **out, UINT *out_count,
        WCHAR **first_extension )
{
    choice_iterable *iterable;
    choice_iterator *iterator;
    choice_pair *pair;
    __FIVector_1_HSTRING *vector;
    COMDLG_FILTERSPEC *filters = NULL;
    HSTRING key;
    WCHAR *pattern;
    UINT32 count, i = 0;
    boolean more;
    HRESULT hr;

    *out = NULL;
    *out_count = 0;
    if (FAILED(hr = CALL( map, get_Size, &count ))) return hr;
    if (!count) return E_INVALIDARG;
    if (!(filters = calloc( count, sizeof(*filters) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = CALL( map, QueryInterface, &IID___FIIterable_1___FIKeyValuePair_2_HSTRING___FIVector_1_HSTRING,
            (void **)&iterable ))) goto done;
    hr = CALL( iterable, First, &iterator );
    CALL( iterable, Release );
    if (FAILED(hr)) goto done;

    while (SUCCEEDED(hr = CALL( iterator, get_HasCurrent, &more )) && more)
    {
        if (i == count)
        {
            hr = E_CHANGED_STATE;
            break;
        }
        if (FAILED(hr = CALL( iterator, get_Current, &pair ))) break;
        if (SUCCEEDED(hr = CALL( pair, get_Key, &key )))
        {
            if (!(filters[i].pszName = wcsdup( WindowsGetStringRawBuffer( key, NULL ) ))) hr = E_OUTOFMEMORY;
            WindowsDeleteString( key );
        }
        if (SUCCEEDED(hr) && SUCCEEDED(hr = CALL( pair, get_Value, &vector )))
        {
            hr = vector ? filter_pattern( vector, &pattern, i ? NULL : first_extension ) : E_INVALIDARG;
            if (vector) CALL( vector, Release );
            if (SUCCEEDED(hr)) filters[i].pszSpec = pattern;
        }
        CALL( pair, Release );
        if (FAILED(hr)) break;
        ++i;
        if (FAILED(hr = CALL( iterator, MoveNext, &more ))) break;
    }
    CALL( iterator, Release );
    if (SUCCEEDED(hr) && i != count) hr = E_CHANGED_STATE;

done:
    *out = filters;
    *out_count = count;
    return hr;
}

static const KNOWNFOLDERID *get_location_folder( PickerLocationId location )
{
    switch (location)
    {
    case PickerLocationId_DocumentsLibrary: return &FOLDERID_Documents;
    case PickerLocationId_Desktop: return &FOLDERID_Desktop;
    case PickerLocationId_Downloads: return &FOLDERID_Downloads;
    case PickerLocationId_MusicLibrary: return &FOLDERID_Music;
    case PickerLocationId_PicturesLibrary: return &FOLDERID_Pictures;
    case PickerLocationId_VideosLibrary: return &FOLDERID_Videos;
    case PickerLocationId_Objects3D: return &FOLDERID_Objects3D;
    default: return NULL;
    }
}

static HRESULT WINAPI picker_PickSaveFileAsync( IFileSavePicker *iface, IAsyncOperation_StorageFile **out )
{
    struct file_save_picker *impl = impl_from_picker( iface );
    struct picker_dialog_request request = {0};
    COMDLG_FILTERSPEC *filters = NULL;
    WCHAR *folder = NULL, *default_extension = NULL, *suggested_folder = NULL;
    const WCHAR *path, *name;
    HSTRING file_path = NULL, suggested_name = NULL, extension = NULL, button_text = NULL;
    IStorageFile *suggested_file = NULL;
    PickerLocationId location;
    const KNOWNFOLDERID *folder_id;
    IStorageItem *item;
    DWORD pid;
    UINT count = 0, i;
    size_t len;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    request.owner = impl->owner;
    if (!GetWindowThreadProcessId( request.owner, &pid ) || pid != GetCurrentProcessId()) return E_ILLEGAL_METHOD_CALL;
    location = impl->location;
    if (FAILED(hr = WindowsDuplicateString( impl->name, &suggested_name )) ||
        FAILED(hr = WindowsDuplicateString( impl->extension, &extension )) ||
        FAILED(hr = WindowsDuplicateString( impl->button_text, &button_text ))) goto done;
    if ((suggested_file = impl->suggested_file)) IStorageFile_AddRef( suggested_file );
    if (FAILED(hr = picker_snapshot_filters( impl->choices, &filters, &count, &default_extension ))) goto done;
    request.filters = filters;
    request.filter_count = count;
    request.name = suggested_name ? WindowsGetStringRawBuffer( suggested_name, NULL ) : NULL;
    request.extension = default_extension;
    if (extension)
    {
        request.extension = WindowsGetStringRawBuffer( extension, NULL );
        if (*request.extension == '.') ++request.extension;
    }
    if (suggested_file)
    {
        if (FAILED(hr = IStorageFile_QueryInterface( suggested_file, &IID_IStorageItem, (void **)&item ))) goto done;
        hr = IStorageItem_get_Path( item, &file_path );
        IStorageItem_Release( item );
        if (FAILED(hr)) goto done;
        path = WindowsGetStringRawBuffer( file_path, NULL );
        if ((name = wcsrchr( path, '\\' )) && name[1])
        {
            len = name - path;
            if (len == 2 && path[1] == ':') ++len;
            if (!(suggested_folder = malloc( (len + 1) * sizeof(*suggested_folder) )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            memcpy( suggested_folder, path, len * sizeof(*suggested_folder) );
            suggested_folder[len] = 0;
            request.folder = suggested_folder;
            request.name = name + 1;
        }
    }
    if (!request.folder && (folder_id = get_location_folder( location )) &&
        SUCCEEDED(SHGetKnownFolderPath( folder_id, 0, NULL, &folder ))) request.folder = folder;
    request.button_text = button_text ? WindowsGetStringRawBuffer( button_text, NULL ) : NULL;

    hr = picker_operation_create( &request, out );

done:
    for (i = 0; i < count; ++i)
    {
        free( (WCHAR *)filters[i].pszName );
        free( (WCHAR *)filters[i].pszSpec );
    }
    free( filters );
    free( default_extension );
    free( suggested_folder );
    if (suggested_file) IStorageFile_Release( suggested_file );
    WindowsDeleteString( button_text );
    WindowsDeleteString( extension );
    WindowsDeleteString( suggested_name );
    WindowsDeleteString( file_path );
    CoTaskMemFree( folder );
    return hr;
}

static const IFileSavePickerVtbl picker_vtbl =
{
    picker_QueryInterface, picker_AddRef, picker_Release,
    picker_GetIids, picker_GetRuntimeClassName, picker_GetTrustLevel,
    picker_get_SettingsIdentifier, picker_put_SettingsIdentifier,
    picker_get_SuggestedStartLocation, picker_put_SuggestedStartLocation,
    picker_get_CommitButtonText, picker_put_CommitButtonText,
    picker_get_FileTypeChoices, picker_get_DefaultFileExtension, picker_put_DefaultFileExtension,
    picker_get_SuggestedSaveFile, picker_put_SuggestedSaveFile,
    picker_get_SuggestedFileName, picker_put_SuggestedFileName, picker_PickSaveFileAsync,
};

static HRESULT WINAPI window_QueryInterface( IInitializeWithWindow *iface, REFIID iid, void **out )
{
    return picker_QueryInterface( &impl_from_window( iface )->IFileSavePicker_iface, iid, out );
}

static ULONG WINAPI window_AddRef( IInitializeWithWindow *iface )
{
    return picker_AddRef( &impl_from_window( iface )->IFileSavePicker_iface );
}

static ULONG WINAPI window_Release( IInitializeWithWindow *iface )
{
    return picker_Release( &impl_from_window( iface )->IFileSavePicker_iface );
}

static HRESULT WINAPI window_Initialize( IInitializeWithWindow *iface, HWND owner )
{
    struct file_save_picker *impl = impl_from_window( iface );
    DWORD pid;

    if (impl->owner) return HRESULT_FROM_WIN32( ERROR_ALREADY_INITIALIZED );
    if (!GetWindowThreadProcessId( owner, &pid ) || pid != GetCurrentProcessId()) return E_INVALIDARG;
    impl->owner = owner;
    return S_OK;
}

static const IInitializeWithWindowVtbl window_vtbl =
{
    window_QueryInterface, window_AddRef, window_Release, window_Initialize,
};

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IInspectable ) &&
        !IsEqualIID( iid, &IID_IActivationFactory ) && !IsEqualIID( iid, &IID_IAgileObject ))
        return E_NOINTERFACE;
    *out = iface;
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **out )
{
    return get_iids( &IID_IActivationFactory, 1, count, out );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *out )
{
    return get_class_name( out );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    struct file_save_picker *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = picker_file_types_create( &impl->choices )))
    {
        free( impl );
        return hr;
    }
    impl->IFileSavePicker_iface.lpVtbl = &picker_vtbl;
    impl->IInitializeWithWindow_iface.lpVtbl = &window_vtbl;
    impl->ref = 1;
    impl->location = PickerLocationId_Unspecified;
    *out = (IInspectable *)&impl->IFileSavePicker_iface;
    return S_OK;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface, factory_AddRef, factory_Release,
    factory_GetIids, factory_GetRuntimeClassName, factory_GetTrustLevel, factory_ActivateInstance,
};

static IActivationFactory factory = { &factory_vtbl };
IActivationFactory *file_save_picker_activation_factory = &factory;
