/* WinRT HTTP responses and content.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define WIDL_using_Windows_Storage_Streams
#include "http_private.h"
#include "http_wire.h"
#include "http_stream.h"
#include "weakref.h"
#include "wine/winrt_buffer.h"
#include <limits.h>
#include <stdint.h>
#include <wchar.h>

struct buffered_content
{
    IHttpContent IHttpContent_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    struct weak_reference_source weak;
    LONG closed;
    IHttpContentHeaderCollection *headers;
    IAgileReference *source;
    UINT32 offset, length;
    struct http_wire_body *body;
    struct http_stream *stream;
};

static struct buffered_content *content_from_iface( IHttpContent *iface )
{
    return CONTAINING_RECORD( iface, struct buffered_content, IHttpContent_iface );
}

static HRESULT WINAPI content_QueryInterface( IHttpContent *iface, REFIID iid, void **out )
{
    struct buffered_content *impl = content_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpContent )) *out = iface;
    else if (IsEqualGUID( iid, &IID_IClosable )) *out = &impl->IClosable_iface;
    else if (impl->stream && IsEqualGUID( iid, &IID_IStringable )) *out = &impl->IStringable_iface;
    else if (impl->stream && IsEqualGUID( iid, &IID_IWeakReferenceSource )) *out = &impl->weak.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;
    IHttpContent_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI content_AddRef( IHttpContent *iface )
{
    return weak_reference_strong_add_ref( &content_from_iface( iface )->weak );
}

static ULONG WINAPI content_Release( IHttpContent *iface )
{
    struct buffered_content *impl = content_from_iface( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak );

    if (!ref)
    {
        http_stream_destroy( impl->stream );
        http_wire_body_destroy( impl->body );
        if (impl->source) IAgileReference_Release( impl->source );
        if (impl->headers) IHttpContentHeaderCollection_Release( impl->headers );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI content_GetIids( IHttpContent *iface, ULONG *size, IID **out )
{
    static const IID *const types[] = {&IID_IHttpContent, &IID_IClosable};
    /* Windows lists both the default and the inherited content interface. */
    static const IID *const stream_types[] =
        {&IID_IHttpContent, &IID_IWeakReferenceSource, &IID_IHttpContent, &IID_IStringable, &IID_IClosable};

    if (content_from_iface( iface )->stream) return http_copy_iids( stream_types, ARRAY_SIZE(stream_types), size, out );
    return http_copy_iids( types, ARRAY_SIZE(types), size, out );
}

static HRESULT WINAPI content_GetRuntimeClassName( IHttpContent *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    if (content_from_iface( iface )->stream)
        return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpStreamContent,
                                    ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpStreamContent) - 1, out );
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpBufferContent,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpBufferContent) - 1, out );
}

static HRESULT WINAPI content_GetTrustLevel( IHttpContent *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

DEFINE_IINSPECTABLE_( content_close, IClosable, struct buffered_content, content_from_close,
                      IClosable_iface, &impl->IHttpContent_iface )

static BOOL content_closed( struct buffered_content *impl )
{
    return InterlockedCompareExchange( &impl->closed, 0, 0 ) != 0;
}

static HRESULT WINAPI content_close_Close( IClosable *iface )
{
    struct buffered_content *impl = content_from_close( iface );

    if (!InterlockedExchange( &impl->closed, TRUE ))
    {
        if (impl->body) http_wire_body_cancel( impl->body );
        if (impl->stream) http_stream_close( impl->stream );
    }
    return S_OK;
}

static HRESULT WINAPI content_get_Headers( IHttpContent *iface, IHttpContentHeaderCollection **out )
{
    struct buffered_content *impl = content_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (content_closed( impl )) return RO_E_CLOSED;
    IHttpContentHeaderCollection_AddRef( (*out = impl->headers) );
    return S_OK;
}

static void release_content( void *context )
{
    struct buffered_content *impl = context;
    content_Release( &impl->IHttpContent_iface );
}

static BOOL content_get_buffer( struct buffered_content *impl, const BYTE **data, UINT32 *size )
{
    if (impl->stream) return http_stream_get_buffer( impl->stream, data, size );
    return http_wire_get_buffer( impl->body, data, size );
}

static HRESULT content_buffer( struct buffered_content *impl, HANDLE cancel, const BYTE **data, UINT32 *size )
{
    if (impl->stream) return http_stream_buffer( impl->stream, cancel, data, size );
    return http_wire_buffer( impl->body, cancel, data, size );
}

/* A closed random-access input fails synchronously, before a read
 * operation is returned. A sequential input may have no known size. */
static HRESULT check_input( struct buffered_content *impl )
{
    boolean known;
    UINT64 size;

    return impl->stream ? http_stream_length( impl->stream, &size, &known ) : S_OK;
}

static HRESULT buffer_all( void *context, HANDLE cancel, struct http_async_result *out )
{
    struct buffered_content *impl = context;
    const BYTE *data;
    UINT32 length;
    HRESULT hr;

    if (SUCCEEDED(hr = content_buffer( impl, cancel, &data, &length ))) out->size = length;
    return hr;
}

static HRESULT WINAPI content_BufferAllAsync( IHttpContent *iface, IAsyncOperationWithProgress_UINT64_UINT64 **out )
{
    struct buffered_content *impl = content_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (content_closed( impl )) return RO_E_CLOSED;
    if (impl->body || impl->stream)
    {
        const BYTE *data;
        UINT32 size;
        HRESULT hr;

        if (content_get_buffer( impl, &data, &size )) return http_async_size( size, out );
        if (FAILED(hr = check_input( impl ))) return hr;
        content_AddRef( iface );
        return http_async_read_size( buffer_all, impl, release_content, out );
    }
    return http_async_size( impl->length, out );
}

HRESULT http_make_buffer( const BYTE *data, UINT32 length, IBuffer **out )
{
    struct winrt_buffer *buffer;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = winrt_buffer_create( L"Windows.Storage.Streams.IBuffer", length, &buffer ))) return hr;
    if (data)
    {
        memcpy( buffer->data, data, length );
        buffer->length = length;
    }
    *out = &buffer->IBuffer_iface;
    return S_OK;
}

