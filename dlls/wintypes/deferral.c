/*
 * Windows.Foundation.Deferral
 *
 * Copyright 2026 W4AM contributors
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

#include "private.h"
#include "weakref.h"

WINE_DEFAULT_DEBUG_CHANNEL(wintypes);

struct deferral
{
    IDeferral IDeferral_iface;
    IClosable IClosable_iface;
    struct weak_reference_source weak_reference_source;
    IDeferralCompletedHandler *handler;
};

static struct deferral *impl_from_IDeferral( IDeferral *iface )
{
    return CONTAINING_RECORD(iface, struct deferral, IDeferral_iface);
}

static HRESULT WINAPI deferral_QueryInterface( IDeferral *iface, REFIID iid, void **out )
{
    struct deferral *impl = impl_from_IDeferral( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable )
            || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDeferral ))
        *out = &impl->IDeferral_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;

    IDeferral_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI deferral_AddRef( IDeferral *iface )
{
    struct deferral *impl = impl_from_IDeferral( iface );
    return weak_reference_strong_add_ref( &impl->weak_reference_source );
}

static HRESULT WINAPI deferral_Complete( IDeferral *iface )
{
    struct deferral *impl = impl_from_IDeferral( iface );
    IDeferralCompletedHandler *handler;

    /* Transfer the retained reference before any external call. Reentrant and
     * concurrent completion see a closed object, including from handler Release.
     * Do not access impl after the callback: it may release other object references. */
    handler = InterlockedExchangePointer( (void **)&impl->handler, NULL );
    if (!handler) return RO_E_CLOSED;
    IDeferralCompletedHandler_Invoke( handler );
    IDeferralCompletedHandler_Release( handler );
    return S_OK;
}

static ULONG WINAPI deferral_Release( IDeferral *iface )
{
    struct deferral *impl = impl_from_IDeferral( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        /* The zero strong count prevents weak resolution during final completion.
         * Retain the object and control block until all handler calls return. */
        deferral_Complete( iface );
        weak_reference_source_destroy( &impl->weak_reference_source );
        free( impl );
    }
    return ref;
}

static HRESULT copy_iids( const IID *values, ULONG count, ULONG *iid_count, IID **iids )
{
    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    *iids = CoTaskMemAlloc( count * sizeof(**iids) );
    if (!*iids) return E_OUTOFMEMORY;
    memcpy( *iids, values, count * sizeof(**iids) );
    *iid_count = count;
    return S_OK;
}

static HRESULT WINAPI deferral_GetIids( IDeferral *iface, ULONG *iid_count, IID **iids )
{
    const IID values[] = {IID_IDeferral, IID_IWeakReferenceSource, IID_IClosable};
    return copy_iids( values, ARRAY_SIZE(values), iid_count, iids );
}

static HRESULT WINAPI deferral_GetRuntimeClassName( IDeferral *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Deferral";
    if (!class_name) return E_POINTER;
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI deferral_GetTrustLevel( IDeferral *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static const IDeferralVtbl deferral_vtbl =
{
    deferral_QueryInterface,
    deferral_AddRef,
    deferral_Release,
    deferral_GetIids,
    deferral_GetRuntimeClassName,
    deferral_GetTrustLevel,
    deferral_Complete,
};

DEFINE_IINSPECTABLE( closable, IClosable, struct deferral, IDeferral_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct deferral *impl = impl_from_IClosable( iface );
    deferral_Complete( &impl->IDeferral_iface );
    return S_OK;
}

static const IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    closable_Close,
};

struct deferral_factory
{
    IActivationFactory IActivationFactory_iface;
    IDeferralFactory IDeferralFactory_iface;
    LONG ref;
};

static struct deferral_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD(iface, struct deferral_factory, IActivationFactory_iface);
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct deferral_factory *impl = impl_from_IActivationFactory( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable )
            || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IDeferralFactory ))
        *out = &impl->IDeferralFactory_iface;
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

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    const IID values[] = {IID_IActivationFactory, IID_IDeferralFactory};
    return copy_iids( values, ARRAY_SIZE(values), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    if (!class_name) return E_POINTER;
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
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

DEFINE_IINSPECTABLE( deferral_factory, IDeferralFactory, struct deferral_factory, IActivationFactory_iface )

static HRESULT WINAPI deferral_factory_Create( IDeferralFactory *iface, IDeferralCompletedHandler *handler,
        IDeferral **result )
{
    struct deferral *impl;
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = NULL;
    if (!handler) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IDeferral_iface.lpVtbl = &deferral_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IDeferral_iface )))
    {
        free( impl );
        return hr;
    }
    IDeferralCompletedHandler_AddRef( (impl->handler = handler) );
    *result = &impl->IDeferral_iface;
    return S_OK;
}

static const IDeferralFactoryVtbl deferral_factory_vtbl =
{
    deferral_factory_QueryInterface,
    deferral_factory_AddRef,
    deferral_factory_Release,
    deferral_factory_GetIids,
    deferral_factory_GetRuntimeClassName,
    deferral_factory_GetTrustLevel,
    deferral_factory_Create,
};

static struct deferral_factory factory = {{&factory_vtbl}, {&deferral_factory_vtbl}, 1};
IActivationFactory *deferral_activation_factory = &factory.IActivationFactory_iface;
