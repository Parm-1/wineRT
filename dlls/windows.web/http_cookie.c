/* Windows.Web.Http.HttpCookie
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <stdint.h>
#include "http_private.h"
#include "winhttp.h"

struct http_cookie
{
    IHttpCookie IHttpCookie_iface;
    IStringable IStringable_iface;
    LONG ref;
    HSTRING name, domain, path;
    SRWLOCK lock;
    HSTRING value;
    IReference_DateTime *expires;
    boolean http_only, secure;
};

static struct http_cookie *impl_from_IHttpCookie( IHttpCookie *iface )
{
    return CONTAINING_RECORD( iface, struct http_cookie, IHttpCookie_iface );
}

static HRESULT WINAPI cookie_QueryInterface( IHttpCookie *iface, REFIID iid, void **out )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpCookie ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else return E_NOINTERFACE;

    IHttpCookie_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI cookie_AddRef( IHttpCookie *iface )
{
    return InterlockedIncrement( &impl_from_IHttpCookie( iface )->ref );
}

static ULONG WINAPI cookie_Release( IHttpCookie *iface )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->name );
        WindowsDeleteString( impl->domain );
        WindowsDeleteString( impl->path );
        WindowsDeleteString( impl->value );
        if (impl->expires) IReference_DateTime_Release( impl->expires );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI cookie_GetIids( IHttpCookie *iface, ULONG *count, IID **iids )
{
    static const IID *const ids[] = {&IID_IHttpCookie, &IID_IStringable};
    return http_copy_iids( ids, ARRAY_SIZE(ids), count, iids );
}

static HRESULT WINAPI cookie_GetRuntimeClassName( IHttpCookie *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpCookie,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpCookie) - 1, name );
}

static HRESULT WINAPI cookie_GetTrustLevel( IHttpCookie *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cookie_get_Name( IHttpCookie *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpCookie( iface )->name, value );
}

static HRESULT WINAPI cookie_get_Domain( IHttpCookie *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpCookie( iface )->domain, value );
}

static HRESULT WINAPI cookie_get_Path( IHttpCookie *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpCookie( iface )->path, value );
}

static HRESULT WINAPI cookie_get_Expires( IHttpCookie *iface, IReference_DateTime **value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if ((*value = impl->expires)) IReference_DateTime_AddRef( *value );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI cookie_put_Expires( IHttpCookie *iface, IReference_DateTime *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    IReference_DateTime *old;

    if (value) IReference_DateTime_AddRef( value );
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->expires;
    impl->expires = value;
    ReleaseSRWLockExclusive( &impl->lock );
    if (old) IReference_DateTime_Release( old );
    return S_OK;
}

#define DEFINE_COOKIE_FLAG(name, field) \
    static HRESULT WINAPI cookie_get_##name( IHttpCookie *iface, boolean *value ) \
    { \
        struct http_cookie *impl = impl_from_IHttpCookie( iface ); \
        if (!value) return E_POINTER; \
        AcquireSRWLockShared( &impl->lock ); \
        *value = impl->field; \
        ReleaseSRWLockShared( &impl->lock ); \
        return S_OK; \
    } \
    static HRESULT WINAPI cookie_put_##name( IHttpCookie *iface, boolean value ) \
    { \
        struct http_cookie *impl = impl_from_IHttpCookie( iface ); \
        AcquireSRWLockExclusive( &impl->lock ); \
        impl->field = !!value; \
        ReleaseSRWLockExclusive( &impl->lock ); \
        return S_OK; \
    }

DEFINE_COOKIE_FLAG( HttpOnly, http_only )
DEFINE_COOKIE_FLAG( Secure, secure )
#undef DEFINE_COOKIE_FLAG

static HRESULT WINAPI cookie_get_Value( IHttpCookie *iface, HSTRING *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = WindowsDuplicateString( impl->value, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI cookie_put_Value( IHttpCookie *iface, HSTRING value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    HSTRING old, copy;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->value;
    impl->value = copy;
    ReleaseSRWLockExclusive( &impl->lock );
    WindowsDeleteString( old );
    return S_OK;
}

static const IHttpCookieVtbl cookie_vtbl =
{
    cookie_QueryInterface, cookie_AddRef, cookie_Release,
    cookie_GetIids, cookie_GetRuntimeClassName, cookie_GetTrustLevel,
    cookie_get_Name, cookie_get_Domain, cookie_get_Path,
    cookie_get_Expires, cookie_put_Expires, cookie_get_HttpOnly, cookie_put_HttpOnly,
    cookie_get_Secure, cookie_put_Secure, cookie_get_Value, cookie_put_Value,
};

DEFINE_IINSPECTABLE( cookie_stringable, IStringable, struct http_cookie, IHttpCookie_iface )

static HRESULT format_expiration( IReference_DateTime *expires, WCHAR *text )
{
    SYSTEMTIME time;
    DateTime date;
    FILETIME file;
    HRESULT hr;

    if (FAILED(hr = IReference_DateTime_get_Value( expires, &date ))) return hr;
    file.dwLowDateTime = date.UniversalTime;
    file.dwHighDateTime = date.UniversalTime >> 32;
    if (!FileTimeToSystemTime( &file, &time ) || time.wYear > 9999) return E_INVALIDARG;
    if (!WinHttpTimeFromSystemTime( &time, text )) return HRESULT_FROM_WIN32( GetLastError() );
    return S_OK;
}

static HRESULT format_cookie( struct http_cookie *impl, HSTRING value, boolean secure, boolean http_only,
                              IReference_DateTime *expires, HSTRING *out )
{
    WCHAR date[WINHTTP_TIME_FORMAT_BUFSIZE / sizeof(WCHAR)], *ptr;
    struct
    {
        const WCHAR *prefix, *text;
        UINT32 length;
    } parts[] =
    {
        { L"", WindowsGetStringRawBuffer( impl->name, NULL ), WindowsGetStringLen( impl->name ) },
        { L"=", WindowsGetStringRawBuffer( value, NULL ), WindowsGetStringLen( value ) },
        { impl->path ? L"; Path=" : L"", WindowsGetStringRawBuffer( impl->path, NULL ),
          WindowsGetStringLen( impl->path ) },
        { L"; Domain=", WindowsGetStringRawBuffer( impl->domain, NULL ), WindowsGetStringLen( impl->domain ) },
        { secure ? L"; Secure" : L"" },
        { http_only ? L"; HttpOnly" : L"" },
        { expires ? L"; Expires=" : L"", date },
    };
    HSTRING_BUFFER buffer;
    UINT64 length = 0;
    unsigned int i;
    HRESULT hr;

    if (expires)
    {
        if (FAILED(hr = format_expiration( expires, date ))) return hr;
        parts[ARRAY_SIZE(parts) - 1].length = wcslen( date );
    }
    for (i = 0; i < ARRAY_SIZE(parts); ++i)
        length += wcslen( parts[i].prefix ) + parts[i].length;
    if (length >= UINT_MAX || length >= PTRDIFF_MAX / sizeof(WCHAR)) return E_OUTOFMEMORY;
    if (FAILED(hr = WindowsPreallocateStringBuffer( length, &ptr, &buffer ))) return hr;
    for (i = 0; i < ARRAY_SIZE(parts); ++i)
    {
        size_t count = wcslen( parts[i].prefix );

        memcpy( ptr, parts[i].prefix, count * sizeof(*ptr) );
        ptr += count;
        if (parts[i].length) memcpy( ptr, parts[i].text, parts[i].length * sizeof(*ptr) );
        ptr += parts[i].length;
    }
    if (FAILED(hr = WindowsPromoteStringBuffer( buffer, out ))) WindowsDeleteStringBuffer( buffer );
    return hr;
}

static HRESULT WINAPI cookie_stringable_ToString( IStringable *iface, HSTRING *out )
{
    struct http_cookie *impl = impl_from_IStringable( iface );
    IReference_DateTime *expires;
    boolean http_only, secure;
    HSTRING value;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;

    /* Read the mutable properties together, then fetch the date value outside the lock. */
    AcquireSRWLockShared( &impl->lock );
    hr = WindowsDuplicateString( impl->value, &value );
    if ((expires = impl->expires)) IReference_DateTime_AddRef( expires );
    http_only = impl->http_only;
    secure = impl->secure;
    ReleaseSRWLockShared( &impl->lock );
    if (SUCCEEDED(hr))
    {
        hr = format_cookie( impl, value, secure, http_only, expires, out );
        WindowsDeleteString( value );
    }
    if (expires) IReference_DateTime_Release( expires );
    return hr;
}

