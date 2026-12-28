/*
 * Windows.Storage.FileIO tests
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
 */

#define COBJMACROS
#include "wine/test.h"
#include "roapi.h"
#include "winstring.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Storage_FileProperties
#include "windows.storage.h"
#include "robuffer.h"

static HRESULT await_operation( IUnknown *operation )
{
    AsyncStatus status = Started;
    HRESULT hr, error = E_UNEXPECTED;
    IAsyncInfo *info;
    DWORD start;

    hr = IUnknown_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) return hr;

    start = GetTickCount();
    while (SUCCEEDED(hr = IAsyncInfo_get_Status( info, &status )) && status == Started && GetTickCount() - start < 5000)
        Sleep( 1 );
    ok( hr == S_OK && (status == Completed || status == Error), "Status %d, hr %#lx.\n", status, hr );
    hr = IAsyncInfo_get_ErrorCode( info, &error );
    ok( hr == S_OK && (status == Completed ? !error : FAILED(error)), "ErrorCode returned %#lx, error %#lx.\n", hr, error );
    IAsyncInfo_Release( info );
    return error;
}

static IStorageFile *get_file( const WCHAR *path )
{
    IAsyncOperation_StorageFile *operation;
    IStorageFileStatics *statics;
    IStorageFile *file = NULL;
    HSTRING name;
    HRESULT hr;

    WindowsCreateString( RuntimeClass_Windows_Storage_StorageFile,
                         ARRAY_SIZE(RuntimeClass_Windows_Storage_StorageFile) - 1, &name );
    hr = RoGetActivationFactory( name, &IID_IStorageFileStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK, "StorageFile activation returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    WindowsCreateString( path, wcslen(path), &name );
    hr = IStorageFileStatics_GetFileFromPathAsync( statics, name, &operation );
    WindowsDeleteString( name );
    IStorageFileStatics_Release( statics );
    ok( hr == S_OK, "GetFileFromPathAsync returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    hr = await_operation( (IUnknown *)operation );
    ok( hr == S_OK, "File lookup failed, hr %#lx.\n", hr );
    hr = IAsyncOperation_StorageFile_GetResults( operation, &file );
    ok( hr == S_OK && !!file, "GetResults returned %#lx, file %p.\n", hr, file );
    IAsyncOperation_StorageFile_Release( operation );
    return file;
}

static IBasicProperties *get_properties( IStorageFile *file )
{
    IAsyncOperation_BasicProperties *operation;
    IBasicProperties *properties = NULL;
    IStorageItem *item;
    HRESULT hr;

    hr = IStorageFile_QueryInterface( file, &IID_IStorageItem, (void **)&item );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    hr = IStorageItem_GetBasicPropertiesAsync( item, &operation );
    ok( hr == S_OK, "GetBasicPropertiesAsync returned %#lx.\n", hr );
    IStorageItem_Release( item );
    if (FAILED(hr)) return NULL;
    hr = await_operation( (IUnknown *)operation );
    ok( hr == S_OK, "Reading properties failed, hr %#lx.\n", hr );
    hr = IAsyncOperation_BasicProperties_GetResults( operation, &properties );
    ok( hr == S_OK && !!properties, "GetResults returned %#lx, properties %p.\n", hr, properties );
    IAsyncOperation_BasicProperties_Release( operation );
    return properties;
}

static void test_properties( IStorageFile *file, const WCHAR *path )
{
    IBasicProperties *before, *after;
    WIN32_FILE_ATTRIBUTE_DATA info;
    UINT64 size = 0;
    DateTime modified;
    DWORD count;
    HANDLE handle;
    HRESULT hr;

    if (!(before = get_properties( file ))) return;
    handle = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "Open failed, error %lu.\n", GetLastError() );
    if (handle != INVALID_HANDLE_VALUE)
    {
        ok( WriteFile( handle, "abc", 3, &count, NULL ) && count == 3, "Write failed, error %lu.\n", GetLastError() );
        CloseHandle( handle );
    }
    if ((after = get_properties( file )))
    {
        hr = IBasicProperties_get_Size( after, &size );
        ok( hr == S_OK && size == 3, "Size %s, hr %#lx.\n", wine_dbgstr_longlong(size), hr );
        if (GetFileAttributesExW( path, GetFileExInfoStandard, &info ))
        {
            UINT64 ticks = ((UINT64)info.ftLastWriteTime.dwHighDateTime << 32) | info.ftLastWriteTime.dwLowDateTime;
            hr = IBasicProperties_get_DateModified( after, &modified );
            ok( hr == S_OK && modified.UniversalTime == ticks, "Unexpected DateModified, hr %#lx.\n", hr );
        }
        IBasicProperties_Release( after );
    }
    hr = IBasicProperties_get_Size( before, &size );
    ok( hr == S_OK && size == 0, "Snapshot size %s, hr %#lx.\n", wine_dbgstr_longlong(size), hr );
    IBasicProperties_Release( before );
}

static void check_read_buffer( IFileIOStatics *statics, IStorageFile *file, const BYTE *expected, UINT32 size )
{
    IAsyncOperation_IBuffer *operation = NULL;
    IBufferByteAccess *access;
    IBuffer *buffer = NULL;
    UINT32 length = 0, capacity = 0;
    BYTE *bytes;
    HRESULT hr;

    hr = IFileIOStatics_ReadBufferAsync( statics, file, &operation );
    ok( hr == S_OK && !!operation, "ReadBufferAsync returned %#lx, operation %p.\n", hr, operation );
    if (FAILED(hr) || !operation) return;
    hr = await_operation( (IUnknown *)operation );
    ok( hr == S_OK, "Read failed, hr %#lx.\n", hr );
    hr = IAsyncOperation_IBuffer_GetResults( operation, &buffer );
    ok( hr == S_OK && !!buffer, "GetResults returned %#lx, buffer %p.\n", hr, buffer );
    IAsyncOperation_IBuffer_Release( operation );
    if (!buffer) return;

    hr = IBuffer_get_Length( buffer, &length );
    ok( hr == S_OK && length == size, "Length %u, expected %u, hr %#lx.\n", length, size, hr );
    hr = IBuffer_get_Capacity( buffer, &capacity );
    ok( hr == S_OK && capacity >= length, "Capacity %u, hr %#lx.\n", capacity, hr );
    hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    IBuffer_Release( buffer );
    if (SUCCEEDED(hr))
    {
        hr = IBufferByteAccess_Buffer( access, &bytes );
        ok( hr == S_OK && (!size || (bytes && length == size && capacity >= size && !memcmp( bytes, expected, size ))),
            "Unexpected buffer contents, hr %#lx.\n", hr );
        IBufferByteAccess_Release( access );
    }
}

static void test_file_io( IFileIOStatics *statics, IStorageFile *file, const WCHAR *path )
{
    static const BYTE expected[] = {0xff, 0xfe, 0x00, 0x80, 0x41};
    BYTE data[sizeof(expected)];
    IAsyncAction *action = NULL;
    HANDLE handle;
    DWORD count;
    HRESULT hr;

    memcpy( data, expected, sizeof(data) );
    hr = IFileIOStatics_WriteBytesAsync( statics, file, sizeof(data), data, &action );
    ok( hr == S_OK && !!action, "WriteBytesAsync returned %#lx, action %p.\n", hr, action );
    if (FAILED(hr) || !action) return;
    memset( data, 0, sizeof(data) );
    hr = await_operation( (IUnknown *)action );
    ok( hr == S_OK, "Write failed, hr %#lx.\n", hr );
    hr = IAsyncAction_GetResults( action );
    ok( hr == S_OK, "GetResults returned %#lx.\n", hr );
    IAsyncAction_Release( action );

    handle = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "Open failed, error %lu.\n", GetLastError() );
    if (handle != INVALID_HANDLE_VALUE)
    {
        ok( ReadFile( handle, data, sizeof(data), &count, NULL ) && count == sizeof(data) &&
            !memcmp( data, expected, sizeof(data) ), "Unexpected file contents.\n" );
        CloseHandle( handle );
    }
    check_read_buffer( statics, file, expected, sizeof(expected) );
    hr = IFileIOStatics_WriteBytesAsync( statics, file, 0, NULL, &action );
    ok( hr == S_OK, "Empty write returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        WIN32_FILE_ATTRIBUTE_DATA attrs;
        hr = await_operation( (IUnknown *)action );
        ok( hr == S_OK, "Empty write failed, hr %#lx.\n", hr );
        IAsyncAction_Release( action );
        ok( GetFileAttributesExW( path, GetFileExInfoStandard, &attrs ) && !attrs.nFileSizeLow,
            "Empty write did not truncate the file.\n" );
        check_read_buffer( statics, file, NULL, 0 );
    }
}

