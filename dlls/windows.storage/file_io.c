/*
 * Windows.Storage.FileIO implementation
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
 */

#include <limits.h>

#include "private.h"
#include "roapi.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

#define READ_CHUNK_SIZE 65536

static SRWLOCK read_pool_lock = SRWLOCK_INIT;
static TP_POOL *read_pool;
static unsigned int read_pool_users;

/* FileIO waits for provider callbacks, which may need the default pool to run. */
static TP_POOL *acquire_read_pool(void)
{
    TP_POOL *pool;

    AcquireSRWLockExclusive( &read_pool_lock );
    if (!(pool = read_pool)) pool = read_pool = CreateThreadpool( NULL );
    if (pool) ++read_pool_users;
    ReleaseSRWLockExclusive( &read_pool_lock );
    return pool;
}

static void release_read_pool(void)
{
    TP_POOL *pool = NULL;

    AcquireSRWLockExclusive( &read_pool_lock );
    if (!--read_pool_users)
    {
        pool = read_pool;
        read_pool = NULL;
    }
    ReleaseSRWLockExclusive( &read_pool_lock );
    if (pool) CloseThreadpool( pool );
}

struct read_context
{
    IUnknown IUnknown_iface;
    IAgileReference *opening;
    BOOL binary;
    TP_POOL *pool;
    HANDLE canceled;
    LONG ref;
};

static struct read_context *impl_from_IUnknown( IUnknown *iface )
{
    return CONTAINING_RECORD( iface, struct read_context, IUnknown_iface );
}

static HRESULT WINAPI read_context_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IAgileObject )) return E_NOINTERFACE;
    IUnknown_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI read_context_AddRef( IUnknown *iface )
{
    return InterlockedIncrement( &impl_from_IUnknown( iface )->ref );
}

static ULONG WINAPI read_context_Release( IUnknown *iface )
{
    struct read_context *context = impl_from_IUnknown( iface );
    ULONG ref = InterlockedDecrement( &context->ref );

    if (!ref)
    {
        if (context->opening) IAgileReference_Release( context->opening );
        if (context->canceled) CloseHandle( context->canceled );
        if (context->pool) release_read_pool();
        free( context );
    }
    return ref;
}

static const IUnknownVtbl read_context_vtbl =
{
    read_context_QueryInterface,
    read_context_AddRef,
    read_context_Release,
};

struct completion
{
    IAsyncOperationCompletedHandler_IInputStream open_iface;
    IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 read_iface;
    SRWLOCK lock;
    HANDLE event;
    IAgileReference *stream;
    IBuffer *request;
    LONG ref;
    BOOL detached;
};

static void close_input_stream( IInputStream *stream )
{
    IClosable *closable;

    if (SUCCEEDED(IInputStream_QueryInterface( stream, &IID_IClosable, (void **)&closable )))
    {
        IClosable_Close( closable );
        IClosable_Release( closable );
    }
}

static void completion_notify( struct completion *impl, IUnknown *operation, AsyncStatus status, BOOL reading )
{
    IAgileReference *reference;
    IInputStream *stream = NULL;
    IAsyncInfo *info;
    IBuffer *request;
    HRESULT init_hr;

    AcquireSRWLockExclusive( &impl->lock );
    if (!impl->detached)
    {
        SetEvent( impl->event );
        ReleaseSRWLockExclusive( &impl->lock );
        return;
    }
    impl->detached = FALSE;
    reference = impl->stream;
    impl->stream = NULL;
    request = impl->request;
    impl->request = NULL;
    ReleaseSRWLockExclusive( &impl->lock );

    /* Only the provider's completion notification tells us a canceled read has stopped using the stream. */
    init_hr = CoInitializeEx( NULL, COINIT_MULTITHREADED );
    if (SUCCEEDED(init_hr) || init_hr == RPC_E_CHANGED_MODE)
    {
        if (reference)
            IAgileReference_Resolve( reference, &IID_IInputStream, (void **)&stream );
        else if (!reading && status == Completed)
            IAsyncOperation_IInputStream_GetResults( (IAsyncOperation_IInputStream *)operation, &stream );

        if (SUCCEEDED(IUnknown_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info )))
        {
            if (status != Started) IAsyncInfo_Close( info );
            IAsyncInfo_Release( info );
        }
        if (stream)
        {
            if (status != Started) close_input_stream( stream );
            IInputStream_Release( stream );
        }
    }
    if (reference) IAgileReference_Release( reference );
    if (request) IBuffer_Release( request );
    if (SUCCEEDED(init_hr)) CoUninitialize();
}

