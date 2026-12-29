/*
 * Copyright 2026 Parminder Sandhal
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
#include "aclapi.h"
#include "appmodel.h"
#include "roapi.h"
#include "shlobj.h"
#include "weakreference.h"
#include "winstring.h"
#include "xmllite.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_ApplicationModel
#define WIDL_using_Windows_Management_Deployment
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_System
#include "windows.management.deployment.h"
#include "wine/test.h"
#include "wine/appmodel.h"

typedef IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress deployment_async;

static PACL copy_named_dacl( const WCHAR *path )
{
    PSECURITY_DESCRIPTOR descriptor = NULL;
    PACL copy = NULL, dacl = NULL;
    DWORD error;

    error = GetNamedSecurityInfoW( (WCHAR *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                   NULL, NULL, &dacl, NULL, &descriptor );
    ok( !error, "GetNamedSecurityInfoW returned %lu.\n", error );
    if (!error)
    {
        ok( !!dacl, "Expected a DACL.\n" );
        ok( !dacl || IsValidAcl( dacl ), "Got an invalid DACL.\n" );
        if (dacl && (copy = HeapAlloc( GetProcessHeap(), 0, dacl->AclSize )))
            memcpy( copy, dacl, dacl->AclSize );
        ok( !!copy, "Failed to copy the DACL.\n" );
    }
    LocalFree( descriptor );
    return copy;
}

static BOOL equal_test_ace( PACL left, DWORD left_index, PACL right, DWORD right_index )
{
    ACE_HEADER *left_ace, *right_ace;

    return GetAce( left, left_index, (void **)&left_ace ) &&
           GetAce( right, right_index, (void **)&right_ace ) &&
           left_ace->AceSize == right_ace->AceSize && !memcmp( left_ace, right_ace, left_ace->AceSize );
}

static void check_registered_dacl( PACL before, PACL registered )
{
    ACCESS_ALLOWED_ACE *allowed;
    ACE_HEADER *ace = NULL;
    DWORD i;

    if (!before || !registered) return;
    ok( registered->AceCount == before->AceCount + 10, "Got %u ACEs, expected %u.\n",
        registered->AceCount, (unsigned int)before->AceCount + 10 );
    if (registered->AceCount < 10) return;
    for (i = 0; i < before->AceCount; ++i)
        ok( equal_test_ace( registered, i + 10, before, i ), "Original ACE %lu changed.\n", i );
    ok( GetAce( registered, 7, (void **)&ace ), "Failed to read callback ACE.\n" );
    if (ace)
    {
        allowed = (ACCESS_ALLOWED_ACE *)ace;
        ok( ace->AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE, "Got ACE type %u.\n", ace->AceType );
        ok( ace->AceFlags == (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE), "Got flags %#x.\n", ace->AceFlags );
        ok( allowed->Mask == (FILE_GENERIC_READ | FILE_GENERIC_EXECUTE), "Got mask %#lx.\n", allowed->Mask );
    }
    ace = NULL;
    ok( GetAce( registered, 8, (void **)&ace ), "Failed to read registration ACE.\n" );
    if (ace)
    {
        allowed = (ACCESS_ALLOWED_ACE *)ace;
        ok( ace->AceType == ACCESS_ALLOWED_ACE_TYPE, "Got ACE type %u.\n", ace->AceType );
        ok( ace->AceFlags == (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE), "Got flags %#x.\n", ace->AceFlags );
        ok( allowed->Mask == (FILE_GENERIC_READ | FILE_GENERIC_EXECUTE), "Got mask %#lx.\n", allowed->Mask );
    }
}

static void check_removed_dacl( PACL registered, PACL removed )
{
    DWORD i;

    if (!registered || !removed) return;
    ok( registered->AceCount == removed->AceCount + 1, "Got %u ACEs, expected %u.\n",
        removed->AceCount, (unsigned int)registered->AceCount - 1 );
    if (registered->AceCount != removed->AceCount + 1 || registered->AceCount < 10) return;
    for (i = 0; i < removed->AceCount; ++i)
        ok( equal_test_ace( removed, i, registered, i < 8 ? i : i + 1 ), "ACE %lu changed on removal.\n", i );
}

static BOOL load_resource( const WCHAR *name, const WCHAR *type, const WCHAR *path )
{
    HMODULE module = GetModuleHandleW( NULL );
    HRSRC resource = FindResourceW( module, name, type );
    DWORD size, written;
    const void *data;
    HANDLE file;
    BOOL ret;

    ok( resource != NULL, "Resource %s is missing.\n", wine_dbgstr_w(name) );
    if (!resource) return FALSE;
    data = LockResource( LoadResource( module, resource ) );
    size = SizeofResource( module, resource );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
    ok( file != INVALID_HANDLE_VALUE, "Failed to create %s, error %lu.\n", wine_dbgstr_w(path), GetLastError() );
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ret = WriteFile( file, data, size, &written, NULL ) && written == size;
    ok( ret, "Failed to write %s, error %lu.\n", wine_dbgstr_w(path), GetLastError() );
    CloseHandle( file );
    return ret;
}

static void remove_test_directory( const WCHAR *directory )
{
    WIN32_FIND_DATAW data;
    WCHAR path[MAX_PATH];
    DWORD attributes, error;
    HANDLE search;

    /* Only called for the directory created by this test. Do not follow junctions. */
    attributes = GetFileAttributesW( directory );
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        error = GetLastError();
        ok( error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND, "Failed to inspect test directory, error %lu.\n", error );
        return;
    }
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
    {
        ok( RemoveDirectoryW( directory ), "Failed to remove test junction, error %lu.\n", GetLastError() );
        return;
    }
    if (wcslen( directory ) + 3 >= ARRAY_SIZE(path))
    {
        ok( 0, "Test directory path is too long.\n" );
        return;
    }
    swprintf( path, ARRAY_SIZE(path), L"%s\\*", directory );
    search = FindFirstFileW( path, &data );
    if (search != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
            if (wcslen( directory ) + wcslen( data.cFileName ) + 2 >= ARRAY_SIZE(path))
            {
                ok( 0, "Test entry path is too long.\n" );
                continue;
            }
            swprintf( path, ARRAY_SIZE(path), L"%s\\%s", directory, data.cFileName );
            trace( "Removing test entry %s, attributes %#lx.\n", wine_dbgstr_w(path), data.dwFileAttributes );
            if (data.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                ok( SetFileAttributesW( path, FILE_ATTRIBUTE_NORMAL ), "Failed to clear read-only attribute, error %lu.\n", GetLastError() );
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                remove_test_directory( path );
            else if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                ok( RemoveDirectoryW( path ), "Failed to remove test junction %s, error %lu.\n", wine_dbgstr_w(path), GetLastError() );
            else
                ok( DeleteFileW( path ), "Failed to remove test file %s, error %lu.\n", wine_dbgstr_w(path), GetLastError() );
        } while (FindNextFileW( search, &data ));
        FindClose( search );
    }
    ok( RemoveDirectoryW( directory ), "Failed to remove test directory %s, error %lu.\n", wine_dbgstr_w(directory), GetLastError() );
}

static HRESULT await_deployment_result( deployment_async *operation, HRESULT *extended_error )
{
    IDeploymentResult *result = NULL;
    AsyncStatus status = Started;
    HRESULT hr, error = E_FAIL, extended;
    IAsyncInfo *info;
    DWORD start;

    *extended_error = E_FAIL;
    hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_GetResults( operation, &result );
    ok( hr == S_OK && result, "Got early hr %#lx, result %p.\n", hr, result );
    if (result) IDeploymentResult_Release( result );
    result = NULL;
    start = GetTickCount();
    do
    {
        hr = IAsyncInfo_get_Status( info, &status );
        if (FAILED(hr) || status != Started) break;
        Sleep( 10 );
    } while (GetTickCount() - start < 30000);
    ok( hr == S_OK && status != Started, "Got hr %#lx, status %u.\n", hr, status );
    if (FAILED(hr) || status == Started)
    {
        IAsyncInfo_Cancel( info );
        IAsyncInfo_Release( info );
        return E_FAIL;
    }
    hr = IAsyncInfo_get_ErrorCode( info, &error );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_GetResults( operation, &result );
    ok( hr == S_OK && result, "Got hr %#lx, result %p.\n", hr, result );
    if (result)
    {
        hr = IDeploymentResult_get_ExtendedErrorCode( result, &extended );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        *extended_error = extended;
        IDeploymentResult_Release( result );
    }
    hr = IAsyncInfo_Close( info );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    IAsyncInfo_Release( info );
    return error;
}

static HRESULT await_deployment( deployment_async *operation )
{
    HRESULT error, extended;

    error = await_deployment_result( operation, &extended );
    ok( extended == error, "Got extended error %#lx, operation error %#lx.\n", extended, error );
    return error;
}

typedef IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress deployment_completed;
typedef IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress deployment_progress;

struct deployment_handler
{
    deployment_completed completed;
    deployment_progress progress;
    LONG ref, queries, calls;
    HANDLE event;
    BOOL close, replace;
    HRESULT callback_result;
};

static HRESULT handler_query( struct deployment_handler *handler, REFIID iid, void **out )
{
    InterlockedIncrement( &handler->queries );
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress ))
        *out = &handler->completed;
    else if (IsEqualGUID( iid, &IID_IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress ))
        *out = &handler->progress;
    else return E_NOINTERFACE;
    InterlockedIncrement( &handler->ref );
    return S_OK;
}

static ULONG handler_release( struct deployment_handler *handler )
{
    ULONG ref = InterlockedDecrement( &handler->ref );
    if (!ref)
    {
        CloseHandle( handler->event );
        free( handler );
    }
    return ref;
}

static HRESULT WINAPI completed_QueryInterface( deployment_completed *iface, REFIID iid, void **out )
{
    return handler_query( CONTAINING_RECORD(iface, struct deployment_handler, completed), iid, out );
}

static ULONG WINAPI completed_AddRef( deployment_completed *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD(iface, struct deployment_handler, completed)->ref );
}

static ULONG WINAPI completed_Release( deployment_completed *iface )
{
    return handler_release( CONTAINING_RECORD(iface, struct deployment_handler, completed) );
}

static HRESULT WINAPI progress_QueryInterface( deployment_progress *iface, REFIID iid, void **out )
{
    return handler_query( CONTAINING_RECORD(iface, struct deployment_handler, progress), iid, out );
}

static ULONG WINAPI progress_AddRef( deployment_progress *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD(iface, struct deployment_handler, progress)->ref );
}

static ULONG WINAPI progress_Release( deployment_progress *iface )
{
    return handler_release( CONTAINING_RECORD(iface, struct deployment_handler, progress) );
}

static HRESULT WINAPI progress_Invoke( deployment_progress *iface, deployment_async *operation, DeploymentProgress value )
{
    ok( 0, "Unexpected progress notification after terminal error.\n" );
    return S_OK;
}

static HRESULT WINAPI completed_Invoke( deployment_completed *iface, deployment_async *operation, AsyncStatus status )
{
    struct deployment_handler *handler = CONTAINING_RECORD(iface, struct deployment_handler, completed);
    deployment_completed *stored = NULL;
    IDeploymentResult *result = NULL;
    IAsyncInfo *info;
    HRESULT hr, error;

    ok( status == Error, "Unexpected status %u.\n", status );
    hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_get_Completed( operation, &stored );
    ok( hr == S_OK && stored == iface, "Got hr %#lx, handler %p, expected %p.\n", hr, stored, iface );
    if (stored) IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgress_Release( stored );
    hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_GetResults( operation, &result );
    ok( hr == S_OK && result, "Got hr %#lx, result %p.\n", hr, result );
    if (result)
    {
        hr = IDeploymentResult_get_ExtendedErrorCode( result, &error );
        ok( hr == S_OK && error == HRESULT_FROM_WIN32(ERROR_INSTALL_PACKAGE_NOT_FOUND), "Got hr %#lx, error %#lx.\n", hr, error );
        IDeploymentResult_Release( result );
    }
    hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Completed( operation, iface );
    ok( hr == E_ILLEGAL_DELEGATE_ASSIGNMENT, "Got hr %#lx.\n", hr );
    if (handler->replace)
    {
        hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Progress( operation, &handler->progress );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
    }
    if (handler->close)
    {
        hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IAsyncInfo_Close( info );
            ok( hr == S_OK, "Got hr %#lx.\n", hr );
            IAsyncInfo_Release( info );
        }
    }
    InterlockedIncrement( &handler->calls );
    SetEvent( handler->event );
    return handler->callback_result;
}

static const struct IAsyncOperationWithProgressCompletedHandler_DeploymentResult_DeploymentProgressVtbl completed_vtbl =
{
    completed_QueryInterface, completed_AddRef, completed_Release, completed_Invoke,
};
static const struct IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgressVtbl progress_vtbl =
{
    progress_QueryInterface, progress_AddRef, progress_Release, progress_Invoke,
};

static struct deployment_handler *create_handler(void)
{
    struct deployment_handler *handler = calloc( 1, sizeof(*handler) );
    if (!handler) return NULL;
    handler->completed.lpVtbl = &completed_vtbl;
    handler->progress.lpVtbl = &progress_vtbl;
    handler->ref = 1;
    handler->event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!handler->event) { free( handler ); return NULL; }
    return handler;
}

static void check_handler_refs( struct deployment_handler *handler, LONG expected )
{
    DWORD start = GetTickCount();
    LONG ref;
    while ((ref = InterlockedCompareExchange( &handler->ref, 0, 0 )) > expected && GetTickCount() - start < 5000) Sleep( 1 );
    ok( ref == expected, "Expected %ld references, got %ld.\n", expected, ref );
}

static void check_iids( const char *label, IInspectable *inspectable, const IID *primary )
{
    IID *iids = NULL;
    ULONG count = 0, i;
    BOOL found_primary = FALSE;
    HRESULT hr;

    hr = IInspectable_GetIids( inspectable, &count, &iids );
    ok( hr == S_OK, "%s GetIids returned %#lx.\n", label, hr );
    if (SUCCEEDED(hr))
    {
        ok( !count || iids, "%s GetIids returned %lu IIDs with a NULL array.\n", label, count );
        if (iids)
            for (i = 0; i < count; ++i)
            {
                IUnknown *iface = NULL;

                if (IsEqualIID( &iids[i], primary )) found_primary = TRUE;
                ok( !IsEqualIID( &iids[i], &IID_IUnknown ), "%s GetIids included IUnknown.\n", label );
                ok( !IsEqualIID( &iids[i], &IID_IInspectable ), "%s GetIids included IInspectable.\n", label );
                hr = IInspectable_QueryInterface( inspectable, &iids[i], (void **)&iface );
                ok( hr == S_OK && iface, "%s QueryInterface for IID %s returned %#lx, interface %p.\n",
                    label, wine_dbgstr_guid( &iids[i] ), hr, iface );
                if (SUCCEEDED(hr) && iface) IUnknown_Release( iface );
            }
        ok( found_primary, "%s GetIids omitted primary IID %s.\n", label, wine_dbgstr_guid( primary ) );
    }
    CoTaskMemFree( iids );
}

static IWeakReference *get_weak_reference( IInspectable *inspectable )
{
    IWeakReferenceSource *source = NULL;
    IWeakReference *weak = NULL;
    HRESULT hr;

    hr = IInspectable_QueryInterface( inspectable, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK && source, "QueryInterface(IWeakReferenceSource) returned %#lx, source %p.\n", hr, source );
    if (source)
    {
        hr = IWeakReferenceSource_GetWeakReference( source, &weak );
        ok( hr == S_OK && weak, "GetWeakReference returned %#lx, weak reference %p.\n", hr, weak );
        IWeakReferenceSource_Release( source );
    }
    return weak;
}

static void check_weak_reference( IWeakReference *weak, REFIID iid, IInspectable *expected )
{
    IInspectable *resolved = (IInspectable *)0xdeadbeef;
    IUnknown *resolved_unknown = NULL, *expected_unknown = NULL;
    HRESULT hr;

    hr = IWeakReference_Resolve( weak, iid, &resolved );
    ok( hr == S_OK, "Resolve returned %#lx.\n", hr );
    ok( !!resolved == !!expected, "Got resolved object %p, expected object %p.\n", resolved, expected );
    if (resolved && resolved != (IInspectable *)0xdeadbeef)
    {
        if (expected)
        {
            hr = IInspectable_QueryInterface( resolved, &IID_IUnknown, (void **)&resolved_unknown );
            ok( hr == S_OK, "Resolved QueryInterface(IUnknown) returned %#lx.\n", hr );
            hr = IInspectable_QueryInterface( expected, &IID_IUnknown, (void **)&expected_unknown );
            ok( hr == S_OK, "Expected QueryInterface(IUnknown) returned %#lx.\n", hr );
            ok( resolved_unknown == expected_unknown, "Got identity %p, expected %p.\n",
                resolved_unknown, expected_unknown );
            if (expected_unknown) IUnknown_Release( expected_unknown );
            if (resolved_unknown) IUnknown_Release( resolved_unknown );
        }
        IInspectable_Release( resolved );
    }
}

static void check_runtime_metadata( IInspectable *inspectable, const WCHAR *expected_name )
{
    TrustLevel trust = FullTrust;
    HSTRING name = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName( inspectable, &name );
    ok( hr == S_OK, "GetRuntimeClassName returned %#lx.\n", hr );
    ok( name && !wcscmp( WindowsGetStringRawBuffer( name, NULL ), expected_name ),
        "Got runtime class %s.\n", debugstr_hstring(name) );
    WindowsDeleteString( name );
    hr = IInspectable_GetTrustLevel( inspectable, &trust );
    ok( hr == S_OK, "GetTrustLevel returned %#lx.\n", hr );
    ok( trust == BaseTrust, "Got trust level %u.\n", trust );
}

static void check_package_interfaces( IPackage *package, IPackageId *id )
{
    IPackageIdWithMetadata *metadata = NULL;
    IUnknown *package_unknown = NULL, *id_unknown = NULL;
    IAgileObject *agile = NULL;
    HRESULT hr;

    hr = IPackage_QueryInterface( package, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK && agile, "Package QueryInterface(IAgileObject) returned %#lx, agile %p.\n", hr, agile );
    if (agile) IAgileObject_Release( agile );
    agile = NULL;
    hr = IPackageId_QueryInterface( id, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK && agile, "PackageId QueryInterface(IAgileObject) returned %#lx, agile %p.\n", hr, agile );
    if (agile) IAgileObject_Release( agile );
    hr = IPackageId_QueryInterface( id, &IID_IPackageIdWithMetadata, (void **)&metadata );
    ok( hr == E_NOINTERFACE && !metadata,
        "PackageId QueryInterface(IPackageIdWithMetadata) returned %#lx, metadata %p.\n", hr, metadata );
    if (metadata) IPackageIdWithMetadata_Release( metadata );

    hr = IPackage_QueryInterface( package, &IID_IUnknown, (void **)&package_unknown );
    ok( hr == S_OK && package_unknown, "Package QueryInterface(IUnknown) returned %#lx.\n", hr );
    hr = IPackageId_QueryInterface( id, &IID_IUnknown, (void **)&id_unknown );
    ok( hr == S_OK && id_unknown, "PackageId QueryInterface(IUnknown) returned %#lx.\n", hr );
    ok( package_unknown != id_unknown, "Package and PackageId have the same identity %p.\n", package_unknown );
    if (id_unknown) IUnknown_Release( id_unknown );
    if (package_unknown) IUnknown_Release( package_unknown );

    check_runtime_metadata( (IInspectable *)package, L"Windows.ApplicationModel.Package" );
    check_runtime_metadata( (IInspectable *)id, L"Windows.ApplicationModel.PackageId" );
}

