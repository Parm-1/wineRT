/* WinRT StorageFolder implementation
 *
 * Copyright (C) 2026 the Wine project authors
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

#include <stdint.h>

#include "private.h"
#include "winternl.h"
#include "wine/storage.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

struct storage_folder
{
    IStorageFolder IStorageFolder_iface;
    IStorageItem IStorageItem_iface;
    LONG ref;
    HSTRING path;
};

struct storage_folder_factory
{
    IActivationFactory IActivationFactory_iface;
    IStorageFolderStatics IStorageFolderStatics_iface;
    LONG ref;
};

struct folder_lookup_params
{
    IUnknown IUnknown_iface;
    LONG ref;
    HSTRING path;
    HRESULT path_status;
    DWORD disposition;
    UINT32 offset;
    BOOL unique;
};

static void folder_lookup_params_destroy( struct folder_lookup_params *impl )
{
    WindowsDeleteString( impl->path );
    free( impl );
}

DEFINE_ASYNC_PARAMS( folder_lookup_params )

static HRESULT folder_lookup_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async );

BOOL storage_is_absolute_path( const WCHAR *path, UINT32 len )
{
    const WCHAR *share;

    if (len < 3) return FALSE;
    if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':' && path[2] == '\\')
        return TRUE;

    /* A UNC path has a server and share. Exclude Win32 device namespaces. */
    if (path[0] != '\\' || path[1] != '\\' || path[2] == '\\' ||
        ((path[2] == '.' || path[2] == '?') && path[3] == '\\'))
        return FALSE;
    share = wcschr( path + 2, '\\' );
    return share && share[1] && share[1] != '\\';
}

static BOOL is_relative_path( const WCHAR *path )
{
    const WCHAR *end, *component = path;

    if (wcspbrk( path, L":<>\"|?*" )) return FALSE;

    do
    {
        const WCHAR *last;

        end = wcschr( component, '\\' );
        last = end ? end : component + wcslen( component );
        /* Do not accept components that Win32 can normalize into empty names, "." or "..". */
        while (last > component && (last[-1] == '.' || last[-1] == ' ')) --last;
        if (last == component) return FALSE;
        if (end) component = end + 1;
    } while (end);

    return TRUE;
}

static HRESULT join_path( HSTRING parent, const WCHAR *path, UINT32 len, HSTRING *out )
{
    UINT32 parent_len, separator;
    UINT64 combined_len;
    const WCHAR *parent_path;
    HSTRING_BUFFER buffer;
    WCHAR *combined;
    HRESULT hr;

    parent_path = WindowsGetStringRawBuffer( parent, &parent_len );
    separator = parent_path[parent_len - 1] != '\\';
    combined_len = (UINT64)parent_len + separator + len;
    /* The allocator adds the terminator to the UINT32 length and stores a header and refcount. */
    if (combined_len >= MAXDWORD ||
        combined_len + 1 > (SIZE_MAX - sizeof(HSTRING_HEADER) - sizeof(LONG)) / sizeof(*combined))
        return E_OUTOFMEMORY;

    if (FAILED(hr = WindowsPreallocateStringBuffer( combined_len, &combined, &buffer ))) return hr;
    memcpy( combined, parent_path, parent_len * sizeof(WCHAR) );
    if (separator) combined[parent_len] = '\\';
    memcpy( combined + parent_len + separator, path, len * sizeof(WCHAR) );
    if (FAILED(hr = WindowsPromoteStringBuffer( buffer, out ))) WindowsDeleteStringBuffer( buffer );
    return hr;
}

