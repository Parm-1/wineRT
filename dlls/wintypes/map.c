/*
 * Copyright 2025 Rémi Bernon for CodeWeavers
 *
 * Modified for W4AM, 2026-11-12: release retained map view entries and fix
 * map iterator GetMany count and advancement, and partition map view snapshots.
 * Reconstruct map storage with immutable node pins for callback-safe snapshots.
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

#if 0
#pragma makedep depend wintypes_private.h
#endif

#define COBJMACROS
#include <winstring.h>
#include <wine/debug.h>

#include "../wintypes/private.h"

WINE_DEFAULT_DEBUG_CHANNEL(combase);

struct map_entry
{
    HSTRING key;
    IInspectable *value;
};

static HRESULT map_entry_init( HSTRING key, IInspectable *value, struct map_entry *entry )
{
    HRESULT hr;
    if (FAILED(hr = WindowsDuplicateString( key, &entry->key ))) return hr;
    IInspectable_AddRef( (entry->value = value) );
    return S_OK;
}

static void map_entry_copy( struct map_entry *dst, const struct map_entry *src )
{
    /* key has been duplicated already and further duplication cannot fail */
    WindowsDuplicateString( src->key, &dst->key );
    IInspectable_AddRef( (dst->value = src->value) );
}

static void map_entry_clear( struct map_entry *entry )
{
    WindowsDeleteString( entry->key );
    entry->key = NULL;
    IInspectable_Release( entry->value );
    entry->value = NULL;
}

/* returns the first entry which is not less than addr, or entries + size if there's none. */
static struct map_entry *map_entries_lower_bound( struct map_entry *entries, UINT32 size, HSTRING key, int *ret )
{
    UINT32 begin = 0, end = size, mid;
    INT32 order;

    while (begin < end)
    {
        mid = begin + (end - begin) / 2;
        WindowsCompareStringOrdinal( entries[mid].key, key, &order );
        if (order < 0) begin = mid + 1;
        else end = mid;
    }
    *ret = -1;
    if (begin < size) WindowsCompareStringOrdinal( entries[begin].key, key, ret );
    return entries + begin;
}

static BOOL map_array_size( SIZE_T count, SIZE_T item_size, SIZE_T offset, SIZE_T *size )
{
    if (count > ((SIZE_T)-1 - offset) / item_size) return FALSE;
    *size = offset + count * item_size;
    return TRUE;
}

/* Each node owns one COM reference. Internal pins never call foreign code. */
struct map_node
{
    LONG ref;
    struct map_entry entry;
};

