/* WinRT HTTP stream content.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define WIDL_using_Windows_Storage_Streams
#include "http_stream.h"
#include "winhttp.h"
#include "robuffer.h"
#include <limits.h>

/* The operation may retain the completion handler after cancellation.
 * Keep the event alive until the last reference to the handler goes away. */
struct completion
{
    union
    {
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 buffer;
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 read;
        IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32 write;
    } iface;
    LONG ref;
    HANDLE done;
};

static HRESULT wait_for_completion( struct completion *completion, IAsyncInfo *info, HANDLE cancel,
                                    HANDLE closed, DWORD timeout )
{
    HANDLE handles[] = {cancel, completion->done, closed};
    DWORD state = WaitForMultipleObjects( closed ? 3 : 2, handles, FALSE, timeout );
    HRESULT hr;

    if (state == WAIT_OBJECT_0 + 1) return S_OK;
    if (state == WAIT_TIMEOUT) hr = HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT);
    else if (state == WAIT_FAILED) hr = HRESULT_FROM_WIN32(GetLastError());
    else hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    IAsyncInfo_Cancel( info );
    return hr;
}

static HRESULT completion_create( struct completion **out )
{
    struct completion *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!(impl->done = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        free( impl );
        return hr;
    }
    impl->ref = 1;
    *out = impl;
    return S_OK;
}

static ULONG completion_release( struct completion *impl )
{
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        CloseHandle( impl->done );
        free( impl );
    }
    return ref;
}

