/* WinRT StorageFolder tests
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

#define COBJMACROS
#include "wine/test.h"
#include "roapi.h"
#include "winstring.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage
#include "windows.storage.h"

struct folder_handler
{
    IAsyncOperationCompletedHandler_StorageFolder IAsyncOperationCompletedHandler_StorageFolder_iface;
    LONG ref;
    HANDLE event;
    void *operation;
    AsyncStatus status;
    DWORD thread;
    HRESULT apartment_hr;
    APTTYPE apartment;
    APTTYPEQUALIFIER qualifier;
};

static struct folder_handler *impl_from_handler( IAsyncOperationCompletedHandler_StorageFolder *iface )
{
    return CONTAINING_RECORD( iface, struct folder_handler, IAsyncOperationCompletedHandler_StorageFolder_iface );
}

static HRESULT WINAPI handler_QueryInterface( IAsyncOperationCompletedHandler_StorageFolder *iface,
        REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IAgileObject ) &&
        !IsEqualIID( iid, &IID_IAsyncOperationCompletedHandler_StorageFolder )) return E_NOINTERFACE;

    IAsyncOperationCompletedHandler_StorageFolder_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI handler_AddRef( IAsyncOperationCompletedHandler_StorageFolder *iface )
{
    struct folder_handler *impl = impl_from_handler( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI handler_Release( IAsyncOperationCompletedHandler_StorageFolder *iface )
{
    struct folder_handler *impl = impl_from_handler( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        CloseHandle( impl->event );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI handler_Invoke( IAsyncOperationCompletedHandler_StorageFolder *iface,
        IAsyncOperation_StorageFolder *operation, AsyncStatus status )
{
    struct folder_handler *impl = impl_from_handler( iface );

    ok( !impl->operation, "Completion was invoked more than once.\n" );
    impl->operation = operation;
    impl->status = status;
    impl->thread = GetCurrentThreadId();
    impl->apartment_hr = CoGetApartmentType( &impl->apartment, &impl->qualifier );
    SetEvent( impl->event );
    return S_OK;
}

static const IAsyncOperationCompletedHandler_StorageFolderVtbl handler_vtbl =
{
    handler_QueryInterface,
    handler_AddRef,
    handler_Release,
    handler_Invoke,
};

/* Consumes the caller's initial operation reference. */
static IStorageFolder *await_folder( IAsyncOperation_StorageFolder *operation, DWORD expected_error )
{
    IAsyncOperation_StorageFolder *retained = NULL;
    IAsyncOperationCompletedHandler_StorageFolder *handler;
    IStorageFolder *folder = NULL;
    IAsyncInfo *info = NULL;
    struct folder_handler *impl;
    HRESULT hr, error = E_UNEXPECTED, expected = HRESULT_FROM_WIN32( expected_error );
    AsyncStatus status = Started, expected_status = expected_error ? Error : Completed;
    DWORD wait;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        ok( 0, "Failed to allocate completion handler.\n" );
        IAsyncOperation_StorageFolder_Release( operation );
        return NULL;
    }
    impl->IAsyncOperationCompletedHandler_StorageFolder_iface.lpVtbl = &handler_vtbl;
    impl->ref = 1;
    impl->event = CreateEventW( NULL, TRUE, FALSE, NULL );
    ok( !!impl->event, "CreateEventW failed, error %lu.\n", GetLastError() );
    handler = &impl->IAsyncOperationCompletedHandler_StorageFolder_iface;

    hr = IAsyncOperation_StorageFolder_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "QueryInterface(IAsyncInfo) returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && impl->event)
    {
        hr = IAsyncOperation_StorageFolder_put_Completed( operation, handler );
        ok( hr == S_OK, "put_Completed returned %#lx.\n", hr );
    }
    IAsyncOperation_StorageFolder_Release( operation );
    if (!info || FAILED(hr) || !impl->event) goto done;

    wait = WaitForSingleObject( impl->event, 5000 );
    ok( wait == WAIT_OBJECT_0, "Waiting for completion returned %lu.\n", wait );
    if (wait != WAIT_OBJECT_0) goto done;

    ok( impl->status == expected_status, "Completion status %d, expected %d.\n", impl->status, expected_status );
    ok( impl->apartment_hr == S_OK && impl->apartment == APTTYPE_MTA,
        "Completion apartment result %#lx, type %d, qualifier %d.\n", impl->apartment_hr, impl->apartment, impl->qualifier );
    trace( "Completion used %s MTA thread, status %d.\n",
           impl->thread == GetCurrentThreadId() ? "the caller's" : "a separate", impl->status );

    hr = IAsyncInfo_get_Status( info, &status );
    ok( hr == S_OK && status == expected_status, "Status returned %#lx, value %d.\n", hr, status );
    hr = IAsyncInfo_get_ErrorCode( info, &error );
    ok( hr == S_OK && error == expected, "ErrorCode returned %#lx, value %#lx, expected %#lx.\n", hr, error, expected );

    hr = IAsyncInfo_QueryInterface( info, &IID_IAsyncOperation_StorageFolder, (void **)&retained );
    ok( hr == S_OK && retained == impl->operation, "QueryInterface returned %#lx, %p, completion operation %p.\n",
        hr, retained, impl->operation );
    if (SUCCEEDED(hr))
    {
        folder = (void *)0xdeadbeef;
        hr = IAsyncOperation_StorageFolder_GetResults( retained, &folder );
        ok( hr == expected, "GetResults returned %#lx, expected %#lx.\n", hr, expected );
        ok( expected_error ? !folder : !!folder, "GetResults returned %p.\n", folder );
        if (FAILED(hr) || folder == (void *)0xdeadbeef) folder = NULL;
        IAsyncOperation_StorageFolder_Release( retained );
    }