static HRESULT source_bytes( struct buffered_content *impl, IBuffer *source, IBufferByteAccess **access,
                             BYTE **bytes )
{
    UINT32 capacity;
    HRESULT hr;

    *access = NULL;
    *bytes = NULL;
    if (!impl->length) return S_OK;
    if (FAILED(hr = IBuffer_get_Capacity( source, &capacity ))) return hr;
    if (impl->offset > capacity || impl->length > capacity - impl->offset) return E_INVALIDARG;
    if (FAILED(hr = IBuffer_QueryInterface( source, &IID_IBufferByteAccess, (void **)access ))) return hr;
    if (FAILED(hr = IBufferByteAccess_Buffer( *access, bytes ))) return hr;
    if (!*bytes) return E_UNEXPECTED;
    *bytes += impl->offset;
    return S_OK;
}

static HRESULT content_read_buffer( struct buffered_content *impl, IBuffer **out )
{
    IBufferByteAccess *access = NULL;
    IBuffer *source;
    UINT32 length;
    BYTE *bytes;
    HRESULT hr;

    if (impl->body || impl->stream)
    {
        const BYTE *data;

        if (!content_get_buffer( impl, &data, &length )) return E_PENDING;
        return http_make_buffer( data, length, out );
    }
    *out = NULL;
    if (FAILED(hr = IAgileReference_Resolve( impl->source, &IID_IBuffer, (void **)&source ))) return hr;
    if (SUCCEEDED(hr = IBuffer_get_Length( source, &length )))
    {
        /* The range is fixed at construction, even if the source Length changes. */
        if (!impl->offset && length == impl->length)
        {
            *out = source;
            return S_OK;
        }
        if (SUCCEEDED(hr = source_bytes( impl, source, &access, &bytes )))
            hr = http_make_buffer( bytes, impl->length, out );
    }
    if (access) IBufferByteAccess_Release( access );
    IBuffer_Release( source );
    return hr;
}

static HRESULT read_buffer( void *context, HANDLE cancel, struct http_async_result *out )
{
    struct buffered_content *impl = context;
    const BYTE *data;
    UINT32 length;
    HRESULT hr;

    if (FAILED(hr = content_buffer( impl, cancel, &data, &length ))) return hr;
    return http_make_buffer( data, length, &out->buffer );
}

static HRESULT WINAPI content_ReadAsBufferAsync( IHttpContent *iface, IAsyncOperationWithProgress_IBuffer_UINT64 **out )
{
    struct buffered_content *impl = content_from_iface( iface );
    IBuffer *buffer;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (content_closed( impl )) return RO_E_CLOSED;
    hr = content_read_buffer( impl, &buffer );
    if ((impl->body || impl->stream) && hr == E_PENDING)
    {
        if (FAILED(hr = check_input( impl ))) return hr;
        content_AddRef( iface );
        return http_async_read_buffer( read_buffer, impl, release_content, out );
    }
    if (SUCCEEDED(hr))
    {
        hr = http_async_buffer( buffer, out );
        IBuffer_Release( buffer );
    }
    return hr;
}

HRESULT http_content_read( IHttpContent *content, HANDLE cancel, UINT32 offset, BYTE *data, UINT32 count,
                           BOOL partial, UINT32 *read )
{
    struct buffered_content *impl = content_from_iface( content );
    IBufferByteAccess *access;
    IBuffer *source;
    BYTE *bytes;
    HRESULT hr;

    if (content_closed( impl )) return RO_E_CLOSED;
    if (impl->body) return http_wire_read( impl->body, cancel, offset, data, count, partial, read );
    *read = 0;
    if (impl->stream)
    {
        const BYTE *data_ptr;
        UINT32 size;

        if (!http_stream_get_buffer( impl->stream, &data_ptr, &size )) return E_UNEXPECTED;
        *read = offset < size ? min( size - offset, count ) : 0;
        if (*read) memcpy( data, data_ptr + offset, *read );
        return S_OK;
    }
    if (offset >= impl->length) return S_OK;
    if (FAILED(hr = IAgileReference_Resolve( impl->source, &IID_IBuffer, (void **)&source ))) return hr;
    if (SUCCEEDED(hr = source_bytes( impl, source, &access, &bytes )))
    {
        *read = min( impl->length - offset, count );
        memmove( data, bytes + offset, *read );
    }
    if (access) IBufferByteAccess_Release( access );
    IBuffer_Release( source );
    return hr;
}

