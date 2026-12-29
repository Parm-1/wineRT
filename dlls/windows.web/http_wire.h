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
    BOOL redirect, decompression, cookies, headers_only;
    const WCHAR *version;
    DWORD timeout;
    SIZE_T body_limit;
    HANDLE cancel;
};

struct http_wire_response
{
    DWORD status;
    WCHAR *reason, *version, *headers;
    struct http_wire_body *body;
    BOOL decompressed;
};

/* A successful send owns the body until the response is cleared or it is
 * transferred to the content object. Only completed bytes are published. */
void http_wire_body_destroy( struct http_wire_body *body );
void http_wire_body_cancel( struct http_wire_body *body );
BOOL http_wire_get_buffer( struct http_wire_body *body, const BYTE **data, UINT32 *size );
HRESULT http_wire_read( struct http_wire_body *body, HANDLE cancel, UINT32 offset, BYTE *data, UINT32 count,
                        BOOL partial, UINT32 *read );
HRESULT http_wire_buffer( struct http_wire_body *body, HANDLE cancel, const BYTE **data, UINT32 *size );
HRESULT http_wire_send( HINTERNET session, const struct http_wire_request *input,
        const struct http_wire_options *options, struct http_wire_response *response );
void http_wire_response_clear( struct http_wire_response *response );

#endif