#define DEFINE_WAIT(name, suffix) \
    typedef IAsyncOperationWithProgressCompletedHandler_##suffix name##_handler; \
    typedef IAsyncOperationWithProgress_##suffix name##_operation; \
    static struct completion *completion_from_##name( name##_handler *iface ) \
    { \
        return CONTAINING_RECORD( iface, struct completion, iface.name ); \
    } \
    static HRESULT WINAPI name##_QueryInterface( name##_handler *iface, REFIID iid, void **out ) \
    { \
        if (!out) return E_POINTER; \
        *out = NULL; \
        if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IAgileObject ) && \
            !IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_##suffix )) return E_NOINTERFACE; \
        iface->lpVtbl->AddRef( iface ); \
        *out = iface; \
        return S_OK; \
    } \
    static ULONG WINAPI name##_AddRef( name##_handler *iface ) \
    { \
        return InterlockedIncrement( &completion_from_##name( iface )->ref ); \
    } \
    static ULONG WINAPI name##_Release( name##_handler *iface ) \
    { \
        return completion_release( completion_from_##name( iface ) ); \
    } \
    static HRESULT WINAPI name##_Invoke( name##_handler *iface, name##_operation *op, AsyncStatus status ) \
    { \
        SetEvent( completion_from_##name( iface )->done ); \
        return S_OK; \
    } \
    static const IAsyncOperationWithProgressCompletedHandler_##suffix##Vtbl name##_vtbl = \
    { \
        name##_QueryInterface, name##_AddRef, name##_Release, name##_Invoke, \
    }; \
    static HRESULT wait_##name( name##_operation *op, HANDLE cancel, HANDLE closed, DWORD timeout ) \
    { \
        struct completion *impl; \
        IAsyncInfo *info; \
        HRESULT hr; \
        if (!op) return E_UNEXPECTED; \
        if (FAILED(hr = completion_create( &impl ))) return hr; \
        impl->iface.name.lpVtbl = &name##_vtbl; \
        if (SUCCEEDED(hr = op->lpVtbl->QueryInterface( op, &IID_IAsyncInfo, (void **)&info ))) \
        { \
            if (SUCCEEDED(hr = op->lpVtbl->put_Completed( op, &impl->iface.name ))) \
                hr = wait_for_completion( impl, info, cancel, closed, timeout ); \
            IAsyncInfo_Release( info ); \
        } \
        completion_release( impl ); \
        return hr; \
    }

DEFINE_WAIT( buffer, IBuffer_UINT64 )
DEFINE_WAIT( read, IBuffer_UINT32 )
DEFINE_WAIT( write, UINT32_UINT32 )
#undef DEFINE_WAIT

HRESULT http_wait_buffer( IAsyncOperationWithProgress_IBuffer_UINT64 *op, HANDLE cancel, DWORD timeout )
{
    return wait_buffer( op, cancel, NULL, timeout );
}

struct http_stream
{
    IAgileReference *input;
    HANDLE closed, available;
    LONG complete, input_closed;
    HRESULT result;
    BYTE *data;
    UINT32 size, capacity;
};

HRESULT http_stream_create( IInputStream *input, struct http_stream **out )
{
    struct http_stream *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!(impl->closed = CreateEventW( NULL, TRUE, FALSE, NULL )) ||
        !(impl->available = CreateEventW( NULL, FALSE, TRUE, NULL )))
        hr = HRESULT_FROM_WIN32(GetLastError());
    else hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_IInputStream, (IUnknown *)input, &impl->input );
    if (FAILED(hr))
    {
        http_stream_destroy( impl );
        return hr;
    }
    *out = impl;
    return S_OK;
}

void http_stream_destroy( struct http_stream *stream )
{
    if (!stream) return;
    if (stream->input) IAgileReference_Release( stream->input );
    if (stream->available) CloseHandle( stream->available );
    if (stream->closed) CloseHandle( stream->closed );
    free( stream->data );
    free( stream );
}

static void close_input( struct http_stream *stream )
{
    IClosable *closable;

    if (InterlockedExchange( &stream->input_closed, TRUE )) return;
    if (SUCCEEDED(IAgileReference_Resolve( stream->input, &IID_IClosable, (void **)&closable )))
    {
        IClosable_Close( closable );
        IClosable_Release( closable );
    }
}

void http_stream_close( struct http_stream *stream )
{
    SetEvent( stream->closed );
    close_input( stream );
}

/* Only publish the cache after EOF. Once published it never changes. */
BOOL http_stream_get_buffer( struct http_stream *stream, const BYTE **data, UINT32 *size )
{
    if (!InterlockedCompareExchange( &stream->complete, 0, 0 )) return FALSE;
    *data = stream->data;
    *size = stream->size;
    return TRUE;
}

HRESULT http_stream_length( struct http_stream *stream, UINT64 *size, boolean *known )
{
    IRandomAccessStream *random;
    const BYTE *data;
    UINT32 length;
    HRESULT hr;

    if (http_stream_get_buffer( stream, &data, &length ))
    {
        *size = length;
        *known = TRUE;
        return S_OK;
    }
    *size = 0;
    *known = FALSE;
    hr = IAgileReference_Resolve( stream->input, &IID_IRandomAccessStream, (void **)&random );
    if (hr == E_NOINTERFACE) return S_OK;
    if (FAILED(hr)) return hr;
    hr = IRandomAccessStream_get_Size( random, size );
    IRandomAccessStream_Release( random );
    *known = SUCCEEDED(hr);
    return hr;
}

HRESULT http_stream_input( struct http_stream *stream, IAsyncOperationWithProgress_IInputStream_UINT64 **out )
{
    IInputStream *input;
    HRESULT hr;

    if (FAILED(hr = IAgileReference_Resolve( stream->input, &IID_IInputStream, (void **)&input ))) return hr;
    hr = http_async_input( input, out );
    IInputStream_Release( input );
    return hr;
}

#define STREAM_CHUNK 16384

static HRESULT append_buffer( struct http_stream *stream, IBuffer *buffer, UINT32 *count )
{
    IBufferByteAccess *access;
    UINT32 capacity;
    BYTE *bytes;
    HRESULT hr;

    if (!buffer) return E_UNEXPECTED;
    if (FAILED(hr = IBuffer_get_Length( buffer, count )) || !*count) return hr;
    if (FAILED(hr = IBuffer_get_Capacity( buffer, &capacity ))) return hr;
    if (*count > STREAM_CHUNK || *count > capacity) return E_INVALIDARG;
    if (*count > INT_MAX - stream->size) return E_OUTOFMEMORY;
    if (stream->size + *count > stream->capacity)
    {
        capacity = max( stream->size + *count, min( INT_MAX, stream->capacity * 2 ) );
        if (!(bytes = realloc( stream->data, capacity ))) return E_OUTOFMEMORY;
        stream->data = bytes;
        stream->capacity = capacity;
    }
    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return hr;
    if (SUCCEEDED(hr = IBufferByteAccess_Buffer( access, &bytes )))
    {
        if (bytes)
        {
            memcpy( stream->data + stream->size, bytes, *count );
            stream->size += *count;
        }
        else hr = E_UNEXPECTED;
    }
    IBufferByteAccess_Release( access );
    return hr;
}

static HRESULT drain_input( struct http_stream *stream, HANDLE cancel )
{
    IAsyncOperationWithProgress_IBuffer_UINT32 *op;
    IBuffer *buffer, *result;
    IInputStream *input;
    UINT32 count;
    HRESULT hr;

    if (FAILED(hr = IAgileReference_Resolve( stream->input, &IID_IInputStream, (void **)&input ))) return hr;
    if (SUCCEEDED(hr = http_make_buffer( NULL, STREAM_CHUNK, &buffer )))
    {
        do
        {
            if (WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0 || WaitForSingleObject( stream->closed, 0 ) == WAIT_OBJECT_0)
            {
                hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                break;
            }
            if (FAILED(hr = IBuffer_put_Length( buffer, 0 ))) break;
            if (FAILED(hr = IInputStream_ReadAsync( input, buffer, STREAM_CHUNK, InputStreamOptions_None, &op ))) break;
            if (SUCCEEDED(hr = wait_read( op, cancel, stream->closed, INFINITE )) &&
                SUCCEEDED(hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( op, &result )))
            {
                hr = append_buffer( stream, result, &count );
                if (result) IBuffer_Release( result );
            }
            if (op) IAsyncOperationWithProgress_IBuffer_UINT32_Release( op );
        } while (SUCCEEDED(hr) && count);
        IBuffer_Release( buffer );
    }
    IInputStream_Release( input );
    return hr;
}

HRESULT http_stream_buffer( struct http_stream *stream, HANDLE cancel, const BYTE **data, UINT32 *size )
{
    HANDLE handles[] = {cancel, stream->closed, stream->available};
    DWORD state;
    HRESULT hr;

    if (http_stream_get_buffer( stream, data, size )) return S_OK;
    state = WaitForMultipleObjects( ARRAY_SIZE(handles), handles, FALSE, INFINITE );
    if (state == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
    if (state != WAIT_OBJECT_0 + 2) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    if (SUCCEEDED(stream->result) && !http_stream_get_buffer( stream, data, size ))
    {
        if (SUCCEEDED(stream->result = drain_input( stream, cancel )))
        {
            *data = stream->data;
            *size = stream->size;
            InterlockedExchange( &stream->complete, TRUE );
        }
    }
    hr = stream->result;
    SetEvent( stream->available );
    close_input( stream );
    return hr;
}

struct stream_write
{
    IHttpContent *content;
    struct http_stream *stream;
    IAgileReference *output;
};

static void release_write( void *context )
{
    struct stream_write *write = context;

    IAgileReference_Release( write->output );
    IHttpContent_Release( write->content );
    free( write );
}

static HRESULT write_content( void *context, HANDLE cancel, struct http_async_result *out )
{
    struct stream_write *write = context;
    IAsyncOperationWithProgress_UINT32_UINT32 *op;
    UINT32 length, count, written;
    IOutputStream *output;
    const BYTE *data;
    IBuffer *buffer;
    HRESULT hr;

    if (FAILED(hr = http_stream_buffer( write->stream, cancel, &data, &length ))) return hr;
    if (FAILED(hr = IAgileReference_Resolve( write->output, &IID_IOutputStream, (void **)&output ))) return hr;
    while (out->size < length)
    {
        if (WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0 ||
            WaitForSingleObject( write->stream->closed, 0 ) == WAIT_OBJECT_0)
        {
            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            break;
        }
        count = min( STREAM_CHUNK, length - out->size );
        if (FAILED(hr = http_make_buffer( data + out->size, count, &buffer ))) break;
        hr = IOutputStream_WriteAsync( output, buffer, &op );
        IBuffer_Release( buffer );
        if (FAILED(hr)) break;
        if (SUCCEEDED(hr = wait_write( op, cancel, write->stream->closed, INFINITE )))
            hr = IAsyncOperationWithProgress_UINT32_UINT32_GetResults( op, &written );
        if (op) IAsyncOperationWithProgress_UINT32_UINT32_Release( op );
        if (FAILED(hr)) break;
        if (!written || written > count)
        {
            hr = E_UNEXPECTED;
            break;
        }
        out->size += written;
    }
    IOutputStream_Release( output );
    return hr;
}

HRESULT http_stream_write( IHttpContent *content, struct http_stream *stream, IOutputStream *output,
                           IAsyncOperationWithProgress_UINT64_UINT64 **out )
{
    struct stream_write *write;
    HRESULT hr;

    if (!output) return E_POINTER;
    if (!(write = calloc( 1, sizeof(*write) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_IOutputStream,
                                         (IUnknown *)output, &write->output )))
    {
        free( write );
        return hr;
    }
    IHttpContent_AddRef( (write->content = content) );
    write->stream = stream;
    return http_async_read_size( write_content, write, release_write, out );
}
