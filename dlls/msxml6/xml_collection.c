/* WinRT XML node lists, named node maps and their collection views
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "xml_dom.h"

struct xml_collection
{
    IXmlNodeList IXmlNodeList_iface;
    IXmlNamedNodeMap IXmlNamedNodeMap_iface;
    IVectorView_IXmlNode IVectorView_IXmlNode_iface;
    IIterable_IXmlNode IIterable_IXmlNode_iface;
    LONG ref;
    struct xml_node *doc;
    IXMLDOMNodeList *list;
    IXMLDOMNamedNodeMap *map;
};

struct xml_iterator
{
    IIterator_IXmlNode IIterator_IXmlNode_iface;
    LONG ref;
    struct xml_collection *collection;
    UINT32 index;
};

static const IXmlNodeListVtbl node_list_vtbl;
static const IXmlNamedNodeMapVtbl node_map_vtbl;
static const IVectorView_IXmlNodeVtbl node_view_vtbl;
static const IIterable_IXmlNodeVtbl node_iterable_vtbl;
static const IIterator_IXmlNodeVtbl node_iterator_vtbl;

static HRESULT collection_qi( struct xml_collection *impl, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ))
        *out = impl->map ? (void *)&impl->IXmlNamedNodeMap_iface : &impl->IXmlNodeList_iface;
    else if (impl->list && IsEqualIID( iid, &IID_IXmlNodeList )) *out = &impl->IXmlNodeList_iface;
    else if (impl->map && IsEqualIID( iid, &IID_IXmlNamedNodeMap )) *out = &impl->IXmlNamedNodeMap_iface;
    else if (IsEqualIID( iid, &IID_IVectorView_IXmlNode )) *out = &impl->IVectorView_IXmlNode_iface;
    else if (IsEqualIID( iid, &IID_IIterable_IXmlNode )) *out = &impl->IIterable_IXmlNode_iface;
    else return E_NOINTERFACE;
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static ULONG collection_release( struct xml_collection *impl )
{
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        xml_lock( impl->doc );
        if (impl->map) IXMLDOMNamedNodeMap_Release( impl->map );
        if (impl->list) IXMLDOMNodeList_Release( impl->list );
        xml_unlock( impl->doc );
        IXmlNode_Release( &impl->doc->IXmlNode_iface );
        free( impl );
    }
    return ref;
}

static HRESULT collection_iids( struct xml_collection *impl, ULONG *count, IID **out )
{
    const IID *ids[] =
    {
        impl->map ? &IID_IXmlNamedNodeMap : &IID_IXmlNodeList,
        &IID_IVectorView_IXmlNode, &IID_IIterable_IXmlNode,
    };
    return xml_copy_iids( ids, ARRAY_SIZE(ids), count, out );
}

static HRESULT collection_class_name( struct xml_collection *impl, HSTRING *out )
{
    return xml_class_name( impl->map ? RuntimeClass_Windows_Data_Xml_Dom_XmlNamedNodeMap :
                                  RuntimeClass_Windows_Data_Xml_Dom_XmlNodeList, out );
}

#define DEFINE_COLLECTION_INSPECTABLE(pfx, type)                                        \
    static struct xml_collection *pfx##_impl( type *iface )                             \
    { return CONTAINING_RECORD( iface, struct xml_collection, type##_iface ); }         \
    static HRESULT WINAPI pfx##_QueryInterface( type *iface, REFIID iid, void **out )\
    { return collection_qi( pfx##_impl( iface ), iid, out ); }                          \
    static ULONG WINAPI pfx##_AddRef( type *iface )                                     \
    { return InterlockedIncrement( &pfx##_impl( iface )->ref ); }                       \
    static ULONG WINAPI pfx##_Release( type *iface )                                    \
    { return collection_release( pfx##_impl( iface ) ); }                               \
    static HRESULT WINAPI pfx##_GetIids( type *iface, ULONG *count, IID **out )         \
    { return collection_iids( pfx##_impl( iface ), count, out ); }                      \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( type *iface, HSTRING *out )        \
    { return collection_class_name( pfx##_impl( iface ), out ); }                       \
    static HRESULT WINAPI pfx##_GetTrustLevel( type *iface, TrustLevel *out )           \
    { return xml_trust_level( out ); }

DEFINE_COLLECTION_INSPECTABLE( node_list, IXmlNodeList )
DEFINE_COLLECTION_INSPECTABLE( node_map, IXmlNamedNodeMap )
DEFINE_COLLECTION_INSPECTABLE( node_view, IVectorView_IXmlNode )
DEFINE_COLLECTION_INSPECTABLE( node_iterable, IIterable_IXmlNode )

static struct xml_collection *collection_create( struct xml_node *doc )
{
    struct xml_collection *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IXmlNodeList_iface.lpVtbl = &node_list_vtbl;
    impl->IXmlNamedNodeMap_iface.lpVtbl = &node_map_vtbl;
    impl->IVectorView_IXmlNode_iface.lpVtbl = &node_view_vtbl;
    impl->IIterable_IXmlNode_iface.lpVtbl = &node_iterable_vtbl;
    impl->ref = 1;
    impl->doc = doc;
    IXmlNode_AddRef( &doc->IXmlNode_iface );
    return impl;
}

HRESULT xml_wrap_list( struct xml_node *doc, IXMLDOMNodeList *source, IXmlNodeList **out )
{
    struct xml_collection *impl;

    *out = NULL;
    if (!source) return S_OK;
    if (!(impl = collection_create( doc ))) return E_OUTOFMEMORY;
    impl->list = source;
    IXMLDOMNodeList_AddRef( source );
    *out = &impl->IXmlNodeList_iface;
    return S_OK;
}

HRESULT xml_wrap_map( struct xml_node *doc, IXMLDOMNamedNodeMap *source, IXmlNamedNodeMap **out )
{
    struct xml_collection *impl;

    *out = NULL;
    if (!source) return S_OK;
    if (!(impl = collection_create( doc ))) return E_OUTOFMEMORY;
    impl->map = source;
    IXMLDOMNamedNodeMap_AddRef( source );
    *out = &impl->IXmlNamedNodeMap_iface;
    return S_OK;
}

static HRESULT collection_size( struct xml_collection *impl, UINT32 *out )
{
    LONG length;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = 0;
    xml_lock( impl->doc );
    hr = impl->map ? IXMLDOMNamedNodeMap_get_length( impl->map, &length ) :
                     IXMLDOMNodeList_get_length( impl->list, &length );
    xml_unlock( impl->doc );
    if (SUCCEEDED(hr)) *out = length;
    return hr;
}

static HRESULT collection_item( struct xml_collection *impl, UINT32 index, BOOL bounds, IXmlNode **out )
{
    IXMLDOMNode *native = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (index > LONG_MAX) return bounds ? E_BOUNDS : S_OK;
    xml_lock( impl->doc );
    hr = impl->map ? IXMLDOMNamedNodeMap_get_item( impl->map, index, &native ) :
                     IXMLDOMNodeList_get_item( impl->list, index, &native );
    if (SUCCEEDED(hr) && SUCCEEDED(hr = xml_wrap_node( impl->doc, native, out )) && bounds && !*out)
        hr = E_BOUNDS;
    if (native) IXMLDOMNode_Release( native );
    xml_unlock( impl->doc );
    return hr;
}

static HRESULT collection_many( struct xml_collection *impl, UINT32 start, UINT32 capacity,
                                IXmlNode **out, UINT32 *actual )
{
    UINT32 size, i, count;
    HRESULT hr;

    if (!actual || (capacity && !out)) return E_POINTER;
    *actual = 0;
    xml_lock( impl->doc );
    if (FAILED(hr = collection_size( impl, &size ))) goto done;
    if (start > size)
    {
        hr = E_BOUNDS;
        goto done;
    }
    count = min( capacity, size - start );
    for (i = 0; i < count; ++i)
    {
        if (FAILED(hr = collection_item( impl, start + i, TRUE, &out[i] )))
        {
            while (i)
            {
                --i;
                IXmlNode_Release( out[i] );
                out[i] = NULL;
            }
            goto done;
        }
    }
    *actual = count;
done:
    xml_unlock( impl->doc );
    return hr;
}

static HRESULT WINAPI node_list_get_Length( IXmlNodeList *iface, UINT32 *out )
{
    return collection_size( node_list_impl( iface ), out );
}

static HRESULT WINAPI node_list_Item( IXmlNodeList *iface, UINT32 index, IXmlNode **out )
{
    return collection_item( node_list_impl( iface ), index, FALSE, out );
}

static HRESULT WINAPI node_map_get_Length( IXmlNamedNodeMap *iface, UINT32 *out )
{
    return collection_size( node_map_impl( iface ), out );
}

static HRESULT WINAPI node_map_Item( IXmlNamedNodeMap *iface, UINT32 index, IXmlNode **out )
{
    return collection_item( node_map_impl( iface ), index, FALSE, out );
}

static HRESULT WINAPI node_map_GetNamedItem( IXmlNamedNodeMap *iface, HSTRING name, IXmlNode **out )
{
    struct xml_collection *impl = node_map_impl( iface );
    IXMLDOMNode *native = NULL;
    HRESULT hr;
    BSTR id;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(id = bstr_from_hstring( name ))) return E_OUTOFMEMORY;
    xml_lock( impl->doc );
    hr = IXMLDOMNamedNodeMap_getNamedItem( impl->map, id, &native );
    if (SUCCEEDED(hr)) hr = xml_wrap_node( impl->doc, native, out );
    if (native) IXMLDOMNode_Release( native );
    xml_unlock( impl->doc );
    SysFreeString( id );
    return hr;
}

UNIMPLEMENTED_OUTPUT( node_map, SetNamedItem, IXmlNamedNodeMap *iface, IXmlNode *node, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node_map, RemoveNamedItem, IXmlNamedNodeMap *iface, HSTRING name, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node_map, GetNamedItemNS, IXmlNamedNodeMap *iface, IInspectable *ns, HSTRING name, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node_map, RemoveNamedItemNS, IXmlNamedNodeMap *iface, IInspectable *ns, HSTRING name, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node_map, SetNamedItemNS, IXmlNamedNodeMap *iface, IXmlNode *node, IXmlNode **out )

static HRESULT WINAPI node_view_GetAt( IVectorView_IXmlNode *iface, UINT32 index, IXmlNode **out )
{
    return collection_item( node_view_impl( iface ), index, TRUE, out );
}

static HRESULT WINAPI node_view_get_Size( IVectorView_IXmlNode *iface, UINT32 *out )
{
    return collection_size( node_view_impl( iface ), out );
}

static HRESULT WINAPI node_view_IndexOf( IVectorView_IXmlNode *iface, IXmlNode *value, UINT32 *index, boolean *found )
{
    struct xml_collection *impl = node_view_impl( iface );
    UINT32 i, size;
    IXmlNode *item;
    HRESULT hr;

    if (!index || !found) return E_POINTER;
    *index = 0;
    *found = FALSE;
    xml_lock( impl->doc );
    if (SUCCEEDED(hr = collection_size( impl, &size )))
    {
        for (i = 0; i < size; ++i)
        {
            if (FAILED(hr = collection_item( impl, i, TRUE, &item ))) break;
            *found = item == value;
            IXmlNode_Release( item );
            if (*found)
            {
                *index = i;
                break;
            }
        }
    }
    xml_unlock( impl->doc );
    return hr;
}

static HRESULT WINAPI node_view_GetMany( IVectorView_IXmlNode *iface, UINT32 start, UINT32 capacity,
                                         IXmlNode **out, UINT32 *actual )
{
    return collection_many( node_view_impl( iface ), start, capacity, out, actual );
}

static struct xml_iterator *iterator_from_iface( IIterator_IXmlNode *iface )
{
    return CONTAINING_RECORD( iface, struct xml_iterator, IIterator_IXmlNode_iface );
}

static HRESULT WINAPI node_iterator_QueryInterface( IIterator_IXmlNode *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IInspectable ) &&
        !IsEqualIID( iid, &IID_IAgileObject ) && !IsEqualIID( iid, &IID_IIterator_IXmlNode ))
        return E_NOINTERFACE;
    *out = iface;
    IIterator_IXmlNode_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI node_iterator_AddRef( IIterator_IXmlNode *iface )
{
    return InterlockedIncrement( &iterator_from_iface( iface )->ref );
}

static ULONG WINAPI node_iterator_Release( IIterator_IXmlNode *iface )
{
    struct xml_iterator *impl = iterator_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        collection_release( impl->collection );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI node_iterator_GetIids( IIterator_IXmlNode *iface, ULONG *count, IID **out )
{
    const IID *ids[] = {&IID_IIterator_IXmlNode};
    return xml_copy_iids( ids, ARRAY_SIZE(ids), count, out );
}

static HRESULT WINAPI node_iterator_GetRuntimeClassName( IIterator_IXmlNode *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return S_OK;
}

static HRESULT WINAPI node_iterator_GetTrustLevel( IIterator_IXmlNode *iface, TrustLevel *out )
{
    return xml_trust_level( out );
}

static HRESULT WINAPI node_iterator_get_Current( IIterator_IXmlNode *iface, IXmlNode **out )
{
    struct xml_iterator *impl = iterator_from_iface( iface );
    HRESULT hr;

    xml_lock( impl->collection->doc );
    hr = collection_item( impl->collection, impl->index, TRUE, out );
    xml_unlock( impl->collection->doc );
    return hr;
}

static HRESULT iterator_advance( struct xml_iterator *impl, BOOL move, boolean *out )
{
    UINT32 size;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = FALSE;
    xml_lock( impl->collection->doc );
    if (SUCCEEDED(hr = collection_size( impl->collection, &size )))
    {
        if (move && impl->index < size) ++impl->index;
        *out = impl->index < size;
    }
    xml_unlock( impl->collection->doc );
    return hr;
}

static HRESULT WINAPI node_iterator_get_HasCurrent( IIterator_IXmlNode *iface, boolean *out )
{
    return iterator_advance( iterator_from_iface( iface ), FALSE, out );
}

static HRESULT WINAPI node_iterator_MoveNext( IIterator_IXmlNode *iface, boolean *out )
{
    return iterator_advance( iterator_from_iface( iface ), TRUE, out );
}

static HRESULT WINAPI node_iterator_GetMany( IIterator_IXmlNode *iface, UINT32 capacity,
                                            IXmlNode **out, UINT32 *actual )
{
    struct xml_iterator *impl = iterator_from_iface( iface );
    HRESULT hr;

    xml_lock( impl->collection->doc );
    if (SUCCEEDED(hr = collection_many( impl->collection, impl->index, capacity, out, actual )))
        impl->index += *actual;
    xml_unlock( impl->collection->doc );
    return hr;
}

static HRESULT WINAPI node_iterable_First( IIterable_IXmlNode *iface, IIterator_IXmlNode **out )
{
    struct xml_iterator *iterator;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_IXmlNode_iface.lpVtbl = &node_iterator_vtbl;
    iterator->ref = 1;
    iterator->collection = node_iterable_impl( iface );
    IIterable_IXmlNode_AddRef( iface );
    *out = &iterator->IIterator_IXmlNode_iface;
    return S_OK;
}

static const IXmlNodeListVtbl node_list_vtbl =
{
    INSPECTABLE_METHODS( node_list ),
    node_list_get_Length, node_list_Item,
};

static const IXmlNamedNodeMapVtbl node_map_vtbl =
{
    INSPECTABLE_METHODS( node_map ),
    node_map_get_Length, node_map_Item, node_map_GetNamedItem, node_map_SetNamedItem,
    node_map_RemoveNamedItem, node_map_GetNamedItemNS, node_map_RemoveNamedItemNS, node_map_SetNamedItemNS,
};

static const IVectorView_IXmlNodeVtbl node_view_vtbl =
{
    INSPECTABLE_METHODS( node_view ),
    node_view_GetAt, node_view_get_Size, node_view_IndexOf, node_view_GetMany,
};

static const IIterable_IXmlNodeVtbl node_iterable_vtbl =
{
    INSPECTABLE_METHODS( node_iterable ),
    node_iterable_First,
};

static const IIterator_IXmlNodeVtbl node_iterator_vtbl =
{
    INSPECTABLE_METHODS( node_iterator ),
    node_iterator_get_Current, node_iterator_get_HasCurrent, node_iterator_MoveNext, node_iterator_GetMany,
};
