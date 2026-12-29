/* WinRT ApplicationDataContainer snapshot collections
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
#include "objbase.h"

typedef IMapView_HSTRING_ApplicationDataContainer container_view;
typedef IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer container_iterable;
typedef IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer container_iterator;
typedef IKeyValuePair_HSTRING_ApplicationDataContainer container_pair;

/* A snapshot owns its entries. Pairs and iterators retain the snapshot, never
 * the parent container or its lock. The child values themselves remain live. */
struct entry
{
    container_pair iface;
    struct snapshot *owner;
    HSTRING name;
    IApplicationDataContainer *child;
};

struct snapshot
{
    container_view iface;
    container_iterable iterable;
    LONG ref;
    UINT32 count;
    struct entry entries[];
};

struct iterator
{
    container_iterator iface;
    LONG ref;
    struct snapshot *view;
    SRWLOCK lock;
    UINT32 pos;
};

static inline struct snapshot *impl_from_view( container_view *iface )
{
    return CONTAINING_RECORD( iface, struct snapshot, iface );
}

static inline struct iterator *impl_from_iterator( container_iterator *iface )
{
    return CONTAINING_RECORD( iface, struct iterator, iface );
}

static inline struct entry *impl_from_pair( container_pair *iface )
{
    return CONTAINING_RECORD( iface, struct entry, iface );
}

static HRESULT WINAPI view_QueryInterface( container_view *iface, REFIID iid, void **out )
{
    struct snapshot *view = impl_from_view( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMapView_HSTRING_ApplicationDataContainer ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer ))
        *out = &view->iterable;
    else return E_NOINTERFACE;
    InterlockedIncrement( &view->ref );
    return S_OK;
}

static ULONG WINAPI view_AddRef( container_view *iface )
{
    struct snapshot *view = impl_from_view( iface );

    return InterlockedIncrement( &view->ref );
}

static ULONG WINAPI view_Release( container_view *iface )
{
    struct snapshot *view = impl_from_view( iface );
    ULONG ref = InterlockedDecrement( &view->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < view->count; ++i)
        {
            WindowsDeleteString( view->entries[i].name );
            IApplicationDataContainer_Release( view->entries[i].child );
        }
        free( view );
    }
    return ref;
}

static HRESULT WINAPI view_GetIids( container_view *iface, ULONG *count, IID **iids )
{
    static const IID *const supported[] =
    {
        &IID_IMapView_HSTRING_ApplicationDataContainer,
        &IID_IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer,
    };

    return settings_get_iids( count, iids, supported, ARRAY_SIZE(supported) );
}

static HRESULT WINAPI view_GetRuntimeClassName( container_view *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    *name = NULL;
    return S_OK;
}

