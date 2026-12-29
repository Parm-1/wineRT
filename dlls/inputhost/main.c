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
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inputhost);

struct input_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
    const WCHAR *name;
};

static inline struct input_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct input_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable )
            || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = iface;
        IActivationFactory_AddRef( iface );
        return S_OK;
    }

    FIXME( "Unsupported interface %s for %s.\n", debugstr_guid(iid),
           debugstr_w(impl_from_IActivationFactory( iface )->name) );
    return E_NOINTERFACE;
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
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    **iids = IID_IActivationFactory;
    *count = 1;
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

static struct input_factory factories[] =
{
    {{&factory_vtbl}, 1, L"Windows.UI.Internal.Input.ActivationConfigurationInputObject"},
    {{&factory_vtbl}, 1, L"Windows.UI.Internal.Input.InputSite"},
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
