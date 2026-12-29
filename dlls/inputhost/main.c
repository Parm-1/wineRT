/*
 * Windows.UI.Internal.Input activation factories
 *
 * Copyright 2026 Parm-1
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <stdarg.h>

#define COBJMACROS
#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "activation.h"
#include "windows.foundation.h"
#include "inputhost_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inputhost);

struct input_factory
{
    IActivationFactory IActivationFactory_iface;
    IInspectable statics;
    const IID *statics_iid;
    LONG ref;
    const WCHAR *name;
};

static inline struct input_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct input_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct input_factory *factory = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable )
            || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = iface;
    else if (IsEqualGUID( iid, factory->statics_iid ))
        *out = &factory->statics;
    else
    {
        FIXME( "Unsupported interface %s for %s.\n", debugstr_guid(iid), debugstr_w(factory->name) );
        return E_NOINTERFACE;
    }
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct input_factory *factory = impl_from_IActivationFactory( iface );

    return InterlockedIncrement( &factory->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct input_factory *factory = impl_from_IActivationFactory( iface );

    return InterlockedDecrement( &factory->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = *impl_from_IActivationFactory( iface )->statics_iid;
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

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    if (!instance) return E_POINTER;
    *instance = NULL;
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

static IActivationFactory *factory_from_statics( IInspectable *iface )
{
    return &CONTAINING_RECORD( iface, struct input_factory, statics )->IActivationFactory_iface;
}

static HRESULT WINAPI statics_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    return IActivationFactory_QueryInterface( factory_from_statics( iface ), iid, out );
}

static ULONG WINAPI statics_AddRef( IInspectable *iface )
{
    return IActivationFactory_AddRef( factory_from_statics( iface ) );
}

static ULONG WINAPI statics_Release( IInspectable *iface )
{
    return IActivationFactory_Release( factory_from_statics( iface ) );
}

static HRESULT WINAPI statics_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    return IActivationFactory_GetIids( factory_from_statics( iface ), count, iids );
}

static HRESULT WINAPI statics_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return IActivationFactory_GetRuntimeClassName( factory_from_statics( iface ), name );
}

static HRESULT WINAPI statics_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    return IActivationFactory_GetTrustLevel( factory_from_statics( iface ), level );
}

static const struct input_statics_vtbl site_statics_vtbl =
{
    {statics_QueryInterface, statics_AddRef, statics_Release,
     statics_GetIids, statics_GetRuntimeClassName, statics_GetTrustLevel},
    get_input_site,
};

static const struct input_statics_vtbl configuration_statics_vtbl =
{
    {statics_QueryInterface, statics_AddRef, statics_Release,
     statics_GetIids, statics_GetRuntimeClassName, statics_GetTrustLevel},
    get_input_configuration,
};

static struct input_factory factories[] =
{
    {{&factory_vtbl}, {&site_statics_vtbl.base}, &IID_input_site_factory, 1, site_name},
    {{&factory_vtbl}, {&configuration_statics_vtbl.base}, &IID_input_configuration_factory, 1, configuration_name},
};

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name;
    UINT32 length;
    unsigned int i;

    TRACE( "classid %s, factory %p.\n", debugstr_hstring(classid), factory );

    if (!factory) return E_POINTER;
    *factory = NULL;
    name = WindowsGetStringRawBuffer( classid, &length );
    for (i = 0; i < ARRAY_SIZE(factories); ++i)
    {
        if (length != wcslen( factories[i].name ) || memcmp( name, factories[i].name, length * sizeof(*name) ))
            continue;
        *factory = &factories[i].IActivationFactory_iface;
        IActivationFactory_AddRef( *factory );
        return S_OK;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}