static HRESULT WINAPI content_ReadAsInputStreamAsync( IHttpContent *iface,
        IAsyncOperationWithProgress_IInputStream_UINT64 **out )
{
    struct buffered_content *impl = content_from_iface( iface );
    const BYTE *data;
    UINT32 size;

    if (!out) return E_POINTER;
    *out = NULL;
    if (content_closed( impl )) return RO_E_CLOSED;
    if (impl->stream && !http_stream_get_buffer( impl->stream, &data, &size ))
        return http_stream_input( impl->stream, out );
    return http_input_stream_create( iface, out );
}

static const WCHAR *skip_space( const WCHAR *p )
{
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

static UINT content_charset( IHttpContentHeaderCollection *headers )
{
    HSTRING_HEADER key_ref;
    HSTRING key, value = NULL;
    IMap_HSTRING_HSTRING *map;
    const WCHAR *p, *end;
    HRESULT hr;
    UINT cp = CP_UTF8;
    SIZE_T len;

    if (FAILED(IHttpContentHeaderCollection_QueryInterface( headers, &IID_IMap_HSTRING_HSTRING, (void **)&map )))
        return cp;
    WindowsCreateStringReference( L"Content-Type", 12, &key_ref, &key );
    hr = IMap_HSTRING_HSTRING_Lookup( map, key, &value );
    IMap_HSTRING_HSTRING_Release( map );
    if (FAILED(hr)) return cp;
    p = WindowsGetStringRawBuffer( value, NULL );
    while ((p = wcschr( p, ';' )))
    {
        p = skip_space( p + 1 );
        if (wcsnicmp( p, L"charset", 7 )) continue;
        p = skip_space( p + 7 );
        if (*p != '=') continue;
        p = skip_space( p + 1 );
        if (*p == '"')
        {
            ++p;
            end = wcschr( p, '"' );
            if (!end) break;
        }
        else for (end = p; *end && *end != ';' && *end != ' ' && *end != '\t'; ++end);
        len = end - p;
        if (len == 5 && !wcsnicmp( p, L"utf-8", len )) cp = CP_UTF8;
        else if ((len == 6 && !wcsnicmp( p, L"utf-16", len )) ||
                 (len == 8 && !wcsnicmp( p, L"utf-16le", len ))) cp = 1200;
        else if (len == 8 && !wcsnicmp( p, L"utf-16be", len )) cp = 1201;
        else if (len == 10 && !wcsnicmp( p, L"iso-8859-1", len )) cp = 28591;
        else if (len == 12 && !wcsnicmp( p, L"windows-1252", len )) cp = 1252;
        else if (len == 8 && !wcsnicmp( p, L"us-ascii", len )) cp = 20127;
        else cp = UINT_MAX;
        break;
    }
    WindowsDeleteString( value );
    return cp;
}

static HRESULT decode_content( struct buffered_content *impl, const BYTE *data, UINT32 len, HSTRING *out )
{
    UINT32 count, i;
    UINT cp = content_charset( impl->headers );
    HSTRING_BUFFER buffer;
    WCHAR *chars;
    HRESULT hr;
    DWORD flags;

    *out = NULL;
    if (!len) return S_OK;
    if (len > INT_MAX) return E_OUTOFMEMORY;
    if (len >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) data += 3, len -= 3, cp = CP_UTF8;
    else if (len >= 2 && data[0] == 0xff && data[1] == 0xfe) data += 2, len -= 2, cp = 1200;
    else if (len >= 2 && data[0] == 0xfe && data[1] == 0xff) data += 2, len -= 2, cp = 1201;
    if (!len) return S_OK;
    if (cp == UINT_MAX) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (cp == 1200 || cp == 1201)
    {
        if (len % 2) return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
        count = len / 2;
        if (FAILED(hr = WindowsPreallocateStringBuffer( count, &chars, &buffer ))) return hr;
        for (i = 0; i < count; ++i)
            chars[i] = cp == 1200 ? data[2 * i] | data[2 * i + 1] << 8 : data[2 * i] << 8 | data[2 * i + 1];
    }
    else
    {
        flags = cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
        if (!(count = MultiByteToWideChar( cp, flags, (const char *)data, len, NULL, 0 )))
            return HRESULT_FROM_WIN32(GetLastError());
        if (FAILED(hr = WindowsPreallocateStringBuffer( count, &chars, &buffer ))) return hr;
        if (!MultiByteToWideChar( cp, flags, (const char *)data, len, chars, count ))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            WindowsDeleteStringBuffer( buffer );
            return hr;
        }
    }
    if (FAILED(hr = WindowsPromoteStringBuffer( buffer, out ))) WindowsDeleteStringBuffer( buffer );
    return hr;
}

static HRESULT read_string( void *context, HANDLE cancel, struct http_async_result *out )
{
    struct buffered_content *impl = context;
    const BYTE *data;
    UINT32 length;
    HRESULT hr;

    if (FAILED(hr = content_buffer( impl, cancel, &data, &length ))) return hr;
    return decode_content( impl, data, length, &out->string );
}