static void test_deployment_async( IPackageManager *manager )
{
    static const WCHAR full_name[] = L"WineTest.Async_1.0.0.0_neutral__1dd93kt3jvn14";
    LONG (WINAPI *get_path)( const WCHAR *, UINT32 *, WCHAR * );
    struct deployment_handler *progress, *completed;
    deployment_progress *stored;
    deployment_async *operation;
    IAsyncInfo *info;
    AsyncStatus status;
    UINT32 length = 0, id, closed_id;
    DWORD start, wait;
    HSTRING name;
    HRESULT hr, error;
    LONG queries;
    unsigned int i;

    get_path = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "GetPackagePathByFullName" );
    if (!get_path || get_path( full_name, &length, NULL ) != ERROR_NOT_FOUND)
    {
        win_skip( "The async test package identity is not confirmed absent.\n" );
        return;
    }
    WindowsCreateString( full_name, ARRAY_SIZE(full_name) - 1, &name );
    for (i = 0; i < 6; ++i)
    {
        winetest_push_context( "async case %u", i );
        progress = create_handler(); completed = create_handler();
        operation = NULL; info = NULL;
        ok( progress && completed, "Failed to create delegates.\n" );
        if (!progress || !completed) goto cleanup;
        hr = IPackageManager_RemovePackageAsync( manager, name, &operation );
        ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
        if (FAILED(hr) || !operation) goto cleanup;
        hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        if (FAILED(hr)) goto cleanup;
        start = GetTickCount();
        do
        {
            status = Started;
            hr = IAsyncInfo_get_Status( info, &status );
            if (FAILED(hr) || status != Started) break;
            Sleep( 1 );
        } while (GetTickCount() - start < 15000);
        ok( hr == S_OK && status == Error, "Got hr %#lx, status %u.\n", hr, status );
        if (FAILED(hr) || status != Error) goto cleanup;
        hr = IAsyncInfo_get_Id( info, &id );
        ok( hr == S_OK && id, "Got hr %#lx, id %u.\n", hr, id );
        if (i < 4)
        {
            hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Progress( operation, &progress->progress );
            ok( hr == S_OK, "Got hr %#lx.\n", hr );
            check_handler_refs( progress, 2 );
        }
        if (!i)
        {
            hr = IAsyncInfo_Close( info );
            ok( hr == S_OK, "Got hr %#lx.\n", hr );
            check_handler_refs( progress, 2 ); /* Close alone does not release this late handler. */
            queries = progress->queries;
            hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Progress( operation, &progress->progress );
            ok( hr == E_ILLEGAL_METHOD_CALL && progress->queries == queries, "Got hr %#lx, queries %ld/%ld.\n", hr, progress->queries, queries );
            queries = completed->queries;
            hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Completed( operation, &completed->completed );
            ok( hr == E_ILLEGAL_METHOD_CALL && completed->queries == queries, "Got hr %#lx, queries %ld/%ld.\n", hr, completed->queries, queries );
        }
        else if (i == 4)
        {
            hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Completed( operation, NULL );
            ok( hr == S_OK, "Got hr %#lx.\n", hr );
            queries = completed->queries;
            hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Completed( operation, &completed->completed );
            ok( hr == E_ILLEGAL_DELEGATE_ASSIGNMENT && !completed->calls && completed->queries == queries,
                    "Got hr %#lx, calls %ld, queries %ld/%ld.\n", hr, completed->calls, completed->queries, queries );
        }
        else
        {
            completed->replace = i == 2;
            completed->close = i == 3;
            completed->callback_result = i == 5 ? E_ACCESSDENIED : S_OK;
            hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_put_Completed( operation, &completed->completed );
            ok( hr == S_OK, "Got hr %#lx.\n", hr );
            wait = WaitForSingleObject( completed->event, 5000 );
            ok( wait == WAIT_OBJECT_0 && completed->calls == 1, "Wait %lu, calls %ld.\n", wait, completed->calls );
            check_handler_refs( progress, 1 );
            check_handler_refs( completed, i == 2 ? 2 : 1 );
            stored = (void *)0xdeadbeef;
            hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_get_Progress( operation, &stored );
            ok( hr == (i == 3 ? E_ILLEGAL_METHOD_CALL : S_OK), "Got hr %#lx.\n", hr );
            ok( stored == (i == 2 ? &completed->progress : NULL), "Unexpected progress handler %p.\n", stored );
            if (SUCCEEDED(hr) && stored && stored != (void *)0xdeadbeef)
                IAsyncOperationProgressHandler_DeploymentResult_DeploymentProgress_Release( stored );
        }
        if (!i || i == 3)
        {
            closed_id = 0xdeadbeef;
            hr = IAsyncInfo_get_Id( info, &closed_id );
            ok( hr == E_ILLEGAL_METHOD_CALL && closed_id == id, "Got hr %#lx, id %u/%u.\n", hr, closed_id, id );
            error = 0xdeadbeef;
            hr = IAsyncInfo_get_ErrorCode( info, &error );
            ok( hr == E_ILLEGAL_METHOD_CALL && error == E_ILLEGAL_METHOD_CALL, "Got hr %#lx, error %#lx.\n", hr, error );
        }
cleanup:
        if (info) { IAsyncInfo_Close( info ); IAsyncInfo_Release( info ); }
        if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
        if (progress) { check_handler_refs( progress, 1 ); handler_release( progress ); }
        if (completed) { check_handler_refs( completed, 1 ); handler_release( completed ); }
        winetest_pop_context();
    }
    WindowsDeleteString( name );
}

static void check_package_id( IPackageId *id )
{
    HSTRING str = NULL;
    PackageVersion version = {0};
    ProcessorArchitecture architecture = ProcessorArchitecture_Unknown;
    HRESULT hr;

#define CHECK_STRING(method, expected) \
    hr = IPackageId_get_##method( id, &str ); \
    ok( hr == S_OK, #method " returned %#lx.\n", hr ); \
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), expected ), #method " returned %s.\n", debugstr_hstring( str ) ); \
    WindowsDeleteString( str ); str = NULL
    CHECK_STRING( Name, L"WineTest.Metadata" );
    CHECK_STRING( Publisher, L"CN=Wine, O=The Wine Project, C=US" );
    CHECK_STRING( ResourceId, L"" );
    CHECK_STRING( PublisherId, L"1dd93kt3jvn14" );
    CHECK_STRING( FullName, L"WineTest.Metadata_1.2.3.4_neutral__1dd93kt3jvn14" );
    CHECK_STRING( FamilyName, L"WineTest.Metadata_1dd93kt3jvn14" );
#undef CHECK_STRING
    hr = IPackageId_get_Version( id, &version );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    ok( version.Major == 1 && version.Minor == 2 && version.Build == 3 && version.Revision == 4,
        "Got version %u.%u.%u.%u.\n", version.Major, version.Minor, version.Build, version.Revision );
    hr = IPackageId_get_Architecture( id, &architecture );
    ok( hr == S_OK && architecture == ProcessorArchitecture_Neutral, "Got hr %#lx, architecture %u.\n", hr, architecture );
    hr = IPackageId_get_Name( id, NULL );
    ok( hr == E_INVALIDARG, "Name returned %#lx.\n", hr );
    hr = IPackageId_get_Version( id, NULL );
    ok( hr == E_INVALIDARG, "Version returned %#lx.\n", hr );
    hr = IPackageId_get_Architecture( id, NULL );
    ok( hr == E_INVALIDARG, "Architecture returned %#lx.\n", hr );
    hr = IPackageId_get_ResourceId( id, NULL );
    ok( hr == E_INVALIDARG, "ResourceId returned %#lx.\n", hr );
    hr = IPackageId_get_Publisher( id, NULL );
    ok( hr == E_INVALIDARG, "Publisher returned %#lx.\n", hr );
    hr = IPackageId_get_PublisherId( id, NULL );
    ok( hr == E_INVALIDARG, "PublisherId returned %#lx.\n", hr );
    hr = IPackageId_get_FullName( id, NULL );
    ok( hr == E_INVALIDARG, "FullName returned %#lx.\n", hr );
    hr = IPackageId_get_FamilyName( id, NULL );
    ok( hr == E_INVALIDARG, "FamilyName returned %#lx.\n", hr );
}

static void test_package_metadata( IPackageManager *manager )
{
    static const WCHAR full_name[] = L"WineTest.Metadata_1.2.3.4_neutral__1dd93kt3jvn14";
    static const WCHAR *files[] = {L"application.exe", L"AppxManifest.xml", L"logo44.png", L"logo150.png"};
    LONG (WINAPI *get_path)( const WCHAR *, UINT32 *, WCHAR * );
    WCHAR temp[MAX_PATH], path[MAX_PATH], uri_path[MAX_PATH + 10];
    HSTRING name = NULL, publisher = NULL, full = NULL, str = NULL;
    IIterable_Package *packages = NULL;
    IIterator_Package *iterator = NULL;
    IPackage *package = NULL, *fresh = NULL, *items[2] = {0};
    IStorageFolder *folder = NULL;
    IStorageItem *item = NULL;
    IPackageId *id = NULL, *id2 = NULL;
    IWeakReference *package_weak = NULL, *id_weak = NULL;
    IUriRuntimeClass *uri = NULL;
    IUriRuntimeClassFactory *factory;
    deployment_async *operation = NULL;
    boolean has_current;
    BOOL registered = FALSE, directory_created = FALSE;
    UINT32 length, count;
    unsigned int i;
    HRESULT hr;
    LONG ret;

    WindowsCreateString( L"WineTest.Metadata", 17, &name );
    WindowsCreateString( L"CN=Wine, O=The Wine Project, C=US", 33, &publisher );
    WindowsCreateString( full_name, ARRAY_SIZE(full_name) - 1, &full );
    hr = IPackageManager_FindPackagesByUserSecurityIdNamePublisher( manager, NULL, name, publisher, &packages );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IIterable_Package_First( packages, &iterator );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IIterator_Package_get_HasCurrent( iterator, &has_current );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    IIterator_Package_Release( iterator ); iterator = NULL;
    IIterable_Package_Release( packages ); packages = NULL;
    if (FAILED(hr) || has_current)
    {
        win_skip( "The test package is already registered.\n" );
        goto done;
    }
    GetTempPathW( ARRAY_SIZE(temp), temp );
    GetTempFileNameW( temp, L"wmd", 0, path );
    DeleteFileW( path );
    if (!CreateDirectoryW( path, NULL )) goto done;
    directory_created = TRUE;
    wcscpy( temp, path );
    swprintf( path, ARRAY_SIZE(path), L"%s\\application.exe", temp );
    if (!load_resource( L"application.exe", L"TESTDLL", path )) goto cleanup;
    swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", temp );
    if (!load_resource( L"metadata.xml", (const WCHAR *)RT_RCDATA, path )) goto cleanup;
    for (i = 2; i < ARRAY_SIZE(files); ++i)
    {
        WCHAR resource[40];
        swprintf( resource, ARRAY_SIZE(resource), L"metadata_%s", files[i] );
        swprintf( path, ARRAY_SIZE(path), L"%s\\%s", temp, files[i] );
        if (!load_resource( resource, (const WCHAR *)RT_RCDATA, path )) goto cleanup;
    }
    WindowsCreateString( L"Windows.Foundation.Uri", 22, &str );
    hr = RoGetActivationFactory( str, &IID_IUriRuntimeClassFactory, (void **)&factory );
    WindowsDeleteString( str ); str = NULL;
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) goto cleanup;
    swprintf( uri_path, ARRAY_SIZE(uri_path), L"file:///%s\\AppxManifest.xml", temp );
    WindowsCreateString( uri_path, wcslen( uri_path ), &str );
    hr = IUriRuntimeClassFactory_CreateUri( factory, str, &uri );
    IUriRuntimeClassFactory_Release( factory );
    WindowsDeleteString( str ); str = NULL;
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) goto cleanup;
    hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
    ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
    if (FAILED(hr) || !operation) goto cleanup;
    hr = await_deployment( operation );
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation ); operation = NULL;
    if (hr == HRESULT_FROM_WIN32( ERROR_INSTALL_POLICY_FAILURE ))
    {
        win_skip( "Development package registration is disabled.\n" );
        goto cleanup;
    }
    ok( hr == S_OK, "Registration returned %#lx.\n", hr );
    if (FAILED(hr)) goto cleanup;
    registered = TRUE;
    hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName( manager, NULL, full, &package );
    ok( hr == S_OK && package, "Got hr %#lx, package %p.\n", hr, package );
    if (FAILED(hr) || !package) goto cleanup;
    check_iids( "Package", (IInspectable *)package, &IID_IPackage );
    package_weak = get_weak_reference( (IInspectable *)package );
    if (package_weak) check_weak_reference( package_weak, &IID_IPackage, (IInspectable *)package );
    hr = IPackage_get_Id( package, NULL );
    ok( hr == E_INVALIDARG, "get_Id returned %#lx.\n", hr );
    hr = IPackage_get_Id( package, &id );
    ok( hr == S_OK && id, "Got hr %#lx, id %p.\n", hr, id );
    if (FAILED(hr) || !id) goto cleanup;
    hr = IPackage_get_Id( package, &id2 );
    ok( hr == S_OK && id == id2, "Got hr %#lx, ids %p, %p.\n", hr, id, id2 );
    if (id2) IPackageId_Release( id2 );
    check_iids( "PackageId", (IInspectable *)id, &IID_IPackageId );
    id_weak = get_weak_reference( (IInspectable *)id );
    if (id_weak) check_weak_reference( id_weak, &IID_IPackageId, (IInspectable *)id );
    check_package_interfaces( package, id );
    check_package_id( id );
    hr = IPackage_get_InstalledLocation( package, &folder );
    ok( hr == S_OK && folder, "Got hr %#lx, folder %p.\n", hr, folder );
    if (folder)
    {
        hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        IStorageFolder_Release( folder ); folder = NULL;
    }
    hr = IPackageManager_FindPackagesByUserSecurityIdNamePublisher( manager, NULL, name, publisher, &packages );
    ok( hr == S_OK && packages, "Got hr %#lx, packages %p.\n", hr, packages );
    if (packages)
    {
        hr = IIterable_Package_First( packages, &iterator );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        if (iterator)
        {
            count = 0;
            hr = IIterator_Package_GetMany( iterator, ARRAY_SIZE(items), items, &count );
            ok( hr == S_OK && count == 1, "Got hr %#lx, count %u.\n", hr, count );
            for (i = 0; i < min(count, ARRAY_SIZE(items)); ++i)
            {
                ok( items[i] != NULL, "Got NULL item %u.\n", i );
                if (items[i]) IPackage_Release( items[i] );
            }
            hr = IIterator_Package_get_HasCurrent( iterator, &has_current );
            ok( hr == S_OK && !has_current, "Got hr %#lx, has_current %u.\n", hr, has_current );
            IIterator_Package_Release( iterator ); iterator = NULL;
        }
    }
    get_path = (void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "GetPackagePathByFullName" );
    if (get_path)
    {
        length = ARRAY_SIZE(path);
        ret = get_path( full_name, &length, path );
        ok( !ret && !wcscmp( path, temp ), "Got ret %ld, path %s.\n", ret, wine_dbgstr_w(path) );
    }
    hr = IPackageManager_RemovePackageAsync( manager, full, &operation );
    ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
    if (FAILED(hr) || !operation) goto cleanup;
    hr = await_deployment( operation );
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation ); operation = NULL;
    ok( hr == S_OK, "Removal returned %#lx.\n", hr );
    if (FAILED(hr)) goto cleanup;
    registered = FALSE;
    if (packages)
    {
        hr = IIterable_Package_First( packages, &iterator );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        if (iterator)
        {
            hr = IIterator_Package_get_HasCurrent( iterator, &has_current );
            ok( hr == S_OK && has_current, "Got hr %#lx, has_current %u.\n", hr, has_current );
            IIterator_Package_Release( iterator ); iterator = NULL;
        }
        IIterable_Package_Release( packages ); packages = NULL;
    }
    IPackage_Release( package ); package = NULL;
    if (package_weak)
    {
        check_weak_reference( package_weak, &IID_IPackage, NULL );
        IWeakReference_Release( package_weak ); package_weak = NULL;
    }
    if (id_weak) check_weak_reference( id_weak, &IID_IPackageId, (IInspectable *)id );
    check_package_id( id );
    if (item)
    {
        hr = IStorageItem_get_Path( item, &str );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), temp ), "Got path %s.\n", debugstr_hstring(str) );
        WindowsDeleteString( str ); str = NULL;
    }
    hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName( manager, NULL, full, &fresh );
    ok( hr == S_OK && !fresh, "Got hr %#lx, package %p.\n", hr, fresh );
    if (get_path)
    {
        length = ARRAY_SIZE(path);
        ret = get_path( full_name, &length, path );
        ok( ret == ERROR_NOT_FOUND, "Got ret %ld.\n", ret );
    }
    hr = IPackageManager_RemovePackageAsync( manager, full, &operation );
    ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
    if (SUCCEEDED(hr) && operation)
    {
        hr = await_deployment( operation );
        ok( hr == HRESULT_FROM_WIN32( ERROR_INSTALL_PACKAGE_NOT_FOUND ), "Got hr %#lx.\n", hr );
        IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation ); operation = NULL;
    }
cleanup:
    if (registered)
    {
        hr = IPackageManager_RemovePackageAsync( manager, full, &operation );
        if (SUCCEEDED(hr) && operation)
        {
            hr = await_deployment( operation );
            ok( hr == S_OK, "Cleanup removal returned %#lx.\n", hr );
            if (SUCCEEDED(hr)) registered = FALSE;
            IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation ); operation = NULL;
        }
    }
