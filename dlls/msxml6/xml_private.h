/* WinRT XML helpers
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef __WINE_MSXML6_XML_PRIVATE_H
#define __WINE_MSXML6_XML_PRIVATE_H

#include "windows.data.xml.dom.h"
#include "activation.h"
#include "winstring.h"

#define XML_DEFAULT_DEPTH 256

HRESULT xml_document_create( IInspectable **out );
HRESULT xml_settings_create( IInspectable **out );

static inline HRESULT xml_class_name( const WCHAR *name, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( name, wcslen( name ), out );
}

static inline HRESULT xml_trust_level( TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

static inline HRESULT xml_copy_iids( const IID *const *ids, ULONG size, ULONG *count, IID **out )
{
    ULONG i;

    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( size * sizeof(**out) ))) return E_OUTOFMEMORY;
    for (i = 0; i < size; ++i) (*out)[i] = *ids[i];
    *count = size;
    return S_OK;
}

#endif
