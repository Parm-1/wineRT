/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_WINDOWS_WEB_HTTP_REQUEST_WIRE_H
#define __WINE_WINDOWS_WEB_HTTP_REQUEST_WIRE_H

#include "http_private.h"
#include "http_wire.h"

struct http_request_data
{
    struct http_wire_request wire;
    HSTRING method, uri;
    WCHAR *headers;
    BYTE *body;
};

/* May wait for content completion. Run on an initialized MTA worker,
 * with a request resolved in that apartment. */
HRESULT http_request_capture( IHttpRequestMessage *request, HANDLE cancel, DWORD timeout, DWORD body_limit,
                              struct http_request_data *out );
void http_request_data_clear( struct http_request_data *data );

#endif
