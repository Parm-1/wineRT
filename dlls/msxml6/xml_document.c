/* WinRT XML documents and node wrappers
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "xml_dom.h"
#include "roapi.h"
#include "shlwapi.h"
#include "initguid.h"
#include "robuffer.h"
#include "../msxml3/domnode_identity.h"

static const IXmlNodeVtbl node_vtbl;
static const IXmlNodeSerializerVtbl serializer_vtbl;
static const IXmlNodeSelectorVtbl selector_vtbl;
static const IXmlElementVtbl element_vtbl;
static const IXmlAttributeVtbl attr_vtbl;
static const IXmlDocumentVtbl document_vtbl;
static const IXmlDocumentIOVtbl document_io_vtbl;
static const IXmlDocumentIO2Vtbl document_io2_vtbl;

static inline struct xml_node *node_from_iface( IXmlNode *iface )
{
    return CONTAINING_RECORD( iface, struct xml_node, IXmlNode_iface );
}

static IInspectable *node_identity( struct xml_node *node )
{
    switch (node->type)
    {
    case NODE_DOCUMENT: return (IInspectable *)&node->IXmlDocument_iface;
    case NODE_ELEMENT: return (IInspectable *)&node->IXmlElement_iface;
    case NODE_ATTRIBUTE: return (IInspectable *)&node->IXmlAttribute_iface;
    default: return (IInspectable *)&node->IXmlNode_iface;
    }
}

static HRESULT WINAPI node_QueryInterface( IXmlNode *iface, REFIID iid, void **out )
{
    struct xml_node *node = node_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ))
        *out = node_identity( node );
    else if (IsEqualIID( iid, &IID_IXmlNode ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IXmlNodeSerializer ))
        *out = &node->IXmlNodeSerializer_iface;
    else if (IsEqualIID( iid, &IID_IXmlNodeSelector ))
        *out = &node->IXmlNodeSelector_iface;
    else if (node->type == NODE_ELEMENT && IsEqualIID( iid, &IID_IXmlElement ))
        *out = &node->IXmlElement_iface;
    else if (node->type == NODE_ATTRIBUTE && IsEqualIID( iid, &IID_IXmlAttribute ))
        *out = &node->IXmlAttribute_iface;
    else if (node->type == NODE_DOCUMENT && IsEqualIID( iid, &IID_IXmlDocument ))
        *out = &node->IXmlDocument_iface;
    else if (node->type == NODE_DOCUMENT && IsEqualIID( iid, &IID_IXmlDocumentIO ))
        *out = &node->IXmlDocumentIO_iface;
    else if (node->type == NODE_DOCUMENT && IsEqualIID( iid, &IID_IXmlDocumentIO2 ))
        *out = &node->IXmlDocumentIO2_iface;
    else return E_NOINTERFACE;
    IXmlNode_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI node_AddRef( IXmlNode *iface )
{
    return InterlockedIncrement( &node_from_iface( iface )->ref );
}

static ULONG WINAPI node_Release( IXmlNode *iface )
{
    struct xml_node *node = node_from_iface( iface ), *doc = node->document;
    ULONG ref;

    if (node == doc)
    {
        if (!(ref = InterlockedDecrement( &doc->ref )))
        {
            IXMLDOMNode_Release( doc->native );
            DeleteCriticalSection( &doc->lock );
            free( doc );
        }
        return ref;
    }

    /* Serialize removal with identity lookup, which may acquire a reference. */
    xml_lock( node );
    if (!(ref = InterlockedDecrement( &node->ref )))
    {
        rb_remove( &doc->cache, &node->entry );
        IXMLDOMNode_Release( node->native );
    }
    xml_unlock( node );
    if (!ref)
    {
        free( node );
        IXmlNode_Release( &doc->IXmlNode_iface );
    }
    return ref;
}

static HRESULT WINAPI node_GetIids( IXmlNode *iface, ULONG *count, IID **out )
{
    const IID *ids[] = {&IID_IXmlNode, &IID_IXmlNodeSelector, &IID_IXmlNodeSerializer, NULL, NULL, NULL};
    ULONG size = 3;

    switch (node_from_iface( iface )->type)
    {
    case NODE_DOCUMENT:
        ids[size++] = &IID_IXmlDocument;
        ids[size++] = &IID_IXmlDocumentIO;
        ids[size++] = &IID_IXmlDocumentIO2;
        break;
    case NODE_ELEMENT: ids[size++] = &IID_IXmlElement; break;
    case NODE_ATTRIBUTE: ids[size++] = &IID_IXmlAttribute; break;
    default: break;
    }
    return xml_copy_iids( ids, size, count, out );
}

