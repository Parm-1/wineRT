/* WinRT StorageFile implementation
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

WINE_DEFAULT_DEBUG_CHANNEL(storage);

struct storage_file
{
    IStorageFile IStorageFile_iface;
    IStorageItem IStorageItem_iface;
    IInputStreamReference IInputStreamReference_iface;
    IRandomAccessStreamReference IRandomAccessStreamReference_iface;
    LONG ref;
    HSTRING path;
    HANDLE package_root;
    UINT32 relative_offset;
    SRWLOCK lock;
    BY_HANDLE_FILE_INFORMATION metadata;
};

static HRESULT open_file( HSTRING path, DWORD access, DWORD sharing, DWORD disposition, DWORD flags,
                          HANDLE *out, BY_HANDLE_FILE_INFORMATION *metadata )
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE file;
    DWORD error;
    HRESULT hr;

    file = CreateFileW( WindowsGetStringRawBuffer( path, NULL ), access,
                        sharing, NULL, disposition, flags, NULL );
    if (file == INVALID_HANDLE_VALUE)
    {
        error = GetLastError();
        if (error == ERROR_PATH_NOT_FOUND) error = ERROR_FILE_NOT_FOUND;
        return HRESULT_FROM_WIN32( error );
    }

    if (GetFileType( file ) != FILE_TYPE_DISK) hr = E_INVALIDARG;
    else if (!GetFileInformationByHandle( file, &info )) hr = HRESULT_FROM_WIN32( GetLastError() );
    else if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) hr = E_INVALIDARG;
    else if ((flags & FILE_FLAG_OPEN_REPARSE_POINT) && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        hr = E_ACCESSDENIED;
    else
    {
        if (metadata) *metadata = info;
        *out = file;
        return S_OK;
    }

    CloseHandle( file );
    return hr;
}

static inline struct storage_file *impl_from_IStorageFile( IStorageFile *iface )
{
    return CONTAINING_RECORD( iface, struct storage_file, IStorageFile_iface );
}

static HRESULT WINAPI storage_file_QueryInterface( IStorageFile *iface, REFIID iid, void **out )
{
    struct storage_file *impl = impl_from_IStorageFile( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_IStorageFile ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IStorageItem )) *out = &impl->IStorageItem_iface;
    else if (IsEqualIID( iid, &IID_IInputStreamReference )) *out = &impl->IInputStreamReference_iface;
    else if (IsEqualIID( iid, &IID_IRandomAccessStreamReference )) *out = &impl->IRandomAccessStreamReference_iface;
    else return E_NOINTERFACE;

    IStorageFile_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI storage_file_AddRef( IStorageFile *iface )
{
    struct storage_file *impl = impl_from_IStorageFile( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI storage_file_Release( IStorageFile *iface )
{
    struct storage_file *impl = impl_from_IStorageFile( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->package_root) CloseHandle( impl->package_root );
        WindowsDeleteString( impl->path );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI storage_file_GetIids( IStorageFile *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 4 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IStorageFile;
    (*iids)[1] = IID_IStorageItem;
    (*iids)[2] = IID_IInputStreamReference;
    (*iids)[3] = IID_IRandomAccessStreamReference;
    *count = 4;
    return S_OK;
}

static HRESULT WINAPI storage_file_GetRuntimeClassName( IStorageFile *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Storage_StorageFile,
                                ARRAY_SIZE(RuntimeClass_Windows_Storage_StorageFile) - 1, name );
}

static HRESULT WINAPI storage_file_GetTrustLevel( IStorageFile *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static const WCHAR *storage_file_name( struct storage_file *impl )
{
    return wcsrchr( WindowsGetStringRawBuffer( impl->path, NULL ), '\\' ) + 1;
}

static HRESULT WINAPI storage_file_get_FileType( IStorageFile *iface, HSTRING *out )
{
    struct storage_file *impl = impl_from_IStorageFile( iface );
    const WCHAR *type;
    HRESULT hr;

    if (!out) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    type = wcsrchr( storage_file_name( impl ), '.' );
    hr = WindowsCreateString( type, type ? wcslen( type ) : 0, out );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI storage_file_get_ContentType( IStorageFile *iface, HSTRING *out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_OpenAsync( IStorageFile *iface,
        FileAccessMode mode, IAsyncOperation_IRandomAccessStream **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_OpenTransactedWriteAsync( IStorageFile *iface,
        IAsyncOperation_StorageStreamTransaction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_CopyOverloadDefaultNameAndOptions( IStorageFile *iface,
        IStorageFolder *folder, IAsyncOperation_StorageFile **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_CopyOverloadDefaultOptions( IStorageFile *iface,
        IStorageFolder *folder, HSTRING name, IAsyncOperation_StorageFile **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_CopyOverload( IStorageFile *iface,
        IStorageFolder *folder, HSTRING name, NameCollisionOption option, IAsyncOperation_StorageFile **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_CopyAndReplaceAsync( IStorageFile *iface,
        IStorageFile *file, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_MoveOverloadDefaultNameAndOptions( IStorageFile *iface,
        IStorageFolder *folder, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_MoveOverloadDefaultOptions( IStorageFile *iface,
        IStorageFolder *folder, HSTRING name, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_MoveOverload( IStorageFile *iface,
        IStorageFolder *folder, HSTRING name, NameCollisionOption option, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_MoveAndReplaceAsync( IStorageFile *iface,
        IStorageFile *file, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static const IStorageFileVtbl storage_file_vtbl =
{
    storage_file_QueryInterface,
    storage_file_AddRef,
    storage_file_Release,
    storage_file_GetIids,
    storage_file_GetRuntimeClassName,
    storage_file_GetTrustLevel,
    storage_file_get_FileType,
    storage_file_get_ContentType,
    storage_file_OpenAsync,
    storage_file_OpenTransactedWriteAsync,
    storage_file_CopyOverloadDefaultNameAndOptions,
    storage_file_CopyOverloadDefaultOptions,
    storage_file_CopyOverload,
    storage_file_CopyAndReplaceAsync,
    storage_file_MoveOverloadDefaultNameAndOptions,
    storage_file_MoveOverloadDefaultOptions,
    storage_file_MoveOverload,
    storage_file_MoveAndReplaceAsync,
};

DEFINE_IINSPECTABLE( storage_file_item, IStorageItem, struct storage_file, IStorageFile_iface )

HRESULT storage_file_numbered_path( HSTRING path, UINT32 number, HSTRING *out )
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

struct rename_params
{
    IUnknown IUnknown_iface;
    LONG ref;
    struct storage_file *file;
    HSTRING name;
    NameCollisionOption option;
};

static void rename_params_destroy( struct rename_params *params )
{
    IStorageFile_Release( &params->file->IStorageFile_iface );
    WindowsDeleteString( params->name );
    free( params );
}

DEFINE_ASYNC_PARAMS( rename_params )

static HRESULT rename_handle( HANDLE handle, HSTRING path, BOOL replace )
{
    FILE_RENAME_INFO *info;
    const WCHAR *dest;
    UINT32 length;
    DWORD size;
    HRESULT hr;

    dest = WindowsGetStringRawBuffer( path, &length );
    if (length > (MAXDWORD - sizeof(*info)) / sizeof(WCHAR)) return E_OUTOFMEMORY;
    size = sizeof(*info) + length * sizeof(WCHAR);
    if (!(info = calloc( 1, size ))) return E_OUTOFMEMORY;
    info->ReplaceIfExists = replace;
    info->FileNameLength = length * sizeof(WCHAR);
    memcpy( info->FileName, dest, info->FileNameLength );
    hr = SetFileInformationByHandle( handle, FileRenameInfo, info, size ) ? S_OK : HRESULT_FROM_WIN32( GetLastError() );
    free( info );
    return hr;
}

/* The caller holds the file lock until both the handle and the object's
 * path identify the new name. Previously returned strings stay valid. */