static HRESULT WINAPI view_GetTrustLevel( container_view *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static struct entry *find_entry( struct snapshot *view, HSTRING key )
{
    UINT32 length, i;
    const WCHAR *text = WindowsGetStringRawBuffer( key, &length );

    for (i = 0; i < view->count; ++i)
    {
        HSTRING name = view->entries[i].name;

        if (length == WindowsGetStringLen( name ) &&
            CompareStringOrdinal( text, length, WindowsGetStringRawBuffer( name, NULL ), length, TRUE ) == CSTR_EQUAL)
            return &view->entries[i];
    }
    return NULL;
}

static HRESULT WINAPI view_Lookup( container_view *iface, HSTRING key, IApplicationDataContainer **value )
{
    struct entry *entry;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!(entry = find_entry( impl_from_view( iface ), key ))) return E_BOUNDS;
    *value = entry->child;
    IApplicationDataContainer_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI view_get_Size( container_view *iface, UINT32 *size )
{
    if (!size) return E_POINTER;
    *size = impl_from_view( iface )->count;
    return S_OK;
}

static HRESULT WINAPI view_HasKey( container_view *iface, HSTRING key, boolean *found )
{
    if (!found) return E_POINTER;
    *found = !!find_entry( impl_from_view( iface ), key );
    return S_OK;
}

static HRESULT WINAPI view_Split( container_view *iface, container_view **first, container_view **second )
{
    if (!first || !second) return E_POINTER;
    *first = *second = NULL;
    return S_OK;
}

static const IMapView_HSTRING_ApplicationDataContainerVtbl view_vtbl =
{
    view_QueryInterface, view_AddRef, view_Release,
    view_GetIids, view_GetRuntimeClassName, view_GetTrustLevel,
    view_Lookup, view_get_Size, view_HasKey, view_Split,
};

static ULONG WINAPI pair_AddRef( container_pair *iface )
{
    return view_AddRef( &impl_from_pair( iface )->owner->iface );
}

static ULONG WINAPI pair_Release( container_pair *iface )
{
    return view_Release( &impl_from_pair( iface )->owner->iface );
}

static ULONG WINAPI iterator_AddRef( container_iterator *iface )
{
    return InterlockedIncrement( &impl_from_iterator( iface )->ref );
}

static ULONG WINAPI iterator_Release( container_iterator *iface )
{
    struct iterator *iter = impl_from_iterator( iface );
    ULONG ref = InterlockedDecrement( &iter->ref );

    if (!ref)
    {
        view_Release( &iter->view->iface );
        free( iter );
    }
    return ref;
}

#define DEFINE_COLLECTION_ITEM(prefix, type, id)                                              \
    static HRESULT WINAPI prefix##_QueryInterface( type *iface, REFIID iid, void **out )       \
    {                                                                                         \
        if (!out) return E_POINTER;                                                           \
        *out = NULL;                                                                          \
        if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&   \
            !IsEqualGUID( iid, &IID_IAgileObject ) && !IsEqualGUID( iid, &id ))               \
            return E_NOINTERFACE;                                                             \
        prefix##_AddRef( iface );                                                             \
        *out = iface;                                                                         \
        return S_OK;                                                                          \
    }                                                                                         \
    static HRESULT WINAPI prefix##_GetIids( type *iface, ULONG *count, IID **iids )            \
    {                                                                                         \
        static const IID *const supported[] = {&id};                                          \
        return settings_get_iids( count, iids, supported, ARRAY_SIZE(supported) );             \
    }                                                                                         \
    static HRESULT WINAPI prefix##_GetRuntimeClassName( type *iface, HSTRING *name )           \
    {                                                                                         \
        if (!name) return E_POINTER;                                                          \
        *name = NULL;                                                                         \
        return S_OK;                                                                          \
    }                                                                                         \
    static HRESULT WINAPI prefix##_GetTrustLevel( type *iface, TrustLevel *level )             \
    {                                                                                         \
        if (!level) return E_POINTER;                                                         \
        *level = BaseTrust;                                                                   \
        return S_OK;                                                                          \
    }

DEFINE_COLLECTION_ITEM( pair, container_pair, IID_IKeyValuePair_HSTRING_ApplicationDataContainer )
DEFINE_COLLECTION_ITEM( iterator, container_iterator, IID_IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer )
#undef DEFINE_COLLECTION_ITEM

static HRESULT WINAPI pair_get_Key( container_pair *iface, HSTRING *key )
{
    if (!key) return E_POINTER;
    return WindowsDuplicateString( impl_from_pair( iface )->name, key );
}

static HRESULT WINAPI pair_get_Value( container_pair *iface, IApplicationDataContainer **value )
{
    if (!value) return E_POINTER;
    *value = impl_from_pair( iface )->child;
    IApplicationDataContainer_AddRef( *value );
    return S_OK;
}

static const IKeyValuePair_HSTRING_ApplicationDataContainerVtbl pair_vtbl =
{
    pair_QueryInterface, pair_AddRef, pair_Release,
    pair_GetIids, pair_GetRuntimeClassName, pair_GetTrustLevel,
    pair_get_Key, pair_get_Value,
};