static HRESULT WINAPI node_GetRuntimeClassName( IXmlNode *iface, HSTRING *out )
{
    const WCHAR *name;

    switch (node_from_iface( iface )->type)
    {
    case NODE_DOCUMENT: name = RuntimeClass_Windows_Data_Xml_Dom_XmlDocument; break;
    case NODE_ELEMENT: name = RuntimeClass_Windows_Data_Xml_Dom_XmlElement; break;
    case NODE_ATTRIBUTE: name = RuntimeClass_Windows_Data_Xml_Dom_XmlAttribute; break;
    case NODE_TEXT: name = RuntimeClass_Windows_Data_Xml_Dom_XmlText; break;
    case NODE_COMMENT: name = RuntimeClass_Windows_Data_Xml_Dom_XmlComment; break;
    case NODE_CDATA_SECTION: name = RuntimeClass_Windows_Data_Xml_Dom_XmlCDataSection; break;
    case NODE_PROCESSING_INSTRUCTION: name = RuntimeClass_Windows_Data_Xml_Dom_XmlProcessingInstruction; break;
    case NODE_DOCUMENT_TYPE: name = RuntimeClass_Windows_Data_Xml_Dom_XmlDocumentType; break;
    case NODE_DOCUMENT_FRAGMENT: name = RuntimeClass_Windows_Data_Xml_Dom_XmlDocumentFragment; break;
    case NODE_ENTITY_REFERENCE: name = RuntimeClass_Windows_Data_Xml_Dom_XmlEntityReference; break;
    default: return E_NOTIMPL;
    }
    return xml_class_name( name, out );
}

static HRESULT WINAPI node_GetTrustLevel( IXmlNode *iface, TrustLevel *out )
{
    return xml_trust_level( out );
}