HRESULT storage_check_thread_token(void)
{
    HANDLE token;
    DWORD error;

    /* A threadpool thread will use the process token, not a caller's impersonation token. */
    if (OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
    {
        CloseHandle( token );
        FIXME( "Storage operations under impersonation are not implemented.\n" );
        return E_NOTIMPL;
    }
    error = GetLastError();
    return error == ERROR_NO_TOKEN ? S_OK : HRESULT_FROM_WIN32( error );
}

static HRESULT folder_lookup_start( HSTRING parent, HSTRING input, IAsyncOperation_StorageFolder **out )
{
    struct folder_lookup_params *params;
    const WCHAR *path;
    HRESULT hr;
    UINT32 len;

    if (!out) return E_POINTER;
    *out = NULL;

    path = WindowsGetStringRawBuffer( input, &len );
    if (wcslen( path ) != len || wcschr( path, '/' )) return E_INVALIDARG;
    if (parent ? !is_relative_path( path ) : !storage_is_absolute_path( path, len )) return E_INVALIDARG;
    if (FAILED(hr = storage_check_thread_token())) return hr;

    if (!(params = folder_lookup_params_alloc())) return E_OUTOFMEMORY;
    if (parent) hr = join_path( parent, path, len, &params->path );
    else hr = WindowsDuplicateString( input, &params->path );

    if (SUCCEEDED(hr))
        hr = async_operation_storage_folder_create( NULL, &params->IUnknown_iface, folder_lookup_callback, out );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static inline struct storage_folder *impl_from_IStorageFolder( IStorageFolder *iface )
{
    return CONTAINING_RECORD( iface, struct storage_folder, IStorageFolder_iface );
}

static HRESULT WINAPI storage_folder_QueryInterface( IStorageFolder *iface, REFIID iid, void **out )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_IStorageFolder ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IStorageItem )) *out = &impl->IStorageItem_iface;
    else return E_NOINTERFACE;

    IStorageFolder_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI storage_folder_AddRef( IStorageFolder *iface )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI storage_folder_Release( IStorageFolder *iface )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->path );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI storage_folder_GetIids( IStorageFolder *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IStorageFolder;
    (*iids)[1] = IID_IStorageItem;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI storage_folder_GetRuntimeClassName( IStorageFolder *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Storage_StorageFolder,
                                ARRAY_SIZE(RuntimeClass_Windows_Storage_StorageFolder) - 1, name );
}