static HRESULT WINAPI content_ReadAsStringAsync( IHttpContent *iface, IAsyncOperationWithProgress_HSTRING_UINT64 **out )
{
    struct buffered_content *impl = content_from_iface( iface );
    IBufferByteAccess *access = NULL;
    IBuffer *source;
    BYTE *bytes;
    HSTRING value;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (content_closed( impl )) return RO_E_CLOSED;
    if (impl->body || impl->stream)
    {
        const BYTE *data;
        UINT32 length;

        if (!content_get_buffer( impl, &data, &length ))
        {
            if (FAILED(hr = check_input( impl ))) return hr;
            content_AddRef( iface );
            return http_async_read_string( read_string, impl, release_content, out );
        }
        hr = decode_content( impl, data, length, &value );
    }
    else if (SUCCEEDED(hr = IAgileReference_Resolve( impl->source, &IID_IBuffer, (void **)&source )))
    {
        if (SUCCEEDED(hr = source_bytes( impl, source, &access, &bytes )))
            hr = decode_content( impl, bytes, impl->length, &value );
        if (access) IBufferByteAccess_Release( access );
        IBuffer_Release( source );
    }
    if (SUCCEEDED(hr))
    {
        hr = http_async_string( value, out );
        WindowsDeleteString( value );
    }
    return hr;
}

static HRESULT WINAPI content_TryComputeLength( IHttpContent *iface, UINT64 *size, boolean *out )
{
    struct buffered_content *impl = content_from_iface( iface );

    if (!size || !out) return E_POINTER;
    if (content_closed( impl )) return RO_E_CLOSED;
    if (impl->stream) return http_stream_length( impl->stream, size, out );
    if (impl->body)
    {
        const BYTE *data;
        UINT32 length;

        *out = content_get_buffer( impl, &data, &length );
        *size = *out ? length : 0;
    }
    else
    {
        *size = impl->length;
        *out = TRUE;
    }
    return S_OK;
}

static HRESULT WINAPI content_WriteToStreamAsync( IHttpContent *iface, IOutputStream *stream,
        IAsyncOperationWithProgress_UINT64_UINT64 **out )
{
    struct buffered_content *impl = content_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (content_closed( impl )) return RO_E_CLOSED;
    if (impl->stream) return http_stream_write( iface, impl->stream, stream, out );
    return E_NOTIMPL;
}

DEFINE_IINSPECTABLE_( stream_string, IStringable, struct buffered_content, content_from_string,
                      IStringable_iface, &impl->IHttpContent_iface )

static HRESULT WINAPI stream_string_ToString( IStringable *iface, HSTRING *out )
{
    struct buffered_content *impl = content_from_string( iface );
    const BYTE *data;
    UINT32 size;

    if (!out) return E_POINTER;
    if (http_stream_get_buffer( impl->stream, &data, &size )) return decode_content( impl, data, size, out );
    return WindowsCreateString( L"<unbuffered>", 12, out );
}

static const IStringableVtbl stream_string_vtbl =
{
    stream_string_QueryInterface, stream_string_AddRef, stream_string_Release,
    stream_string_GetIids, stream_string_GetRuntimeClassName, stream_string_GetTrustLevel, stream_string_ToString,
};

static const IClosableVtbl content_close_vtbl =
{
    content_close_QueryInterface, content_close_AddRef, content_close_Release,
    content_close_GetIids, content_close_GetRuntimeClassName, content_close_GetTrustLevel, content_close_Close,
};

static const IHttpContentVtbl content_vtbl =
{
    content_QueryInterface, content_AddRef, content_Release, content_GetIids, content_GetRuntimeClassName,
    content_GetTrustLevel, content_get_Headers, content_BufferAllAsync, content_ReadAsBufferAsync,
    content_ReadAsInputStreamAsync, content_ReadAsStringAsync, content_TryComputeLength, content_WriteToStreamAsync,
};

static struct buffered_content *content_alloc(void)
{
    struct buffered_content *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IHttpContent_iface.lpVtbl = &content_vtbl;
    impl->IClosable_iface.lpVtbl = &content_close_vtbl;
    impl->IStringable_iface.lpVtbl = &stream_string_vtbl;
    if (FAILED(weak_reference_source_init( &impl->weak, (IUnknown *)&impl->IHttpContent_iface )))
    {
        free( impl );
        return NULL;
    }
    return impl;
}

struct typed_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
    const IID *iid;
    union
    {
        IHttpBufferContentFactory buffer;
        IHttpStreamContentFactory stream;
        IHttpResponseMessageFactory response;
    } factory;
    const WCHAR *class_name;
    HRESULT (*activate)( IInspectable **out );
};