#define DEFINE_NODE_INSPECTABLE(pfx, type)                                              \
    static struct xml_node *pfx##_node( type *iface )                                   \
    { return CONTAINING_RECORD( iface, struct xml_node, type##_iface ); }               \
    static HRESULT WINAPI pfx##_QueryInterface( type *iface, REFIID iid, void **out )   \
    { return node_QueryInterface( &pfx##_node( iface )->IXmlNode_iface, iid, out ); }   \
    static ULONG WINAPI pfx##_AddRef( type *iface )                                     \
    { return node_AddRef( &pfx##_node( iface )->IXmlNode_iface ); }                     \
    static ULONG WINAPI pfx##_Release( type *iface )                                    \
    { return node_Release( &pfx##_node( iface )->IXmlNode_iface ); }                    \
    static HRESULT WINAPI pfx##_GetIids( type *iface, ULONG *count, IID **out )         \
    { return node_GetIids( &pfx##_node( iface )->IXmlNode_iface, count, out ); }        \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( type *iface, HSTRING *out )        \
    { return node_GetRuntimeClassName( &pfx##_node( iface )->IXmlNode_iface, out ); }   \
    static HRESULT WINAPI pfx##_GetTrustLevel( type *iface, TrustLevel *out )           \
    { return xml_trust_level( out ); }

DEFINE_NODE_INSPECTABLE( document, IXmlDocument )
DEFINE_NODE_INSPECTABLE( document_io, IXmlDocumentIO )
DEFINE_NODE_INSPECTABLE( document_io2, IXmlDocumentIO2 )
DEFINE_NODE_INSPECTABLE( element, IXmlElement )
DEFINE_NODE_INSPECTABLE( attr, IXmlAttribute )
DEFINE_NODE_INSPECTABLE( serializer, IXmlNodeSerializer )
DEFINE_NODE_INSPECTABLE( selector, IXmlNodeSelector )

static void init_node( struct xml_node *node, struct xml_node *document, DOMNodeType type )
{
    node->IXmlNode_iface.lpVtbl = &node_vtbl;
    node->IXmlNodeSerializer_iface.lpVtbl = &serializer_vtbl;
    node->IXmlNodeSelector_iface.lpVtbl = &selector_vtbl;
    node->IXmlElement_iface.lpVtbl = &element_vtbl;
    node->IXmlAttribute_iface.lpVtbl = &attr_vtbl;
    node->IXmlDocument_iface.lpVtbl = &document_vtbl;
    node->IXmlDocumentIO_iface.lpVtbl = &document_io_vtbl;
    node->IXmlDocumentIO2_iface.lpVtbl = &document_io2_vtbl;
    node->ref = 1;
    node->type = type;
    node->document = document;
}

static int compare_node( const void *key, const struct rb_entry *entry )
{
    const struct xml_node *node = RB_ENTRY_VALUE( entry, const struct xml_node, entry );
    ULONG_PTR a = (ULONG_PTR)key, b = (ULONG_PTR)node->identity;

    return (a > b) - (a < b);
}

HRESULT xml_wrap_node( struct xml_node *doc, IXMLDOMNode *native, IXmlNode **out )
{
    struct xml_node *node;
    DOMNodeType type;
    struct rb_entry *entry;
    void *identity;
    HRESULT hr;

    *out = NULL;
    if (!native) return S_OK;
    if (FAILED(hr = IXMLDOMNode_get_nodeType( native, &type ))) return hr;
    if (FAILED(hr = IXMLDOMNode_QueryInterface( native, &IID_domnode, &identity ))) return hr;
    if (type == NODE_DOCUMENT)
    {
        /* A retained child may still refer to a replaced backend document. */
        if (doc->identity != identity) return S_OK;
        *out = &doc->IXmlNode_iface;
        IXmlNode_AddRef( *out );
        return S_OK;
    }
    if ((entry = rb_get( &doc->cache, identity )))
    {
        node = RB_ENTRY_VALUE( entry, struct xml_node, entry );
        *out = &node->IXmlNode_iface;
        IXmlNode_AddRef( *out );
        return S_OK;
    }
    if (!(node = calloc( 1, sizeof(*node) ))) return E_OUTOFMEMORY;

    init_node( node, doc, type );
    node->identity = identity;
    node->native = native;
    IXMLDOMNode_AddRef( native );
    IXmlNode_AddRef( &doc->IXmlNode_iface );
    rb_put( &doc->cache, identity, &node->entry );
    *out = &node->IXmlNode_iface;
    return S_OK;
}

static HRESULT WINAPI document_io_LoadXmlWithSettings( IXmlDocumentIO *iface, HSTRING text,
                                                       IXmlLoadSettings *settings )
{
    BOOL embedded;
    BSTR str;
    HRESULT hr;

    if (FAILED(hr = WindowsStringHasEmbeddedNull( text, &embedded ))) return hr;
    if (embedded) return E_INVALIDARG;
    if (!(str = bstr_from_hstring( text ))) return E_OUTOFMEMORY;
    hr = xml_document_load( document_io_node( iface ), settings, NULL, str );
    SysFreeString( str );
    return hr;
}

static HRESULT WINAPI document_io_LoadXml( IXmlDocumentIO *iface, HSTRING text )
{
    return document_io_LoadXmlWithSettings( iface, text, NULL );
}

static HRESULT WINAPI document_io_SaveToFileAsync( IXmlDocumentIO *iface, IStorageFile *file, IAsyncAction **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI document_io2_LoadXmlFromBufferWithSettings( IXmlDocumentIO2 *iface, IBuffer *buffer,
                                                                 IXmlLoadSettings *settings )
{
    IBufferByteAccess *access;
    UINT32 len, capacity;
    BYTE *data;
    IStream *stream = NULL;
    HRESULT hr;

    if (!buffer) return E_POINTER;
    if (FAILED(hr = IBuffer_get_Length( buffer, &len )) || FAILED(hr = IBuffer_get_Capacity( buffer, &capacity )))
        return hr;
    if (len > capacity) return E_INVALIDARG;
    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return hr;
    if (SUCCEEDED(hr = IBufferByteAccess_Buffer( access, &data )))
    {
        if (!data && len) hr = E_INVALIDARG;
        else if (!(stream = SHCreateMemStream( data, len ))) hr = E_OUTOFMEMORY;
    }
    IBufferByteAccess_Release( access );
    if (FAILED(hr)) return hr;
    hr = xml_document_load( document_io2_node( iface ), settings, stream, NULL );
    IStream_Release( stream );
    return hr;
}

static HRESULT WINAPI document_io2_LoadXmlFromBuffer( IXmlDocumentIO2 *iface, IBuffer *buffer )
{
    return document_io2_LoadXmlFromBufferWithSettings( iface, buffer, NULL );
}

static const IXmlDocumentIOVtbl document_io_vtbl =
{
    INSPECTABLE_METHODS( document_io ),
    document_io_LoadXml,
    document_io_LoadXmlWithSettings,
    document_io_SaveToFileAsync,
};

static const IXmlDocumentIO2Vtbl document_io2_vtbl =
{
    INSPECTABLE_METHODS( document_io2 ),
    document_io2_LoadXmlFromBuffer,
    document_io2_LoadXmlFromBufferWithSettings,
};

static HRESULT hstring_from_bstr( BSTR string, HSTRING *out )
{
    return WindowsCreateString( string, SysStringLen( string ), out );
}

static HRESULT box_string( BSTR value, IInspectable **out )
{
    static const WCHAR name[] = L"Windows.Foundation.PropertyValue";
    IPropertyValueStatics *statics;
    HSTRING_HEADER header;
    HSTRING classid, str;
    HRESULT hr;

    *out = NULL;
    if (!value) return S_OK;
    if (FAILED(hr = WindowsCreateStringReference( name, ARRAY_SIZE(name) - 1, &header, &classid ))) return hr;
    if (FAILED(hr = RoGetActivationFactory( classid, &IID_IPropertyValueStatics, (void **)&statics ))) return hr;
    if (SUCCEEDED(hr = hstring_from_bstr( value, &str )))
    {
        hr = IPropertyValueStatics_CreateString( statics, str, out );
        WindowsDeleteString( str );
    }
    IPropertyValueStatics_Release( statics );
    return hr;
}

static HRESULT WINAPI node_get_NodeValue( IXmlNode *iface, IInspectable **out )
{
    struct xml_node *node = node_from_iface( iface );
    VARIANT value;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    VariantInit( &value );
    xml_lock( node );
    hr = IXMLDOMNode_get_nodeValue( node->native, &value );
    xml_unlock( node );
    if (SUCCEEDED(hr))
        hr = V_VT(&value) == VT_BSTR ? box_string( V_BSTR(&value), out ) : S_OK;
    VariantClear( &value );
    return hr;
}

static HRESULT WINAPI node_put_NodeValue( IXmlNode *iface, IInspectable *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI node_get_NodeType( IXmlNode *iface, NodeType *out )
{
    if (!out) return E_POINTER;
    *out = (NodeType)node_from_iface( iface )->type;
    return S_OK;
}

#define DEFINE_NODE_STRING(pfx, name, type, call)                                       \
    static HRESULT WINAPI pfx##_##name( type *iface, HSTRING *out )                     \
    {                                                                                   \
        struct xml_node *node = pfx##_node( iface );                                    \
        BSTR str = NULL;                                                                \
        HRESULT hr;                                                                     \
                                                                \
        if (!out) return E_POINTER;                                                     \
        *out = NULL;                                                                    \
        xml_lock( node );                                                               \
        hr = call;                                                                      \
        xml_unlock( node );                                                             \
        if (SUCCEEDED(hr)) hr = hstring_from_bstr( str, out );                          \
        SysFreeString( str );                                                           \
        return hr;                                                                      \
    }

static struct xml_node *node_node( IXmlNode *iface )
{
    return node_from_iface( iface );
}

DEFINE_NODE_STRING( node, get_NodeName, IXmlNode, IXMLDOMNode_get_nodeName( node->native, &str ) )
DEFINE_NODE_STRING( element, get_TagName, IXmlElement, IXMLDOMElement_get_tagName( (IXMLDOMElement *)node->native, &str ) )
DEFINE_NODE_STRING( attr, get_Name, IXmlAttribute, IXMLDOMAttribute_get_name( (IXMLDOMAttribute *)node->native, &str ) )
DEFINE_NODE_STRING( document, get_DocumentUri, IXmlDocument, IXMLDOMDocument3_get_url( (IXMLDOMDocument3 *)node->native, &str ) )
DEFINE_NODE_STRING( serializer, get_InnerText, IXmlNodeSerializer, IXMLDOMNode_get_text( node->native, &str ) )

#define DEFINE_NODE_RELATION(name, method)                                              \
    static HRESULT WINAPI node_get_##name( IXmlNode *iface, IXmlNode **out )            \
    {                                                                                   \
        struct xml_node *node = node_from_iface( iface );                               \
        IXMLDOMNode *native = NULL;                                                     \
        HRESULT hr;                                                                     \
                                                                    \
        if (!out) return E_POINTER;                                                     \
        *out = NULL;                                                                    \
        xml_lock( node );                                                               \
        hr = IXMLDOMNode_get_##method( node->native, &native );                         \
        if (SUCCEEDED(hr)) hr = xml_wrap_node( node->document, native, out );           \
        if (native) IXMLDOMNode_Release( native );                                      \
        xml_unlock( node );                                                             \
        return hr;                                                                      \
    }

DEFINE_NODE_RELATION( ParentNode, parentNode )
DEFINE_NODE_RELATION( FirstChild, firstChild )
DEFINE_NODE_RELATION( LastChild, lastChild )
DEFINE_NODE_RELATION( PreviousSibling, previousSibling )
DEFINE_NODE_RELATION( NextSibling, nextSibling )

static HRESULT WINAPI node_get_ChildNodes( IXmlNode *iface, IXmlNodeList **out )
{
    struct xml_node *node = node_from_iface( iface );
    IXMLDOMNodeList *native = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    xml_lock( node );
    hr = IXMLDOMNode_get_childNodes( node->native, &native );
    if (SUCCEEDED(hr)) hr = xml_wrap_list( node->document, native, out );
    if (native) IXMLDOMNodeList_Release( native );
    xml_unlock( node );
    return hr;
}

static HRESULT WINAPI node_get_Attributes( IXmlNode *iface, IXmlNamedNodeMap **out )
{
    struct xml_node *node = node_from_iface( iface );
    IXMLDOMNamedNodeMap *native = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    xml_lock( node );
    hr = IXMLDOMNode_get_attributes( node->native, &native );
    if (SUCCEEDED(hr)) hr = xml_wrap_map( node->document, native, out );
    if (native) IXMLDOMNamedNodeMap_Release( native );
    xml_unlock( node );
    return hr;
}

static HRESULT WINAPI node_HasChildNodes( IXmlNode *iface, boolean *out )
{
    struct xml_node *node = node_from_iface( iface );
    VARIANT_BOOL value;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = FALSE;
    xml_lock( node );
    hr = IXMLDOMNode_hasChildNodes( node->native, &value );
    xml_unlock( node );
    if (SUCCEEDED(hr)) *out = value != VARIANT_FALSE;
    return SUCCEEDED(hr) ? S_OK : hr;
}

static HRESULT WINAPI node_get_OwnerDocument( IXmlNode *iface, IXmlDocument **out )
{
    struct xml_node *node = node_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (node != node->document)
    {
        *out = &node->document->IXmlDocument_iface;
        IXmlDocument_AddRef( *out );
    }
    return S_OK;
}

UNIMPLEMENTED_OUTPUT( node, InsertBefore, IXmlNode *iface, IXmlNode *child, IXmlNode *reference, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node, ReplaceChild, IXmlNode *iface, IXmlNode *child, IXmlNode *reference, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node, RemoveChild, IXmlNode *iface, IXmlNode *child, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node, AppendChild, IXmlNode *iface, IXmlNode *child, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( node, CloneNode, IXmlNode *iface, boolean deep, IXmlNode **out )

#define DEFINE_NODE_BOX(name, method)                                                   \
    static HRESULT WINAPI node_get_##name( IXmlNode *iface, IInspectable **out )        \
    {                                                                                   \
        struct xml_node *node = node_from_iface( iface );                               \
        BSTR value = NULL;                                                              \
        HRESULT hr;                                                                     \
                                                                    \
        if (!out) return E_POINTER;                                                     \
        *out = NULL;                                                                    \
        xml_lock( node );                                                               \
        hr = IXMLDOMNode_get_##method( node->native, &value );                          \
        xml_unlock( node );                                                             \
        if (SUCCEEDED(hr)) hr = box_string( value, out );                               \
        SysFreeString( value );                                                         \
        return hr;                                                                      \
    }

DEFINE_NODE_BOX( NamespaceUri, namespaceURI )
DEFINE_NODE_BOX( LocalName, baseName )
DEFINE_NODE_BOX( Prefix, prefix )

static HRESULT WINAPI node_Normalize( IXmlNode *iface )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI node_put_Prefix( IXmlNode *iface, IInspectable *prefix )
{
    return E_NOTIMPL;
}

static const IXmlNodeVtbl node_vtbl =
{
    INSPECTABLE_METHODS( node ),
    node_get_NodeValue, node_put_NodeValue, node_get_NodeType, node_get_NodeName, node_get_ParentNode,
    node_get_ChildNodes, node_get_FirstChild, node_get_LastChild, node_get_PreviousSibling,
    node_get_NextSibling, node_get_Attributes, node_HasChildNodes, node_get_OwnerDocument,
    node_InsertBefore, node_ReplaceChild, node_RemoveChild, node_AppendChild, node_CloneNode,
    node_get_NamespaceUri, node_get_LocalName, node_get_Prefix, node_Normalize, node_put_Prefix,
};

static HRESULT WINAPI serializer_GetXml( IXmlNodeSerializer *iface, HSTRING *out )
{
    struct xml_node *node = serializer_node( iface );
    BSTR value = NULL;
    UINT length;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    xml_lock( node );
    hr = IXMLDOMNode_get_xml( node->native, &value );
    xml_unlock( node );
    if (SUCCEEDED(hr))
    {
        length = SysStringLen( value );
        if (node->type == NODE_DOCUMENT && length >= 2 && value[length - 2] == '\r' && value[length - 1] == '\n')
            length -= 2;
        hr = WindowsCreateString( value, length, out );
    }
    SysFreeString( value );
    return hr;
}

static HRESULT WINAPI serializer_put_InnerText( IXmlNodeSerializer *iface, HSTRING value )
{
    struct xml_node *node = serializer_node( iface );
    BSTR str;
    HRESULT hr;

    if (!(str = bstr_from_hstring( value ))) return E_OUTOFMEMORY;
    xml_lock( node );
    hr = IXMLDOMNode_put_text( node->native, str );
    xml_unlock( node );
    SysFreeString( str );
    return hr;
}

static const IXmlNodeSerializerVtbl serializer_vtbl =
{
    INSPECTABLE_METHODS( serializer ),
    serializer_GetXml, serializer_get_InnerText, serializer_put_InnerText,
};

static HRESULT WINAPI selector_SelectSingleNode( IXmlNodeSelector *iface, HSTRING xpath, IXmlNode **out )
{
    struct xml_node *node = selector_node( iface );
    IXMLDOMNode *native = NULL;
    BSTR query;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(query = bstr_from_hstring( xpath ))) return E_OUTOFMEMORY;
    xml_lock( node );
    hr = IXMLDOMNode_selectSingleNode( node->native, query, &native );
    if (SUCCEEDED(hr)) hr = xml_wrap_node( node->document, native, out );
    if (native) IXMLDOMNode_Release( native );
    xml_unlock( node );
    SysFreeString( query );
    return hr;
}

static HRESULT WINAPI selector_SelectNodes( IXmlNodeSelector *iface, HSTRING xpath, IXmlNodeList **out )
{
    struct xml_node *node = selector_node( iface );
    IXMLDOMNodeList *native = NULL;
    BSTR query;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(query = bstr_from_hstring( xpath ))) return E_OUTOFMEMORY;
    xml_lock( node );
    hr = IXMLDOMNode_selectNodes( node->native, query, &native );
    if (SUCCEEDED(hr)) hr = xml_wrap_list( node->document, native, out );
    if (native) IXMLDOMNodeList_Release( native );
    xml_unlock( node );
    SysFreeString( query );
    return hr;
}

UNIMPLEMENTED_OUTPUT( selector, SelectSingleNodeNS, IXmlNodeSelector *iface, HSTRING xpath, IInspectable *ns, IXmlNode **out )
UNIMPLEMENTED_OUTPUT( selector, SelectNodesNS, IXmlNodeSelector *iface, HSTRING xpath, IInspectable *ns, IXmlNodeList **out )

static const IXmlNodeSelectorVtbl selector_vtbl =
{
    INSPECTABLE_METHODS( selector ),
    selector_SelectSingleNode, selector_SelectNodes, selector_SelectSingleNodeNS, selector_SelectNodesNS,
};

static HRESULT WINAPI element_GetAttribute( IXmlElement *iface, HSTRING name, HSTRING *out )
{
    struct xml_node *node = element_node( iface );
    VARIANT attribute;
    BSTR key;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(key = bstr_from_hstring( name ))) return E_OUTOFMEMORY;
    VariantInit( &attribute );
    xml_lock( node );
    hr = IXMLDOMElement_getAttribute( (IXMLDOMElement *)node->native, key, &attribute );
    xml_unlock( node );
    if (SUCCEEDED(hr))
        hr = V_VT(&attribute) == VT_BSTR ? hstring_from_bstr( V_BSTR(&attribute), out ) : S_OK;
    VariantClear( &attribute );
    SysFreeString( key );
    return hr;
}

static HRESULT WINAPI element_SetAttribute( IXmlElement *iface, HSTRING name, HSTRING value )
{
    struct xml_node *node = element_node( iface );
    VARIANT arg;
    BSTR key;
    HRESULT hr;

    if (!(key = bstr_from_hstring( name ))) return E_OUTOFMEMORY;
    V_VT(&arg) = VT_BSTR;
    if (!(V_BSTR(&arg) = bstr_from_hstring( value ))) hr = E_OUTOFMEMORY;
    else
    {
        xml_lock( node );
        hr = IXMLDOMElement_setAttribute( (IXMLDOMElement *)node->native, key, arg );
        xml_unlock( node );
        SysFreeString( V_BSTR(&arg) );
    }
    SysFreeString( key );
    return hr;
}

static HRESULT WINAPI element_RemoveAttribute( IXmlElement *iface, HSTRING name )
{
    struct xml_node *node = element_node( iface );
    BSTR key;
    HRESULT hr;

    if (!(key = bstr_from_hstring( name ))) return E_OUTOFMEMORY;
    xml_lock( node );
    hr = IXMLDOMElement_removeAttribute( (IXMLDOMElement *)node->native, key );
    xml_unlock( node );
    SysFreeString( key );
    return SUCCEEDED(hr) ? S_OK : hr;
}

static HRESULT specialize( IXmlNode *node, const IID *iid, void **out )
{
    HRESULT hr;

    if (!node) return S_OK;
    hr = IXmlNode_QueryInterface( node, iid, out );
    IXmlNode_Release( node );
    return hr;
}

static HRESULT WINAPI element_GetAttributeNode( IXmlElement *iface, HSTRING name, IXmlAttribute **out )
{
    struct xml_node *node = element_node( iface );
    IXMLDOMAttribute *native = NULL;
    IXmlNode *result;
    HRESULT hr;
    BSTR key;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(key = bstr_from_hstring( name ))) return E_OUTOFMEMORY;
    xml_lock( node );
    hr = IXMLDOMElement_getAttributeNode( (IXMLDOMElement *)node->native, key, &native );
    if (SUCCEEDED(hr) && SUCCEEDED(hr = xml_wrap_node( node->document, (IXMLDOMNode *)native, &result )))
        hr = specialize( result, &IID_IXmlAttribute, (void **)out );
    if (native) IXMLDOMAttribute_Release( native );
    xml_unlock( node );
    SysFreeString( key );
    return hr;
}

static HRESULT get_elements( struct xml_node *node, HSTRING tag, IXmlNodeList **out )
{
    IXMLDOMNodeList *native = NULL;
    BSTR name;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(name = bstr_from_hstring( tag ))) return E_OUTOFMEMORY;
    xml_lock( node );
    if (node->type == NODE_DOCUMENT)
        hr = IXMLDOMDocument3_getElementsByTagName( (IXMLDOMDocument3 *)node->native, name, &native );
    else hr = IXMLDOMElement_getElementsByTagName( (IXMLDOMElement *)node->native, name, &native );
    if (SUCCEEDED(hr)) hr = xml_wrap_list( node->document, native, out );
    if (native) IXMLDOMNodeList_Release( native );
    xml_unlock( node );
    SysFreeString( name );
    return hr;
}

static HRESULT WINAPI element_GetElementsByTagName( IXmlElement *iface, HSTRING name, IXmlNodeList **out )
{
    return get_elements( element_node( iface ), name, out );
}

UNIMPLEMENTED_OUTPUT( element, SetAttributeNode, IXmlElement *iface, IXmlAttribute *value, IXmlAttribute **out )
UNIMPLEMENTED_OUTPUT( element, RemoveAttributeNode, IXmlElement *iface, IXmlAttribute *value, IXmlAttribute **out )
UNIMPLEMENTED_OUTPUT( element, GetAttributeNS, IXmlElement *iface, IInspectable *ns, HSTRING name, HSTRING *out )
UNIMPLEMENTED_OUTPUT( element, SetAttributeNodeNS, IXmlElement *iface, IXmlAttribute *value, IXmlAttribute **out )
UNIMPLEMENTED_OUTPUT( element, GetAttributeNodeNS, IXmlElement *iface, IInspectable *ns, HSTRING name, IXmlAttribute **out )

static HRESULT WINAPI element_SetAttributeNS( IXmlElement *iface, IInspectable *ns, HSTRING name, HSTRING value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI element_RemoveAttributeNS( IXmlElement *iface, IInspectable *ns, HSTRING name )
{
    return E_NOTIMPL;
}

static const IXmlElementVtbl element_vtbl =
{
    INSPECTABLE_METHODS( element ),
    element_get_TagName, element_GetAttribute, element_SetAttribute, element_RemoveAttribute,
    element_GetAttributeNode, element_SetAttributeNode, element_RemoveAttributeNode, element_GetElementsByTagName,
    element_SetAttributeNS, element_GetAttributeNS, element_RemoveAttributeNS, element_SetAttributeNodeNS,
    element_GetAttributeNodeNS,
};

static HRESULT WINAPI attr_get_Specified( IXmlAttribute *iface, boolean *out )
{
    struct xml_node *node = attr_node( iface );
    VARIANT_BOOL specified;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = FALSE;
    xml_lock( node );
    hr = IXMLDOMNode_get_specified( node->native, &specified );
    xml_unlock( node );
    if (SUCCEEDED(hr)) *out = specified != VARIANT_FALSE;
    return hr;
}

static HRESULT WINAPI attr_get_Value( IXmlAttribute *iface, HSTRING *out )
{
    return serializer_get_InnerText( &attr_node( iface )->IXmlNodeSerializer_iface, out );
}

static HRESULT WINAPI attr_put_Value( IXmlAttribute *iface, HSTRING value )
{
    return serializer_put_InnerText( &attr_node( iface )->IXmlNodeSerializer_iface, value );
}

static const IXmlAttributeVtbl attr_vtbl =
{
    INSPECTABLE_METHODS( attr ),
    attr_get_Name, attr_get_Specified, attr_get_Value, attr_put_Value,
};

static HRESULT WINAPI document_get_DocumentElement( IXmlDocument *iface, IXmlElement **out )
{
    struct xml_node *doc = document_node( iface );
    IXMLDOMElement *native = NULL;
    IXmlNode *node;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    xml_lock( doc );
    hr = IXMLDOMDocument3_get_documentElement( (IXMLDOMDocument3 *)doc->native, &native );
    if (SUCCEEDED(hr) && SUCCEEDED(hr = xml_wrap_node( doc, (IXMLDOMNode *)native, &node )))
        hr = specialize( node, &IID_IXmlElement, (void **)out );
    if (native) IXMLDOMElement_Release( native );
    xml_unlock( doc );
    return hr;
}

static HRESULT WINAPI document_GetElementsByTagName( IXmlDocument *iface, HSTRING name, IXmlNodeList **out )
{
    return get_elements( document_node( iface ), name, out );
}

static HRESULT WINAPI document_GetElementById( IXmlDocument *iface, HSTRING id, IXmlElement **out )
{
    struct xml_node *doc = document_node( iface );
    IXMLDOMNode *native = NULL;
    IXmlNode *node;
    BSTR key;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(key = bstr_from_hstring( id ))) return E_OUTOFMEMORY;
    xml_lock( doc );
    hr = IXMLDOMDocument3_nodeFromID( (IXMLDOMDocument3 *)doc->native, key, &native );
    if (SUCCEEDED(hr) && SUCCEEDED(hr = xml_wrap_node( doc, native, &node )))
        hr = specialize( node, &IID_IXmlElement, (void **)out );
    if (native) IXMLDOMNode_Release( native );
    xml_unlock( doc );
    SysFreeString( key );
    return hr;
}

UNIMPLEMENTED_OUTPUT( document, get_Doctype, IXmlDocument *iface, IXmlDocumentType **out )
UNIMPLEMENTED_OUTPUT( document, get_Implementation, IXmlDocument *iface, IXmlDomImplementation **out )
UNIMPLEMENTED_OUTPUT( document, CreateElement, IXmlDocument *iface, HSTRING name, IXmlElement **out )
UNIMPLEMENTED_OUTPUT( document, CreateDocumentFragment, IXmlDocument *iface, IXmlDocumentFragment **out )
UNIMPLEMENTED_OUTPUT( document, CreateTextNode, IXmlDocument *iface, HSTRING data, IXmlText **out )
UNIMPLEMENTED_OUTPUT( document, CreateComment, IXmlDocument *iface, HSTRING data, IXmlComment **out )
UNIMPLEMENTED_OUTPUT( document, CreateProcessingInstruction, IXmlDocument *iface, HSTRING target, HSTRING data,
                      IXmlProcessingInstruction **out )
UNIMPLEMENTED_OUTPUT( document, CreateAttribute, IXmlDocument *iface, HSTRING name, IXmlAttribute **out )
UNIMPLEMENTED_OUTPUT( document, CreateEntityReference, IXmlDocument *iface, HSTRING name, IXmlEntityReference **out )
UNIMPLEMENTED_OUTPUT( document, CreateCDataSection, IXmlDocument *iface, HSTRING data, IXmlCDataSection **out )
UNIMPLEMENTED_OUTPUT( document, CreateAttributeNS, IXmlDocument *iface, IInspectable *ns, HSTRING name, IXmlAttribute **out )
UNIMPLEMENTED_OUTPUT( document, CreateElementNS, IXmlDocument *iface, IInspectable *ns, HSTRING name, IXmlElement **out )
UNIMPLEMENTED_OUTPUT( document, ImportNode, IXmlDocument *iface, IXmlNode *node, boolean deep, IXmlNode **out )

static const IXmlDocumentVtbl document_vtbl =
{
    INSPECTABLE_METHODS( document ),
    document_get_Doctype, document_get_Implementation, document_get_DocumentElement,
    document_CreateElement, document_CreateDocumentFragment, document_CreateTextNode, document_CreateComment,
    document_CreateProcessingInstruction, document_CreateAttribute, document_CreateEntityReference,
    document_GetElementsByTagName, document_CreateCDataSection, document_get_DocumentUri, document_CreateAttributeNS,
    document_CreateElementNS, document_GetElementById, document_ImportNode,
};

HRESULT xml_document_create( IInspectable **out )
{
    IXMLDOMDocument3 *native;
    struct xml_node *doc;
    HRESULT hr;

    if (!(doc = calloc( 1, sizeof(*doc) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = xml_backend_create( &native ))) goto failed;
    hr = IXMLDOMDocument3_QueryInterface( native, &IID_domnode, &doc->identity );
    if (FAILED(hr))
    {
        IXMLDOMDocument3_Release( native );
        goto failed;
    }
    init_node( doc, doc, NODE_DOCUMENT );
    doc->native = (IXMLDOMNode *)native;
    InitializeCriticalSection( &doc->lock );
    rb_init( &doc->cache, compare_node );
    *out = (IInspectable *)&doc->IXmlDocument_iface;
    return S_OK;

failed:
    free( doc );
    return hr;
}
