/* WinRT HashAlgorithmProvider and CryptographicHash
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "cryptowinrt_private.h"
#include "bcrypt.h"
#include "objbase.h"
#include "robuffer.h"
#include "weakref.h"

extern IActivationFactory *buffer_activation_factory;

static const struct hash_algorithm
{
    const WCHAR *name;
    BCRYPT_ALG_HANDLE handle;
} hash_algorithms[] =
{
    { BCRYPT_MD5_ALGORITHM, BCRYPT_MD5_ALG_HANDLE },
    { BCRYPT_SHA1_ALGORITHM, BCRYPT_SHA1_ALG_HANDLE },
    { BCRYPT_SHA256_ALGORITHM, BCRYPT_SHA256_ALG_HANDLE },
    { BCRYPT_SHA384_ALGORITHM, BCRYPT_SHA384_ALG_HANDLE },
    { BCRYPT_SHA512_ALGORITHM, BCRYPT_SHA512_ALG_HANDLE },
};

struct hash_computation
{
    IHashComputation IHashComputation_iface;
    struct weak_reference_source weak_source;
    BCRYPT_HASH_HANDLE handle;
    UINT32 length;
    SRWLOCK lock;
};

struct hash_provider
{
    IHashAlgorithmProvider IHashAlgorithmProvider_iface;
    struct weak_reference_source weak_source;
    const struct hash_algorithm *algorithm;
    UINT32 length;
};

struct hash_provider_factory
{
    IActivationFactory IActivationFactory_iface;
    IHashAlgorithmProviderStatics IHashAlgorithmProviderStatics_iface;
    LONG ref;
};

static HRESULT get_iids( const IID *first, const IID *second, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = *first;
    (*iids)[1] = *second;
    *count = 2;
    return S_OK;
}

static HRESULT get_buffer_bytes( IBuffer *buffer, UINT32 length, BYTE **bytes, IBufferByteAccess **access )
{
    IBufferByteAccess *byte_access;
    HRESULT hr;

    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&byte_access ))) return hr;
    *bytes = NULL;
    if (SUCCEEDED(hr = IBufferByteAccess_Buffer( byte_access, bytes )) && length && !*bytes)
        hr = E_INVALIDARG;
    if (FAILED(hr))
    {
        IBufferByteAccess_Release( byte_access );
        return hr;
    }
    *access = byte_access;
    return S_OK;
}

static HRESULT get_input_bytes( IBuffer *buffer, UINT32 *length, BYTE **bytes, IBufferByteAccess **access )
{
    UINT32 capacity;
    HRESULT hr;

    if (!buffer) return E_POINTER;
    if (FAILED(hr = IBuffer_get_Length( buffer, length ))) return hr;
    if (FAILED(hr = IBuffer_get_Capacity( buffer, &capacity ))) return hr;
    if (*length > capacity) return E_INVALIDARG;
    return get_buffer_bytes( buffer, *length, bytes, access );
}

static HRESULT create_output_buffer( UINT32 length, IBuffer **out, BYTE **bytes, IBufferByteAccess **access )
{
    IBufferFactory *factory;
    IBuffer *buffer;
    HRESULT hr;

    /* Use the linked Wine Buffer implementation for private digest storage. */
    if (FAILED(hr = IActivationFactory_QueryInterface( buffer_activation_factory, &IID_IBufferFactory,
                                                        (void **)&factory ))) return hr;
    hr = IBufferFactory_Create( factory, length, &buffer );
    IBufferFactory_Release( factory );
    if (FAILED(hr)) return hr;

    if (FAILED(hr = IBuffer_put_Length( buffer, length )) ||
        FAILED(hr = get_buffer_bytes( buffer, length, bytes, access )))
    {
        IBuffer_Release( buffer );
        return hr;
    }

    *out = buffer;
    return S_OK;
}