static HRESULT rename_item( IStorageItem *item, const WCHAR *name, int option )
{
    IAsyncAction *action;
    HRESULT hr, error;
    HSTRING str;

    WindowsCreateString( name, wcslen(name), &str );
    if (option == -1) hr = IStorageItem_RenameAsyncOverloadDefaultOptions( item, str, &action );
    else hr = IStorageItem_RenameAsync( item, str, option, &action );
    WindowsDeleteString( str );
    ok( hr == S_OK, "RenameAsync returned %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    error = await_operation( (IUnknown *)action );
    hr = IAsyncAction_GetResults( action );
    ok( hr == error, "GetResults returned %#lx, expected %#lx.\n", hr, error );
    IAsyncAction_Release( action );
    return hr;
}

static void test_rename( IStorageFile *file, const WCHAR *temp, const WCHAR *path )
{
    WCHAR target[MAX_PATH];
    HSTRING before, after;
    const WCHAR *name;
    IStorageItem *item;
    HRESULT hr;

    hr = IStorageFile_QueryInterface( file, &IID_IStorageItem, (void **)&item );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    if (!GetTempFileNameW( temp, L"wio", 0, target ))
    {
        ok( 0, "GetTempFileNameW failed, error %lu.\n", GetLastError() );
        IStorageItem_Release( item );
        return;
    }
    name = wcsrchr( target, '\\' ) + 1;
    hr = IStorageItem_get_Path( item, &before );
    ok( hr == S_OK, "Path returned %#lx.\n", hr );
    hr = rename_item( item, name, -1 );
    ok( hr == HRESULT_FROM_WIN32( ERROR_ALREADY_EXISTS ) || hr == HRESULT_FROM_WIN32( ERROR_FILE_EXISTS ),
        "Default collision returned %#lx.\n", hr );
    hr = rename_item( item, L"invalid\\name", NameCollisionOption_ReplaceExisting );
    ok( hr == E_INVALIDARG, "Invalid name returned %#lx.\n", hr );
    hr = rename_item( item, name, NameCollisionOption_ReplaceExisting );
    ok( hr == S_OK, "ReplaceExisting returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IStorageItem_get_Path( item, &after );
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( after, NULL ), target ), "Unexpected new path.\n" );
        ok( !wcscmp( WindowsGetStringRawBuffer( before, NULL ), path ), "Original string changed.\n" );
        WindowsDeleteString( after );
        hr = rename_item( item, wcsrchr( path, '\\' ) + 1, -1 );
        ok( hr == S_OK, "Restoring original name returned %#lx.\n", hr );
        if (FAILED(hr)) DeleteFileW( target );
    }
    else DeleteFileW( target );
    WindowsDeleteString( before );
    IStorageItem_Release( item );
}

START_TEST(file_io)
{
    WCHAR temp[MAX_PATH], path[MAX_PATH];
    IFileIOStatics *statics;
    IStorageFile *file;
    HSTRING name;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    WindowsCreateString( RuntimeClass_Windows_Storage_FileIO, ARRAY_SIZE(RuntimeClass_Windows_Storage_FileIO) - 1, &name );
    hr = RoGetActivationFactory( name, &IID_IFileIOStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK, "FileIO activation returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        if (GetTempPathW( ARRAY_SIZE(temp), temp ) && GetTempFileNameW( temp, L"wio", 0, path ))
        {
            if ((file = get_file( path )))
            {
                test_properties( file, path );
                test_file_io( statics, file, path );
                test_rename( file, temp, path );
                IStorageFile_Release( file );
            }
            ok( DeleteFileW( path ), "DeleteFile failed, error %lu.\n", GetLastError() );
        }
        else ok( 0, "Failed to create a temporary file, error %lu.\n", GetLastError() );
        IFileIOStatics_Release( statics );
    }
    RoUninitialize();
}
