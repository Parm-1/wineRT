/*
 * Windows Storage Pickers asynchronous save operation
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include <stdlib.h>

#include "private.h"
#include "shobjidl.h"
#include "picker_dialog.h"

struct picker_params
{
    IUnknown IUnknown_iface;
    LONG ref;
    struct picker_dialog_request request;
    COMDLG_FILTERSPEC *filters;
    HANDLE cancel;
};

static void picker_params_destroy( struct picker_params *params )
{
    UINT i;

    for (i = 0; i < params->request.filter_count; ++i)
    {
        free( (WCHAR *)params->filters[i].pszName );
        free( (WCHAR *)params->filters[i].pszSpec );
    }
    free( params->filters );
    free( (WCHAR *)params->request.name );
    free( (WCHAR *)params->request.folder );
    free( (WCHAR *)params->request.extension );
    free( (WCHAR *)params->request.button_text );
    if (params->cancel) CloseHandle( params->cancel );
    free( params );
}

DEFINE_ASYNC_PARAMS( picker_params )

static HRESULT picker_execute( IUnknown *invoker, IUnknown *param, PROPVARIANT *selection, BOOL async )
{
    struct picker_params *params = picker_params_from_IUnknown( param );
    WCHAR *path = NULL;
    HRESULT hr;

    if (!async) return STATUS_PENDING;
    if (FAILED(hr = CoInitializeEx( NULL, COINIT_APARTMENTTHREADED ))) return hr;
    hr = picker_dialog_show( &params->request, params->cancel, &path );
    CoUninitialize();
    if (hr == HRESULT_FROM_WIN32( ERROR_CANCELLED )) return S_OK;
    if (SUCCEEDED(hr))
    {
        selection->vt = VT_LPWSTR;
        selection->pwszVal = path;
    }
    else CoTaskMemFree( path );
    return hr;
}

static HRESULT picker_commit( const PROPVARIANT *selection, PROPVARIANT *result )
{
    IStorageFile *file;
    HSTRING name;
    HANDLE handle;
    HRESULT hr;

    if (selection->vt == VT_EMPTY) return S_OK;
    if (selection->vt != VT_LPWSTR || !selection->pwszVal) return E_UNEXPECTED;
    if (FAILED(hr = WindowsCreateString( selection->pwszVal, wcslen( selection->pwszVal ), &name ))) return hr;
    handle = CreateFileW( selection->pwszVal, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (handle == INVALID_HANDLE_VALUE) hr = HRESULT_FROM_WIN32( GetLastError() );
    else
    {
        CloseHandle( handle );
        if (SUCCEEDED(hr = storage_file_create( name, &file )))
        {
            result->vt = VT_UNKNOWN;
            result->punkVal = (IUnknown *)file;
        }
    }
    WindowsDeleteString( name );
    return hr;
}

HRESULT picker_operation_create( const struct picker_dialog_request *request, IAsyncOperation_StorageFile **out )
{
    struct picker_params *params;
    HRESULT hr = E_OUTOFMEMORY;
    UINT i;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!request || !request->filter_count || !request->filters) return E_INVALIDARG;
    for (i = 0; i < request->filter_count; ++i)
        if (!request->filters[i].pszName || !request->filters[i].pszSpec) return E_INVALIDARG;

    if (!(params = picker_params_alloc())) return E_OUTOFMEMORY;
    params->request.owner = request->owner;
    if (!(params->filters = calloc( request->filter_count, sizeof(*params->filters) ))) goto done;
    params->request.filters = params->filters;
    params->request.filter_count = request->filter_count;
    if ((request->name && !(params->request.name = wcsdup( request->name ))) ||
        (request->folder && !(params->request.folder = wcsdup( request->folder ))) ||
        (request->extension && !(params->request.extension = wcsdup( request->extension ))) ||
        (request->button_text && !(params->request.button_text = wcsdup( request->button_text )))) goto done;
    for (i = 0; i < request->filter_count; ++i)
    {
        if (!(params->filters[i].pszName = wcsdup( request->filters[i].pszName )) ||
            !(params->filters[i].pszSpec = wcsdup( request->filters[i].pszSpec ))) goto done;
    }
    if (!(params->cancel = CreateEventW( NULL, TRUE, FALSE, NULL )))
        hr = HRESULT_FROM_WIN32( GetLastError() );
    else
        hr = async_operation_picker_create( &params->IUnknown_iface, picker_execute, params->cancel, picker_commit, out );

done:
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}
