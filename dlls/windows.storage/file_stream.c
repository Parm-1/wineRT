/* WinRT file input stream implementation
 *
 * Copyright (C) 2026 the Wine project authors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdint.h>

#include "private.h"
#include "wine/winrt_buffer.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

struct file_input_stream
{
    IInputStream IInputStream_iface;
    IClosable IClosable_iface;
    LONG ref;
    SRWLOCK lock;
    HANDLE file;
};

static HRESULT file_read_buffer_create( UINT32 capacity, struct winrt_buffer **out )
{
    return winrt_buffer_create( RuntimeClass_Windows_Storage_Streams_Buffer, capacity, out );
}

HRESULT storage_buffer_create( UINT32 capacity, IBuffer **out )
{
    struct winrt_buffer *buffer;
    HRESULT hr;

    if (SUCCEEDED(hr = file_read_buffer_create( capacity, &buffer ))) *out = &buffer->IBuffer_iface;
    return hr;
}

HRESULT storage_buffer_from_bytes( const BYTE *data, UINT32 length, IBuffer **out )
{
    struct winrt_buffer *buffer;
    HRESULT hr;

    if (FAILED(hr = file_read_buffer_create( length, &buffer ))) return hr;
    if (length) memcpy( buffer->data, data, length );
    buffer->length = length;
    *out = &buffer->IBuffer_iface;
    return S_OK;
}

static inline struct file_input_stream *impl_from_IInputStream( IInputStream *iface )
{
    return CONTAINING_RECORD( iface, struct file_input_stream, IInputStream_iface );
}

static HRESULT WINAPI file_input_QueryInterface( IInputStream *iface, REFIID iid, void **out )
{
    struct file_input_stream *impl = impl_from_IInputStream( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_IInputStream ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IClosable )) *out = &impl->IClosable_iface;
    else return E_NOINTERFACE;

    IInputStream_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI file_input_AddRef( IInputStream *iface )
{
    struct file_input_stream *impl = impl_from_IInputStream( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI file_input_Release( IInputStream *iface )
{
    struct file_input_stream *impl = impl_from_IInputStream( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->file != INVALID_HANDLE_VALUE) CloseHandle( impl->file );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI file_input_GetIids( IInputStream *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IInputStream;
    (*iids)[1] = IID_IClosable;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI file_input_GetRuntimeClassName( IInputStream *iface, HSTRING *out )
{
    FIXME( "iface %p, out %p stub!\n", iface, out );
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI file_input_GetTrustLevel( IInputStream *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT file_read_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct file_input_stream *impl = impl_from_IInputStream( (IInputStream *)invoker );
    struct winrt_buffer *buffer = winrt_buffer_from_IBuffer( (IBuffer *)param );
    HRESULT hr = S_OK;
    DWORD length = 0, error;

    if (!called_async) return STATUS_PENDING;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->file == INVALID_HANDLE_VALUE) hr = RO_E_CLOSED;
    else if (buffer->capacity && !ReadFile( impl->file, buffer->data, buffer->capacity, &length, NULL ))
    {
        error = GetLastError();
        if (error != ERROR_HANDLE_EOF) hr = HRESULT_FROM_WIN32( error );
    }
    ReleaseSRWLockExclusive( &impl->lock );

    if (FAILED(hr)) return hr;
    WriteRelease( &buffer->length, length );
    IBuffer_AddRef( &buffer->IBuffer_iface );
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)&buffer->IBuffer_iface;
    return S_OK;
}

static HRESULT WINAPI file_input_ReadAsync( IInputStream *iface, IBuffer *buffer, UINT32 count,
        InputStreamOptions options, IAsyncOperationWithProgress_IBuffer_UINT32 **out )
{
    struct file_input_stream *impl = impl_from_IInputStream( iface );
    struct winrt_buffer *result;
    UINT32 capacity;
    BOOL closed;
    HRESULT hr;

    TRACE( "iface %p, buffer %p, count %u, options %u, out %p.\n", iface, buffer, count, options, out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!buffer) return E_POINTER;
    if (options != InputStreamOptions_None) return E_NOTIMPL;

    AcquireSRWLockShared( &impl->lock );
    closed = impl->file == INVALID_HANDLE_VALUE;
    ReleaseSRWLockShared( &impl->lock );
    if (closed) return RO_E_CLOSED;
    /* The buffer implementation can call back into the stream during preparation. */
    IInputStream_AddRef( iface );
    if (SUCCEEDED(hr = IBuffer_get_Capacity( buffer, &capacity )))
    {
        if (count > capacity) hr = E_INVALIDARG;
        /* Async work and result publication must retain only implementation-owned interfaces. */
        else if (SUCCEEDED(hr = file_read_buffer_create( count, &result )))
        {
            hr = async_operation_file_read_create( (IUnknown *)iface, (IUnknown *)&result->IBuffer_iface,
                                                   file_read_callback, out );
            IBuffer_Release( &result->IBuffer_iface );
        }
    }
    IInputStream_Release( iface );
    return hr;
}

static const IInputStreamVtbl file_input_vtbl =
{
    file_input_QueryInterface,
    file_input_AddRef,
    file_input_Release,
    file_input_GetIids,
    file_input_GetRuntimeClassName,
    file_input_GetTrustLevel,
    file_input_ReadAsync,
};

DEFINE_IINSPECTABLE( file_input_closable, IClosable, struct file_input_stream, IInputStream_iface )

static HRESULT WINAPI file_input_closable_Close( IClosable *iface )
{
    struct file_input_stream *impl = impl_from_IClosable( iface );
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->file != INVALID_HANDLE_VALUE)
    {
        if (CloseHandle( impl->file )) impl->file = INVALID_HANDLE_VALUE;
        else hr = HRESULT_FROM_WIN32( GetLastError() );
    }
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static const IClosableVtbl file_input_closable_vtbl =
{
    file_input_closable_QueryInterface,
    file_input_closable_AddRef,
    file_input_closable_Release,
    file_input_closable_GetIids,
    file_input_closable_GetRuntimeClassName,
    file_input_closable_GetTrustLevel,
    file_input_closable_Close,
};

HRESULT file_input_stream_create( HANDLE file, IInputStream **out )
{
    struct file_input_stream *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IInputStream_iface.lpVtbl = &file_input_vtbl;
    impl->IClosable_iface.lpVtbl = &file_input_closable_vtbl;
    impl->ref = 1;
    impl->file = file;
    InitializeSRWLock( &impl->lock );
    *out = &impl->IInputStream_iface;
    return S_OK;
}