done:
    if (info) IAsyncInfo_Release( info );
    IAsyncOperationCompletedHandler_StorageFolder_Release( handler );
    return folder;
}

static void check_folder_item( IStorageFolder *folder, const WCHAR *path, const WCHAR *name )
{
    IStorageItem *item = NULL;
    IUnknown *outer = NULL, *item_identity = NULL;
    HSTRING value = NULL;
    boolean is_type = FALSE;
    HRESULT hr;

    hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
    ok( hr == S_OK, "QueryInterface(IStorageItem) returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IStorageFolder_QueryInterface( folder, &IID_IUnknown, (void **)&outer );
    ok( hr == S_OK, "QueryInterface(IUnknown) from folder returned %#lx.\n", hr );
    hr = IStorageItem_QueryInterface( item, &IID_IUnknown, (void **)&item_identity );
    ok( hr == S_OK && item_identity == outer, "Item identity %p, folder identity %p, hr %#lx.\n",
        item_identity, outer, hr );
    if (item_identity) IUnknown_Release( item_identity );
    if (outer) IUnknown_Release( outer );

    hr = IStorageItem_get_Path( item, &value );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( value, NULL ), path ),
        "Path returned %s, hr %#lx, expected %s.\n", debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ), hr, debugstr_w( path ) );
    WindowsDeleteString( value );

    hr = IStorageItem_get_Name( item, &value );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( value, NULL ), name ),
        "Name returned %s, hr %#lx, expected %s.\n", debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ), hr, debugstr_w( name ) );
    WindowsDeleteString( value );

    hr = IStorageItem_IsOfType( item, StorageItemTypes_Folder, &is_type );
    ok( hr == S_OK && is_type, "IsOfType(Folder) returned %#lx, %u.\n", hr, is_type );
    hr = IStorageItem_IsOfType( item, StorageItemTypes_File, &is_type );
    ok( hr == S_OK && !is_type, "IsOfType(File) returned %#lx, %u.\n", hr, is_type );
    IStorageItem_Release( item );
}