done:
    if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
    if (iterator) IIterator_Package_Release( iterator );
    if (packages) IIterable_Package_Release( packages );
    if (fresh) IPackage_Release( fresh );
    if (item) IStorageItem_Release( item );
    if (package) IPackage_Release( package );
    if (package_weak)
    {
        check_weak_reference( package_weak, &IID_IPackage, NULL );
        IWeakReference_Release( package_weak );
    }
    if (id) IPackageId_Release( id );
    if (id_weak)
    {
        check_weak_reference( id_weak, &IID_IPackageId, NULL );
        IWeakReference_Release( id_weak );
    }
    if (uri) IUriRuntimeClass_Release( uri );
    WindowsDeleteString( name ); WindowsDeleteString( publisher ); WindowsDeleteString( full );
    if (directory_created && !registered) remove_test_directory( temp );
    else if (registered) trace( "Retaining registered package directory %s.\n", wine_dbgstr_w(temp) );
}

static void check_package_family_enumeration( const WCHAR *family, const WCHAR *full_name )
{
    LONG (WINAPI *get_packages)( const WCHAR *, UINT32 *, WCHAR **, UINT32 *, WCHAR * );
    UINT32 count = 0, length = 0, capacity, chars, i;
    WCHAR **names, *buffer;
    BOOL found = FALSE;
    LONG ret;

    get_packages = (void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "GetPackagesByPackageFamily" );
    if (!get_packages)
    {
        win_skip( "GetPackagesByPackageFamily is not available.\n" );
        return;
    }
    ret = get_packages( family, &count, NULL, &length, NULL );
    ok( ret == ERROR_INSUFFICIENT_BUFFER, "Got ret %ld.\n", ret );
    ok( count && length, "Got count %u, length %u.\n", count, length );
    if (ret != ERROR_INSUFFICIENT_BUFFER || !count || !length) return;
    names = HeapAlloc( GetProcessHeap(), 0, count * sizeof(*names) );
    buffer = HeapAlloc( GetProcessHeap(), 0, length * sizeof(*buffer) );
    ok( !!names && !!buffer, "Failed to allocate enumeration buffers.\n" );
    if (names && buffer)
    {
        capacity = count;
        chars = length;
        ret = get_packages( family, &capacity, names, &chars, buffer );
        ok( ret == ERROR_SUCCESS, "Got ret %ld.\n", ret );
        ok( capacity <= count && chars <= length, "Got count %u, length %u.\n", capacity, chars );
        if (!ret && capacity <= count && chars <= length)
        {
            for (i = 0; i < capacity; ++i)
            {
                BOOL in_buffer = (ULONG_PTR)names[i] >= (ULONG_PTR)buffer &&
                                  (ULONG_PTR)names[i] < (ULONG_PTR)(buffer + chars) &&
                                  !((ULONG_PTR)names[i] % sizeof(WCHAR));
                UINT32 j, remaining;

                ok( in_buffer, "Name %u is outside the buffer.\n", i );
                if (!in_buffer) continue;
                remaining = buffer + chars - names[i];
                for (j = 0; j < remaining && names[i][j]; ++j) /* nothing */;
                ok( j < remaining, "Name %u is not terminated.\n", i );
                if (j < remaining && !wcscmp( names[i], full_name )) found = TRUE;
            }
            ok( found, "Registered package %s was not enumerated.\n", wine_dbgstr_w(full_name) );
        }
        for (i = 0; i < count; ++i) names[i] = (WCHAR *)0xdeadbeef;
        memset( buffer, 0xcc, length * sizeof(*buffer) );
        capacity = 0;
        chars = length;
        ret = get_packages( family, &capacity, names, &chars, buffer );
        ok( ret == ERROR_SUCCESS, "Got ret %ld for a zero name count.\n", ret );
        ok( capacity == count && chars == length, "Got count %u, length %u.\n", capacity, chars );
        for (i = 0; i < count; ++i) ok( names[i] == (WCHAR *)0xdeadbeef, "Name %u was written.\n", i );
        for (i = 0; i < length; ++i) if (buffer[i] != 0xcccc) break;
        ok( i == length, "Character buffer was written at %u.\n", i );
        capacity = 0;
        chars = length;
        ret = get_packages( family, &capacity, NULL, &chars, buffer );
        ok( ret == ERROR_SUCCESS, "Got ret %ld with no name array.\n", ret );
        ok( capacity == count && chars == length, "Got count %u, length %u.\n", capacity, chars );
        for (i = 0; i < length; ++i) if (buffer[i] != 0xcccc) break;
        ok( i == length, "Character buffer was written at %u.\n", i );
        capacity = count;
        chars = length - 1;
        ret = get_packages( family, &capacity, names, &chars, buffer );
        ok( ret == ERROR_INSUFFICIENT_BUFFER, "Got ret %ld for a short character buffer.\n", ret );
        ok( capacity == count && chars == length, "Got count %u, length %u.\n", capacity, chars );
    }
    HeapFree( GetProcessHeap(), 0, buffer );
    HeapFree( GetProcessHeap(), 0, names );
}

/* Replace only the Properties payload in the owned metadata fixture. */
static BOOL write_framework_manifest( const WCHAR *directory, const char *property, BOOL malformed )
{
    HMODULE module = GetModuleHandleW( NULL );
    HRSRC resource = FindResourceW( module, L"metadata.xml", (const WCHAR *)RT_RCDATA );
    WCHAR path[MAX_PATH];
    const char *data;
    char *copy, *end;
    DWORD size, written;
    HANDLE file;
    BOOL ret;

    if (!resource) return FALSE;
    size = SizeofResource( module, resource );
    data = LockResource( LoadResource( module, resource ) );
    if (!(copy = HeapAlloc( GetProcessHeap(), 0, size + 1 ))) return FALSE;
    memcpy( copy, data, size );
    copy[size] = 0;
    end = strstr( copy, "</Properties>" );
    if (!end)
    {
        HeapFree( GetProcessHeap(), 0, copy );
        return FALSE;
    }
    swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", directory );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    ret = file != INVALID_HANDLE_VALUE;
    if (ret)
    {
        ret = WriteFile( file, copy, end - copy, &written, NULL ) && written == end - copy &&
              WriteFile( file, property, strlen(property), &written, NULL ) && written == strlen(property);
        if (ret && malformed)
            ret = WriteFile( file, "<mismatched></other>", 20, &written, NULL ) && written == 20;
        ret = ret && WriteFile( file, end, size - (end - copy), &written, NULL ) && written == size - (end - copy);
        CloseHandle( file );
    }
    HeapFree( GetProcessHeap(), 0, copy );
    return ret;
}

static void test_framework_registration( IPackageManager *manager, IUriRuntimeClass *uri,
                                         const WCHAR *directory, BOOL existing )
{
    static const WCHAR full_name[] = L"WineTest.Metadata_1.2.3.4_neutral__1dd93kt3jvn14";
    static const struct
    {
        const char *property;
        HRESULT error;
        BOOL malformed;
    } tests[] =
    {
        {"", S_OK},
        {"<Framework>false</Framework>", S_OK},
        {"<Framework>0</Framework>", S_OK},
        {"<Framework> \t\r\nfalse \n</Framework>", S_OK},
        {"<Framework>fa<![CDATA[l]]><!--split-->se</Framework>", S_OK},
        {"<Framework><![CDATA[ \t0\n]]></Framework>", S_OK},
        {"<f:Framework xmlns:f=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\">false</f:Framework>", S_OK},
        {"<Framework xmlns=\"urn:wine:foreign\">true</Framework>", S_OK},
        {"<DisplayName><Framework>true</Framework></DisplayName>", S_OK},
        {"<Framework>false</Framework><Framework>0</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>false</Framework><DisplayName>after</DisplayName>", S_OK},
        {"<Framework>true</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>1</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>tr<![CDATA[u]]><!--split-->e</Framework>", APPX_E_INVALID_MANIFEST},
        {"<f:Framework xmlns:f=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\">1</f:Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework/>", APPX_E_INVALID_MANIFEST},
        {"<Framework></Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework> \t\n</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>unknown</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>FALSE</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>fal se</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>false<x/></Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework><x/>false</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework><Framework>false</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>false</Framework><Framework>true</Framework>", APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework>", APPX_E_INVALID_MANIFEST, TRUE},
        {"<Framework>false</Framework>", APPX_E_INVALID_MANIFEST, TRUE},
    };
    LONG (WINAPI *get_path)( const WCHAR *, UINT32 *, WCHAR * );
    deployment_async *operation;
    BYTE before_data[4096], after_data[4096];
    DWORD before_size, after_size, before_type, after_type;
    LSTATUS before_status, after_status;
    PACL before, after;
    HSTRING full;
    HRESULT hr, extended;
    UINT32 length;
    unsigned int i;
    LONG ret;

    /* Wine schema-error and rollback policy, without a native HRESULT claim.
     * Every true case here has prohibited Applications and Capabilities. */
    if (strcmp( winetest_platform, "wine" )) return;
    get_path = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "GetPackagePathByFullName" );
    WindowsCreateString( full_name, ARRAY_SIZE(full_name) - 1, &full );
    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        if (existing && tests[i].error == S_OK) continue;
        winetest_push_context( "Framework %u, existing %u", i, existing );
        before = copy_named_dacl( directory );
        before_size = sizeof(before_data);
        before_status = RegGetValueW( HKEY_CURRENT_USER, L"Software\\Wine\\AppModel\\Packages", full_name,
                                      RRF_RT_ANY, &before_type, before_data, &before_size );
        ok( before_status == (existing ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND), "Got catalog status %ld.\n", before_status );
        ok( write_framework_manifest( directory, tests[i].property, tests[i].malformed ), "Failed to write manifest.\n" );
        operation = NULL;
        hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
        ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
        if (SUCCEEDED(hr) && operation)
        {
            hr = await_deployment_result( operation, &extended );
            trace( "operation %#lx, extended %#lx, expected %#lx.\n", hr, extended, tests[i].error );
            ok( hr == tests[i].error, "Got operation error %#lx, expected %#lx.\n", hr, tests[i].error );
            if (tests[i].malformed)
                ok( extended == WC_E_ELEMENTMATCH, "Expected XML tag mismatch, got %#lx.\n", extended );
            else ok( extended == hr, "Got extended error %#lx, operation error %#lx.\n", extended, hr );
            IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
            after = copy_named_dacl( directory );
            if (FAILED(tests[i].error) && before && after)
                ok( before->AclSize == after->AclSize && !memcmp( before, after, before->AclSize ), "Rejection changed DACL.\n" );
            HeapFree( GetProcessHeap(), 0, after );
            after_size = sizeof(after_data);
            after_status = RegGetValueW( HKEY_CURRENT_USER, L"Software\\Wine\\AppModel\\Packages", full_name,
                                         RRF_RT_ANY, &after_type, after_data, &after_size );
            if (FAILED(tests[i].error))
            {
                ok( after_status == before_status, "Rejection changed catalog status %ld to %ld.\n", before_status, after_status );
                if (!before_status && !after_status)
                    ok( before_type == after_type && before_size == after_size && !memcmp( before_data, after_data, before_size ),
                        "Rejection changed catalog data.\n" );
            }
            length = 0;
            ret = get_path( full_name, &length, NULL );
            ok( ret == (existing || SUCCEEDED(tests[i].error) ? ERROR_INSUFFICIENT_BUFFER : ERROR_NOT_FOUND),
                "Unexpected catalog result %ld.\n", ret );
            if (!existing && SUCCEEDED(hr))
            {
                operation = NULL;
                hr = IPackageManager_RemovePackageAsync( manager, full, &operation );
                ok( hr == S_OK && operation, "Got cleanup hr %#lx, operation %p.\n", hr, operation );
                if (SUCCEEDED(hr) && operation)
                {
                    hr = await_deployment( operation );
                    ok( hr == S_OK, "Cleanup removal returned %#lx.\n", hr );
                    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
                }
            }
        }
        HeapFree( GetProcessHeap(), 0, before );
        winetest_pop_context();
    }
    ok( write_framework_manifest( directory, "", FALSE ), "Failed to restore ordinary manifest.\n" );
    WindowsDeleteString( full );
}

static void check_full_package_id_buffer( const BYTE *buffer, UINT32 size )
{
    const PACKAGE_ID *id = (const PACKAGE_ID *)buffer;
    const WCHAR *strings[] = {id->name, id->publisher, id->publisherId};
    static const WCHAR *expected[] = {L"WineTest.Metadata", L"CN=Wine, O=The Wine Project, C=US",
                                       L"1dd93kt3jvn14"};
    BOOL wine = !strcmp( winetest_platform, "wine" );
    unsigned int i;

    if (wine) ok( !id->reserved, "Got reserved %u.\n", id->reserved );
    ok( id->processorArchitecture == PROCESSOR_ARCHITECTURE_NEUTRAL, "Got architecture %u.\n",
        id->processorArchitecture );
    ok( id->version.Major == 1 && id->version.Minor == 2 && id->version.Build == 3 &&
        id->version.Revision == 4, "Got version %s.\n", wine_dbgstr_longlong(id->version.Version) );
    ok( !id->resourceId, "Expected absent resource ID, got %p.\n", id->resourceId );
    for (i = 0; i < ARRAY_SIZE(strings); ++i)
    {
        SIZE_T bytes = (wcslen( expected[i] ) + 1) * sizeof(WCHAR);
        BOOL valid = !!strings[i];

        ok( valid, "String %u is NULL.\n", i );
        /* Caller-storage layout/alignment is a Wine safety invariant; native
         * pointer layout has not been observed for this FULL fixture. */
        if (wine)
        {
            valid = (ULONG_PTR)strings[i] >= (ULONG_PTR)(buffer + sizeof(*id)) &&
                    size >= bytes && (ULONG_PTR)strings[i] <= (ULONG_PTR)(buffer + size - bytes) &&
                    !((ULONG_PTR)strings[i] % sizeof(WCHAR));
            ok( valid, "String %u is outside the caller buffer or unaligned: %p.\n", i, strings[i] );
        }
        if (valid) ok( i == 1 ? !wcscmp( strings[i], expected[i] ) : !wcsicmp( strings[i], expected[i] ),
                       "String %u differs.\n", i );
    }
}

static BYTE *check_full_package_id( const WCHAR *full_name, BOOL registered, UINT32 *size )
{
    LONG (WINAPI *get_id)( const WCHAR *, UINT32, UINT32 *, BYTE * );
    BYTE absent[1024], *buffer;
    UINT32 length = 0;
    unsigned int i;
    LONG ret;

    get_id = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "PackageIdFromFullName" );
    if (!get_id)
    {
        win_skip( "PackageIdFromFullName is not available.\n" );
        return NULL;
    }
    ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, NULL );
    if (!registered)
    {
        ok( ret == ERROR_NOT_FOUND, "Unregistered FULL query returned %ld.\n", ret );
        length = sizeof(absent);
        memset( absent, 0xcc, sizeof(absent) );
        ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, absent );
        ok( ret == ERROR_NOT_FOUND, "Supplied unregistered FULL query returned %ld.\n", ret );
        trace( "FULL absent %s: supplied ret %ld, length %u.\n", wine_dbgstr_w(full_name), ret, length );
        return NULL;
    }
    ok( ret == ERROR_INSUFFICIENT_BUFFER, "FULL size query returned %ld.\n", ret );
    ok( length >= sizeof(PACKAGE_ID) && length < 32768, "Got FULL size %u.\n", length );
    if (ret != ERROR_INSUFFICIENT_BUFFER || length < sizeof(PACKAGE_ID) || length >= 32768) return NULL;
    *size = length;
    buffer = HeapAlloc( GetProcessHeap(), 0, length + 16 );
    ok( !!buffer, "Failed to allocate FULL buffer.\n" );
    if (!buffer) return NULL;
    memset( buffer, 0xcc, length + 16 );
    --length;
    ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, buffer + 8 );
    ok( ret == ERROR_INSUFFICIENT_BUFFER, "Short FULL query returned %ld.\n", ret );
    ok( length == *size, "Got short FULL size %u, expected %u.\n", length, *size );
    for (i = 0; i < 8; ++i) if (buffer[i] != 0xcc) break;
    ok( i == 8, "Short FULL query changed prefix guard byte %u.\n", i );
    for (i = 8 + *size - 1; i < *size + 16; ++i) if (buffer[i] != 0xcc) break;
    ok( i == *size + 16, "Short FULL query changed suffix guard byte %u.\n", i );
    if (!strcmp( winetest_platform, "wine" ))
    {
        for (i = 0; i < *size + 16; ++i) if (buffer[i] != 0xcc) break;
        ok( i == *size + 16, "Wine short FULL query changed byte %u.\n", i );
    }
    length = *size;
    ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, buffer + 8 );
    ok( ret == ERROR_SUCCESS, "Exact FULL query returned %ld.\n", ret );
    ok( length == *size, "Got exact FULL size %u, expected %u.\n", length, *size );
    for (i = 0; i < 8; ++i) if (buffer[i] != 0xcc || buffer[8 + *size + i] != 0xcc) break;
    ok( i == 8, "Exact FULL query changed guard byte %u.\n", i );
    if (ret) { HeapFree( GetProcessHeap(), 0, buffer ); return NULL; }
    trace( "FULL registered %s: size %u.\n", wine_dbgstr_w(full_name), *size );
    check_full_package_id_buffer( buffer + 8, *size );
    if (!strcmp( winetest_platform, "wine" ))
    {
        BYTE *odd = HeapAlloc( GetProcessHeap(), 0, *size + 19 );
        PACKAGE_ID id;

        ok( !!odd, "Failed to allocate odd FULL buffer.\n" );
        if (odd)
        {
            memset( odd, 0xcc, *size + 19 );
            length = *size;
            ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, odd + 9 );
            ok( ret == ERROR_INSUFFICIENT_BUFFER && length == *size + 1,
                "Odd FULL sizing returned %ld, length %u.\n", ret, length );
            for (i = 0; i < *size + 19; ++i) if (odd[i] != 0xcc) break;
            ok( i == *size + 19, "Odd FULL sizing changed byte %u.\n", i );
            length = *size + 1;
            ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, odd + 9 );
            ok( !ret && length == *size + 1, "Odd FULL query returned %ld, length %u.\n", ret, length );
            for (i = 0; i < 9; ++i) if (odd[i] != 0xcc || odd[10 + *size + i] != 0xcc) break;
            ok( i == 9, "Odd FULL query changed guard byte %u.\n", i );
            if (!ret)
            {
                memcpy( &id, odd + 9, sizeof(id) );
                ok( !((ULONG_PTR)id.publisher % sizeof(WCHAR)), "Odd publisher is unaligned.\n" );
                ok( !wcscmp( id.publisher, L"CN=Wine, O=The Wine Project, C=US" ), "Odd publisher differs.\n" );
            }
            HeapFree( GetProcessHeap(), 0, odd );
        }
    }
    return buffer;
}

/* These corruptions exercise Wine's private snapshot safety policy, not
 * Windows registry layouts or native malformed-name/error precedence. */
