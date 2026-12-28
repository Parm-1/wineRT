/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_WINDOWS_WEB_HTTP_WIRE_H
#define __WINE_WINDOWS_WEB_HTTP_WIRE_H

#include "winhttp.h"

struct http_wire_request
{
    const WCHAR *method, *url;
    const WCHAR *headers; /* Validated CRLF-delimited header lines. */
    const BYTE *body;
    DWORD body_size;
};

struct http_wire_options
{
    BOOL redirect, decompression, cookies;
    const WCHAR *version;
    DWORD timeout;
    SIZE_T body_limit;
    HANDLE cancel;
};

struct http_wire_response
{
    DWORD status;
    WCHAR *reason, *version, *headers;
    BYTE *body;
    SIZE_T body_size;
    BOOL decompressed;
};

/* Inputs remain owned by the caller until the final WinHTTP callback retires. */
HRESULT http_wire_send( HINTERNET session, const struct http_wire_request *input,
        const struct http_wire_options *options, struct http_wire_response *response );
void http_wire_response_clear( struct http_wire_response *response );

#endif