static inline struct hash_computation *impl_from_IHashComputation( IHashComputation *iface )
{
    return CONTAINING_RECORD( iface, struct hash_computation, IHashComputation_iface );
}

static HRESULT WINAPI hash_computation_QueryInterface( IHashComputation *iface, REFIID iid, void **out )
{
    struct hash_computation *impl = impl_from_IHashComputation( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IHashComputation ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;

    IHashComputation_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI hash_computation_AddRef( IHashComputation *iface )
{
    struct hash_computation *impl = impl_from_IHashComputation( iface );
    return weak_reference_strong_add_ref( &impl->weak_source );
}

static ULONG WINAPI hash_computation_Release( IHashComputation *iface )
{
    struct hash_computation *impl = impl_from_IHashComputation( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    if (!ref)
    {
        BCryptDestroyHash( impl->handle );
        weak_reference_source_destroy( &impl->weak_source );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI hash_computation_GetIids( IHashComputation *iface, ULONG *count, IID **iids )
{
    return get_iids( &IID_IHashComputation, &IID_IWeakReferenceSource, count, iids );
}

static HRESULT WINAPI hash_computation_GetRuntimeClassName( IHashComputation *iface, HSTRING *name )
{
    const WCHAR *class_name = RuntimeClass_Windows_Security_Cryptography_Core_CryptographicHash;
    return WindowsCreateString( class_name, wcslen( class_name ), name );
}

static HRESULT WINAPI hash_computation_GetTrustLevel( IHashComputation *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI hash_computation_Append( IHashComputation *iface, IBuffer *input )
{
    struct hash_computation *impl = impl_from_IHashComputation( iface );
    IBufferByteAccess *access;
    BYTE *data, empty = 0;
    UINT32 length;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = get_input_bytes( input, &length, &data, &access ))) return hr;

    AcquireSRWLockExclusive( &impl->lock );
    status = BCryptHashData( impl->handle, length ? data : &empty, length, 0 );
    ReleaseSRWLockExclusive( &impl->lock );
    IBufferByteAccess_Release( access );
    return status ? HRESULT_FROM_NT( status ) : S_OK;
}

static HRESULT WINAPI hash_computation_GetValueAndReset( IHashComputation *iface, IBuffer **out )
{
    struct hash_computation *impl = impl_from_IHashComputation( iface );
    IBufferByteAccess *access;
    IBuffer *buffer;
    NTSTATUS status;
    HRESULT hr;
    BYTE *data;

    if (!out) return E_POINTER;
    *out = NULL;

    /* FinishHash resets the reusable hash. Prepare the complete output first. */
    if (FAILED(hr = create_output_buffer( impl->length, &buffer, &data, &access ))) return hr;

    AcquireSRWLockExclusive( &impl->lock );
    status = BCryptFinishHash( impl->handle, data, impl->length, 0 );
    ReleaseSRWLockExclusive( &impl->lock );
    IBufferByteAccess_Release( access );
    if (status)
    {
        IBuffer_Release( buffer );
        return HRESULT_FROM_NT( status );
    }

    *out = buffer;
    return S_OK;
}

static const IHashComputationVtbl hash_computation_vtbl =
{
    hash_computation_QueryInterface,
    hash_computation_AddRef,
    hash_computation_Release,
    hash_computation_GetIids,
    hash_computation_GetRuntimeClassName,
    hash_computation_GetTrustLevel,
    hash_computation_Append,
    hash_computation_GetValueAndReset,
};

static inline struct hash_provider *impl_from_IHashAlgorithmProvider( IHashAlgorithmProvider *iface )
{
    return CONTAINING_RECORD( iface, struct hash_provider, IHashAlgorithmProvider_iface );
}

static HRESULT WINAPI hash_provider_QueryInterface( IHashAlgorithmProvider *iface, REFIID iid, void **out )
{
    struct hash_provider *impl = impl_from_IHashAlgorithmProvider( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IHashAlgorithmProvider ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;

    IHashAlgorithmProvider_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI hash_provider_AddRef( IHashAlgorithmProvider *iface )
{
    struct hash_provider *impl = impl_from_IHashAlgorithmProvider( iface );
    return weak_reference_strong_add_ref( &impl->weak_source );
}

static ULONG WINAPI hash_provider_Release( IHashAlgorithmProvider *iface )
{
    struct hash_provider *impl = impl_from_IHashAlgorithmProvider( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    if (!ref)
    {
        weak_reference_source_destroy( &impl->weak_source );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI hash_provider_GetIids( IHashAlgorithmProvider *iface, ULONG *count, IID **iids )
{
    return get_iids( &IID_IHashAlgorithmProvider, &IID_IWeakReferenceSource, count, iids );
}

static HRESULT WINAPI hash_provider_GetRuntimeClassName( IHashAlgorithmProvider *iface, HSTRING *name )
{
    const WCHAR *class_name = RuntimeClass_Windows_Security_Cryptography_Core_HashAlgorithmProvider;
    return WindowsCreateString( class_name, wcslen( class_name ), name );
}

static HRESULT WINAPI hash_provider_GetTrustLevel( IHashAlgorithmProvider *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI hash_provider_get_AlgorithmName( IHashAlgorithmProvider *iface, HSTRING *name )
{
    struct hash_provider *impl = impl_from_IHashAlgorithmProvider( iface );
    return WindowsCreateString( impl->algorithm->name, wcslen( impl->algorithm->name ), name );
}

static HRESULT WINAPI hash_provider_get_HashLength( IHashAlgorithmProvider *iface, UINT32 *length )
{
    struct hash_provider *impl = impl_from_IHashAlgorithmProvider( iface );

    if (!length) return E_POINTER;
    *length = impl->length;
    return S_OK;
}

static HRESULT WINAPI hash_provider_HashData( IHashAlgorithmProvider *iface, IBuffer *input, IBuffer **out )
{
    struct hash_provider *impl = impl_from_IHashAlgorithmProvider( iface );
    IBufferByteAccess *input_access, *output_access;
    BYTE *input_data, *output_data, empty = 0;
    UINT32 input_length;
    IBuffer *buffer;
    NTSTATUS status;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;

    if (FAILED(hr = get_input_bytes( input, &input_length, &input_data, &input_access ))) return hr;
    hr = create_output_buffer( impl->length, &buffer, &output_data, &output_access );
    if (SUCCEEDED(hr))
    {
        status = BCryptHash( impl->algorithm->handle, NULL, 0, input_length ? input_data : &empty,
                             input_length, output_data, impl->length );
        IBufferByteAccess_Release( output_access );
        if (status)
        {
            IBuffer_Release( buffer );
            hr = HRESULT_FROM_NT( status );
        }
        else *out = buffer;
    }
    IBufferByteAccess_Release( input_access );
    return hr;
}

static HRESULT WINAPI hash_provider_CreateHash( IHashAlgorithmProvider *iface, IHashComputation **out )
{
    struct hash_provider *impl = impl_from_IHashAlgorithmProvider( iface );
    struct hash_computation *computation;
    NTSTATUS status;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(computation = calloc( 1, sizeof(*computation) ))) return E_OUTOFMEMORY;

    status = BCryptCreateHash( impl->algorithm->handle, &computation->handle, NULL, 0, NULL, 0, BCRYPT_HASH_REUSABLE_FLAG );
    if (status)
    {
        free( computation );
        return HRESULT_FROM_NT( status );
    }

    computation->IHashComputation_iface.lpVtbl = &hash_computation_vtbl;
    computation->length = impl->length;
    InitializeSRWLock( &computation->lock );
    if (FAILED(hr = weak_reference_source_init( &computation->weak_source, (IUnknown *)&computation->IHashComputation_iface )))
    {
        BCryptDestroyHash( computation->handle );
        free( computation );
        return hr;
    }

    *out = &computation->IHashComputation_iface;
    return S_OK;
}

static const IHashAlgorithmProviderVtbl hash_provider_vtbl =
{
    hash_provider_QueryInterface,
    hash_provider_AddRef,
    hash_provider_Release,
    hash_provider_GetIids,
    hash_provider_GetRuntimeClassName,
    hash_provider_GetTrustLevel,
    hash_provider_get_AlgorithmName,
    hash_provider_get_HashLength,
    hash_provider_HashData,
    hash_provider_CreateHash,
};

static inline struct hash_provider_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct hash_provider_factory, IActivationFactory_iface );
}

static HRESULT WINAPI hash_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct hash_provider_factory *impl = impl_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHashAlgorithmProviderStatics ))
        *out = &impl->IHashAlgorithmProviderStatics_iface;
    else return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI hash_factory_AddRef( IActivationFactory *iface )
{
    struct hash_provider_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI hash_factory_Release( IActivationFactory *iface )
{
    struct hash_provider_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI hash_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    return get_iids( &IID_IActivationFactory, &IID_IHashAlgorithmProviderStatics, count, iids );
}

static HRESULT WINAPI hash_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    *name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI hash_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI hash_factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl hash_factory_vtbl =
{
    hash_factory_QueryInterface,
    hash_factory_AddRef,
    hash_factory_Release,
    hash_factory_GetIids,
    hash_factory_GetRuntimeClassName,
    hash_factory_GetTrustLevel,
    hash_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( hash_statics, IHashAlgorithmProviderStatics, struct hash_provider_factory, IActivationFactory_iface )

static HRESULT WINAPI hash_statics_OpenAlgorithm( IHashAlgorithmProviderStatics *iface, HSTRING name,
                                                 IHashAlgorithmProvider **out )
{
    const struct hash_algorithm *algorithm;
    struct hash_provider *provider;
    ULONG length, size;
    const WCHAR *str;
    UINT32 str_length;
    unsigned int i;
    NTSTATUS status;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;

    str = WindowsGetStringRawBuffer( name, &str_length );
    for (i = 0; i < ARRAY_SIZE(hash_algorithms); ++i)
    {
        algorithm = &hash_algorithms[i];
        if (str_length == wcslen( algorithm->name ) && !memcmp( str, algorithm->name, str_length * sizeof(*str) )) break;
    }
    if (i == ARRAY_SIZE(hash_algorithms)) return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );

    status = BCryptGetProperty( algorithm->handle, BCRYPT_HASH_LENGTH, (BYTE *)&length, sizeof(length), &size, 0 );
    if (status) return HRESULT_FROM_NT( status );

    if (!(provider = calloc( 1, sizeof(*provider) ))) return E_OUTOFMEMORY;
    provider->IHashAlgorithmProvider_iface.lpVtbl = &hash_provider_vtbl;
    provider->algorithm = algorithm;
    provider->length = length;
    if (FAILED(hr = weak_reference_source_init( &provider->weak_source, (IUnknown *)&provider->IHashAlgorithmProvider_iface )))
    {
        free( provider );
        return hr;
    }

    *out = &provider->IHashAlgorithmProvider_iface;
    return S_OK;
}

static const IHashAlgorithmProviderStaticsVtbl hash_statics_vtbl =
{
    hash_statics_QueryInterface,
    hash_statics_AddRef,
    hash_statics_Release,
    hash_statics_GetIids,
    hash_statics_GetRuntimeClassName,
    hash_statics_GetTrustLevel,
    hash_statics_OpenAlgorithm,
};

static struct hash_provider_factory hash_provider_factory =
{
    { &hash_factory_vtbl },
    { &hash_statics_vtbl },
    1,
};

IActivationFactory *hash_algorithm_provider_activation_factory = &hash_provider_factory.IActivationFactory_iface;
