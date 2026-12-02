/*
 * Capture a WinRT HTTP request for the asynchronous WinHTTP worker.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define WIDL_using_Windows_Storage_Streams
#include "http_request_wire.h"
#include "initguid.h"
#include "robuffer.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct header_block
{
    WCHAR *text;
    SIZE_T length, capacity;
    UINT32 body_length;
    BOOL got_body_length;
};

static BOOL field_char( WCHAR ch )
{
    return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= 'a' && ch <= 'z') || (ch && wcschr( L"!#$%&'*+-.^_`|~", ch ));
}

static HRESULT append_header( struct header_block *block, HSTRING name, HSTRING value )
{
    UINT32 name_length, value_length, i, length = 0;
    const WCHAR *n = WindowsGetStringRawBuffer( name, &name_length );
    const WCHAR *v = WindowsGetStringRawBuffer( value, &value_length );
    UINT64 needed;
    SIZE_T capacity;
    WCHAR *text;

    if (!name_length) return E_INVALIDARG;
    for (i = 0; i < name_length; ++i)
        if (!field_char( n[i] )) return E_INVALIDARG;
    for (i = 0; i < value_length; ++i)
        if ((v[i] < ' ' && v[i] != '\t') || v[i] == 0x7f) return E_INVALIDARG;

    /* WinHTTP frames the captured body. Do not pass contradictory framing. */
    if (name_length == 17 && !wcsnicmp( n, L"Transfer-Encoding", name_length )) return E_NOTIMPL;
    if (name_length == 14 && !wcsnicmp( n, L"Content-Length", name_length ))
    {
        if (block->got_body_length || !value_length) return E_INVALIDARG;
        for (i = 0; i < value_length; ++i)
        {
            if (v[i] < '0' || v[i] > '9' || length > (MAXDWORD - (v[i] - '0')) / 10)
                return E_INVALIDARG;
            length = length * 10 + v[i] - '0';
        }
        block->body_length = length;
        block->got_body_length = TRUE;
        return S_OK;
    }

    needed = block->length + (UINT64)name_length + value_length + 5;
    if (needed > 65536) return HRESULT_FROM_WIN32(ERROR_WINHTTP_HEADER_SIZE_OVERFLOW);
    if (needed > block->capacity)
    {
        capacity = min( 65536, max( (SIZE_T)needed, max( 256, block->capacity * 2 ) ) );
        if (!(text = realloc( block->text, capacity * sizeof(*text) ))) return E_OUTOFMEMORY;
        block->text = text;
        block->capacity = capacity;
    }
    text = block->text + block->length;
    memcpy( text, n, name_length * sizeof(*text) );
    text += name_length;
    *text++ = ':';
    *text++ = ' ';
    memcpy( text, v, value_length * sizeof(*text) );
    text += value_length;
    *text++ = '\r';
    *text++ = '\n';
    *text = 0;
    block->length = text - block->text;
    return S_OK;
}

static HRESULT capture_headers( IUnknown *headers, struct header_block *block )
{
    IIterable_IKeyValuePair_HSTRING_HSTRING *iterable;
    IIterator_IKeyValuePair_HSTRING_HSTRING *iter = NULL;
    boolean current;
    HRESULT hr;

    if (!headers) return E_UNEXPECTED;
    if (FAILED(hr = IUnknown_QueryInterface( headers, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING,
                                            (void **)&iterable ))) return hr;
    hr = IIterable_IKeyValuePair_HSTRING_HSTRING_First( iterable, &iter );
    IIterable_IKeyValuePair_HSTRING_HSTRING_Release( iterable );
    if (FAILED(hr)) return hr;
    if (!iter) return E_UNEXPECTED;

    hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( iter, &current );
    while (SUCCEEDED(hr) && current)
    {
        IKeyValuePair_HSTRING_HSTRING *pair = NULL;
        HSTRING name = NULL, value = NULL;

        if (SUCCEEDED(hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( iter, &pair )))
        {
            if (!pair) hr = E_UNEXPECTED;
            else if (SUCCEEDED(hr = IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &name )) &&
                     SUCCEEDED(hr = IKeyValuePair_HSTRING_HSTRING_get_Value( pair, &value )))
                hr = append_header( block, name, value );
        }
        WindowsDeleteString( value );
        WindowsDeleteString( name );
        if (pair) IKeyValuePair_HSTRING_HSTRING_Release( pair );
        if (SUCCEEDED(hr)) hr = IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( iter, &current );
    }
    IIterator_IKeyValuePair_HSTRING_HSTRING_Release( iter );
    return hr;
}

