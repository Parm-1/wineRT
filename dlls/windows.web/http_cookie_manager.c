/* Windows.Web.Http.HttpCookieManager
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "http_private.h"
#include "wine/list.h"

struct cookie_manager
{
    IHttpCookieManager IHttpCookieManager_iface;
    LONG ref;
};

/* Managers are per filter. Explicitly set values outlive the filter in this
 * process. Keep this store separate from the WinHTTP session cookie jar. */
struct stored_cookie
{
    struct list entry;
    LONG ref;
    HSTRING name, domain, path, value;
    boolean secure, http_only, has_expiration;
    DateTime expiration;
};

static struct list cookies = LIST_INIT( cookies );
static SRWLOCK cookies_lock = SRWLOCK_INIT;

static void release_cookie( struct stored_cookie *cookie )
{
    if (InterlockedDecrement( &cookie->ref )) return;
    WindowsDeleteString( cookie->name );
    WindowsDeleteString( cookie->domain );
    WindowsDeleteString( cookie->path );
    WindowsDeleteString( cookie->value );
    free( cookie );
}

static const WCHAR *domain_name( HSTRING domain )
{
    const WCHAR *s = WindowsGetStringRawBuffer( domain, NULL );
    return *s == '.' ? s + 1 : s;
}

static HRESULT read_key( IHttpCookie *src, struct stored_cookie *cookie )
{
    const WCHAR *domain;
    HRESULT hr;

    if (FAILED(hr = IHttpCookie_get_Name( src, &cookie->name )) ||
        FAILED(hr = IHttpCookie_get_Domain( src, &cookie->domain )) ||
        FAILED(hr = IHttpCookie_get_Path( src, &cookie->path ))) return hr;

    if (!http_cookie_valid_key( cookie->name, cookie->domain, cookie->path )) return E_INVALIDARG;
    domain = domain_name( cookie->domain );
    if (!*domain || *domain == '.' || wcspbrk( domain, L"/; \t\r\n" ) ||
        wcslen( WindowsGetStringRawBuffer( cookie->domain, NULL ) ) != WindowsGetStringLen( cookie->domain ))
        return E_INVALIDARG;
    if (wcslen( WindowsGetStringRawBuffer( cookie->path, NULL ) ) != WindowsGetStringLen( cookie->path ))
        return E_INVALIDARG;
    return S_OK;
}

static HRESULT set_expiration( IHttpCookie *copy, DateTime date )
{
    const WCHAR *type = RuntimeClass_Windows_Foundation_PropertyValue;
    IReference_DateTime *expires;
    IPropertyValueStatics *factory;
    IInspectable *value;
    HSTRING name;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( type, wcslen(type), &name ))) return hr;
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&factory );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;
    hr = IPropertyValueStatics_CreateDateTime( factory, date, &value );
    IPropertyValueStatics_Release( factory );
    if (FAILED(hr)) return hr;
    hr = IInspectable_QueryInterface( value, &IID_IReference_DateTime, (void **)&expires );
    IInspectable_Release( value );
    if (FAILED(hr)) return hr;
    hr = IHttpCookie_put_Expires( copy, expires );
    IReference_DateTime_Release( expires );
    return hr;
}

static HRESULT read_cookie( IHttpCookie *src, struct stored_cookie *cookie )
{
    IReference_DateTime *expires;
    HRESULT hr;

    if (FAILED(hr = IHttpCookie_get_Value( src, &cookie->value )) ||
        FAILED(hr = IHttpCookie_get_Secure( src, &cookie->secure )) ||
        FAILED(hr = IHttpCookie_get_HttpOnly( src, &cookie->http_only )) ||
        FAILED(hr = IHttpCookie_get_Expires( src, &expires ))) return hr;
    if (expires)
    {
        cookie->has_expiration = TRUE;
        hr = IReference_DateTime_get_Value( expires, &cookie->expiration );
        IReference_DateTime_Release( expires );
    }
    return hr;
}

static LONGLONG current_time(void)
{
    FILETIME time;
    GetSystemTimeAsFileTime( &time );
    return ((LONGLONG)time.dwHighDateTime << 32) | time.dwLowDateTime;
}

static BOOL expired( const struct stored_cookie *cookie, LONGLONG now )
{
    return cookie->has_expiration && cookie->expiration.UniversalTime <= now;
}

static BOOL same_key( const struct stored_cookie *a, const struct stored_cookie *b )
{
    return !wcsicmp( domain_name( a->domain ), domain_name( b->domain ) ) &&
           !wcscmp( WindowsGetStringRawBuffer( a->path, NULL ), WindowsGetStringRawBuffer( b->path, NULL ) ) &&
           !wcscmp( WindowsGetStringRawBuffer( a->name, NULL ), WindowsGetStringRawBuffer( b->name, NULL ) );
}