static HRESULT WINAPI iterator_get_Current( container_iterator *iface, container_pair **value )
{
    struct iterator *iter = impl_from_iterator( iface );
    UINT32 pos;

    if (!value) return E_POINTER;
    *value = NULL;
    AcquireSRWLockShared( &iter->lock );
    pos = iter->pos;
    ReleaseSRWLockShared( &iter->lock );
    if (pos == iter->view->count) return E_BOUNDS;
    *value = &iter->view->entries[pos].iface;
    pair_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI iterator_get_HasCurrent( container_iterator *iface, boolean *value )
{
    struct iterator *iter = impl_from_iterator( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &iter->lock );
    *value = iter->pos < iter->view->count;
    ReleaseSRWLockShared( &iter->lock );
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( container_iterator *iface, boolean *value )
{
    struct iterator *iter = impl_from_iterator( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockExclusive( &iter->lock );
    if (iter->pos < iter->view->count) ++iter->pos;
    *value = iter->pos < iter->view->count;
    ReleaseSRWLockExclusive( &iter->lock );
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( container_iterator *iface, UINT32 capacity, container_pair **items,
                                        UINT32 *count )
{
    struct iterator *iter = impl_from_iterator( iface );
    UINT32 start, i;

    if (!count || (capacity && !items)) return E_POINTER;
    AcquireSRWLockExclusive( &iter->lock );
    start = iter->pos;
    *count = min( capacity, iter->view->count - start );
    iter->pos += *count;
    ReleaseSRWLockExclusive( &iter->lock );
    for (i = 0; i < *count; ++i)
    {
        items[i] = &iter->view->entries[start + i].iface;
        pair_AddRef( items[i] );
    }
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_ApplicationDataContainerVtbl iterator_vtbl =
{
    iterator_QueryInterface, iterator_AddRef, iterator_Release,
    iterator_GetIids, iterator_GetRuntimeClassName, iterator_GetTrustLevel,
    iterator_get_Current, iterator_get_HasCurrent, iterator_MoveNext, iterator_GetMany,
};

DEFINE_IINSPECTABLE_( iterable, container_iterable, struct snapshot, impl_from_iterable, iterable, &impl->iface )

static HRESULT WINAPI iterable_First( container_iterable *iface, container_iterator **value )
{
    struct iterator *iter;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->iface.lpVtbl = &iterator_vtbl;
    iter->ref = 1;
    iter->view = impl_from_iterable( iface );
    InitializeSRWLock( &iter->lock );
    view_AddRef( &iter->view->iface );
    *value = &iter->iface;
    return S_OK;
}

static const IIterable_IKeyValuePair_HSTRING_ApplicationDataContainerVtbl iterable_vtbl =
{
    iterable_QueryInterface, iterable_AddRef, iterable_Release,
    iterable_GetIids, iterable_GetRuntimeClassName, iterable_GetTrustLevel,
    iterable_First,
};

HRESULT settings_create_view( IApplicationDataContainer **children, UINT32 count, container_view **result )
{
    struct snapshot *view;
    UINT32 i;
    HRESULT hr;

    if (count && sizeof(struct entry) > (SIZE_MAX - sizeof(*view)) / count) return E_OUTOFMEMORY;
    if (!(view = malloc( sizeof(*view) + count * sizeof(struct entry) ))) return E_OUTOFMEMORY;
    view->iface.lpVtbl = &view_vtbl;
    view->iterable.lpVtbl = &iterable_vtbl;
    view->ref = 1;
    view->count = 0;
    for (i = 0; i < count; ++i)
    {
        struct entry *entry = &view->entries[i];

        if (FAILED(hr = IApplicationDataContainer_get_Name( children[i], &entry->name )))
        {
            view_Release( &view->iface );
            return hr;
        }
        entry->iface.lpVtbl = &pair_vtbl;
        entry->owner = view;
        entry->child = children[i];
        IApplicationDataContainer_AddRef( children[i] );
        ++view->count;
    }
    *result = &view->iface;
    return S_OK;
}