static HRESULT rename_file( struct storage_file *file, HSTRING target, NameCollisionOption option )
{
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    BY_HANDLE_FILE_INFORMATION metadata;
    HSTRING dest;
    HANDLE handle;
    HRESULT hr;
    UINT32 i;

    if (FAILED(hr = open_file( file->path, DELETE | FILE_READ_ATTRIBUTES, share, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, &handle, &metadata )))
        return hr;

    for (i = 1; i; ++i)
    {
        if (i == 1) hr = WindowsDuplicateString( target, &dest );
        else hr = storage_file_numbered_path( target, i, &dest );
        if (FAILED(hr)) break;
        hr = rename_handle( handle, dest, option == NameCollisionOption_ReplaceExisting );
        if (SUCCEEDED(hr))
        {
            WindowsDeleteString( file->path );
            file->path = dest;
            file->metadata = metadata;
            break;
        }
        WindowsDeleteString( dest );
        if (option != NameCollisionOption_GenerateUniqueName ||
            (hr != HRESULT_FROM_WIN32( ERROR_ALREADY_EXISTS ) && hr != HRESULT_FROM_WIN32( ERROR_FILE_EXISTS ))) break;
    }
    CloseHandle( handle );
    return hr;
}

static HRESULT rename_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct rename_params *params = rename_params_from_IUnknown( param );
    struct storage_file *file = params->file;
    const WCHAR *name;
    UINT32 length, prefix, i;
    HSTRING parent, target;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (file->package_root) return E_ACCESSDENIED;
    name = WindowsGetStringRawBuffer( params->name, &length );
    if ((UINT32)params->option > NameCollisionOption_FailIfExists || !length ||
        name[length - 1] == '.' || name[length - 1] == ' ' || wcspbrk( name, L"\\/:<>\"|?*" ) ||
        RtlIsDosDeviceName_U( name )) return E_INVALIDARG;
    for (i = 0; i < length; ++i)
        if (name[i] < ' ') return E_INVALIDARG;

    AcquireSRWLockExclusive( &file->lock );
    prefix = storage_file_name( file ) - WindowsGetStringRawBuffer( file->path, NULL );
    if (length >= MAXDWORD - prefix ||
        (UINT64)prefix + length + 1 > (SIZE_MAX - sizeof(HSTRING_HEADER) - sizeof(LONG)) / sizeof(WCHAR))
        hr = E_OUTOFMEMORY;
    else if (SUCCEEDED(hr = WindowsSubstringWithSpecifiedLength( file->path, 0, prefix, &parent )))
    {
        if (SUCCEEDED(hr = WindowsConcatString( parent, params->name, &target )))
        {
            hr = rename_file( file, target, params->option );
            WindowsDeleteString( target );
        }
        WindowsDeleteString( parent );
    }
    ReleaseSRWLockExclusive( &file->lock );
    return hr;
}

