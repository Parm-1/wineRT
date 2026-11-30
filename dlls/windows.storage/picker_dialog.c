/*
 * Windows Storage Pickers desktop dialog backend
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "shlobj.h"
#include "shobjidl.h"
#include "picker_dialog.h"

#define WM_PICKER_CANCEL (WM_APP + 1)

static const CLSID picker_dialog_clsid = {0xc0b4e2f3,0xba21,0x4773,{0x8d,0xba,0x33,0x5e,0xc9,0x46,0xeb,0x8b}};
static const IID picker_dialog_iid = {0x84bccd23,0x5fde,0x4cdb,{0xae,0xa4,0xaf,0x64,0xb8,0x3d,0x78,0xab}};
static const IID picker_shell_item_iid = {0x43826d1e,0xe718,0x42ee,{0xbc,0x55,0xa1,0xe2,0x61,0xc3,0x7b,0xfe}};

static LRESULT CALLBACK picker_control_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_PICKER_CANCEL)
    {
        IFileSaveDialog *dialog = (IFileSaveDialog *)GetWindowLongPtrW( hwnd, GWLP_USERDATA );

        if (dialog) IFileSaveDialog_Close( dialog, E_ABORT );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static void CALLBACK picker_cancel_callback( TP_CALLBACK_INSTANCE *instance, void *context,
                                             TP_WAIT *wait, TP_WAIT_RESULT result )
{
    if (result == WAIT_OBJECT_0) PostMessageW( context, WM_PICKER_CANCEL, 0, 0 );
}

static BOOL valid_owner( HWND hwnd )
{
    DWORD pid;

    return GetWindowThreadProcessId( hwnd, &pid ) && pid == GetCurrentProcessId();
}

HRESULT picker_dialog_show( const struct picker_dialog_request *request, HANDLE cancel, WCHAR **path )
{
    IFileSaveDialog *dialog = NULL;
    IShellItem *folder = NULL, *selection = NULL;
    FILEOPENDIALOGOPTIONS options;
    HWND control = NULL;
    TP_WAIT *cancel_wait = NULL;
    HRESULT hr;

    *path = NULL;
    if (!request->filter_count || !request->filters) return E_INVALIDARG;
    if (!valid_owner( request->owner )) return HRESULT_FROM_WIN32( ERROR_INVALID_WINDOW_HANDLE );
    if (cancel && WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0) return E_ABORT;

    if (FAILED(hr = CoCreateInstance( &picker_dialog_clsid, NULL, CLSCTX_INPROC_SERVER,
                                       &picker_dialog_iid, (void **)&dialog )) ||
        FAILED(hr = IFileSaveDialog_GetOptions( dialog, &options )) ||
        FAILED(hr = IFileSaveDialog_SetOptions( dialog, options | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST )) ||
        FAILED(hr = IFileSaveDialog_SetFileTypes( dialog, request->filter_count, request->filters )) ||
        FAILED(hr = IFileSaveDialog_SetFileTypeIndex( dialog, 1 ))) goto done;

    if ((request->name && FAILED(hr = IFileSaveDialog_SetFileName( dialog, request->name ))) ||
        (request->button_text && FAILED(hr = IFileSaveDialog_SetOkButtonLabel( dialog, request->button_text ))) ||
        (request->extension && FAILED(hr = IFileSaveDialog_SetDefaultExtension( dialog, request->extension ))))
        goto done;
    if (request->folder && (FAILED(hr = SHCreateItemFromParsingName( request->folder, NULL,
                                                                   &picker_shell_item_iid, (void **)&folder )) ||
                            FAILED(hr = IFileSaveDialog_SetDefaultFolder( dialog, folder ))))
        goto done;

    if (cancel)
    {
        if (!(control = CreateWindowExW( 0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL )))
        {
            hr = HRESULT_FROM_WIN32( GetLastError() );
            goto done;
        }
        SetWindowLongPtrW( control, GWLP_USERDATA, (LONG_PTR)dialog );
        SetLastError( 0 );
        if (!SetWindowLongPtrW( control, GWLP_WNDPROC, (LONG_PTR)picker_control_proc ) && GetLastError())
        {
            hr = HRESULT_FROM_WIN32( GetLastError() );
            goto done;
        }
        if (!(cancel_wait = CreateThreadpoolWait( picker_cancel_callback, control, NULL )))
        {
            hr = HRESULT_FROM_WIN32( GetLastError() );
            goto done;
        }
        SetThreadpoolWait( cancel_wait, cancel, NULL );
        if (WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0)
        {
            hr = E_ABORT;
            goto done;
        }
    }

    if (!valid_owner( request->owner ))
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_WINDOW_HANDLE );
        goto done;
    }
    hr = IFileSaveDialog_Show( dialog, request->owner );
    if (cancel && WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0) hr = E_ABORT;
    if (SUCCEEDED(hr) && SUCCEEDED(hr = IFileSaveDialog_GetResult( dialog, &selection )))
        hr = IShellItem_GetDisplayName( selection, SIGDN_FILESYSPATH, path );

done:
    if (cancel_wait)
    {
        SetThreadpoolWait( cancel_wait, NULL, NULL );
        WaitForThreadpoolWaitCallbacks( cancel_wait, TRUE );
        CloseThreadpoolWait( cancel_wait );
    }
    if (control) DestroyWindow( control );
    if (selection) IShellItem_Release( selection );
    if (folder) IShellItem_Release( folder );
    if (dialog) IFileSaveDialog_Release( dialog );
    return hr;
}