static void check_create( IStorageFolder *folder, const WCHAR *name, int option, const WCHAR *expected )
{
    IAsyncOperation_StorageFile *operation = NULL;
    AsyncStatus status = Started;
    IStorageFile *file = NULL;
    IStorageItem *item;
    IAsyncInfo *info;
    HSTRING str, path = NULL;
    HRESULT hr, error = E_UNEXPECTED;
    DWORD start;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (option == -1) hr = IStorageFolder_CreateFileAsyncOverloadDefaultOptions( folder, str, &operation );
    else hr = IStorageFolder_CreateFileAsync( folder, str, option, &operation );
    WindowsDeleteString( str );
    ok( hr == S_OK && !!operation, "CreateFileAsync(%s, %d) returned %#lx, %p.\n",
        debugstr_w(name), option, hr, operation );
    if (!operation) return;

    hr = IAsyncOperation_StorageFile_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    start = GetTickCount();
    while (SUCCEEDED(hr = IAsyncInfo_get_Status( info, &status )) && status == Started && GetTickCount() - start < 5000)
        Sleep( 1 );
    ok( hr == S_OK && status == (expected ? Completed : Error), "%s status %d, hr %#lx.\n", debugstr_w(name), status, hr );
    hr = IAsyncInfo_get_ErrorCode( info, &error );
    ok( hr == S_OK && (expected ? !error : FAILED(error)), "ErrorCode returned %#lx, error %#lx.\n", hr, error );
    IAsyncInfo_Release( info );
    hr = IAsyncOperation_StorageFile_GetResults( operation, &file );
    ok( hr == error && !!file == !!expected, "GetResults returned %#lx, file %p.\n", hr, file );
    if (!file) goto done;
    hr = IStorageFile_QueryInterface( file, &IID_IStorageItem, (void **)&item );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IStorageItem_get_Path( item, &path );
        ok( hr == S_OK && expected && !wcscmp( WindowsGetStringRawBuffer( path, NULL ), expected ),
            "Path returned %#lx, expected %s, got %s.\n", hr, debugstr_w(expected), debugstr_w(WindowsGetStringRawBuffer(path, NULL)) );
        WindowsDeleteString( path );
        IStorageItem_Release( item );
    }
    IStorageFile_Release( file );
done:
    IAsyncOperation_StorageFile_Release( operation );
}

static void test_create_file( IStorageFolder *folder, const WCHAR *root )
{
    WCHAR path[MAX_PATH], second[MAX_PATH], third[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA attrs;
    HANDLE file;
    DWORD written;

    swprintf( path, ARRAY_SIZE(path), L"%ls\\sub\\a.b.txt", root );
    swprintf( second, ARRAY_SIZE(second), L"%ls\\sub\\a.b (2).txt", root );
    swprintf( third, ARRAY_SIZE(third), L"%ls\\sub\\a.b (3).txt", root );
    check_create( folder, L"sub\\a.b.txt", -1, path );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "Open failed, error %lu.\n", GetLastError() );
    if (file != INVALID_HANDLE_VALUE)
    {
        ok( WriteFile( file, "seed", 4, &written, NULL ) && written == 4, "Failed to seed file.\n" );
        CloseHandle( file );
    }
    check_create( folder, L"sub\\a.b.txt", -1, NULL );
    check_create( folder, L"sub\\a.b.txt", CreationCollisionOption_FailIfExists, NULL );
    check_create( folder, L"sub\\a.b.txt", CreationCollisionOption_GenerateUniqueName, second );
    check_create( folder, L"sub\\a.b.txt", CreationCollisionOption_GenerateUniqueName, third );
    check_create( folder, L"sub\\a.b.txt", CreationCollisionOption_OpenIfExists, path );
    ok( GetFileAttributesExW( path, GetFileExInfoStandard, &attrs ) && attrs.nFileSizeLow == 4,
        "OpenIfExists changed the original file.\n" );
    check_create( folder, L"sub\\a.b.txt", CreationCollisionOption_ReplaceExisting, path );
    ok( GetFileAttributesExW( path, GetFileExInfoStandard, &attrs ) && !attrs.nFileSizeLow,
        "ReplaceExisting did not truncate the file.\n" );
    check_create( folder, L"sub\\bad.txt", 4, NULL );
    check_create( folder, L"sub\\..\\bad.txt", CreationCollisionOption_OpenIfExists, NULL );
    check_create( folder, L"sub\\NUL", CreationCollisionOption_ReplaceExisting, NULL );
    ok( DeleteFileW( path ), "DeleteFile failed, error %lu.\n", GetLastError() );
    ok( DeleteFileW( second ), "DeleteFile failed, error %lu.\n", GetLastError() );
    ok( DeleteFileW( third ), "DeleteFile failed, error %lu.\n", GetLastError() );
    *wcsrchr( path, '\\' ) = 0;
    ok( RemoveDirectoryW( path ), "RemoveDirectory failed, error %lu.\n", GetLastError() );
}

