/* WinRT XML activation factories
 *
 * Copyright (C) 2024 Mohamad Al-Jaf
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

#define COBJMACROS
#define WIDL_using_Windows_Data_Xml_Dom
#include "initguid.h"
#include "xml_private.h"
#include "weakreference.h"
#include "msxml6.h"

struct xml_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
    const WCHAR *class_name;
    HRESULT (*create)( IInspectable **out );
};

static inline struct xml_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct xml_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = iface;
        IActivationFactory_AddRef( iface );
        return S_OK;
    }

    return E_NOINTERFACE;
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
    const IID *ids[] = {&IID_IActivationFactory};
    return xml_copy_iids( ids, ARRAY_SIZE(ids), count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return xml_class_name( impl_from_IActivationFactory( iface )->class_name, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust )
{
    return xml_trust_level( trust );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return impl_from_IActivationFactory( iface )->create( out );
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

static struct xml_factory factories[] =
{
    { { &factory_vtbl }, 1, RuntimeClass_Windows_Data_Xml_Dom_XmlDocument, xml_document_create },
    { { &factory_vtbl }, 1, RuntimeClass_Windows_Data_Xml_Dom_XmlLoadSettings, xml_settings_create },
};

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **out )
{
    const WCHAR *name;
    UINT32 len;
    unsigned int i;

    if (!out) return E_POINTER;
    *out = NULL;
    name = WindowsGetStringRawBuffer( classid, &len );
    for (i = 0; i < ARRAY_SIZE(factories); ++i)
    {
        const WCHAR *class_name = factories[i].class_name;

        if (wcslen( class_name ) == len && !memcmp( name, class_name, len * sizeof(*name) ))
            return IActivationFactory_QueryInterface( &factories[i].IActivationFactory_iface,
                                                      &IID_IActivationFactory, (void **)out );
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