#define DEFINE_COMPLETION_HANDLER( prefix, type, member, operation_type, reading )         \
static struct completion *prefix##_impl( type *iface )                                     \
{                                                                                          \
    return CONTAINING_RECORD( iface, struct completion, member );                          \
}                                                                                          \
static HRESULT WINAPI prefix##_QueryInterface( type *iface, REFIID iid, void **out )       \
{                                                                                          \
    if (!out) return E_POINTER;                                                            \
    *out = NULL;                                                                           \
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IAgileObject )           \
        && !IsEqualIID( iid, &IID_##type )) return E_NOINTERFACE;                            \
    InterlockedIncrement( &prefix##_impl( iface )->ref );                                   \
    *out = iface;                                                                          \
    return S_OK;                                                                           \
}                                                                                          \
static ULONG WINAPI prefix##_AddRef( type *iface )                                         \
{                                                                                          \
    return InterlockedIncrement( &prefix##_impl( iface )->ref );                           \
}                                                                                          \
static ULONG WINAPI prefix##_Release( type *iface )                                        \
{                                                                                          \
    struct completion *impl = prefix##_impl( iface );                                       \
    ULONG ref = InterlockedDecrement( &impl->ref );                                         \
    if (!ref)                                                                             \
    {                                                                                      \
        if (impl->stream) IAgileReference_Release( impl->stream );                         \
        if (impl->request) IBuffer_Release( impl->request );                                \
        CloseHandle( impl->event );                                                         \
        free( impl );                                                                      \
    }                                                                                      \
    return ref;                                                                            \
}                                                                                          \
static HRESULT WINAPI prefix##_Invoke( type *iface, operation_type *op, AsyncStatus status )\
{                                                                                          \
    completion_notify( prefix##_impl( iface ), (IUnknown *)op, status, reading );          \
    return S_OK;                                                                           \
}                                                                                          \
static const type##Vtbl prefix##_vtbl =                                                    \
{                                                                                          \
    prefix##_QueryInterface, prefix##_AddRef, prefix##_Release, prefix##_Invoke,            \
};

DEFINE_COMPLETION_HANDLER( open_handler, IAsyncOperationCompletedHandler_IInputStream,
        open_iface, IAsyncOperation_IInputStream, FALSE )
DEFINE_COMPLETION_HANDLER( read_handler, IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32,
        read_iface, IAsyncOperationWithProgress_IBuffer_UINT32, TRUE )

static HRESULT completion_create( struct completion **out )
{
    struct completion *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!(impl->event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( impl );
        return hr;
    }

    impl->open_iface.lpVtbl = &open_handler_vtbl;
    impl->read_iface.lpVtbl = &read_handler_vtbl;
    InitializeSRWLock( &impl->lock );
    impl->ref = 1;
    *out = impl;
    return S_OK;
}

static BOOL completion_detach( struct completion *impl, IInputStream *stream, IBuffer *request )
{
    IAgileReference *reference = NULL;
    BOOL detached;

    if (WaitForSingleObject( impl->event, 0 ) == WAIT_OBJECT_0) return FALSE;

    /* Keep the request and stream alive until terminal notification. If the stream cannot be
     * marshaled, the provider still owns the references needed by its outstanding read. */
    if (stream) RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_IInputStream, (IUnknown *)stream, &reference );
    AcquireSRWLockExclusive( &impl->lock );
    detached = WaitForSingleObject( impl->event, 0 ) == WAIT_TIMEOUT;
    if (detached)
    {
        impl->detached = TRUE;
        impl->stream = reference;
        reference = NULL;
        if ((impl->request = request)) IBuffer_AddRef( request );
    }
    ReleaseSRWLockExclusive( &impl->lock );
    if (reference) IAgileReference_Release( reference );
    return detached;
}

/* A child can report Canceled while its provider is still running. In the absence of a
 * completion notification, leave its final cleanup to the provider in that case. */
static BOOL cancel_pending_operation( IAsyncInfo *info )
{
    AsyncStatus status;

    if (FAILED(IAsyncInfo_get_Status( info, &status ))) return TRUE;
    if (status == Started) IAsyncInfo_Cancel( info );
    else if (status != Canceled)
    {
        IAsyncInfo_Close( info );
        return FALSE;
    }
    return TRUE;
}

static HRESULT finish_operation( IUnknown *operation, HANDLE cancel_event, IInputStream *stream, IBuffer *request,
                                 BOOL *detached, void **out )
{
    struct completion *completion = NULL;
    BOOL reading = !!stream;
    BOOL canceled = FALSE;
    AsyncStatus status;
    IAsyncInfo *info;
    HANDLE events[2];
    DWORD wait;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = IUnknown_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info )))
    {
        *detached = TRUE;
        return hr;
    }

    if (FAILED(hr = completion_create( &completion ))) goto abandon;
    if (reading)
        hr = IAsyncOperationWithProgress_IBuffer_UINT32_put_Completed(
                (IAsyncOperationWithProgress_IBuffer_UINT32 *)operation, &completion->read_iface );
    else
        hr = IAsyncOperation_IInputStream_put_Completed( (IAsyncOperation_IInputStream *)operation,
                                                        &completion->open_iface );
    if (FAILED(hr)) goto abandon;

    events[0] = completion->event;
    events[1] = cancel_event;
    wait = WaitForMultipleObjects( ARRAY_SIZE(events), events, FALSE, INFINITE );
    if (wait == WAIT_OBJECT_0 + 1)
    {
        HRESULT cancel_hr = IAsyncInfo_Cancel( info );
        if (FAILED(cancel_hr)) TRACE( "Provider cancel failed, hr %#lx.\n", cancel_hr );
        if ((*detached = completion_detach( completion, stream, request )))
        {
            hr = E_ABORT;
            goto done;
        }
        canceled = TRUE;
    }
    if (wait == WAIT_FAILED)
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto abandon;
    }

    if (FAILED(hr = IAsyncInfo_get_Status( info, &status ))) goto abandon;
    if (status == Completed)
    {
        if (reading)
            hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults(
                    (IAsyncOperationWithProgress_IBuffer_UINT32 *)operation, (IBuffer **)out );
        else
            hr = IAsyncOperation_IInputStream_GetResults( (IAsyncOperation_IInputStream *)operation,
                                                         (IInputStream **)out );
        if (SUCCEEDED(hr) && !*out) hr = E_UNEXPECTED;
    }
    else if (status == Canceled) hr = E_ABORT;
    else if (status == Error)
    {
        HRESULT error;
        if (SUCCEEDED(hr = IAsyncInfo_get_ErrorCode( info, &error ))) hr = FAILED(error) ? error : E_FAIL;
    }
    else
    {
        hr = E_UNEXPECTED;
        goto abandon;
    }

    IAsyncInfo_Close( info );
    if (canceled) hr = E_ABORT;
    goto done;