static HRESULT WINAPI storage_file_item_RenameAsync( IStorageItem *iface,
        HSTRING name, NameCollisionOption option, IAsyncAction **out )
{
    struct rename_params *params;
    HRESULT hr;

    TRACE( "iface %p, name %s, option %u, out %p.\n", iface, debugstr_hstring(name), option, out );
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = storage_check_thread_token())) return hr;
    if (!(params = rename_params_alloc())) return E_OUTOFMEMORY;
    params->file = impl_from_IStorageItem( iface );
    IStorageFile_AddRef( &params->file->IStorageFile_iface );
    params->option = option;
    if (SUCCEEDED(hr = WindowsDuplicateString( name, &params->name )))
        hr = async_write_action_create( &params->IUnknown_iface, rename_callback, out );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static HRESULT WINAPI storage_file_item_RenameAsyncOverloadDefaultOptions( IStorageItem *iface,
        HSTRING name, IAsyncAction **out )
{
    return storage_file_item_RenameAsync( iface, name, NameCollisionOption_FailIfExists, out );
}

static HRESULT WINAPI storage_file_item_DeleteAsyncOverloadDefaultOptions( IStorageItem *iface,
        IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_item_DeleteAsync( IStorageItem *iface,
        StorageDeleteOption option, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

struct basic_properties
{
    IBasicProperties IBasicProperties_iface;
    LONG ref;
    UINT64 size;
    DateTime modified;
    DateTime item_date;
};

static inline struct basic_properties *impl_from_IBasicProperties( IBasicProperties *iface )
{
    return CONTAINING_RECORD( iface, struct basic_properties, IBasicProperties_iface );
}

static HRESULT WINAPI properties_QueryInterface( IBasicProperties *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IInspectable ) &&
        !IsEqualIID( iid, &IID_IAgileObject ) && !IsEqualIID( iid, &IID_IBasicProperties )) return E_NOINTERFACE;

    *out = iface;
    IBasicProperties_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI properties_AddRef( IBasicProperties *iface )
{
    return InterlockedIncrement( &impl_from_IBasicProperties( iface )->ref );
}

static ULONG WINAPI properties_Release( IBasicProperties *iface )
{
    struct basic_properties *impl = impl_from_IBasicProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI properties_GetIids( IBasicProperties *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    **iids = IID_IBasicProperties;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI properties_GetRuntimeClassName( IBasicProperties *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Storage_FileProperties_BasicProperties,
                                ARRAY_SIZE(RuntimeClass_Windows_Storage_FileProperties_BasicProperties) - 1, out );
}

static HRESULT WINAPI properties_GetTrustLevel( IBasicProperties *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI properties_get_Size( IBasicProperties *iface, UINT64 *out )
{
    if (!out) return E_POINTER;
    *out = impl_from_IBasicProperties( iface )->size;
    return S_OK;
}

static HRESULT WINAPI properties_get_DateModified( IBasicProperties *iface, DateTime *out )
{
    if (!out) return E_POINTER;
    *out = impl_from_IBasicProperties( iface )->modified;
    return S_OK;
}

static HRESULT WINAPI properties_get_ItemDate( IBasicProperties *iface, DateTime *out )
{
    if (!out) return E_POINTER;
    *out = impl_from_IBasicProperties( iface )->item_date;
    return S_OK;
}

static const IBasicPropertiesVtbl properties_vtbl =
{
    properties_QueryInterface,
    properties_AddRef,
    properties_Release,
    properties_GetIids,
    properties_GetRuntimeClassName,
    properties_GetTrustLevel,
    properties_get_Size,
    properties_get_DateModified,
    properties_get_ItemDate,
};

static HRESULT open_package_file( HANDLE root, const WCHAR *relative, BY_HANDLE_FILE_INFORMATION *info )
{
    HANDLE handle;
    HRESULT hr;

    if (FAILED(hr = storage_file_open_package_path( root, relative, FILE_READ_ATTRIBUTES, &handle ))) return hr;
    if (!GetFileInformationByHandle( handle, info )) hr = HRESULT_FROM_WIN32( GetLastError() );
    CloseHandle( handle );
    return hr;
}

static HRESULT read_metadata( struct storage_file *file, BY_HANDLE_FILE_INFORMATION *info )
{
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE handle;
    HRESULT hr;

    if (file->package_root)
    {
        const WCHAR *relative = WindowsGetStringRawBuffer( file->path, NULL ) + file->relative_offset;
        return open_package_file( file->package_root, relative, info );
    }
    hr = open_file( file->path, FILE_READ_ATTRIBUTES, share, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, &handle, info );
    if (SUCCEEDED(hr)) CloseHandle( handle );
    return hr;
}

static DateTime filetime_to_datetime( FILETIME time )
{
    return (DateTime){((UINT64)time.dwHighDateTime << 32) | time.dwLowDateTime};
}

static HRESULT get_properties_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct storage_file *file = impl_from_IStorageFile( (IStorageFile *)invoker );
    struct basic_properties *props;
    BY_HANDLE_FILE_INFORMATION info;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    /* Keep the last successful snapshot if the file has since disappeared.
     * Access errors and directories replacing the file are still errors. */
    AcquireSRWLockExclusive( &file->lock );
    hr = read_metadata( file, &info );
    if (SUCCEEDED(hr)) file->metadata = info;
    else if (hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ))
    {
        info = file->metadata;
        hr = S_OK;
    }
    ReleaseSRWLockExclusive( &file->lock );
    if (FAILED(hr)) return hr;

    if (!(props = malloc( sizeof(*props) ))) return E_OUTOFMEMORY;
    props->IBasicProperties_iface.lpVtbl = &properties_vtbl;
    props->ref = 1;
    props->size = ((UINT64)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    props->modified = filetime_to_datetime( info.ftLastWriteTime );
    props->item_date = filetime_to_datetime( info.ftCreationTime );
    if (!props->item_date.UniversalTime) props->item_date = props->modified;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)&props->IBasicProperties_iface;
    return S_OK;
}

static HRESULT WINAPI storage_file_item_GetBasicPropertiesAsync( IStorageItem *iface,
        IAsyncOperation_BasicProperties **out )
{
    struct storage_file *impl = impl_from_IStorageItem( iface );
    HRESULT hr;

    TRACE( "iface %p, out %p.\n", iface, out );
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = storage_check_thread_token())) return hr;
    return async_operation_basic_properties_create( (IUnknown *)&impl->IStorageFile_iface, NULL,
                                                    get_properties_callback, out );
}

