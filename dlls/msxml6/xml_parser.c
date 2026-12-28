/* Parse into a separate MSXML document before replacing the current DOM
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "xml_dom.h"
#include "../msxml3/domnode_identity.h"

HRESULT xml_backend_create( IXMLDOMDocument3 **out )
{
    return CoCreateInstance( &CLSID_FreeThreadedDOMDocument60, NULL, CLSCTX_INPROC_SERVER,
                             &IID_IXMLDOMDocument3, (void **)out );
}

struct parse_settings
{
    UINT32 depth;
    boolean prohibit_dtd, externals, validate, whitespace;
};

static HRESULT load_settings( IXmlLoadSettings *value, struct parse_settings *settings )
{
    HRESULT hr;

    *settings = (struct parse_settings){XML_DEFAULT_DEPTH, TRUE, FALSE, FALSE, TRUE};
    if (!value) return S_OK;
    if (FAILED(hr = IXmlLoadSettings_get_MaxElementDepth( value, &settings->depth )) ||
        FAILED(hr = IXmlLoadSettings_get_ProhibitDtd( value, &settings->prohibit_dtd )) ||
        FAILED(hr = IXmlLoadSettings_get_ResolveExternals( value, &settings->externals )) ||
        FAILED(hr = IXmlLoadSettings_get_ValidateOnParse( value, &settings->validate )) ||
        FAILED(hr = IXmlLoadSettings_get_ElementContentWhiteSpace( value, &settings->whitespace )))
        return hr;
    return S_OK;
}

static HRESULT backing_property( IXMLDOMDocument3 *doc, const WCHAR *name, VARIANT value )
{
    BSTR key = SysAllocString( name );
    HRESULT hr;

    if (!key) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_setProperty( doc, key, value );
    SysFreeString( key );
    return hr;
}

static HRESULT configure_backing( IXMLDOMDocument3 *doc, const struct parse_settings *settings )
{
    VARIANT value;
    HRESULT hr;

    /* The current backend does not provide WinRT external resolution policy. */
    if (settings->externals) return E_NOTIMPL;
    if (settings->depth > INT_MAX) return E_INVALIDARG;
    if (FAILED(hr = IXMLDOMDocument3_put_async( doc, VARIANT_FALSE )) ||
        FAILED(hr = IXMLDOMDocument3_put_resolveExternals( doc, VARIANT_FALSE )) ||
        FAILED(hr = IXMLDOMDocument3_put_validateOnParse( doc, settings->validate ? VARIANT_TRUE : VARIANT_FALSE )) ||
        FAILED(hr = IXMLDOMDocument3_put_preserveWhiteSpace( doc, settings->whitespace ? VARIANT_TRUE : VARIANT_FALSE )))
        return hr;

    V_VT(&value) = VT_BOOL;
    V_BOOL(&value) = settings->prohibit_dtd ? VARIANT_TRUE : VARIANT_FALSE;
    if (FAILED(hr = backing_property( doc, L"ProhibitDTD", value ))) return hr;
    V_VT(&value) = VT_I4;
    V_I4(&value) = settings->depth;
    return backing_property( doc, L"MaxElementDepth", value );
}

static HRESULT parse_status( IXMLDOMDocument3 *doc, HRESULT hr, VARIANT_BOOL loaded )
{
    IXMLDOMParseError *error;
    LONG code = 0;

    if (FAILED(hr)) return hr;
    if (loaded == VARIANT_TRUE) return S_OK;
    if (SUCCEEDED(IXMLDOMDocument3_get_parseError( doc, &error )) && error)
    {
        IXMLDOMParseError_get_errorCode( error, &code );
        IXMLDOMParseError_Release( error );
    }
    return code < 0 ? code : E_FAIL;
}

HRESULT xml_document_load( struct xml_node *doc, IXmlLoadSettings *settings, IStream *stream, BSTR text )
{
    struct parse_settings options;
    IXMLDOMDocument3 *candidate;
    VARIANT_BOOL loaded = VARIANT_FALSE;
    IXMLDOMNode *old;
    void *identity;
    VARIANT input;
    HRESULT hr, parse_hr;

    if (FAILED(hr = load_settings( settings, &options ))) return hr;
    if (FAILED(hr = xml_backend_create( &candidate ))) return hr;
    if (FAILED(hr = configure_backing( candidate, &options ))) goto done;
    if (stream)
    {
        V_VT(&input) = VT_UNKNOWN;
        V_UNKNOWN(&input) = (IUnknown *)stream;
        hr = IXMLDOMDocument3_load( candidate, input, &loaded );
    }
    else hr = IXMLDOMDocument3_loadXML( candidate, text, &loaded );
    parse_hr = parse_status( candidate, hr, loaded );
    if (FAILED(hr = IXMLDOMDocument3_QueryInterface( candidate, &IID_domnode, &identity ))) goto done;

    /* Replace the old tree even on parse failure so the previous root is no longer visible. */
    xml_lock( doc );
    old = doc->native;
    doc->native = (IXMLDOMNode *)candidate;
    doc->identity = identity;
    IXMLDOMNode_Release( old );
    xml_unlock( doc );
    return parse_hr;

done:
    IXMLDOMDocument3_Release( candidate );
    return hr;
}