static HRESULT WINAPI storage_folder_GetTrustLevel( IStorageFolder *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI storage_folder_CreateFolderAsyncOverloadDefaultOptions( IStorageFolder *iface, HSTRING name,
        IAsyncOperation_StorageFolder **out )
{
    FIXME( "iface %p, name %s, out %p stub!\n", iface, debugstr_hstring( name ), out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFolderAsync( IStorageFolder *iface, HSTRING name,
        CreationCollisionOption option, IAsyncOperation_StorageFolder **out )
{
    FIXME( "iface %p, name %s, option %u, out %p stub!\n", iface, debugstr_hstring( name ), option, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT create_parent_directories( const WCHAR *path, UINT32 offset )
{
    WCHAR *copy, *component, *end;
    HRESULT hr = S_OK;
    DWORD attrs, error;

    if (RtlIsDosDeviceName_U( path )) return E_INVALIDARG;
    if (!wcschr( path + offset, '\\' )) return S_OK;
    if (!(copy = wcsdup( path ))) return E_OUTOFMEMORY;

    /* Never create the StorageFolder itself if it has been removed. */
    for (component = copy + offset; (end = wcschr( component, '\\' )); component = end + 1)
    {
        *end = 0;
        if (RtlIsDosDeviceName_U( copy )) hr = E_INVALIDARG;
        else if (!CreateDirectoryW( copy, NULL ))
        {
            error = GetLastError();
            if (error != ERROR_ALREADY_EXISTS) hr = HRESULT_FROM_WIN32( error );
            else if ((attrs = GetFileAttributesW( copy )) == INVALID_FILE_ATTRIBUTES)
                hr = HRESULT_FROM_WIN32( GetLastError() );
            else if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) hr = HRESULT_FROM_WIN32( ERROR_DIRECTORY );
            else if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) hr = E_ACCESSDENIED;
        }
        if (FAILED(hr)) break;
        *end = '\\';
    }
    free( copy );
    return hr;
}

static HRESULT numbered_path( HSTRING path, UINT32 number, HSTRING *out )
{
    const WCHAR *str, *name, *ext;
    UINT32 len, prefix, suffix_len;
    WCHAR suffix[14], *buffer;
    HSTRING_BUFFER handle;
    HRESULT hr;

    str = WindowsGetStringRawBuffer( path, &len );
    name = wcsrchr( str, '\\' ) + 1;
    ext = wcsrchr( name, '.' );
    prefix = ext && ext != name ? ext - str : len;
    suffix_len = swprintf( suffix, ARRAY_SIZE(suffix), L" (%u)", number );
    if (len >= MAXDWORD - suffix_len ||
        (UINT64)len + suffix_len + 1 > (SIZE_MAX - sizeof(HSTRING_HEADER) - sizeof(LONG)) / sizeof(WCHAR))
        return E_OUTOFMEMORY;

    if (FAILED(hr = WindowsPreallocateStringBuffer( len + suffix_len, &buffer, &handle ))) return hr;
    memcpy( buffer, str, prefix * sizeof(WCHAR) );
    memcpy( buffer + prefix, suffix, suffix_len * sizeof(WCHAR) );
    memcpy( buffer + prefix + suffix_len, str + prefix, (len - prefix) * sizeof(WCHAR) );
    if (FAILED(hr = WindowsPromoteStringBuffer( handle, out ))) WindowsDeleteStringBuffer( handle );
    return hr;
}

static HRESULT file_lookup_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct folder_lookup_params *params = folder_lookup_params_from_IUnknown( param );
    IStorageFile *file;
    HSTRING path;
    UINT32 i;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (FAILED(params->path_status)) return params->path_status;
    if (params->disposition != OPEN_EXISTING &&
        FAILED(hr = create_parent_directories( WindowsGetStringRawBuffer( params->path, NULL ), params->offset )))
        return hr;

    /* Claim each name with CREATE_NEW instead of testing for existence first. */
    hr = storage_file_create_with_disposition( params->path, params->disposition, &file );
    for (i = 2; params->unique && i; ++i)
    {
        if (hr != HRESULT_FROM_WIN32( ERROR_FILE_EXISTS ) && hr != HRESULT_FROM_WIN32( ERROR_ALREADY_EXISTS )) break;
        if (FAILED(hr = numbered_path( params->path, i, &path ))) return hr;
        hr = storage_file_create_with_disposition( path, CREATE_NEW, &file );
        WindowsDeleteString( path );
    }
    if (FAILED(hr)) return hr;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)file;
    return S_OK;
}

static HRESULT file_lookup_start( IStorageFolder *iface, HSTRING name, DWORD disposition, BOOL unique,
                                  IAsyncOperation_StorageFile **out )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );
    struct folder_lookup_params *params;
    const WCHAR *path;
    HRESULT hr;
    UINT32 len;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = storage_check_thread_token())) return hr;
    if (!(params = folder_lookup_params_alloc())) return E_OUTOFMEMORY;

    params->disposition = disposition;
    params->unique = unique;
    path = WindowsGetStringRawBuffer( name, &len );
    if (!disposition || wcslen( path ) != len || wcschr( path, '/' ) || !is_relative_path( path ))
        params->path_status = E_INVALIDARG;
    else if (SUCCEEDED(hr = join_path( impl->path, path, len, &params->path )))
        params->offset = WindowsGetStringLen( params->path ) - len;

    if (SUCCEEDED(hr))
        hr = async_operation_storage_file_create( NULL, &params->IUnknown_iface, file_lookup_callback, out );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static HRESULT WINAPI storage_folder_GetFileAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_StorageFile **out )
{
    TRACE( "iface %p, name %s, out %p.\n", iface, debugstr_hstring( name ), out );
    return file_lookup_start( iface, name, OPEN_EXISTING, FALSE, out );
}

static HRESULT WINAPI storage_folder_CreateFileAsyncOverloadDefaultOptions( IStorageFolder *iface, HSTRING name,
        IAsyncOperation_StorageFile **out )
{
    return file_lookup_start( iface, name, CREATE_NEW, FALSE, out );
}

