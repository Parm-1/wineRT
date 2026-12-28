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
    HANDLE package_root;
    UINT32 relative_offset;
};

static HRESULT open_file( HSTRING path, DWORD access, DWORD sharing, DWORD disposition, DWORD flags, HANDLE *out )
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
    if (impl->package_root)
    {
        const WCHAR *path = WindowsGetStringRawBuffer( impl->path, NULL ) + impl->relative_offset;
        hr = storage_file_open_package_path( impl->package_root, path, GENERIC_READ, &file );
    }
    else hr = open_file( impl->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, &file );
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

static HRESULT create_storage_file( HSTRING path, HANDLE root, UINT32 relative_offset, IStorageFile **out )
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
    impl->ref = 1;
    *out = &impl->IStorageFile_iface;
    return S_OK;
}

HRESULT storage_file_create_with_disposition( HSTRING path, DWORD disposition, IStorageFile **out )
{
    DWORD flags = disposition == OPEN_EXISTING ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_OPEN_REPARSE_POINT;
    DWORD access = FILE_READ_ATTRIBUTES;
    HANDLE file;
    HRESULT hr;

    /* Validate the handle before truncating a replacement. */
    if (disposition == CREATE_ALWAYS) access |= GENERIC_WRITE;
    if (FAILED(hr = open_file( path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               disposition == CREATE_ALWAYS ? OPEN_ALWAYS : disposition, flags, &file ))) return hr;
    if (disposition == CREATE_ALWAYS && !SetEndOfFile( file )) hr = HRESULT_FROM_WIN32( GetLastError() );
    else hr = create_storage_file( path, NULL, 0, out );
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

    if (file->lpVtbl != &storage_file_vtbl) return E_NOTIMPL;
    impl = impl_from_IStorageFile( file );
    if (impl->package_root) return E_ACCESSDENIED;
    return open_file( impl->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, out );
}

/* The StorageFile takes ownership of root only on success. */
HRESULT storage_file_create_from_package( HANDLE root, HSTRING path, UINT32 relative_offset, IStorageFile **out )
{
    const WCHAR *relative = WindowsGetStringRawBuffer( path, NULL ) + relative_offset;
    HANDLE file;
    HRESULT hr;

    if (FAILED(hr = storage_file_open_package_path( root, relative, FILE_READ_ATTRIBUTES, &file ))) return hr;
    CloseHandle( file );
    return create_storage_file( path, root, relative_offset, out );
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
