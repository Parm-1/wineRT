/*
 * Application activation
 *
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

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "shlobj.h"
#include "shell32_main.h"
#include "wine/appmodel.h"
#include "wine/appx_loose.h"
#include "wine/appx_recovery.h"
#include "wine/debug.h"
#include "wine/server.h"
#include "wine/startup_image.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

struct application_activation_manager
{
    IApplicationActivationManager IApplicationActivationManager_iface;
    LONG ref;
};

static struct application_activation_manager *impl_from_IApplicationActivationManager( IApplicationActivationManager *iface )
{
    return CONTAINING_RECORD( iface, struct application_activation_manager, IApplicationActivationManager_iface );
}

static HRESULT WINAPI manager_QueryInterface( IApplicationActivationManager *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IApplicationActivationManager ))
        return E_NOINTERFACE;
    *out = iface;
    IApplicationActivationManager_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI manager_AddRef( IApplicationActivationManager *iface )
{
    struct application_activation_manager *impl = impl_from_IApplicationActivationManager( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI manager_Release( IApplicationActivationManager *iface )
{
    struct application_activation_manager *impl = impl_from_IApplicationActivationManager( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT find_package( HKEY key, const WCHAR *family, WCHAR *full_name, struct wine_package_data **out )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1], family_name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    struct wine_package_data *data;
    DWORD index, length;
    LONG status;
    HRESULT hr = HRESULT_FROM_WIN32( ERROR_INSTALL_PACKAGE_NOT_FOUND );

    *out = NULL;
    for (index = 0;; ++index)
    {
        length = ARRAY_SIZE(name);
        status = RegEnumValueW( key, index, name, &length, NULL, NULL, NULL, NULL );
        if (status == ERROR_NO_MORE_ITEMS) break;
        if (status)
        {
            hr = HRESULT_FROM_WIN32( status );
            break;
        }
        status = wine_package_read( key, name, &data );
        if (status == ERROR_FILE_NOT_FOUND) continue;
        if (status)
        {
            hr = HRESULT_FROM_WIN32( status );
            break;
        }
        swprintf( family_name, ARRAY_SIZE(family_name), L"%s_%s",
                  wine_package_string( data, data->name ), wine_package_string( data, data->publisher_id ) );
        if (wcsicmp( family, family_name ))
        {
            HeapFree( GetProcessHeap(), 0, data );
            continue;
        }
        if (*out)
        {
            FIXME( "Multiple packages in family %s are not supported.\n", debugstr_w(family) );
            HeapFree( GetProcessHeap(), 0, data );
            hr = E_NOTIMPL;
            break;
        }
        *out = data;
        wcscpy( full_name, name );
        hr = S_OK;
    }
    if (FAILED(hr))
    {
        HeapFree( GetProcessHeap(), 0, *out );
        *out = NULL;
    }
    return hr;
}

static HRESULT read_activation_graph( const WCHAR *family, WCHAR *name, struct wine_package_data **package,
                                      struct wine_package_graph **graph, DWORD *graph_size )
{
    struct wine_package_data **dependencies = NULL, *data;
    UINT32 count = 0, i;
    SIZE_T size, offset;
    HKEY key;
    HANDLE mutex;
    LONG status;
    HRESULT hr;

    *package = NULL;
    *graph = NULL;
    *graph_size = 0;
    if ((status = wine_appx_lock_catalog( &mutex ))) return HRESULT_FROM_WIN32( status );
    status = wine_appx_open_catalog( &key );
    hr = HRESULT_FROM_WIN32( status == ERROR_FILE_NOT_FOUND ? ERROR_INSTALL_PACKAGE_NOT_FOUND : status );
    if (!status)
    {
        if (SUCCEEDED(hr = find_package( key, family, name, package )))
            hr = HRESULT_FROM_WIN32( wine_package_resolve_dependencies( key, *package, &dependencies, &count ) );
        RegCloseKey( key );
    }
    wine_appx_unlock_catalog( mutex );
    if (FAILED(hr)) goto done;
    if (count >= WINE_PACKAGE_GRAPH_MAX_COUNT)
    {
        hr = HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW );
        goto done;
    }
    offset = size = wine_package_graph_align( offsetof(struct wine_package_graph, offsets) + (count + 1) * sizeof(UINT32) );
    for (i = 0; i <= count; ++i)
    {
        data = i ? dependencies[i - 1] : *package;
        if (data->size > WINE_PACKAGE_GRAPH_MAX_BYTES - size)
        {
            hr = HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW );
            goto done;
        }
        size = wine_package_graph_align( size + data->size );
    }
    if (!(*graph = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, size )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    (*graph)->version = WINE_PACKAGE_GRAPH_VERSION;
    (*graph)->count = count + 1;
    for (i = 0; i <= count; ++i)
    {
        data = i ? dependencies[i - 1] : *package;
        (*graph)->offsets[i] = offset;
        memcpy( (BYTE *)*graph + offset, data, data->size );
        offset = wine_package_graph_align( offset + data->size );
    }
    *graph_size = size;
done:
    if (dependencies) wine_package_release_dependencies( dependencies, count );
    if (FAILED(hr))
    {
        HeapFree( GetProcessHeap(), 0, *package );
        *package = NULL;
    }
    return hr;
}

static HRESULT open_activation_source( HANDLE *source )
{
    if (!OpenThreadToken( GetCurrentThread(), TOKEN_DUPLICATE, TRUE, source ))
    {
        if (GetLastError() != ERROR_NO_TOKEN) return HRESULT_FROM_WIN32( GetLastError() );
        if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE, source ))
            return HRESULT_FROM_WIN32( GetLastError() );
    }
    return S_OK;
}

static HRESULT create_package_token( const WCHAR *full_name, const WCHAR *app_id, const WCHAR *path,
                                     const struct wine_package_graph *graph, DWORD graph_size, HANDLE *token )
{
    HANDLE source;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = open_activation_source( &source ))) return hr;
    SERVER_START_REQ( create_package_token )
    {
        req->token = wine_server_obj_handle( source );
        req->access = TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY;
        req->full_name_size = (wcslen( full_name ) + 1) * sizeof(WCHAR);
        req->app_id_size = (wcslen( app_id ) + 1) * sizeof(WCHAR);
        req->graph_size = graph_size;
        wine_server_add_data( req, full_name, req->full_name_size );
        wine_server_add_data( req, app_id, req->app_id_size );
        wine_server_add_data( req, path, (wcslen( path ) + 1) * sizeof(WCHAR) );
        wine_server_add_data( req, graph, graph_size );
        status = wine_server_call( req );
        if (!status) *token = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    CloseHandle( source );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

static HRESULT create_loose_activation_token( const struct wine_loose_package *package, const WCHAR *id,
        const WCHAR *path, const WCHAR *member, const CLSID *clsid, HANDLE *token, HANDLE *image )
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    IO_STATUS_BLOCK io;
    HANDLE directory, source;
    NTSTATUS status;
    HRESULT hr;
    HKEY user;
    LONG error;

    *image = NULL;
    directory = CreateFileW( path, FILE_TRAVERSE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL );
    if (directory == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32( GetLastError() );
    RtlInitUnicodeString( &name, member );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, directory, NULL );
    status = NtOpenFile( image, FILE_READ_DATA | FILE_READ_ATTRIBUTES | FILE_EXECUTE, &attr, &io, FILE_SHARE_READ,
                         FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT );
    hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    if (FAILED(hr) || FAILED(hr = open_activation_source( &source ))) goto done;
    if ((error = wine_appx_open_user( KEY_QUERY_VALUE, &user ))) hr = HRESULT_FROM_WIN32( error );
    else
    {
        SERVER_START_REQ( create_loose_package_token )
        {
            req->user = wine_server_obj_handle( user );
            req->token = wine_server_obj_handle( source );
            req->root = wine_server_obj_handle( directory );
            req->image = wine_server_obj_handle( *image );
            req->generation = package->generation;
            req->name_size = (wcslen( package->name ) + 1) * sizeof(WCHAR);
            req->clsid_size = clsid ? sizeof(*clsid) : 0;
            if (clsid) wine_server_add_data( req, clsid, sizeof(*clsid) );
            wine_server_add_data( req, package->name, req->name_size );
            wine_server_add_data( req, id, (wcslen( id ) + 1) * sizeof(WCHAR) );
            status = wine_server_call( req );
            if (!status) *token = wine_server_ptr_handle( reply->handle );
        }
        SERVER_END_REQ;
        hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
        RegCloseKey( user );
    }
    CloseHandle( source );

done:
    CloseHandle( directory );
    if (FAILED(hr) && *image)
    {
        CloseHandle( *image );
        *image = NULL;
    }
    return hr;
}

/* The caller retains the token and owns the returned process handle on success. */
static HRESULT launch_application_process( HANDLE token, const WCHAR *executable, WCHAR *command_line,
                                           const WCHAR *directory, DWORD policy, HANDLE image, DWORD *pid,
                                           HANDLE *process )
{
    STARTUPINFOEXW startup = {{sizeof(startup)}};
    SIZE_T attribute_size = 0;
    PROCESS_INFORMATION info;
    unsigned int count = image ? 2 : 1;
    HRESULT hr;

    *process = NULL;
    InitializeProcThreadAttributeList( NULL, count, 0, &attribute_size );
    if (!attribute_size || !(startup.lpAttributeList = malloc( attribute_size ))) return E_OUTOFMEMORY;
    if (!InitializeProcThreadAttributeList( startup.lpAttributeList, count, 0, &attribute_size ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( startup.lpAttributeList );
        return hr;
    }
    if (!UpdateProcThreadAttribute( startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_DESKTOP_APP_POLICY,
                                    &policy, sizeof(policy), NULL, NULL ) ||
        (image && !UpdateProcThreadAttribute( startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_WINE_STARTUP_IMAGE,
                                             &image, sizeof(image), NULL, NULL )))
        hr = HRESULT_FROM_WIN32( GetLastError() );
    else if (CreateProcessAsUserW( token, executable, command_line, NULL, NULL, FALSE,
                                  EXTENDED_STARTUPINFO_PRESENT, NULL, directory, &startup.StartupInfo, &info ))
    {
        *pid = info.dwProcessId;
        *process = info.hProcess;
        CloseHandle( info.hThread );
        hr = S_OK;
    }
    else hr = HRESULT_FROM_WIN32( GetLastError() );

    DeleteProcThreadAttributeList( startup.lpAttributeList );
    free( startup.lpAttributeList );
    return hr;
}

static HRESULT launch_package_member( HANDLE token, HANDLE image, const WCHAR *path, const WCHAR *relative_exe,
                                      const WCHAR *arguments, BOOL embedding, DWORD *pid, HANDLE *process )
{
    WCHAR directory[MAX_PATH], *executable = NULL, *command_line = NULL;
    SIZE_T path_len, exe_len, args_len, length;
    unsigned int directory_len;
    HRESULT hr;

    *process = NULL;
    path_len = wcslen( path );
    exe_len = wcslen( relative_exe );
    args_len = arguments ? wcslen( arguments ) : 0;
    if (path_len > 32767 || args_len > 32767 || path_len + exe_len + args_len + 6 > 32767)
    {
        hr = HRESULT_FROM_WIN32( ERROR_FILENAME_EXCED_RANGE );
        goto done;
    }
    length = path_len + exe_len + 2;
    if (!(executable = malloc( length * sizeof(WCHAR) )) ||
        !(command_line = malloc( (length + args_len + 4) * sizeof(WCHAR) )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    swprintf( executable, length, L"%s\\%s", path, relative_exe );
    swprintf( command_line, length + args_len + 4, L"\"%s\" %s%s",
              executable, arguments ? arguments : L"", args_len && !embedding ? L" " : L"" );
    if (!(directory_len = GetSystemDirectoryW( directory, ARRAY_SIZE(directory) )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto done;
    }
    if (directory_len >= ARRAY_SIZE(directory))
    {
        hr = HRESULT_FROM_WIN32( ERROR_FILENAME_EXCED_RANGE );
        goto done;
    }
    hr = launch_application_process( token, executable, command_line, directory,
                                     PROCESS_CREATION_DESKTOP_APP_BREAKAWAY_OVERRIDE, image, pid, process );
done:
    free( command_line );
    free( executable );
    return hr;
}

/* A COM server inherits the declaring application's identity but has its
 * own executable. Keep the checked image open until process creation. */
HRESULT WINAPI __wine_start_packaged_com_server( REFCLSID clsid, HANDLE *process )
{
    struct wine_package_extension com;
    struct wine_loose_package loose;
    const WCHAR *path, *member, *id;
    HANDLE token, image;
    DWORD pid;
    LONG status;
    HRESULT hr = REGDB_E_CLASSNOTREG;

    *process = NULL;
    status = wine_appx_query_current_loose( APPX_LOOSE_MATCH_SNAPSHOT, NULL, &loose );
    if (status) return wine_appx_loose_unavailable( status ) ? hr : HRESULT_FROM_WIN32( status );
    if (!wine_package_get_com_extension( loose.data, &com ) || !IsEqualGUID( clsid, &com.clsid )) goto done;
    /* Only the default command line has a known launch contract. */
    if (com.arguments)
    {
        hr = E_NOTIMPL;
        goto done;
    }
    id = wine_package_string( loose.data, com.application_id );
    member = wine_package_string( loose.data, com.executable );
    path = wine_package_string( loose.data, loose.data->path );
    if (!wine_package_valid_executable( member ) || wcschr( path, '"' ))
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        goto done;
    }
    if (FAILED(hr = create_loose_activation_token( &loose, id, path, member, clsid, &token, &image ))) goto done;
    hr = launch_package_member( token, image, path, member, L"-Embedding", TRUE, &pid, process );
    CloseHandle( image );
    CloseHandle( token );
done:
    HeapFree( GetProcessHeap(), 0, loose.data );
    return hr;
}

static HRESULT activate_application( const WCHAR *app_id, const WCHAR *arguments, ACTIVATEOPTIONS options,
                                     DWORD *pid, const WCHAR *expected_loose_package )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    const WCHAR *relative_id, *path, *relative_exe;
    struct wine_loose_package loose;
    struct wine_package_data *data;
    struct wine_package_graph *graph = NULL;
    DWORD graph_size = 0;
    HANDLE process, token = NULL, image = NULL;
    unsigned int i;
    HRESULT hr;
    LONG status;

    TRACE( "app_id %s, arguments %s, options %#x, pid %p, expected loose package %s.\n",
           debugstr_w(app_id), debugstr_w(arguments), options, pid, debugstr_w(expected_loose_package) );

    if (pid) *pid = 0;
    if (!app_id || !(relative_id = wcschr( app_id, '!' )) || relative_id == app_id ||
        relative_id - app_id > PACKAGE_FAMILY_NAME_MAX_LENGTH) return E_INVALIDARG;
    ++relative_id;
    if (!*relative_id || wcslen( relative_id ) > PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH) return E_INVALIDARG;
    if (options & (AO_DESIGNMODE | AO_PRELAUNCH))
    {
        FIXME( "Activation options %#x are not supported.\n", options );
        return E_NOTIMPL;
    }
    memcpy( family, app_id, (relative_id - app_id - 1) * sizeof(WCHAR) );
    family[relative_id - app_id - 1] = 0;
    status = wine_appx_query_current_loose( APPX_LOOSE_MATCH_FAMILY, family, &loose );
    if (!status) data = loose.data;
    else
    {
        if (expected_loose_package || !wine_appx_loose_unavailable( status )) return HRESULT_FROM_WIN32( status );
        if (FAILED(hr = read_activation_graph( family, full_name, &data, &graph, &graph_size ))) return hr;
    }
    hr = E_APPLICATION_NOT_REGISTERED;
    if (expected_loose_package && wcscmp( loose.name, expected_loose_package )) goto done;
    if (wine_package_is_framework( data )) goto done;
    for (i = 0; i < data->application_count; ++i)
        if (!wcsicmp( relative_id, wine_package_string( data, data->applications[i].id ) )) break;
    hr = E_APPLICATION_NOT_REGISTERED;
    if (i == data->application_count) goto done;
    if (wcscmp( wine_package_string( data, data->applications[i].entry_point ), L"Windows.FullTrustApplication" ))
    {
        hr = E_NOTIMPL;
        goto done;
    }
    relative_exe = wine_package_string( data, data->applications[i].executable );
    path = wine_package_string( data, data->path );
    if (!wine_package_valid_executable( relative_exe ) || wcschr( path, '"' ))
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        goto done;
    }
    if (expected_loose_package)
    {
        /* Verify the same receipt and file identity as launch, then discard the unused token. */
        hr = create_loose_activation_token( &loose, relative_id, path, relative_exe, NULL, &token, &image );
        goto done;
    }
    if (loose.data) hr = create_loose_activation_token( &loose, relative_id, path, relative_exe, NULL, &token, &image );
    else hr = create_package_token( full_name, relative_id, path, graph, graph_size, &token );
    if (FAILED(hr)) goto done;
    hr = launch_package_member( token, image, path, relative_exe, arguments, FALSE, pid, &process );
    if (process) CloseHandle( process );
done:
    if (image) CloseHandle( image );
    if (token) CloseHandle( token );
    HeapFree( GetProcessHeap(), 0, data );
    HeapFree( GetProcessHeap(), 0, graph );
    return hr;
}

HRESULT WINAPI __wine_check_loose_package_activation( const WCHAR *app_id, const WCHAR *full_name )
{
    if (!full_name || !*full_name) return E_INVALIDARG;
    return activate_application( app_id, NULL, AO_NONE, NULL, full_name );
}

static HRESULT WINAPI manager_ActivateApplication( IApplicationActivationManager *iface, const WCHAR *app_id,
                                                  const WCHAR *arguments, ACTIVATEOPTIONS options, DWORD *pid )
{
    if (!pid) return E_POINTER;
    return activate_application( app_id, arguments, options, pid, NULL );
}

static HRESULT WINAPI manager_ActivateForFile( IApplicationActivationManager *iface, const WCHAR *app_id,
                                              IShellItemArray *items, const WCHAR *verb, DWORD *pid )
{
    FIXME( "iface %p, app_id %s, items %p, verb %s, pid %p stub.\n",
           iface, debugstr_w(app_id), items, debugstr_w(verb), pid );
    if (pid) *pid = 0;
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_ActivateForProtocol( IApplicationActivationManager *iface, const WCHAR *app_id,
                                                  IShellItemArray *items, DWORD *pid )
{
    FIXME( "iface %p, app_id %s, items %p, pid %p stub.\n", iface, debugstr_w(app_id), items, pid );
    if (pid) *pid = 0;
    return E_NOTIMPL;
}

static const IApplicationActivationManagerVtbl manager_vtbl =
{
    manager_QueryInterface,
    manager_AddRef,
    manager_Release,
    manager_ActivateApplication,
    manager_ActivateForFile,
    manager_ActivateForProtocol,
};

HRESULT WINAPI ApplicationActivationManager_Constructor( IUnknown *outer, REFIID iid, void **out )
{
    struct application_activation_manager *impl;
    HRESULT hr;

    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!(impl = malloc( sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IApplicationActivationManager_iface.lpVtbl = &manager_vtbl;
    impl->ref = 1;
    hr = IApplicationActivationManager_QueryInterface( &impl->IApplicationActivationManager_iface, iid, out );
    IApplicationActivationManager_Release( &impl->IApplicationActivationManager_iface );
    return hr;
}
