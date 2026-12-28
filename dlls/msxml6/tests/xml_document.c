/* WinRT XmlDocument parser and traversal tests.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Data_Xml_Dom
#include "windows.data.xml.dom.h"
#include "roapi.h"
#include "winstring.h"
#include "initguid.h"
#include "robuffer.h"
#include "wine/test.h"

static HRESULT activate( const WCHAR *name, REFIID iid, void **out )
{
    IInspectable *object;
    HSTRING_HEADER header;
    HSTRING str;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = WindowsCreateStringReference( name, wcslen( name ), &header, &str ))) return hr;
    if (FAILED(hr = RoActivateInstance( str, &object ))) return hr;
    hr = IInspectable_QueryInterface( object, iid, out );
    IInspectable_Release( object );
    return hr;
}

static IBuffer *make_buffer( const void *input, UINT32 length, UINT32 spare )
{
    IBufferByteAccess *access;
    IBufferFactory *factory;
    HSTRING_HEADER header;
    HSTRING classid;
    IBuffer *buffer;
    BYTE *data;
    HRESULT hr;

    hr = WindowsCreateStringReference( RuntimeClass_Windows_Storage_Streams_Buffer,
             ARRAY_SIZE(RuntimeClass_Windows_Storage_Streams_Buffer) - 1, &header, &classid );
    if (FAILED(hr)) return NULL;
    hr = RoGetActivationFactory( classid, &IID_IBufferFactory, (void **)&factory );
    ok( hr == S_OK, "Buffer factory returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    hr = IBufferFactory_Create( factory, length + spare, &buffer );
    IBufferFactory_Release( factory );
    ok( hr == S_OK, "Buffer creation returned %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    if (SUCCEEDED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access )))
    {
        if (SUCCEEDED(hr = IBufferByteAccess_Buffer( access, &data )))
        {
            if (length) memcpy( data, input, length );
            if (spare) memset( data + length, 0xff, spare );
            hr = IBuffer_put_Length( buffer, length );
        }
        IBufferByteAccess_Release( access );
    }
    ok( hr == S_OK, "Buffer setup returned %#lx.\n", hr );
    if (FAILED(hr))
    {
        IBuffer_Release( buffer );
        return NULL;
    }
    return buffer;
}

static void check_string( HSTRING str, const WCHAR *expected )
{
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), expected ),
        "Unexpected string %s.\n", wine_dbgstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
    WindowsDeleteString( str );
}

static void test_nodes( IXmlDocument *doc, IXmlElement *root )
{
    IXmlNode *root_node = NULL, *item = NULL, *same = NULL, *many[2] = {0};
    IIterable_IXmlNode *iterable = NULL;
    IIterator_IXmlNode *iterator = NULL;
    IVectorView_IXmlNode *view = NULL;
    IXmlNodeSelector *select = NULL;
    IXmlNodeSerializer *serial = NULL;
    IXmlNodeList *list = NULL;
    IXmlNamedNodeMap *map = NULL;
    IXmlAttribute *attr = NULL;
    IXmlDocument *owner = NULL;
    IXmlElement *element = NULL;
    HSTRING_HEADER header;
    HSTRING str, key;
    UINT32 length = 0, index = 0, actual = 0;
    boolean present = FALSE;
    NodeType type = NodeType_Invalid;
    HRESULT hr;

    hr = IXmlElement_QueryInterface( root, &IID_IXmlNode, (void **)&root_node );
    ok( hr == S_OK, "Root node query returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IXmlNode_get_OwnerDocument( root_node, &owner );
    ok( hr == S_OK && owner == doc, "OwnerDocument returned %#lx, %p.\n", hr, owner );
    hr = IXmlNode_get_NodeName( root_node, &str );
    ok( hr == S_OK, "NodeName returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) check_string( str, L"catalog" );

    WindowsCreateStringReference( L"kind", 4, &header, &key );
    hr = IXmlElement_GetAttribute( root, key, &str );
    ok( hr == S_OK, "GetAttribute returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) check_string( str, L"demo" );
    hr = IXmlElement_GetAttributeNode( root, key, &attr );
    ok( hr == S_OK && !!attr, "GetAttributeNode returned %#lx, %p.\n", hr, attr );
    if (attr)
    {
        hr = IXmlAttribute_get_Value( attr, &str );
        ok( hr == S_OK, "Attribute value returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_string( str, L"demo" );
    }
    hr = IXmlNode_get_Attributes( root_node, &map );
    ok( hr == S_OK && !!map, "Attributes returned %#lx, %p.\n", hr, map );
    if (map)
    {
        hr = IXmlNamedNodeMap_get_Length( map, &length );
        ok( hr == S_OK && length == 1, "Attribute length %#lx, %u.\n", hr, length );
    }

    hr = IXmlNode_get_ChildNodes( root_node, &list );
    ok( hr == S_OK && !!list, "ChildNodes returned %#lx, %p.\n", hr, list );
    if (!list) goto done;
    hr = IXmlNodeList_get_Length( list, &length );
    ok( hr == S_OK && length == 3, "ChildNodes length %#lx, %u.\n", hr, length );
    hr = IXmlNodeList_QueryInterface( list, &IID_IVectorView_IXmlNode, (void **)&view );
    ok( hr == S_OK, "Vector view query returned %#lx.\n", hr );
    hr = IXmlNodeList_QueryInterface( list, &IID_IIterable_IXmlNode, (void **)&iterable );
    ok( hr == S_OK, "Iterable query returned %#lx.\n", hr );
    if (iterable)
    {
        hr = IIterable_IXmlNode_First( iterable, &iterator );
        ok( hr == S_OK, "First returned %#lx.\n", hr );
    }
    if (!iterator || !view) goto done;
    hr = IIterator_IXmlNode_get_Current( iterator, &item );
    ok( hr == S_OK && !!item, "First node returned %#lx, %p.\n", hr, item );
    if (!item) goto done;
    hr = IXmlNode_get_NodeType( item, &type );
    ok( hr == S_OK && type == NodeType_TextNode, "First node type %#lx, %d.\n", hr, type );
    hr = IXmlNode_QueryInterface( item, &IID_IXmlElement, (void **)&element );
    ok( hr == E_NOINTERFACE && !element, "Text cast returned %#lx, %p.\n", hr, element );
    if (element)
    {
        IXmlElement_Release( element );
        element = NULL;
    }
    IXmlNode_Release( item );
    item = NULL;
    hr = IIterator_IXmlNode_MoveNext( iterator, &present );
    ok( hr == S_OK && present, "Next to comment returned %#lx, %u.\n", hr, present );
    hr = IIterator_IXmlNode_MoveNext( iterator, &present );
    ok( hr == S_OK && present, "Next to element returned %#lx, %u.\n", hr, present );
    hr = IIterator_IXmlNode_get_Current( iterator, &item );
    ok( hr == S_OK && !!item, "Third node returned %#lx, %p.\n", hr, item );
    if (!item) goto done;
    hr = IVectorView_IXmlNode_GetAt( view, 2, &same );
    ok( hr == S_OK && same == item, "GetAt identity returned %#lx, %p.\n", hr, same );
    if (same) IXmlNode_Release( same );
    same = NULL;
    hr = IVectorView_IXmlNode_IndexOf( view, item, &index, &present );
    ok( hr == S_OK && present && index == 2, "IndexOf returned %#lx, %u, %u.\n", hr, present, index );
    hr = IVectorView_IXmlNode_GetMany( view, 2, ARRAY_SIZE(many), many, &actual );
    ok( hr == S_OK && actual == 1 && many[0] == item, "GetMany returned %#lx, %u, %p.\n", hr, actual, many[0] );
    if (many[0]) IXmlNode_Release( many[0] );
    if (many[1]) IXmlNode_Release( many[1] );
    hr = IVectorView_IXmlNode_GetAt( view, 3, &same );
    ok( hr == E_BOUNDS && !same, "Out-of-range GetAt returned %#lx, %p.\n", hr, same );
    if (same) IXmlNode_Release( same );
    same = NULL;
    hr = IXmlNode_QueryInterface( item, &IID_IXmlNodeSerializer, (void **)&serial );
    ok( hr == S_OK, "InnerText provider query returned %#lx.\n", hr );
    if (serial)
    {
        hr = IXmlNodeSerializer_get_InnerText( serial, &str );
        ok( hr == S_OK, "InnerText returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_string( str, L"caf\x00e9" );
    }
    hr = IXmlNode_QueryInterface( root_node, &IID_IXmlNodeSelector, (void **)&select );
    ok( hr == S_OK, "Selector query returned %#lx.\n", hr );
    if (select)
    {
        WindowsCreateStringReference( L"song", 4, &header, &key );
        hr = IXmlNodeSelector_SelectSingleNode( select, key, &same );
        ok( hr == S_OK && same == item, "XPath identity returned %#lx, %p.\n", hr, same );
    }

done:
    if (same) IXmlNode_Release( same );
    if (select) IXmlNodeSelector_Release( select );
    if (serial) IXmlNodeSerializer_Release( serial );
    if (item) IXmlNode_Release( item );
    if (iterator) IIterator_IXmlNode_Release( iterator );
    if (iterable) IIterable_IXmlNode_Release( iterable );
    if (view) IVectorView_IXmlNode_Release( view );
    if (list) IXmlNodeList_Release( list );
    if (map) IXmlNamedNodeMap_Release( map );
    if (attr) IXmlAttribute_Release( attr );
    if (owner) IXmlDocument_Release( owner );
    if (root_node) IXmlNode_Release( root_node );
}

static void test_reload( IXmlDocument *doc )
{
    static const WCHAR xml[] = L"<first><a/><b/><c/></first>";
    static const WCHAR replacement[] = L"<second/>";
    IXmlDocumentIO *io;
    IXmlNodeList *list = NULL;
    IXmlNode *node = NULL, *item = NULL, *parent = NULL;
    IXmlElement *root = NULL, *second = NULL;
    HSTRING text, name;
    HRESULT hr;

    hr = IXmlDocument_QueryInterface( doc, &IID_IXmlDocumentIO, (void **)&io );
    ok( hr == S_OK, "Document IO returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = WindowsCreateString( xml, ARRAY_SIZE(xml) - 1, &text );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IXmlDocumentIO_LoadXml( io, text );
    WindowsDeleteString( text );
    ok( hr == S_OK, "LoadXml returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IXmlDocument_get_DocumentElement( doc, &root );
    ok( hr == S_OK && !!root, "First root returned %#lx, %p.\n", hr, root );
    if (!root) goto done;
    hr = IXmlElement_QueryInterface( root, &IID_IXmlNode, (void **)&node );
    ok( hr == S_OK, "Root node query returned %#lx.\n", hr );
    if (!node) goto done;
    hr = IXmlNode_get_ChildNodes( node, &list );
    ok( hr == S_OK && !!list, "ChildNodes returned %#lx, %p.\n", hr, list );
    if (!list) goto done;
    hr = WindowsCreateString( replacement, ARRAY_SIZE(replacement) - 1, &text );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IXmlDocumentIO_LoadXml( io, text );
    WindowsDeleteString( text );
    ok( hr == S_OK, "Reload returned %#lx.\n", hr );
    hr = IXmlDocument_get_DocumentElement( doc, &second );
    ok( hr == S_OK && second && second != root, "Second root returned %#lx, %p.\n", hr, second );
    if (second)
    {
        hr = IXmlElement_get_TagName( second, &name );
        ok( hr == S_OK, "Second tag name returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_string( name, L"second" );
    }
    hr = IXmlNodeList_Item( list, 1, &item );
    ok( hr == S_OK && !!item, "Retained item returned %#lx, %p.\n", hr, item );
    if (item)
    {
        hr = IXmlNode_get_NodeName( item, &name );
        ok( hr == S_OK, "Item name returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_string( name, L"b" );
        hr = IXmlNode_get_ParentNode( item, &parent );
        ok( hr == S_OK && parent == node, "Retained parent returned %#lx, %p.\n", hr, parent );
    }
done:
    if (parent) IXmlNode_Release( parent );
    if (item) IXmlNode_Release( item );
    if (list) IXmlNodeList_Release( list );
    if (node) IXmlNode_Release( node );
    if (root) IXmlElement_Release( root );
    if (second) IXmlElement_Release( second );
    IXmlDocumentIO_Release( io );
}

START_TEST(xml_document)
{
    static const char input[] = "<catalog kind='demo'>before<!--note--><song>caf\xc3\xa9</song></catalog>";
    static const char rejected[] = "<catalog><broken></catalog>";
    static const char dtd[] = "<!DOCTYPE catalog [<!ELEMENT catalog EMPTY>]><catalog/>";
    static const char deep[] = "<catalog><nested><inner/></nested></catalog>";
    IXmlDocumentIO2 *io = NULL;
    IXmlLoadSettings *settings = NULL;
    IXmlElement *root = NULL, *second = NULL;
    IXmlNode *node = NULL, *parent = NULL;
    IXmlDocument *doc = NULL;
    IBuffer *buffer;
    HSTRING str;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = activate( RuntimeClass_Windows_Data_Xml_Dom_XmlDocument, &IID_IXmlDocument, (void **)&doc );
    ok( hr == S_OK, "XmlDocument activation returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    test_reload( doc );
    hr = activate( RuntimeClass_Windows_Data_Xml_Dom_XmlLoadSettings, &IID_IXmlLoadSettings, (void **)&settings );
    ok( hr == S_OK, "Settings activation returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IXmlDocument_QueryInterface( doc, &IID_IXmlDocumentIO2, (void **)&io );
    ok( hr == S_OK, "Document IO2 returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IXmlDocumentIO2_LoadXmlFromBuffer( io, NULL );
    ok( hr == E_POINTER, "Null buffer returned %#lx.\n", hr );
    buffer = make_buffer( input, sizeof(input) - 1, 5 );
    if (!buffer) goto done;
    hr = IXmlDocumentIO2_LoadXmlFromBufferWithSettings( io, buffer, settings );
    ok( hr == S_OK, "Length-bounded UTF-8 load returned %#lx.\n", hr );
    IBuffer_Release( buffer );
    if (FAILED(hr)) goto done;
    hr = IXmlDocument_get_DocumentElement( doc, &root );
    ok( hr == S_OK && !!root, "Root returned %#lx, %p.\n", hr, root );
    if (!root) goto done;
    hr = IXmlDocument_get_DocumentElement( doc, &second );
    ok( hr == S_OK && second == root, "Root identity returned %#lx, %p.\n", hr, second );
    if (second) IXmlElement_Release( second );
    second = NULL;
    test_nodes( doc, root );

    buffer = make_buffer( rejected, sizeof(rejected) - 1, 0 );
    if (!buffer) goto done;
    hr = IXmlDocumentIO2_LoadXmlFromBuffer( io, buffer );
    ok( FAILED(hr), "Invalid XML returned %#lx.\n", hr );
    IBuffer_Release( buffer );
    hr = IXmlDocument_get_DocumentElement( doc, &second );
    ok( hr == S_OK && !second, "Rejected reload root returned %#lx, %p.\n", hr, second );
    if (second) IXmlElement_Release( second );
    hr = IXmlElement_get_TagName( root, &str );
    ok( hr == S_OK, "Retained element TagName returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) check_string( str, L"catalog" );
    hr = IXmlElement_QueryInterface( root, &IID_IXmlNode, (void **)&node );
    ok( hr == S_OK, "Retained node query returned %#lx.\n", hr );
    if (node)
    {
        hr = IXmlNode_get_ParentNode( node, &parent );
        ok( hr == S_OK && !parent, "Detached parent returned %#lx, %p.\n", hr, parent );
        if (parent) IXmlNode_Release( parent );
        IXmlNode_Release( node );
    }
    buffer = make_buffer( dtd, sizeof(dtd) - 1, 0 );
    if (!buffer) goto done;
    hr = IXmlDocumentIO2_LoadXmlFromBuffer( io, buffer );
    ok( FAILED(hr), "Default prohibited DTD returned %#lx.\n", hr );
    IBuffer_Release( buffer );
    hr = IXmlLoadSettings_put_MaxElementDepth( settings, 2 );
    ok( hr == S_OK, "Depth setup returned %#lx.\n", hr );
    buffer = make_buffer( deep, sizeof(deep) - 1, 0 );
    if (!buffer) goto done;
    hr = IXmlDocumentIO2_LoadXmlFromBufferWithSettings( io, buffer, settings );
    ok( FAILED(hr), "Depth-limited document returned %#lx.\n", hr );
    IBuffer_Release( buffer );
    /* Wine does not implement the WinRT external resolution policy yet. */
    if (!winetest_platform_is_wine) goto done;
    hr = IXmlLoadSettings_put_ResolveExternals( settings, TRUE );
    ok( hr == S_OK, "External-resolution option returned %#lx.\n", hr );
    buffer = make_buffer( input, sizeof(input) - 1, 0 );
    if (!buffer) goto done;
    hr = IXmlDocumentIO2_LoadXmlFromBufferWithSettings( io, buffer, settings );
    ok( hr == E_NOTIMPL, "Unsupported external-resolution policy returned %#lx.\n", hr );
    IBuffer_Release( buffer );

done:
    if (root) IXmlElement_Release( root );
    if (settings) IXmlLoadSettings_Release( settings );
    if (io) IXmlDocumentIO2_Release( io );
    if (doc) IXmlDocument_Release( doc );
    RoUninitialize();
}
