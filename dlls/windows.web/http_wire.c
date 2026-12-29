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
#include "winnt.h"
#include "winbase.h"
#include "winerror.h"
#include "http_wire.h"

struct http_wire_body
{
    HINTERNET connection, request;
    HANDLE ready, closed, cancel, available;
    BOOL callback_bound;
    DWORD timeout, limit, size, capacity;
    BYTE *data;
    LONG complete;
    HRESULT result;
    DWORD notification, error, length;
};

static void CALLBACK wire_callback( HINTERNET handle, DWORD_PTR context, DWORD status, void *data, DWORD length )
{
    struct http_wire_body *wait = (struct http_wire_body *)context;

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

static HRESULT wire_wait( struct http_wire_body *body, HANDLE cancel, DWORD notification )
{
    HANDLE handles[] = {cancel, body->cancel, body->ready};
    DWORD state = WaitForMultipleObjects( ARRAY_SIZE(handles), handles, FALSE, body->timeout );

    if (state == WAIT_OBJECT_0 || state == WAIT_OBJECT_0 + 1) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (state == WAIT_TIMEOUT) return HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT);
    if (state == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
    if (state != WAIT_OBJECT_0 + 2) return E_UNEXPECTED;
    if (body->notification == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) return HRESULT_FROM_WIN32(body->error);
    return body->notification == notification ? S_OK : E_UNEXPECTED;
}

static void finish_request( struct http_wire_body *body )
{
    if (body->request)
    {
        WinHttpCloseHandle( body->request );
        /* WinHTTP may still be writing into data after cancellation. */
        if (body->callback_bound) WaitForSingleObject( body->closed, INFINITE );
        body->request = NULL;
    }
    if (body->connection) WinHttpCloseHandle( body->connection );
    body->connection = NULL;
}

void http_wire_body_cancel( struct http_wire_body *body )
{
    SetEvent( body->cancel );
}

void http_wire_body_destroy( struct http_wire_body *body )
{
    if (!body) return;
    finish_request( body );
    if (body->closed) CloseHandle( body->closed );
    if (body->ready) CloseHandle( body->ready );
    if (body->cancel) CloseHandle( body->cancel );
    if (body->available) CloseHandle( body->available );
    free( body->data );
    free( body );
}

void http_wire_response_clear( struct http_wire_response *response )
{
    free( response->reason );
    free( response->version );
    free( response->headers );
    http_wire_body_destroy( response->body );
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
#define AWAIT_WINHTTP(notification) do { if (FAILED(hr = wire_wait( body, cancel, notification ))) goto done; } while (0)

/* One worker may move or extend the cache. A completed cache is immutable,
 * so length queries never have to wait for a pending network read. */
BOOL http_wire_get_buffer( struct http_wire_body *body, const BYTE **data, UINT32 *size )
{
    if (!ReadAcquire( &body->complete )) return FALSE;
    *data = body->data;
    *size = body->size;
    return TRUE;
}

static HRESULT receive_body( struct http_wire_body *body, HANDLE cancel )
{
    DWORD amount, capacity;
    BYTE *data;
    HRESULT hr;

    CHECK_WINHTTP( WinHttpQueryDataAvailable( body->request, NULL ) );
    AWAIT_WINHTTP( WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE );
    if (body->length)
    {
        if (body->size == body->limit) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        amount = min( body->length, min( 16384, body->limit - body->size ) );
        if (body->size + amount > body->capacity)
        {
            capacity = min( body->limit, max( body->size + amount, max( 16384, (UINT64)body->capacity * 2 ) ) );
            if (!(data = realloc( body->data, capacity ))) return E_OUTOFMEMORY;
            body->data = data;
            body->capacity = capacity;
        }
        CHECK_WINHTTP( WinHttpReadData( body->request, body->data + body->size, amount, NULL ) );
        AWAIT_WINHTTP( WINHTTP_CALLBACK_STATUS_READ_COMPLETE );
        if (body->length > amount) return E_UNEXPECTED;
        body->size += body->length;
    }
    if (!body->length) InterlockedExchange( &body->complete, TRUE );
    return S_OK;

done:
    return hr;
}

/* A NULL output drains the entire body into the cache. Each input stream
 * has its own offset, and partial reads need only one available byte. */
HRESULT http_wire_read( struct http_wire_body *body, HANDLE cancel, UINT32 offset, BYTE *data, UINT32 count,
                        BOOL partial, UINT32 *read )
{
    HANDLE handles[] = {cancel, body->cancel, body->available};
    UINT64 target = (UINT64)offset + (partial && count ? 1 : count);
    DWORD state;
    HRESULT hr;

    state = WaitForMultipleObjects( ARRAY_SIZE(handles), handles, FALSE, INFINITE );
    if (state == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
    if (state != WAIT_OBJECT_0 + 2) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    while (SUCCEEDED(body->result) && !body->complete && (!data || body->size < target))
        body->result = receive_body( body, cancel );
    if (FAILED(hr = body->result) || body->complete) finish_request( body );
    if (SUCCEEDED(hr) && data)
    {
        *read = offset < body->size ? min( count, body->size - offset ) : 0;
        if (*read) memcpy( data, body->data + offset, *read );
    }
    SetEvent( body->available );
    return hr;
}

HRESULT http_wire_buffer( struct http_wire_body *body, HANDLE cancel, const BYTE **data, UINT32 *size )
{
    HRESULT hr;

    if (http_wire_get_buffer( body, data, size )) return S_OK;
    if (FAILED(hr = http_wire_read( body, cancel, 0, NULL, 0, FALSE, NULL ))) return hr;
    return http_wire_get_buffer( body, data, size ) ? S_OK : E_UNEXPECTED;
}

HRESULT http_wire_send( HINTERNET session, const struct http_wire_request *input,
        const struct http_wire_options *options, struct http_wire_response *response )
{
    struct http_wire_body *body;
    HINTERNET request;
    HANDLE cancel;
    URL_COMPONENTS parts = {0};
    WCHAR *host = NULL, *path = NULL, *encoding = NULL;
    DWORD disable, size;
    UINT32 length;
    DWORD_PTR context;
    const BYTE *data;
    HRESULT hr;

    if (!response) return E_POINTER;
    memset( response, 0, sizeof(*response) );
    if (!session || !input || !valid_method( input->method ) || !input->url ||
        (input->body_size && !input->body) || !options || !options->timeout || options->timeout > INT_MAX ||
        !options->body_limit || options->body_limit > MAXDWORD || !options->cancel)
        return E_INVALIDARG;
    if (WaitForSingleObject( options->cancel, 0 ) == WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (!(body = calloc( 1, sizeof(*body) ))) return E_OUTOFMEMORY;
    response->body = body;
    body->timeout = options->timeout;
    body->limit = options->body_limit;
    context = (DWORD_PTR)body;
    cancel = options->cancel;
    if (FAILED(hr = split_url( input->url, &parts, &host, &path ))) goto done;

    CHECK_WINHTTP( body->ready = CreateEventW( NULL, FALSE, FALSE, NULL ) );
    CHECK_WINHTTP( body->closed = CreateEventW( NULL, TRUE, FALSE, NULL ) );
    CHECK_WINHTTP( body->cancel = CreateEventW( NULL, TRUE, FALSE, NULL ) );
    CHECK_WINHTTP( body->available = CreateEventW( NULL, FALSE, TRUE, NULL ) );
    CHECK_WINHTTP( body->connection = WinHttpConnect( session, host, parts.nPort, 0 ) );
    CHECK_WINHTTP( request = body->request = WinHttpOpenRequest( body->connection, input->method, path, options->version, NULL, NULL,
            parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 ) );
    CHECK_WINHTTP( WinHttpSetTimeouts( request, options->timeout, options->timeout, options->timeout, options->timeout ) );
    if (WinHttpSetStatusCallback( request, wire_callback,
            WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0 ) == WINHTTP_INVALID_STATUS_CALLBACK)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto done;
    }
    CHECK_WINHTTP( WinHttpSetOption( request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context) ) );
    body->callback_bound = TRUE;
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

    if (!options->headers_only && FAILED(hr = http_wire_buffer( body, cancel, &data, &length ))) goto done;
    if (encoding && (!wcsicmp( encoding, L"gzip" ) || !wcsicmp( encoding, L"deflate" )))
        response->decompressed = TRUE;
    hr = S_OK;

done:
    free( path );
    free( host );
    free( encoding );
    if (FAILED(hr)) http_wire_response_clear( response );
    return hr;
}

#undef CHECK_WINHTTP
#undef AWAIT_WINHTTP
