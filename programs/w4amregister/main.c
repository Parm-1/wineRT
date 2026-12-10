/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Deployment caller for the private Wine loose-package workflow. */

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS

#include <stdio.h>
#include <wchar.h>

#include "windows.h"
#include "initguid.h"
#include "roapi.h"
#include "winternl.h"
#include "winstring.h"
#include "wine/appmodel.h"
#include "wine/appx_loose.h"
#include "wine/server.h"

#define WIDL_using_Windows_ApplicationModel
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Management_Deployment
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_System
#include "windows.management.deployment.h"

typedef IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress deployment_async;

static void print_error( const char *operation, HRESULT hr )
{
    fprintf( stderr, "%s failed (0x%08lx).\n", operation, (DWORD)hr );
}

static HRESULT open_manager( IPackageManager **manager )
{
    static const WCHAR class_name[] = L"Windows.Management.Deployment.PackageManager";
    IInspectable *object;
    HSTRING name;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, &name ))) return hr;
    hr = RoActivateInstance( name, &object );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;

    hr = IInspectable_QueryInterface( object, &IID_IPackageManager, (void **)manager );
    IInspectable_Release( object );
    return hr;
}

static HRESULT register_package( IPackageManager *manager, HSTRING path, deployment_async **operation )
{
    static const WCHAR class_name[] = L"Windows.Foundation.Uri";
    IUriRuntimeClassFactory *factory;
    IUriRuntimeClass *uri;
    HSTRING name;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, &name ))) return hr;
    hr = RoGetActivationFactory( name, &IID_IUriRuntimeClassFactory, (void **)&factory );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;

    hr = IUriRuntimeClassFactory_CreateUri( factory, path, &uri );
    IUriRuntimeClassFactory_Release( factory );
    if (FAILED(hr)) return hr;

    hr = IPackageManager_RegisterPackageAsync( manager, uri, NULL, DeploymentOptions_DevelopmentMode, operation );
    IUriRuntimeClass_Release( uri );
    return hr;
}

static HRESULT remove_package( IPackageManager *manager, HSTRING name, deployment_async **operation )
{
    IPackageManager2 *manager2;
    HRESULT hr;

    if (FAILED(hr = IPackageManager_QueryInterface( manager, &IID_IPackageManager2, (void **)&manager2 ))) return hr;
    hr = IPackageManager2_RemovePackageWithOptionsAsync( manager2, name, RemovalOptions_PreserveApplicationData,
                                                         operation );
    IPackageManager2_Release( manager2 );
    return hr;
}

static int wait_deployment( deployment_async *operation )
{
    const ULONGLONG polling_budget_ms = 30000;
    IDeploymentResult *result;
    IAsyncInfo *info;
    const ULONGLONG start = GetTickCount64();
    HRESULT hr, terminal, extended;
    AsyncStatus state;
    int status = 1;

    hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_QueryInterface( operation, &IID_IAsyncInfo,
                                                                                         (void **)&info );
    if (FAILED(hr))
    {
        print_error( "Deployment status query", hr );
        return status;
    }

    for (;;)
    {
        hr = IAsyncInfo_get_Status( info, &state );
        if (FAILED(hr))
        {
            print_error( "Deployment status read", hr );
            goto done;
        }
        if (state != Started) break;
        /* Status and cancellation calls are synchronous. The caller's host
         * controller owns the process deadline and cleanup. */
        if (GetTickCount64() - start >= polling_budget_ms)
        {
            fputs( "Deployment status polling budget expired; completion is unknown.\n", stderr );
            if (FAILED(hr = IAsyncInfo_Cancel( info ))) print_error( "Deployment cancellation request", hr );
            goto done;
        }
        Sleep( 10 );
    }

    if (FAILED(hr = IAsyncInfo_get_ErrorCode( info, &terminal )))
        print_error( "Deployment terminal result read", hr );
    else if (FAILED(hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_GetResults(
                        operation, &result )))
    {
        fprintf( stderr, "Deployment state %u, terminal 0x%08lx.\n", state, (DWORD)terminal );
        print_error( "Deployment result retrieval", hr );
    }
    else
    {
        hr = IDeploymentResult_get_ExtendedErrorCode( result, &extended );
        IDeploymentResult_Release( result );
        if (FAILED(hr))
        {
            fprintf( stderr, "Deployment state %u, terminal 0x%08lx.\n", state, (DWORD)terminal );
            print_error( "Deployment extended result read", hr );
        }
        else if (state != Completed || FAILED(terminal) || FAILED(extended))
            fprintf( stderr, "Deployment state %u, terminal 0x%08lx, extended 0x%08lx.\n",
                     state, (DWORD)terminal, (DWORD)extended );
        else
            status = 0;
    }
    if (FAILED(hr = IAsyncInfo_Close( info )))
    {
        print_error( "Deployment close", hr );
        status = 1;
    }

done:
    IAsyncInfo_Release( info );
    return status;
}