abandon:
    *detached = cancel_pending_operation( info );
done:
    IAsyncInfo_Release( info );
    if (completion)
    {
        if (reading) read_handler_Release( &completion->read_iface );
        else open_handler_Release( &completion->open_iface );
    }
    return hr;
}

static HRESULT append_buffer( IBuffer *buffer, BYTE **data, UINT32 *length, UINT32 *allocated, BOOL *done )
{
    IBufferByteAccess *access;
    UINT32 count, capacity;
    BYTE *bytes;
    HRESULT hr;

    if (FAILED(hr = IBuffer_get_Length( buffer, &count ))) return hr;
    if (count > READ_CHUNK_SIZE) return E_UNEXPECTED;
    if (FAILED(hr = IBuffer_get_Capacity( buffer, &capacity ))) return hr;
    if (count > capacity) return E_UNEXPECTED;

    *done = !count;
    if (*done) return S_OK;
    if (count > INT_MAX - *length) return E_OUTOFMEMORY;
    if (*length + count > *allocated)
    {
        capacity = *allocated <= INT_MAX / 2 ? *allocated * 2 : INT_MAX;
        capacity = max( capacity, *length + count );
        if (!(bytes = realloc( *data, capacity ))) return E_OUTOFMEMORY;
        *data = bytes;
        *allocated = capacity;
    }

    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return hr;
    if (SUCCEEDED(hr = IBufferByteAccess_Buffer( access, &bytes )))
    {
        if (!bytes) hr = E_UNEXPECTED;
        else
        {
            memcpy( *data + *length, bytes, count );
            *length += count;
        }
    }
    IBufferByteAccess_Release( access );
    return hr;
}

