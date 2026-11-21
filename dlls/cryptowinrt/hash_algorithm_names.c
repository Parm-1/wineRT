/* WinRT HashAlgorithmNames
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "cryptowinrt_private.h"
#include "bcrypt.h"
#include "objbase.h"

struct hash_names_factory
{
    IActivationFactory IActivationFactory_iface;
    IHashAlgorithmNamesStatics IHashAlgorithmNamesStatics_iface;
    LONG ref;
};

static inline struct hash_names_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct hash_names_factory, IActivationFactory_iface );
}

static HRESULT WINAPI hash_names_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct hash_names_factory *impl = impl_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHashAlgorithmNamesStatics ))
        *out = &impl->IHashAlgorithmNamesStatics_iface;
    else return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI hash_names_AddRef( IActivationFactory *iface )
{
    struct hash_names_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI hash_names_Release( IActivationFactory *iface )
{
    struct hash_names_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI hash_names_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IHashAlgorithmNamesStatics;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI hash_names_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    *name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI hash_names_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI hash_names_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl hash_names_factory_vtbl =
{
    hash_names_QueryInterface,
    hash_names_AddRef,
    hash_names_Release,
    hash_names_GetIids,
    hash_names_GetRuntimeClassName,
    hash_names_GetTrustLevel,
    hash_names_ActivateInstance,
};

DEFINE_IINSPECTABLE( hash_names_statics, IHashAlgorithmNamesStatics, struct hash_names_factory, IActivationFactory_iface )

#define DEFINE_HASH_NAME( method, value )                                                      \
    static HRESULT WINAPI hash_names_statics_get_##method( IHashAlgorithmNamesStatics *iface, HSTRING *name ) \
    {                                                                                          \
        return WindowsCreateString( value, ARRAY_SIZE(value) - 1, name );                       \
    }

DEFINE_HASH_NAME( Md5, BCRYPT_MD5_ALGORITHM )
DEFINE_HASH_NAME( Sha1, BCRYPT_SHA1_ALGORITHM )
DEFINE_HASH_NAME( Sha256, BCRYPT_SHA256_ALGORITHM )
DEFINE_HASH_NAME( Sha384, BCRYPT_SHA384_ALGORITHM )
DEFINE_HASH_NAME( Sha512, BCRYPT_SHA512_ALGORITHM )

#undef DEFINE_HASH_NAME

static const IHashAlgorithmNamesStaticsVtbl hash_names_statics_vtbl =
{
    hash_names_statics_QueryInterface,
    hash_names_statics_AddRef,
    hash_names_statics_Release,
    hash_names_statics_GetIids,
    hash_names_statics_GetRuntimeClassName,
    hash_names_statics_GetTrustLevel,
    hash_names_statics_get_Md5,
    hash_names_statics_get_Sha1,
    hash_names_statics_get_Sha256,
    hash_names_statics_get_Sha384,
    hash_names_statics_get_Sha512,
};

static struct hash_names_factory hash_names_factory =
{
    { &hash_names_factory_vtbl },
    { &hash_names_statics_vtbl },
    1,
};

IActivationFactory *hash_algorithm_names_activation_factory = &hash_names_factory.IActivationFactory_iface;
