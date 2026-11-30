/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Deployment caller for the private Wine loose-package workflow. */

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS

#include <stdio.h>
#include <wchar.h>

#include "windows.h"
#include "initguid.h"
#include "roapi.h"
#include "winstring.h"
#include "wine/appmodel.h"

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

int __cdecl wmain( int argc, WCHAR **argv )
{
    deployment_async *operation = NULL;
    IPackageManager *manager = NULL;
    HSTRING argument;
    BOOL remove;
    HRESULT hr;
    int status = 1;

    if (argc != 3 || !argv[2][0] ||
        (wcscmp( argv[1], L"register" ) && wcscmp( argv[1], L"remove-preserve" )))
    {
        fputs( "Usage: w4amregister.exe register FILE_URI\n"
               "       w4amregister.exe remove-preserve PACKAGE_FULL_NAME\n", stderr );
        return 2;
    }
    remove = !wcscmp( argv[1], L"remove-preserve" );
    if (remove ? !is_package_full_name( argv[2] ) : !is_local_file_uri( argv[2] ))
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
    if (FAILED(hr = WindowsCreateString( argv[2], wcslen( argv[2] ), &argument )))
    {
        print_error( "Deployment argument creation", hr );
        goto done;
    }

    hr = remove ? remove_package( manager, argument, &operation ) : register_package( manager, argument, &operation );
    WindowsDeleteString( argument );
    if (FAILED(hr))
        print_error( remove ? "RemovePackageWithOptionsAsync submission" : "RegisterPackageAsync submission", hr );
    else if (!operation)
        fputs( "Deployment submission returned no operation.\n", stderr );
    else
        status = wait_deployment( operation );

done:
    if (operation) IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_Release( operation );
    if (manager) IPackageManager_Release( manager );
    RoUninitialize();
    return status;
}
