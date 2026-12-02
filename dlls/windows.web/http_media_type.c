/* Read projection of the HTTP Content-Type header.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"

struct media_type
{
    IHttpMediaTypeHeaderValue IHttpMediaTypeHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    HSTRING text, type, charset;
};

static struct media_type *impl_from_IHttpMediaTypeHeaderValue( IHttpMediaTypeHeaderValue *iface )
{
    return CONTAINING_RECORD( iface, struct media_type, IHttpMediaTypeHeaderValue_iface );
}

static HRESULT WINAPI media_QueryInterface( IHttpMediaTypeHeaderValue *iface, REFIID iid, void **out )
{
    struct media_type *impl = impl_from_IHttpMediaTypeHeaderValue( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpMediaTypeHeaderValue ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IStringable )) *out = &impl->IStringable_iface;
    else return E_NOINTERFACE;
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static ULONG WINAPI media_AddRef( IHttpMediaTypeHeaderValue *iface )
{
    return InterlockedIncrement( &impl_from_IHttpMediaTypeHeaderValue( iface )->ref );
}

static ULONG WINAPI media_Release( IHttpMediaTypeHeaderValue *iface )
{
    struct media_type *impl = impl_from_IHttpMediaTypeHeaderValue( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->text );
        WindowsDeleteString( impl->type );
        WindowsDeleteString( impl->charset );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI media_GetIids( IHttpMediaTypeHeaderValue *iface, ULONG *count, IID **out )
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( 2 * sizeof(**out) ))) return E_OUTOFMEMORY;
    (*out)[0] = IID_IHttpMediaTypeHeaderValue;
    (*out)[1] = IID_IStringable;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI media_GetRuntimeClassName( IHttpMediaTypeHeaderValue *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeHeaderValue,
            ARRAY_SIZE(RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeHeaderValue) - 1, out );
}

static HRESULT WINAPI media_GetTrustLevel( IHttpMediaTypeHeaderValue *iface, TrustLevel *out )
{
    if (!out) return E_POINTER;
    *out = BaseTrust;
    return S_OK;
}

DEFINE_IINSPECTABLE( media_stringable, IStringable, struct media_type, IHttpMediaTypeHeaderValue_iface )

static HRESULT WINAPI media_stringable_ToString( IStringable *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl_from_IStringable( iface )->text, out );
}

static HRESULT WINAPI media_get_CharSet( IHttpMediaTypeHeaderValue *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpMediaTypeHeaderValue( iface )->charset, out );
}

static HRESULT WINAPI media_put_CharSet( IHttpMediaTypeHeaderValue *iface, HSTRING value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI media_get_MediaType( IHttpMediaTypeHeaderValue *iface, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpMediaTypeHeaderValue( iface )->type, out );
}

static HRESULT WINAPI media_put_MediaType( IHttpMediaTypeHeaderValue *iface, HSTRING value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI media_get_Parameters( IHttpMediaTypeHeaderValue *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IHttpMediaTypeHeaderValueVtbl media_vtbl =
{
    media_QueryInterface, media_AddRef, media_Release, media_GetIids, media_GetRuntimeClassName,
    media_GetTrustLevel, media_get_CharSet, media_put_CharSet, media_get_MediaType, media_put_MediaType,
    media_get_Parameters,
};

static const IStringableVtbl media_stringable_vtbl =
{
    media_stringable_QueryInterface, media_stringable_AddRef, media_stringable_Release,
    media_stringable_GetIids, media_stringable_GetRuntimeClassName, media_stringable_GetTrustLevel,
    media_stringable_ToString,
};

static const WCHAR *skip_ows( const WCHAR *p, const WCHAR *end )
{
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    return p;
}

static const WCHAR *skip_token( const WCHAR *p, const WCHAR *end )
{
    while (p < end && ((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= 'a' && *p <= 'z') || (*p && wcschr( L"!#$%&'*+-.^_`|~", *p )))) ++p;
    return p;
}

struct parameter
{
    const WCHAR *start, *end;
    BOOL quoted;
};

static const WCHAR *parse_parameter( const WCHAR *p, const WCHAR *end, struct parameter *value )
{
    value->quoted = *p == '"';
    if (!value->quoted)
    {
        value->start = p;
        value->end = skip_token( p, end );
        return value->end != p ? value->end : NULL;
    }

    value->start = ++p;
    while (p < end)
    {
        if (*p == '"')
        {
            value->end = p;
            return p + 1;
        }
        if (*p == '\\' && ++p == end) return NULL;
        if ((*p < ' ' && *p != '\t') || *p == 0x7f) return NULL;
        ++p;
    }
    return NULL;
}

static HRESULT duplicate_parameter( const struct parameter *value, HSTRING *out )
{
    const WCHAR *p = value->start;
    WCHAR *buf, *next;
    HRESULT hr;

    if (!value->start) return S_OK;
    if (!value->quoted || p == value->end)
        return WindowsCreateString( p, value->end - p, out );
    if (!(buf = malloc( (value->end - p) * sizeof(*buf) ))) return E_OUTOFMEMORY;
    for (next = buf; p < value->end; ++p) *next++ = *p == '\\' ? *++p : *p;
    hr = WindowsCreateString( buf, next - buf, out );
    free( buf );
    return hr;
}

HRESULT http_media_type_parse( HSTRING text, IHttpMediaTypeHeaderValue **out )
{
    struct parameter value, charset = {0};
    const WCHAR *raw, *start, *end, *type_end, *p, *name, *name_end;
    struct media_type *impl;
    UINT32 length;
    HRESULT hr;

    *out = NULL;
    raw = WindowsGetStringRawBuffer( text, &length );
    end = raw + length;
    start = skip_ows( raw, end );
    p = skip_token( start, end );
    if (p == start || p == end || *p != '/') return E_INVALIDARG;
    type_end = skip_token( ++p, end );
    if (type_end == p) return E_INVALIDARG;

    p = skip_ows( type_end, end );
    while (p < end)
    {
        if (*p != ';') return E_INVALIDARG;
        name = skip_ows( p + 1, end );
        name_end = skip_token( name, end );
        p = skip_ows( name_end, end );
        if (name_end == name || p == end || *p != '=') return E_INVALIDARG;
        p = skip_ows( p + 1, end );
        if (p == end || !(p = parse_parameter( p, end, &value ))) return E_INVALIDARG;
        if (!charset.start && name_end - name == 7 && !wcsnicmp( name, L"charset", 7 )) charset = value;
        p = skip_ows( p, end );
    }

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpMediaTypeHeaderValue_iface.lpVtbl = &media_vtbl;
    impl->IStringable_iface.lpVtbl = &media_stringable_vtbl;
    impl->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( text, &impl->text )) ||
        FAILED(hr = WindowsCreateString( start, type_end - start, &impl->type )) ||
        FAILED(hr = duplicate_parameter( &charset, &impl->charset )))
    {
        media_Release( &impl->IHttpMediaTypeHeaderValue_iface );
        return hr;
    }
    *out = &impl->IHttpMediaTypeHeaderValue_iface;
    return S_OK;
}
