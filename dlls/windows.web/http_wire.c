/*
 * WinHTTP transport for WinRT HTTP filter workers.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <stdarg.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "http_wire.h"

struct http_wire_wait
{
    HANDLE ready, closed;
    DWORD notification, error, length;
};

static void CALLBACK wire_callback( HINTERNET handle, DWORD_PTR context, DWORD status, void *data, DWORD length )
{
    struct http_wire_wait *wait = (struct http_wire_wait *)context;

    if (!wait) return;
    switch (status)
    {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        SetEvent( wait->closed );
        return;
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
        wait->length = *(DWORD *)data;
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        wait->length = length;
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        wait->error = ((WINHTTP_ASYNC_RESULT *)data)->dwError;
        break;
    default:
        return;
    }
    wait->notification = status;
    SetEvent( wait->ready );
}

static HRESULT wire_wait( struct http_wire_wait *wait, const struct http_wire_options *options, DWORD notification )
{
    HANDLE handles[] = {options->cancel, wait->ready};
    DWORD state = WaitForMultipleObjects( sizeof(handles) / sizeof(handles[0]), handles, FALSE, options->timeout );

    if (state == WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (state == WAIT_TIMEOUT) return HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT);
    if (state == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
    if (state != WAIT_OBJECT_0 + 1) return E_UNEXPECTED;
    if (wait->notification == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
        return HRESULT_FROM_WIN32(wait->error);
    return wait->notification == notification ? S_OK : E_UNEXPECTED;
}

void http_wire_response_clear( struct http_wire_response *response )
{
    free( response->reason );
    free( response->version );
    free( response->headers );
    free( response->body );
    memset( response, 0, sizeof(*response) );
}

static BOOL valid_method( const WCHAR *method )
{
    const WCHAR *p = method;

    if (!p || !*p) return FALSE;
    for (; *p; ++p)
    {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= '0' && *p <= '9') || wcschr( L"!#$%&'*+-.^_`|~", *p )) continue;
        return FALSE;
    }
    return TRUE;
}

static HRESULT query_string( HINTERNET request, DWORD query, WCHAR **out )
{
    DWORD length = 0, err;
    WCHAR *buf;

    *out = NULL;
    if (WinHttpQueryHeaders( request, query, NULL, NULL, &length, NULL )) return E_UNEXPECTED;
    err = GetLastError();
    if (err == ERROR_WINHTTP_HEADER_NOT_FOUND &&
        (query == WINHTTP_QUERY_STATUS_TEXT || query == WINHTTP_QUERY_CONTENT_ENCODING)) return S_OK;
    if (err != ERROR_INSUFFICIENT_BUFFER || length < sizeof(WCHAR) || length % sizeof(WCHAR))
        return HRESULT_FROM_WIN32(err);
    if (!(buf = malloc( length ))) return E_OUTOFMEMORY;
    if (!WinHttpQueryHeaders( request, query, NULL, buf, &length, NULL ))
    {
        err = GetLastError();
        free( buf );
        return HRESULT_FROM_WIN32(err);
    }
    *out = buf;
    return S_OK;
}

static HRESULT split_url( const WCHAR *url, URL_COMPONENTS *parts, WCHAR **host, WCHAR **path )
{
    SIZE_T host_length, path_length, extra_length, offset;

    parts->dwStructSize = sizeof(*parts);
    parts->dwHostNameLength = parts->dwUrlPathLength = parts->dwExtraInfoLength = -1;
    parts->dwUserNameLength = parts->dwPasswordLength = -1;
    if (!WinHttpCrackUrl( url, 0, 0, parts )) return HRESULT_FROM_WIN32(GetLastError());
    if ((parts->nScheme != INTERNET_SCHEME_HTTP && parts->nScheme != INTERNET_SCHEME_HTTPS) ||
        !parts->dwHostNameLength || parts->dwUserNameLength || parts->dwPasswordLength) return E_INVALIDARG;

    host_length = parts->dwHostNameLength;
    path_length = parts->dwUrlPathLength;
    extra_length = parts->dwExtraInfoLength;
    for (offset = 0; offset < extra_length; ++offset)
        if (parts->lpszExtraInfo[offset] == '#') break;
    extra_length = offset;
    if (extra_length > SIZE_MAX / sizeof(WCHAR) - 2 ||
        path_length > SIZE_MAX / sizeof(WCHAR) - extra_length - 2 ||
        host_length >= SIZE_MAX / sizeof(WCHAR)) return E_OUTOFMEMORY;
    if (!(*host = calloc( host_length + 1, sizeof(WCHAR) )) ||
        !(*path = calloc( path_length + extra_length + 2, sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( *host, parts->lpszHostName, host_length * sizeof(WCHAR) );
    if (path_length) memcpy( *path, parts->lpszUrlPath, path_length * sizeof(WCHAR) );
    else (*path)[path_length++] = '/';
    if (extra_length) memcpy( *path + path_length, parts->lpszExtraInfo, extra_length * sizeof(WCHAR) );
    return S_OK;
}

#define CHECK_WINHTTP(call) do { if (!(call)) { hr = HRESULT_FROM_WIN32(GetLastError()); goto done; } } while (0)
#define AWAIT_WINHTTP(notification) do { if (FAILED(hr = wire_wait( &wait, options, notification ))) goto done; } while (0)

HRESULT http_wire_send( HINTERNET session, const struct http_wire_request *input,
        const struct http_wire_options *options, struct http_wire_response *response )
{
    struct http_wire_wait wait = {0};
    HINTERNET connection = NULL, request = NULL;
    URL_COMPONENTS parts = {0};
    WCHAR *host = NULL, *path = NULL, *encoding = NULL;
    DWORD disable, size, amount, reserve = 0;
    DWORD_PTR context = (DWORD_PTR)&wait;
    BOOL callback_bound = FALSE;
    HRESULT hr;

    if (!response) return E_POINTER;
    memset( response, 0, sizeof(*response) );
    if (!session || !input || !valid_method( input->method ) || !input->url ||
        (input->body_size && !input->body) || !options || !options->timeout || options->timeout > INT_MAX ||
        !options->body_limit || options->body_limit > MAXDWORD || !options->cancel)
        return E_INVALIDARG;
    if (WaitForSingleObject( options->cancel, 0 ) == WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (FAILED(hr = split_url( input->url, &parts, &host, &path ))) goto done;

    CHECK_WINHTTP( wait.ready = CreateEventW( NULL, FALSE, FALSE, NULL ) );
    CHECK_WINHTTP( wait.closed = CreateEventW( NULL, TRUE, FALSE, NULL ) );
    CHECK_WINHTTP( connection = WinHttpConnect( session, host, parts.nPort, 0 ) );
    CHECK_WINHTTP( request = WinHttpOpenRequest( connection, input->method, path, options->version, NULL, NULL,
            parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 ) );
    CHECK_WINHTTP( WinHttpSetTimeouts( request, options->timeout, options->timeout, options->timeout, options->timeout ) );
    if (WinHttpSetStatusCallback( request, wire_callback,
            WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0 ) == WINHTTP_INVALID_STATUS_CALLBACK)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto done;
    }
    CHECK_WINHTTP( WinHttpSetOption( request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context) ) );
    callback_bound = TRUE;
    disable = (options->cookies ? 0 : WINHTTP_DISABLE_COOKIES) | (options->redirect ? 0 : WINHTTP_DISABLE_REDIRECTS);
    if (disable) CHECK_WINHTTP( WinHttpSetOption( request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable) ) );
    if (options->decompression)
    {
        DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
        CHECK_WINHTTP( WinHttpSetOption( request, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression) ) );
    }
    if (WaitForSingleObject( options->cancel, 0 ) == WAIT_OBJECT_0)
    {
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        goto done;
    }

    CHECK_WINHTTP( WinHttpSendRequest( request, input->headers, input->headers ? -1 : 0,
            (void *)input->body, input->body_size, input->body_size, context ) );
    AWAIT_WINHTTP( WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE );
    CHECK_WINHTTP( WinHttpReceiveResponse( request, NULL ) );
    AWAIT_WINHTTP( WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE );
    size = sizeof(response->status);
    CHECK_WINHTTP( WinHttpQueryHeaders( request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            NULL, &response->status, &size, NULL ) );
    if (FAILED(hr = query_string( request, WINHTTP_QUERY_STATUS_TEXT, &response->reason )) ||
        FAILED(hr = query_string( request, WINHTTP_QUERY_VERSION, &response->version )) ||
        FAILED(hr = query_string( request, WINHTTP_QUERY_RAW_HEADERS_CRLF, &response->headers ))) goto done;
    if (options->decompression && FAILED(hr = query_string( request, WINHTTP_QUERY_CONTENT_ENCODING, &encoding )))
        goto done;

    for (;;)
    {
        CHECK_WINHTTP( WinHttpQueryDataAvailable( request, NULL ) );
        AWAIT_WINHTTP( WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE );
        if (!wait.length) break;
        if (response->body_size >= options->body_limit)
        {
            hr = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
            goto done;
        }
        amount = min( wait.length, min( 16384, options->body_limit - response->body_size ) );
        if (response->body_size + amount > reserve)
        {
            BYTE *buffer;

            reserve = min( options->body_limit,
                    max( response->body_size + amount, max( 16384, (UINT64)reserve * 2 ) ) );
            if (!(buffer = realloc( response->body, reserve )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            response->body = buffer;
        }
        CHECK_WINHTTP( WinHttpReadData( request, response->body + response->body_size, amount, NULL ) );
        AWAIT_WINHTTP( WINHTTP_CALLBACK_STATUS_READ_COMPLETE );
        if (wait.length > amount)
        {
            hr = E_UNEXPECTED;
            goto done;
        }
        if (!wait.length) break;
        response->body_size += wait.length;
    }
    if (response->body_size && encoding && (!wcsicmp( encoding, L"gzip" ) || !wcsicmp( encoding, L"deflate" )))
        response->decompressed = TRUE;
    hr = S_OK;

done:
    if (request)
    {
        WinHttpCloseHandle( request );
        /* Closing is the last callback; it owns the wait state and read buffer until then. */
        if (callback_bound) WaitForSingleObject( wait.closed, INFINITE );
    }
    if (connection) WinHttpCloseHandle( connection );
    if (wait.closed) CloseHandle( wait.closed );
    if (wait.ready) CloseHandle( wait.ready );
    free( path );
    free( host );
    free( encoding );
    if (FAILED(hr)) http_wire_response_clear( response );
    return hr;
}

#undef CHECK_WINHTTP
#undef AWAIT_WINHTTP