static HRESULT update_cookie( IHttpCookie *src, boolean *replaced )
{
    struct stored_cookie *cookie, *entry, *next;
    struct list *before = &cookies;
    LONGLONG now;
    HRESULT hr;

    if (!(cookie = calloc( 1, sizeof(*cookie) ))) return E_OUTOFMEMORY;
    cookie->ref = 1;
    if (FAILED(hr = read_key( src, cookie )) || (replaced && FAILED(hr = read_cookie( src, cookie ))))
    {
        release_cookie( cookie );
        return hr;
    }

    AcquireSRWLockExclusive( &cookies_lock );
    now = current_time();
    LIST_FOR_EACH_ENTRY_SAFE( entry, next, &cookies, struct stored_cookie, entry )
    {
        if (expired( entry, now ) || same_key( entry, cookie ))
        {
            if (replaced && !expired( entry, now )) *replaced = TRUE;
            list_remove( &entry->entry );
            release_cookie( entry );
        }
        else if (before == &cookies && WindowsGetStringLen( entry->path ) < WindowsGetStringLen( cookie->path ))
            before = &entry->entry;
    }
    if (replaced && !expired( cookie, now )) list_add_before( before, &cookie->entry );
    else release_cookie( cookie );
    ReleaseSRWLockExclusive( &cookies_lock );
    return S_OK;
}

static BOOL matches_uri( const struct stored_cookie *cookie, const WCHAR *host, size_t host_len,
                         const WCHAR *path, size_t directory_len, BOOL secure )
{
    const WCHAR *domain = domain_name( cookie->domain );
    size_t length = wcslen( domain ), offset;
    UINT32 path_len = WindowsGetStringLen( cookie->path );

    if (cookie->secure && !secure) return FALSE;
    if (length > host_len) return FALSE;
    offset = host_len - length;
    if ((offset && host[offset - 1] != '.') || wcsicmp( host + offset, domain )) return FALSE;

    /* GetCookies compares the cookie path with the directory part of the URI. */
    return path_len <= directory_len && !wcsncmp( path, WindowsGetStringRawBuffer( cookie->path, NULL ), path_len );
}

static HRESULT snapshot_cookie( const struct stored_cookie *cookie, IHttpCookie **out )
{
    HSTRING domain = NULL;
    IHttpCookie *copy;
    HRESULT hr;

    if (WindowsGetStringRawBuffer( cookie->domain, NULL )[0] == '.')
        hr = WindowsSubstring( cookie->domain, 1, &domain );
    else hr = WindowsDuplicateString( cookie->domain, &domain );
    if (FAILED(hr)) return hr;
    hr = http_cookie_create( cookie->name, domain, cookie->path, &copy );
    WindowsDeleteString( domain );
    if (FAILED(hr)) return hr;

    if (FAILED(hr = IHttpCookie_put_Value( copy, cookie->value )) ||
        (cookie->has_expiration && FAILED(hr = set_expiration( copy, cookie->expiration ))) ||
        FAILED(hr = IHttpCookie_put_HttpOnly( copy, cookie->http_only )) ||
        FAILED(hr = IHttpCookie_put_Secure( copy, cookie->secure )))
    {
        IHttpCookie_Release( copy );
        return hr;
    }
    *out = copy;
    return S_OK;
}

static HRESULT get_cookies( const WCHAR *host, const WCHAR *path, BOOL secure, IVectorView_HttpCookie **out )
{
    const WCHAR *slash = wcsrchr( path, '/' );
    size_t directory_len = slash ? slash - path + 1 : 0;
    size_t host_len = wcslen( host );
    struct stored_cookie *entry, *next;
    IHttpCookie **items = NULL;
    struct stored_cookie **matches = NULL;
    UINT32 capacity, count = 0, size = 0;
    HRESULT hr = S_OK;
    LONGLONG now;

    /* Pin immutable records under the lock. Construct the WinRT objects
     * afterwards so activation and COM calls cannot reenter the store. */
    AcquireSRWLockExclusive( &cookies_lock );
    capacity = list_count( &cookies );
    if (capacity && !(matches = calloc( capacity, sizeof(*matches) )))
    {
        ReleaseSRWLockExclusive( &cookies_lock );
        return E_OUTOFMEMORY;
    }
    now = current_time();
    LIST_FOR_EACH_ENTRY_SAFE( entry, next, &cookies, struct stored_cookie, entry )
    {
        if (expired( entry, now ))
        {
            list_remove( &entry->entry );
            release_cookie( entry );
            continue;
        }
        if (!matches_uri( entry, host, host_len, path, directory_len, secure )) continue;
        InterlockedIncrement( &entry->ref );
        matches[count++] = entry;
    }
    ReleaseSRWLockExclusive( &cookies_lock );

    if (count && !(items = calloc( count, sizeof(*items) ))) hr = E_OUTOFMEMORY;
    while (SUCCEEDED(hr) && size < count)
    {
        if (FAILED(hr = snapshot_cookie( matches[size], items + size ))) break;
        ++size;
    }
    while (count) release_cookie( matches[--count] );
    free( matches );
    if (SUCCEEDED(hr)) hr = http_cookie_view_create( items, size, out );
    if (FAILED(hr))
    {
        while (size) IHttpCookie_Release( items[--size] );
        free( items );
    }
    return hr;
}