static HRESULT map_node_create( HSTRING key, IInspectable *value, struct map_node **out )
{
    struct map_node *node;
    HRESULT hr;

    if (!(node = malloc( sizeof(*node) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = map_entry_init( key, value, &node->entry )))
    {
        free( node );
        return hr;
    }
    node->ref = 1;
    *out = node;
    return S_OK;
}

static void map_node_addref( struct map_node *node )
{
    InterlockedIncrement( &node->ref );
}

static void map_node_release( struct map_node *node )
{
    if (!InterlockedDecrement( &node->ref ))
    {
        map_entry_clear( &node->entry );
        free( node );
    }
}

/* Called only with the storage lock held. No COM callbacks or allocations. */
static UINT32 map_nodes_lower_bound( struct map_node **nodes, UINT32 size, HSTRING key, boolean *found )
{
    UINT32 begin = 0, end = size, mid;
    INT32 order;

    while (begin < end)
    {
        mid = begin + (end - begin) / 2;
        WindowsCompareStringOrdinal( nodes[mid]->entry.key, key, &order );
        if (order < 0) begin = mid + 1;
        else end = mid;
    }
    *found = FALSE;
    if (begin < size)
    {
        WindowsCompareStringOrdinal( nodes[begin]->entry.key, key, &order );
        *found = !order;
    }
    return begin;
}

struct pair
{
    IKeyValuePair_HSTRING_IInspectable IKeyValuePair_HSTRING_IInspectable_iface;
    const GUID *iid;
    LONG ref;

    struct map_entry entry;
};

static struct pair *impl_from_IKeyValuePair_HSTRING_IInspectable( IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct pair, IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI pair_QueryInterface( IKeyValuePair_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->iid ))
    {
        IInspectable_AddRef( (*out = &impl->IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI pair_AddRef( IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI pair_Release( IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        map_entry_clear( &impl->entry );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI pair_GetIids( IKeyValuePair_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_GetRuntimeClassName( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_GetTrustLevel( IKeyValuePair_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_get_Key( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *value )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    TRACE( "iface %p, value %p\n", iface, value );
    return WindowsDuplicateString( impl->entry.key, value );
}

static HRESULT WINAPI pair_get_Value( IKeyValuePair_HSTRING_IInspectable *iface, IInspectable **value )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    TRACE( "iface %p, value %p\n", iface, value );
    IInspectable_AddRef( (*value = impl->entry.value) );
    return S_OK;
}

static const IKeyValuePair_HSTRING_IInspectableVtbl pair_vtbl =
{
    pair_QueryInterface,
    pair_AddRef,
    pair_Release,
    /* IInspectable methods */
    pair_GetIids,
    pair_GetRuntimeClassName,
    pair_GetTrustLevel,
    /* IKeyValuePair<HSTRING,IInspectable*> methods */
    pair_get_Key,
    pair_get_Value,
};

static HRESULT pair_create( const GUID *iid, struct map_entry *entry, IKeyValuePair_HSTRING_IInspectable **out )
{
    struct pair *pair;

    if (!(pair = calloc(1, sizeof(*pair)))) return E_OUTOFMEMORY;
    pair->IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &pair_vtbl;
    pair->iid = iid;
    pair->ref = 1;
    map_entry_copy( &pair->entry, entry );

    *out = &pair->IKeyValuePair_HSTRING_IInspectable_iface;
    return S_OK;
}

struct map
{
    IInspectable IInspectable_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    IInspectable *IInspectable_outer;
    struct map_iids iids;
    LONG ref;

    /* All mutable storage, including serial, is protected by this lock.
     * Never call a foreign COM interface while holding it. */
    SRWLOCK lock;
    LONG64 serial;
    UINT32 size;
    UINT32 capacity;
    struct map_node **nodes;
};

struct map_view
{
    IMapView_HSTRING_IInspectable IMapView_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    LONG ref;

    struct map *map;
    LONG64 serial;
    UINT32 size;
    struct map_entry entries[1];
};

struct iterator
{
    IIterator_IKeyValuePair_HSTRING_IInspectable IIterator_IKeyValuePair_HSTRING_IInspectable_iface;
    LONG ref;

    struct map_view *view;
    UINT32 index;
};

static HRESULT map_view_check_serial( struct map_view *view )
{
    HRESULT hr;

    AcquireSRWLockShared( &view->map->lock );
    hr = view->map->serial == view->serial ? S_OK : E_CHANGED_STATE;
    ReleaseSRWLockShared( &view->map->lock );
    return hr;
}

static struct iterator *impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct iterator, IIterator_IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->view->map->iids.iterator ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI iterator_Release( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMapView_HSTRING_IInspectable_Release( &impl->view->IMapView_HSTRING_IInspectable_iface );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_get_Current( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, IKeyValuePair_HSTRING_IInspectable **value )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl->view ))) return hr;
    if (impl->index >= impl->view->size) return E_BOUNDS;
    return pair_create( impl->view->map->iids.pair, impl->view->entries + impl->index, value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->index < impl->view->size;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl->view ))) return hr;
    if (impl->index < impl->view->size) impl->index++;
    return IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iface, value );
}

static HRESULT WINAPI iterator_GetMany( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, UINT32 items_size,
                                        IKeyValuePair_HSTRING_IInspectable **items, UINT *count )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    UINT32 index, len;
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, count %p\n", iface, items_size, items, count );

    if (FAILED(hr = map_view_check_serial( impl->view ))) return hr;
    index = impl->index;
    if (index > impl->view->size) return E_BOUNDS;
    len = min( items_size, impl->view->size - index );
    for (UINT32 i = 0; i < len; ++i)
    {
        if (FAILED(hr = pair_create( impl->view->map->iids.pair, impl->view->entries + index + i, items + i )))
        {
            while (i) IKeyValuePair_HSTRING_IInspectable_Release( items[--i] );
            return hr;
        }
    }
    impl->index = index + len;
    *count = len;
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_IInspectableVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<IInspectable*> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static struct map_view *impl_from_IMapView_HSTRING_IInspectable( IMapView_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct map_view, IMapView_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI map_view_QueryInterface( IMapView_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->map->iids.view ))
    {
        IInspectable_AddRef( (*out = &impl->IMapView_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->map->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI map_view_AddRef( IMapView_HSTRING_IInspectable *iface )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI map_view_Release( IMapView_HSTRING_IInspectable *iface )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        while (impl->size) map_entry_clear( impl->entries + --impl->size );
        IMap_HSTRING_IInspectable_Release( &impl->map->IMap_HSTRING_IInspectable_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI map_view_GetIids( IMapView_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_GetRuntimeClassName( IMapView_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_GetTrustLevel( IMapView_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_Lookup( IMapView_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    struct map_entry *entry;
    HRESULT hr;
    int order;

    TRACE( "iface %p, key %s, value %p\n", iface, debugstr_hstring( key ), value );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    if (!(entry = map_entries_lower_bound( impl->entries, impl->size, key, &order )) || order) return E_BOUNDS;
    IInspectable_AddRef( (*value = entry->value ));
    return S_OK;
}

static HRESULT WINAPI map_view_get_Size( IMapView_HSTRING_IInspectable *iface, UINT32 *value )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI map_view_HasKey( IMapView_HSTRING_IInspectable *iface, HSTRING key, boolean *found )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    HRESULT hr;
    int order;

    TRACE( "iface %p, key %s, found %p\n", iface, debugstr_hstring( key ), found );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    map_entries_lower_bound( impl->entries, impl->size, key, &order );
    *found = !order;
    return S_OK;
}

static HRESULT map_view_create( struct map *map, const struct map_entry *entries, UINT count, LONG64 serial,
                                IMapView_HSTRING_IInspectable **out );

static HRESULT WINAPI map_view_Split( IMapView_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **first,
                                      IMapView_HSTRING_IInspectable **second )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    IMapView_HSTRING_IInspectable *first_view, *second_view;
    UINT32 count = impl->size / 2;
    HRESULT hr;

    TRACE( "iface %p, first %p, second %p\n", iface, first, second );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    /* Wine does not split empty or singleton views. */
    if (impl->size < 2)
    {
        *first = *second = NULL;
        return S_OK;
    }
    if (FAILED(hr = map_view_create( impl->map, impl->entries, count, impl->serial, &first_view ))) return hr;
    if (FAILED(hr = map_view_create( impl->map, impl->entries + count, impl->size - count,
                                    impl->serial, &second_view )))
    {
        IMapView_HSTRING_IInspectable_Release( first_view );
        return hr;
    }

    *first = first_view;
    *second = second_view;
    return S_OK;
}

static const struct IMapView_HSTRING_IInspectableVtbl map_view_vtbl =
{
    map_view_QueryInterface,
    map_view_AddRef,
    map_view_Release,
    /* IInspectable methods */
    map_view_GetIids,
    map_view_GetRuntimeClassName,
    map_view_GetTrustLevel,
    /* IMapView_HSTRING<IInspectable*> methods */
    map_view_Lookup,
    map_view_get_Size,
    map_view_HasKey,
    map_view_Split,
};

DEFINE_IINSPECTABLE_( iterable_view, IIterable_IKeyValuePair_HSTRING_IInspectable, struct map_view, view_impl_from_IIterable_IKeyValuePair_HSTRING_IInspectable,
                      IIterable_IKeyValuePair_HSTRING_IInspectable_iface, &impl->IMapView_HSTRING_IInspectable_iface )

static HRESULT WINAPI iterable_view_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface, IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct map_view *impl = view_impl_from_IIterable_IKeyValuePair_HSTRING_IInspectable( iface );
    struct iterator *iter;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;

    if (!(iter = calloc( 1, sizeof(struct iterator) ))) return E_OUTOFMEMORY;
    iter->IIterator_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterator_vtbl;
    iter->ref = 1;

    IIterable_IKeyValuePair_HSTRING_IInspectable_AddRef( &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface );
    iter->view = impl;

    *value = &iter->IIterator_IKeyValuePair_HSTRING_IInspectable_iface;
    return S_OK;
}

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl iterable_view_vtbl =
{
    iterable_view_QueryInterface,
    iterable_view_AddRef,
    iterable_view_Release,
    /* IInspectable methods */
    iterable_view_GetIids,
    iterable_view_GetRuntimeClassName,
    iterable_view_GetTrustLevel,
    /* IIterable<T> methods */
    iterable_view_First,
};

static HRESULT map_view_create( struct map *map, const struct map_entry *entries, UINT count, LONG64 serial,
                                IMapView_HSTRING_IInspectable **out )
{
    struct map_view *view;
    SIZE_T size;

    if (!map_array_size( count, sizeof(*view->entries), offsetof( struct map_view, entries ), &size ))
        return E_OUTOFMEMORY;
    if (!(view = calloc( 1, size ))) return E_OUTOFMEMORY;
    view->IMapView_HSTRING_IInspectable_iface.lpVtbl = &map_view_vtbl;
    view->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterable_view_vtbl;
    view->ref = 1;

    IMap_HSTRING_IInspectable_AddRef( &map->IMap_HSTRING_IInspectable_iface );
    view->map = map;
    view->serial = serial;

    for (UINT32 i = 0; i < count; ++i) map_entry_copy( view->entries + view->size++, entries + i );

    *out = &view->IMapView_HSTRING_IInspectable_iface;
    return S_OK;
}

static struct map *impl_from_IInspectable( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct map, IInspectable_iface );
}

static HRESULT WINAPI map_inner_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct map *impl = impl_from_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ))
    {
        IInspectable_AddRef( (*out = &impl->IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.map ))
    {
        IInspectable_AddRef( (*out = &impl->IMap_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI map_inner_AddRef( IInspectable *iface )
{
    struct map *impl = impl_from_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static void map_clear_storage( struct map *impl )
{
    struct map_node **nodes;
    UINT32 size;

    AcquireSRWLockExclusive( &impl->lock );
    nodes = impl->nodes;
    size = impl->size;
    impl->nodes = NULL;
    impl->capacity = 0;
    impl->size = 0;
    InterlockedIncrement64( &impl->serial );
    ReleaseSRWLockExclusive( &impl->lock );

    while (size) map_node_release( nodes[--size] );
    free( nodes );
}

static ULONG WINAPI map_inner_Release( IInspectable *iface )
{
    struct map *impl = impl_from_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        /* No owner AddRef at final Release: resurrection is not supported. */
        map_clear_storage( impl );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI map_inner_GetIids( IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_inner_GetRuntimeClassName( IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_inner_GetTrustLevel( IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static const IInspectableVtbl map_inner_vtbl =
{
    /* IUnknown */
    map_inner_QueryInterface,
    map_inner_AddRef,
    map_inner_Release,
    /* IInspectable */
    map_inner_GetIids,
    map_inner_GetRuntimeClassName,
    map_inner_GetTrustLevel,
};

DEFINE_IINSPECTABLE_OUTER( map, IMap_HSTRING_IInspectable, struct map, IInspectable_outer )

static HRESULT WINAPI map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_node *node = NULL;
    boolean found;
    UINT32 index;

    TRACE( "iface %p, key %s, value %p\n", iface, debugstr_hstring( key ), value );

    IInspectable_AddRef( impl->IInspectable_outer );
    AcquireSRWLockShared( &impl->lock );
    index = map_nodes_lower_bound( impl->nodes, impl->size, key, &found );
    if (found) map_node_addref( (node = impl->nodes[index]) );
    ReleaseSRWLockShared( &impl->lock );

    if (node)
    {
        IInspectable_AddRef( (*value = node->entry.value) );
        map_node_release( node );
    }
    IInspectable_Release( impl->IInspectable_outer );
    return found ? S_OK : E_BOUNDS;
}

static HRESULT WINAPI map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    TRACE( "iface %p, size %p\n", iface, size );

    AcquireSRWLockShared( &impl->lock );
    *size = impl->size;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *exists )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );

    TRACE( "iface %p, key %s, exists %p\n", iface, debugstr_hstring( key ), exists );

    AcquireSRWLockShared( &impl->lock );
    map_nodes_lower_bound( impl->nodes, impl->size, key, exists );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI map_GetView( IMap_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **value )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_node **nodes = NULL;
    struct map_view *view;
    UINT32 count, i;
    SIZE_T nodes_size, view_size;
    LONG64 serial;
    HRESULT hr = E_OUTOFMEMORY;

    TRACE( "iface %p, value %p.\n", iface, value );

    IInspectable_AddRef( impl->IInspectable_outer );
    AcquireSRWLockShared( &impl->lock );
    count = impl->size;
    serial = impl->serial;
    if (!map_array_size( count, sizeof(*nodes), 0, &nodes_size ) ||
        !map_array_size( count, sizeof(*view->entries), offsetof( struct map_view, entries ), &view_size ))
        goto unlock;
    if (count && !(nodes = malloc( nodes_size ))) goto unlock;
    for (i = 0; i < count; ++i) map_node_addref( (nodes[i] = impl->nodes[i]) );
    hr = S_OK;
unlock:
    ReleaseSRWLockShared( &impl->lock );
    if (FAILED(hr)) goto done;

    if (!(view = calloc( 1, view_size ))) hr = E_OUTOFMEMORY;
    else
    {
        view->IMapView_HSTRING_IInspectable_iface.lpVtbl = &map_view_vtbl;
        view->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterable_view_vtbl;
        view->ref = 1;
        IMap_HSTRING_IInspectable_AddRef( &impl->IMap_HSTRING_IInspectable_iface );
        view->map = impl;
        /* Keep the captured serial even if AddRef reenters and mutates the map. */
        view->serial = serial;
        for (i = 0; i < count; ++i) map_entry_copy( view->entries + view->size++, &nodes[i]->entry );
        *value = &view->IMapView_HSTRING_IInspectable_iface;
    }
    for (i = 0; i < count; ++i) map_node_release( nodes[i] );
    free( nodes );
done:
    IInspectable_Release( impl->IInspectable_outer );
    return hr;
}

static HRESULT WINAPI map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value, boolean *replaced )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_node *node, *old = NULL, **tmp;
    UINT32 index, capacity;
    SIZE_T size;
    boolean found;
    HRESULT hr;

    TRACE( "iface %p, key %p, value %p, replaced %p\n", iface, key, value, replaced );

    IInspectable_AddRef( impl->IInspectable_outer );
    if (FAILED(hr = map_node_create( key, value, &node ))) goto done;

    AcquireSRWLockExclusive( &impl->lock );
    /* The node's value AddRef may have changed the map. Find the position now. */
    index = map_nodes_lower_bound( impl->nodes, impl->size, node->entry.key, &found );
    if (!found && impl->size == impl->capacity)
    {
        if (impl->capacity == ~(UINT32)0) goto oom;
        capacity = impl->capacity + max( 1, impl->capacity / 2 );
        if (capacity < impl->capacity) capacity = ~(UINT32)0;
        capacity = max( 32, capacity );
        if (!map_array_size( capacity, sizeof(*tmp), 0, &size ) || !(tmp = realloc( impl->nodes, size ))) goto oom;
        impl->nodes = tmp;
        impl->capacity = capacity;
    }
    if (found) old = impl->nodes[index];
    else
    {
        memmove( impl->nodes + index + 1, impl->nodes + index,
                 (SIZE_T)(impl->size - index) * sizeof(*impl->nodes) );
        ++impl->size;
    }
    impl->nodes[index] = node;
    *replaced = found;
    InterlockedIncrement64( &impl->serial );
    ReleaseSRWLockExclusive( &impl->lock );
    if (old) map_node_release( old );
    hr = S_OK;
    goto done;
oom:
    ReleaseSRWLockExclusive( &impl->lock );
    map_node_release( node );
    hr = E_OUTOFMEMORY;
done:
    IInspectable_Release( impl->IInspectable_outer );
    return hr;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_node *node = NULL;
    boolean found;
    UINT32 index;

    TRACE( "iface %p, key %s\n", iface, debugstr_hstring( key ) );

    IInspectable_AddRef( impl->IInspectable_outer );
    AcquireSRWLockExclusive( &impl->lock );
    index = map_nodes_lower_bound( impl->nodes, impl->size, key, &found );
    if (found)
    {
        node = impl->nodes[index];
        memmove( impl->nodes + index, impl->nodes + index + 1,
                 (SIZE_T)(--impl->size - index) * sizeof(*impl->nodes) );
        InterlockedIncrement64( &impl->serial );
    }
    ReleaseSRWLockExclusive( &impl->lock );
    if (node) map_node_release( node );
    IInspectable_Release( impl->IInspectable_outer );
    return found ? S_OK : E_BOUNDS;
}

static HRESULT WINAPI map_Clear( IMap_HSTRING_IInspectable *iface )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );

    TRACE( "iface %p\n", iface );

    IInspectable_AddRef( impl->IInspectable_outer );
    map_clear_storage( impl );
    IInspectable_Release( impl->IInspectable_outer );
    return S_OK;
}

static const IMap_HSTRING_IInspectableVtbl map_vtbl =
{
    /* IUnknown */
    map_QueryInterface,
    map_AddRef,
    map_Release,
    /* IInspectable */
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    /* IMap<HSTRING, IInspectable *> */
    map_Lookup,
    map_get_Size,
    map_HasKey,
    map_GetView,
    map_Insert,
    map_Remove,
    map_Clear,
};

DEFINE_IINSPECTABLE_OUTER( iterable, IIterable_IKeyValuePair_HSTRING_IInspectable, struct map, IInspectable_outer )

static HRESULT WINAPI iterable_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface, IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct map *impl = impl_from_IIterable_IKeyValuePair_HSTRING_IInspectable( iface );
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IMapView_HSTRING_IInspectable *view;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = IMap_HSTRING_IInspectable_GetView( &impl->IMap_HSTRING_IInspectable_iface, &view ))) return hr;

    hr = IMapView_HSTRING_IInspectable_QueryInterface( view, impl->iids.iterable, (void **)&iterable );
    IMapView_HSTRING_IInspectable_Release( view );
    if (FAILED(hr)) return hr;

    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, value );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    return hr;
}

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    /* IInspectable methods */
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    /* IIterable<T> methods */
    iterable_First,
};