static HRESULT WINAPI storage_file_item_get_Name( IStorageItem *iface, HSTRING *out )
{
    struct storage_file *impl = impl_from_IStorageItem( iface );
    const WCHAR *name;
    HRESULT hr;

    if (!out) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    name = storage_file_name( impl );
    hr = WindowsCreateString( name, wcslen( name ), out );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI storage_file_item_get_Path( IStorageItem *iface, HSTRING *out )
{
    struct storage_file *impl = impl_from_IStorageItem( iface );
    HRESULT hr;

    if (!out) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = WindowsDuplicateString( impl->path, out );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI storage_file_item_get_Attributes( IStorageItem *iface, FileAttributes *out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = 0;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_item_get_DateCreated( IStorageItem *iface, DateTime *out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = (DateTime){0};
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_item_IsOfType( IStorageItem *iface, StorageItemTypes type, boolean *out )
{
    if (!out) return E_POINTER;
    *out = !!(type & StorageItemTypes_File);
    return S_OK;
}

static const IStorageItemVtbl storage_file_item_vtbl =
{
    storage_file_item_QueryInterface,
    storage_file_item_AddRef,
    storage_file_item_Release,
    storage_file_item_GetIids,
    storage_file_item_GetRuntimeClassName,
    storage_file_item_GetTrustLevel,
    storage_file_item_RenameAsyncOverloadDefaultOptions,
    storage_file_item_RenameAsync,
    storage_file_item_DeleteAsyncOverloadDefaultOptions,
    storage_file_item_DeleteAsync,
    storage_file_item_GetBasicPropertiesAsync,
    storage_file_item_get_Name,
    storage_file_item_get_Path,
    storage_file_item_get_Attributes,
    storage_file_item_get_DateCreated,
    storage_file_item_IsOfType,
};

DEFINE_IINSPECTABLE( storage_file_random_access, IRandomAccessStreamReference, struct storage_file, IStorageFile_iface )

static HRESULT WINAPI storage_file_random_access_OpenReadAsync( IRandomAccessStreamReference *iface,
        IAsyncOperation_IRandomAccessStreamWithContentType **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static const IRandomAccessStreamReferenceVtbl storage_file_random_access_vtbl =
{
    storage_file_random_access_QueryInterface,
    storage_file_random_access_AddRef,
    storage_file_random_access_Release,
    storage_file_random_access_GetIids,
    storage_file_random_access_GetRuntimeClassName,
    storage_file_random_access_GetTrustLevel,
    storage_file_random_access_OpenReadAsync,
};

DEFINE_IINSPECTABLE( storage_file_sequential, IInputStreamReference, struct storage_file, IStorageFile_iface )

static HRESULT open_sequential_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct storage_file *impl = impl_from_IStorageFile( (IStorageFile *)invoker );
    IInputStream *stream;
    HANDLE file;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (impl->package_root)
    {
        const WCHAR *path = WindowsGetStringRawBuffer( impl->path, NULL ) + impl->relative_offset;
        hr = storage_file_open_package_path( impl->package_root, path, GENERIC_READ, &file );
    }
    else
    {
        AcquireSRWLockShared( &impl->lock );
        hr = open_file( impl->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, &file, NULL );
        ReleaseSRWLockShared( &impl->lock );
    }
    if (FAILED(hr)) return hr;
    if (FAILED(hr = file_input_stream_create( file, &stream )))
    {
        CloseHandle( file );
        return hr;
    }

    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)stream;
    return S_OK;
}

static HRESULT WINAPI storage_file_sequential_OpenSequentialReadAsync( IInputStreamReference *iface,
        IAsyncOperation_IInputStream **out )
{
    struct storage_file *impl = impl_from_IInputStreamReference( iface );
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = storage_check_thread_token())) return hr;

    return async_operation_input_stream_create( (IUnknown *)&impl->IStorageFile_iface, NULL,
                                                open_sequential_callback, out );
}

static const IInputStreamReferenceVtbl storage_file_sequential_vtbl =
{
    storage_file_sequential_QueryInterface,
    storage_file_sequential_AddRef,
    storage_file_sequential_Release,
    storage_file_sequential_GetIids,
    storage_file_sequential_GetRuntimeClassName,
    storage_file_sequential_GetTrustLevel,
    storage_file_sequential_OpenSequentialReadAsync,
};

static HRESULT create_storage_file( HSTRING path, HANDLE root, UINT32 relative_offset,
                                    const BY_HANDLE_FILE_INFORMATION *metadata, IStorageFile **out )
{
    struct storage_file *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = WindowsDuplicateString( path, &impl->path )))
    {
        free( impl );
        return hr;
    }

    impl->IStorageFile_iface.lpVtbl = &storage_file_vtbl;
    impl->IStorageItem_iface.lpVtbl = &storage_file_item_vtbl;
    impl->IInputStreamReference_iface.lpVtbl = &storage_file_sequential_vtbl;
    impl->IRandomAccessStreamReference_iface.lpVtbl = &storage_file_random_access_vtbl;
    impl->package_root = root;
    impl->relative_offset = relative_offset;
    impl->metadata = *metadata;
    impl->ref = 1;
    *out = &impl->IStorageFile_iface;
    return S_OK;
}