static void check_full_package_id_catalog( const WCHAR *full_name )
{
    LONG (WINAPI *get_id)( const WCHAR *, UINT32, UINT32 *, BYTE * );
    struct wine_package_data *original = NULL, *changed = NULL;
    BYTE output[1024];
    HKEY user = NULL, key = NULL;
    HANDLE mutex;
    DWORD size = 0, wait;
    UINT32 length;
    unsigned int i, j;
    LONG ret;

    if (strcmp( winetest_platform, "wine" )) return;
    get_id = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "PackageIdFromFullName" );
    if (!get_id) return;
    mutex = CreateMutexW( NULL, FALSE, WINE_PACKAGE_DEPLOYMENT_MUTEX );
    ok( !!mutex, "Failed to create deployment mutex.\n" );
    if (!mutex) return;
    wait = WaitForSingleObject( mutex, INFINITE );
    ok( wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED, "Wait returned %lu.\n", wait );
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) { CloseHandle( mutex ); return; }
    ret = RegOpenCurrentUser( KEY_READ | KEY_WRITE, &user );
    if (!ret) ret = RegOpenKeyExW( user, WINE_PACKAGE_REGISTRY_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key );
    if (!ret) ret = RegQueryValueExW( key, full_name, NULL, NULL, NULL, &size );
    ok( !ret && size >= sizeof(*original), "Catalog read returned %ld, size %lu.\n", ret, size );
    if (ret || size < sizeof(*original)) goto done;
    original = HeapAlloc( GetProcessHeap(), 0, size );
    changed = HeapAlloc( GetProcessHeap(), 0, size );
    if (!original || !changed) goto done;
    ret = RegQueryValueExW( key, full_name, NULL, NULL, (BYTE *)original, &size );
    ok( !ret, "Catalog snapshot returned %ld.\n", ret );
    if (ret) goto done;
    for (i = 0; i < 6; ++i)
    {
        memcpy( changed, original, size );
        switch (i)
        {
        case 0: changed->format = ~0u; break;
        case 1: ((WCHAR *)((BYTE *)changed + changed->name))[0] = 'X'; break;
        case 2: ++changed->version; break;
        case 3: changed->architecture = PROCESSOR_ARCHITECTURE_AMD64; break;
        case 4: changed->resource_id = changed->name; break;
        case 5: ((WCHAR *)((BYTE *)changed + changed->publisher_id))[0] = '0'; break;
        }
        ret = RegSetValueExW( key, full_name, 0, REG_BINARY, (BYTE *)changed, size );
        ok( !ret, "Corruption %u write returned %ld.\n", i, ret );
        if (ret) break;
        memset( output, 0xcc, sizeof(output) );
        length = sizeof(output);
        ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, output );
        ok( ret == ERROR_INVALID_DATA, "Corruption %u returned %ld.\n", i, ret );
        ok( length == sizeof(output), "Corruption %u changed length to %u.\n", i, length );
        for (j = 0; j < sizeof(output); ++j) if (output[j] != 0xcc) break;
        ok( j == sizeof(output), "Corruption %u changed byte %u.\n", i, j );
    }
    ret = RegSetValueExW( key, full_name, 0, REG_BINARY, (BYTE *)original, size );
    ok( !ret, "Catalog restore returned %ld.\n", ret );
done:
    HeapFree( GetProcessHeap(), 0, original );
    HeapFree( GetProcessHeap(), 0, changed );
    if (key) RegCloseKey( key );
    if (user) RegCloseKey( user );
    ReleaseMutex( mutex );
    CloseHandle( mutex );
}

/* Replace Identity only; the rest of the owned package remains unchanged. */
static BOOL write_identity_manifest( const WCHAR *directory, const char *attributes, BOOL malformed )
{
    HMODULE module = GetModuleHandleW( NULL );
    HRSRC resource = FindResourceW( module, L"metadata.xml", (const WCHAR *)RT_RCDATA );
    const char *data, *start, *end;
    char *copy;
    WCHAR path[MAX_PATH];
    DWORD size, written;
    HANDLE file;
    BOOL ret = FALSE;

    if (!resource) return FALSE;
    size = SizeofResource( module, resource );
    data = LockResource( LoadResource( module, resource ) );
    if (!(copy = HeapAlloc( GetProcessHeap(), 0, size + 1 ))) return FALSE;
    memcpy( copy, data, size );
    copy[size] = 0;
    start = strstr( copy, "<Identity " );
    end = start ? strstr( start, "/>" ) : NULL;
    if (!end) goto done;
    end += 2;
    swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", directory );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) goto done;
    ret = WriteFile( file, copy, start - copy, &written, NULL ) && written == start - copy &&
          WriteFile( file, attributes, strlen(attributes), &written, NULL ) && written == strlen(attributes);
    if (ret && malformed)
        ret = WriteFile( file, "<mismatched></other>", 20, &written, NULL ) && written == 20;
    ret = ret && WriteFile( file, end, size - (end - copy), &written, NULL ) && written == size - (end - copy);
    CloseHandle( file );
done:
    HeapFree( GetProcessHeap(), 0, copy );
    return ret;
}

static DWORD package_catalog_count(void)
{
    HKEY key;
    DWORD count = 0;
    LONG ret = RegOpenKeyExW( HKEY_CURRENT_USER, WINE_PACKAGE_REGISTRY_KEY, 0, KEY_QUERY_VALUE, &key );

    if (ret == ERROR_FILE_NOT_FOUND) return 0;
    ok( !ret, "Catalog open returned %ld.\n", ret );
    if (ret) return 0;
    ret = RegQueryInfoKeyW( key, NULL, NULL, NULL, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL );
    ok( !ret, "Catalog count returned %ld.\n", ret );
    RegCloseKey( key );
    return count;
}

/* Documented Package String domain, exercised through the producer and FULL.
 * HRESULTs, catalog and ACL invariants here describe Wine, not native parity. */
static void test_package_strings( IPackageManager *manager, IUriRuntimeClass *uri,
                                 const WCHAR *directory, BOOL existing )
{
    static const char *reserved[] =
    {
        ".", "..", "CoN", "pRn", "AuX", "NuL", "CoM1", "cOm2", "Com3", "coM4", "COM5",
        "com6", "Com7", "cOM8", "CoM9", "LpT1", "lPt2", "lpT3", "LPT4", "Lpt5", "lpt6",
        "LPt7", "lPT8", "Lpt9", "CoN.foo", "pRn.foo", "AuX.foo", "NuL.foo", "CoM1.foo",
        "lPt9.foo", "Xn--foo", "foo.XN--bar", "foo.", "~"
    };
    static const char *valid[] = {"auxiliary", "com10", "foo.con", "-abc", "MiXeD.Res"};
    static const WCHAR original_name[] = L"WineTest.Metadata_1.2.3.4_neutral__1dd93kt3jvn14";
    LONG (WINAPI *get_id)( const WCHAR *, UINT32, UINT32 *, BYTE * );
    BYTE before_data[4096], after_data[4096], output[1024];
    char attributes[512], name[52], resource[32];
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    deployment_async *operation;
    DWORD before_size, after_size, before_type, after_type;
    LONG before_status, after_status, ret;
    UINT32 length;
    PACL before, after, pristine;
    HSTRING full;
    HRESULT hr, extended;
    unsigned int field, i, j, count = ARRAY_SIZE(reserved) + ARRAY_SIZE(valid) + 6;
    BOOL accepted, malformed;
    DWORD catalog_count;

    if (strcmp( winetest_platform, "wine" )) return;
    get_id = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "PackageIdFromFullName" );
    pristine = copy_named_dacl( directory );
    for (field = 0; field < 2; ++field) for (i = 0; i < count; ++i)
    {
        const char *value;
        unsigned int extra = i - ARRAY_SIZE(reserved) - ARRAY_SIZE(valid);

        strcpy( name, "WineTest.Metadata" );
        resource[0] = 0;
        accepted = i >= ARRAY_SIZE(reserved);
        malformed = i == count - 1;
        if (i < ARRAY_SIZE(reserved)) value = reserved[i];
        else if (i < ARRAY_SIZE(reserved) + ARRAY_SIZE(valid)) value = valid[i - ARRAY_SIZE(reserved)];
        else
        {
            value = "";
            /* absent, empty, below minimum, maximum, above maximum, invalid + XML error */
            if (extra == 2) value = field ? "a" : "ab";
            else if (extra == 3 || extra == 4)
            {
                char *str = field ? resource : name;
                memset( str, 'a', (field ? 30 : 50) + (extra == 4) );
                str[(field ? 30 : 50) + (extra == 4)] = 0;
                value = str;
            }
            else if (extra == 5) value = "CoN";
            accepted = field ? extra < 4 : extra == 3;
        }
        if (field) { if (value != resource) strcpy( resource, value ); }
        else if (value != name) strcpy( name, value );
        winetest_push_context( "Package String field %u case %u existing %u", field, i, existing );
        if (extra == 0 && i >= ARRAY_SIZE(reserved) + ARRAY_SIZE(valid))
            snprintf( attributes, sizeof(attributes), "<Identity %s Publisher=\"CN=Wine, O=The Wine Project, C=US\" Version=\"1.2.3.4\" ProcessorArchitecture=\"neutral\" />",
                      field ? "Name=\"WineTest.Metadata\"" : "ResourceId=\"\"" );
        else
            snprintf( attributes, sizeof(attributes), "<Identity Name=\"%s\" ResourceId=\"%s\" Publisher=\"CN=Wine, O=The Wine Project, C=US\" Version=\"1.2.3.4\" ProcessorArchitecture=\"neutral\" />", name, resource );
        swprintf( full_name, ARRAY_SIZE(full_name), L"%S_1.2.3.4_neutral_%S_1dd93kt3jvn14", name, resource );
        /* Existing-registration phase only tries invalid replacements. */
        if (existing && accepted) { winetest_pop_context(); continue; }
        before = copy_named_dacl( directory );
        catalog_count = package_catalog_count();
        before_size = sizeof(before_data);
        before_status = RegGetValueW( HKEY_CURRENT_USER, WINE_PACKAGE_REGISTRY_KEY, original_name,
                                     RRF_RT_ANY, &before_type, before_data, &before_size );
        ok( before_status == (existing ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND), "Got original status %ld.\n", before_status );
        ok( write_identity_manifest( directory, attributes, malformed ), "Failed to write identity.\n" );
        operation = NULL;
        hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
        ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
        if (SUCCEEDED(hr) && operation)
        {
            hr = await_deployment_result( operation, &extended );
            trace( "string operation %#lx, extended %#lx, accepted %u.\n", hr, extended, accepted );
            ok( hr == (accepted ? S_OK : APPX_E_INVALID_MANIFEST), "Got operation %#lx.\n", hr );
            ok( extended == (malformed ? WC_E_ELEMENTMATCH : hr), "Got extended %#lx.\n", extended );
            IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
            after = copy_named_dacl( directory );
            if (!accepted && before && after)
                ok( before->AclSize == after->AclSize && !memcmp( before, after, before->AclSize ), "Rejection changed DACL.\n" );
            HeapFree( GetProcessHeap(), 0, after );
            after_size = sizeof(after_data);
            after_status = RegGetValueW( HKEY_CURRENT_USER, WINE_PACKAGE_REGISTRY_KEY, original_name,
                                        RRF_RT_ANY, &after_type, after_data, &after_size );
            if (!accepted)
            {
                ok( package_catalog_count() == catalog_count, "Rejection changed catalog value count.\n" );
                ok( before_status == after_status, "Rejection changed original status to %ld.\n", after_status );
                if (!before_status && !after_status)
                    ok( before_size == after_size && before_type == after_type && !memcmp( before_data, after_data, before_size ), "Rejection changed original catalog bytes.\n" );
            }
            if (get_id && (i < ARRAY_SIZE(reserved) + ARRAY_SIZE(valid) || extra == 3 || extra == 4))
            {
                memset( output, 0xcc, sizeof(output) );
                length = sizeof(output);
                ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, output );
                /* '~' remains a public bundle exception outside Package String. */
                ok( ret == (accepted ? ERROR_SUCCESS : !strcmp(value, "~") && field ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER), "FULL returned %ld.\n", ret );
                if (accepted && !ret)
                {
                    PACKAGE_ID *id = (PACKAGE_ID *)output;
                    ok( !wcscmp( id->name, field ? L"WineTest.Metadata" : full_name ) ||
                        (!field && wcslen(id->name) == strlen(name) && !wcsncmp( id->name, full_name, strlen(name) )), "FULL changed name spelling.\n" );
                    if (resource[0])
                    {
                        WCHAR expected[32];
                        swprintf( expected, ARRAY_SIZE(expected), L"%S", resource );
                        ok( id->resourceId && !wcscmp( id->resourceId, expected ), "FULL changed resource spelling.\n" );
                    }
                    for (j = 0; full_name[j]; ++j)
                        if (full_name[j] >= 'a' && full_name[j] <= 'z') full_name[j] -= 'a' - 'A';
                    length = sizeof(output);
                    ret = get_id( full_name, PACKAGE_INFORMATION_FULL, &length, output );
                    ok( !ret, "Case-insensitive FULL returned %ld.\n", ret );
                }
                else
                {
                    for (j = 0; j < sizeof(output); ++j) if (output[j] != 0xcc) break;
                    ok( length == sizeof(output) && j == sizeof(output), "Failed FULL changed output.\n" );
                }
            }
            if (SUCCEEDED(hr))
            {
                WindowsCreateString( full_name, wcslen(full_name), &full );
                operation = NULL;
                hr = IPackageManager_RemovePackageAsync( manager, full, &operation );
                ok( hr == S_OK && operation, "Cleanup returned %#lx.\n", hr );
                if (SUCCEEDED(hr) && operation)
                {
                    hr = await_deployment( operation );
                    ok( hr == S_OK, "Cleanup result %#lx.\n", hr );
                    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
                }
                WindowsDeleteString( full );
            }
        }
        HeapFree( GetProcessHeap(), 0, before );
        /* Removal deliberately leaves persistent family ACEs. Keep cases
         * independent without obscuring the pre-restoration failure checks. */
        if (pristine)
            ok( !SetNamedSecurityInfoW( (WCHAR *)directory, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                        NULL, NULL, pristine, NULL ), "Failed to restore fixture DACL.\n" );
        winetest_pop_context();
    }
    HeapFree( GetProcessHeap(), 0, pristine );
    ok( write_framework_manifest( directory, "", FALSE ), "Failed to restore manifest.\n" );
}

static void test_leaf_frameworks( IPackageManager *manager );
static void check_catalog_identity( IPackageManager *manager, HKEY key, HSTRING full );

static void check_package_data_folders( const WCHAR *family )
{
    static const WCHAR *const folders[] = {L"LocalState", L"RoamingState"};
    WCHAR profile[MAX_PATH], path[2 * MAX_PATH];
    DWORD attributes;
    unsigned int i;
    HRESULT hr;

    hr = SHGetFolderPathW( NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, profile );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (hr != S_OK) return;

    for (i = 0; i < ARRAY_SIZE(folders); ++i)
    {
        swprintf( path, ARRAY_SIZE(path), L"%s\\Packages\\%s\\%s", profile, family, folders[i] );
        attributes = GetFileAttributesW( path );
        ok( attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY),
            "Expected %s at registration, got attributes %#lx.\n", wine_dbgstr_w(folders[i]), attributes );
    }
}