static struct typed_factory *factory_from_activation( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct typed_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct typed_factory *impl = factory_from_activation( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IActivationFactory ) || IsEqualIID( iid, &IID_IAgileObject )) *out = iface;
    else if (IsEqualIID( iid, impl->iid )) *out = &impl->factory;
    else return E_NOINTERFACE;
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &factory_from_activation( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &factory_from_activation( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    const IID *const types[] = {&IID_IActivationFactory, factory_from_activation( iface )->iid};

    return http_copy_iids( types, ARRAY_SIZE(types), count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *out )
{
    const WCHAR *name = factory_from_activation( iface )->class_name;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!name) return E_ILLEGAL_METHOD_CALL;
    return WindowsCreateString( name, wcslen(name), out );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    struct typed_factory *impl = factory_from_activation( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    return impl->activate ? impl->activate( out ) : E_NOTIMPL;
}

DEFINE_IINSPECTABLE_( buffered_factory, IHttpBufferContentFactory, struct typed_factory,
                      factory_from_buffered, factory.buffer, &impl->IActivationFactory_iface )

static HRESULT create_buffer_content( IBuffer *source, BOOL whole, UINT32 offset, UINT32 count, IHttpContent **out )
{
    struct buffered_content *impl;
    UINT32 length;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!source) return E_INVALIDARG;
    if (FAILED(hr = IBuffer_get_Length( source, &length ))) return hr;
    if (whole) count = length;
    if (offset > length || count > length - offset) return E_INVALIDARG;
    if (!(impl = content_alloc())) return E_OUTOFMEMORY;
    impl->offset = offset;
    impl->length = count;
    if (SUCCEEDED(hr = http_content_headers_create( &impl->headers )))
        hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_IBuffer, (IUnknown *)source, &impl->source );
    if (SUCCEEDED(hr)) *out = &impl->IHttpContent_iface;
    else IHttpContent_Release( &impl->IHttpContent_iface );
    return hr;
}

static HRESULT WINAPI buffered_factory_CreateFromBuffer( IHttpBufferContentFactory *iface, IBuffer *source,
                                                         IHttpContent **out )
{
    return create_buffer_content( source, TRUE, 0, 0, out );
}

static HRESULT WINAPI buffered_factory_CreateFromBufferWithOffset( IHttpBufferContentFactory *iface, IBuffer *source,
                                                                   UINT32 offset, UINT32 count, IHttpContent **out )
{
    return create_buffer_content( source, FALSE, offset, count, out );
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface, factory_AddRef, factory_Release, factory_GetIids, factory_GetRuntimeClassName,
    factory_GetTrustLevel, factory_ActivateInstance,
};

static const IHttpBufferContentFactoryVtbl buffered_factory_vtbl =
{
    buffered_factory_QueryInterface, buffered_factory_AddRef, buffered_factory_Release, buffered_factory_GetIids,
    buffered_factory_GetRuntimeClassName, buffered_factory_GetTrustLevel, buffered_factory_CreateFromBuffer,
    buffered_factory_CreateFromBufferWithOffset,
};

static struct typed_factory buffer_factory =
{
    {&factory_vtbl}, 1, &IID_IHttpBufferContentFactory, {.buffer = {&buffered_factory_vtbl}},
    RuntimeClass_Windows_Web_Http_HttpBufferContent,
};
IActivationFactory *http_buffer_content_factory = &buffer_factory.IActivationFactory_iface;

DEFINE_IINSPECTABLE_( stream_factory, IHttpStreamContentFactory, struct typed_factory,
                      factory_from_stream, factory.stream, &impl->IActivationFactory_iface )

static HRESULT WINAPI stream_factory_CreateFromInputStream( IHttpStreamContentFactory *iface, IInputStream *input,
                                                            IHttpContent **out )
{
    struct buffered_content *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!input) return E_POINTER;
    if (!(impl = content_alloc())) return E_OUTOFMEMORY;
    if (FAILED(hr = http_content_headers_create( &impl->headers )) ||
        FAILED(hr = http_stream_create( input, &impl->stream )))
    {
        IHttpContent_Release( &impl->IHttpContent_iface );
        return hr;
    }
    *out = &impl->IHttpContent_iface;
    return S_OK;
}

static const IHttpStreamContentFactoryVtbl stream_factory_vtbl =
{
    stream_factory_QueryInterface, stream_factory_AddRef, stream_factory_Release, stream_factory_GetIids,
    stream_factory_GetRuntimeClassName, stream_factory_GetTrustLevel, stream_factory_CreateFromInputStream,
};

static struct typed_factory stream_factory =
{
    {&factory_vtbl}, 1, &IID_IHttpStreamContentFactory, {.stream = {&stream_factory_vtbl}},
};
IActivationFactory *http_stream_content_factory = &stream_factory.IActivationFactory_iface;

struct http_response
{
    IHttpResponseMessage IHttpResponseMessage_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    struct weak_reference_source weak_reference_source;
    SRWLOCK lock;
    IAgileReference *request, *content;
    IHttpResponseHeaderCollection *headers;
    HttpStatusCode status;
    HttpVersion version;
    HttpResponseMessageSource source;
    HSTRING reason;
};

static struct http_response *response_from_iface( IHttpResponseMessage *iface )
{
    return CONTAINING_RECORD( iface, struct http_response, IHttpResponseMessage_iface );
}

