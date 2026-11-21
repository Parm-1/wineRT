/* Windows.Web.Http.Filters.HttpCacheControl
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"
#include "weakref.h"

struct http_cache_control
{
    IHttpCacheControl IHttpCacheControl_iface;
    struct weak_reference_source weak_reference_source;
    LONG read_behavior;
    LONG write_behavior;
};

static inline struct http_cache_control *impl_from_IHttpCacheControl( IHttpCacheControl *iface )
{
    return CONTAINING_RECORD( iface, struct http_cache_control, IHttpCacheControl_iface );
}

static HRESULT WINAPI cache_control_QueryInterface( IHttpCacheControl *iface, REFIID iid, void **out )
{
    struct http_cache_control *impl = impl_from_IHttpCacheControl( iface );

    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpCacheControl ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;

    IHttpCacheControl_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI cache_control_AddRef( IHttpCacheControl *iface )
{
    struct http_cache_control *impl = impl_from_IHttpCacheControl( iface );
    return weak_reference_strong_add_ref( &impl->weak_reference_source );
}

static ULONG WINAPI cache_control_Release( IHttpCacheControl *iface )
{
    struct http_cache_control *impl = impl_from_IHttpCacheControl( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI cache_control_GetIids( IHttpCacheControl *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IHttpCacheControl;
    (*iids)[1] = IID_IWeakReferenceSource;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI cache_control_GetRuntimeClassName( IHttpCacheControl *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_Filters_HttpCacheControl,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_Filters_HttpCacheControl) - 1, name );
}

static HRESULT WINAPI cache_control_GetTrustLevel( IHttpCacheControl *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cache_control_get_ReadBehavior( IHttpCacheControl *iface, HttpCacheReadBehavior *value )
{
    struct http_cache_control *impl = impl_from_IHttpCacheControl( iface );

    if (!value) return E_POINTER;
    *value = ReadAcquire( &impl->read_behavior );
    return S_OK;
}

static HRESULT WINAPI cache_control_put_ReadBehavior( IHttpCacheControl *iface, HttpCacheReadBehavior value )
{
    struct http_cache_control *impl = impl_from_IHttpCacheControl( iface );

    if (value < HttpCacheReadBehavior_Default || value > HttpCacheReadBehavior_NoCache) return E_INVALIDARG;
    WriteRelease( &impl->read_behavior, value );
    return S_OK;
}

static HRESULT WINAPI cache_control_get_WriteBehavior( IHttpCacheControl *iface, HttpCacheWriteBehavior *value )
{
    struct http_cache_control *impl = impl_from_IHttpCacheControl( iface );

    if (!value) return E_POINTER;
    *value = ReadAcquire( &impl->write_behavior );
    return S_OK;
}

static HRESULT WINAPI cache_control_put_WriteBehavior( IHttpCacheControl *iface, HttpCacheWriteBehavior value )
{
    struct http_cache_control *impl = impl_from_IHttpCacheControl( iface );

    if (value != HttpCacheWriteBehavior_Default && value != HttpCacheWriteBehavior_NoCache) return E_INVALIDARG;
    WriteRelease( &impl->write_behavior, value );
    return S_OK;
}

static const IHttpCacheControlVtbl cache_control_vtbl =
{
    cache_control_QueryInterface,
    cache_control_AddRef,
    cache_control_Release,
    cache_control_GetIids,
    cache_control_GetRuntimeClassName,
    cache_control_GetTrustLevel,
    cache_control_get_ReadBehavior,
    cache_control_put_ReadBehavior,
    cache_control_get_WriteBehavior,
    cache_control_put_WriteBehavior,
};

HRESULT http_cache_control_create( IHttpCacheControl **out )
{
    struct http_cache_control *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpCacheControl_iface.lpVtbl = &cache_control_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->IHttpCacheControl_iface )))
    {
        free( impl );
        return hr;
    }
    *out = &impl->IHttpCacheControl_iface;
    return S_OK;
}