static HRESULT decode_text( const BYTE *data, UINT32 size, HSTRING *out )
{
    if (size >= 2)
    {
        if (data[0] == 0xff && data[1] == 0xfe)
            return storage_utf16_to_hstring( data + 2, (size - 2) / 2, UnicodeEncoding_Utf16LE, out );
        if (data[0] == 0xfe && data[1] == 0xff)
            return storage_utf16_to_hstring( data + 2, (size - 2) / 2, UnicodeEncoding_Utf16BE, out );
    }
    if (size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf)
    {
        data += 3;
        size -= 3;
    }
    return storage_utf8_to_hstring( data, size, out );
}

static HRESULT read_stream( IInputStream *stream, HANDLE cancel_event, BOOL *detached, BYTE **data, UINT32 *length )
{
    IAsyncOperationWithProgress_IBuffer_UINT32 *operation;
    UINT32 allocated = 0;
    BOOL done = FALSE;
    IBuffer *request, *result;
    HRESULT hr;

    if (FAILED(hr = storage_buffer_create( READ_CHUNK_SIZE, &request ))) return hr;

    while (!done)
    {
        if (WaitForSingleObject( cancel_event, 0 ) == WAIT_OBJECT_0)
        {
            hr = E_ABORT;
            break;
        }

        operation = NULL;
        if (FAILED(hr = IBuffer_put_Length( request, 0 ))) break;
        hr = IInputStream_ReadAsync( stream, request, READ_CHUNK_SIZE, InputStreamOptions_None, &operation );
        if (SUCCEEDED(hr))
        {
            if (!operation) hr = E_UNEXPECTED;
            else
            {
                hr = finish_operation( (IUnknown *)operation, cancel_event, stream, request, detached,
                                       (void **)&result );
                if (SUCCEEDED(hr)) hr = append_buffer( result, data, length, &allocated, &done );
                if (result) IBuffer_Release( result );
            }
        }
        if (operation) IAsyncOperationWithProgress_IBuffer_UINT32_Release( operation );
        if (FAILED(hr)) break;
    }
    IBuffer_Release( request );
    return hr;
}

static HRESULT box_text( HSTRING text, PROPVARIANT *result )
{
    IPropertyValueStatics *factory;
    IInspectable *value;
    HSTRING_HEADER header;
    HSTRING name;
    HRESULT hr;

    WindowsCreateStringReference( RuntimeClass_Windows_Foundation_PropertyValue,
            ARRAY_SIZE(RuntimeClass_Windows_Foundation_PropertyValue) - 1, &header, &name );
    if (FAILED(hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&factory ))) return hr;
    hr = IPropertyValueStatics_CreateString( factory, text, &value );
    IPropertyValueStatics_Release( factory );
    if (SUCCEEDED(hr))
    {
        result->vt = VT_UNKNOWN;
        result->punkVal = (IUnknown *)value;
    }
    return hr;
}

static HRESULT read_file_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct read_context *context = impl_from_IUnknown( invoker );
    IAsyncOperation_IInputStream *operation;
    IAgileReference *opening;
    IInputStream *stream = NULL;
    BYTE *data = NULL;
    UINT32 length = 0;
    BOOL detached = FALSE;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (FAILED(hr = CoInitializeEx( NULL, COINIT_MULTITHREADED ))) return hr;
    opening = context->opening;
    context->opening = NULL;
    hr = IAgileReference_Resolve( opening, &IID_IAsyncOperation_IInputStream, (void **)&operation );
    IAgileReference_Release( opening );
    if (SUCCEEDED(hr))
    {
        hr = finish_operation( (IUnknown *)operation, context->canceled, NULL, NULL, &detached, (void **)&stream );
        IAsyncOperation_IInputStream_Release( operation );
    }
    if (SUCCEEDED(hr)) hr = read_stream( stream, context->canceled, &detached, &data, &length );
    if (stream)
    {
        if (!detached) close_input_stream( stream );
        IInputStream_Release( stream );
    }
    if (SUCCEEDED(hr) && context->binary)
    {
        IBuffer *buffer;

        if (SUCCEEDED(hr = storage_buffer_from_bytes( data, length, &buffer )))
        {
            result->vt = VT_UNKNOWN;
            result->punkVal = (IUnknown *)buffer;
        }
    }
    else if (SUCCEEDED(hr))
    {
        HSTRING text;

        if (SUCCEEDED(hr = decode_text( data, length, &text )))
        {
            hr = box_text( text, result );
            WindowsDeleteString( text );
        }
    }
    free( data );
    CoUninitialize();
    return hr;
}