HRESULT storage_file_create_with_disposition( HSTRING path, DWORD disposition, IStorageFile **out )
{
    BY_HANDLE_FILE_INFORMATION info;
    DWORD flags = disposition == OPEN_EXISTING ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_OPEN_REPARSE_POINT;
    DWORD access = FILE_READ_ATTRIBUTES;
    HANDLE file;
    HRESULT hr;

    /* Validate the handle before truncating a replacement. */
    if (disposition == CREATE_ALWAYS) access |= GENERIC_WRITE;
    if (FAILED(hr = open_file( path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               disposition == CREATE_ALWAYS ? OPEN_ALWAYS : disposition, flags, &file, &info ))) return hr;
    if (disposition == CREATE_ALWAYS && (!SetEndOfFile( file ) || !GetFileInformationByHandle( file, &info )))
        hr = HRESULT_FROM_WIN32( GetLastError() );
    else hr = create_storage_file( path, NULL, 0, &info, out );
    CloseHandle( file );
    return hr;
}

HRESULT storage_file_create( HSTRING path, IStorageFile **out )
{
    return storage_file_create_with_disposition( path, OPEN_EXISTING, out );
}

HRESULT storage_file_open_for_write( IStorageFile *file, HANDLE *out )
{
    struct storage_file *impl;
    HRESULT hr;

    if (file->lpVtbl != &storage_file_vtbl) return E_NOTIMPL;
    impl = impl_from_IStorageFile( file );
    if (impl->package_root) return E_ACCESSDENIED;
    AcquireSRWLockShared( &impl->lock );
    hr = open_file( impl->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, out, NULL );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

/* The StorageFile takes ownership of root only on success. */
HRESULT storage_file_create_from_package( HANDLE root, HSTRING path, UINT32 relative_offset, IStorageFile **out )
{
    const WCHAR *relative = WindowsGetStringRawBuffer( path, NULL ) + relative_offset;
    BY_HANDLE_FILE_INFORMATION info;
    HRESULT hr;

    if (FAILED(hr = open_package_file( root, relative, &info ))) return hr;
    return create_storage_file( path, root, relative_offset, &info, out );
}

struct storage_file_factory
{
    IActivationFactory IActivationFactory_iface;
    IStorageFileStatics IStorageFileStatics_iface;
    LONG ref;
};

static inline struct storage_file_factory *factory_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct storage_file_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct storage_file_factory *factory = factory_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_IActivationFactory ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IStorageFileStatics ))
        *out = &factory->IStorageFileStatics_iface;
    else return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &factory_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &factory_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IStorageFileStatics;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_Storage_StorageFile,
                                ARRAY_SIZE(RuntimeClass_Windows_Storage_StorageFile) - 1, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl storage_file_factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IStorageFileStatics, struct storage_file_factory, IActivationFactory_iface )

