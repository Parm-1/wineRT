/*
 * Windows.Web.Http.Headers.HttpRequestHeaderCollection implementation
 *
 * Copyright 2026
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#define WIDL_using_Windows_Storage_Streams
#include "private.h"
#include "http_private.h"
#include <limits.h>

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

static const IID IID_IHttpCacheDirectiveHeaderValueCollection =
    {0x9a586b89, 0xd5d0, 0x4fbe, {0xbd,0x9d,0xb5,0xb3,0x63,0x68,0x11,0xb4}};
static const IID IID_IVector_HttpNameValueHeaderValue =
    {0x2cf800d4, 0x35d0, 0x545c, {0xab,0x82,0xf6,0x79,0x3b,0xe7,0x4c,0xba}};

typedef struct IHttpCacheDirectiveHeaderValueCollection IHttpCacheDirectiveHeaderValueCollection;
typedef struct IHttpCacheDirectiveHeaderValueCollectionVtbl
{
    HRESULT (WINAPI *QueryInterface)( IHttpCacheDirectiveHeaderValueCollection *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( IHttpCacheDirectiveHeaderValueCollection * );
    ULONG (WINAPI *Release)( IHttpCacheDirectiveHeaderValueCollection * );
    HRESULT (WINAPI *GetIids)( IHttpCacheDirectiveHeaderValueCollection *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( IHttpCacheDirectiveHeaderValueCollection *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( IHttpCacheDirectiveHeaderValueCollection *, TrustLevel * );
    HRESULT (WINAPI *get_MaxAge)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable ** );
    HRESULT (WINAPI *put_MaxAge)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable * );
    HRESULT (WINAPI *get_MaxStale)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable ** );
    HRESULT (WINAPI *put_MaxStale)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable * );
    HRESULT (WINAPI *get_MinFresh)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable ** );
    HRESULT (WINAPI *put_MinFresh)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable * );
    HRESULT (WINAPI *get_SharedMaxAge)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable ** );
    HRESULT (WINAPI *put_SharedMaxAge)( IHttpCacheDirectiveHeaderValueCollection *, IInspectable * );
    HRESULT (WINAPI *ParseAdd)( IHttpCacheDirectiveHeaderValueCollection *, HSTRING );
    HRESULT (WINAPI *TryParseAdd)( IHttpCacheDirectiveHeaderValueCollection *, HSTRING, boolean * );
} IHttpCacheDirectiveHeaderValueCollectionVtbl;

struct IHttpCacheDirectiveHeaderValueCollection
{
    const IHttpCacheDirectiveHeaderValueCollectionVtbl *lpVtbl;
};

struct header_entry
{
    HSTRING name;
    HSTRING value;
};

enum header_kind { request_headers, response_headers, content_headers };

struct http_request_headers
{
    IHttpRequestHeaderCollection IHttpRequestHeaderCollection_iface;
    IHttpResponseHeaderCollection IHttpResponseHeaderCollection_iface;
    IHttpContentHeaderCollection IHttpContentHeaderCollection_iface;
    enum header_kind kind;
    IIterable_IKeyValuePair_HSTRING_HSTRING IIterable_IKeyValuePair_HSTRING_HSTRING_iface;
    IMap_HSTRING_HSTRING IMap_HSTRING_HSTRING_iface;
    IMapView_HSTRING_HSTRING IMapView_HSTRING_HSTRING_iface;
    IStringable IStringable_iface;
    IHttpCacheDirectiveHeaderValueCollection IHttpCacheDirectiveHeaderValueCollection_iface;
    IVector_IInspectable IVector_HttpNameValueHeaderValue_iface;
    IStringable cache_IStringable_iface;
    LONG ref;
    SRWLOCK lock;
    struct header_entry *entries;
    UINT32 size;
    UINT32 capacity;
    UINT64 serial;
    IInspectable *authorization;
    IInspectable *date;
    IInspectable *host;
    IInspectable *if_modified_since;
    IInspectable *if_unmodified_since;
    IInspectable *max_forwards;
    IInspectable *proxy_authorization;
    IUriRuntimeClass *referer;
    HSTRING from;
    IHttpNameValueHeaderValue **cache_directives;
    UINT32 cache_size;
    UINT32 cache_capacity;
    IInspectable *max_age;
    IInspectable *max_stale;
    IInspectable *min_fresh;
    IInspectable *shared_max_age;
};

static inline struct http_request_headers *impl_from_IHttpRequestHeaderCollection(
        IHttpRequestHeaderCollection *iface )
{
    return CONTAINING_RECORD( iface, struct http_request_headers, IHttpRequestHeaderCollection_iface );
}

static HRESULT headers_get_class_name( const struct http_request_headers *impl, HSTRING *class_name )
{
    const WCHAR *name = impl->kind == response_headers ? RuntimeClass_Windows_Web_Http_Headers_HttpResponseHeaderCollection :
                        impl->kind == content_headers ? RuntimeClass_Windows_Web_Http_Headers_HttpContentHeaderCollection :
                        RuntimeClass_Windows_Web_Http_Headers_HttpRequestHeaderCollection;
    if (!class_name) return E_POINTER;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI headers_QueryInterface( IHttpRequestHeaderCollection *iface, REFIID iid, void **out )
{
    struct http_request_headers *impl = impl_from_IHttpRequestHeaderCollection( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    if (!out) return E_POINTER;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
    {
        if (impl->kind == response_headers) *out = &impl->IHttpResponseHeaderCollection_iface;
        else if (impl->kind == content_headers) *out = &impl->IHttpContentHeaderCollection_iface;
        else *out = iface;
    }
    else if (impl->kind == request_headers && IsEqualGUID( iid, &IID_IHttpRequestHeaderCollection )) *out = iface;
    else if (impl->kind == response_headers && IsEqualGUID( iid, &IID_IHttpResponseHeaderCollection ))
        *out = &impl->IHttpResponseHeaderCollection_iface;
    else if (impl->kind == content_headers && IsEqualGUID( iid, &IID_IHttpContentHeaderCollection ))
        *out = &impl->IHttpContentHeaderCollection_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING ))
        *out = &impl->IIterable_IKeyValuePair_HSTRING_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IMap_HSTRING_HSTRING ))
        *out = &impl->IMap_HSTRING_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IMapView_HSTRING_HSTRING ))
        *out = &impl->IMapView_HSTRING_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static ULONG WINAPI headers_AddRef( IHttpRequestHeaderCollection *iface )
{
    return InterlockedIncrement( &impl_from_IHttpRequestHeaderCollection( iface )->ref );
}

static void release_inspectable( IInspectable **value )
{
    if (*value) IInspectable_Release( *value );
    *value = NULL;
}

static ULONG WINAPI headers_Release( IHttpRequestHeaderCollection *iface )
{
    struct http_request_headers *impl = impl_from_IHttpRequestHeaderCollection( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->size; ++i)
        {
            WindowsDeleteString( impl->entries[i].name );
            WindowsDeleteString( impl->entries[i].value );
        }
        free( impl->entries );
        release_inspectable( &impl->authorization );
        release_inspectable( &impl->date );
        release_inspectable( &impl->host );
        release_inspectable( &impl->if_modified_since );
        release_inspectable( &impl->if_unmodified_since );
        release_inspectable( &impl->max_forwards );
        release_inspectable( &impl->proxy_authorization );
        if (impl->referer) IUriRuntimeClass_Release( impl->referer );
        WindowsDeleteString( impl->from );
        for (i = 0; i < impl->cache_size; ++i)
            IHttpNameValueHeaderValue_Release( impl->cache_directives[i] );
        free( impl->cache_directives );
        release_inspectable( &impl->max_age );
        release_inspectable( &impl->max_stale );
        release_inspectable( &impl->min_fresh );
        release_inspectable( &impl->shared_max_age );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI headers_GetIids( IHttpRequestHeaderCollection *iface, ULONG *iid_count, IID **iids )
{
    struct http_request_headers *impl = impl_from_IHttpRequestHeaderCollection( iface );
    static const IID supported_iids[] =
    {
        {0xaf40329b, 0xb544, 0x469b, {0x86,0xb9,0xac,0x3d,0x46,0x6f,0xea,0x36}},
        {0xe9bdaaf0, 0xcbf6, 0x5c72, {0xbe,0x90,0x29,0xcb,0xf3,0xa1,0x31,0x9b}},
        {0xf6d1f700, 0x49c2, 0x52ae, {0x81,0x54,0x82,0x6f,0x99,0x08,0x77,0x3c}},
        {0xac7f26f2, 0xfeb7, 0x5b2a, {0x8a,0xc4,0x34,0x5b,0xc6,0x2c,0xae,0xde}},
        {0x96369f54, 0x8eb6, 0x48f0, {0xab,0xce,0xc1,0xb2,0x11,0xe6,0x27,0xc3}},
    };

    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( sizeof(supported_iids) ))) return E_OUTOFMEMORY;
    memcpy( *iids, supported_iids, sizeof(supported_iids) );
    if (impl->kind == response_headers) **iids = IID_IHttpResponseHeaderCollection;
    if (impl->kind == content_headers) **iids = IID_IHttpContentHeaderCollection;
    *iid_count = ARRAY_SIZE( supported_iids );
    return S_OK;
}

static HRESULT WINAPI headers_GetRuntimeClassName( IHttpRequestHeaderCollection *iface, HSTRING *class_name )
{
    return headers_get_class_name( impl_from_IHttpRequestHeaderCollection( iface ), class_name );
}

static HRESULT WINAPI headers_GetTrustLevel( IHttpRequestHeaderCollection *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT return_null_inspectable( IInspectable **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static HRESULT get_inspectable( IInspectable *stored, IInspectable **value )
{
    if (!value) return E_POINTER;
    *value = stored;
    if (*value) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT put_inspectable( IInspectable **stored, IInspectable *value )
{
    if (value) IInspectable_AddRef( value );
    if (*stored) IInspectable_Release( *stored );
    *stored = value;
    return S_OK;
}

#define DEFINE_NULL_GETTER(name) \
    static HRESULT WINAPI headers_get_##name( IHttpRequestHeaderCollection *iface, IInspectable **value ) \
    { return return_null_inspectable( value ); }

DEFINE_NULL_GETTER( Accept )
DEFINE_NULL_GETTER( AcceptEncoding )
DEFINE_NULL_GETTER( AcceptLanguage )
DEFINE_NULL_GETTER( Connection )
DEFINE_NULL_GETTER( Cookie )
DEFINE_NULL_GETTER( Expect )
DEFINE_NULL_GETTER( TransferEncoding )
DEFINE_NULL_GETTER( UserAgent )

static HRESULT WINAPI headers_get_CacheControl( IHttpRequestHeaderCollection *iface, IInspectable **value )
{
    struct http_request_headers *impl = impl_from_IHttpRequestHeaderCollection( iface );

    if (!value) return E_POINTER;
    *value = (IInspectable *)&impl->IHttpCacheDirectiveHeaderValueCollection_iface;
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

#define DEFINE_INSPECTABLE_PROPERTY(name, member) \
    static HRESULT WINAPI headers_get_##name( IHttpRequestHeaderCollection *iface, IInspectable **value ) \
    { return get_inspectable( impl_from_IHttpRequestHeaderCollection( iface )->member, value ); } \
    static HRESULT WINAPI headers_put_##name( IHttpRequestHeaderCollection *iface, IInspectable *value ) \
    { return put_inspectable( &impl_from_IHttpRequestHeaderCollection( iface )->member, value ); }

DEFINE_INSPECTABLE_PROPERTY( Authorization, authorization )
DEFINE_INSPECTABLE_PROPERTY( Date, date )
DEFINE_INSPECTABLE_PROPERTY( Host, host )
DEFINE_INSPECTABLE_PROPERTY( IfModifiedSince, if_modified_since )
DEFINE_INSPECTABLE_PROPERTY( IfUnmodifiedSince, if_unmodified_since )
DEFINE_INSPECTABLE_PROPERTY( MaxForwards, max_forwards )
DEFINE_INSPECTABLE_PROPERTY( ProxyAuthorization, proxy_authorization )

static HRESULT WINAPI headers_get_From( IHttpRequestHeaderCollection *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IHttpRequestHeaderCollection( iface )->from, value );
}

static HRESULT WINAPI headers_put_From( IHttpRequestHeaderCollection *iface, HSTRING value )
{
    struct http_request_headers *impl = impl_from_IHttpRequestHeaderCollection( iface );
    HSTRING copy = NULL;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    WindowsDeleteString( impl->from );
    impl->from = copy;
    return S_OK;
}

static HRESULT WINAPI headers_get_Referer( IHttpRequestHeaderCollection *iface, IUriRuntimeClass **value )
{
    struct http_request_headers *impl = impl_from_IHttpRequestHeaderCollection( iface );
    if (!value) return E_POINTER;
    *value = impl->referer;
    if (*value) IUriRuntimeClass_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI headers_put_Referer( IHttpRequestHeaderCollection *iface, IUriRuntimeClass *value )
{
    struct http_request_headers *impl = impl_from_IHttpRequestHeaderCollection( iface );
    if (value) IUriRuntimeClass_AddRef( value );
    if (impl->referer) IUriRuntimeClass_Release( impl->referer );
    impl->referer = value;
    return S_OK;
}

static int find_entry( struct http_request_headers *impl, HSTRING name )
{
    const WCHAR *needle, *candidate;
    UINT32 needle_len, candidate_len, i;

    needle = WindowsGetStringRawBuffer( name, &needle_len );
    for (i = 0; i < impl->size; ++i)
    {
        candidate = WindowsGetStringRawBuffer( impl->entries[i].name, &candidate_len );
        if (needle_len == candidate_len && CompareStringOrdinal( needle, needle_len, candidate,
                candidate_len, TRUE ) == CSTR_EQUAL)
            return i;
    }
    return -1;
}

static HRESULT set_entry_locked( struct http_request_headers *impl, HSTRING name, HSTRING value, boolean *replaced )
{
    struct header_entry *entries;
    HSTRING name_copy = NULL, value_copy = NULL;
    UINT32 name_len;
    int index;
    HRESULT hr;

    WindowsGetStringRawBuffer( name, &name_len );
    if (!name_len) return E_INVALIDARG;
    if (FAILED(hr = WindowsDuplicateString( name, &name_copy ))) return hr;
    if (FAILED(hr = WindowsDuplicateString( value, &value_copy )))
    {
        WindowsDeleteString( name_copy );
        return hr;
    }

    index = find_entry( impl, name );
    if (index >= 0)
    {
        WindowsDeleteString( impl->entries[index].value );
        impl->entries[index].value = value_copy;
        WindowsDeleteString( name_copy );
        if (replaced) *replaced = TRUE;
    }
    else
    {
        if (impl->size == impl->capacity)
        {
            SIZE_T capacity = impl->capacity;

            if (capacity > UINT_MAX / 2 || capacity > SIZE_MAX / sizeof(*entries) / 2 ||
                !(entries = realloc( impl->entries, (capacity ? capacity * 2 : 8) * sizeof(*entries) )))
            {
                WindowsDeleteString( name_copy );
                WindowsDeleteString( value_copy );
                return E_OUTOFMEMORY;
            }
            impl->entries = entries;
            impl->capacity = capacity ? capacity * 2 : 8;
        }
        impl->entries[impl->size].name = name_copy;
        impl->entries[impl->size].value = value_copy;
        ++impl->size;
        if (replaced) *replaced = FALSE;
    }
    ++impl->serial;
    return S_OK;
}

static HRESULT set_entry( struct http_request_headers *impl, HSTRING name, HSTRING value, boolean *replaced )
{
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = set_entry_locked( impl, name, value, replaced );
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI headers_Append( IHttpRequestHeaderCollection *iface, HSTRING name, HSTRING value )
{
    return set_entry( impl_from_IHttpRequestHeaderCollection( iface ), name, value, NULL );
}

static HRESULT WINAPI headers_TryAppendWithoutValidation( IHttpRequestHeaderCollection *iface,
        HSTRING name, HSTRING value, boolean *result )
{
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = FALSE;
    hr = set_entry( impl_from_IHttpRequestHeaderCollection( iface ), name, value, NULL );
    if (hr == E_INVALIDARG) return S_OK;
    if (SUCCEEDED(hr)) *result = TRUE;
    return hr;
}

static const IHttpRequestHeaderCollectionVtbl headers_vtbl =
{
    headers_QueryInterface, headers_AddRef, headers_Release, headers_GetIids,
    headers_GetRuntimeClassName, headers_GetTrustLevel, headers_get_Accept,
    headers_get_AcceptEncoding, headers_get_AcceptLanguage, headers_get_Authorization,
    headers_put_Authorization, headers_get_CacheControl, headers_get_Connection,
    headers_get_Cookie, headers_get_Date, headers_put_Date, headers_get_Expect,
    headers_get_From, headers_put_From, headers_get_Host, headers_put_Host,
    headers_get_IfModifiedSince, headers_put_IfModifiedSince, headers_get_IfUnmodifiedSince,
    headers_put_IfUnmodifiedSince, headers_get_MaxForwards, headers_put_MaxForwards,
    headers_get_ProxyAuthorization, headers_put_ProxyAuthorization, headers_get_Referer,
    headers_put_Referer, headers_get_TransferEncoding, headers_get_UserAgent,
    headers_Append, headers_TryAppendWithoutValidation,
};

#define DEFINE_HEADERS_TEAROFF(prefix, type, member) \
    static inline struct http_request_headers *impl_from_##type( type *iface ) \
    { return CONTAINING_RECORD( iface, struct http_request_headers, member ); } \
    static HRESULT WINAPI prefix##_QueryInterface( type *iface, REFIID iid, void **out ) \
    { return headers_QueryInterface( &impl_from_##type( iface )->IHttpRequestHeaderCollection_iface, iid, out ); } \
    static ULONG WINAPI prefix##_AddRef( type *iface ) \
    { return headers_AddRef( &impl_from_##type( iface )->IHttpRequestHeaderCollection_iface ); } \
    static ULONG WINAPI prefix##_Release( type *iface ) \
    { return headers_Release( &impl_from_##type( iface )->IHttpRequestHeaderCollection_iface ); } \
    static HRESULT WINAPI prefix##_GetIids( type *iface, ULONG *count, IID **iids ) \
    { return headers_GetIids( &impl_from_##type( iface )->IHttpRequestHeaderCollection_iface, count, iids ); } \
    static HRESULT WINAPI prefix##_GetRuntimeClassName( type *iface, HSTRING *name ) \
    { return headers_get_class_name( impl_from_##type( iface ), name ); } \
    static HRESULT WINAPI prefix##_GetTrustLevel( type *iface, TrustLevel *level ) \
    { if (!level) return E_POINTER; *level = BaseTrust; return S_OK; }

DEFINE_HEADERS_TEAROFF( headers_map, IMap_HSTRING_HSTRING, IMap_HSTRING_HSTRING_iface )

static HRESULT WINAPI headers_map_Lookup( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING *value )
{
    struct http_request_headers *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    int index;
    HRESULT hr = E_BOUNDS;

    if (!value) return E_POINTER;
    *value = NULL;
    AcquireSRWLockShared( &impl->lock );
    if ((index = find_entry( impl, key )) >= 0)
        hr = WindowsDuplicateString( impl->entries[index].value, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI headers_map_get_Size( IMap_HSTRING_HSTRING *iface, UINT32 *size )
{
    struct http_request_headers *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    if (!size) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *size = impl->size;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI headers_map_HasKey( IMap_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    struct http_request_headers *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    if (!found) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *found = find_entry( impl, key ) >= 0;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI headers_map_GetView( IMap_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **view )
{
    struct http_request_headers *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    if (!view) return E_POINTER;
    *view = &impl->IMapView_HSTRING_HSTRING_iface;
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static HRESULT WINAPI headers_map_Insert( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING value,
        boolean *replaced )
{
    if (!replaced) return E_POINTER;
    return set_entry( impl_from_IMap_HSTRING_HSTRING( iface ), key, value, replaced );
}

static HRESULT remove_entry_locked( struct http_request_headers *impl, HSTRING key )
{
    int index;

    if ((index = find_entry( impl, key )) < 0) return E_BOUNDS;
    WindowsDeleteString( impl->entries[index].name );
    WindowsDeleteString( impl->entries[index].value );
    memmove( &impl->entries[index], &impl->entries[index + 1],
            (impl->size - index - 1) * sizeof(*impl->entries) );
    --impl->size;
    ++impl->serial;
    return S_OK;
}

static HRESULT WINAPI headers_map_Remove( IMap_HSTRING_HSTRING *iface, HSTRING key )
{
    struct http_request_headers *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = remove_entry_locked( impl, key );
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI headers_map_Clear( IMap_HSTRING_HSTRING *iface )
{
    struct http_request_headers *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    UINT32 i;

    AcquireSRWLockExclusive( &impl->lock );
    for (i = 0; i < impl->size; ++i)
    {
        WindowsDeleteString( impl->entries[i].name );
        WindowsDeleteString( impl->entries[i].value );
    }
    if (impl->size) ++impl->serial;
    impl->size = 0;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static const IMap_HSTRING_HSTRINGVtbl headers_map_vtbl =
{
    headers_map_QueryInterface, headers_map_AddRef, headers_map_Release, headers_map_GetIids,
    headers_map_GetRuntimeClassName, headers_map_GetTrustLevel, headers_map_Lookup,
    headers_map_get_Size, headers_map_HasKey, headers_map_GetView, headers_map_Insert,
    headers_map_Remove, headers_map_Clear,
};

struct header_pair
{
    IKeyValuePair_HSTRING_HSTRING iface;
    LONG ref;
    struct header_entry entry;
};

struct header_iterator
{
    IIterator_IKeyValuePair_HSTRING_HSTRING iface;
    LONG ref;
    struct http_request_headers *headers;
    UINT64 serial;
    UINT32 index;
};

static void pair_destroy( struct header_pair *pair )
{
    WindowsDeleteString( pair->entry.name );
    WindowsDeleteString( pair->entry.value );
    free( pair );
}

static void iterator_destroy( struct header_iterator *iter )
{
    headers_Release( &iter->headers->IHttpRequestHeaderCollection_iface );
    free( iter );
}

#define DEFINE_HEADER_ENUM_INSPECTABLE(prefix, type, obj) \
    static ULONG WINAPI prefix##_AddRef( type *iface ) \
    { return InterlockedIncrement( &CONTAINING_RECORD( iface, struct obj, iface )->ref ); } \
    static ULONG WINAPI prefix##_Release( type *iface ) \
    { \
        struct obj *impl = CONTAINING_RECORD( iface, struct obj, iface ); \
        ULONG ref = InterlockedDecrement( &impl->ref ); \
        if (!ref) prefix##_destroy( impl ); \
        return ref; \
    } \
    static HRESULT WINAPI prefix##_QueryInterface( type *iface, REFIID iid, void **out ) \
    { \
        if (!out) return E_POINTER; \
        *out = NULL; \
        if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) && \
            !IsEqualGUID( iid, &IID_IAgileObject ) && !IsEqualGUID( iid, &IID_##type )) return E_NOINTERFACE; \
        prefix##_AddRef( iface ); \
        *out = iface; \
        return S_OK; \
    } \
    static HRESULT WINAPI prefix##_GetIids( type *iface, ULONG *count, IID **iids ) \
    { \
        if (!count || !iids) return E_POINTER; \
        *count = 0; \
        if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY; \
        **iids = IID_##type; \
        *count = 1; \
        return S_OK; \
    } \
    static HRESULT WINAPI prefix##_GetRuntimeClassName( type *iface, HSTRING *name ) \
    { \
        if (!name) return E_POINTER; \
        *name = NULL; \
        return S_OK; \
    } \
    static HRESULT WINAPI prefix##_GetTrustLevel( type *iface, TrustLevel *level ) \
    { \
        if (!level) return E_POINTER; \
        *level = BaseTrust; \
        return S_OK; \
    }

DEFINE_HEADER_ENUM_INSPECTABLE( pair, IKeyValuePair_HSTRING_HSTRING, header_pair )
DEFINE_HEADER_ENUM_INSPECTABLE( iterator, IIterator_IKeyValuePair_HSTRING_HSTRING, header_iterator )

static HRESULT WINAPI pair_get_Key( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *out )
{
    struct header_pair *pair = CONTAINING_RECORD( iface, struct header_pair, iface );

    if (!out) return E_POINTER;
    return WindowsDuplicateString( pair->entry.name, out );
}

static HRESULT WINAPI pair_get_Value( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *out )
{
    struct header_pair *pair = CONTAINING_RECORD( iface, struct header_pair, iface );

    if (!out) return E_POINTER;
    return WindowsDuplicateString( pair->entry.value, out );
}

static const IKeyValuePair_HSTRING_HSTRINGVtbl pair_vtbl =
{
    pair_QueryInterface, pair_AddRef, pair_Release, pair_GetIids,
    pair_GetRuntimeClassName, pair_GetTrustLevel, pair_get_Key, pair_get_Value,
};

static HRESULT pair_create( const struct header_entry *entry, IKeyValuePair_HSTRING_HSTRING **out )
{
    struct header_pair *pair;
    HRESULT hr;

    *out = NULL;
    if (!(pair = calloc( 1, sizeof(*pair) ))) return E_OUTOFMEMORY;
    pair->iface.lpVtbl = &pair_vtbl;
    pair->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( entry->name, &pair->entry.name )) ||
        FAILED(hr = WindowsDuplicateString( entry->value, &pair->entry.value )))
    {
        pair_destroy( pair );
        return hr;
    }
    *out = &pair->iface;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_IKeyValuePair_HSTRING_HSTRING *iface,
        IKeyValuePair_HSTRING_HSTRING **out )
{
    struct header_iterator *iter = CONTAINING_RECORD( iface, struct header_iterator, iface );
    struct http_request_headers *headers = iter->headers;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared( &headers->lock );
    if (iter->serial != headers->serial) hr = E_CHANGED_STATE;
    else if (iter->index >= headers->size) hr = E_BOUNDS;
    else hr = pair_create( &headers->entries[iter->index], out );
    ReleaseSRWLockShared( &headers->lock );
    return hr;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *out )
{
    struct header_iterator *iter = CONTAINING_RECORD( iface, struct header_iterator, iface );
    struct http_request_headers *headers = iter->headers;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = FALSE;
    AcquireSRWLockShared( &headers->lock );
    if (iter->serial != headers->serial) hr = E_CHANGED_STATE;
    else *out = iter->index < headers->size;
    ReleaseSRWLockShared( &headers->lock );
    return hr;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *out )
{
    struct header_iterator *iter = CONTAINING_RECORD( iface, struct header_iterator, iface );
    struct http_request_headers *headers = iter->headers;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = FALSE;
    AcquireSRWLockExclusive( &headers->lock );
    if (iter->serial != headers->serial) hr = E_CHANGED_STATE;
    else if (iter->index < headers->size) *out = ++iter->index < headers->size;
    ReleaseSRWLockExclusive( &headers->lock );
    return hr;
}

static HRESULT WINAPI iterator_GetMany( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, UINT32 capacity,
        IKeyValuePair_HSTRING_HSTRING **out, UINT32 *count )
{
    struct header_iterator *iter = CONTAINING_RECORD( iface, struct header_iterator, iface );
    struct http_request_headers *headers = iter->headers;
    UINT32 i, available;
    HRESULT hr = S_OK;

    if (!count) return E_POINTER;
    *count = 0;
    if (capacity && !out) return E_POINTER;
    AcquireSRWLockExclusive( &headers->lock );
    if (iter->serial != headers->serial)
    {
        ReleaseSRWLockExclusive( &headers->lock );
        return E_CHANGED_STATE;
    }

    available = min( capacity, headers->size - iter->index );
    for (i = 0; i < available; ++i)
        if (FAILED(hr = pair_create( &headers->entries[iter->index + i], out + i ))) break;
    if (SUCCEEDED(hr)) iter->index += (*count = i);
    ReleaseSRWLockExclusive( &headers->lock );

    if (FAILED(hr))
        while (i)
        {
            --i;
            IKeyValuePair_HSTRING_HSTRING_Release( out[i] );
            out[i] = NULL;
        }
    return hr;
}

static const IIterator_IKeyValuePair_HSTRING_HSTRINGVtbl iterator_vtbl =
{
    iterator_QueryInterface, iterator_AddRef, iterator_Release, iterator_GetIids,
    iterator_GetRuntimeClassName, iterator_GetTrustLevel, iterator_get_Current,
    iterator_get_HasCurrent, iterator_MoveNext, iterator_GetMany,
};

DEFINE_HEADERS_TEAROFF( headers_iterable, IIterable_IKeyValuePair_HSTRING_HSTRING,
        IIterable_IKeyValuePair_HSTRING_HSTRING_iface )

static HRESULT WINAPI headers_iterable_First( IIterable_IKeyValuePair_HSTRING_HSTRING *iface,
        IIterator_IKeyValuePair_HSTRING_HSTRING **out )
{
    struct http_request_headers *headers = impl_from_IIterable_IKeyValuePair_HSTRING_HSTRING( iface );
    struct header_iterator *iter;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->iface.lpVtbl = &iterator_vtbl;
    iter->ref = 1;
    iter->headers = headers;
    headers_AddRef( &headers->IHttpRequestHeaderCollection_iface );
    AcquireSRWLockShared( &headers->lock );
    iter->serial = headers->serial;
    ReleaseSRWLockShared( &headers->lock );
    *out = &iter->iface;
    return S_OK;
}

static const IIterable_IKeyValuePair_HSTRING_HSTRINGVtbl headers_iterable_vtbl =
{
    headers_iterable_QueryInterface, headers_iterable_AddRef, headers_iterable_Release,
    headers_iterable_GetIids, headers_iterable_GetRuntimeClassName, headers_iterable_GetTrustLevel,
    headers_iterable_First,
};

static inline struct http_request_headers *impl_from_cache(
        IHttpCacheDirectiveHeaderValueCollection *iface )
{
    return CONTAINING_RECORD( iface, struct http_request_headers,
            IHttpCacheDirectiveHeaderValueCollection_iface );
}

static inline struct http_request_headers *impl_from_cache_vector( IVector_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct http_request_headers, IVector_HttpNameValueHeaderValue_iface );
}

static inline struct http_request_headers *impl_from_cache_stringable( IStringable *iface )
{
    return CONTAINING_RECORD( iface, struct http_request_headers, cache_IStringable_iface );
}

static HRESULT cache_get_class_name( HSTRING *value )
{
    static const WCHAR class_name[] =
            L"Windows.Web.Http.Headers.HttpCacheDirectiveHeaderValueCollection";

    if (!value) return E_POINTER;
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, value );
}

static HRESULT cache_query_interface( struct http_request_headers *impl, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IHttpCacheDirectiveHeaderValueCollection ))
        *out = &impl->IHttpCacheDirectiveHeaderValueCollection_iface;
    else if (IsEqualGUID( iid, &IID_IVector_HttpNameValueHeaderValue ))
        *out = &impl->IVector_HttpNameValueHeaderValue_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->cache_IStringable_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static HRESULT cache_get_iids( ULONG *count, IID **iids )
{
    static const IID supported[] =
    {
        {0x9a586b89,0xd5d0,0x4fbe,{0xbd,0x9d,0xb5,0xb3,0x63,0x68,0x11,0xb4}},
        {0x2cf800d4,0x35d0,0x545c,{0xab,0x82,0xf6,0x79,0x3b,0xe7,0x4c,0xba}},
        {0x96369f54,0x8eb6,0x48f0,{0xab,0xce,0xc1,0xb2,0x11,0xe6,0x27,0xc3}},
    };

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( sizeof(supported) ))) return E_OUTOFMEMORY;
    memcpy( *iids, supported, sizeof(supported) );
    *count = ARRAY_SIZE(supported);
    return S_OK;
}

static const WCHAR cache_controlW[] = L"Cache-Control";

static HRESULT cache_build_value_locked( struct http_request_headers *impl, HSTRING *value )
{
    UINT32 i, directive_len, separator;
    SIZE_T len = 0, offset = 0;
    const WCHAR *directive;
    WCHAR *buffer;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    for (i = 0; i < impl->cache_size; ++i)
    {
        WindowsGetStringRawBuffer( http_header_value_text( impl->cache_directives[i] ), &directive_len );
        separator = i ? 2 : 0;
        if (len > UINT_MAX - separator || directive_len > UINT_MAX - len - separator)
            return E_OUTOFMEMORY;
        len += directive_len + separator;
    }
    if (len >= SIZE_MAX / sizeof(*buffer) ||
        !(buffer = malloc( (len + 1) * sizeof(*buffer) ))) return E_OUTOFMEMORY;

    for (i = 0; i < impl->cache_size; ++i)
    {
        directive = WindowsGetStringRawBuffer( http_header_value_text( impl->cache_directives[i] ), &directive_len );
        if (i)
        {
            buffer[offset++] = ',';
            buffer[offset++] = ' ';
        }
        memcpy( buffer + offset, directive, directive_len * sizeof(*buffer) );
        offset += directive_len;
    }
    buffer[offset] = 0;
    hr = WindowsCreateString( buffer, len, value );
    free( buffer );
    return hr;
}

static HRESULT cache_sync_header_locked( struct http_request_headers *impl )
{
    HSTRING_HEADER key_header;
    HSTRING key, value;
    HRESULT hr;

    WindowsCreateStringReference( cache_controlW, ARRAY_SIZE(cache_controlW) - 1, &key_header, &key );
    if (FAILED(hr = cache_build_value_locked( impl, &value ))) return hr;
    hr = set_entry_locked( impl, key, value, NULL );
    WindowsDeleteString( value );
    return hr;
}

static HRESULT WINAPI cache_QueryInterface( IHttpCacheDirectiveHeaderValueCollection *iface,
        REFIID iid, void **out )
{
    return cache_query_interface( impl_from_cache( iface ), iid, out );
}

static ULONG WINAPI cache_AddRef( IHttpCacheDirectiveHeaderValueCollection *iface )
{
    return InterlockedIncrement( &impl_from_cache( iface )->ref );
}

static ULONG WINAPI cache_Release( IHttpCacheDirectiveHeaderValueCollection *iface )
{
    return headers_Release( &impl_from_cache( iface )->IHttpRequestHeaderCollection_iface );
}

static HRESULT WINAPI cache_GetIids( IHttpCacheDirectiveHeaderValueCollection *iface,
        ULONG *count, IID **iids )
{
    return cache_get_iids( count, iids );
}

static HRESULT WINAPI cache_GetRuntimeClassName( IHttpCacheDirectiveHeaderValueCollection *iface,
        HSTRING *value )
{
    return cache_get_class_name( value );
}

static HRESULT WINAPI cache_GetTrustLevel( IHttpCacheDirectiveHeaderValueCollection *iface,
        TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

#define DEFINE_CACHE_PROPERTY(name, member) \
    static HRESULT WINAPI cache_get_##name( IHttpCacheDirectiveHeaderValueCollection *iface, \
            IInspectable **value ) \
    { return get_inspectable( impl_from_cache( iface )->member, value ); } \
    static HRESULT WINAPI cache_put_##name( IHttpCacheDirectiveHeaderValueCollection *iface, \
            IInspectable *value ) \
    { \
        struct http_request_headers *impl = impl_from_cache( iface ); \
        return impl->kind == response_headers ? E_NOTIMPL : put_inspectable( &impl->member, value ); \
    }

DEFINE_CACHE_PROPERTY( MaxAge, max_age )
DEFINE_CACHE_PROPERTY( MaxStale, max_stale )
DEFINE_CACHE_PROPERTY( MinFresh, min_fresh )
DEFINE_CACHE_PROPERTY( SharedMaxAge, shared_max_age )

static HRESULT cache_append_directive( struct http_request_headers *impl, HSTRING input )
{
    IHttpNameValueHeaderValue *entry, **directives;
    SIZE_T capacity;
    HRESULT hr;

    if (FAILED(hr = http_header_value_create( input, &entry ))) return hr;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->cache_size == impl->cache_capacity)
    {
        capacity = impl->cache_capacity;
        if (capacity > UINT_MAX / 2 || capacity > SIZE_MAX / sizeof(*directives) / 2)
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        capacity = capacity ? capacity * 2 : 4;
        if (!(directives = realloc( impl->cache_directives, capacity * sizeof(*directives) )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        impl->cache_directives = directives;
        impl->cache_capacity = capacity;
    }

    /* Keep the append private until the wire header has been updated. */
    impl->cache_directives[impl->cache_size++] = entry;
    if (impl->kind == request_headers && FAILED(hr = cache_sync_header_locked( impl )))
        --impl->cache_size;

