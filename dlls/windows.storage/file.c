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

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

struct storage_file
{
    IStorageFile IStorageFile_iface;
    IStorageItem IStorageItem_iface;
    IInputStreamReference IInputStreamReference_iface;
    IRandomAccessStreamReference IRandomAccessStreamReference_iface;
    LONG ref;
    HSTRING path;
};

static HRESULT open_file( HSTRING path, DWORD access, DWORD flags, HANDLE *out )
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE file;
    DWORD error;
    HRESULT hr;

    file = CreateFileW( WindowsGetStringRawBuffer( path, NULL ), access,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        flags, NULL );
    if (file == INVALID_HANDLE_VALUE)
    {
        error = GetLastError();
        if (error == ERROR_PATH_NOT_FOUND) error = ERROR_FILE_NOT_FOUND;
        return HRESULT_FROM_WIN32( error );
    }

    if (GetFileType( file ) != FILE_TYPE_DISK) hr = E_INVALIDARG;
    else if (!GetFileInformationByHandle( file, &info )) hr = HRESULT_FROM_WIN32( GetLastError() );
    else if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) hr = E_INVALIDARG;
    else
    {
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
    const WCHAR *type = wcsrchr( storage_file_name( impl ), '.' );

    if (!out) return E_POINTER;
    return WindowsCreateString( type, type ? wcslen( type ) : 0, out );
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

static HRESULT WINAPI storage_file_item_RenameAsyncOverloadDefaultOptions( IStorageItem *iface,
        HSTRING name, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_item_RenameAsync( IStorageItem *iface,
        HSTRING name, NameCollisionOption option, IAsyncAction **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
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

static HRESULT WINAPI storage_file_item_GetBasicPropertiesAsync( IStorageItem *iface,
        IAsyncOperation_BasicProperties **out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_file_item_get_Name( IStorageItem *iface, HSTRING *out )
{
    struct storage_file *impl = impl_from_IStorageItem( iface );
    const WCHAR *name = storage_file_name( impl );

    if (!out) return E_POINTER;
    return WindowsCreateString( name, wcslen( name ), out );
}

static HRESULT WINAPI storage_file_item_get_Path( IStorageItem *iface, HSTRING *out )
{
    struct storage_file *impl = impl_from_IStorageItem( iface );

    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl->path, out );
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
    if (FAILED(hr = open_file( impl->path, GENERIC_READ, FILE_FLAG_SEQUENTIAL_SCAN, &file ))) return hr;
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

HRESULT storage_file_create( HSTRING path, IStorageFile **out )
{
    struct storage_file *impl;
    HANDLE file;
    HRESULT hr;

    /* The lookup checks the file at its path but does not keep a handle open. */
    if (FAILED(hr = open_file( path, FILE_READ_ATTRIBUTES, FILE_FLAG_BACKUP_SEMANTICS, &file ))) return hr;
    CloseHandle( file );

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
    impl->ref = 1;
    *out = &impl->IStorageFile_iface;
    return S_OK;
}