HRESULT single_threaded_map_create( const struct map_iids *iids, IInspectable *outer, IInspectable **out )
{
    struct map *impl;

    TRACE( "iid %s, out %p.\n", debugstr_guid( iids->map ), out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInspectable_iface.lpVtbl = &map_inner_vtbl;
    impl->IMap_HSTRING_IInspectable_iface.lpVtbl = &map_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterable_vtbl;
    impl->IInspectable_outer = outer ? outer : (IInspectable *)&impl->IInspectable_iface;
    impl->iids = *iids;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );

    *out = &impl->IInspectable_iface;
    TRACE( "created %p\n", *out );
    return S_OK;
}

struct locked_map
{
    IInspectable IInspectable_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IInspectable *IInspectable_outer;
    struct map_iids iids;
    LONG ref;

    IInspectable *inner;
    IMap_HSTRING_IInspectable *inner_map;
};

static struct locked_map *locked_map_from_IInspectable( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct locked_map, IInspectable_iface );
}

static HRESULT WINAPI locked_map_inner_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct locked_map *impl = locked_map_from_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ))
    {
        IInspectable_AddRef( (*out = &impl->IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.map ))
    {
        IInspectable_AddRef( (*out = &impl->IMap_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    if (SUCCEEDED(IInspectable_QueryInterface( impl->inner, iid, out ))) return S_OK;

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI locked_map_inner_AddRef( IInspectable *iface )
{
    struct locked_map *impl = locked_map_from_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI locked_map_inner_Release( IInspectable *iface )
{
    struct locked_map *impl = locked_map_from_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IInspectable_Release( impl->inner );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI locked_map_inner_GetIids( IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI locked_map_inner_GetRuntimeClassName( IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI locked_map_inner_GetTrustLevel( IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static const IInspectableVtbl locked_map_inner_vtbl =
{
    /* IUnknown */
    locked_map_inner_QueryInterface,
    locked_map_inner_AddRef,
    locked_map_inner_Release,
    /* IInspectable */
    locked_map_inner_GetIids,
    locked_map_inner_GetRuntimeClassName,
    locked_map_inner_GetTrustLevel,
};

DEFINE_IINSPECTABLE_( locked_map, IMap_HSTRING_IInspectable, struct locked_map, locked_map_from_IMap_HSTRING_IInspectable,
                      IMap_HSTRING_IInspectable_iface, impl->IInspectable_outer );

/* The core owns synchronization, including accesses through its raw iterable.
 * Do not hold a wrapper lock across calls which can invoke a value callback. */
static HRESULT WINAPI locked_map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );

    return IMap_HSTRING_IInspectable_Lookup( impl->inner_map, key, value );
}

static HRESULT WINAPI locked_map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );

    return IMap_HSTRING_IInspectable_get_Size( impl->inner_map, size );
}

static HRESULT WINAPI locked_map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *exists )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );

    return IMap_HSTRING_IInspectable_HasKey( impl->inner_map, key, exists );
}

static HRESULT WINAPI locked_map_GetView( IMap_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **value )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );

    return IMap_HSTRING_IInspectable_GetView( impl->inner_map, value );
}