struct buffer_completion
{
    IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64_iface;
    LONG ref;
    HANDLE done;
};

static struct buffer_completion *completion_from_iface( IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 *iface )
{
    return CONTAINING_RECORD( iface, struct buffer_completion,
                              IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64_iface );
}

static HRESULT WINAPI completion_QueryInterface( IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 *iface,
                                                 REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IAgileObject ) &&
        !IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 )) return E_NOINTERFACE;
    IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI completion_AddRef( IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 *iface )
{
    return InterlockedIncrement( &completion_from_iface( iface )->ref );
}

static ULONG WINAPI completion_Release( IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 *iface )
{
    struct buffer_completion *completion = completion_from_iface( iface );
    ULONG ref = InterlockedDecrement( &completion->ref );

    if (!ref)
    {
        CloseHandle( completion->done );
        free( completion );
    }
    return ref;
}

static HRESULT WINAPI completion_Invoke( IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 *iface,
                                         IAsyncOperationWithProgress_IBuffer_UINT64 *op, AsyncStatus status )
{
    SetEvent( completion_from_iface( iface )->done );
    return S_OK;
}

static const IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64Vtbl completion_vtbl =
{
    completion_QueryInterface, completion_AddRef, completion_Release, completion_Invoke,
};

static HRESULT capture_body( IHttpContent *content, HANDLE cancel, DWORD timeout, DWORD limit,
                             BYTE **out, DWORD *size )
{
    IAsyncOperationWithProgress_IBuffer_UINT64 *operation = NULL;
    struct buffer_completion *completion;
    IBufferByteAccess *access = NULL;
    IAsyncInfo *info = NULL;
    IBuffer *buffer = NULL;
    HANDLE handles[2];
    DWORD state;
    UINT32 length;
    BYTE *bytes;
    HRESULT hr;

    if (WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (!(completion = calloc( 1, sizeof(*completion) ))) return E_OUTOFMEMORY;
    if (!(completion->done = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        free( completion );
        return HRESULT_FROM_WIN32(GetLastError());
    }
    completion->IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64_iface.lpVtbl = &completion_vtbl;
    completion->ref = 1;
    if (FAILED(hr = IHttpContent_ReadAsBufferAsync( content, &operation ))) goto done;
    if (!operation)
    {
        hr = E_UNEXPECTED;
        goto done;
    }
    if (FAILED(hr = IAsyncOperationWithProgress_IBuffer_UINT64_QueryInterface( operation,
            &IID_IAsyncInfo, (void **)&info ))) goto done;
    if (FAILED(hr = IAsyncOperationWithProgress_IBuffer_UINT64_put_Completed( operation,
            &completion->IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64_iface ))) goto done;

    handles[0] = cancel;
    handles[1] = completion->done;
    state = WaitForMultipleObjects( ARRAY_SIZE(handles), handles, FALSE, timeout );
    if (state != WAIT_OBJECT_0 + 1)
    {
        if (state == WAIT_OBJECT_0) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        else if (state == WAIT_TIMEOUT) hr = HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT);
        else hr = HRESULT_FROM_WIN32(GetLastError());
        IAsyncInfo_Cancel( info );
        goto done;
    }
    if (FAILED(hr = IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( operation, &buffer ))) goto done;
    if (!buffer)
    {
        hr = E_UNEXPECTED;
        goto done;
    }
    if (FAILED(hr = IBuffer_get_Length( buffer, &length ))) goto done;
    if (length > limit)
    {
        hr = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        goto done;
    }
    if (length)
    {
        if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access )) ||
            FAILED(hr = IBufferByteAccess_Buffer( access, &bytes ))) goto done;
        if (!bytes)
        {
            hr = E_UNEXPECTED;
            goto done;
        }
        if (!(*out = malloc( length )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        memcpy( *out, bytes, length );
    }
    *size = length;
    hr = S_OK;

done:
    if (access) IBufferByteAccess_Release( access );
    if (buffer) IBuffer_Release( buffer );
    if (info) IAsyncInfo_Release( info );
    if (operation) IAsyncOperationWithProgress_IBuffer_UINT64_Release( operation );
    completion_Release( &completion->IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64_iface );
    return hr;
}

