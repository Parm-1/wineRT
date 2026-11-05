/* WinRT Windows.Storage.Streams.DataReader implementation
 *
 * Copyright 2026 Parminder Sandhal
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

#include <limits.h>

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

struct data_reader
{
    IDataReader IDataReader_iface;
    IClosable IClosable_iface;
    struct weak_reference_source weak_reference_source;
    SRWLOCK lock;
    LONG read_active;

    IBuffer *buffer;
    const BYTE *data;
    UINT32 length;
    UINT32 offset;
    UnicodeEncoding unicode_encoding;
    ByteOrder byte_order;
    InputStreamOptions input_stream_options;
    BOOL closed;
};

static inline struct data_reader *impl_from_IDataReader( IDataReader *iface )
{
    return CONTAINING_RECORD( iface, struct data_reader, IDataReader_iface );
}

static HRESULT data_reader_begin_read( struct data_reader *impl )
{
    if (InterlockedCompareExchange( &impl->read_active, 1, 0 ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_OPERATION );

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed)
    {
        ReleaseSRWLockExclusive( &impl->lock );
        InterlockedExchange( &impl->read_active, 0 );
        return RO_E_CLOSED;
    }

    return S_OK;
}

static void data_reader_end_read( struct data_reader *impl )
{
    ReleaseSRWLockExclusive( &impl->lock );
    InterlockedExchange( &impl->read_active, 0 );
}

static HRESULT data_reader_require_locked( struct data_reader *impl, UINT32 count )
{
    if (count > impl->length - impl->offset)
        return E_BOUNDS;
    return S_OK;
}

static HRESULT WINAPI data_reader_QueryInterface( IDataReader *iface, REFIID iid, void **out )
{
    struct data_reader *impl = impl_from_IDataReader( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IDataReader ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = &impl->IDataReader_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
        return E_NOINTERFACE;

    weak_reference_strong_add_ref( &impl->weak_reference_source );
    return S_OK;
}

static ULONG WINAPI data_reader_AddRef( IDataReader *iface )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI data_reader_Release( IDataReader *iface )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        if (impl->buffer) IBuffer_Release( impl->buffer );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI data_reader_GetIids( IDataReader *iface, ULONG *iid_count, IID **iids )
{
    IID *values;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    *iids = NULL;

    if (!(values = CoTaskMemAlloc( 4 * sizeof(*values) ))) return E_OUTOFMEMORY;
    values[0] = IID_IDataReader;
    values[1] = IID_IWeakReferenceSource;
    values[2] = IID_IInspectable;
    values[3] = IID_IClosable;
    *iid_count = 4;
    *iids = values;
    return S_OK;
}

static HRESULT WINAPI data_reader_GetRuntimeClassName( IDataReader *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );

    if (!class_name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Storage_Streams_DataReader,
            ARRAY_SIZE(RuntimeClass_Windows_Storage_Streams_DataReader) - 1, class_name );
}

static HRESULT WINAPI data_reader_GetTrustLevel( IDataReader *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );

    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI data_reader_get_UnconsumedBufferLength( IDataReader *iface, UINT32 *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = 0;

    AcquireSRWLockShared( &impl->lock );
    if (impl->closed)
        hr = RO_E_CLOSED;
    else
        *value = impl->length - impl->offset;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI data_reader_get_UnicodeEncoding( IDataReader *iface, UnicodeEncoding *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = 0;

    AcquireSRWLockShared( &impl->lock );
    if (impl->closed)
        hr = RO_E_CLOSED;
    else
        *value = impl->unicode_encoding;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI data_reader_put_UnicodeEncoding( IDataReader *iface, UnicodeEncoding value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %u.\n", iface, value );

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed)
        hr = RO_E_CLOSED;
    else if (value < UnicodeEncoding_Utf8 || value > UnicodeEncoding_Utf16BE)
        hr = E_INVALIDARG;
    else
        impl->unicode_encoding = value;
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI data_reader_get_ByteOrder( IDataReader *iface, ByteOrder *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = 0;

    AcquireSRWLockShared( &impl->lock );
    if (impl->closed)
        hr = RO_E_CLOSED;
    else
        *value = impl->byte_order;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI data_reader_put_ByteOrder( IDataReader *iface, ByteOrder value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %u.\n", iface, value );

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed)
        hr = RO_E_CLOSED;
    else if (value < ByteOrder_LittleEndian || value > ByteOrder_BigEndian)
        hr = E_INVALIDARG;
    else
        impl->byte_order = value;
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI data_reader_get_InputStreamOptions( IDataReader *iface, InputStreamOptions *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = 0;

    AcquireSRWLockShared( &impl->lock );
    if (impl->closed)
        hr = RO_E_CLOSED;
    else
        *value = impl->input_stream_options;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI data_reader_put_InputStreamOptions( IDataReader *iface, InputStreamOptions value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %#x.\n", iface, value );

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->closed)
        hr = RO_E_CLOSED;
    else if ((unsigned int)value & ~(InputStreamOptions_Partial | InputStreamOptions_ReadAhead))
        hr = E_INVALIDARG;
    else
        impl->input_stream_options = value;
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI data_reader_ReadByte( IDataReader *iface, BYTE *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = 0;
    if (FAILED(hr = data_reader_begin_read( impl ))) return hr;

    if (SUCCEEDED(hr = data_reader_require_locked( impl, 1 )))
        *value = impl->data[impl->offset++];

    data_reader_end_read( impl );
    return hr;
}

static HRESULT WINAPI data_reader_ReadBytes( IDataReader *iface, UINT32 count, BYTE *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    HRESULT hr;

    TRACE( "iface %p, count %u, value %p.\n", iface, count, value );

    if (count && !value) return E_POINTER;
    if (FAILED(hr = data_reader_begin_read( impl ))) return hr;

    if (SUCCEEDED(hr = data_reader_require_locked( impl, count )))
    {
        if (count) memcpy( value, impl->data + impl->offset, count );
        impl->offset += count;
    }

    data_reader_end_read( impl );
    return hr;
}

static HRESULT data_reader_unimplemented_read( struct data_reader *impl )
{
    HRESULT hr;

    if (FAILED(hr = data_reader_begin_read( impl ))) return hr;
    data_reader_end_read( impl );
    return E_NOTIMPL;
}

static HRESULT WINAPI data_reader_ReadBuffer( IDataReader *iface, UINT32 count, IBuffer **value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );

    TRACE( "iface %p, count %u, value %p.\n", iface, count, value );

    if (!value) return E_POINTER;
    *value = NULL;
    FIXME( "ReadBuffer is not implemented.\n" );
    return data_reader_unimplemented_read( impl );
}

#define DEFINE_DATA_READER_STUB(name,type) \
    static HRESULT WINAPI data_reader_##name( IDataReader *iface, type *value ) \
    { \
        struct data_reader *impl = impl_from_IDataReader( iface ); \
        if (!value) return E_POINTER; \
        memset( value, 0, sizeof(*value) ); \
        FIXME( #name " is not implemented.\n" ); \
        return data_reader_unimplemented_read( impl ); \
    }

DEFINE_DATA_READER_STUB(ReadBoolean, boolean)
DEFINE_DATA_READER_STUB(ReadGuid, GUID)
DEFINE_DATA_READER_STUB(ReadInt16, INT16)
DEFINE_DATA_READER_STUB(ReadInt32, INT32)
DEFINE_DATA_READER_STUB(ReadInt64, INT64)

static HRESULT WINAPI data_reader_ReadUInt16( IDataReader *iface, UINT16 *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    const BYTE *data;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = 0;
    if (FAILED(hr = data_reader_begin_read( impl ))) return hr;

    if (SUCCEEDED(hr = data_reader_require_locked( impl, sizeof(*value) )))
    {
        data = impl->data + impl->offset;
        if (impl->byte_order == ByteOrder_BigEndian)
            *value = ((UINT16)data[0] << 8) | data[1];
        else
            *value = ((UINT16)data[1] << 8) | data[0];
        impl->offset += sizeof(*value);
    }

    data_reader_end_read( impl );
    return hr;
}

DEFINE_DATA_READER_STUB(ReadUInt32, UINT32)
DEFINE_DATA_READER_STUB(ReadUInt64, UINT64)
DEFINE_DATA_READER_STUB(ReadSingle, FLOAT)
DEFINE_DATA_READER_STUB(ReadDouble, DOUBLE)

static HRESULT data_reader_utf8_to_hstring( const BYTE *data, UINT32 count, HSTRING *value )
{
    WCHAR *buffer;
    int length;
    HRESULT hr;

    if (!count) return WindowsCreateString( NULL, 0, value );
    if (count > INT_MAX) return E_INVALIDARG;

    if (!(length = MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS,
            (const char *)data, count, NULL, 0 )))
        return HRESULT_FROM_WIN32( GetLastError() );
    if ((size_t)length > ~(size_t)0 / sizeof(*buffer)) return E_OUTOFMEMORY;
    if (!(buffer = malloc( length * sizeof(*buffer) ))) return E_OUTOFMEMORY;

    if (!MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS,
            (const char *)data, count, buffer, length ))
        hr = HRESULT_FROM_WIN32( GetLastError() );
    else
        hr = WindowsCreateString( buffer, length, value );
    free( buffer );
    return hr;
}

static HRESULT data_reader_utf16_to_hstring( const BYTE *data, UINT32 count,
        UnicodeEncoding encoding, HSTRING *value )
{
    WCHAR *buffer;
    UINT32 i;
    HRESULT hr;

    if (!count) return WindowsCreateString( NULL, 0, value );
    if (!(buffer = malloc( (size_t)count * sizeof(*buffer) ))) return E_OUTOFMEMORY;

    if (encoding == UnicodeEncoding_Utf16LE)
        for (i = 0; i < count; ++i)
            buffer[i] = data[i * 2] | ((UINT16)data[i * 2 + 1] << 8);
    else
        for (i = 0; i < count; ++i)
            buffer[i] = ((UINT16)data[i * 2] << 8) | data[i * 2 + 1];

    hr = WindowsCreateString( buffer, count, value );
    free( buffer );
    return hr;
}

static HRESULT WINAPI data_reader_ReadString( IDataReader *iface, UINT32 count, HSTRING *value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );
    UINT32 byte_count;
    HRESULT hr;

    TRACE( "iface %p, count %u, value %p.\n", iface, count, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = data_reader_begin_read( impl ))) return hr;

    if (impl->unicode_encoding == UnicodeEncoding_Utf8)
        byte_count = count;
    else if (count > ~(UINT32)0 / sizeof(WCHAR))
    {
        hr = E_BOUNDS;
        goto done;
    }
    else
        byte_count = count * sizeof(WCHAR);

    if (FAILED(hr = data_reader_require_locked( impl, byte_count ))) goto done;

    if (!byte_count)
    {
        hr = WindowsCreateString( NULL, 0, value );
        goto done;
    }

    if (impl->unicode_encoding == UnicodeEncoding_Utf8)
        hr = data_reader_utf8_to_hstring( impl->data + impl->offset, count, value );
    else
        hr = data_reader_utf16_to_hstring( impl->data + impl->offset, count,
                impl->unicode_encoding, value );
    if (SUCCEEDED(hr)) impl->offset += byte_count;

done:
    data_reader_end_read( impl );
    return hr;
}

DEFINE_DATA_READER_STUB(ReadDateTime, DateTime)
DEFINE_DATA_READER_STUB(ReadTimeSpan, TimeSpan)

static HRESULT WINAPI data_reader_LoadAsync( IDataReader *iface, UINT32 count, IAsyncOperation_UINT32 **value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );

    TRACE( "iface %p, count %u, value %p.\n", iface, count, value );

    if (!value) return E_POINTER;
    *value = NULL;
    FIXME( "LoadAsync is not implemented.\n" );
    return data_reader_unimplemented_read( impl );
}

static HRESULT data_reader_unimplemented_resource_method( struct data_reader *impl )
{
    HRESULT hr;

    if (FAILED(hr = data_reader_begin_read( impl ))) return hr;
    data_reader_end_read( impl );
    return E_NOTIMPL;
}

static HRESULT WINAPI data_reader_DetachBuffer( IDataReader *iface, IBuffer **value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    FIXME( "DetachBuffer is not implemented.\n" );
    return data_reader_unimplemented_resource_method( impl );
}

static HRESULT WINAPI data_reader_DetachStream( IDataReader *iface, IInputStream **value )
{
    struct data_reader *impl = impl_from_IDataReader( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    FIXME( "DetachStream is not implemented.\n" );
    return data_reader_unimplemented_resource_method( impl );
}

static const struct IDataReaderVtbl data_reader_vtbl =
{
    data_reader_QueryInterface,
    data_reader_AddRef,
    data_reader_Release,
    data_reader_GetIids,
    data_reader_GetRuntimeClassName,
    data_reader_GetTrustLevel,
    data_reader_get_UnconsumedBufferLength,
    data_reader_get_UnicodeEncoding,
    data_reader_put_UnicodeEncoding,
    data_reader_get_ByteOrder,
    data_reader_put_ByteOrder,
    data_reader_get_InputStreamOptions,
    data_reader_put_InputStreamOptions,
    data_reader_ReadByte,
    data_reader_ReadBytes,
    data_reader_ReadBuffer,
    data_reader_ReadBoolean,
    data_reader_ReadGuid,
    data_reader_ReadInt16,
    data_reader_ReadInt32,
    data_reader_ReadInt64,
    data_reader_ReadUInt16,
    data_reader_ReadUInt32,
    data_reader_ReadUInt64,
    data_reader_ReadSingle,
    data_reader_ReadDouble,
    data_reader_ReadString,
    data_reader_ReadDateTime,
    data_reader_ReadTimeSpan,
    data_reader_LoadAsync,
    data_reader_DetachBuffer,
    data_reader_DetachStream,
};

DEFINE_IINSPECTABLE( data_reader_closable, IClosable, struct data_reader, IDataReader_iface )

static HRESULT WINAPI data_reader_closable_Close( IClosable *iface )
{
    struct data_reader *impl = impl_from_IClosable( iface );
    IBuffer *buffer = NULL;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    if (!impl->closed)
    {
        impl->closed = TRUE;
        buffer = impl->buffer;
        impl->buffer = NULL;
        impl->data = NULL;
        impl->length = 0;
        impl->offset = 0;
    }
    ReleaseSRWLockExclusive( &impl->lock );

    if (buffer) IBuffer_Release( buffer );
    return S_OK;
}

static const struct IClosableVtbl data_reader_closable_vtbl =
{
    data_reader_closable_QueryInterface,
    data_reader_closable_AddRef,
    data_reader_closable_Release,
    data_reader_closable_GetIids,
    data_reader_closable_GetRuntimeClassName,
    data_reader_closable_GetTrustLevel,
    data_reader_closable_Close,
};

struct data_reader_statics
{
    IActivationFactory IActivationFactory_iface;
    IDataReaderFactory IDataReaderFactory_iface;
    IDataReaderStatics IDataReaderStatics_iface;
    LONG ref;
};

static inline struct data_reader_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct data_reader_statics, IActivationFactory_iface );
}

static HRESULT WINAPI data_reader_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct data_reader_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IDataReaderFactory ))
        *out = &impl->IDataReaderFactory_iface;
    else if (IsEqualGUID( iid, &IID_IDataReaderStatics ))
        *out = &impl->IDataReaderStatics_iface;
    else
        return E_NOINTERFACE;

    IActivationFactory_AddRef( &impl->IActivationFactory_iface );
    return S_OK;
}

static ULONG WINAPI data_reader_factory_AddRef( IActivationFactory *iface )
{
    struct data_reader_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI data_reader_factory_Release( IActivationFactory *iface )
{
    struct data_reader_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI data_reader_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID *values;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    *iids = NULL;

    if (!(values = CoTaskMemAlloc( 3 * sizeof(*values) ))) return E_OUTOFMEMORY;
    values[0] = IID_IActivationFactory;
    values[1] = IID_IDataReaderFactory;
    values[2] = IID_IDataReaderStatics;
    *iid_count = 3;
    *iids = values;
    return S_OK;
}

static HRESULT WINAPI data_reader_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );

    if (!class_name) return E_POINTER;
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI data_reader_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );

    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI data_reader_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl data_reader_factory_vtbl =
{
    data_reader_factory_QueryInterface,
    data_reader_factory_AddRef,
    data_reader_factory_Release,
    data_reader_factory_GetIids,
    data_reader_factory_GetRuntimeClassName,
    data_reader_factory_GetTrustLevel,
    data_reader_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( data_reader_instance_factory, IDataReaderFactory, struct data_reader_statics,
        IActivationFactory_iface )

static HRESULT WINAPI data_reader_instance_factory_CreateDataReader( IDataReaderFactory *iface,
        IInputStream *stream, IDataReader **reader )
{
    TRACE( "iface %p, stream %p, reader %p.\n", iface, stream, reader );

    if (!reader) return E_POINTER;
    *reader = NULL;
    return E_NOTIMPL;
}

static const struct IDataReaderFactoryVtbl data_reader_instance_factory_vtbl =
{
    data_reader_instance_factory_QueryInterface,
    data_reader_instance_factory_AddRef,
    data_reader_instance_factory_Release,
    data_reader_instance_factory_GetIids,
    data_reader_instance_factory_GetRuntimeClassName,
    data_reader_instance_factory_GetTrustLevel,
    data_reader_instance_factory_CreateDataReader,
};

DEFINE_IINSPECTABLE( data_reader_statics, IDataReaderStatics, struct data_reader_statics,
        IActivationFactory_iface )

static HRESULT WINAPI data_reader_statics_FromBuffer( IDataReaderStatics *iface,
        IBuffer *buffer, IDataReader **reader )
{
    IBufferByteAccess *access = NULL;
    struct data_reader *impl;
    BYTE *data;
    UINT32 length;
    HRESULT hr;

    TRACE( "iface %p, buffer %p, reader %p.\n", iface, buffer, reader );

    if (!reader) return E_POINTER;
    *reader = NULL;
    if (!buffer) return E_INVALIDARG;

    if (FAILED(hr = IBuffer_get_Length( buffer, &length ))) return hr;
    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return hr;
    hr = IBufferByteAccess_Buffer( access, &data );
    IBufferByteAccess_Release( access );
    if (FAILED(hr)) return hr;
    if (length && !data) return E_UNEXPECTED;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IDataReader_iface.lpVtbl = &data_reader_vtbl;
    impl->IClosable_iface.lpVtbl = &data_reader_closable_vtbl;
    InitializeSRWLock( &impl->lock );
    impl->buffer = buffer;
    impl->data = data;
    impl->length = length;
    impl->unicode_encoding = UnicodeEncoding_Utf8;
    impl->byte_order = ByteOrder_BigEndian;
    impl->input_stream_options = InputStreamOptions_None;
    IBuffer_AddRef( buffer );

    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
            (IUnknown *)&impl->IDataReader_iface )))
    {
        IBuffer_Release( buffer );
        free( impl );
        return hr;
    }

    *reader = &impl->IDataReader_iface;
    return S_OK;
}

static const struct IDataReaderStaticsVtbl data_reader_statics_vtbl =
{
    data_reader_statics_QueryInterface,
    data_reader_statics_AddRef,
    data_reader_statics_Release,
    data_reader_statics_GetIids,
    data_reader_statics_GetRuntimeClassName,
    data_reader_statics_GetTrustLevel,
    data_reader_statics_FromBuffer,
};

static struct data_reader_statics data_reader_statics_object =
{
    {&data_reader_factory_vtbl},
    {&data_reader_instance_factory_vtbl},
    {&data_reader_statics_vtbl},
};

IActivationFactory *data_reader_activation_factory = &data_reader_statics_object.IActivationFactory_iface;
