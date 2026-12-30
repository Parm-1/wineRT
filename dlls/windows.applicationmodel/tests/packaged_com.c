/* Standalone fixture for tools/w4am-com-tests.
 * Test an executable COM server with a distinct application identity.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#define COBJMACROS
#include <windows.h>
#include <appmodel.h>
#include <objbase.h>
#include <stdio.h>

static const CLSID clsid = {0x8d83609e,0x2149,0x48d7,{0x9b,0xa3,0x5d,0xcd,0x5c,0xaa,0x96,0x30}};
static const WCHAR ready_name[] = L"WineTest.ServerReady", done_name[] = L"WineTest.ClientDone";
static const char payload[] = "Wine packaged server";
static const WCHAR server_path[] = L"C:\\probe\\server.exe";

static HRESULT WINAPI factory_QueryInterface( IClassFactory *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IClassFactory )) return E_NOINTERFACE;
    *out = iface;
    IClassFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IClassFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IClassFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_CreateInstance( IClassFactory *iface, IUnknown *outer, REFIID iid, void **out )
{
    LARGE_INTEGER zero = {0};
    IStream *stream;
    HRESULT hr;

    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (FAILED(hr = CreateStreamOnHGlobal( NULL, TRUE, &stream ))) return hr;
    hr = IStream_Write( stream, payload, sizeof(payload), NULL );
    if (SUCCEEDED(hr)) hr = IStream_Seek( stream, zero, STREAM_SEEK_SET, NULL );
    if (SUCCEEDED(hr)) hr = IStream_QueryInterface( stream, iid, out );
    IStream_Release( stream );
    return hr;
}

static HRESULT WINAPI factory_LockServer( IClassFactory *iface, BOOL lock )
{
    return S_OK;
}

static IClassFactoryVtbl vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_CreateInstance,
    factory_LockServer
};
static IClassFactory factory = {&vtbl};

static BOOL check_identity(void)
{
    WCHAR name[256], cwd[MAX_PATH], system[MAX_PATH], image[MAX_PATH];
    UINT32 size = _countof(name), count, length;
    PACKAGE_INFO *info;
    BOOL match;

    if (GetCurrentPackageFullName( &size, name ) ||
        wcscmp( name, L"WineTest.Metadata_1.2.3.4_x64__1dd93kt3jvn14" )) return FALSE;
    length = 0;
    if (GetCurrentPackageInfo( 0, &length, NULL, &count ) != ERROR_INSUFFICIENT_BUFFER ||
        !(info = malloc( length ))) return FALSE;
    match = !GetCurrentPackageInfo( 0, &length, (BYTE *)info, &count ) && count == 1 &&
            !wcscmp( info->packageFullName, name ) && !wcsicmp( info->path, L"C:\\probe" );
    free( info );
    if (!match) return FALSE;
    size = _countof(name);
    if (GetCurrentApplicationUserModelId( &size, name ) ||
        wcscmp( name, L"WineTest.Metadata_1dd93kt3jvn14!Owner" )) return FALSE;
    if (!GetModuleFileNameW( NULL, image, _countof(image) ) || wcsicmp( image, server_path )) return FALSE;
    if (wcsicmp( GetCommandLineW(), L"\"C:\\probe\\server.exe\" -Embedding" )) return FALSE;
    return GetSystemDirectoryW( system, _countof(system) ) &&
           GetCurrentDirectoryW( _countof(cwd), cwd ) && !wcsicmp( system, cwd );
}

static int serve( BOOL packaged )
{
    HANDLE ready, done;
    DWORD cookie, wait;
    HRESULT hr;

    if (packaged && !check_identity()) return 2;
    ready = CreateEventW( NULL, TRUE, FALSE, ready_name );
    done = CreateEventW( NULL, TRUE, FALSE, done_name );
    if (!ready || !done) return 3;
    hr = CoRegisterClassObject( &clsid, (IUnknown *)&factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &cookie );
    if (FAILED(hr)) return 4;
    SetEvent( ready );
    wait = WaitForSingleObject( done, 15000 );
    hr = CoRevokeClassObject( cookie );
    CloseHandle( done );
    CloseHandle( ready );
    if (wait != WAIT_OBJECT_0 || FAILED(hr)) return 5;
    if (packaged)
    {
        FILE *file = fopen( "C:\\server-closed", "w" );
        if (!file) return 6;
        fclose( file );
    }
    return 0;
}

static int client( REFCLSID id, HRESULT expected )
{
    char buffer[sizeof(payload)];
    IStream *stream = NULL;
    HANDLE done;
    ULONG read;
    HRESULT hr;
    BOOL ok;

    hr = CoCreateInstance( id, NULL, CLSCTX_LOCAL_SERVER, &IID_IStream, (void **)&stream );
    printf( "Local activation returned %#lx.\n", hr );
    if (!stream) return expected == S_OK || hr != expected;
    ok = expected == S_OK && hr == S_OK && IStream_Read( stream, buffer, sizeof(buffer), &read ) == S_OK &&
         read == sizeof(buffer) && !memcmp( buffer, payload, sizeof(buffer) );
    IStream_Release( stream );
    if (!(done = OpenEventW( EVENT_MODIFY_STATE, FALSE, done_name ))) return 1;
    ok = SetEvent( done ) && ok;
    CloseHandle( done );
    return !ok;
}

int wmain( int argc, WCHAR **argv )
{
    CLSID other = clsid;
    int result = 1;

    if (argc != 2 || FAILED(CoInitializeEx( NULL, COINIT_MULTITHREADED ))) return 1;
    if (!wcscmp( argv[1], L"-Embedding" )) result = serve( TRUE );
    else if (!wcscmp( argv[1], L"control" )) result = serve( FALSE );
    else if (!wcscmp( argv[1], L"absent" )) result = client( &clsid, REGDB_E_CLASSNOTREG );
    else if (!wcscmp( argv[1], L"client" )) result = client( &clsid, S_OK );
    else if (!wcscmp( argv[1], L"replaced" )) result = client( &clsid, HRESULT_FROM_WIN32( ERROR_LOCK_VIOLATION ) );
    else if (!wcscmp( argv[1], L"unknown" ))
    {
        ++other.Data1;
        result = client( &other, REGDB_E_CLASSNOTREG );
    }
    else if (!wcscmp( argv[1], L"ready" ))
    {
        HANDLE ready = CreateEventW( NULL, TRUE, FALSE, ready_name );
        result = WaitForSingleObject( ready, 10000 ) != WAIT_OBJECT_0;
        CloseHandle( ready );
    }
    CoUninitialize();
    return result;
}
