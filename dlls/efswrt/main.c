/*
 * Windows.Security.DataProtection implementation
 *
 * Copyright 2026 W4AM contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#include <stdarg.h>

#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "roapi.h"
#include "winstring.h"

#define WIDL_using_Windows_Security_DataProtection
#define WIDL_using_Windows_System
#include "windows.security.dataprotection.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(efswrt);

struct protection_manager_factory
{
    IActivationFactory IActivationFactory_iface;
    IUserDataProtectionManagerStatics IUserDataProtectionManagerStatics_iface;
    LONG ref;
};

static struct protection_manager_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct protection_manager_factory, IActivationFactory_iface );
}

static IActivationFactory *factory_from_statics( IUserDataProtectionManagerStatics *iface )
{
    struct protection_manager_factory *impl = CONTAINING_RECORD( iface, struct protection_manager_factory,
                                                                 IUserDataProtectionManagerStatics_iface );
    return &impl->IActivationFactory_iface;
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct protection_manager_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IUserDataProtectionManagerStatics ))
        *out = &impl->IUserDataProtectionManagerStatics_iface;
    else
        return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct protection_manager_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct protection_manager_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;

    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = IID_IUserDataProtectionManagerStatics;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    *name = NULL;
    return E_ILLEGAL_METHOD_CALL;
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

static HRESULT WINAPI statics_QueryInterface( IUserDataProtectionManagerStatics *iface, REFIID iid, void **out )
{
    IActivationFactory *factory = factory_from_statics( iface );
    return IActivationFactory_QueryInterface( factory, iid, out );
}

static ULONG WINAPI statics_AddRef( IUserDataProtectionManagerStatics *iface )
{
    IActivationFactory *factory = factory_from_statics( iface );
    return IActivationFactory_AddRef( factory );
}

static ULONG WINAPI statics_Release( IUserDataProtectionManagerStatics *iface )
{
    IActivationFactory *factory = factory_from_statics( iface );
    return IActivationFactory_Release( factory );
}

static HRESULT WINAPI statics_GetIids( IUserDataProtectionManagerStatics *iface, ULONG *count, IID **iids )
{
    IActivationFactory *factory = factory_from_statics( iface );
    return IActivationFactory_GetIids( factory, count, iids );
}

static HRESULT WINAPI statics_GetRuntimeClassName( IUserDataProtectionManagerStatics *iface, HSTRING *name )
{
    IActivationFactory *factory = factory_from_statics( iface );
    return IActivationFactory_GetRuntimeClassName( factory, name );
}

static HRESULT WINAPI statics_GetTrustLevel( IUserDataProtectionManagerStatics *iface, TrustLevel *level )
{
    IActivationFactory *factory = factory_from_statics( iface );
    return IActivationFactory_GetTrustLevel( factory, level );
}

static HRESULT WINAPI statics_TryGetDefault( IUserDataProtectionManagerStatics *iface,
                                             IUserDataProtectionManager **out )
{
    TRACE( "iface %p, out %p.\n", iface, out );

    if (!out) return E_POINTER;
    /* User data protection is unavailable on Wine. */
    *out = NULL;
    return S_OK;
}

static HRESULT WINAPI statics_TryGetForUser( IUserDataProtectionManagerStatics *iface, IUser *user,
                                             IUserDataProtectionManager **out )
{
    TRACE( "iface %p, user %p, out %p.\n", iface, user, out );

    if (!out) return E_POINTER;
    *out = NULL;
    return user ? S_OK : E_INVALIDARG;
}

static const IUserDataProtectionManagerStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_TryGetDefault,
    statics_TryGetForUser,
};

static struct protection_manager_factory protection_manager_factory =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

HRESULT WINAPI DllGetActivationFactory( HSTRING class_id, IActivationFactory **out )
{
    TRACE( "class_id %s, out %p.\n", debugstr_hstring( class_id ), out );

    if (!out) return E_POINTER;
    *out = NULL;

    if (wcscmp( WindowsGetStringRawBuffer( class_id, NULL ),
                RuntimeClass_Windows_Security_DataProtection_UserDataProtectionManager ))
        return CLASS_E_CLASSNOTAVAILABLE;

    *out = &protection_manager_factory.IActivationFactory_iface;
    IActivationFactory_AddRef( *out );
    return S_OK;
}
