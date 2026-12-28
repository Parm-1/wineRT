/* Windows.Web.Http.HttpCookieCollection
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"

struct cookie_view
{
    IVectorView_HttpCookie IVectorView_HttpCookie_iface;
    IIterable_HttpCookie IIterable_HttpCookie_iface;
    LONG ref;
    UINT32 size;
    IHttpCookie **items;
};

struct cookie_iterator
{
    IIterator_HttpCookie IIterator_HttpCookie_iface;
    LONG ref;
    SRWLOCK lock;
    UINT32 index;
    struct cookie_view *view;
};

static struct cookie_view *impl_from_IVectorView_HttpCookie( IVectorView_HttpCookie *iface )
{
    return CONTAINING_RECORD( iface, struct cookie_view, IVectorView_HttpCookie_iface );
}

static HRESULT WINAPI view_QueryInterface( IVectorView_HttpCookie *iface, REFIID iid, void **out )
{
    struct cookie_view *impl = impl_from_IVectorView_HttpCookie( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_HttpCookie ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IIterable_HttpCookie ))
        *out = &impl->IIterable_HttpCookie_iface;
    else return E_NOINTERFACE;
    IVectorView_HttpCookie_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI view_AddRef( IVectorView_HttpCookie *iface )
{
    return InterlockedIncrement( &impl_from_IVectorView_HttpCookie( iface )->ref );
}

static ULONG WINAPI view_Release( IVectorView_HttpCookie *iface )
{
    struct cookie_view *impl = impl_from_IVectorView_HttpCookie( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        while (impl->size) IHttpCookie_Release( impl->items[--impl->size] );
        free( impl->items );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI view_GetIids( IVectorView_HttpCookie *iface, ULONG *count, IID **iids )
{
    static const IID *const ids[] = {&IID_IVectorView_HttpCookie, &IID_IIterable_HttpCookie};
    return http_copy_iids( ids, ARRAY_SIZE(ids), count, iids );
}

static HRESULT WINAPI view_GetRuntimeClassName( IVectorView_HttpCookie *iface, HSTRING *name )
{
    static const WCHAR type[] = L"Windows.Foundation.Collections.IVectorView`1<Windows.Web.Http.HttpCookie>";
    if (!name) return E_POINTER;
    return WindowsCreateString( type, ARRAY_SIZE(type) - 1, name );
}

static HRESULT WINAPI view_GetTrustLevel( IVectorView_HttpCookie *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view_GetAt( IVectorView_HttpCookie *iface, UINT32 index, IHttpCookie **value )
{
    struct cookie_view *impl = impl_from_IVectorView_HttpCookie( iface );

    if (!value) return E_POINTER;
    *value = NULL;
    if (index >= impl->size) return E_BOUNDS;
    *value = impl->items[index];
    IHttpCookie_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI view_get_Size( IVectorView_HttpCookie *iface, UINT32 *size )
{
    if (!size) return E_POINTER;
    *size = impl_from_IVectorView_HttpCookie( iface )->size;
    return S_OK;
}

static HRESULT WINAPI view_IndexOf( IVectorView_HttpCookie *iface, IHttpCookie *value, UINT32 *index, boolean *found )
{
    struct cookie_view *impl = impl_from_IVectorView_HttpCookie( iface );
    UINT32 i;

    if (!index || !found) return E_POINTER;
    *index = 0;
    *found = FALSE;
    for (i = 0; i < impl->size; ++i)
    {
        if (impl->items[i] != value) continue;
        *index = i;
        *found = TRUE;
        break;
    }
    return S_OK;
}

static HRESULT WINAPI view_GetMany( IVectorView_HttpCookie *iface, UINT32 start, UINT32 capacity,
                                    IHttpCookie **items, UINT32 *count )
{
    struct cookie_view *impl = impl_from_IVectorView_HttpCookie( iface );
    UINT32 i;

    if (!count) return E_POINTER;
    *count = 0;
    if (capacity && !items) return E_POINTER;
    if (start > impl->size) return E_BOUNDS;
    *count = min( capacity, impl->size - start );
    for (i = 0; i < *count; ++i)
    {
        items[i] = impl->items[start + i];
        IHttpCookie_AddRef( items[i] );
    }
    return S_OK;
}

static const IVectorView_HttpCookieVtbl view_vtbl =
{
    view_QueryInterface, view_AddRef, view_Release,
    view_GetIids, view_GetRuntimeClassName, view_GetTrustLevel,
    view_GetAt, view_get_Size, view_IndexOf, view_GetMany,
};

static struct cookie_iterator *impl_from_IIterator_HttpCookie( IIterator_HttpCookie *iface )
{
    return CONTAINING_RECORD( iface, struct cookie_iterator, IIterator_HttpCookie_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_HttpCookie *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IAgileObject ) && !IsEqualGUID( iid, &IID_IIterator_HttpCookie ))
        return E_NOINTERFACE;
    *out = iface;
    IIterator_HttpCookie_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI iterator_AddRef( IIterator_HttpCookie *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_HttpCookie( iface )->ref );
}

static ULONG WINAPI iterator_Release( IIterator_HttpCookie *iface )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_HttpCookie_Release( &impl->view->IVectorView_HttpCookie_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_HttpCookie *iface, ULONG *count, IID **iids )
{
    static const IID *const ids[] = {&IID_IIterator_HttpCookie};
    return http_copy_iids( ids, ARRAY_SIZE(ids), count, iids );
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_HttpCookie *iface, HSTRING *name )
{
    static const WCHAR type[] = L"Windows.Foundation.Collections.IIterator`1<Windows.Web.Http.HttpCookie>";
    if (!name) return E_POINTER;
    return WindowsCreateString( type, ARRAY_SIZE(type) - 1, name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_HttpCookie *iface, TrustLevel *level )
{
    return view_GetTrustLevel( NULL, level );
}

static HRESULT WINAPI iterator_get_Current( IIterator_HttpCookie *iface, IHttpCookie **value )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    HRESULT hr;

    AcquireSRWLockShared( &impl->lock );
    hr = view_GetAt( &impl->view->IVectorView_HttpCookie_iface, impl->index, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_HttpCookie *iface, boolean *value )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->index < impl->view->size;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_HttpCookie *iface, boolean *value )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    HRESULT hr = S_OK;

    if (!value) return E_POINTER;
    AcquireSRWLockExclusive( &impl->lock );
    if (impl->index == impl->view->size) hr = E_BOUNDS;
    else ++impl->index;
    *value = impl->index < impl->view->size;
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI iterator_GetMany( IIterator_HttpCookie *iface, UINT32 capacity, IHttpCookie **items, UINT32 *count )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = view_GetMany( &impl->view->IVectorView_HttpCookie_iface, impl->index, capacity, items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static const IIterator_HttpCookieVtbl iterator_vtbl =
{
    iterator_QueryInterface, iterator_AddRef, iterator_Release,
    iterator_GetIids, iterator_GetRuntimeClassName, iterator_GetTrustLevel,
    iterator_get_Current, iterator_get_HasCurrent, iterator_MoveNext, iterator_GetMany,
};

DEFINE_IINSPECTABLE( iterable, IIterable_HttpCookie, struct cookie_view, IVectorView_HttpCookie_iface )

static HRESULT WINAPI iterable_First( IIterable_HttpCookie *iface, IIterator_HttpCookie **out )
{
    struct cookie_iterator *iter;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_HttpCookie_iface.lpVtbl = &iterator_vtbl;
    iter->ref = 1;
    iter->view = impl_from_IIterable_HttpCookie( iface );
    IIterable_HttpCookie_AddRef( iface );
    *out = &iter->IIterator_HttpCookie_iface;
    return S_OK;
}

static const IIterable_HttpCookieVtbl iterable_vtbl =
{
    iterable_QueryInterface, iterable_AddRef, iterable_Release,
    iterable_GetIids, iterable_GetRuntimeClassName, iterable_GetTrustLevel,
    iterable_First,
};

/* Takes ownership of the array and its references on success. */
HRESULT http_cookie_view_create( IHttpCookie **items, UINT32 size, IVectorView_HttpCookie **out )
{
    struct cookie_view *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVectorView_HttpCookie_iface.lpVtbl = &view_vtbl;
    impl->IIterable_HttpCookie_iface.lpVtbl = &iterable_vtbl;
    impl->ref = 1;
    impl->items = items;
    impl->size = size;
    *out = &impl->IVectorView_HttpCookie_iface;
    return S_OK;
}