done:
    ReleaseSRWLockExclusive( &impl->lock );
    if (FAILED(hr)) IHttpNameValueHeaderValue_Release( entry );
    return hr;
}

static HRESULT WINAPI cache_TryParseAdd( IHttpCacheDirectiveHeaderValueCollection *iface,
        HSTRING input, boolean *result )
{
    struct http_request_headers *impl = impl_from_cache( iface );
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = FALSE;
    if (impl->kind == response_headers) return E_NOTIMPL;
    if (FAILED(hr = cache_append_directive( impl, input ))) return hr == E_INVALIDARG ? S_OK : hr;

    *result = TRUE;
    return S_OK;
}

static HRESULT WINAPI cache_ParseAdd( IHttpCacheDirectiveHeaderValueCollection *iface, HSTRING input )
{
    boolean result;
    HRESULT hr;

    if (FAILED(hr = cache_TryParseAdd( iface, input, &result ))) return hr;
    return result ? S_OK : E_INVALIDARG;
}

static const IHttpCacheDirectiveHeaderValueCollectionVtbl cache_vtbl =
{
    cache_QueryInterface, cache_AddRef, cache_Release, cache_GetIids,
    cache_GetRuntimeClassName, cache_GetTrustLevel,
    cache_get_MaxAge, cache_put_MaxAge, cache_get_MaxStale, cache_put_MaxStale,
    cache_get_MinFresh, cache_put_MinFresh, cache_get_SharedMaxAge, cache_put_SharedMaxAge,
    cache_ParseAdd, cache_TryParseAdd,
};