static void test_package_registration( IPackageManager *manager )
{
    static const WCHAR full_name[] = L"WineTest.Metadata_1.2.3.4_neutral__1dd93kt3jvn14";
    static const WCHAR upper_full_name[] = L"WINETEST.METADATA_1.2.3.4_NEUTRAL__1DD93KT3JVN14";
    static const WCHAR *files[] = {L"application.exe", L"AppxManifest.xml", L"logo44.png", L"logo150.png"};
    LONG (WINAPI *get_path)( const WCHAR *, UINT32 *, WCHAR * );
    WCHAR temp[MAX_PATH], path[MAX_PATH], uri_path[MAX_PATH + 10];
    IUriRuntimeClassFactory *factory = NULL;
    deployment_async *operation = NULL;
    IUriRuntimeClass *uri = NULL;
    HSTRING full = NULL, str = NULL;
    PACL before_dacl = NULL, registered_dacl = NULL, removed_dacl = NULL;
    BOOL registered = FALSE, directory_created = FALSE;
    BYTE *full_id = NULL;
    UINT32 capacity, length, full_id_size = 0;
    unsigned int i;
    HRESULT hr;
    LONG ret;

    get_path = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "GetPackagePathByFullName" );
    if (!get_path)
    {
        win_skip( "GetPackagePathByFullName is not available.\n" );
        return;
    }
    length = 0;
    if (get_path( full_name, &length, NULL ) != ERROR_NOT_FOUND)
    {
        win_skip( "The registration test package is already present.\n" );
        return;
    }

    check_full_package_id( full_name, FALSE, &full_id_size );
    check_full_package_id( upper_full_name, FALSE, &full_id_size );

    GetTempPathW( ARRAY_SIZE(temp), temp );
    GetTempFileNameW( temp, L"wdr", 0, path );
    DeleteFileW( path );
    if (!CreateDirectoryW( path, NULL ))
    {
        skip( "Failed to create the package directory, error %lu.\n", GetLastError() );
        return;
    }
    directory_created = TRUE;
    wcscpy( temp, path );
    for (i = 0; i < ARRAY_SIZE(files); ++i)
    {
        const WCHAR *resource = files[i];
        WCHAR resource_name[40];

        swprintf( path, ARRAY_SIZE(path), L"%s\\%s", temp, files[i] );
        if (i == 1) resource = L"metadata.xml";
        else if (i > 1)
        {
            swprintf( resource_name, ARRAY_SIZE(resource_name), L"metadata_%s", files[i] );
            resource = resource_name;
        }
        if (!load_resource( resource, i ? (const WCHAR *)RT_RCDATA : L"TESTDLL", path )) goto done;
    }
    before_dacl = copy_named_dacl( temp );

    WindowsCreateString( L"Windows.Foundation.Uri", 22, &str );
    hr = RoGetActivationFactory( str, &IID_IUriRuntimeClassFactory, (void **)&factory );
    WindowsDeleteString( str ); str = NULL;
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    swprintf( uri_path, ARRAY_SIZE(uri_path), L"file:///%s\\AppxManifest.xml", temp );
    WindowsCreateString( uri_path, wcslen( uri_path ), &str );
    hr = IUriRuntimeClassFactory_CreateUri( factory, str, &uri );
    WindowsDeleteString( str ); str = NULL;
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
    ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
    if (FAILED(hr) || !operation) goto done;
    hr = await_deployment( operation );
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation ); operation = NULL;
    if (hr == HRESULT_FROM_WIN32(ERROR_INSTALL_POLICY_FAILURE))
    {
        win_skip( "Development package registration is disabled.\n" );
        goto done;
    }
    ok( hr == S_OK, "Registration returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    registered = TRUE;
    check_package_data_folders( L"WineTest.Metadata_1dd93kt3jvn14" );
    check_full_package_id_catalog( full_name );
    full_id = check_full_package_id( full_name, TRUE, &full_id_size );
    {
        UINT32 size;
        BYTE *upper_id = check_full_package_id( upper_full_name, TRUE, &size );
        HeapFree( GetProcessHeap(), 0, upper_id );
        upper_id = check_full_package_id( L"WineTest.Metadata_1.2.3.4_neutral__1DD93KT3JVN14", TRUE, &size );
        HeapFree( GetProcessHeap(), 0, upper_id );
    }
    check_package_family_enumeration( L"WineTest.Metadata_1dd93kt3jvn14", full_name );
    registered_dacl = copy_named_dacl( temp );
    check_registered_dacl( before_dacl, registered_dacl );
    test_leaf_frameworks( manager );
    test_framework_registration( manager, uri, temp, TRUE );
    test_package_strings( manager, uri, temp, TRUE );

    length = 0;
    ret = get_path( full_name, &length, NULL );
    ok( ret == ERROR_INSUFFICIENT_BUFFER, "Got ret %ld.\n", ret );
    ok( length == wcslen( temp ) + 1, "Got length %u, expected %Iu.\n", length, wcslen(temp) + 1 );
    if (length <= ARRAY_SIZE(path))
    {
        capacity = length;
        path[0] = 0;
        ret = get_path( full_name, &capacity, path );
        ok( ret == ERROR_SUCCESS, "Got ret %ld.\n", ret );
        ok( capacity == length, "Got capacity %u, expected %u.\n", capacity, length );
        ok( !wcscmp( path, temp ), "Got path %s, expected %s.\n", wine_dbgstr_w(path), wine_dbgstr_w(temp) );
    }

    WindowsCreateString( full_name, ARRAY_SIZE(full_name) - 1, &full );
    {
        deployment_async *invalid = (void *)0xdeadbeef;
        IPackageManager2 *manager2;
        hr = IPackageManager_QueryInterface( manager, &IID_IPackageManager2, (void **)&manager2 );
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IPackageManager2_RemovePackageWithOptionsAsync( manager2, full,
                    RemovalOptions_PreserveApplicationData | RemovalOptions_PreserveRoamableApplicationData, &invalid );
            ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), "Got hr %#lx.\n", hr );
            ok( !invalid, "Got operation %p.\n", invalid );
            if (invalid && invalid != (void *)0xdeadbeef)
                IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( invalid );
            length = 0;
            ret = get_path( full_name, &length, NULL );
            ok( ret == ERROR_INSUFFICIENT_BUFFER, "Invalid removal options changed the catalog, ret %ld.\n", ret );
            IPackageManager2_Release( manager2 );
        }
    }
    hr = IPackageManager_RemovePackageAsync( manager, full, &operation );
    ok( hr == S_OK && operation, "Got hr %#lx, operation %p.\n", hr, operation );
    if (SUCCEEDED(hr) && operation)
    {
        hr = await_deployment( operation );
        ok( hr == S_OK, "Removal returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            registered = FALSE;
            removed_dacl = copy_named_dacl( temp );
            check_removed_dacl( registered_dacl, removed_dacl );
        }
        IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation ); operation = NULL;
    }
    length = 0;
    ret = get_path( full_name, &length, NULL );
    ok( ret == ERROR_NOT_FOUND, "Got ret %ld.\n", ret );
    check_full_package_id( full_name, FALSE, &full_id_size );
    check_full_package_id( upper_full_name, FALSE, &full_id_size );
    /* Retained caller-string ownership across removal is Wine-only evidence. */
    if (full_id && !strcmp( winetest_platform, "wine" ))
        check_full_package_id_buffer( full_id + 8, full_id_size );
    test_framework_registration( manager, uri, temp, FALSE );
    test_package_strings( manager, uri, temp, FALSE );

    IUriRuntimeClass_Release( uri ); uri = NULL;
    swprintf( uri_path, ARRAY_SIZE(uri_path), L"file:///%s\\missing.xml", temp );
    WindowsCreateString( uri_path, wcslen( uri_path ), &str );
    hr = IUriRuntimeClassFactory_CreateUri( factory, str, &uri );
    WindowsDeleteString( str ); str = NULL;
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        operation = (void *)0xdeadbeef;
        hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
        ok( hr == E_INVALIDARG, "Got hr %#lx.\n", hr );
        ok( !operation || broken( operation == (void *)0xdeadbeef ), "Got operation %p.\n", operation );
    }

done:
    if (registered)
    {
        if (!full) WindowsCreateString( full_name, ARRAY_SIZE(full_name) - 1, &full );
        hr = IPackageManager_RemovePackageAsync( manager, full, &operation );
        if (SUCCEEDED(hr) && operation)
        {
            hr = await_deployment( operation );
            ok( hr == S_OK, "Cleanup removal returned %#lx.\n", hr );
            if (SUCCEEDED(hr)) registered = FALSE;
            IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation ); operation = NULL;
        }
    }
    if (operation && operation != (void *)0xdeadbeef)
        IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
    if (uri) IUriRuntimeClass_Release( uri );
    if (factory) IUriRuntimeClassFactory_Release( factory );
    WindowsDeleteString( str );
    WindowsDeleteString( full );
    HeapFree( GetProcessHeap(), 0, full_id );
    HeapFree( GetProcessHeap(), 0, removed_dacl );
    HeapFree( GetProcessHeap(), 0, registered_dacl );
    HeapFree( GetProcessHeap(), 0, before_dacl );
    if (directory_created && !registered) remove_test_directory( temp );
    else if (registered) trace( "Retaining registered package directory %s.\n", wine_dbgstr_w(temp) );
}


/* This is a Wine syntactic-tag/normalization regression, not a native oracle. */
static void save_shared_acl( const char *phase, PACL acl )
{
    char directory[MAX_PATH], path[MAX_PATH];
    DWORD written, length;
    HANDLE file;

    length = GetEnvironmentVariableA( "W4AM_ACL_OUT", directory, sizeof(directory) );
    if (!length || length >= sizeof(directory) || !acl) return;
    snprintf( path, sizeof(path), "%s\\%s.dacl.bin", directory, phase );
    file = CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
    ok( file != INVALID_HANDLE_VALUE, "Cannot capture %s, error %lu.\n", phase, GetLastError() );
    if (file == INVALID_HANDLE_VALUE) return;
    ok( WriteFile( file, acl, acl->AclSize, &written, NULL ) && written == acl->AclSize,
        "Cannot write %s.\n", phase );
    CloseHandle( file );
}