static HRESULT WINAPI response_QueryInterface( IHttpResponseMessage *iface, REFIID iid, void **out )
{
    struct http_response *impl = response_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpResponseMessage )) *out = iface;
    else if (IsEqualGUID( iid, &IID_IClosable )) *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable )) *out = &impl->IStringable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;
    IHttpResponseMessage_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI response_AddRef( IHttpResponseMessage *iface )
{
    return weak_reference_strong_add_ref( &response_from_iface( iface )->weak_reference_source );
}

static ULONG WINAPI response_Release( IHttpResponseMessage *iface )
{
    struct http_response *impl = response_from_iface( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        if (impl->request) IAgileReference_Release( impl->request );
        if (impl->content) IAgileReference_Release( impl->content );
        if (impl->headers) IHttpResponseHeaderCollection_Release( impl->headers );
        WindowsDeleteString( impl->reason );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI response_GetIids( IHttpResponseMessage *iface, ULONG *size, IID **out )
{
    static const IID *const types[] =
        {&IID_IHttpResponseMessage, &IID_IWeakReferenceSource, &IID_IStringable, &IID_IClosable};

    return http_copy_iids( types, ARRAY_SIZE(types), size, out );
}

static HRESULT WINAPI response_GetRuntimeClassName( IHttpResponseMessage *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpResponseMessage,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpResponseMessage) - 1, out );
}

static HRESULT WINAPI response_GetTrustLevel( IHttpResponseMessage *iface, TrustLevel *out )
{ return content_GetTrustLevel( NULL, out ); }

DEFINE_IINSPECTABLE( response_close, IClosable, struct http_response, IHttpResponseMessage_iface )
DEFINE_IINSPECTABLE( response_string, IStringable, struct http_response, IHttpResponseMessage_iface )

static HRESULT response_get_object( struct http_response *impl, IAgileReference **member, REFIID iid, void **out )
{
    IAgileReference *ref = NULL;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &impl->lock );
    if ((ref = *member)) IAgileReference_AddRef( ref );
    ReleaseSRWLockShared( &impl->lock );
    if (ref)
    {
        hr = IAgileReference_Resolve( ref, iid, out );
        IAgileReference_Release( ref );
    }
    return hr;
}