void http_request_data_clear( struct http_request_data *data )
{
    WindowsDeleteString( data->method );
    WindowsDeleteString( data->uri );
    free( data->headers );
    free( data->body );
    memset( data, 0, sizeof(*data) );
}

HRESULT http_request_capture( IHttpRequestMessage *request, HANDLE cancel, DWORD timeout, DWORD body_limit,
                              struct http_request_data *out )
{
    __x_ABI_CWindows_CWeb_CHttp_CHeaders_CIHttpContentHeaderCollection *content_headers = NULL;
    IHttpRequestHeaderCollection *headers = NULL;
    IUriRuntimeClass *uri = NULL;
    IHttpContent *content = NULL;
    IHttpMethod *method = NULL;
    struct header_block block = {0};
    BOOL embedded;
    HRESULT hr;

    if (!out) return E_POINTER;
    memset( out, 0, sizeof(*out) );
    if (!request || !cancel || !timeout || !body_limit) return E_INVALIDARG;
    if (WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (FAILED(hr = IHttpRequestMessage_get_Method( request, &method )) ||
        FAILED(hr = IHttpRequestMessage_get_RequestUri( request, &uri ))) goto done;
    if (!method || !uri)
    {
        hr = E_INVALIDARG;
        goto done;
    }
    if (FAILED(hr = IHttpMethod_get_Method( method, &out->method )) ||
        FAILED(hr = IUriRuntimeClass_get_AbsoluteUri( uri, &out->uri ))) goto done;
    if (FAILED(hr = WindowsStringHasEmbeddedNull( out->method, &embedded )) || embedded ||
        FAILED(hr = WindowsStringHasEmbeddedNull( out->uri, &embedded )) || embedded ||
        WindowsIsStringEmpty( out->method ) || WindowsIsStringEmpty( out->uri ))
    {
        if (SUCCEEDED(hr)) hr = E_INVALIDARG;
        goto done;
    }
    if (FAILED(hr = IHttpRequestMessage_get_Headers( request, &headers )) ||
        FAILED(hr = capture_headers( (IUnknown *)headers, &block )) ||
        FAILED(hr = IHttpRequestMessage_get_Content( request, &content ))) goto done;
    if (content && (FAILED(hr = IHttpContent_get_Headers( content, &content_headers )) ||
                    FAILED(hr = capture_headers( (IUnknown *)content_headers, &block )) ||
                    FAILED(hr = capture_body( content, cancel, timeout, body_limit, &out->body,
                                              &out->wire.body_size )))) goto done;
    if (block.got_body_length && block.body_length != out->wire.body_size)
    {
        hr = E_INVALIDARG;
        goto done;
    }
    if (WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0)
    {
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
        goto done;
    }
    out->headers = block.text;
    block.text = NULL;
    out->wire.method = WindowsGetStringRawBuffer( out->method, NULL );
    out->wire.url = WindowsGetStringRawBuffer( out->uri, NULL );
    out->wire.headers = out->headers;
    out->wire.body = out->body;
    hr = S_OK;

done:
    if (content_headers) IUnknown_Release( (IUnknown *)content_headers );
    if (content) IHttpContent_Release( content );
    if (headers) IHttpRequestHeaderCollection_Release( headers );
    if (uri) IUriRuntimeClass_Release( uri );
    if (method) IHttpMethod_Release( method );
    free( block.text );
    if (FAILED(hr)) http_request_data_clear( out );
    return hr;
}