static void test_shared_package_acl( IPackageManager *manager )
{
    static const char *names[] = {"WineTest.Aaa", "WineTest.Bbb", "WineTest.Ccc"};
    static const WCHAR *files[] = {L"application.exe", L"AppxManifest.xml", L"logo44.png", L"logo150.png"};
    WCHAR directory[MAX_PATH], path[MAX_PATH], resource[64], uri_path[MAX_PATH + 32];
    WCHAR full[3][PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    IUriRuntimeClassFactory *factory = NULL;
    IUriRuntimeClass *uri = NULL;
    deployment_async *operation = NULL;
    HSTRING str = NULL;
    PACL before = NULL, removed = NULL, after = NULL;
    BOOL live[3] = {FALSE};
    char attributes[512], phase[64];
    HRESULT hr;
    unsigned int i, j, index;
    DWORD skipped;

    if (strcmp( winetest_platform, "wine" )) return;
    GetTempPathW( ARRAY_SIZE(path), path );
    GetTempFileNameW( path, L"acl", 0, directory );
    DeleteFileW( directory );
    if (!CreateDirectoryW( directory, NULL )) return;
    for (i = 0; i < ARRAY_SIZE(files); ++i)
    {
        swprintf( path, ARRAY_SIZE(path), L"%s\\%s", directory, files[i] );
        if (!i) wcscpy( resource, files[i] );
        else if (i == 1) wcscpy( resource, L"metadata.xml" );
        else swprintf( resource, ARRAY_SIZE(resource), L"metadata_%s", files[i] );
        if (!load_resource( resource, i ? (const WCHAR *)RT_RCDATA : L"TESTDLL", path )) goto done;
    }
    WindowsCreateString( L"Windows.Foundation.Uri", 22, &str );
    hr = RoGetActivationFactory( str, &IID_IUriRuntimeClassFactory, (void **)&factory );
    WindowsDeleteString( str ); str = NULL;
    ok( hr == S_OK, "Uri factory returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    swprintf( uri_path, ARRAY_SIZE(uri_path), L"file:///%s\\AppxManifest.xml", directory );
    WindowsCreateString( uri_path, wcslen(uri_path), &str );
    hr = IUriRuntimeClassFactory_CreateUri( factory, str, &uri );
    WindowsDeleteString( str ); str = NULL;
    if (FAILED(hr)) goto done;
    before = copy_named_dacl( directory );
    save_shared_acl( "shared-before", before );
    HeapFree( GetProcessHeap(), 0, before ); before = NULL;
    for (i = 0; i < ARRAY_SIZE(names); ++i)
    {
        swprintf( full[i], ARRAY_SIZE(full[i]), L"%S_1.2.3.4_neutral__1dd93kt3jvn14", names[i] );
        snprintf( attributes, sizeof(attributes), "<Identity Name=\"%s\" Publisher=\"CN=Wine, O=The Wine Project, C=US\" Version=\"1.2.3.4\" ProcessorArchitecture=\"neutral\" />", names[i] );
        ok( write_identity_manifest( directory, attributes, FALSE ), "Cannot write manifest.\n" );
        hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
        if (SUCCEEDED(hr) && operation) hr = await_deployment( operation );
        ok( hr == S_OK, "Shared register %u returned %#lx.\n", i, hr );
        trace( "shared register %u returned %#lx\n", i, hr );
        if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
        operation = NULL;
        if (FAILED(hr)) goto done;
        live[i] = TRUE;
        after = copy_named_dacl( directory );
        snprintf( phase, sizeof(phase), "shared-after-register-%u", i );
        save_shared_acl( phase, after );
        HeapFree( GetProcessHeap(), 0, after ); after = NULL;
        if (i == 1)
        {
            /* Reproduce R235 through the public API before adding family C. */
            before = copy_named_dacl( directory );
            WindowsCreateString( full[0], wcslen(full[0]), &str );
            hr = IPackageManager_RemovePackageAsync( manager, str, &operation );
            WindowsDeleteString( str ); str = NULL;
            if (SUCCEEDED(hr) && operation) hr = await_deployment( operation );
            ok( hr == S_OK, "Two-family remove A returned %#lx.\n", hr );
            trace( "two-family remove A returned %#lx\n", hr );
            if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
            operation = NULL;
            if (SUCCEEDED(hr)) live[0] = FALSE;
            removed = copy_named_dacl( directory );
            save_shared_acl( "two-family-after-remove-A", removed );
            snprintf( attributes, sizeof(attributes), "<Identity Name=\"%s\" Publisher=\"CN=Wine, O=The Wine Project, C=US\" Version=\"1.2.3.4\" ProcessorArchitecture=\"neutral\" />", names[0] );
            write_identity_manifest( directory, attributes, FALSE );
            hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
            if (SUCCEEDED(hr) && operation) hr = await_deployment( operation );
            ok( hr == S_OK, "Two-family re-register A returned %#lx.\n", hr );
            trace( "two-family re-register A returned %#lx\n", hr );
            if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
            operation = NULL;
            if (SUCCEEDED(hr)) live[0] = TRUE;
            after = copy_named_dacl( directory );
            save_shared_acl( "two-family-after-reregister-A", after );
            if (before && after)
                ok( before->AclSize == after->AclSize && !memcmp( before, after, before->AclSize ),
                    "Two-family re-registration changed the ordered DACL.\n" );
            HeapFree( GetProcessHeap(), 0, before ); before = NULL;
            HeapFree( GetProcessHeap(), 0, removed ); removed = NULL;
            HeapFree( GetProcessHeap(), 0, after ); after = NULL;
        }
    }
    /* The first family is now the tail, the second the middle, the third the head. */
    for (i = 0; i < ARRAY_SIZE(names); ++i)
    {
        index = 2 - i;
        before = copy_named_dacl( directory );
        WindowsCreateString( full[index], wcslen(full[index]), &str );
        hr = IPackageManager_RemovePackageAsync( manager, str, &operation );
        WindowsDeleteString( str ); str = NULL;
        if (SUCCEEDED(hr) && operation) hr = await_deployment( operation );
        ok( hr == S_OK, "Shared remove %u returned %#lx.\n", index, hr );
        trace( "shared remove %u returned %#lx\n", index, hr );
        if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
        operation = NULL;
        if (SUCCEEDED(hr)) live[index] = FALSE;
        removed = copy_named_dacl( directory );
        snprintf( phase, sizeof(phase), "shared-after-remove-%u", index );
        save_shared_acl( phase, removed );
        if (SUCCEEDED(hr) && before && removed)
        {
            ok( before->AceCount == removed->AceCount + 1, "Removal changed ACE count unexpectedly.\n" );
            for (j = skipped = 0; j < removed->AceCount; ++j)
            {
                if (!equal_test_ace( before, j + skipped, removed, j ) && !skipped) skipped++;
                ok( equal_test_ace( before, j + skipped, removed, j ), "Removal reordered another ACE.\n" );
            }
        }
        snprintf( attributes, sizeof(attributes), "<Identity Name=\"%s\" Publisher=\"CN=Wine, O=The Wine Project, C=US\" Version=\"1.2.3.4\" ProcessorArchitecture=\"neutral\" />", names[index] );
        write_identity_manifest( directory, attributes, FALSE );
        hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
        if (SUCCEEDED(hr) && operation) hr = await_deployment( operation );
        ok( hr == S_OK, "Shared re-register %u returned %#lx.\n", index, hr );
        trace( "shared re-register %u returned %#lx\n", index, hr );
        if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
        operation = NULL;
        if (SUCCEEDED(hr)) live[index] = TRUE;
        after = copy_named_dacl( directory );
        snprintf( phase, sizeof(phase), "shared-after-reregister-%u", index );
        save_shared_acl( phase, after );
        if (before && after)
            ok( before->AclSize == after->AclSize && !memcmp( before, after, before->AclSize ),
                "Re-registration failed to restore the exact ordered DACL.\n" );
        HeapFree( GetProcessHeap(), 0, before ); before = NULL;
        HeapFree( GetProcessHeap(), 0, removed ); removed = NULL;
        HeapFree( GetProcessHeap(), 0, after ); after = NULL;
    }
done:
    for (i = 0; i < ARRAY_SIZE(live); ++i) if (live[i])
    {
        WindowsCreateString( full[i], wcslen(full[i]), &str );
        hr = IPackageManager_RemovePackageAsync( manager, str, &operation );
        WindowsDeleteString( str ); str = NULL;
        if (SUCCEEDED(hr) && operation) hr = await_deployment( operation );
        trace( "shared cleanup %u returned %#lx\n", i, hr );
        if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
        operation = NULL;
    }
    if (uri) IUriRuntimeClass_Release( uri );
    if (factory) IUriRuntimeClassFactory_Release( factory );
    HeapFree( GetProcessHeap(), 0, before );
    HeapFree( GetProcessHeap(), 0, removed );
    HeapFree( GetProcessHeap(), 0, after );
    remove_test_directory( directory );
}


static void check_one_removed_sibling_ace( PACL before, PACL after )
{
    DWORD i, skipped = 0;

    if (!before || !after) return;
    ok( before->AceCount == after->AceCount + 1, "Expected exactly one removed ACE.\n" );
    if (before->AceCount != after->AceCount + 1) return;
    for (i = 0; i < after->AceCount; ++i)
    {
        if (!skipped && !equal_test_ace( before, i, after, i )) ++skipped;
        ok( equal_test_ace( before, i + skipped, after, i ), "Unrelated ACE %lu changed.\n", i );
    }
}

static HRESULT remove_sibling_test_package( IPackageManager *manager, const WCHAR *name )
{
    deployment_async *operation = NULL;
    HSTRING str;
    HRESULT hr, extended = E_FAIL;

    WindowsCreateString( name, wcslen(name), &str );
    hr = IPackageManager_RemovePackageAsync( manager, str, &operation );
    WindowsDeleteString( str );
    if (SUCCEEDED(hr) && operation) hr = await_deployment_result( operation, &extended );
    trace( "sibling remove %s: hr %#lx, extended %#lx.\n", wine_dbgstr_w(name), hr, extended );
    if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
    return hr;
}

static void save_sibling_value( const char *phase, HKEY key, const WCHAR *name )
{
    char directory[MAX_PATH], path[MAX_PATH];
    DWORD size = 0, type, written;
    BYTE *data;
    HANDLE file;
    LONG status;

    status = RegQueryValueExW( key, name, NULL, &type, NULL, &size );
    trace( "sibling catalog %s %s: status %ld, type %lu, size %lu.\n",
           phase, wine_dbgstr_w(name), status, status ? 0 : type, size );
    if (status || !GetEnvironmentVariableA( "W4AM_ACL_OUT", directory, sizeof(directory) )) return;
    if (!(data = malloc( size ))) return;
    if (!RegQueryValueExW( key, name, NULL, NULL, data, &size ))
    {
        snprintf( path, sizeof(path), "%s\\%s.catalog.bin", directory, phase );
        file = CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
        ok( file != INVALID_HANDLE_VALUE, "Cannot capture catalog %s.\n", phase );
        if (file != INVALID_HANDLE_VALUE)
        {
            ok( WriteFile( file, data, size, &written, NULL ) && written == size, "Cannot save catalog.\n" );
            CloseHandle( file );
        }
    }
    free( data );
}

/* Capture the enumeration order and each original value, rather than infer
 * order from insertion or the spelling of the fixture's names. */
static void save_sibling_catalog_order( const char *phase, HKEY key, const WCHAR *sibling,
                                        const WCHAR *invalid )
{
    char directory[MAX_PATH], path[MAX_PATH];
    DWORD count, max_name, max_data, i, name_size, data_size, type, header[4], written;
    DWORD sibling_index = MAXDWORD, invalid_index = MAXDWORD;
    HANDLE file = INVALID_HANDLE_VALUE;
    WCHAR *name;
    BYTE *data;
    LONG status;

    status = RegQueryInfoKeyW( key, NULL, NULL, NULL, NULL, NULL, NULL,
                               &count, &max_name, &max_data, NULL, NULL );
    ok( !status, "Catalog enumeration sizing returned %ld.\n", status );
    if (status) return;
    name = malloc( (max_name + 1) * sizeof(WCHAR) );
    data = malloc( max_data ? max_data : 1 );
    ok( name && data, "Cannot allocate catalog enumeration capture.\n" );
    if (!name || !data) goto done;
    if (GetEnvironmentVariableA( "W4AM_ACL_OUT", directory, sizeof(directory) ))
    {
        snprintf( path, sizeof(path), "%s\\%s.order.bin", directory, phase );
        file = CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
        ok( file != INVALID_HANDLE_VALUE, "Cannot capture catalog enumeration.\n" );
        if (file != INVALID_HANDLE_VALUE)
        {
            ok( WriteFile( file, "W4ACAT02", 8, &written, NULL ) && written == 8, "Cannot write capture tag.\n" );
            ok( WriteFile( file, &count, sizeof(count), &written, NULL ) && written == sizeof(count),
                "Cannot write capture count.\n" );
        }
    }
    for (i = 0; i < count; ++i)
    {
        name_size = max_name + 1; data_size = max_data;
        status = RegEnumValueW( key, i, name, &name_size, NULL, &type, data, &data_size );
        ok( !status, "Catalog enumeration index %lu returned %ld.\n", i, status );
        if (status) break;
        trace( "sibling order %s: index %lu name %s type %lu size %lu.\n",
               phase, i, wine_dbgstr_w(name), type, data_size );
        if (!wcsicmp( name, sibling )) sibling_index = i;
        if (!wcsicmp( name, invalid )) invalid_index = i;
        if (file != INVALID_HANDLE_VALUE)
        {
            header[0] = i; header[1] = name_size; header[2] = type; header[3] = data_size;
            ok( WriteFile( file, header, sizeof(header), &written, NULL ) && written == sizeof(header),
                "Cannot write enumeration header.\n" );
            ok( WriteFile( file, name, name_size * sizeof(WCHAR), &written, NULL ) && written == name_size * sizeof(WCHAR),
                "Cannot write enumeration name.\n" );
            ok( WriteFile( file, data, data_size, &written, NULL ) && written == data_size,
                "Cannot write original catalog value.\n" );
        }
    }
    ok( sibling_index != MAXDWORD && invalid_index != MAXDWORD && sibling_index < invalid_index,
        "Sibling index %lu must precede invalid index %lu.\n", sibling_index, invalid_index );
done:
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    free( name ); free( data );
}

static BOOL create_sibling_test_directory( WCHAR *directory )
{
    static const WCHAR *files[] = {L"application.exe", L"AppxManifest.xml", L"logo44.png", L"logo150.png"};
    WCHAR path[MAX_PATH], resource[64];
    unsigned int i;

    GetTempPathW( ARRAY_SIZE(path), path );
    GetTempFileNameW( path, L"sib", 0, directory );
    DeleteFileW( directory );
    if (!CreateDirectoryW( directory, NULL )) return FALSE;
    for (i = 0; i < ARRAY_SIZE(files); ++i)
    {
        swprintf( path, ARRAY_SIZE(path), L"%s\\%s", directory, files[i] );
        if (!i) wcscpy( resource, files[i] );
        else if (i == 1) wcscpy( resource, L"metadata.xml" );
        else swprintf( resource, ARRAY_SIZE(resource), L"metadata_%s", files[i] );
        if (!load_resource( resource, i ? (const WCHAR *)RT_RCDATA : L"TESTDLL", path )) return FALSE;
    }
    return TRUE;
}

/* Wine's v1 catalog and live-directory policy. Native Windows does not use
 * this registry representation. Raw snapshots supplement the public operations. */
static void test_sibling_package_acl( IPackageManager *manager )
{
    static const char *cases[] = {"same", "dot-alias", "distinct-dir", "distinct-family", "missing-ace",
                                "corrupt-sibling", "mismatched-sibling", "unresolved-sibling", "mismatched-target",
                                "later-corrupt", "read-control-only"};
    static const WCHAR full_a[] = L"WineTest.Survivor_1.2.3.4_neutral__1dd93kt3jvn14";
    WCHAR full_b[PACKAGE_FULL_NAME_MAX_LENGTH + 1], dir[2][MAX_PATH], uri_path[MAX_PATH + 32], child[MAX_PATH];
    struct wine_package_data *original = NULL, *changed = NULL;
    IUriRuntimeClassFactory *factory = NULL;
    IUriRuntimeClass *uri = NULL;
    deployment_async *operation = NULL;
    HSTRING str = NULL;
    PACL before = NULL, after = NULL, saved_acl = NULL, limited = NULL, child_before = NULL, child_after = NULL;
    HANDLE retained = INVALID_HANDLE_VALUE, query, write;
    BYTE owner_rights[SECURITY_MAX_SID_SIZE], everyone[SECURITY_MAX_SID_SIZE];
    DWORD sid_size, size, got_size, type, attributes;
    HKEY key = NULL;
    char identity[512], phase[96];
    BOOL live_a, live_b, failure;
    unsigned int i, j;
    LONG status;
    HRESULT hr;

    if (strcmp( winetest_platform, "wine" )) return;
    WindowsCreateString( L"Windows.Foundation.Uri", 22, &str );
    hr = RoGetActivationFactory( str, &IID_IUriRuntimeClassFactory, (void **)&factory );
    WindowsDeleteString( str ); str = NULL;
    ok( hr == S_OK, "Uri factory returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        live_a = live_b = FALSE;
        dir[0][0] = dir[1][0] = 0;
        winetest_push_context( "%s", cases[i] );
        if (!create_sibling_test_directory( dir[0] ) || !create_sibling_test_directory( dir[1] )) goto cleanup;
        for (j = 0; j < 2; ++j)
        {
            const char *name = i == 3 && j ? "WineTest.OtherFamily" : "WineTest.Survivor";
            const WCHAR *directory = i == 2 && j ? dir[1] : dir[0];
            snprintf( identity, sizeof(identity), "<Identity Name=\"%s\" Publisher=\"CN=Wine, O=The Wine Project, C=US\" Version=\"1.2.3.4\" ProcessorArchitecture=\"neutral\" ResourceId=\"%s\" />", name, j ? "SiblingB" : "" );
            ok( write_identity_manifest( directory, identity, FALSE ), "Cannot write manifest.\n" );
            swprintf( uri_path, ARRAY_SIZE(uri_path), L"file:///%s\\AppxManifest.xml", directory );
            WindowsCreateString( uri_path, wcslen(uri_path), &str );
            hr = IUriRuntimeClassFactory_CreateUri( factory, str, &uri );
            WindowsDeleteString( str ); str = NULL;
            if (FAILED(hr)) goto cleanup;
            hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );
            if (SUCCEEDED(hr) && operation) hr = await_deployment( operation );
            if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
            operation = NULL;
            IUriRuntimeClass_Release( uri ); uri = NULL;
            ok( hr == S_OK, "Registration %u returned %#lx.\n", j, hr );
            if (FAILED(hr)) goto cleanup;
            if (!j) live_a = TRUE;
            else live_b = TRUE;
        }
        swprintf( full_b, ARRAY_SIZE(full_b), L"%s_1.2.3.4_neutral_SiblingB_1dd93kt3jvn14",
                  i == 3 ? L"WineTest.OtherFamily" : L"WineTest.Survivor" );
        status = RegOpenKeyExW( HKEY_CURRENT_USER, WINE_PACKAGE_REGISTRY_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key );
        ok( !status, "Catalog open returned %ld.\n", status );
        if (status) goto cleanup;
        size = 0;
        status = RegQueryValueExW( key, i == 8 ? full_a : full_b, NULL, &type, NULL, &size );
        if (status || !(original = malloc( size )) || !(changed = malloc( size + 8 ))) goto cleanup;
        status = RegQueryValueExW( key, i == 8 ? full_a : full_b, NULL, &type, (BYTE *)original, &size );
        ok( !status, "Catalog read returned %ld.\n", status );
        if (status) goto cleanup;
        memcpy( changed, original, size );
        if (i == 1)
        {
            WCHAR *path = (WCHAR *)((BYTE *)changed + changed->path);
            /* The path is followed by application strings; append into a new
             * tail so all unrelated snapshot offsets remain unchanged. */
            got_size = size + (wcslen(path) + 3) * sizeof(WCHAR);
            free( changed ); changed = malloc( got_size );
            if (!changed) goto cleanup;
            memcpy( changed, original, size ); changed->path = size; changed->size = got_size;
            swprintf( (WCHAR *)((BYTE *)changed + size), (got_size-size)/sizeof(WCHAR), L"%s\\.", wine_package_string(original, original->path) );
            status = RegSetValueExW( key, full_b, 0, REG_BINARY, (BYTE *)changed, got_size );
            ok( !status, "Alias catalog write returned %ld.\n", status );
        }
        else if (i == 5 || i == 9) changed->format = ~0u;
        else if (i == 6 || i == 8) ++changed->version;
        else if (i == 7) wcscpy( (WCHAR *)((BYTE *)changed + changed->path), L"Z:\\missing-sibling" );
        if (i >= 5 && i <= 9)
        {
            status = RegSetValueExW( key, i == 8 ? full_a : i == 9 ? L"WineTest.ZzzCorrupt" : full_b,
                                     0, REG_BINARY, (BYTE *)changed, size );
            ok( !status, "Corrupt catalog write returned %ld.\n", status );
        }
        if (i == 4)
        {
            before = copy_named_dacl( dir[0] );
            ok( before && DeleteAce( before, 8 ), "Cannot remove registration ACE.\n" );
            status = SetNamedSecurityInfoW( dir[0], SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, before, NULL );
            ok( !status, "Cannot prepare missing ACE: %ld.\n", status );
            HeapFree( GetProcessHeap(), 0, before ); before = NULL;
        }
        if (i == 10)
        {
            retained = CreateFileW( dir[0], READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
            saved_acl = copy_named_dacl( dir[0] );
            limited = malloc( saved_acl->AclSize + 128 );
            sid_size = sizeof(owner_rights); CreateWellKnownSid( WinCreatorOwnerRightsSid, NULL, owner_rights, &sid_size );
            sid_size = sizeof(everyone); CreateWellKnownSid( WinWorldSid, NULL, everyone, &sid_size );
            InitializeAcl( limited, saved_acl->AclSize + 128, ACL_REVISION );
            AddAccessDeniedAce( limited, ACL_REVISION, WRITE_DAC, owner_rights );
            AddAccessDeniedAce( limited, ACL_REVISION, WRITE_DAC, everyone );
            AddAce( limited, ACL_REVISION, MAXDWORD, (BYTE *)saved_acl + sizeof(ACL), saved_acl->AclSize - sizeof(ACL) );
            status = SetSecurityInfo( retained, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, limited, NULL );
            ok( !status, "Cannot restrict WRITE_DAC: %ld.\n", status );
            query = CreateFileW( dir[0], READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                 OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
            write = CreateFileW( dir[0], READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
            attributes = GetLastError();
            trace( "sibling rights READ_CONTROL=%p WRITE_DAC=%p error=%lu.\n", query, write, attributes );
            ok( query != INVALID_HANDLE_VALUE && write == INVALID_HANDLE_VALUE && attributes == ERROR_ACCESS_DENIED,
                "Rights discriminator invalid.\n" );
            if (query != INVALID_HANDLE_VALUE) CloseHandle( query );
            if (write != INVALID_HANDLE_VALUE) CloseHandle( write );
        }
        before = copy_named_dacl( dir[0] );
        swprintf( child, ARRAY_SIZE(child), L"%s\\application.exe", dir[0] );
        child_before = copy_named_dacl( child );
        snprintf( phase, sizeof(phase), "sibling-%s-child-before", cases[i] ); save_shared_acl( phase, child_before );
        snprintf( phase, sizeof(phase), "sibling-%s-before", cases[i] ); save_shared_acl( phase, before );
        snprintf( phase, sizeof(phase), "sibling-%s-A-before", cases[i] ); save_sibling_value( phase, key, full_a );
        snprintf( phase, sizeof(phase), "sibling-%s-B-before", cases[i] ); save_sibling_value( phase, key, full_b );
        if (i == 9) save_sibling_catalog_order( "sibling-later-corrupt-before", key, full_b, L"WineTest.ZzzCorrupt" );
        hr = remove_sibling_test_package( manager, full_a );
        failure = i >= 5 && i <= 9;
        ok( failure ? FAILED(hr) : hr == S_OK, "Removal returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) live_a = FALSE;
        after = copy_named_dacl( dir[0] );
        child_after = copy_named_dacl( child );
        snprintf( phase, sizeof(phase), "sibling-%s-child-after", cases[i] ); save_shared_acl( phase, child_after );
        if (child_before && child_after)
        {
            if (i == 2 || i == 3) check_one_removed_sibling_ace( child_before, child_after );
            else ok( child_before->AclSize == child_after->AclSize && !memcmp(child_before, child_after, child_before->AclSize),
                     "Child DACL changed.\n" );
        }
        snprintf( phase, sizeof(phase), "sibling-%s-after", cases[i] ); save_shared_acl( phase, after );
        snprintf( phase, sizeof(phase), "sibling-%s-A-after", cases[i] ); save_sibling_value( phase, key, full_a );
        snprintf( phase, sizeof(phase), "sibling-%s-B-after", cases[i] ); save_sibling_value( phase, key, full_b );
        if (i == 9) save_sibling_catalog_order( "sibling-later-corrupt-after", key, full_b, L"WineTest.ZzzCorrupt" );
        if (before && after)
        {
            if (i == 2 || i == 3) check_one_removed_sibling_ace( before, after );
            else ok( before->AclSize == after->AclSize && !memcmp(before, after, before->AclSize), "DACL changed.\n" );
        }
        got_size = 0;
        status = RegQueryValueExW( key, full_a, NULL, NULL, NULL, &got_size );
        ok( failure ? !status : status == ERROR_FILE_NOT_FOUND, "Target catalog status %ld.\n", status );
        got_size = 0;
        status = RegQueryValueExW( key, full_b, NULL, NULL, NULL, &got_size );
        ok( !status, "Survivor catalog status %ld.\n", status );
        if (i == 10)
        {
            hr = remove_sibling_test_package( manager, full_b );
            ok( hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED), "Last removal without WRITE_DAC returned %#lx.\n", hr );
            got_size = 0;
            status = RegQueryValueExW( key, full_b, NULL, NULL, NULL, &got_size );
            ok( !status, "Denied last removal deleted catalog: %ld.\n", status );
        }
cleanup:
        if (retained != INVALID_HANDLE_VALUE)
        {
            status = SetSecurityInfo( retained, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, saved_acl, NULL );
            ok( !status, "Rights restore returned %ld.\n", status );
            CloseHandle( retained ); retained = INVALID_HANDLE_VALUE;
        }
        if (key)
        {
            if (original) RegSetValueExW( key, i == 8 ? full_a : full_b, 0, REG_BINARY, (BYTE *)original, size );
            if (i == 9) RegDeleteValueW( key, L"WineTest.ZzzCorrupt" );
            RegCloseKey( key ); key = NULL;
        }
        if (live_a) ok( remove_sibling_test_package( manager, full_a ) == S_OK, "A cleanup failed.\n" );
        if (live_b)
        {
            PACL last_before = copy_named_dacl( i == 2 ? dir[1] : dir[0] ), last_after;
            swprintf( child, ARRAY_SIZE(child), L"%s\\application.exe", i == 2 ? dir[1] : dir[0] );
            HeapFree( GetProcessHeap(), 0, child_before ); child_before = copy_named_dacl( child );
            hr = remove_sibling_test_package( manager, full_b );
            ok( hr == S_OK, "B cleanup returned %#lx.\n", hr );
            HeapFree( GetProcessHeap(), 0, child_after ); child_after = copy_named_dacl( child );
            snprintf( phase, sizeof(phase), "sibling-%s-child-last", cases[i] ); save_shared_acl( phase, child_after );
            if (SUCCEEDED(hr) && i != 4) check_one_removed_sibling_ace( child_before, child_after );
            last_after = copy_named_dacl( i == 2 ? dir[1] : dir[0] );
            snprintf( phase, sizeof(phase), "sibling-%s-last", cases[i] ); save_shared_acl( phase, last_after );
            if (SUCCEEDED(hr) && i != 4 && last_before && last_after) check_one_removed_sibling_ace( last_before, last_after );
            HeapFree( GetProcessHeap(), 0, last_before ); HeapFree( GetProcessHeap(), 0, last_after );
        }
        if (uri) IUriRuntimeClass_Release( uri ); uri = NULL;
        free( original ); original = NULL; free( changed ); changed = NULL;
        free( limited ); limited = NULL;
        HeapFree( GetProcessHeap(), 0, saved_acl ); saved_acl = NULL;
        HeapFree( GetProcessHeap(), 0, before ); before = NULL;
        HeapFree( GetProcessHeap(), 0, after ); after = NULL;
        HeapFree( GetProcessHeap(), 0, child_before ); child_before = NULL;
        HeapFree( GetProcessHeap(), 0, child_after ); child_after = NULL;
        if (dir[0][0]) remove_test_directory( dir[0] );
        if (dir[1][0]) remove_test_directory( dir[1] );
        winetest_pop_context();
    }
    IUriRuntimeClassFactory_Release( factory );
}

/* Generic leaf frameworks. These checks describe Wine policy, not Windows
 * HRESULT parity or dependency resolution/process graph support. */
static BOOL write_leaf_manifest_ns( const WCHAR *directory, const char *attributes,
                                    const char *property, const char *nodes )
{
    static const char format[] =
        "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" %s>"
        "<Identity Name=\"WineTest.Framework\" Publisher=\"CN=Wine, O=The Wine Project, C=US\" "
        "Version=\"1.2.3.4\" ProcessorArchitecture=\"neutral\"/>"
        "<Properties>%s</Properties>%s</Package>";
    WCHAR path[MAX_PATH];
    char xml[2048];
    DWORD written;
    HANDLE file;
    int len;
    BOOL ret;

    len = snprintf( xml, sizeof(xml), format, attributes, property, nodes );
    if (len < 0 || len >= sizeof(xml)) return FALSE;
    swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", directory );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ret = WriteFile( file, xml, len, &written, NULL ) && written == len;
    CloseHandle( file );
    return ret;
}

static BOOL write_leaf_manifest( const WCHAR *directory, const char *property, const char *nodes )
{
    return write_leaf_manifest_ns( directory, "", property, nodes );
}

static HRESULT register_leaf_manifest( IPackageManager *manager, IUriRuntimeClass *uri, HRESULT *extended )
{
    deployment_async *operation = NULL;
    HRESULT hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, &operation );

    ok( hr == S_OK && operation, "Register returned %#lx, %p.\n", hr, operation );
    if (SUCCEEDED(hr) && operation) hr = await_deployment_result( operation, extended );
    if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
    return hr;
}

/* Consumes the view reference; the iterator must keep the empty collection alive. */
static void check_empty_dependency_view( IVectorView_Package *view )
{
    IIterable_Package *iterable = NULL;
    IIterator_Package *iterator = NULL;
    IUnknown *unknown = NULL, *other = NULL;
    IPackage *item = (void *)0xdeadbeef;
    UINT32 size = 0xdeadbeef, index = 0xdeadbeef;
    boolean found = TRUE;
    HRESULT hr;

    hr = IVectorView_Package_get_Size( view, &size );
    ok( hr == S_OK && !size, "Size returned %#lx, %u.\n", hr, size );
    hr = IVectorView_Package_GetAt( view, 0, &item );
    ok( hr == E_BOUNDS && !item, "GetAt returned %#lx, %p.\n", hr, item );
    hr = IVectorView_Package_IndexOf( view, NULL, &index, &found );
    ok( hr == S_OK && !found && !index, "IndexOf returned %#lx, %u, %u.\n", hr, index, found );
    item = (void *)0xdeadbeef;
    size = 0xdeadbeef;
    hr = IVectorView_Package_GetMany( view, 0, 1, &item, &size );
    ok( hr == E_BOUNDS && size == 0xdeadbeef && item == (void *)0xdeadbeef,
        "GetMany returned %#lx, %u, %p.\n", hr, size, item );
    hr = IVectorView_Package_GetMany( view, 1, 0, NULL, &size );
    ok( hr == E_BOUNDS && size == 0xdeadbeef, "GetMany beyond end returned %#lx, %u.\n", hr, size );
    hr = IVectorView_Package_QueryInterface( view, &IID_IIterable_Package, (void **)&iterable );
    ok( hr == S_OK && iterable, "Iterable query returned %#lx.\n", hr );
    IVectorView_Package_QueryInterface( view, &IID_IUnknown, (void **)&unknown );
    if (iterable)
    {
        IIterable_Package_QueryInterface( iterable, &IID_IUnknown, (void **)&other );
        ok( unknown && unknown == other, "View and iterable have different identities.\n" );
        hr = IIterable_Package_First( iterable, &iterator );
        ok( hr == S_OK && iterator, "First returned %#lx.\n", hr );
        IIterable_Package_Release( iterable );
    }
    if (other) IUnknown_Release( other );
    if (unknown) IUnknown_Release( unknown );
    IVectorView_Package_Release( view );
    if (iterator)
    {
        hr = IIterator_Package_get_HasCurrent( iterator, &found );
        ok( hr == S_OK && !found, "HasCurrent returned %#lx, %u.\n", hr, found );
        hr = IIterator_Package_get_Current( iterator, &item );
        ok( hr == E_BOUNDS && !item, "Current returned %#lx, %p.\n", hr, item );
        hr = IIterator_Package_MoveNext( iterator, &found );
        ok( hr == S_OK && !found, "MoveNext returned %#lx, %u.\n", hr, found );
        IIterator_Package_Release( iterator );
    }
}

/* Use unchanged producer snapshots for the controls. Only the serialized
 * version changes under the original value name in the negative phase. The
 * v1 application exists in the record but its executable is absent; v2 has
 * no applications. Neither control can create an activation child. */
static void check_catalog_identity( IPackageManager *manager, HKEY key, HSTRING full )
{
    const WCHAR *name = WindowsGetStringRawBuffer( full, NULL );
    struct wine_package_data *data = NULL, *changed = NULL;
    IApplicationActivationManager *activation = NULL;
    IIterable_Package *packages = NULL;
    IPackage *package = NULL, *retained = NULL;
    IPackageId *id = NULL;
    PackageVersion version;
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 1];
    WCHAR path[MAX_PATH], executable[MAX_PATH], backup[MAX_PATH + 12], *names[4];
    BYTE output[1024];
    BOOL moved = FALSE;
    DWORD size = 0, pid;
    UINT32 length, count;
    unsigned int phase, i;
    HRESULT hr;
    LONG ret;

    ret = RegQueryValueExW( key, name, NULL, NULL, NULL, &size );
    ok( !ret, "Identity snapshot size returned %ld.\n", ret );
    if (ret || !(data = malloc(size)) || !(changed = malloc(size))) goto done;
    ret = RegQueryValueExW( key, name, NULL, NULL, (BYTE *)data, &size );
    ok( !ret, "Identity snapshot returned %ld.\n", ret );
    if (ret) goto done;
    swprintf( family, ARRAY_SIZE(family), L"%s_%s", wine_package_string(data,data->name),
              wine_package_string(data,data->publisher_id) );
    swprintf( aumid, ARRAY_SIZE(aumid), L"%s!%s", family,
              data->application_count ? wine_package_string(data,data->applications[0].id) : L"Probe" );
    if (data->application_count)
    {
        swprintf( executable, ARRAY_SIZE(executable), L"%s\\%s", wine_package_string(data,data->path),
                  wine_package_string(data,data->applications[0].executable) );
        swprintf( backup, ARRAY_SIZE(backup), L"%s.identity", executable );
        moved = MoveFileW( executable, backup );
        ok( moved, "Cannot move owned activation executable, error %lu.\n", GetLastError() );
        if (!moved) goto done;
        wcscpy( path, executable );
        SetLastError(0xdeadbeef);
        ok( GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND,
            "Activation executable must be absent.\n" );
    }
    hr = CoCreateInstance( &CLSID_ApplicationActivationManager, NULL, CLSCTX_INPROC_SERVER,
                           &IID_IApplicationActivationManager, (void **)&activation );
    ok( hr == S_OK && activation, "Activation manager returned %#lx.\n", hr );
    hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName( manager, NULL, full, &retained );
    ok( hr == S_OK && retained, "Retained snapshot returned %#lx.\n", hr );
    for (phase = 0; phase < 3; ++phase)
    {
        winetest_push_context( "identity v%u phase %u", data->format, phase );
        memcpy( changed, data, size );
        if (phase == 1) ++changed->version;
        ret = RegSetValueExW( key, name, 0, REG_BINARY, (BYTE *)changed, size );
        ok( !ret, "Identity write returned %ld.\n", ret );
        save_sibling_value( phase == 1 ? (data->format == 1 ? "identity-v1-mismatch" : "identity-v2-mismatch") :
                            phase == 0 ? (data->format == 1 ? "identity-v1-original" : "identity-v2-original") :
                                         (data->format == 1 ? "identity-v1-restored" : "identity-v2-restored"), key, name );
        length = ARRAY_SIZE(path);
        memset( path, 0xcc, sizeof(path) );
        ret = GetPackagePathByFullName( name, &length, path );
        ok( ret == (phase == 1 ? ERROR_INVALID_DATA : ERROR_SUCCESS), "Path returned %ld.\n", ret );
        if (phase == 1) ok( length == ARRAY_SIZE(path) && path[0] == 0xcccc, "Path wrote failure outputs.\n" );
        else ok( !wcscmp(path,wine_package_string(data,data->path)), "Path changed.\n" );
        memset( output, 0xcc, sizeof(output) );
        length = sizeof(output);
        ret = PackageIdFromFullName( name, PACKAGE_INFORMATION_FULL, &length, output );
        ok( ret == (phase == 1 ? ERROR_INVALID_DATA : ERROR_SUCCESS), "FULL returned %ld.\n", ret );
        if (phase == 1)
        {
            for (i = 0; i < sizeof(output); ++i) if (output[i] != 0xcc) break;
            ok( length == sizeof(output) && i == sizeof(output), "FULL wrote failure outputs.\n" );
        }
        else ok( ((PACKAGE_ID *)output)->version.Version == data->version, "FULL returned wrong version.\n" );
        hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName( manager, NULL, full, &package );
        ok( hr == (phase == 1 ? HRESULT_FROM_WIN32(ERROR_INVALID_DATA) : S_OK) &&
            (phase == 1 ? !package : !!package), "Metadata returned %#lx, %p.\n", hr, package );
        if (package) { IPackage_Release(package); package = NULL; }
        count = ARRAY_SIZE(names); length = ARRAY_SIZE(path);
        ret = GetPackagesByPackageFamily( family, &count, names, &length, path );
        ok( ret == (phase == 1 ? ERROR_INVALID_DATA : ERROR_SUCCESS), "Family returned %ld.\n", ret );
        if (phase != 1) ok( count == 1 && !wcscmp(names[0],name), "Wrong family result.\n" );
        hr = IPackageManager_FindPackagesByUserSecurityId( manager, NULL, &packages );
        ok( hr == (phase == 1 ? HRESULT_FROM_WIN32(ERROR_INVALID_DATA) : S_OK) &&
            (phase == 1 ? !packages : !!packages), "Enumeration returned %#lx, %p.\n", hr, packages );
        if (packages) { IIterable_Package_Release(packages); packages = NULL; }
        if (activation)
        {
            pid = 0xdeadbeef;
            hr = IApplicationActivationManager_ActivateApplication( activation, aumid, NULL, AO_NONE, &pid );
            trace( "Activation %s returned %#lx, pid %lu.\n", wine_dbgstr_w(aumid), hr, pid );
            ok( hr == (phase == 1 ? HRESULT_FROM_WIN32(ERROR_INVALID_DATA) :
                       data->application_count ? HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) : E_APPLICATION_NOT_REGISTERED) && !pid,
                "Activation returned %#lx, pid %lu.\n", hr, pid );
        }
        if (retained)
        {
            hr = IPackage_get_Id( retained, &id );
            ok( hr == S_OK && id, "Retained Id returned %#lx.\n", hr );
            if (id)
            {
                hr = IPackageId_get_Version( id, &version );
                ok( hr == S_OK && version.Major == (data->version >> 48) &&
                    version.Minor == ((data->version >> 32) & 0xffff) &&
                    version.Build == ((data->version >> 16) & 0xffff) && version.Revision == (data->version & 0xffff),
                    "Retained version changed.\n" );
                IPackageId_Release(id); id = NULL;
            }
        }
        winetest_pop_context();
    }
    ret = RegSetValueExW( key, name, 0, REG_BINARY, (BYTE *)data, size );
    ok( !ret, "Final identity restore returned %ld.\n", ret );
done:
    if (moved) ok( MoveFileW(backup,executable), "Cannot restore owned executable.\n" );
    if (retained) IPackage_Release(retained);
    if (activation) IApplicationActivationManager_Release(activation);
    free(changed); free(data);
}

static void check_leaf_catalog( IPackageManager *manager, HKEY key, HSTRING full, const WCHAR *directory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( full, NULL );
    struct wine_package_data *data = NULL, *changed = NULL;
    LONG (WINAPI *get_path)( const WCHAR *, UINT32 *, WCHAR * );
    LONG (WINAPI *get_id)( const WCHAR *, UINT32, UINT32 *, BYTE * );
    IPackage *package = NULL;
    PACL before = NULL, after;
    DWORD size = 0, flags;
    UINT32 length;
    unsigned int i;
    HRESULT hr;
    LONG ret;

    get_path = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "GetPackagePathByFullName" );
    get_id = (void *)GetProcAddress( GetModuleHandleW(L"kernel32.dll"), "PackageIdFromFullName" );
    ret = RegQueryValueExW( key, name, NULL, NULL, NULL, &size );
    ok( !ret, "Snapshot size returned %ld.\n", ret );
    if (ret || !(data = malloc(size)) || !(changed = malloc(size))) goto done;
    ret = RegQueryValueExW( key, name, NULL, NULL, (BYTE *)data, &size );
    ok( !ret, "Snapshot returned %ld.\n", ret );
    if (ret) goto done;
    /* These constants pin the private wire contract independently of the
     * version-dispatch helper. In v2 flags occupy bytes 44..47; strings follow. */
    ok( offsetof(struct wine_package_data, applications) == 44, "V1 prefix layout changed.\n" );
    memcpy( &flags, (BYTE *)data + 44, sizeof(flags) );
    ok( data->format == 2 && !data->application_count && flags == 1 && data->name == 48,
        "Unexpected v2 header: format %u, apps %u, flags %#lx, name %u.\n",
        data->format, data->application_count, flags, data->name );
    save_sibling_value( "leaf-valid", key, name );
    before = copy_named_dacl( directory );
    for (i = 0; i < 7; ++i)
    {
        winetest_push_context( "v2 corruption %u", i );
        memcpy( changed, data, size );
        switch (i)
        {
        case 0: flags = 0; memcpy( (BYTE *)changed + 44, &flags, sizeof(flags) ); break;
        case 1: changed->application_count = 1; break;
        case 2: changed->name = 44; break;
        case 3: changed->path = size; break;
        case 4: changed->publisher = 49; break;
        case 5: changed->format = 3; break;
        case 6: changed->size = 46; break;
        }
        ret = RegSetValueExW( key, name, 0, REG_BINARY, (BYTE *)changed, i == 6 ? 46 : size );
        ok( !ret, "Corruption write returned %ld.\n", ret );
        length = 0;
        ret = get_path( name, &length, NULL );
        ok( ret == ERROR_INVALID_DATA && !length, "Path returned %ld, %u.\n", ret, length );
        length = 0;
        ret = get_id( name, PACKAGE_INFORMATION_FULL, &length, NULL );
        ok( ret == ERROR_INVALID_DATA && !length, "FULL returned %ld, %u.\n", ret, length );
        hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName( manager, NULL, full, &package );
        ok( hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA) && !package, "Lookup returned %#lx, %p.\n", hr, package );
        if (package) { IPackage_Release(package); package = NULL; }
        hr = remove_sibling_test_package( manager, name );
        ok( hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA), "Removal returned %#lx.\n", hr );
        after = copy_named_dacl( directory );
        if (before && after) ok( before->AclSize == after->AclSize && !memcmp(before,after,before->AclSize), "Corrupt removal changed ACL.\n" );
        HeapFree( GetProcessHeap(), 0, after );
        winetest_pop_context();
    }
    ret = RegSetValueExW( key, name, 0, REG_BINARY, (BYTE *)data, size );
    ok( !ret, "Snapshot restore returned %ld.\n", ret );
