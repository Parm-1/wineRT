/* Read projection of an HTTP cache directive.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"

struct header_value
{
    IHttpNameValueHeaderValue IHttpNameValueHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    HSTRING text, name, value;
};

static struct header_value *impl_from_IHttpNameValueHeaderValue( IHttpNameValueHeaderValue *iface )
{
    return CONTAINING_RECORD( iface, struct header_value, IHttpNameValueHeaderValue_iface );
}

static HRESULT WINAPI header_QueryInterface( IHttpNameValueHeaderValue *iface, REFIID iid, void **out )
{
    struct header_value *impl = impl_from_IHttpNameValueHeaderValue( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpNameValueHeaderValue ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IStringable )) *out = &impl->IStringable_iface;
    else return E_NOINTERFACE;
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static ULONG WINAPI header_AddRef( IHttpNameValueHeaderValue *iface )
{
    return InterlockedIncrement( &impl_from_IHttpNameValueHeaderValue( iface )->ref );
}

static ULONG WINAPI header_Release( IHttpNameValueHeaderValue *iface )
{
    struct header_value *impl = impl_from_IHttpNameValueHeaderValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->text );
        WindowsDeleteString( impl->name );
        WindowsDeleteString( impl->value );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI header_GetIids( IHttpNameValueHeaderValue *iface, ULONG *count, IID **out )
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( 2 * sizeof(**out) ))) return E_OUTOFMEMORY;
    (*out)[0] = IID_IHttpNameValueHeaderValue;
    (*out)[1] = IID_IStringable;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI header_GetRuntimeClassName( IHttpNameValueHeaderValue *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_Headers_HttpNameValueHeaderValue,
            ARRAY_SIZE(RuntimeClass_Windows_Web_Http_Headers_HttpNameValueHeaderValue) - 1, out );
}

static HRESULT WINAPI header_GetTrustLevel( IHttpNameValueHeaderValue *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

DEFINE_IINSPECTABLE( header_stringable, IStringable, struct header_value, IHttpNameValueHeaderValue_iface )

static HRESULT WINAPI header_stringable_ToString( IStringable *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl_from_IStringable( iface )->text, out );
}

static HRESULT WINAPI header_get_Name( IHttpNameValueHeaderValue *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpNameValueHeaderValue( iface )->name, out );
}

static HRESULT WINAPI header_get_Value( IHttpNameValueHeaderValue *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpNameValueHeaderValue( iface )->value, out );
}

static HRESULT WINAPI header_put_Value( IHttpNameValueHeaderValue *iface, HSTRING value )
{
    /* Rewriting a directive also needs to update the owning raw header. */
    return E_NOTIMPL;
}

static const IHttpNameValueHeaderValueVtbl header_vtbl =
{
    header_QueryInterface, header_AddRef, header_Release, header_GetIids, header_GetRuntimeClassName,
    header_GetTrustLevel, header_get_Name, header_get_Value, header_put_Value,
};

static const IStringableVtbl header_stringable_vtbl =
{
    header_stringable_QueryInterface, header_stringable_AddRef, header_stringable_Release,
    header_stringable_GetIids, header_stringable_GetRuntimeClassName, header_stringable_GetTrustLevel,
    header_stringable_ToString,
};

HRESULT http_header_value_create( HSTRING text, IHttpNameValueHeaderValue **out )
{
    const WCHAR *begin, *end, *equals, *name_end, *value;
    struct header_value *impl;
    UINT32 length;
    HRESULT hr;

    *out = NULL;
    begin = WindowsGetStringRawBuffer( text, &length );
    end = begin + length;
    while (begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
    while (begin < end && (end[-1] == ' ' || end[-1] == '\t')) --end;
    for (equals = begin; equals < end && *equals != '='; ++equals);
    name_end = equals;
    while (name_end > begin && (name_end[-1] == ' ' || name_end[-1] == '\t')) --name_end;
    if (name_end == begin) return E_INVALIDARG;
    value = equals < end ? equals + 1 : end;
    while (value < end && (*value == ' ' || *value == '\t')) ++value;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpNameValueHeaderValue_iface.lpVtbl = &header_vtbl;
    impl->IStringable_iface.lpVtbl = &header_stringable_vtbl;
    impl->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( text, &impl->text )) ||
        FAILED(hr = WindowsCreateString( begin, name_end - begin, &impl->name )) ||
        FAILED(hr = WindowsCreateString( value, end - value, &impl->value )))
    {
        header_Release( &impl->IHttpNameValueHeaderValue_iface );
        return hr;
    }
    *out = &impl->IHttpNameValueHeaderValue_iface;
    return S_OK;
}

/* The directive text is immutable and borrowed from the retained entry. */
HSTRING http_header_value_text( IHttpNameValueHeaderValue *value )
{
    return impl_from_IHttpNameValueHeaderValue( value )->text;
}