static HRESULT WINAPI statics_GetFileFromApplicationUriAsync( IStorageFileStatics *iface, IUriRuntimeClass *uri,
        IAsyncOperation_StorageFile **out )
{
    TRACE( "iface %p, uri %p, out %p.\n", iface, uri, out );
    return storage_file_get_from_application_uri( uri, out );
}

struct file_lookup_params
{
    IUnknown IUnknown_iface;
    LONG ref;
    HSTRING path;
};

static void file_lookup_params_destroy( struct file_lookup_params *params )
{
    WindowsDeleteString( params->path );
    free( params );
}

DEFINE_ASYNC_PARAMS( file_lookup_params )

static HRESULT file_lookup_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct file_lookup_params *params = file_lookup_params_from_IUnknown( param );
    IStorageFile *file;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (FAILED(hr = storage_file_create( params->path, &file ))) return hr;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)file;
    return S_OK;
}

static HRESULT WINAPI statics_GetFileFromPathAsync( IStorageFileStatics *iface, HSTRING path,
        IAsyncOperation_StorageFile **out )
{
    struct file_lookup_params *params;
    const WCHAR *buffer;
    UINT32 length;
    HRESULT hr;

    TRACE( "iface %p, path %s, out %p.\n", iface, debugstr_hstring( path ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    buffer = WindowsGetStringRawBuffer( path, &length );
    if (wcslen( buffer ) != length || wcschr( buffer, '/' ) ||
            !storage_is_absolute_path( buffer, length )) return E_INVALIDARG;
    if (FAILED(hr = storage_check_thread_token())) return hr;

    if (!(params = file_lookup_params_alloc())) return E_OUTOFMEMORY;
    if (SUCCEEDED(hr = WindowsDuplicateString( path, &params->path )))
        hr = async_operation_storage_file_create( NULL, &params->IUnknown_iface, file_lookup_callback, out );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

#define STATICS_STUB( method, args ) \
static HRESULT WINAPI statics_##method args \
{ \
    FIXME( "iface %p, out %p stub!\n", iface, out ); \
    if (out) *out = NULL; \
    return E_NOTIMPL; \
}

STATICS_STUB( CreateStreamedFileAsync, (IStorageFileStatics *iface, HSTRING name,
        IStreamedFileDataRequestedHandler *handler, IRandomAccessStreamReference *thumbnail,
        IAsyncOperation_StorageFile **out) )
STATICS_STUB( ReplaceWithStreamedFileAsync, (IStorageFileStatics *iface, IStorageFile *file,
        IStreamedFileDataRequestedHandler *handler, IRandomAccessStreamReference *thumbnail,
        IAsyncOperation_StorageFile **out) )
STATICS_STUB( CreateStreamedFileFromUriAsync, (IStorageFileStatics *iface, HSTRING name,
        IUriRuntimeClass *uri, IRandomAccessStreamReference *thumbnail, IAsyncOperation_StorageFile **out) )
STATICS_STUB( ReplaceWithStreamedFileFromUriAsync, (IStorageFileStatics *iface, IStorageFile *file,
        IUriRuntimeClass *uri, IRandomAccessStreamReference *thumbnail, IAsyncOperation_StorageFile **out) )
#undef STATICS_STUB

static const IStorageFileStaticsVtbl storage_file_statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_GetFileFromPathAsync,
    statics_GetFileFromApplicationUriAsync,
    statics_CreateStreamedFileAsync,
    statics_ReplaceWithStreamedFileAsync,
    statics_CreateStreamedFileFromUriAsync,
    statics_ReplaceWithStreamedFileFromUriAsync,
};

static struct storage_file_factory storage_file_factory =
{
    { &storage_file_factory_vtbl },
    { &storage_file_statics_vtbl },
    1,
};

IActivationFactory *storage_file_activation_factory = &storage_file_factory.IActivationFactory_iface;
