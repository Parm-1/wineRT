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

static void test_write_bytes( IFileIOStatics *statics, IStorageFile *file, const WCHAR *path )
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
    }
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
                test_write_bytes( statics, file, path );
                IStorageFile_Release( file );
            }
            ok( DeleteFileW( path ), "DeleteFile failed, error %lu.\n", GetLastError() );
        }
        else ok( 0, "Failed to create a temporary file, error %lu.\n", GetLastError() );
        IFileIOStatics_Release( statics );
    }
    RoUninitialize();
}