static const IStringableVtbl cookie_stringable_vtbl =
{
    cookie_stringable_QueryInterface, cookie_stringable_AddRef, cookie_stringable_Release,
    cookie_stringable_GetIids, cookie_stringable_GetRuntimeClassName, cookie_stringable_GetTrustLevel,
    cookie_stringable_ToString,
};

struct cookie_factory
{
    IActivationFactory IActivationFactory_iface;
    IHttpCookieFactory IHttpCookieFactory_iface;
    LONG ref;
};

static struct cookie_factory *factory_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct cookie_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct cookie_factory *impl = factory_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IHttpCookieFactory ))
        *out = &impl->IHttpCookieFactory_iface;
    else return E_NOINTERFACE;

    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &factory_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &factory_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    static const IID *const ids[] = {&IID_IActivationFactory, &IID_IHttpCookieFactory};
    return http_copy_iids( ids, ARRAY_SIZE(ids), count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return cookie_GetRuntimeClassName( NULL, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    return cookie_GetTrustLevel( NULL, level );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface, factory_AddRef, factory_Release, factory_GetIids,
    factory_GetRuntimeClassName, factory_GetTrustLevel, factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( constructor, IHttpCookieFactory, struct cookie_factory, IActivationFactory_iface )

BOOL http_cookie_valid_key( HSTRING name, HSTRING domain, HSTRING path )
{
    const WCHAR *text;
    UINT32 i, length;

    text = WindowsGetStringRawBuffer( name, &length );
    if (!length || http_skip_token( text, text + length ) != text + length) return FALSE;
    if (!WindowsGetStringLen( domain )) return FALSE;
    text = WindowsGetStringRawBuffer( path, &length );
    if (length && *text != '/') return FALSE;
    for (i = 0; i < length; ++i)
        if (text[i] == ';') return FALSE;

    return TRUE;
}

HRESULT http_cookie_create( HSTRING name, HSTRING domain, HSTRING path, IHttpCookie **out )
{
    struct http_cookie *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;

    if (!http_cookie_valid_key( name, domain, path )) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpCookie_iface.lpVtbl = &cookie_vtbl;
    impl->IStringable_iface.lpVtbl = &cookie_stringable_vtbl;
    impl->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( name, &impl->name )) ||
        FAILED(hr = WindowsDuplicateString( domain, &impl->domain )) ||
        FAILED(hr = WindowsDuplicateString( path, &impl->path )))
    {
        IHttpCookie_Release( &impl->IHttpCookie_iface );
        return hr;
    }

    *out = &impl->IHttpCookie_iface;
    return S_OK;
}

static HRESULT WINAPI constructor_Create( IHttpCookieFactory *iface, HSTRING name, HSTRING domain, HSTRING path,
                                           IHttpCookie **out )
{
    return http_cookie_create( name, domain, path, out );
}

static const IHttpCookieFactoryVtbl constructor_vtbl =
{
    constructor_QueryInterface, constructor_AddRef, constructor_Release, constructor_GetIids,
    constructor_GetRuntimeClassName, constructor_GetTrustLevel, constructor_Create,
};

static struct cookie_factory singleton = {{&factory_vtbl}, {&constructor_vtbl}, 1};
IActivationFactory *http_cookie_factory = &singleton.IActivationFactory_iface;