static struct cookie_manager *impl_from_IHttpCookieManager( IHttpCookieManager *iface )
{
    return CONTAINING_RECORD( iface, struct cookie_manager, IHttpCookieManager_iface );
}

static HRESULT WINAPI manager_QueryInterface( IHttpCookieManager *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IAgileObject ) && !IsEqualGUID( iid, &IID_IHttpCookieManager ))
        return E_NOINTERFACE;
    *out = iface;
    IHttpCookieManager_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI manager_AddRef( IHttpCookieManager *iface )
{
    return InterlockedIncrement( &impl_from_IHttpCookieManager( iface )->ref );
}

static ULONG WINAPI manager_Release( IHttpCookieManager *iface )
{
    struct cookie_manager *impl = impl_from_IHttpCookieManager( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI manager_GetIids( IHttpCookieManager *iface, ULONG *count, IID **iids )
{
    static const IID *const ids[] = {&IID_IHttpCookieManager};
    return http_copy_iids( ids, ARRAY_SIZE(ids), count, iids );
}

static HRESULT WINAPI manager_GetRuntimeClassName( IHttpCookieManager *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( RuntimeClass_Windows_Web_Http_HttpCookieManager,
                                ARRAY_SIZE(RuntimeClass_Windows_Web_Http_HttpCookieManager) - 1, name );
}

static HRESULT WINAPI manager_GetTrustLevel( IHttpCookieManager *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI manager_SetCookieWithThirdParty( IHttpCookieManager *iface, IHttpCookie *cookie,
                                                       boolean third_party, boolean *replaced )
{
    if (!replaced) return E_POINTER;
    *replaced = FALSE;
    if (!cookie) return E_POINTER;
    return update_cookie( cookie, replaced );
}

static HRESULT WINAPI manager_SetCookie( IHttpCookieManager *iface, IHttpCookie *cookie, boolean *replaced )
{
    return manager_SetCookieWithThirdParty( iface, cookie, FALSE, replaced );
}

static HRESULT WINAPI manager_DeleteCookie( IHttpCookieManager *iface, IHttpCookie *cookie )
{
    if (!cookie) return E_INVALIDARG;
    return update_cookie( cookie, NULL );
}

static HRESULT WINAPI manager_GetCookies( IHttpCookieManager *iface, IUriRuntimeClass *uri, IVectorView_HttpCookie **out )
{
    HSTRING scheme = NULL, host = NULL, path = NULL;
    const WCHAR *protocol;
    BOOL secure;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!uri) return E_POINTER;
    if (FAILED(hr = IUriRuntimeClass_get_SchemeName( uri, &scheme )) ||
        FAILED(hr = IUriRuntimeClass_get_Host( uri, &host )) ||
        FAILED(hr = IUriRuntimeClass_get_Path( uri, &path ))) goto done;

    protocol = WindowsGetStringRawBuffer( scheme, NULL );
    secure = !wcsicmp( protocol, L"https" );
    if (!WindowsGetStringLen( host ) || (!secure && wcsicmp( protocol, L"http" ))) hr = E_INVALIDARG;
    else hr = get_cookies( WindowsGetStringRawBuffer( host, NULL ), WindowsGetStringRawBuffer( path, NULL ), secure, out );

done:
    WindowsDeleteString( path );
    WindowsDeleteString( host );
    WindowsDeleteString( scheme );
    return hr;
}

static const IHttpCookieManagerVtbl manager_vtbl =
{
    manager_QueryInterface, manager_AddRef, manager_Release,
    manager_GetIids, manager_GetRuntimeClassName, manager_GetTrustLevel,
    manager_SetCookie, manager_SetCookieWithThirdParty, manager_DeleteCookie, manager_GetCookies,
};

HRESULT http_cookie_manager_create( IHttpCookieManager **out )
{
    struct cookie_manager *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpCookieManager_iface.lpVtbl = &manager_vtbl;
    impl->ref = 1;
    *out = &impl->IHttpCookieManager_iface;
    return S_OK;
}