done:
    HeapFree( GetProcessHeap(), 0, before ); free(changed); free(data);
}

/* The harness may supply a frozen record from a previous producer. Replay its
 * bytes without reserializing its header, application table or strings. */
static void test_historical_v1( IPackageManager *manager, const WCHAR *variable, const WCHAR *name, BOOL permissive )
{
    WCHAR filename[MAX_PATH], path[MAX_PATH];
    struct wine_package_data *data = NULL;
    LONG (WINAPI *get_path)( const WCHAR *, UINT32 *, WCHAR * );
    HKEY key = NULL;
    HANDLE file;
    HSTRING full = NULL;
    IPackage *package = NULL;
    IVectorView_Package *view = NULL;
    DWORD size, read, attributes;
    UINT32 length;
    boolean framework = TRUE;
    BOOL created = FALSE, inserted = FALSE;
    HRESULT hr;
    LONG ret;

    if (strcmp(winetest_platform,"wine") || !GetEnvironmentVariableW(variable,filename,ARRAY_SIZE(filename))) return;
    file = CreateFileW(filename,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    ok(file != INVALID_HANDLE_VALUE,"Cannot open historical v1 fixture.\n");
    if (file == INVALID_HANDLE_VALUE) return;
    size = GetFileSize(file,NULL);
    if (size < sizeof(*data) || size > 4096 || !(data = malloc(size))) { CloseHandle(file); return; }
    ok(ReadFile(file,data,size,&read,NULL) && read == size,"Cannot read historical fixture.\n");
    CloseHandle(file);
    if (read != size) goto done;
    ok(data->format == 1 && data->application_count == 1 && data->name == 56,"Historical fixture identity changed.\n");
    if (!wine_package_validate(data,size)) { ok(0,"Historical v1 no longer validates.\n"); goto done; }
    if (wcslen(wine_package_string(data,data->path)) >= ARRAY_SIZE(path)) goto done;
    wcscpy(path,wine_package_string(data,data->path));
    attributes = GetFileAttributesW(path);
    if (attributes != INVALID_FILE_ATTRIBUTES) { skip("Historical path already exists.\n"); goto done; }
    created = CreateDirectoryW(path,NULL);
    ok(created,"Cannot create historical fixture directory.\n");
    if (!created) goto done;
    ret = RegOpenKeyExW(HKEY_CURRENT_USER,WINE_PACKAGE_REGISTRY_KEY,0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key);
    ok(!ret,"Catalog open returned %ld.\n",ret);
    if (ret) goto done;
    ret = RegQueryValueExW(key,name,NULL,NULL,NULL,NULL);
    ok(ret == ERROR_FILE_NOT_FOUND,"Historical identity already present: %ld.\n",ret);
    if (ret != ERROR_FILE_NOT_FOUND) goto done;
    ret = RegSetValueExW(key,name,0,REG_BINARY,(BYTE *)data,size);
    ok(!ret,"Historical replay write returned %ld.\n",ret);
    if (ret) goto done;
    inserted = TRUE;
    trace("Replayed frozen v1 bytes: size %lu, path %s.\n",size,wine_dbgstr_w(path));
    get_path = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"GetPackagePathByFullName");
    length = 0;
    ret = get_path(name,&length,NULL);
    ok(ret == ERROR_INSUFFICIENT_BUFFER && length == wcslen(path)+1,"Historical path returned %ld,%u.\n",ret,length);
    WindowsCreateString(name,wcslen(name),&full);
    if (permissive)
    {
        IIterable_Package *packages = NULL;
        IIterator_Package *iterator = NULL;
        IPackageId *id = NULL;
        HSTRING short_name = NULL;
        boolean current;
        BYTE output[1024];
        UINT32 j, found = 0;
        hr = IPackageManager_FindPackagesByUserSecurityId(manager,NULL,&packages);
        ok(hr == S_OK && packages,"Permissive enumeration returned %#lx.\n",hr);
        if (packages)
        {
            hr = IIterable_Package_First(packages,&iterator);
            ok(hr == S_OK && iterator,"Permissive iterator returned %#lx.\n",hr);
            if (iterator)
            {
                while (IIterator_Package_get_HasCurrent(iterator,&current) == S_OK && current)
                {
                    package = NULL;
                    hr = IIterator_Package_get_Current(iterator,&package);
                    ok(hr == S_OK && package,"Permissive Current returned %#lx.\n",hr);
                    if (package)
                    {
                        hr = IPackage_get_Id(package,&id);
                        ok(hr == S_OK && id,"Permissive Id returned %#lx.\n",hr);
                        if (id)
                        {
                            hr = IPackageId_get_Name(id,&short_name);
                            ok(hr == S_OK,"Permissive Name returned %#lx.\n",hr);
                            if (hr == S_OK && !wcscmp(WindowsGetStringRawBuffer(short_name,NULL),L"CoN")) ++found;
                            WindowsDeleteString(short_name); short_name = NULL;
                            IPackageId_Release(id); id = NULL;
                        }
                        IPackage_Release(package); package = NULL;
                    }
                    hr = IIterator_Package_MoveNext(iterator,&current);
                    if (FAILED(hr)) break;
                }
                IIterator_Package_Release(iterator);
            }
            IIterable_Package_Release(packages);
        }
        ok(found == 1,"Permissive enumeration found %u records.\n",found);
        check_package_family_enumeration(L"CoN_1dd93kt3jvn14",name);
        memset(output,0xcc,sizeof(output)); length = sizeof(output);
        ret = PackageIdFromFullName(name,PACKAGE_INFORMATION_FULL,&length,output);
        for (j = 0; j < sizeof(output); ++j) if (output[j] != 0xcc) break;
        ok(ret == ERROR_INVALID_PARAMETER && length == sizeof(output) && j == sizeof(output),
           "Permissive FULL returned %ld, length %u.\n",ret,length);
    }
    else
    {
        hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName(manager,NULL,full,&package);
        ok(hr == S_OK && package,"Historical lookup returned %#lx,%p.\n",hr,package);
    }
    if (package)
    {
        hr = IPackage_get_IsFramework(package,&framework);
        ok(hr == S_OK && !framework,"Historical IsFramework returned %#lx,%u.\n",hr,framework);
        hr = IPackage_get_Dependencies(package,&view);
        ok(hr == S_OK && view,"Historical dependencies returned %#lx,%p.\n",hr,view);
        IPackage_Release(package); package = NULL;
    }
    hr = remove_sibling_test_package(manager,name);
    ok(hr == S_OK,"Historical removal returned %#lx.\n",hr);
    if (SUCCEEDED(hr)) inserted = FALSE;
    if (view) { check_empty_dependency_view(view); view = NULL; }
done:
    if (inserted) RegDeleteValueW(key,name);
    if (key) RegCloseKey(key);
    WindowsDeleteString(full);
    if (created) ok(RemoveDirectoryW(path),"Historical directory cleanup failed.\n");
    free(data);
}