static void test_storage_folder( IStorageFolderStatics *statics )
{
    static const WCHAR * const invalid_names[] = { L"\\child", L"child/nested", L"child\\..", L"C:\\child" };
    WCHAR temp[MAX_PATH], path[MAX_PATH], child[MAX_PATH], nested[MAX_PATH], file[MAX_PATH], missing[MAX_PATH];
    BOOL have_parent = FALSE, have_child = FALSE, have_nested = FALSE;
    IAsyncOperation_StorageFolder *operation;
    IStorageFolder *parent = NULL, *folder;
    DWORD size, i;
    HANDLE handle;
    HSTRING str = NULL;
    HRESULT hr;

    size = GetTempPathW( ARRAY_SIZE(temp), temp );
    if (!size || size + 48 >= ARRAY_SIZE(temp))
    {
        ok( 0, "GetTempPathW returned %lu.\n", size );
        return;
    }
    if (!GetTempFileNameW( temp, L"wsf", 0, path ))
    {
        ok( 0, "GetTempFileNameW failed, error %lu.\n", GetLastError() );
        return;
    }
    ok( DeleteFileW( path ), "Failed to remove temporary file, error %lu.\n", GetLastError() );
    wcscpy( child, path );
    wcscat( child, L"\\child" );
    wcscpy( nested, child );
    wcscat( nested, L"\\nested" );
    wcscpy( file, path );
    wcscat( file, L"\\file" );
    wcscpy( missing, path );
    wcscat( missing, L"\\missing\\other" );

    have_parent = CreateDirectoryW( path, NULL );
    ok( have_parent, "CreateDirectoryW failed for parent, error %lu.\n", GetLastError() );
    if (!have_parent) return;
    have_child = CreateDirectoryW( child, NULL );
    ok( have_child, "CreateDirectoryW failed for child, error %lu.\n", GetLastError() );
    if (!have_child) goto done;
    have_nested = CreateDirectoryW( nested, NULL );
    ok( have_nested, "CreateDirectoryW failed for nested child, error %lu.\n", GetLastError() );
    if (!have_nested) goto done;
    handle = CreateFileW( file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "CreateFileW failed, error %lu.\n", GetLastError() );
    if (handle == INVALID_HANDLE_VALUE) goto done;
    CloseHandle( handle );

    hr = WindowsCreateString( path, wcslen( path ), &str );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, str, &operation );
    WindowsDeleteString( str );
    ok( hr == S_OK && !!operation, "Absolute folder lookup returned %#lx, %p.\n", hr, operation );
    if (SUCCEEDED(hr) && operation) parent = await_folder( operation, 0 );
    if (parent) test_create_file( parent, path );

    hr = WindowsCreateString( file, wcslen( file ), &str );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, str, &operation );
    WindowsDeleteString( str );
    ok( hr == S_OK && !!operation, "Regular file lookup returned %#lx, %p.\n", hr, operation );
    if (SUCCEEDED(hr) && operation)
    {
        folder = await_folder( operation, ERROR_DIRECTORY );
        if (folder) IStorageFolder_Release( folder );
    }

    hr = WindowsCreateString( missing, wcslen( missing ), &str );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, str, &operation );
    WindowsDeleteString( str );
    ok( hr == S_OK && !!operation, "Missing folder lookup returned %#lx, %p.\n", hr, operation );
    if (SUCCEEDED(hr) && operation)
    {
        folder = await_folder( operation, ERROR_FILE_NOT_FOUND );
        if (folder) IStorageFolder_Release( folder );
    }

    hr = WindowsCreateString( L"child", 5, &str );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    operation = (void *)0xdeadbeef;
    hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, str, &operation );
    ok( hr == E_INVALIDARG && !operation, "Relative absolute lookup returned %#lx, %p.\n", hr, operation );
    if (SUCCEEDED(hr) && operation) IAsyncOperation_StorageFolder_Release( operation );

    if (parent)
    {
        hr = IStorageFolder_GetFolderAsync( parent, str, &operation );
        ok( hr == S_OK && !!operation, "Immediate child lookup returned %#lx, %p.\n", hr, operation );
        if (SUCCEEDED(hr) && operation && (folder = await_folder( operation, 0 )))
        {
            check_folder_item( folder, child, L"child" );
            IStorageFolder_Release( folder );
        }
    }
    WindowsDeleteString( str );

    hr = WindowsCreateString( path, wcslen( path ), &str );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (SUCCEEDED(hr) && ImpersonateSelf( SecurityImpersonation ))
    {
        HRESULT lookup_hr;
        BOOL reverted;

        operation = (void *)0xdeadbeef;
        lookup_hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, str, &operation );
        reverted = RevertToSelf();
        ok( reverted, "RevertToSelf failed, error %lu.\n", GetLastError() );
        ok( (lookup_hr == E_NOTIMPL && !operation) || (lookup_hr == S_OK && !!operation),
            "Impersonated lookup returned %#lx, %p.\n", lookup_hr, operation );
        trace( "Impersonated folder lookup returned %#lx.\n", lookup_hr );
        if (lookup_hr == S_OK && operation)
        {
            folder = await_folder( operation, 0 );
            if (folder) IStorageFolder_Release( folder );
        }
    }
    else if (SUCCEEDED(hr)) ok( 0, "ImpersonateSelf failed, error %lu.\n", GetLastError() );
    WindowsDeleteString( str );

    if (parent)
    {
        for (i = 0; i < ARRAY_SIZE(invalid_names); ++i)
        {
            hr = WindowsCreateString( invalid_names[i], wcslen( invalid_names[i] ), &str );
            ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
            operation = (void *)0xdeadbeef;
            hr = IStorageFolder_GetFolderAsync( parent, str, &operation );
            WindowsDeleteString( str );
            ok( hr == E_INVALIDARG && !operation, "Invalid child %s returned %#lx, %p.\n",
                debugstr_w( invalid_names[i] ), hr, operation );
            if (SUCCEEDED(hr) && operation) IAsyncOperation_StorageFolder_Release( operation );
        }

        hr = WindowsCreateString( L"child\\nested", 12, &str );
        ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
        hr = IStorageFolder_GetFolderAsync( parent, str, &operation );
        WindowsDeleteString( str );
        IStorageFolder_Release( parent );
        ok( hr == S_OK && !!operation, "Nested child lookup returned %#lx, %p.\n", hr, operation );
        if (SUCCEEDED(hr) && operation && (folder = await_folder( operation, 0 )))
        {
            check_folder_item( folder, nested, L"nested" );
            IStorageFolder_Release( folder );
        }
    }

    ok( DeleteFileW( file ), "Failed to remove fixture file, error %lu.\n", GetLastError() );
done:
    if (have_nested) ok( RemoveDirectoryW( nested ), "Failed to remove nested folder, error %lu.\n", GetLastError() );
    if (have_child) ok( RemoveDirectoryW( child ), "Failed to remove child folder, error %lu.\n", GetLastError() );
    ok( RemoveDirectoryW( path ), "Failed to remove parent folder, error %lu.\n", GetLastError() );
}

START_TEST(folder)
{
    static const WCHAR class_name[] = L"Windows.Storage.StorageFolder";
    static const IID statics_iid = {0x08f327ff,0x85d5,0x48b9,{0xae,0xe9,0x28,0x51,0x1e,0x33,0x9f,0x9f}};
    IStorageFolderStatics *statics = NULL;
    HSTRING str = NULL;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, &str );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &statics_iid, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK && !!statics, "StorageFolder activation returned %#lx, %p.\n", hr, statics );
    if (SUCCEEDED(hr) && statics)
    {
        test_storage_folder( statics );
        IStorageFolderStatics_Release( statics );
    }
    RoUninitialize();
}