static HRESULT WINAPI cache_vector_QueryInterface( IVector_IInspectable *iface, REFIID iid, void **out )
{
    return cache_query_interface( impl_from_cache_vector( iface ), iid, out );
}

static ULONG WINAPI cache_vector_AddRef( IVector_IInspectable *iface )
{
    return InterlockedIncrement( &impl_from_cache_vector( iface )->ref );
}

static ULONG WINAPI cache_vector_Release( IVector_IInspectable *iface )
{
    return headers_Release( &impl_from_cache_vector( iface )->IHttpRequestHeaderCollection_iface );
}

static HRESULT WINAPI cache_vector_GetIids( IVector_IInspectable *iface, ULONG *count, IID **iids )
{
    return cache_get_iids( count, iids );
}

static HRESULT WINAPI cache_vector_GetRuntimeClassName( IVector_IInspectable *iface, HSTRING *value )
{
    return cache_get_class_name( value );
}

static HRESULT WINAPI cache_vector_GetTrustLevel( IVector_IInspectable *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cache_vector_GetAt( IVector_IInspectable *iface, UINT32 index,
        IInspectable **value )
{
    struct http_request_headers *impl = impl_from_cache_vector( iface );
    HRESULT hr = E_BOUNDS;

    if (!value) return E_POINTER;
    *value = NULL;
    AcquireSRWLockShared( &impl->lock );
    if (index < impl->cache_size)
    {
        IHttpNameValueHeaderValue_AddRef( impl->cache_directives[index] );
        *value = (IInspectable *)impl->cache_directives[index];
        hr = S_OK;
    }
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI cache_vector_get_Size( IVector_IInspectable *iface, UINT32 *value )
{
    struct http_request_headers *impl = impl_from_cache_vector( iface );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->cache_size;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI cache_vector_GetView( IVector_IInspectable *iface,
        IVectorView_IInspectable **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI cache_vector_IndexOf( IVector_IInspectable *iface, IInspectable *value,
        UINT32 *index, boolean *found )
{
    struct http_request_headers *impl = impl_from_cache_vector( iface );
    IUnknown *identity;
    HRESULT hr;
    UINT32 i;

    if (!index || !found) return E_POINTER;
    *index = 0;
    *found = FALSE;
    if (!value) return S_OK;
    if (FAILED(hr = IInspectable_QueryInterface( value, &IID_IUnknown, (void **)&identity ))) return hr;
    AcquireSRWLockShared( &impl->lock );
    for (i = 0; i < impl->cache_size; ++i)
    {
        if ((IUnknown *)impl->cache_directives[i] != identity) continue;
        *index = i;
        *found = TRUE;
        break;
    }
    ReleaseSRWLockShared( &impl->lock );
    IUnknown_Release( identity );
    return S_OK;
}

static HRESULT WINAPI cache_vector_SetAt( IVector_IInspectable *iface, UINT32 index,
        IInspectable *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI cache_vector_InsertAt( IVector_IInspectable *iface, UINT32 index,
        IInspectable *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI cache_vector_RemoveAt( IVector_IInspectable *iface, UINT32 index )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI cache_vector_Append( IVector_IInspectable *iface, IInspectable *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI cache_vector_RemoveAtEnd( IVector_IInspectable *iface )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI cache_vector_Clear( IVector_IInspectable *iface )
{
    struct http_request_headers *impl = impl_from_cache_vector( iface );
    IHttpNameValueHeaderValue **directives;
    HSTRING_HEADER key_header;
    HSTRING key;
    UINT32 size, i;

    if (impl->kind == response_headers) return E_NOTIMPL;
    WindowsCreateStringReference( cache_controlW, ARRAY_SIZE(cache_controlW) - 1, &key_header, &key );
    AcquireSRWLockExclusive( &impl->lock );
    remove_entry_locked( impl, key );
    directives = impl->cache_directives;
    size = impl->cache_size;
    impl->cache_directives = NULL;
    impl->cache_size = impl->cache_capacity = 0;
    ReleaseSRWLockExclusive( &impl->lock );
    for (i = 0; i < size; ++i) IHttpNameValueHeaderValue_Release( directives[i] );
    free( directives );
    return S_OK;
}

static HRESULT WINAPI cache_vector_GetMany( IVector_IInspectable *iface, UINT32 start,
        UINT32 capacity, IInspectable **items, UINT32 *count )
{
    struct http_request_headers *impl = impl_from_cache_vector( iface );
    HRESULT hr = S_OK;
    UINT32 i;

    if (!count) return E_POINTER;
    *count = 0;
    if (capacity && !items) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if (start > impl->cache_size) hr = E_BOUNDS;
    else
    {
        *count = min( capacity, impl->cache_size - start );
        for (i = 0; i < *count; ++i)
        {
            IHttpNameValueHeaderValue_AddRef( impl->cache_directives[start + i] );
            items[i] = (IInspectable *)impl->cache_directives[start + i];
        }
    }
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI cache_vector_ReplaceAll( IVector_IInspectable *iface, UINT32 count,
        IInspectable **items )
{
    if (count) return E_NOTIMPL;
    return cache_vector_Clear( iface );
}

static const IVector_IInspectableVtbl cache_vector_vtbl =
{
    cache_vector_QueryInterface, cache_vector_AddRef, cache_vector_Release,
    cache_vector_GetIids, cache_vector_GetRuntimeClassName, cache_vector_GetTrustLevel,
    cache_vector_GetAt, cache_vector_get_Size, cache_vector_GetView, cache_vector_IndexOf,
    cache_vector_SetAt, cache_vector_InsertAt, cache_vector_RemoveAt, cache_vector_Append,
    cache_vector_RemoveAtEnd, cache_vector_Clear, cache_vector_GetMany, cache_vector_ReplaceAll,
};

static HRESULT WINAPI cache_stringable_QueryInterface( IStringable *iface, REFIID iid, void **out )
{
    return cache_query_interface( impl_from_cache_stringable( iface ), iid, out );
}

static ULONG WINAPI cache_stringable_AddRef( IStringable *iface )
{
    return InterlockedIncrement( &impl_from_cache_stringable( iface )->ref );
}

static ULONG WINAPI cache_stringable_Release( IStringable *iface )
{
    return headers_Release( &impl_from_cache_stringable( iface )->IHttpRequestHeaderCollection_iface );
}

static HRESULT WINAPI cache_stringable_GetIids( IStringable *iface, ULONG *count, IID **iids )
{
    return cache_get_iids( count, iids );
}

static HRESULT WINAPI cache_stringable_GetRuntimeClassName( IStringable *iface, HSTRING *value )
{
    return cache_get_class_name( value );
}

static HRESULT WINAPI cache_stringable_GetTrustLevel( IStringable *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cache_stringable_ToString( IStringable *iface, HSTRING *value )
{
    struct http_request_headers *impl = impl_from_cache_stringable( iface );
    HRESULT hr;

    AcquireSRWLockShared( &impl->lock );
    hr = cache_build_value_locked( impl, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static const IStringableVtbl cache_stringable_vtbl =
{
    cache_stringable_QueryInterface, cache_stringable_AddRef, cache_stringable_Release,
    cache_stringable_GetIids, cache_stringable_GetRuntimeClassName,
    cache_stringable_GetTrustLevel, cache_stringable_ToString,
};

DEFINE_HEADERS_TEAROFF( headers_view, IMapView_HSTRING_HSTRING, IMapView_HSTRING_HSTRING_iface )

static HRESULT WINAPI headers_view_Lookup( IMapView_HSTRING_HSTRING *iface, HSTRING key, HSTRING *value )
{
    return headers_map_Lookup( &impl_from_IMapView_HSTRING_HSTRING( iface )->IMap_HSTRING_HSTRING_iface,
            key, value );
}

static HRESULT WINAPI headers_view_get_Size( IMapView_HSTRING_HSTRING *iface, UINT32 *size )
{
    return headers_map_get_Size( &impl_from_IMapView_HSTRING_HSTRING( iface )->IMap_HSTRING_HSTRING_iface,
            size );
}

static HRESULT WINAPI headers_view_HasKey( IMapView_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    return headers_map_HasKey( &impl_from_IMapView_HSTRING_HSTRING( iface )->IMap_HSTRING_HSTRING_iface,
            key, found );
}

static HRESULT WINAPI headers_view_Split( IMapView_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **first,
        IMapView_HSTRING_HSTRING **second )
{
    if (!first || !second) return E_POINTER;
    *first = NULL;
    *second = NULL;
    return S_OK;
}

static const IMapView_HSTRING_HSTRINGVtbl headers_view_vtbl =
{
    headers_view_QueryInterface, headers_view_AddRef, headers_view_Release, headers_view_GetIids,
    headers_view_GetRuntimeClassName, headers_view_GetTrustLevel, headers_view_Lookup,
    headers_view_get_Size, headers_view_HasKey, headers_view_Split,
};

DEFINE_HEADERS_TEAROFF( headers_stringable, IStringable, IStringable_iface )

static HRESULT WINAPI headers_stringable_ToString( IStringable *iface, HSTRING *value )
{
    return headers_get_class_name( impl_from_IStringable( iface ), value );
}

static const IStringableVtbl headers_stringable_vtbl =
{
    headers_stringable_QueryInterface, headers_stringable_AddRef, headers_stringable_Release,
    headers_stringable_GetIids, headers_stringable_GetRuntimeClassName,
    headers_stringable_GetTrustLevel, headers_stringable_ToString,
};

DEFINE_HEADERS_TEAROFF( response_header, IHttpResponseHeaderCollection, IHttpResponseHeaderCollection_iface )
DEFINE_HEADERS_TEAROFF( content_header, IHttpContentHeaderCollection, IHttpContentHeaderCollection_iface )

#define DEFINE_HEADER_ACCESS(prefix, type) \
    static HRESULT WINAPI prefix##_Append( type *iface, HSTRING name, HSTRING value ) \
    { return set_entry( impl_from_##type( iface ), name, value, NULL ); } \
    static HRESULT WINAPI prefix##_TryAppendWithoutValidation( type *iface, HSTRING name, HSTRING value, boolean *out ) \
    { return headers_TryAppendWithoutValidation( &impl_from_##type( iface )->IHttpRequestHeaderCollection_iface, name, value, out ); }

DEFINE_HEADER_ACCESS( response_header, IHttpResponseHeaderCollection )
DEFINE_HEADER_ACCESS( content_header, IHttpContentHeaderCollection )

#define UNSUPPORTED_HEADER_GET(prefix, type, name, value_type) \
    static HRESULT WINAPI prefix##_get_##name( type *iface, value_type **out ) \
    { if (!out) return E_POINTER; *out = NULL; return E_NOTIMPL; }
#define UNSUPPORTED_HEADER_PUT(prefix, type, name, value_type) \
    static HRESULT WINAPI prefix##_put_##name( type *iface, value_type *value ) { return E_NOTIMPL; }
#define UNSUPPORTED_RESPONSE_GET(name, value) UNSUPPORTED_HEADER_GET( response_header, IHttpResponseHeaderCollection, name, value )
#define UNSUPPORTED_RESPONSE_PUT(name, value) UNSUPPORTED_HEADER_PUT( response_header, IHttpResponseHeaderCollection, name, value )
#define UNSUPPORTED_CONTENT_GET(name, value) UNSUPPORTED_HEADER_GET( content_header, IHttpContentHeaderCollection, name, value )
#define UNSUPPORTED_CONTENT_PUT(name, value) UNSUPPORTED_HEADER_PUT( content_header, IHttpContentHeaderCollection, name, value )

UNSUPPORTED_RESPONSE_GET( Age, IInspectable )
UNSUPPORTED_RESPONSE_PUT( Age, IInspectable )
UNSUPPORTED_RESPONSE_GET( Allow, IInspectable )
UNSUPPORTED_RESPONSE_GET( Connection, IInspectable )
UNSUPPORTED_RESPONSE_GET( Date, IInspectable )
UNSUPPORTED_RESPONSE_PUT( Date, IInspectable )
UNSUPPORTED_RESPONSE_GET( Location, IUriRuntimeClass )
UNSUPPORTED_RESPONSE_PUT( Location, IUriRuntimeClass )
UNSUPPORTED_RESPONSE_GET( ProxyAuthenticate, IInspectable )
UNSUPPORTED_RESPONSE_GET( RetryAfter, IInspectable )
UNSUPPORTED_RESPONSE_PUT( RetryAfter, IInspectable )
UNSUPPORTED_RESPONSE_GET( TransferEncoding, IInspectable )
UNSUPPORTED_RESPONSE_GET( WwwAuthenticate, IInspectable )
UNSUPPORTED_CONTENT_GET( ContentDisposition, IInspectable )
UNSUPPORTED_CONTENT_PUT( ContentDisposition, IInspectable )
UNSUPPORTED_CONTENT_GET( ContentEncoding, IInspectable )
UNSUPPORTED_CONTENT_GET( ContentLanguage, IInspectable )
UNSUPPORTED_CONTENT_GET( ContentLength, IReference_UINT64 )
UNSUPPORTED_CONTENT_PUT( ContentLength, IReference_UINT64 )
UNSUPPORTED_CONTENT_GET( ContentLocation, IUriRuntimeClass )
UNSUPPORTED_CONTENT_PUT( ContentLocation, IUriRuntimeClass )
UNSUPPORTED_CONTENT_GET( ContentMD5, IBuffer )
UNSUPPORTED_CONTENT_PUT( ContentMD5, IBuffer )
UNSUPPORTED_CONTENT_GET( ContentRange, IInspectable )
UNSUPPORTED_CONTENT_PUT( ContentRange, IInspectable )
UNSUPPORTED_CONTENT_PUT( ContentType, IHttpMediaTypeHeaderValue )
UNSUPPORTED_CONTENT_GET( Expires, IInspectable )
UNSUPPORTED_CONTENT_PUT( Expires, IInspectable )
UNSUPPORTED_CONTENT_GET( LastModified, IInspectable )
UNSUPPORTED_CONTENT_PUT( LastModified, IInspectable )

static struct http_request_headers *headers_create( enum header_kind kind );

static BOOL cache_ows( WCHAR ch )
{
    return ch == ' ' || ch == '\t';
}

static BOOL cache_parse_max_age( const WCHAR *start, const WCHAR *end, TimeSpan *span )
{
    static const WCHAR name[] = L"max-age";
    static const LONGLONG ticks_per_sec = 10000000;
    const LONGLONG max_seconds = LLONG_MAX / ticks_per_sec;
    LONGLONG seconds = 0;

    if (end - start <= ARRAY_SIZE(name) - 1 || wcsnicmp( start, name, ARRAY_SIZE(name) - 1 )) return FALSE;
    start += ARRAY_SIZE(name) - 1;
    while (start < end && cache_ows( *start )) ++start;
    if (start == end || *start++ != '=') return FALSE;
    while (start < end && cache_ows( *start )) ++start;
    if (start < end && *start == '"')
    {
        if (end[-1] != '"') return FALSE;
        ++start;
        --end;
    }
    if (start >= end) return FALSE;

    while (start < end)
    {
        int digit = *start++ - '0';
        if (digit < 0 || digit > 9 || seconds > (max_seconds - digit) / 10) return FALSE;
        seconds = seconds * 10 + digit;
    }
    span->Duration = seconds * ticks_per_sec;
    return TRUE;
}

static HRESULT cache_box_timespan( TimeSpan span, IInspectable **out )
{
    static const WCHAR class_name[] = L"Windows.Foundation.PropertyValue";
    IPropertyValueStatics *factory;
    IInspectable *property = NULL;
    HSTRING_HEADER ref;
    HSTRING name;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateStringReference( class_name, ARRAY_SIZE(class_name) - 1, &ref, &name ))) return hr;
    if (FAILED(hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&factory ))) return hr;
    hr = IPropertyValueStatics_CreateTimeSpan( factory, span, &property );
    IPropertyValueStatics_Release( factory );
    if (SUCCEEDED(hr)) hr = IInspectable_QueryInterface( property, &IID_IReference_TimeSpan, (void **)out );
    if (property) IInspectable_Release( property );
    return hr;
}

static HRESULT cache_parse_response( struct http_request_headers *snapshot, HSTRING raw )
{
    const WCHAR *p, *end, *start, *last;
    UINT32 length;
    HSTRING directive;
    HRESULT hr;
    BOOL quote;
    TimeSpan span;

    p = WindowsGetStringRawBuffer( raw, &length );
    end = p + length;
    while (p < end)
    {
        while (p < end && (cache_ows( *p ) || *p == ',')) ++p;
        if (p == end) break;
        start = p;
        quote = FALSE;
        for (; p < end && (*p != ',' || quote); ++p)
        {
            if (*p == '"' && !quote) quote = TRUE;
            else if (quote && *p == '"') quote = FALSE;
            else if (quote && *p == '\\')
            {
                if (++p == end) break;
            }
            if ((*p < ' ' && !cache_ows( *p )) || *p == 0x7f) return S_OK;
        }
        if (quote) break;
        last = p;
        while (last > start && cache_ows( last[-1] )) --last;
        if (FAILED(hr = WindowsCreateString( start, last - start, &directive ))) return hr;
        hr = cache_append_directive( snapshot, directive );
        WindowsDeleteString( directive );
        if (FAILED(hr) && hr != E_INVALIDARG) return hr;
        if (!snapshot->max_age && cache_parse_max_age( start, last, &span ) &&
            FAILED(hr = cache_box_timespan( span, &snapshot->max_age ))) return hr;
    }
    return S_OK;
}

static HRESULT WINAPI response_header_get_CacheControl( IHttpResponseHeaderCollection *iface, IInspectable **out )
{
    struct http_request_headers *impl = impl_from_IHttpResponseHeaderCollection( iface ), *snapshot;
    HSTRING_HEADER key_ref;
    HSTRING key, raw = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    WindowsCreateStringReference( L"Cache-Control", 13, &key_ref, &key );
    hr = headers_map_Lookup( &impl->IMap_HSTRING_HSTRING_iface, key, &raw );
    if (FAILED(hr) && hr != E_BOUNDS) return hr;
    if (!(snapshot = headers_create( response_headers )))
    {
        WindowsDeleteString( raw );
        return E_OUTOFMEMORY;
    }

    /* The caller's projection survives subsequent replacement of the raw response header. */
    hr = cache_parse_response( snapshot, raw );
    WindowsDeleteString( raw );
    if (SUCCEEDED(hr)) *out = (IInspectable *)&snapshot->IHttpCacheDirectiveHeaderValueCollection_iface;
    else headers_Release( &snapshot->IHttpRequestHeaderCollection_iface );
    return hr;
}

static HRESULT WINAPI content_header_get_ContentType( IHttpContentHeaderCollection *iface,
        IHttpMediaTypeHeaderValue **out )
{
    struct http_request_headers *impl = impl_from_IHttpContentHeaderCollection( iface );
    HSTRING_HEADER key_ref;
    HSTRING key, raw = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    WindowsCreateStringReference( L"Content-Type", 12, &key_ref, &key );
    hr = headers_map_Lookup( &impl->IMap_HSTRING_HSTRING_iface, key, &raw );
    if (hr == E_BOUNDS) return S_OK;
    if (FAILED(hr)) return hr;

    /* Parse a snapshot, leaving both the raw entry and existing typed values alone. */
    hr = http_media_type_parse( raw, out );
    WindowsDeleteString( raw );
    return hr == E_INVALIDARG ? S_OK : hr;
}

static const IHttpResponseHeaderCollectionVtbl response_header_vtbl =
{
    response_header_QueryInterface, response_header_AddRef, response_header_Release,
    response_header_GetIids, response_header_GetRuntimeClassName, response_header_GetTrustLevel,
    response_header_get_Age, response_header_put_Age, response_header_get_Allow, response_header_get_CacheControl,
    response_header_get_Connection, response_header_get_Date, response_header_put_Date, response_header_get_Location,
    response_header_put_Location, response_header_get_ProxyAuthenticate, response_header_get_RetryAfter,
    response_header_put_RetryAfter, response_header_get_TransferEncoding, response_header_get_WwwAuthenticate,
    response_header_Append, response_header_TryAppendWithoutValidation,
};

static const IHttpContentHeaderCollectionVtbl content_header_vtbl =
{
    content_header_QueryInterface, content_header_AddRef, content_header_Release,
    content_header_GetIids, content_header_GetRuntimeClassName, content_header_GetTrustLevel,
    content_header_get_ContentDisposition, content_header_put_ContentDisposition, content_header_get_ContentEncoding,
    content_header_get_ContentLanguage, content_header_get_ContentLength, content_header_put_ContentLength,
    content_header_get_ContentLocation, content_header_put_ContentLocation, content_header_get_ContentMD5,
    content_header_put_ContentMD5, content_header_get_ContentRange, content_header_put_ContentRange,
    content_header_get_ContentType, content_header_put_ContentType, content_header_get_Expires,
    content_header_put_Expires, content_header_get_LastModified, content_header_put_LastModified,
    content_header_Append, content_header_TryAppendWithoutValidation,
};

static struct http_request_headers *headers_create( enum header_kind kind )
{
    struct http_request_headers *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->kind = kind;
    impl->IHttpRequestHeaderCollection_iface.lpVtbl = &headers_vtbl;
    impl->IHttpResponseHeaderCollection_iface.lpVtbl = &response_header_vtbl;
    impl->IHttpContentHeaderCollection_iface.lpVtbl = &content_header_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_HSTRING_iface.lpVtbl = &headers_iterable_vtbl;
    impl->IMap_HSTRING_HSTRING_iface.lpVtbl = &headers_map_vtbl;
    impl->IMapView_HSTRING_HSTRING_iface.lpVtbl = &headers_view_vtbl;
    impl->IStringable_iface.lpVtbl = &headers_stringable_vtbl;
    impl->IHttpCacheDirectiveHeaderValueCollection_iface.lpVtbl = &cache_vtbl;
    impl->IVector_HttpNameValueHeaderValue_iface.lpVtbl = &cache_vector_vtbl;
    impl->cache_IStringable_iface.lpVtbl = &cache_stringable_vtbl;
    impl->lock = (SRWLOCK)SRWLOCK_INIT;
    impl->ref = 1;
    return impl;
}

HRESULT http_request_headers_create( IHttpRequestHeaderCollection **value )
{
    struct http_request_headers *impl;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!(impl = headers_create( request_headers ))) return E_OUTOFMEMORY;
    *value = &impl->IHttpRequestHeaderCollection_iface;
    return S_OK;
}

HRESULT http_content_headers_create( IHttpContentHeaderCollection **out )
{
    struct http_request_headers *impl;

    *out = NULL;
    if (!(impl = headers_create( content_headers ))) return E_OUTOFMEMORY;
    *out = &impl->IHttpContentHeaderCollection_iface;
    return S_OK;
}

static HRESULT import_headers( const WCHAR *raw, BOOL decompressed,
                               struct http_request_headers *general, struct http_request_headers *content )
{
    const WCHAR *p, *end, *colon, *value, *last;
    struct http_request_headers *target;
    HSTRING name, str, combined, sep, prefix;
    HSTRING_HEADER sep_ref;
    HRESULT hr = S_OK;
    int existing;

    if (!raw || !(p = wcsstr( raw, L"\r\n" ))) return E_UNEXPECTED;
    WindowsCreateStringReference( L", ", 2, &sep_ref, &sep );
    for (p += 2; *p; p = end + 2)
    {
        if (!(end = wcsstr( p, L"\r\n" ))) return E_UNEXPECTED;
        if (end == p) break;
        for (colon = p; colon < end && *colon != ':'; ++colon);
        if (colon == p || colon == end) return E_UNEXPECTED;
        if (decompressed && ((colon - p == 14 && !wcsnicmp( p, L"Content-Length", 14 )) ||
                             (colon - p == 16 && !wcsnicmp( p, L"Content-Encoding", 16 )))) continue;
        value = colon + 1;
        last = end;
        while (value < last && (*value == ' ' || *value == '\t')) ++value;
        while (value < last && (last[-1] == ' ' || last[-1] == '\t')) --last;
        target = (colon - p > 8 && !wcsnicmp( p, L"Content-", 8 )) ||
                 (colon - p == 7 && !wcsnicmp( p, L"Expires", 7 )) ||
                 (colon - p == 13 && !wcsnicmp( p, L"Last-Modified", 13 )) ? content : general;
        name = str = combined = prefix = NULL;
        if (SUCCEEDED(hr = WindowsCreateString( p, colon - p, &name )) &&
            SUCCEEDED(hr = WindowsCreateString( value, last - value, &str )))
        {
            if ((existing = find_entry( target, name )) >= 0)
            {
                if (SUCCEEDED(hr = WindowsConcatString( target->entries[existing].value, sep, &prefix )) &&
                    SUCCEEDED(hr = WindowsConcatString( prefix, str, &combined )))
                    hr = set_entry( target, name, combined, NULL );
            }
            else hr = set_entry( target, name, str, NULL );
        }
        WindowsDeleteString( prefix );
        WindowsDeleteString( combined );
        WindowsDeleteString( str );
        WindowsDeleteString( name );
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

HRESULT http_response_headers_create_empty( IHttpResponseHeaderCollection **out )
{
    struct http_request_headers *impl;

    if (!(impl = headers_create( response_headers ))) return E_OUTOFMEMORY;
    *out = &impl->IHttpResponseHeaderCollection_iface;
    return S_OK;
}

HRESULT http_enum_headers( IUnknown *headers, HRESULT (*callback)(void *, HSTRING, HSTRING), void *context )
{
    IIterable_IKeyValuePair_HSTRING_HSTRING *iterable;
    IIterator_IKeyValuePair_HSTRING_HSTRING *iter = NULL;
    boolean current;
    HRESULT hr;

    if (!headers) return E_UNEXPECTED;
    if (FAILED(hr = IUnknown_QueryInterface( headers, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING,
                                            (void **)&iterable ))) return hr;
    hr = IIterable_IKeyValuePair_HSTRING_HSTRING_First( iterable, &iter );
    IIterable_IKeyValuePair_HSTRING_HSTRING_Release( iterable );
    if (FAILED(hr)) return hr;
    if (!iter) return E_UNEXPECTED;

    hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( iter, &current );
    while (SUCCEEDED(hr) && current)
    {
        IKeyValuePair_HSTRING_HSTRING *pair = NULL;
        HSTRING name = NULL, value = NULL;

        if (SUCCEEDED(hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( iter, &pair )))
        {
            if (!pair) hr = E_UNEXPECTED;
            else if (SUCCEEDED(hr = IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &name )) &&
                     SUCCEEDED(hr = IKeyValuePair_HSTRING_HSTRING_get_Value( pair, &value )))
                hr = callback( context, name, value );
        }
        WindowsDeleteString( value );
        WindowsDeleteString( name );
        if (pair) IKeyValuePair_HSTRING_HSTRING_Release( pair );
        if (SUCCEEDED(hr)) hr = IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( iter, &current );
    }
    IIterator_IKeyValuePair_HSTRING_HSTRING_Release( iter );
    return hr;
}

HRESULT http_response_headers_create( const WCHAR *raw, BOOL decompressed, IHttpResponseHeaderCollection **headers,
                                      IHttpContentHeaderCollection **body_headers )
{
    struct http_request_headers *general = headers_create( response_headers ), *content = headers_create( content_headers );
    HRESULT hr = E_OUTOFMEMORY;

    *headers = NULL;
    *body_headers = NULL;
    if (general && content && SUCCEEDED(hr = import_headers( raw, decompressed, general, content )))
    {
        *headers = &general->IHttpResponseHeaderCollection_iface;
        *body_headers = &content->IHttpContentHeaderCollection_iface;
        return S_OK;
    }
    if (general) headers_Release( &general->IHttpRequestHeaderCollection_iface );
    if (content) headers_Release( &content->IHttpRequestHeaderCollection_iface );
    return hr;
}
