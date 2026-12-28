/* Internal WinRT DOM interfaces
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef __WINE_MSXML6_XML_DOM_H
#define __WINE_MSXML6_XML_DOM_H

#define COBJMACROS
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Data_Xml_Dom

#include "xml_private.h"
#include "msxml6.h"
#include "wine/rbtree.h"

struct xml_node
{
    IXmlNode IXmlNode_iface;
    IXmlNodeSerializer IXmlNodeSerializer_iface;
    IXmlNodeSelector IXmlNodeSelector_iface;
    IXmlElement IXmlElement_iface;
    IXmlAttribute IXmlAttribute_iface;
    IXmlDocument IXmlDocument_iface;
    IXmlDocumentIO IXmlDocumentIO_iface;
    IXmlDocumentIO2 IXmlDocumentIO2_iface;

    LONG ref;
    DOMNodeType type;
    struct xml_node *document;
    IXMLDOMNode *native;
    void *identity;
    struct rb_entry entry;

    /* Only the document owns a lock and cache. Entries do not own wrappers. */
    CRITICAL_SECTION lock;
    struct rb_tree cache;
};

static inline void xml_lock( struct xml_node *node )
{
    EnterCriticalSection( &node->document->lock );
}

static inline void xml_unlock( struct xml_node *node )
{
    LeaveCriticalSection( &node->document->lock );
}

#define INSPECTABLE_METHODS(pfx) pfx##_QueryInterface, pfx##_AddRef, pfx##_Release,     \
    pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel

#define UNIMPLEMENTED_OUTPUT(pfx, name, ...)                                            \
    static HRESULT WINAPI pfx##_##name( __VA_ARGS__ )                                   \
    {                                                                                   \
        if (!out) return E_POINTER;                                                     \
        *out = NULL;                                                                    \
        return E_NOTIMPL;                                                               \
    }

static inline BSTR bstr_from_hstring( HSTRING string )
{
    UINT32 length;
    const WCHAR *data = WindowsGetStringRawBuffer( string, &length );
    return SysAllocStringLen( data, length );
}

/* The document lock protects the backend and its wrapper identities. */
HRESULT xml_wrap_node( struct xml_node *doc, IXMLDOMNode *native, IXmlNode **out );
HRESULT xml_wrap_list( struct xml_node *doc, IXMLDOMNodeList *source, IXmlNodeList **out );
HRESULT xml_wrap_map( struct xml_node *doc, IXMLDOMNamedNodeMap *source, IXmlNamedNodeMap **out );

HRESULT xml_backend_create( IXMLDOMDocument3 **out );
HRESULT xml_document_load( struct xml_node *doc, IXmlLoadSettings *settings, IStream *stream, BSTR text );

#endif
