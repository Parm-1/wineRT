/*
 * Windows Storage Pickers desktop dialog backend
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

struct picker_dialog_request
{
    HWND owner;
    const WCHAR *name;
    const WCHAR *folder;
    const WCHAR *extension;
    const COMDLG_FILTERSPEC *filters;
    UINT filter_count;
    const WCHAR *button_text;
};

/* Call on an STA with a stable request and an optional manual-reset cancellation event.
 * On S_OK the caller owns a CoTaskMemFree path; this function never creates the file.
 * A dialog dismissal returns HRESULT_FROM_WIN32(ERROR_CANCELLED); operation cancellation returns E_ABORT. */
HRESULT picker_dialog_show( const struct picker_dialog_request *request, HANDLE cancel, WCHAR **path );
