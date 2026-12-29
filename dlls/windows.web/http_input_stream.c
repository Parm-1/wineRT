/* Sequential views of WinRT HTTP content.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define WIDL_using_Windows_Storage_Streams
#include "http_private.h"
#include "robuffer.h"

struct input_stream
{
    IInputStream IInputStream_iface;
    IClosable IClosable_iface;
    LONG ref;
    IHttpContent *content;
    SRWLOCK lock;
    BOOL closed, reading;
    HANDLE cancel;
    UINT32 position;
};

struct input_read
{
    struct input_stream *stream;
    IAgileReference *buffer;
    UINT32 count;
    BOOL partial;
};

static struct input_stream *impl_from_input( IInputStream *iface )
{
    return CONTAINING_RECORD( iface, struct input_stream, IInputStream_iface );
}

static HRESULT WINAPI input_QueryInterface( IInputStream *iface, REFIID iid, void **out )
{
    struct input_stream *impl = impl_from_input( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInputStream )) *out = iface;
    else if (IsEqualGUID( iid, &IID_IClosable )) *out = &impl->IClosable_iface;
    else return E_NOINTERFACE;
    IInputStream_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI input_AddRef( IInputStream *iface )
{
    return InterlockedIncrement( &impl_from_input( iface )->ref );
}

static ULONG WINAPI input_Release( IInputStream *iface )
{
    struct input_stream *impl = impl_from_input( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IHttpContent_Release( impl->content );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI input_GetIids( IInputStream *iface, ULONG *count, IID **out )
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( 2 * sizeof(**out) ))) return E_OUTOFMEMORY;
    (*out)[0] = IID_IInputStream;
    (*out)[1] = IID_IClosable;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI input_GetRuntimeClassName( IInputStream *iface, HSTRING *out )
{
    static const WCHAR name[] = L"Windows.Storage.Streams.IInputStream";

    if (!out) return E_POINTER;
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, out );
}

static HRESULT WINAPI input_GetTrustLevel( IInputStream *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

DEFINE_IINSPECTABLE_( closable, IClosable, struct input_stream, impl_from_closable,
                      IClosable_iface, &impl->IInputStream_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct input_stream *impl = impl_from_closable( iface );

    AcquireSRWLockExclusive( &impl->lock );
    impl->closed = TRUE;
    if (impl->cancel) SetEvent( impl->cancel );
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static const IClosableVtbl closable_vtbl =
{
    closable_QueryInterface, closable_AddRef, closable_Release, closable_GetIids,
    closable_GetRuntimeClassName, closable_GetTrustLevel, closable_Close,
};

static void destroy_read( void *context )
{
    struct input_read *read = context;
    struct input_stream *stream = read->stream;

    AcquireSRWLockExclusive( &stream->lock );
    stream->cancel = NULL;
    stream->reading = FALSE;
    ReleaseSRWLockExclusive( &stream->lock );
    if (read->buffer) IAgileReference_Release( read->buffer );
    IInputStream_Release( &stream->IInputStream_iface );
    free( read );
}

static HRESULT read_worker( void *context, HANDLE cancel, struct http_async_result *out )
{
    struct input_read *read = context;
    struct input_stream *stream = read->stream;
    IBufferByteAccess *access = NULL;
    UINT32 capacity, count = 0;
    IBuffer *buffer;
    BYTE *bytes;
    HRESULT hr;

    AcquireSRWLockExclusive( &stream->lock );
    stream->cancel = cancel;
    if (stream->closed) SetEvent( cancel );
    ReleaseSRWLockExclusive( &stream->lock );

    /* Only one read owns the cursor. Never hold the stream lock across
     * calls into the caller's buffer or a wait for network data. */
    if (WaitForSingleObject( cancel, 0 ) == WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (FAILED(hr = IAgileReference_Resolve( read->buffer, &IID_IBuffer, (void **)&buffer ))) return hr;
    if (FAILED(hr = IBuffer_get_Capacity( buffer, &capacity ))) goto done;
    if (read->count > capacity)
    {
        hr = E_INVALIDARG;
        goto done;
    }
    if (read->count)
    {
        if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) goto done;
        if (FAILED(hr = IBufferByteAccess_Buffer( access, &bytes ))) goto done;
        if (!bytes)
        {
            hr = E_UNEXPECTED;
            goto done;
        }
        hr = http_content_read( stream->content, cancel, stream->position, bytes, read->count, read->partial, &count );
        if (FAILED(hr)) goto done;
    }
    if (SUCCEEDED(hr = IBuffer_put_Length( buffer, count )))
    {
        stream->position += count;
        out->buffer = buffer;
        buffer = NULL;
    }

done:
    if (access) IBufferByteAccess_Release( access );
    if (buffer) IBuffer_Release( buffer );
    return hr;
}

static HRESULT WINAPI input_ReadAsync( IInputStream *iface, IBuffer *buffer, UINT32 count,
        InputStreamOptions options, IAsyncOperationWithProgress_IBuffer_UINT32 **out )
{
    struct input_stream *impl = impl_from_input( iface );
    struct input_read *read;
    UINT32 capacity;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!buffer) return E_POINTER;
    if (options & ~(InputStreamOptions_Partial | InputStreamOptions_ReadAhead)) return E_INVALIDARG;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed) hr = RO_E_CLOSED;
    else if (impl->reading) hr = E_ILLEGAL_METHOD_CALL;
    else if (!(read = calloc( 1, sizeof(*read) ))) hr = E_OUTOFMEMORY;
    else
    {
        impl->reading = TRUE;
        read->stream = impl;
        read->count = count;
        read->partial = options & InputStreamOptions_Partial;
        input_AddRef( iface );
    }
    ReleaseSRWLockExclusive( &impl->lock );
    if (FAILED(hr)) return hr;

    hr = IBuffer_get_Capacity( buffer, &capacity );
    if (SUCCEEDED(hr) && count > capacity) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_IBuffer, (IUnknown *)buffer, &read->buffer );
    if (FAILED(hr))
    {
        destroy_read( read );
        return hr;
    }
    return http_async_input_read( read_worker, read, destroy_read, out );
}

static const IInputStreamVtbl input_vtbl =
{
    input_QueryInterface, input_AddRef, input_Release, input_GetIids,
    input_GetRuntimeClassName, input_GetTrustLevel, input_ReadAsync,
};

HRESULT http_input_stream_create( IHttpContent *content, IAsyncOperationWithProgress_IInputStream_UINT64 **out )
{
    struct input_stream *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInputStream_iface.lpVtbl = &input_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->ref = 1;
    IHttpContent_AddRef( (impl->content = content) );
    hr = http_async_input( &impl->IInputStream_iface, out );
    input_Release( &impl->IInputStream_iface );
    return hr;
}
