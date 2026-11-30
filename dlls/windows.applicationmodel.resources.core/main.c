/*
 * Windows.ApplicationModel.Resources.Core
 *
 * Copyright 2026 w4am contributors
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

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "wingdi.h"
#include "winuser.h"
#include "winstring.h"
#include "initguid.h"
#include "activation.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_ApplicationModel_Resources_Core
#include "windows.applicationmodel.resources.core.h"

#include "wine/debug.h"

extern IActivationFactory *resource_manager_factory;

WINE_DEFAULT_DEBUG_CHANNEL(resources);

struct pair
{
    HSTRING key;
    HSTRING value;
};

/* Case-insensitive HSTRING -> HSTRING store; MRT qualifier names are case-insensitive. */
struct store
{
    struct pair *items;
    UINT32 count;
    UINT32 capacity;
};

static const WCHAR *raw( HSTRING str )
{
    return WindowsGetStringRawBuffer( str, NULL );
}

static int store_find( const struct store *store, HSTRING key )
{
    UINT32 i;
    for (i = 0; i < store->count; i++) if (!wcsicmp( raw( store->items[i].key ), raw( key ) )) return i;
    return -1;
}

static int store_find_str( const struct store *store, const WCHAR *key )
{
    UINT32 i;
    for (i = 0; i < store->count; i++) if (!wcsicmp( raw( store->items[i].key ), key )) return i;
    return -1;
}

static HRESULT store_set( struct store *store, const WCHAR *key, const WCHAR *value, BOOL *replaced )
{
    HSTRING k, v;
    HRESULT hr;
    int i;

    if (FAILED(hr = WindowsCreateString( value, wcslen( value ), &v ))) return hr;
    if ((i = store_find_str( store, key )) >= 0)
    {
        WindowsDeleteString( store->items[i].value );
        store->items[i].value = v;
        if (replaced) *replaced = TRUE;
        return S_OK;
    }
    if (FAILED(hr = WindowsCreateString( key, wcslen( key ), &k )))
    {
        WindowsDeleteString( v );
        return hr;
    }
    if (store->count == store->capacity)
    {
        UINT32 capacity = max( 16, store->capacity * 2 );
        struct pair *items = realloc( store->items, capacity * sizeof(*items) );
        if (!items)
        {
            WindowsDeleteString( k );
            WindowsDeleteString( v );
            return E_OUTOFMEMORY;
        }
        store->items = items;
        store->capacity = capacity;
    }
    store->items[store->count].key = k;
    store->items[store->count++].value = v;
    if (replaced) *replaced = FALSE;
    return S_OK;
}

static void store_remove_at( struct store *store, UINT32 i )
{
    WindowsDeleteString( store->items[i].key );
    WindowsDeleteString( store->items[i].value );
    memmove( &store->items[i], &store->items[i + 1], (store->count - i - 1) * sizeof(*store->items) );
    store->count--;
}

static void store_clear( struct store *store )
{
    while (store->count) store_remove_at( store, store->count - 1 );
}

static HRESULT store_copy( struct store *dst, const struct store *src )
{
    HRESULT hr = S_OK;
    UINT32 i;
    for (i = 0; SUCCEEDED(hr) && i < src->count; i++)
        hr = store_set( dst, raw( src->items[i].key ), raw( src->items[i].value ), NULL );
    return hr;
}

/* Process-wide values set through SetGlobalQualifierValue. */
static CRITICAL_SECTION global_cs;
static CRITICAL_SECTION_DEBUG global_cs_debug =
{
    0, 0, &global_cs,
    { &global_cs_debug.ProcessLocksList, &global_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": global_cs") }
};
static CRITICAL_SECTION global_cs = { &global_cs_debug, -1, 0, 0, 0, 0 };
static struct store global_values;

static HRESULT fill_defaults( struct store *store )
{
    WCHAR locale[LOCALE_NAME_MAX_LENGTH], region[16], scale[16];
    UINT dpi = 96;
    HDC dc;
    HRESULT hr;

    if (!GetUserDefaultLocaleName( locale, ARRAY_SIZE(locale) )) wcscpy( locale, L"en-US" );
    if (!GetLocaleInfoEx( locale, LOCALE_SISO3166CTRYNAME, region, ARRAY_SIZE(region) )) wcscpy( region, L"US" );
    if ((dc = GetDC( 0 )))
    {
        dpi = GetDeviceCaps( dc, LOGPIXELSX );
        ReleaseDC( 0, dc );
    }
    swprintf( scale, ARRAY_SIZE(scale), L"%u", MulDiv( dpi, 100, 96 ) );

    if (FAILED(hr = store_set( store, L"Language", locale, NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"Contrast", L"standard", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"Scale", scale, NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"HomeRegion", region, NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"TargetSize", L"0", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"LayoutDirection", L"LTR", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"Theme", L"dark", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"AlternateForm", L"", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"Configuration", L"", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"DXFeatureLevel", L"DX11", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"DeviceFamily", L"Desktop", NULL ))) return hr;
    if (FAILED(hr = store_set( store, L"Custom", L"", NULL ))) return hr;

    EnterCriticalSection( &global_cs );
    hr = store_copy( store, &global_values );
    LeaveCriticalSection( &global_cs );
    return hr;
}