static HRESULT response_put_object( struct http_response *impl, IAgileReference **member, REFIID iid, IUnknown *value )
{
    IAgileReference *ref = NULL, *old = NULL;
    HRESULT hr = S_OK;

    if (value && FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, iid, value, &ref ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    old = *member;
    *member = ref;
    ReleaseSRWLockExclusive( &impl->lock );
    if (old) IAgileReference_Release( old );
    return hr;
}

#define RESPONSE_OBJECT(name, type, field) \
    static HRESULT WINAPI response_get_##name( IHttpResponseMessage *iface, type **out ) \
    { struct http_response *impl = response_from_iface( iface ); \
      return response_get_object( impl, &impl->field, &IID_##type, (void **)out ); } \
    static HRESULT WINAPI response_put_##name( IHttpResponseMessage *iface, type *value ) \
    { struct http_response *impl = response_from_iface( iface ); \
      return response_put_object( impl, &impl->field, &IID_##type, (IUnknown *)value ); }

RESPONSE_OBJECT( Content, IHttpContent, content )
RESPONSE_OBJECT( RequestMessage, IHttpRequestMessage, request )

#define RESPONSE_PROPERTY(name, type, field, valid) \
    static HRESULT WINAPI response_get_##name( IHttpResponseMessage *iface, type *out ) \
    { \
        struct http_response *impl = response_from_iface( iface ); \
        if (!out) return E_POINTER; \
        AcquireSRWLockShared( &impl->lock ); \
        *out = impl->field; \
        ReleaseSRWLockShared( &impl->lock ); \
        return S_OK; \
    } \
    static HRESULT WINAPI response_put_##name( IHttpResponseMessage *iface, type value ) \
    { \
        struct http_response *impl = response_from_iface( iface ); \
        if (!(valid)) return E_INVALIDARG; \
        AcquireSRWLockExclusive( &impl->lock ); \
        impl->field = value; \
        ReleaseSRWLockExclusive( &impl->lock ); \
        return S_OK; \
    }

RESPONSE_PROPERTY( Source, HttpResponseMessageSource, source,
                   value >= HttpResponseMessageSource_None && value <= HttpResponseMessageSource_Network )
RESPONSE_PROPERTY( Version, HttpVersion, version, value >= HttpVersion_None && value <= HttpVersion_Http20 )
RESPONSE_PROPERTY( StatusCode, HttpStatusCode, status, TRUE )

static HRESULT WINAPI response_get_Headers( IHttpResponseMessage *iface, IHttpResponseHeaderCollection **out )
{
    struct http_response *impl = response_from_iface( iface );

    if (!out) return E_POINTER;
    IHttpResponseHeaderCollection_AddRef( (*out = impl->headers) );
    return S_OK;
}

static HRESULT WINAPI response_get_IsSuccessStatusCode( IHttpResponseMessage *iface, boolean *out )
{
    HttpStatusCode status;
    HRESULT hr;

    if (!out) return E_POINTER;
    if (SUCCEEDED(hr = response_get_StatusCode( iface, &status ))) *out = status >= 200 && status < 300;
    return hr;
}

static HRESULT WINAPI response_get_ReasonPhrase( IHttpResponseMessage *iface, HSTRING *out )
{
    struct http_response *impl = response_from_iface( iface );
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &impl->lock );
    hr = WindowsDuplicateString( impl->reason, out );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI response_put_ReasonPhrase( IHttpResponseMessage *iface, HSTRING value )
{
    struct http_response *impl = response_from_iface( iface );
    HSTRING copy = NULL, old = NULL;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->reason;
    impl->reason = copy;
    ReleaseSRWLockExclusive( &impl->lock );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI response_EnsureSuccessStatusCode( IHttpResponseMessage *iface, IHttpResponseMessage **out )
{
    HttpStatusCode status;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = response_get_StatusCode( iface, &status ))) return hr;
    if (status < 200 || status >= 300) return MAKE_HRESULT( SEVERITY_ERROR, FACILITY_HTTP, status );
    IHttpResponseMessage_AddRef( (*out = iface) );
    return S_OK;
}

static HRESULT WINAPI response_close_Close( IClosable *iface )
{
    /* On Windows the message remains mutable and its content stays open. */
    return S_OK;
}

struct description
{
    WCHAR *text;
    SIZE_T length, capacity;
};

static HRESULT append_text( struct description *desc, const WCHAR *text, UINT32 count )
{
    UINT64 length = (UINT64)desc->length + count;

    if (!count) return S_OK;
    if (length > desc->capacity)
    {
        UINT64 capacity = max( length, max( 128, (UINT64)desc->capacity * 2 ) );
        WCHAR *tmp;

        if (capacity >= UINT_MAX || capacity >= PTRDIFF_MAX / sizeof(WCHAR)) return E_OUTOFMEMORY;
        if (!(tmp = realloc( desc->text, capacity * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        desc->capacity = capacity;
        desc->text = tmp;
    }
    memcpy( desc->text + desc->length, text, count * sizeof(WCHAR) );
    desc->length = length;
    return S_OK;
}

static HRESULT append_string( struct description *desc, HSTRING str )
{
    UINT32 length;
    const WCHAR *text = WindowsGetStringRawBuffer( str, &length );

    return append_text( desc, text, length );
}

static HRESULT describe_header( void *context, HSTRING name, HSTRING value )
{
    struct description *desc = context;
    HRESULT hr;

    if (FAILED(hr = append_text( desc, L"  ", 2 )) ||
        FAILED(hr = append_string( desc, name )) ||
        FAILED(hr = append_text( desc, L": ", 2 )) ||
        FAILED(hr = append_string( desc, value ))) return hr;
    return append_text( desc, L"\r\n", 2 );
}

static HRESULT describe_headers( struct description *desc, IUnknown *headers )
{
    HRESULT hr;

    if (FAILED(hr = append_text( desc, L"{\r\n", 3 )) ||
        FAILED(hr = http_enum_headers( headers, describe_header, desc ))) return hr;
    return append_text( desc, L"}", 1 );
}

static HRESULT WINAPI response_string_ToString( IStringable *iface, HSTRING *out )
{
    struct http_response *impl = impl_from_IStringable( iface );
    IHttpContentHeaderCollection *headers = NULL;
    struct description desc = {0};
    IAgileReference *ref = NULL;
    IHttpContent *content = NULL;
    HSTRING reason, name = NULL;
    HttpStatusCode status;
    HttpVersion version;
    WCHAR text[48];
    HRESULT hr;
    int count;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &impl->lock );
    status = impl->status;
    version = impl->version;
    hr = WindowsDuplicateString( impl->reason, &reason );
    if (SUCCEEDED(hr) && (ref = impl->content)) IAgileReference_AddRef( ref );
    ReleaseSRWLockShared( &impl->lock );
    if (FAILED(hr)) return hr;

    count = swprintf( text, ARRAY_SIZE(text), L"StatusCode: %u, ReasonPhrase: '", (unsigned short)status );
    if (FAILED(hr = append_text( &desc, text, count )) || FAILED(hr = append_string( &desc, reason ))) goto done;
    count = swprintf( text, ARRAY_SIZE(text), L"', Version: %u, Content: ", version );
    if (FAILED(hr = append_text( &desc, text, count ))) goto done;
    if (ref)
    {
        if (FAILED(hr = IAgileReference_Resolve( ref, &IID_IHttpContent, (void **)&content )) ||
            FAILED(hr = IHttpContent_GetRuntimeClassName( content, &name )) ||
            FAILED(hr = append_string( &desc, name )) ||
            FAILED(hr = IHttpContent_get_Headers( content, &headers ))) goto done;
    }
    else if (FAILED(hr = append_text( &desc, L"<null>", 6 ))) goto done;
    if (FAILED(hr = append_text( &desc, L", Headers:\r\n", 12 )) ||
        FAILED(hr = describe_headers( &desc, (IUnknown *)impl->headers ))) goto done;
    if (headers && FAILED(hr = describe_headers( &desc, (IUnknown *)headers ))) goto done;
    hr = WindowsCreateString( desc.text, desc.length, out );

done:
    if (headers) IHttpContentHeaderCollection_Release( headers );
    if (content) IHttpContent_Release( content );
    if (ref) IAgileReference_Release( ref );
    WindowsDeleteString( name );
    WindowsDeleteString( reason );
    free( desc.text );
    return hr;
}

static const IClosableVtbl response_close_vtbl =
{
    response_close_QueryInterface, response_close_AddRef, response_close_Release,
    response_close_GetIids, response_close_GetRuntimeClassName, response_close_GetTrustLevel, response_close_Close,
};

static const IStringableVtbl response_string_vtbl =
{
    response_string_QueryInterface, response_string_AddRef, response_string_Release,
    response_string_GetIids, response_string_GetRuntimeClassName, response_string_GetTrustLevel, response_string_ToString,
};

static const IHttpResponseMessageVtbl response_vtbl =
{
    response_QueryInterface, response_AddRef, response_Release, response_GetIids, response_GetRuntimeClassName,
    response_GetTrustLevel, response_get_Content, response_put_Content, response_get_Headers,
    response_get_IsSuccessStatusCode, response_get_ReasonPhrase, response_put_ReasonPhrase, response_get_RequestMessage,
    response_put_RequestMessage, response_get_Source, response_put_Source, response_get_StatusCode, response_put_StatusCode,
    response_get_Version, response_put_Version, response_EnsureSuccessStatusCode,
};

static HRESULT response_alloc( HttpStatusCode status, struct http_response **out )
{
    struct http_response *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpResponseMessage_iface.lpVtbl = &response_vtbl;
    impl->IClosable_iface.lpVtbl = &response_close_vtbl;
    impl->IStringable_iface.lpVtbl = &response_string_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IHttpResponseMessage_iface )))
    {
        free( impl );
        return hr;
    }
    impl->status = status;
    *out = impl;
    return S_OK;
}

DEFINE_IINSPECTABLE_( response_factory, IHttpResponseMessageFactory, struct typed_factory,
                      factory_from_response, factory.response, &impl->IActivationFactory_iface )

static HRESULT WINAPI response_factory_Create( IHttpResponseMessageFactory *iface, HttpStatusCode status,
                                                IHttpResponseMessage **out )
{
    struct http_response *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = response_alloc( status, &impl ))) return hr;
    if (FAILED(hr = http_response_headers_create_empty( &impl->headers )))
    {
        IHttpResponseMessage_Release( &impl->IHttpResponseMessage_iface );
        return hr;
    }
    *out = &impl->IHttpResponseMessage_iface;
    return S_OK;
}

static HRESULT response_activate( IInspectable **out )
{
    return response_factory_Create( NULL, HttpStatusCode_Ok, (IHttpResponseMessage **)out );
}

static const IHttpResponseMessageFactoryVtbl response_factory_vtbl =
{
    response_factory_QueryInterface, response_factory_AddRef, response_factory_Release, response_factory_GetIids,
    response_factory_GetRuntimeClassName, response_factory_GetTrustLevel, response_factory_Create,
};

static struct typed_factory response_factory =
{
    {&factory_vtbl}, 1, &IID_IHttpResponseMessageFactory, {.response = {&response_factory_vtbl}},
    NULL, response_activate,
};
IActivationFactory *http_response_message_factory = &response_factory.IActivationFactory_iface;

HRESULT http_response_create( struct http_wire_response *wire, IAgileReference *request, IHttpResponseMessage **out )
{
    IHttpContentHeaderCollection *headers = NULL;
    struct buffered_content *content = NULL;
    struct http_response *impl;
    HRESULT hr;

    *out = NULL;
    if (!wire->version || wire->status < 100 || wire->status > 599 || !wire->body) return E_UNEXPECTED;
    if (FAILED(hr = response_alloc( wire->status, &impl ))) return hr;
    impl->source = HttpResponseMessageSource_Network;
    if (!wcscmp( wire->version, L"HTTP/1.0" )) impl->version = HttpVersion_Http10;
    else if (!wcscmp( wire->version, L"HTTP/1.1" )) impl->version = HttpVersion_Http11;
    else if (!wcscmp( wire->version, L"HTTP/2" ) || !wcscmp( wire->version, L"HTTP/2.0" )) impl->version = HttpVersion_Http20;
    else
    {
        hr = E_UNEXPECTED;
        goto done;
    }

    if (wire->reason && FAILED(hr = WindowsCreateString( wire->reason, wcslen( wire->reason ), &impl->reason ))) goto done;
    if (FAILED(hr = http_response_headers_create( wire->headers, wire->decompressed, &impl->headers, &headers ))) goto done;
    if (!(content = content_alloc()))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    content->headers = headers;
    headers = NULL;
    content->body = wire->body;
    wire->body = NULL;
    if (FAILED(hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_IHttpContent,
            (IUnknown *)&content->IHttpContent_iface, &impl->content ))) goto done;
    IAgileReference_AddRef( (impl->request = request) );
    *out = &impl->IHttpResponseMessage_iface;
    hr = S_OK;

done:
    if (headers) IHttpContentHeaderCollection_Release( headers );
    if (content) IHttpContent_Release( &content->IHttpContent_iface );
    if (FAILED(hr)) response_Release( &impl->IHttpResponseMessage_iface );
    return hr;
}