static HRESULT WINAPI storage_folder_CreateFileAsync( IStorageFolder *iface, HSTRING name,
        CreationCollisionOption option, IAsyncOperation_StorageFile **out )
{
    DWORD disposition;

    TRACE( "iface %p, name %s, option %u, out %p.\n", iface, debugstr_hstring( name ), option, out );
    switch (option)
    {
    case CreationCollisionOption_GenerateUniqueName:
    case CreationCollisionOption_FailIfExists: disposition = CREATE_NEW; break;
    case CreationCollisionOption_OpenIfExists: disposition = OPEN_ALWAYS; break;
    case CreationCollisionOption_ReplaceExisting: disposition = CREATE_ALWAYS; break;
    default: disposition = 0; break;
    }
    return file_lookup_start( iface, name, disposition, option == CreationCollisionOption_GenerateUniqueName, out );
}

static HRESULT WINAPI storage_folder_GetFolderAsync( IStorageFolder *iface, HSTRING name,
        IAsyncOperation_StorageFolder **out )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );

    TRACE( "iface %p, name %s, out %p.\n", iface, debugstr_hstring( name ), out );
    return folder_lookup_start( impl->path, name, out );
}

static HRESULT WINAPI storage_folder_GetItemAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_IStorageItem **out )
{
    FIXME( "iface %p, name %s, out %p stub!\n", iface, debugstr_hstring( name ), out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFilesAsyncOverloadDefaultStartAndCount( IStorageFolder *iface,
        IAsyncOperation_IVectorView_StorageFile **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFoldersAsyncOverloadDefaultStartAndCount( IStorageFolder *iface,
        IAsyncOperation_IVectorView_StorageFolder **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetItemsAsyncOverloadDefaultStartAndCount( IStorageFolder *iface,
        IAsyncOperation_IVectorView_IStorageItem **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static const IStorageFolderVtbl storage_folder_vtbl =
{
    storage_folder_QueryInterface,
    storage_folder_AddRef,
    storage_folder_Release,
    storage_folder_GetIids,
    storage_folder_GetRuntimeClassName,
    storage_folder_GetTrustLevel,
    storage_folder_CreateFileAsyncOverloadDefaultOptions,
    storage_folder_CreateFileAsync,
    storage_folder_CreateFolderAsyncOverloadDefaultOptions,
    storage_folder_CreateFolderAsync,
    storage_folder_GetFileAsync,
    storage_folder_GetFolderAsync,
    storage_folder_GetItemAsync,
    storage_folder_GetFilesAsyncOverloadDefaultStartAndCount,
    storage_folder_GetFoldersAsyncOverloadDefaultStartAndCount,
    storage_folder_GetItemsAsyncOverloadDefaultStartAndCount,
};

DEFINE_IINSPECTABLE( storage_item, IStorageItem, struct storage_folder, IStorageFolder_iface )

static HRESULT WINAPI storage_item_RenameAsyncOverloadDefaultOptions( IStorageItem *iface, HSTRING name, IAsyncAction **out )
{
    FIXME( "iface %p, name %s, out %p stub!\n", iface, debugstr_hstring( name ), out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_RenameAsync( IStorageItem *iface, HSTRING name, NameCollisionOption option,
        IAsyncAction **out )
{
    FIXME( "iface %p, name %s, option %u, out %p stub!\n", iface, debugstr_hstring( name ), option, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_DeleteAsyncOverloadDefaultOptions( IStorageItem *iface, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_DeleteAsync( IStorageItem *iface, StorageDeleteOption option, IAsyncAction **out )
{
    FIXME( "iface %p, option %u, out %p stub!\n", iface, option, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_GetBasicPropertiesAsync( IStorageItem *iface, IAsyncOperation_BasicProperties **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_Name( IStorageItem *iface, HSTRING *out )
{
    struct storage_folder *impl = impl_from_IStorageItem( iface );
    const WCHAR *path, *end, *name;
    UINT32 len;

    if (!out) return E_POINTER;
    path = WindowsGetStringRawBuffer( impl->path, &len );
    end = path + len;
    while (end > path && end[-1] == '\\') --end;
    for (name = end; name > path && name[-1] != '\\'; --name);
    return WindowsCreateString( name, end - name, out );
}

static HRESULT WINAPI storage_item_get_Path( IStorageItem *iface, HSTRING *out )
{
    struct storage_folder *impl = impl_from_IStorageItem( iface );

    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl->path, out );
}

static HRESULT WINAPI storage_item_get_Attributes( IStorageItem *iface, FileAttributes *out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_DateCreated( IStorageItem *iface, DateTime *out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_IsOfType( IStorageItem *iface, StorageItemTypes type, boolean *out )
{
    if (!out) return E_POINTER;
    *out = !!(type & StorageItemTypes_Folder);
    return S_OK;
}

static const IStorageItemVtbl storage_item_vtbl =
{
    storage_item_QueryInterface,
    storage_item_AddRef,
    storage_item_Release,
    storage_item_GetIids,
    storage_item_GetRuntimeClassName,
    storage_item_GetTrustLevel,
    storage_item_RenameAsyncOverloadDefaultOptions,
    storage_item_RenameAsync,
    storage_item_DeleteAsyncOverloadDefaultOptions,
    storage_item_DeleteAsync,
    storage_item_GetBasicPropertiesAsync,
    storage_item_get_Name,
    storage_item_get_Path,
    storage_item_get_Attributes,
    storage_item_get_DateCreated,
    storage_item_IsOfType,
};

HRESULT WINAPI __wine_create_storage_folder( HSTRING path, IStorageFolder **out )
{
    struct storage_folder *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = WindowsDuplicateString( path, &impl->path )))
    {
        free( impl );
        return hr;
    }
    impl->IStorageFolder_iface.lpVtbl = &storage_folder_vtbl;
    impl->IStorageItem_iface.lpVtbl = &storage_item_vtbl;
    impl->ref = 1;
    *out = &impl->IStorageFolder_iface;
    return S_OK;
}

static HRESULT folder_lookup_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct folder_lookup_params *params = folder_lookup_params_from_IUnknown( param );
    BY_HANDLE_FILE_INFORMATION info;
    IStorageFolder *folder;
    HANDLE file;
    DWORD error;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    file = CreateFileW( WindowsGetStringRawBuffer( params->path, NULL ), FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS, NULL );
    if (file == INVALID_HANDLE_VALUE)
    {
        error = GetLastError();
        if (error == ERROR_PATH_NOT_FOUND) error = ERROR_FILE_NOT_FOUND;
        return HRESULT_FROM_WIN32( error );
    }

    hr = GetFileInformationByHandle( file, &info ) ? S_OK : HRESULT_FROM_WIN32( GetLastError() );
    CloseHandle( file );
    if (FAILED(hr)) return hr;
    if (!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return HRESULT_FROM_WIN32( ERROR_DIRECTORY );

    if (FAILED(hr = __wine_create_storage_folder( params->path, &folder ))) return hr;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)folder;
    return S_OK;
}

static inline struct storage_folder_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct storage_folder_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct storage_folder_factory *impl = impl_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_IActivationFactory ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IStorageFolderStatics )) *out = &impl->IStorageFolderStatics_iface;
    else return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct storage_folder_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct storage_folder_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IStorageFolderStatics;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return storage_folder_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    return storage_folder_GetTrustLevel( NULL, level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IStorageFolderStatics, struct storage_folder_factory, IActivationFactory_iface )

static HRESULT WINAPI statics_GetFolderFromPathAsync( IStorageFolderStatics *iface, HSTRING path,
        IAsyncOperation_StorageFolder **out )
{
    TRACE( "iface %p, path %s, out %p.\n", iface, debugstr_hstring( path ), out );
    return folder_lookup_start( NULL, path, out );
}

static const IStorageFolderStaticsVtbl storage_folder_statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_GetFolderFromPathAsync,
};

static struct storage_folder_factory factory =
{
    { &factory_vtbl },
    { &storage_folder_statics_vtbl },
    1,
};

IActivationFactory *storage_folder_activation_factory = &factory.IActivationFactory_iface;