/* IVectorView<HSTRING>, IIterable<HSTRING> and IIterator<HSTRING> */

struct hstring_vector
{
    IVectorView_HSTRING IVectorView_HSTRING_iface;
    IIterable_HSTRING IIterable_HSTRING_iface;
    LONG ref;
    UINT32 count;
    HSTRING values[1];
};

struct hstring_iterator
{
    IIterator_HSTRING IIterator_HSTRING_iface;
    LONG ref;
    struct hstring_vector *vector;
    UINT32 index;
};

static inline struct hstring_vector *impl_from_IVectorView_HSTRING( IVectorView_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct hstring_vector, IVectorView_HSTRING_iface );
}

static inline struct hstring_vector *impl_from_IIterable_HSTRING( IIterable_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct hstring_vector, IIterable_HSTRING_iface );
}

static inline struct hstring_iterator *impl_from_IIterator_HSTRING( IIterator_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct hstring_iterator, IIterator_HSTRING_iface );
}

static HRESULT WINAPI vector_QueryInterface( IVectorView_HSTRING *iface, REFIID iid, void **out )
{
    struct hstring_vector *impl = impl_from_IVectorView_HSTRING( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_HSTRING ))
    {
        IVectorView_HSTRING_AddRef( (*out = &impl->IVectorView_HSTRING_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IIterable_HSTRING ))
    {
        IIterable_HSTRING_AddRef( (*out = &impl->IIterable_HSTRING_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI vector_AddRef( IVectorView_HSTRING *iface )
{
    struct hstring_vector *impl = impl_from_IVectorView_HSTRING( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI vector_Release( IVectorView_HSTRING *iface )
{
    struct hstring_vector *impl = impl_from_IVectorView_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) WindowsDeleteString( impl->values[i] );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI vector_GetIids( IVectorView_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_GetRuntimeClassName( IVectorView_HSTRING *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.ApplicationModel.Resources.Core.ResourceContextLanguagesVectorView";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI vector_GetTrustLevel( IVectorView_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI vector_GetAt( IVectorView_HSTRING *iface, UINT32 index, HSTRING *value )
{
    struct hstring_vector *impl = impl_from_IVectorView_HSTRING( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->count) return E_BOUNDS;
    return WindowsDuplicateString( impl->values[index], value );
}

static HRESULT WINAPI vector_get_Size( IVectorView_HSTRING *iface, UINT32 *value )
{
    struct hstring_vector *impl = impl_from_IVectorView_HSTRING( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->count;
    return S_OK;
}

static HRESULT WINAPI vector_IndexOf( IVectorView_HSTRING *iface, HSTRING element, UINT32 *index, BOOLEAN *found )
{
    struct hstring_vector *impl = impl_from_IVectorView_HSTRING( iface );
    INT32 order;
    UINT32 i;

    TRACE( "iface %p, element %s, index %p, found %p.\n", iface, debugstr_hstring( element ), index, found );

    for (i = 0; i < impl->count; i++)
    {
        if (FAILED(WindowsCompareStringOrdinal( impl->values[i], element, &order )) || order) continue;
        *index = i;
        *found = TRUE;
        return S_OK;
    }
    *index = 0;
    *found = FALSE;
    return S_OK;
}

static HRESULT WINAPI vector_GetMany( IVectorView_HSTRING *iface, UINT32 start, UINT32 size, HSTRING *items, UINT32 *count )
{
    struct hstring_vector *impl = impl_from_IVectorView_HSTRING( iface );
    HRESULT hr = S_OK;
    UINT32 i;

    TRACE( "iface %p, start %u, size %u, items %p, count %p.\n", iface, start, size, items, count );

    *count = 0;
    for (i = start; i < impl->count && i - start < size; i++)
    {
        if (FAILED(hr = WindowsDuplicateString( impl->values[i], &items[i - start] ))) break;
        (*count)++;
    }
    return hr;
}

static const struct IVectorView_HSTRINGVtbl vector_vtbl =
{
    vector_QueryInterface,
    vector_AddRef,
    vector_Release,
    vector_GetIids,
    vector_GetRuntimeClassName,
    vector_GetTrustLevel,
    vector_GetAt,
    vector_get_Size,
    vector_IndexOf,
    vector_GetMany,
};

static HRESULT WINAPI iterator_QueryInterface( IIterator_HSTRING *iface, REFIID iid, void **out )
{
    struct hstring_iterator *impl = impl_from_IIterator_HSTRING( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_HSTRING ))
    {
        IIterator_HSTRING_AddRef( (*out = &impl->IIterator_HSTRING_iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_HSTRING *iface )
{
    struct hstring_iterator *impl = impl_from_IIterator_HSTRING( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI iterator_Release( IIterator_HSTRING *iface )
{
    struct hstring_iterator *impl = impl_from_IIterator_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_HSTRING_Release( &impl->vector->IVectorView_HSTRING_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_HSTRING *iface, HSTRING *class_name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_HSTRING *iface, HSTRING *value )
{
    struct hstring_iterator *impl = impl_from_IIterator_HSTRING( iface );
    return IVectorView_HSTRING_GetAt( &impl->vector->IVectorView_HSTRING_iface, impl->index, value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_HSTRING *iface, boolean *value )
{
    struct hstring_iterator *impl = impl_from_IIterator_HSTRING( iface );
    *value = impl->index < impl->vector->count;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_HSTRING *iface, boolean *value )
{
    struct hstring_iterator *impl = impl_from_IIterator_HSTRING( iface );
    if (impl->index < impl->vector->count) impl->index++;
    return iterator_get_HasCurrent( iface, value );
}

static HRESULT WINAPI iterator_GetMany( IIterator_HSTRING *iface, UINT32 size, HSTRING *items, UINT *count )
{
    struct hstring_iterator *impl = impl_from_IIterator_HSTRING( iface );
    HRESULT hr = IVectorView_HSTRING_GetMany( &impl->vector->IVectorView_HSTRING_iface, impl->index, size, items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    return hr;
}

static const struct IIterator_HSTRINGVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static HRESULT WINAPI iterable_QueryInterface( IIterable_HSTRING *iface, REFIID iid, void **out )
{
    struct hstring_vector *impl = impl_from_IIterable_HSTRING( iface );
    return IVectorView_HSTRING_QueryInterface( &impl->IVectorView_HSTRING_iface, iid, out );
}

static ULONG WINAPI iterable_AddRef( IIterable_HSTRING *iface )
{
    struct hstring_vector *impl = impl_from_IIterable_HSTRING( iface );
    return IVectorView_HSTRING_AddRef( &impl->IVectorView_HSTRING_iface );
}

static ULONG WINAPI iterable_Release( IIterable_HSTRING *iface )
{
    struct hstring_vector *impl = impl_from_IIterable_HSTRING( iface );
    return IVectorView_HSTRING_Release( &impl->IVectorView_HSTRING_iface );
}

static HRESULT WINAPI iterable_GetIids( IIterable_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI iterable_GetRuntimeClassName( IIterable_HSTRING *iface, HSTRING *class_name )
{
    struct hstring_vector *impl = impl_from_IIterable_HSTRING( iface );
    return vector_GetRuntimeClassName( &impl->IVectorView_HSTRING_iface, class_name );
}

static HRESULT WINAPI iterable_GetTrustLevel( IIterable_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterable_First( IIterable_HSTRING *iface, IIterator_HSTRING **value )
{
    struct hstring_vector *impl = impl_from_IIterable_HSTRING( iface );
    struct hstring_iterator *iter;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_HSTRING_iface.lpVtbl = &iterator_vtbl;
    iter->ref = 1;
    iter->vector = impl;
    IVectorView_HSTRING_AddRef( &impl->IVectorView_HSTRING_iface );
    *value = &iter->IIterator_HSTRING_iface;
    return S_OK;
}

static const struct IIterable_HSTRINGVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    iterable_First,
};

static HRESULT create_hstring_vector( const HSTRING *values, UINT32 count, IVectorView_HSTRING **out )
{
    struct hstring_vector *impl;
    HRESULT hr = S_OK;
    UINT32 i;

    if (!(impl = calloc( 1, offsetof( struct hstring_vector, values[max( count, 1 )] ) ))) return E_OUTOFMEMORY;
    impl->IVectorView_HSTRING_iface.lpVtbl = &vector_vtbl;
    impl->IIterable_HSTRING_iface.lpVtbl = &iterable_vtbl;
    impl->ref = 1;
    for (i = 0; SUCCEEDED(hr) && i < count; i++)
        if (SUCCEEDED(hr = WindowsDuplicateString( values[i], &impl->values[i] ))) impl->count++;
    if (FAILED(hr))
    {
        vector_Release( &impl->IVectorView_HSTRING_iface );
        return hr;
    }
    *out = &impl->IVectorView_HSTRING_iface;
    return S_OK;
}

/* IObservableMap<HSTRING, HSTRING> and IMap<HSTRING, HSTRING> */

struct qualifier_map
{
    IObservableMap_HSTRING_HSTRING IObservableMap_HSTRING_HSTRING_iface;
    IMap_HSTRING_HSTRING IMap_HSTRING_HSTRING_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    struct store store;
};

static inline struct qualifier_map *impl_from_IObservableMap_HSTRING_HSTRING( IObservableMap_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct qualifier_map, IObservableMap_HSTRING_HSTRING_iface );
}

static inline struct qualifier_map *impl_from_IMap_HSTRING_HSTRING( IMap_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct qualifier_map, IMap_HSTRING_HSTRING_iface );
}

static HRESULT WINAPI observable_QueryInterface( IObservableMap_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    struct qualifier_map *impl = impl_from_IObservableMap_HSTRING_HSTRING( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IObservableMap_HSTRING_HSTRING ))
    {
        IObservableMap_HSTRING_HSTRING_AddRef( (*out = &impl->IObservableMap_HSTRING_HSTRING_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IMap_HSTRING_HSTRING ))
    {
        IMap_HSTRING_HSTRING_AddRef( (*out = &impl->IMap_HSTRING_HSTRING_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI observable_AddRef( IObservableMap_HSTRING_HSTRING *iface )
{
    struct qualifier_map *impl = impl_from_IObservableMap_HSTRING_HSTRING( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI observable_Release( IObservableMap_HSTRING_HSTRING *iface )
{
    struct qualifier_map *impl = impl_from_IObservableMap_HSTRING_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        store_clear( &impl->store );
        free( impl->store.items );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI observable_GetIids( IObservableMap_HSTRING_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI observable_GetRuntimeClassName( IObservableMap_HSTRING_HSTRING *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.ApplicationModel.Resources.Core.ResourceQualifierObservableMap";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI observable_GetTrustLevel( IObservableMap_HSTRING_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI observable_add_MapChanged( IObservableMap_HSTRING_HSTRING *iface,
        IMapChangedEventHandler_HSTRING_HSTRING *handler, EventRegistrationToken *token )
{
    static LONG next;
    FIXME( "iface %p, handler %p, token %p: change notifications are not raised.\n", iface, handler, token );
    token->value = InterlockedIncrement( &next );
    return S_OK;
}

static HRESULT WINAPI observable_remove_MapChanged( IObservableMap_HSTRING_HSTRING *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return S_OK;
}

static const struct IObservableMap_HSTRING_HSTRINGVtbl observable_vtbl =
{
    observable_QueryInterface,
    observable_AddRef,
    observable_Release,
    observable_GetIids,
    observable_GetRuntimeClassName,
    observable_GetTrustLevel,
    observable_add_MapChanged,
    observable_remove_MapChanged,
};

static HRESULT WINAPI map_QueryInterface( IMap_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    return observable_QueryInterface( &impl->IObservableMap_HSTRING_HSTRING_iface, iid, out );
}

static ULONG WINAPI map_AddRef( IMap_HSTRING_HSTRING *iface )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    return observable_AddRef( &impl->IObservableMap_HSTRING_HSTRING_iface );
}

static ULONG WINAPI map_Release( IMap_HSTRING_HSTRING *iface )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    return observable_Release( &impl->IObservableMap_HSTRING_HSTRING_iface );
}

static HRESULT WINAPI map_GetIids( IMap_HSTRING_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI map_GetRuntimeClassName( IMap_HSTRING_HSTRING *iface, HSTRING *class_name )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    return observable_GetRuntimeClassName( &impl->IObservableMap_HSTRING_HSTRING_iface, class_name );
}

static HRESULT WINAPI map_GetTrustLevel( IMap_HSTRING_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI map_Lookup( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING *value )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    HRESULT hr = E_BOUNDS;
    int i;

    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if ((i = store_find( &impl->store, key )) >= 0) hr = WindowsDuplicateString( impl->store.items[i].value, value );
    LeaveCriticalSection( &impl->cs );

    TRACE( "iface %p, key %s -> %s, hr %#lx.\n", iface, debugstr_hstring( key ), debugstr_hstring( *value ), hr );
    return hr;
}

static HRESULT WINAPI map_get_Size( IMap_HSTRING_HSTRING *iface, UINT32 *size )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    *size = impl->store.count;
    return S_OK;
}

static HRESULT WINAPI map_HasKey( IMap_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );

    EnterCriticalSection( &impl->cs );
    *found = store_find( &impl->store, key ) >= 0;
    LeaveCriticalSection( &impl->cs );
    TRACE( "iface %p, key %s -> %u.\n", iface, debugstr_hstring( key ), *found );
    return S_OK;
}

static HRESULT WINAPI map_GetView( IMap_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **view )
{
    FIXME( "iface %p, view %p stub!\n", iface, view );
    *view = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI map_Insert( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING value, boolean *replaced )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    BOOL was_replaced = FALSE;
    HRESULT hr;

    TRACE( "iface %p, key %s, value %s.\n", iface, debugstr_hstring( key ), debugstr_hstring( value ) );

    EnterCriticalSection( &impl->cs );
    hr = store_set( &impl->store, raw( key ), raw( value ), &was_replaced );
    LeaveCriticalSection( &impl->cs );
    if (replaced) *replaced = was_replaced;
    return hr;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_HSTRING *iface, HSTRING key )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    HRESULT hr = E_BOUNDS;
    int i;

    EnterCriticalSection( &impl->cs );
    if ((i = store_find( &impl->store, key )) >= 0)
    {
        store_remove_at( &impl->store, i );
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI map_Clear( IMap_HSTRING_HSTRING *iface )
{
    struct qualifier_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );

    EnterCriticalSection( &impl->cs );
    store_clear( &impl->store );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const struct IMap_HSTRING_HSTRINGVtbl map_vtbl =
{
    map_QueryInterface,
    map_AddRef,
    map_Release,
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    map_Lookup,
    map_get_Size,
    map_HasKey,
    map_GetView,
    map_Insert,
    map_Remove,
    map_Clear,
};

static HRESULT create_qualifier_map( const struct store *source, struct qualifier_map **out )
{
    struct qualifier_map *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IObservableMap_HSTRING_HSTRING_iface.lpVtbl = &observable_vtbl;
    impl->IMap_HSTRING_HSTRING_iface.lpVtbl = &map_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": qualifier_map.cs");

    hr = source ? store_copy( &impl->store, source ) : fill_defaults( &impl->store );
    if (FAILED(hr))
    {
        observable_Release( &impl->IObservableMap_HSTRING_HSTRING_iface );
        return hr;
    }
    *out = impl;
    return S_OK;
}

/* ResourceContext */

struct resource_context
{
    IResourceContext IResourceContext_iface;
    LONG ref;
    struct qualifier_map *qualifiers;
    IVectorView_HSTRING *languages;
};

static inline struct resource_context *impl_from_IResourceContext( IResourceContext *iface )
{
    return CONTAINING_RECORD( iface, struct resource_context, IResourceContext_iface );
}

static HRESULT create_resource_context( struct resource_context *source, IResourceContext **out );

static HRESULT default_languages( IVectorView_HSTRING **out )
{
    WCHAR buffer[1024];
    ULONG count = 0, size = ARRAY_SIZE(buffer);
    HSTRING values[32];
    UINT32 n = 0;
    const WCHAR *p;
    HRESULT hr = S_OK;

    memset( buffer, 0, sizeof(buffer) );
    if (!GetUserPreferredUILanguages( MUI_LANGUAGE_NAME, &count, buffer, &size ) || !buffer[0])
    {
        memset( buffer, 0, sizeof(buffer) );
        wcscpy( buffer, L"en-US" );
    }
    for (p = buffer; *p && n < ARRAY_SIZE(values); p += wcslen( p ) + 1)
    {
        if (FAILED(hr = WindowsCreateString( p, wcslen( p ), &values[n] ))) break;
        n++;
    }
    if (SUCCEEDED(hr)) hr = create_hstring_vector( values, n, out );
    while (n) WindowsDeleteString( values[--n] );
    return hr;
}

static HRESULT WINAPI context_QueryInterface( IResourceContext *iface, REFIID iid, void **out )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IResourceContext ))
    {
        IResourceContext_AddRef( (*out = &impl->IResourceContext_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI context_AddRef( IResourceContext *iface )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI context_Release( IResourceContext *iface )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        observable_Release( &impl->qualifiers->IObservableMap_HSTRING_HSTRING_iface );
        if (impl->languages) IVectorView_HSTRING_Release( impl->languages );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI context_GetIids( IResourceContext *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI context_GetRuntimeClassName( IResourceContext *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceContext,
                                wcslen( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceContext ), class_name );
}

static HRESULT WINAPI context_GetTrustLevel( IResourceContext *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI context_get_QualifierValues( IResourceContext *iface, IObservableMap_HSTRING_HSTRING **value )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = &impl->qualifiers->IObservableMap_HSTRING_HSTRING_iface;
    IObservableMap_HSTRING_HSTRING_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI context_Reset( IResourceContext *iface )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );
    HRESULT hr;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->qualifiers->cs );
    store_clear( &impl->qualifiers->store );
    hr = fill_defaults( &impl->qualifiers->store );
    LeaveCriticalSection( &impl->qualifiers->cs );
    return hr;
}

static HRESULT WINAPI context_ResetQualifierValues( IResourceContext *iface, IIterable_HSTRING *names )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );
    struct store defaults = {0};
    IIterator_HSTRING *iter;
    boolean has_current;
    HSTRING name;
    HRESULT hr;
    int i, j;

    TRACE( "iface %p, names %p.\n", iface, names );

    if (FAILED(hr = fill_defaults( &defaults ))) goto done;
    if (FAILED(hr = IIterable_HSTRING_First( names, &iter ))) goto done;
    EnterCriticalSection( &impl->qualifiers->cs );
    for (hr = IIterator_HSTRING_get_HasCurrent( iter, &has_current ); SUCCEEDED(hr) && has_current;
         hr = IIterator_HSTRING_MoveNext( iter, &has_current ))
    {
        if (FAILED(hr = IIterator_HSTRING_get_Current( iter, &name ))) break;
        if ((j = store_find( &defaults, name )) >= 0)
            hr = store_set( &impl->qualifiers->store, raw( defaults.items[j].key ), raw( defaults.items[j].value ), NULL );
        else if ((i = store_find( &impl->qualifiers->store, name )) >= 0)
            store_remove_at( &impl->qualifiers->store, i );
        WindowsDeleteString( name );
        if (FAILED(hr)) break;
    }
    LeaveCriticalSection( &impl->qualifiers->cs );
    IIterator_HSTRING_Release( iter );
done:
    store_clear( &defaults );
    free( defaults.items );
    return hr;
}

static HRESULT WINAPI context_OverrideToMatch( IResourceContext *iface, IIterable_ResourceQualifier *result )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );
    IIterator_ResourceQualifier *iter;
    IResourceQualifier *qualifier;
    HSTRING name, value;
    boolean has_current;
    HRESULT hr;

    TRACE( "iface %p, result %p.\n", iface, result );

    if (FAILED(hr = IIterable_ResourceQualifier_First( result, &iter ))) return hr;
    for (hr = IIterator_ResourceQualifier_get_HasCurrent( iter, &has_current ); SUCCEEDED(hr) && has_current;
         hr = IIterator_ResourceQualifier_MoveNext( iter, &has_current ))
    {
        if (FAILED(hr = IIterator_ResourceQualifier_get_Current( iter, &qualifier ))) break;
        if (SUCCEEDED(hr = IResourceQualifier_get_QualifierName( qualifier, &name )))
        {
            if (SUCCEEDED(hr = IResourceQualifier_get_QualifierValue( qualifier, &value )))
            {
                EnterCriticalSection( &impl->qualifiers->cs );
                hr = store_set( &impl->qualifiers->store, raw( name ), raw( value ), NULL );
                LeaveCriticalSection( &impl->qualifiers->cs );
                WindowsDeleteString( value );
            }
            WindowsDeleteString( name );
        }
        IResourceQualifier_Release( qualifier );
        if (FAILED(hr)) break;
    }
    IIterator_ResourceQualifier_Release( iter );
    return hr;
}

static HRESULT WINAPI context_Clone( IResourceContext *iface, IResourceContext **clone )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );
    TRACE( "iface %p, clone %p.\n", iface, clone );
    return create_resource_context( impl, clone );
}

static HRESULT WINAPI context_get_Languages( IResourceContext *iface, IVectorView_HSTRING **value )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = impl->languages;
    IVectorView_HSTRING_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI context_put_Languages( IResourceContext *iface, IVectorView_HSTRING *languages )
{
    struct resource_context *impl = impl_from_IResourceContext( iface );
    IVectorView_HSTRING *copy;
    HSTRING values[64];
    UINT32 count = 0;
    HRESULT hr;

    TRACE( "iface %p, languages %p.\n", iface, languages );

    if (!languages) return E_INVALIDARG;
    if (FAILED(hr = IVectorView_HSTRING_GetMany( languages, 0, ARRAY_SIZE(values), values, &count ))) return hr;
    if (SUCCEEDED(hr = create_hstring_vector( values, count, &copy )))
    {
        IVectorView_HSTRING_Release( impl->languages );
        impl->languages = copy;
        if (count)
        {
            EnterCriticalSection( &impl->qualifiers->cs );
            hr = store_set( &impl->qualifiers->store, L"Language", raw( values[0] ), NULL );
            LeaveCriticalSection( &impl->qualifiers->cs );
        }
    }
    while (count) WindowsDeleteString( values[--count] );
    return hr;
}

static const struct IResourceContextVtbl context_vtbl =
{
    context_QueryInterface,
    context_AddRef,
    context_Release,
    context_GetIids,
    context_GetRuntimeClassName,
    context_GetTrustLevel,
    context_get_QualifierValues,
    context_Reset,
    context_ResetQualifierValues,
    context_OverrideToMatch,
    context_Clone,
    context_get_Languages,
    context_put_Languages,
};

static HRESULT create_resource_context( struct resource_context *source, IResourceContext **out )
{
    struct resource_context *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IResourceContext_iface.lpVtbl = &context_vtbl;
    impl->ref = 1;

    if (source)
    {
        EnterCriticalSection( &source->qualifiers->cs );
        hr = create_qualifier_map( &source->qualifiers->store, &impl->qualifiers );
        LeaveCriticalSection( &source->qualifiers->cs );
        if (SUCCEEDED(hr))
        {
            impl->languages = source->languages;
            IVectorView_HSTRING_AddRef( impl->languages );
        }
    }
    else if (SUCCEEDED(hr = create_qualifier_map( NULL, &impl->qualifiers )))
        hr = default_languages( &impl->languages );

    if (FAILED(hr))
    {
        if (impl->qualifiers) observable_Release( &impl->qualifiers->IObservableMap_HSTRING_HSTRING_iface );
        if (impl->languages) IVectorView_HSTRING_Release( impl->languages );
        free( impl );
        return hr;
    }
    *out = &impl->IResourceContext_iface;
    return S_OK;
}

/* Activation factory with IResourceContextStatics, Statics2 and Statics3 */

struct factory
{
    IActivationFactory IActivationFactory_iface;
    IResourceContextStatics IResourceContextStatics_iface;
    IResourceContextStatics2 IResourceContextStatics2_iface;
    IResourceContextStatics3 IResourceContextStatics3_iface;
    LONG ref;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IResourceContextStatics ))
        *out = &impl->IResourceContextStatics_iface;
    else if (IsEqualGUID( iid, &IID_IResourceContextStatics2 ))
        *out = &impl->IResourceContextStatics2_iface;
    else if (IsEqualGUID( iid, &IID_IResourceContextStatics3 ))
        *out = &impl->IResourceContextStatics3_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    return create_resource_context( NULL, (IResourceContext **)instance );
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

#define DEFINE_STATICS_IINSPECTABLE( pfx, iface_type )                                              \
    static inline struct factory *impl_from_##iface_type( iface_type *iface )                     \
    {                                                                                            \
        return CONTAINING_RECORD( iface, struct factory, iface_type##_iface );                   \
    }                                                                                            \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )      \
    {                                                                                            \
        return factory_QueryInterface( &impl_from_##iface_type( iface )->IActivationFactory_iface, iid, out ); \
    }                                                                                            \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                        \
    {                                                                                            \
        return factory_AddRef( &impl_from_##iface_type( iface )->IActivationFactory_iface );     \
    }                                                                                            \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                       \
    {                                                                                            \
        return factory_Release( &impl_from_##iface_type( iface )->IActivationFactory_iface );    \
    }                                                                                            \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )       \
    {                                                                                            \
        return E_NOTIMPL;                                                                        \
    }                                                                                            \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )    \
    {                                                                                            \
        return E_NOTIMPL;                                                                        \
    }                                                                                            \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )      \
    {                                                                                            \
        *trust_level = BaseTrust;                                                                \
        return S_OK;                                                                             \
    }

DEFINE_STATICS_IINSPECTABLE( statics, IResourceContextStatics )
DEFINE_STATICS_IINSPECTABLE( statics2, IResourceContextStatics2 )
DEFINE_STATICS_IINSPECTABLE( statics3, IResourceContextStatics3 )

static HRESULT WINAPI statics_CreateMatchingContext( IResourceContextStatics *iface,
        IIterable_ResourceQualifier *result, IResourceContext **value )
{
    HRESULT hr;

    TRACE( "iface %p, result %p, value %p.\n", iface, result, value );

    if (FAILED(hr = create_resource_context( NULL, value ))) return hr;
    if (result && FAILED(hr = IResourceContext_OverrideToMatch( *value, result )))
    {
        IResourceContext_Release( *value );
        *value = NULL;
    }
    return hr;
}

static const struct IResourceContextStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_CreateMatchingContext,
};

static HRESULT WINAPI statics2_GetForCurrentView( IResourceContextStatics2 *iface, IResourceContext **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return create_resource_context( NULL, value );
}

static HRESULT WINAPI statics2_SetGlobalQualifierValue( IResourceContextStatics2 *iface, HSTRING key, HSTRING value )
{
    HRESULT hr;

    TRACE( "iface %p, key %s, value %s.\n", iface, debugstr_hstring( key ), debugstr_hstring( value ) );

    if (!key) return E_INVALIDARG;
    EnterCriticalSection( &global_cs );
    hr = store_set( &global_values, raw( key ), raw( value ), NULL );
    LeaveCriticalSection( &global_cs );
    return hr;
}

static HRESULT WINAPI statics2_ResetGlobalQualifierValues( IResourceContextStatics2 *iface )
{
    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &global_cs );
    store_clear( &global_values );
    LeaveCriticalSection( &global_cs );
    return S_OK;
}

static HRESULT WINAPI statics2_ResetGlobalQualifierValuesForSpecifiedQualifiers( IResourceContextStatics2 *iface,
        IIterable_HSTRING *names )
{
    IIterator_HSTRING *iter;
    boolean has_current;
    HSTRING name;
    HRESULT hr;
    int i;

    TRACE( "iface %p, names %p.\n", iface, names );

    if (FAILED(hr = IIterable_HSTRING_First( names, &iter ))) return hr;
    EnterCriticalSection( &global_cs );
    for (hr = IIterator_HSTRING_get_HasCurrent( iter, &has_current ); SUCCEEDED(hr) && has_current;
         hr = IIterator_HSTRING_MoveNext( iter, &has_current ))
    {
        if (FAILED(hr = IIterator_HSTRING_get_Current( iter, &name ))) break;
        if ((i = store_find( &global_values, name )) >= 0) store_remove_at( &global_values, i );
        WindowsDeleteString( name );
    }
    LeaveCriticalSection( &global_cs );
    IIterator_HSTRING_Release( iter );
    return hr;
}

static HRESULT WINAPI statics2_GetForViewIndependentUse( IResourceContextStatics2 *iface, IResourceContext **loader )
{
    TRACE( "iface %p, loader %p.\n", iface, loader );
    return create_resource_context( NULL, loader );
}

static const struct IResourceContextStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    statics2_GetForCurrentView,
    statics2_SetGlobalQualifierValue,
    statics2_ResetGlobalQualifierValues,
    statics2_ResetGlobalQualifierValuesForSpecifiedQualifiers,
    statics2_GetForViewIndependentUse,
};

static HRESULT WINAPI statics3_SetGlobalQualifierValueWithPersistence( IResourceContextStatics3 *iface,
        HSTRING key, HSTRING value, ResourceQualifierPersistence persistence )
{
    struct factory *impl = impl_from_IResourceContextStatics3( iface );

    TRACE( "iface %p, key %s, value %s, persistence %d.\n", iface, debugstr_hstring( key ),
           debugstr_hstring( value ), persistence );
    if (persistence != ResourceQualifierPersistence_None) FIXME( "persistence %d is not stored.\n", persistence );
    return statics2_SetGlobalQualifierValue( &impl->IResourceContextStatics2_iface, key, value );
}

static const struct IResourceContextStatics3Vtbl statics3_vtbl =
{
    statics3_QueryInterface,
    statics3_AddRef,
    statics3_Release,
    statics3_GetIids,
    statics3_GetRuntimeClassName,
    statics3_GetTrustLevel,
    statics3_SetGlobalQualifierValueWithPersistence,
};

static struct factory resource_context_factory =
{
    {&factory_vtbl},
    {&statics_vtbl},
    {&statics2_vtbl},
    {&statics3_vtbl},
    1,
};

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *buffer = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;
    if (!wcscmp( buffer, RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceContext ))
        IActivationFactory_QueryInterface( &resource_context_factory.IActivationFactory_iface,
                                           &IID_IActivationFactory, (void **)factory );
    else if (!wcscmp( buffer, RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceManager ))
        IActivationFactory_QueryInterface( resource_manager_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT resources_create_context( IResourceContext **out )
{
    return create_resource_context( NULL, out );
}