static HRESULT start_read( IStorageFile *file, IAsyncOperation_HSTRING **text, IAsyncOperation_IBuffer **buffer )
{
    struct read_context *context;
    IAsyncOperation_IInputStream *opening = NULL;
    IInputStreamReference *reference;
    TP_CALLBACK_ENVIRON environment = {0};
    IAsyncInfo *info;
    HRESULT hr;

    if (!file) return E_INVALIDARG;

    if (!(context = calloc( 1, sizeof(*context) ))) return E_OUTOFMEMORY;
    context->IUnknown_iface.lpVtbl = &read_context_vtbl;
    context->ref = 1;
    if (!(context->canceled = CreateEventW( NULL, TRUE, FALSE, NULL ))
        || !(context->pool = acquire_read_pool()))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto done;
    }

    /* Opening on the initiating apartment preserves the provider's access checks. */
    if (FAILED(hr = IStorageFile_QueryInterface( file, &IID_IInputStreamReference, (void **)&reference ))) goto done;
    hr = IInputStreamReference_OpenSequentialReadAsync( reference, &opening );
    IInputStreamReference_Release( reference );
    if (FAILED(hr)) goto done;
    if (!opening)
    {
        hr = E_UNEXPECTED;
        goto done;
    }

    hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_IAsyncOperation_IInputStream, (IUnknown *)opening,
                             &context->opening );
    if (FAILED(hr)) goto done;

    environment.Version = 1;
    environment.Pool = context->pool;
    environment.u.s.LongFunction = 1;
    context->binary = !!buffer;
    if (buffer)
        hr = async_operation_buffer_create( &context->IUnknown_iface, read_file_callback, &environment,
                                            context->canceled, buffer );
    else
        hr = async_operation_hstring_create( &context->IUnknown_iface, read_file_callback, &environment,
                                             context->canceled, text );

done:
    if (opening)
    {
        if (FAILED(hr) && SUCCEEDED(IAsyncOperation_IInputStream_QueryInterface( opening, &IID_IAsyncInfo,
                                                                                (void **)&info )))
        {
            cancel_pending_operation( info );
            IAsyncInfo_Release( info );
        }
        IAsyncOperation_IInputStream_Release( opening );
    }
    IUnknown_Release( &context->IUnknown_iface );
    return hr;
}

static HRESULT WINAPI statics_ReadTextAsync( IFileIOStatics *iface, IStorageFile *file,
        IAsyncOperation_HSTRING **out )
{
    TRACE( "iface %p, file %p, out %p.\n", iface, file, out );
    if (!out) return E_POINTER;
    *out = NULL;
    return start_read( file, out, NULL );
}

static HRESULT WINAPI statics_ReadBufferAsync( IFileIOStatics *iface, IStorageFile *file,
        IAsyncOperation_IBuffer **out )
{
    TRACE( "iface %p, file %p, out %p.\n", iface, file, out );
    if (!out) return E_POINTER;
    *out = NULL;
    return start_read( file, NULL, out );
}

struct file_io_write_params
{
    IUnknown IUnknown_iface;
    LONG ref;
    BYTE *bytes;
    UINT32 count;
    HSTRING contents;
    HANDLE file;
    HRESULT open_status;
};

static void file_io_write_params_destroy( struct file_io_write_params *params )
{
    if (params->file) CloseHandle( params->file );
    free( params->bytes );
    WindowsDeleteString( params->contents );
    free( params );
}

DEFINE_ASYNC_PARAMS( file_io_write_params )

static HRESULT write_data( HANDLE file, DWORD offset, const BYTE *payload, DWORD size )
{
    LARGE_INTEGER pos;
    DWORD written;

    pos.QuadPart = offset;
    if (!SetFilePointerEx( file, pos, NULL, FILE_BEGIN )) return HRESULT_FROM_WIN32( GetLastError() );
    while (size)
    {
        if (!WriteFile( file, payload, min( size, 1024 * 1024 ), &written, NULL ))
            return HRESULT_FROM_WIN32( GetLastError() );
        if (!written) return HRESULT_FROM_WIN32( ERROR_WRITE_FAULT );
        payload += written;
        size -= written;
    }
    return SetEndOfFile( file ) ? S_OK : HRESULT_FROM_WIN32( GetLastError() );
}