static BOOL is_local_file_uri( const WCHAR *uri )
{
    static const WCHAR prefix[] = L"file:///";
    const WCHAR *path;

    if (_wcsnicmp( uri, prefix, ARRAY_SIZE(prefix) - 1 )) return FALSE;
    path = uri + ARRAY_SIZE(prefix) - 1;
    /* PathCreateFromUrl can truncate at a decoded NUL. */
    return ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
           path[1] == ':' && path[2] == '/' && path[3] && !wcspbrk( path, L"?#[\\]" ) &&
           !wcsstr( path, L"%00" );
}

static BOOL is_package_full_name( const WCHAR *name )
{
    struct
    {
        PACKAGE_ID id;
        WCHAR storage[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    } parsed;
    WCHAR canonical[PACKAGE_FULL_NAME_MAX_LENGTH + 1], *p;
    UINT32 size = sizeof(parsed), length = ARRAY_SIZE(canonical);

    /* A sizing call returns before parsing the identity fields. */
    if (wcsnlen( name, ARRAY_SIZE(canonical) ) == ARRAY_SIZE(canonical) ||
        PackageIdFromFullName( name, 0, &size, (BYTE *)&parsed )) return FALSE;
    if (!wine_package_valid_string( parsed.id.name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
        (wcscmp( parsed.id.resourceId, L"~" ) &&
         !wine_package_valid_string( parsed.id.resourceId, PACKAGE_RESOURCEID_MIN_LENGTH,
                                     PACKAGE_RESOURCEID_MAX_LENGTH )) ||
        parsed.id.processorArchitecture == PROCESSOR_ARCHITECTURE_UNKNOWN) return FALSE;
    for (p = parsed.id.publisherId; *p; ++p)
        if (*p >= 'A' && *p <= 'Z') *p += 'a' - 'A';

    /* Require a round trip because the basic parser normalizes version text. */
    return wine_package_valid_publisher_id( parsed.id.publisherId ) &&
           !PackageFullNameFromId( &parsed.id, &length, canonical ) && !wcsicmp( name, canonical );
}

static int deploy( IPackageManager *manager, BOOL remove, const WCHAR *value )
{
    deployment_async *operation = NULL;
    HSTRING argument;
    HRESULT hr;
    int status = 1;

    if (FAILED(hr = WindowsCreateString( value, wcslen( value ), &argument )))
    {
        print_error( "Deployment argument creation", hr );
        return 1;
    }
    hr = remove ? remove_package( manager, argument, &operation ) : register_package( manager, argument, &operation );
    WindowsDeleteString( argument );
    if (FAILED(hr))
        print_error( remove ? "RemovePackageWithOptionsAsync submission" : "RegisterPackageAsync submission", hr );
    else if (!operation)
        fputs( "Deployment submission returned no operation.\n", stderr );
    else
        status = wait_deployment( operation );
    if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
    return status;
}

/* Only the managed controller uses this command, on its disposable stage.
 * Get the identity and directory from the old receipt, even though the
 * receipt's file identities no longer match the copy. */
static int rebind_loose( IPackageManager *manager, const WCHAR *app_id )
{
    static const WCHAR root[] = L"C:\\w4am-layout\\";
    static const WCHAR uri_root[] = L"file:///C:/w4am-layout/";
    static const WCHAR directory_chars[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.";
    static const WCHAR manifest[] = L"AppxManifest.xml";
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], uri[MAX_PATH];
    const WCHAR *id = wcschr( app_id, '!' ), *path, *directory, *filename;
    struct wine_loose_package package;
    unsigned int i, root_len = ARRAY_SIZE(root) - 1;
    int status = 1;
    LONG error;

    if (!id || id == app_id || id - app_id >= ARRAY_SIZE(family) || !id[1] ||
        wcslen( id + 1 ) > PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH)
    {
        fputs( "Expected a package application user model ID.\n", stderr );
        return status;
    }
    memcpy( family, app_id, (id - app_id) * sizeof(WCHAR) );
    family[id - app_id] = 0;
    ++id;
    if ((error = wine_appx_query_current_loose( APPX_LOOSE_MATCH_FAMILY, family, &package )))
    {
        print_error( "Read staged loose registration", HRESULT_FROM_WIN32( error ) );
        return status;
    }
    path = wine_package_string( package.data, package.data->path );
    for (i = 0; i < package.data->application_count; ++i)
    {
        const struct wine_package_application *application = &package.data->applications[i];

        if (wine_package_names_equal( id, wine_package_string( package.data, application->id ) ) &&
            !wcscmp( wine_package_string( package.data, application->entry_point ), L"Windows.FullTrustApplication" ))
            break;
    }
    if (i == package.data->application_count || _wcsnicmp( path, root, root_len ))
    {
        fputs( "Registration does not select a managed full-trust application.\n", stderr );
        goto done;
    }
    directory = path + root_len;
    filename = wine_package_manifest_filename( package.data );
    if (!*directory || *directory == '.' || directory[wcsspn( directory, directory_chars )] ||
        !filename || wcscmp( filename, manifest ) ||
        swprintf( uri, ARRAY_SIZE(uri), L"%s%s/%s", uri_root, directory, manifest ) < 0)
    {
        fputs( "Registration does not have a supported managed manifest path.\n", stderr );
        goto done;
    }
    if (!deploy( manager, TRUE, package.name ) && !deploy( manager, FALSE, uri ))
    {
        if (wprintf( L"%s\n", package.name ) >= 0 && !fflush( stdout )) status = 0;
    }
done:
    HeapFree( GetProcessHeap(), 0, package.data );
    return status;
}

int __cdecl wmain( int argc, WCHAR **argv )
{
    IPackageManager *manager = NULL;
    BOOL remove, rebind;
    HRESULT hr;
    int status = 1;

    if (argc != 3 || !argv[2][0] ||
        (wcscmp( argv[1], L"register" ) && wcscmp( argv[1], L"remove-preserve" ) &&
         wcscmp( argv[1], L"rebind-loose" )))
    {
        fputs( "Usage: w4amregister.exe register FILE_URI\n"
               "       w4amregister.exe remove-preserve PACKAGE_FULL_NAME\n"
               "       w4amregister.exe rebind-loose APP_USER_MODEL_ID\n", stderr );
        return 2;
    }
    remove = !wcscmp( argv[1], L"remove-preserve" );
    rebind = !wcscmp( argv[1], L"rebind-loose" );
    if (!rebind && (remove ? !is_package_full_name( argv[2] ) : !is_local_file_uri( argv[2] )))
    {
        fputs( remove ? "Expected a package full name.\n" : "Expected a local file URI (file:///C:/...).\n", stderr );
        return 2;
    }

    if (FAILED(hr = RoInitialize( RO_INIT_MULTITHREADED )))
    {
        print_error( "WinRT initialization", hr );
        return 1;
    }
    if (FAILED(hr = open_manager( &manager )))
    {
        print_error( "PackageManager activation", hr );
        goto done;
    }
    status = rebind ? rebind_loose( manager, argv[2] ) : deploy( manager, remove, argv[2] );

done:
    if (manager) IPackageManager_Release( manager );
    RoUninitialize();
    return status;
}