static HRESULT WINAPI locked_map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value, boolean *replaced )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );

    return IMap_HSTRING_IInspectable_Insert( impl->inner_map, key, value, replaced );
}

static HRESULT WINAPI locked_map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );

    return IMap_HSTRING_IInspectable_Remove( impl->inner_map, key );
}

static HRESULT WINAPI locked_map_Clear( IMap_HSTRING_IInspectable *iface )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );

    return IMap_HSTRING_IInspectable_Clear( impl->inner_map );
}

static const IMap_HSTRING_IInspectableVtbl locked_map_vtbl =
{
    /* IUnknown */
    locked_map_QueryInterface,
    locked_map_AddRef,
    locked_map_Release,
    /* IInspectable */
    locked_map_GetIids,
    locked_map_GetRuntimeClassName,
    locked_map_GetTrustLevel,
    /* IMap<HSTRING, IInspectable *> */
    locked_map_Lookup,
    locked_map_get_Size,
    locked_map_HasKey,
    locked_map_GetView,
    locked_map_Insert,
    locked_map_Remove,
    locked_map_Clear,
};

HRESULT multi_threaded_map_create( const struct map_iids *iids, IInspectable *outer, IInspectable **out )
{
    struct locked_map *impl;
    HRESULT hr;

    TRACE( "iid %s, out %p.\n", debugstr_guid( iids->map ), out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInspectable_iface.lpVtbl = &locked_map_inner_vtbl;
    impl->IMap_HSTRING_IInspectable_iface.lpVtbl = &locked_map_vtbl;
    impl->IInspectable_outer = outer ? outer : &impl->IInspectable_iface;
    impl->iids = *iids;
    impl->ref = 1;

    if (FAILED(hr = single_threaded_map_create( iids, impl->IInspectable_outer, &impl->inner )))
    {
        free( impl );
        return hr;
    }
    IInspectable_QueryInterface( impl->inner, iids->map, (void **)&impl->inner_map );
    IMap_HSTRING_IInspectable_Release( impl->inner_map ); /* release outer reference */

    *out = &impl->IInspectable_iface;
    TRACE( "created %p\n", *out );
    return S_OK;
}