static void test_leaf_frameworks( IPackageManager *manager )
{
    static const WCHAR fullname[] = L"WineTest.Framework_1.2.3.4_neutral__1dd93kt3jvn14";
    static const char application[] = "<Applications><Application Id=\"Probe\" Executable=\"application.exe\" EntryPoint=\"Windows.FullTrustApplication\"/></Applications>";
    static const char phone_namespaces[] =
        "xmlns:mp=\"http://schemas.microsoft.com/appx/2014/phone/manifest\" IgnorableNamespaces=\"mp\"";
    static const char phone_identity[] =
        "<mp:PhoneIdentity PhoneProductId=\"00000000-0000-0000-0000-000000000001\" "
        "PhonePublisherId=\"00000000-0000-0000-0000-000000000000\"/>";
    static const struct
    {
        const char *property, *nodes;
        HRESULT error;
        BOOL framework;
        const char *attributes;
        HRESULT extended_error;
    } tests[] =
    {
        {"<Framework>true</Framework>", "", S_OK, TRUE},
        {"<Framework>1</Framework>", "", S_OK, TRUE},
        {"<Framework> \ttr<![CDATA[u]]><!--split-->e \n</Framework>", "<Dependencies><TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.0.0\" MaxVersionTested=\"10.0.65535.0\"/></Dependencies>", S_OK, TRUE},
        {"<Framework>false</Framework>", application, S_OK, FALSE},
        {"<Framework>0</Framework>", application, S_OK, FALSE},
        {"", application, S_OK, FALSE},
        {"", "<Applications><Application Id=\"Probe\" Executable=\"application.exe\" "
             "EntryPoint=\"windows.fullTrustApplication\"/></Applications>", S_OK, FALSE},
        {"<Framework>false</Framework>", "", APPX_E_INVALID_MANIFEST},
        {"", "", APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework>", "<Applications/>", APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework>", "<Capabilities/>", APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework>", application, APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework>", "<Dependencies><PackageDependency Name=\"Unsupported.Graph\" Publisher=\"CN=Wine\" MinVersion=\"1.0.0.0\"/></Dependencies>", E_NOTIMPL},
        {"<Framework>true</Framework>", "<Extensions/>", APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework>", "<Extensions></Extensions>", APPX_E_INVALID_MANIFEST},
        {"<Framework>true</Framework>", "<Capabilities/><mismatch></other>", APPX_E_INVALID_MANIFEST, FALSE, NULL,
         WC_E_ELEMENTMATCH},
        {"<Framework>true</Framework>", "", S_OK, TRUE, "IgnorableNamespaces=\"\""},
        {"<Framework>true</Framework>", "", APPX_E_INVALID_MANIFEST, FALSE, "IgnorableNamespaces=\"xmlns\""},
        {"<Framework>true</Framework>",
         "<optional:Wrapper><Identity Name=\"Ignored.Invalid\"/><Properties><Framework>false</Framework></Properties></optional:Wrapper>",
         S_OK, TRUE, "xmlns:optional=\"urn:winetest:ignored\" IgnorableNamespaces=\" optional \""},
        {"<Framework>true</Framework>", phone_identity, S_OK, TRUE, phone_namespaces},
        {"<Framework>true</Framework>", phone_identity, S_OK, TRUE,
         "xmlns:mp=\"http://schemas.microsoft.com/appx/2014/phone/manifest\""},
        {"<Framework>true</Framework>",
         "<mp:PhoneIdentity PhoneProductId=\"00000000-0000-0000-0000-000000000001\"/>",
         APPX_E_INVALID_MANIFEST, FALSE, phone_namespaces},
        {"<Framework>true</Framework>",
         "<mp:PhoneIdentity PhoneProductId=\"00000000-0000-0000-0000-000000000001\" "
         "PhonePublisherId=\"00000000-0000-0000-0000-000000000000\"><Identity Name=\"Ignored.Invalid\"/></mp:PhoneIdentity>",
         APPX_E_INVALID_MANIFEST, FALSE, phone_namespaces},
        {"<Framework>true</Framework>", "<uap:Unknown/>", E_NOTIMPL, FALSE,
         "xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\" IgnorableNamespaces=\"uap\""},
        {"<Framework>true</Framework>",
         "<optional:Wrapper><Identity Name=\"Ignored.Invalid\"/></optional:Wrapper>", S_OK, TRUE,
         "xmlns:optional=\"http://schemas.microsoft.com/appx/manifest/winetest-unassigned\" "
         "IgnorableNamespaces=\"optional\""},
        {"<Framework>true</Framework>",
         "<mp:PhoneIdentity mp:PhoneProductId=\"00000000-0000-0000-0000-000000000001\" "
         "mp:PhonePublisherId=\"00000000-0000-0000-0000-000000000000\"/>",
         APPX_E_INVALID_MANIFEST, FALSE, phone_namespaces},
        {"<Framework>true</Framework>", "<unbound:Wrapper xmlns=\"urn:winetest:ignored\"/>",
         APPX_E_INVALID_MANIFEST, FALSE, "xmlns:optional=\"urn:winetest:ignored\" IgnorableNamespaces=\"optional\"",
         NC_E_UNDECLAREDPREFIX},
        {"<Framework>true</Framework>",
         "<optional:Wrapper><unbound:Child/></optional:Wrapper>",
         APPX_E_INVALID_MANIFEST, FALSE, "xmlns:optional=\"urn:winetest:ignored\" IgnorableNamespaces=\"optional\"",
         NC_E_UNDECLAREDPREFIX},
        {"<Framework>true</Framework>",
         "<mp:PhoneIdentity PhoneProductId=\"00000000-0000-0000-0000-000000000001\" "
         "PhoneProductId=\"00000000-0000-0000-0000-000000000001\" "
         "PhonePublisherId=\"00000000-0000-0000-0000-000000000000\"/>",
         APPX_E_INVALID_MANIFEST, FALSE, phone_namespaces, WC_E_UNIQUEATTRIBUTE},
    };
    WCHAR directory[MAX_PATH] = {0}, path[MAX_PATH + 10];
    IUriRuntimeClassFactory *factory = NULL;
    IUriRuntimeClass *uri = NULL;
    HSTRING full = NULL, str = NULL;
    IVectorView_Package *view = NULL;
    IIterable_Package *packages = NULL;
    IIterator_Package *iterator = NULL;
    IPackage *package = NULL;
    IApplicationActivationManager *activation = NULL;
    struct wine_package_data *data = NULL;
    BYTE before_data[4096], after_data[4096];
    DWORD before_size, after_size, size, pid;
    PACL before, after;
    boolean framework, current;
    HKEY key = NULL;
    UINT32 length, count;
    unsigned int i, existing;
    LONG ret, before_status, after_status;
    HRESULT hr, extended;
    BOOL registered = FALSE;

    if (strcmp(winetest_platform,"wine")) return;
    test_historical_v1(manager,L"W4AM_LEGACY_V1",L"WineTest.Survivor_1.2.3.4_neutral__1dd93kt3jvn14",FALSE);
    test_historical_v1(manager,L"W4AM_PERMISSIVE_V1",L"CoN_1.2.3.4_neutral__1dd93kt3jvn14",TRUE);
    if (!create_sibling_test_directory(directory)) goto done;
    WindowsCreateString(fullname, ARRAY_SIZE(fullname)-1, &full);
    WindowsCreateString(L"Windows.Foundation.Uri", 22, &str);
    hr = RoGetActivationFactory(str, &IID_IUriRuntimeClassFactory, (void **)&factory);
    WindowsDeleteString(str); str = NULL;
    ok(hr == S_OK, "Factory returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    swprintf(path, ARRAY_SIZE(path), L"file:///%s\\AppxManifest.xml", directory);
    WindowsCreateString(path, wcslen(path), &str);
    hr = IUriRuntimeClassFactory_CreateUri(factory, str, &uri);
    WindowsDeleteString(str); str = NULL;
    ok(hr == S_OK, "Uri returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    ret = RegOpenKeyExW(HKEY_CURRENT_USER,WINE_PACKAGE_REGISTRY_KEY,0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key);
    ok(!ret, "Catalog open returned %ld.\n",ret);
    if (ret) goto done;
    for (existing = 0; existing < 2; ++existing)
    {
        if (existing)
        {
            ok(write_leaf_manifest(directory,tests[0].property,tests[0].nodes), "Write failed.\n");
            hr = register_leaf_manifest(manager,uri,&extended);
            ok(hr == S_OK, "Initial registration returned %#lx.\n",hr);
            if (FAILED(hr)) break;
            registered = TRUE;
        }
        for (i = 0; i < ARRAY_SIZE(tests); ++i)
        {
            if (existing && SUCCEEDED(tests[i].error)) continue;
            winetest_push_context("leaf %u existing %u",i,existing);
            before_size = sizeof(before_data);
            before_status = RegQueryValueExW(key,fullname,NULL,NULL,before_data,&before_size);
            before = copy_named_dacl(directory);
            ok(write_leaf_manifest_ns(directory,tests[i].attributes ? tests[i].attributes : "",
                                     tests[i].property,tests[i].nodes), "Write failed.\n");
            hr = register_leaf_manifest(manager,uri,&extended);
            trace("leaf result %#lx expected %#lx framework %u.\n",hr,tests[i].error,tests[i].framework);
            ok(hr == tests[i].error, "Registration returned %#lx expected %#lx.\n",hr,tests[i].error);
            ok(extended == (tests[i].extended_error ? tests[i].extended_error : hr),
               "Extended error %#lx does not preserve the parser/operation distinction.\n",extended);
            if (SUCCEEDED(hr)) registered = TRUE;
            after = copy_named_dacl(directory);
            after_size = sizeof(after_data);
            after_status = RegQueryValueExW(key,fullname,NULL,NULL,after_data,&after_size);
            if (FAILED(tests[i].error))
            {
                ok(before_status == after_status, "Failure changed catalog status.\n");
                if (!before_status && !after_status) ok(before_size == after_size && !memcmp(before_data,after_data,before_size), "Failure changed catalog bytes.\n");
                if (before && after) ok(before->AclSize == after->AclSize && !memcmp(before,after,before->AclSize), "Failure changed ACL.\n");
            }
            else if (SUCCEEDED(hr))
            {
                data = (void *)after_data;
                ok(!after_status && data->format == (tests[i].framework ? 2 : 1), "Wrong record version %u.\n",data->format);
                hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName(manager,NULL,full,&package);
                ok(hr == S_OK && package, "Lookup returned %#lx, %p.\n",hr,package);
                if (package)
                {
                    framework = !tests[i].framework;
                    hr = IPackage_get_IsFramework(package,&framework);
                    ok(hr == S_OK && framework == tests[i].framework, "IsFramework returned %#lx, %u.\n",hr,framework);
                    hr = IPackage_get_Dependencies(package,&view);
                    ok(hr == S_OK && view, "Dependencies returned %#lx, %p.\n",hr,view);
                    IPackage_Release(package); package = NULL;
                }
                /* The ordinary v1 package from the caller and this v2 framework
                 * must both survive a single catalog enumeration. */
                hr = IPackageManager_FindPackagesByUserSecurityId(manager,NULL,&packages);
                ok(hr == S_OK && packages, "Mixed enumeration returned %#lx.\n",hr);
                count = 0;
                if (packages)
                {
                    hr = IIterable_Package_First(packages,&iterator);
                    ok(hr == S_OK && iterator, "First returned %#lx.\n",hr);
                    if (iterator)
                    {
                        while (IIterator_Package_get_HasCurrent(iterator,&current) == S_OK && current)
                        {
                            ++count;
                            hr = IIterator_Package_MoveNext(iterator,&current);
                            if (FAILED(hr)) break;
                        }
                        IIterator_Package_Release(iterator); iterator = NULL;
                    }
                    IIterable_Package_Release(packages); packages = NULL;
                }
                ok(count >= 2, "Mixed catalog had only %u records.\n",count);
                check_package_family_enumeration(L"WineTest.Framework_1dd93kt3jvn14",fullname);
                if (i == 5) check_catalog_identity(manager,key,full);
                if (!i)
                {
                    check_catalog_identity(manager,key,full);
                    check_leaf_catalog(manager,key,full,directory);
                    hr = CoCreateInstance(&CLSID_ApplicationActivationManager,NULL,CLSCTX_INPROC_SERVER,
                                          &IID_IApplicationActivationManager,(void **)&activation);
                    ok(hr == S_OK && activation,"Activation manager returned %#lx.\n",hr);
                    if (activation)
                    {
                        pid = 0xdeadbeef;
                        hr = IApplicationActivationManager_ActivateApplication(activation,
                            L"WineTest.Framework_1dd93kt3jvn14!Probe",NULL,AO_NONE,&pid);
                        ok(hr == E_APPLICATION_NOT_REGISTERED && !pid,"Framework activation returned %#lx, pid %lu.\n",hr,pid);
                        IApplicationActivationManager_Release(activation); activation = NULL;
                    }
                }
                hr = remove_sibling_test_package(manager,fullname);
                ok(hr == S_OK, "Removal returned %#lx.\n",hr);
                if (SUCCEEDED(hr)) registered = FALSE;
                if (view) { check_empty_dependency_view(view); view = NULL; }
                hr = IPackageManager_FindPackageByUserSecurityIdPackageFullName(manager,NULL,full,&package);
                ok(hr == S_OK && !package, "Removed lookup returned %#lx, %p.\n",hr,package);
                if (package) { IPackage_Release(package); package = NULL; }
            }
            HeapFree( GetProcessHeap(), 0, before ); HeapFree( GetProcessHeap(), 0, after );
            winetest_pop_context();
        }
        if (registered)
        {
            hr = remove_sibling_test_package(manager,fullname);
            ok(hr == S_OK, "Final removal returned %#lx.\n",hr);
            if (SUCCEEDED(hr)) registered = FALSE;
        }
    }
    /* Replay the historical permissive v1 field domain, retaining the original
     * application table and all offsets. Current manifest validation rejects
     * this reserved package Name, but an old snapshot remains removable. */
    size = sizeof(before_data);
    ret = RegQueryValueExW(key,L"WineTest.Metadata_1.2.3.4_neutral__1dd93kt3jvn14",NULL,NULL,before_data,&size);
    ok(!ret,"Ordinary v1 snapshot returned %ld.\n",ret);
    if (!ret)
    {
        struct wine_package_manifest_trailer trailer;

        data = (void *)before_data;
        if (!wine_package_validate( data, size ) || data->format != 1 || data->application_count != 1 ||
            data->name != 56 || !wine_package_read_manifest_trailer( data, &trailer ))
        {
            ok( 0, "Expected a current v1 registration with a manifest filename.\n" );
            goto done;
        }
        memcpy( (BYTE *)data + data->name, L"con", 4 * sizeof(WCHAR) );
        /* A shorter name leaves a gap, forbidden in records with a filename
         * trailer. Historical v1 records ended after the application strings. */
        ok( !wine_package_validate( data, size ), "Accepted a gap in a packed record.\n" );
        data->size = size = trailer.offset;
        ok( wine_package_validate( data, size ), "Rejected the historical v1 layout.\n" );
        ret = RegSetValueExW(key,L"con_1.2.3.4_neutral__1dd93kt3jvn14",0,REG_BINARY,before_data,size);
        ok(!ret,"Legacy replay write returned %ld.\n",ret);
        if (!ret)
        {
            LONG (WINAPI *get_path)(const WCHAR *,UINT32 *,WCHAR *) = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"GetPackagePathByFullName");
            length = 0;
            ret = get_path(L"con_1.2.3.4_neutral__1dd93kt3jvn14",&length,NULL);
            ok(ret == ERROR_INSUFFICIENT_BUFFER,"Legacy v1 path returned %ld.\n",ret);
            hr = remove_sibling_test_package(manager,L"con_1.2.3.4_neutral__1dd93kt3jvn14");
            ok(hr == S_OK,"Legacy v1 removal returned %#lx.\n",hr);
            if (FAILED(hr)) RegDeleteValueW(key,L"con_1.2.3.4_neutral__1dd93kt3jvn14");
        }
    }
done:
    if (registered) remove_sibling_test_package(manager,fullname);
    if (key) RegCloseKey(key);
    if (view) IVectorView_Package_Release(view);
    if (uri) IUriRuntimeClass_Release(uri);
    if (factory) IUriRuntimeClassFactory_Release(factory);
    WindowsDeleteString(full);
    if (directory[0] && !registered) remove_test_directory(directory);
}

START_TEST(deployment)
{
    IPackageManager *manager;
    IInspectable *instance;
    HSTRING name;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    WindowsCreateString( RuntimeClass_Windows_Management_Deployment_PackageManager,
                        wcslen( RuntimeClass_Windows_Management_Deployment_PackageManager ), &name );
    hr = RoActivateInstance( name, &instance );
    WindowsDeleteString( name );
    if (hr == REGDB_E_CLASSNOTREG) win_skip( "PackageManager is not registered.\n" );
    else
    {
        ok( hr == S_OK, "Got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IInspectable_QueryInterface( instance, &IID_IPackageManager, (void **)&manager );
            ok( hr == S_OK, "Got hr %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                test_sibling_package_acl( manager );
                test_shared_package_acl( manager );
                test_package_registration( manager );
                test_package_metadata( manager );
                test_deployment_async( manager );
                IPackageManager_Release( manager );
            }
            IInspectable_Release( instance );
        }
    }
    RoUninitialize();
}