static HRESULT file_io_write_bytes_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct file_io_write_params *params = file_io_write_params_from_IUnknown( param );
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (FAILED(params->open_status)) return params->open_status;
    hr = write_data( params->file, 0, params->bytes, params->count );
    CloseHandle( params->file );
    params->file = NULL;
    return hr;
}

static HRESULT WINAPI statics_WriteBytesAsync( IFileIOStatics *iface, IStorageFile *file, UINT32 count, BYTE *bytes,
                                               IAsyncAction **out )
{
    struct file_io_write_params *params;
    HRESULT hr;

    TRACE( "iface %p, file %p, count %u, bytes %p, out %p.\n", iface, file, count, bytes, out );
    if (!out) return E_POINTER;
    *out = NULL;
    if (!file || (count && !bytes)) return E_INVALIDARG;
    if (FAILED(hr = storage_check_thread_token())) return hr;
    if (!(params = file_io_write_params_alloc())) return E_OUTOFMEMORY;

    /* Capture both the caller's bytes and the local file handle before
     * dispatch. Report file errors through the asynchronous action. */
    params->open_status = storage_file_open_for_write( file, &params->file );
    if (SUCCEEDED(params->open_status) && count)
    {
        if (!(params->bytes = malloc( count ))) hr = E_OUTOFMEMORY;
        else memcpy( params->bytes, bytes, count );
    }
    params->count = count;
    if (SUCCEEDED(hr)) hr = async_write_action_create( &params->IUnknown_iface, file_io_write_bytes_callback, out );
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

static HRESULT file_io_write_text_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct file_io_write_params *params = file_io_write_params_from_IUnknown( param );
    const WCHAR *text;
    const BYTE *payload;
    UINT32 length, i;
    DWORD read, offset = 0, size = 0;
    BOOL utf16le, utf16be;
    BYTE bom[3], *buffer = NULL;
    HANDLE file;
    HRESULT hr;
    int converted;

    if (!called_async) return STATUS_PENDING;
    text = WindowsGetStringRawBuffer( params->contents, &length );
    if (length > INT_MAX) return HRESULT_FROM_WIN32( ERROR_FILE_TOO_LARGE );

    if (FAILED(params->open_status)) return params->open_status;
    file = params->file;

    if (!ReadFile( file, bom, sizeof(bom), &read, NULL ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        goto done;
    }
    utf16le = read >= 2 && bom[0] == 0xff && bom[1] == 0xfe;
    utf16be = read >= 2 && bom[0] == 0xfe && bom[1] == 0xff;
    payload = (const BYTE *)text;
    if (utf16le || utf16be)
    {
        offset = 2;
        size = length * sizeof(*text);
        if (size && utf16be)
        {
            if (!(buffer = malloc( size )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            for (i = 0; i < length; ++i)
            {
                buffer[2 * i] = text[i] >> 8;
                buffer[2 * i + 1] = text[i];
            }
            payload = buffer;
        }
    }
    else
    {
        if (read == 3 && bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf) offset = 3;
        if (length)
        {
            if (!(converted = WideCharToMultiByte( CP_UTF8, WC_ERR_INVALID_CHARS, text, length, NULL, 0, NULL, NULL )))
            {
                hr = HRESULT_FROM_WIN32( GetLastError() );
                goto done;
            }
            size = converted;
            if (!(buffer = malloc( size )))
            {
                hr = E_OUTOFMEMORY;
                goto done;
            }
            if (!WideCharToMultiByte( CP_UTF8, WC_ERR_INVALID_CHARS, text, length, (char *)buffer, size, NULL, NULL ))
            {
                hr = HRESULT_FROM_WIN32( GetLastError() );
                goto done;
            }
            payload = buffer;
        }
    }

    hr = write_data( file, offset, payload, size );

done:
    free( buffer );
    CloseHandle( file );
    params->file = NULL;
    return hr;
}

static HRESULT WINAPI statics_WriteTextAsync( IFileIOStatics *iface, IStorageFile *file, HSTRING contents,
        IAsyncAction **out )
{
    struct file_io_write_params *params;
    HRESULT hr;

    TRACE( "iface %p, file %p, out %p.\n", iface, file, out );
    if (!out) return E_POINTER;
    *out = NULL;
    if (!file) return E_INVALIDARG;
    if (FAILED(hr = storage_check_thread_token())) return hr;
    if (!(params = file_io_write_params_alloc())) return E_OUTOFMEMORY;

    if (SUCCEEDED(hr = WindowsDuplicateString( contents, &params->contents )))
    {
        params->open_status = storage_file_open_for_write( file, &params->file );
        hr = async_write_action_create( &params->IUnknown_iface, file_io_write_text_callback, out );
    }
    IUnknown_Release( &params->IUnknown_iface );
    return hr;
}

#define FILE_IO_STUB( name, args )                         \
static HRESULT WINAPI statics_##name args                   \
{                                                          \
    FIXME( "iface %p stub!\n", iface );                     \
    if (out) *out = NULL;                                   \
    return E_NOTIMPL;                                       \
}

FILE_IO_STUB( ReadTextWithEncodingAsync, (IFileIOStatics *iface, IStorageFile *file, UnicodeEncoding encoding,
        IAsyncOperation_HSTRING **out) )
FILE_IO_STUB( WriteTextWithEncodingAsync, (IFileIOStatics *iface, IStorageFile *file, HSTRING text,
        UnicodeEncoding encoding, IAsyncAction **out) )
FILE_IO_STUB( AppendTextAsync, (IFileIOStatics *iface, IStorageFile *file, HSTRING text, IAsyncAction **out) )
FILE_IO_STUB( AppendTextWithEncodingAsync, (IFileIOStatics *iface, IStorageFile *file, HSTRING text,
        UnicodeEncoding encoding, IAsyncAction **out) )
FILE_IO_STUB( ReadLinesAsync, (IFileIOStatics *iface, IStorageFile *file, IAsyncOperation_IVector_HSTRING **out) )
FILE_IO_STUB( ReadLinesWithEncodingAsync, (IFileIOStatics *iface, IStorageFile *file, UnicodeEncoding encoding,
        IAsyncOperation_IVector_HSTRING **out) )
FILE_IO_STUB( WriteLinesAsync, (IFileIOStatics *iface, IStorageFile *file, IIterable_HSTRING *lines, IAsyncAction **out) )
FILE_IO_STUB( WriteLinesWithEncodingAsync, (IFileIOStatics *iface, IStorageFile *file, IIterable_HSTRING *lines,
        UnicodeEncoding encoding, IAsyncAction **out) )
FILE_IO_STUB( AppendLinesAsync, (IFileIOStatics *iface, IStorageFile *file, IIterable_HSTRING *lines, IAsyncAction **out) )
FILE_IO_STUB( AppendLinesWithEncodingAsync, (IFileIOStatics *iface, IStorageFile *file, IIterable_HSTRING *lines,
        UnicodeEncoding encoding, IAsyncAction **out) )
FILE_IO_STUB( WriteBufferAsync, (IFileIOStatics *iface, IStorageFile *file, IBuffer *buffer, IAsyncAction **out) )

struct file_io_factory
{
    IActivationFactory IActivationFactory_iface;
    IFileIOStatics IFileIOStatics_iface;
    LONG ref;
};

static struct file_io_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct file_io_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct file_io_factory *factory = impl_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_IActivationFactory ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IFileIOStatics )) *out = &factory->IFileIOStatics_iface;
    else return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IFileIOStatics;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_Storage_FileIO,
                                ARRAY_SIZE(RuntimeClass_Windows_Storage_FileIO) - 1, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IFileIOStatics, struct file_io_factory, IActivationFactory_iface )

static const IFileIOStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_ReadTextAsync,
    statics_ReadTextWithEncodingAsync,
    statics_WriteTextAsync,
    statics_WriteTextWithEncodingAsync,
    statics_AppendTextAsync,
    statics_AppendTextWithEncodingAsync,
    statics_ReadLinesAsync,
    statics_ReadLinesWithEncodingAsync,
    statics_WriteLinesAsync,
    statics_WriteLinesWithEncodingAsync,
    statics_AppendLinesAsync,
    statics_AppendLinesWithEncodingAsync,
    statics_ReadBufferAsync,
    statics_WriteBufferAsync,
    statics_WriteBytesAsync,
};

static struct file_io_factory factory =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *file_io_activation_factory = &factory.IActivationFactory_iface;
