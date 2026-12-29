/* Windows.Web.Http implementation
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef __WINE_WINDOWS_WEB_HTTP_PRIVATE_H
#define __WINE_WINDOWS_WEB_HTTP_PRIVATE_H

#include "private.h"

#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Filters
#define WIDL_using_Windows_Web_Http_Headers
#define WIDL_using_Windows_Networking_Sockets
#define WIDL_using_Windows_Security_Cryptography_Certificates
#include "windows.web.http.h"

extern IActivationFactory *http_buffer_content_factory;
extern IActivationFactory *http_client_factory;
extern IActivationFactory *http_cookie_factory;
extern IActivationFactory *http_method_factory;
extern IActivationFactory *http_request_message_factory;
extern IActivationFactory *http_response_message_factory;
extern IActivationFactory *http_stream_content_factory;

HRESULT http_base_protocol_filter_create( IHttpBaseProtocolFilter **out );
HRESULT http_cache_control_create( IHttpCacheControl **out );
HRESULT http_cookie_manager_create( IHttpCookieManager **out );
BOOL http_cookie_valid_key( HSTRING name, HSTRING domain, HSTRING path );
HRESULT http_cookie_create( HSTRING name, HSTRING domain, HSTRING path, IHttpCookie **out );
HRESULT http_cookie_view_create( IHttpCookie **items, UINT32 size, IVectorView_HttpCookie **out );
HRESULT http_method_create( HSTRING method, IHttpMethod **out );
HRESULT http_request_headers_create( IHttpRequestHeaderCollection **out );
HRESULT http_content_headers_create( IHttpContentHeaderCollection **out );
HRESULT http_header_value_create( HSTRING text, IHttpNameValueHeaderValue **out );
HSTRING http_header_value_text( IHttpNameValueHeaderValue *value );
HRESULT http_media_type_parse( HSTRING text, IHttpMediaTypeHeaderValue **out );
HRESULT http_response_headers_create_empty( IHttpResponseHeaderCollection **out );
HRESULT http_enum_headers( IUnknown *headers, HRESULT (*callback)(void *, HSTRING, HSTRING), void *context );
HRESULT http_response_headers_create( const WCHAR *raw, BOOL decompressed, IHttpResponseHeaderCollection **headers,
                                      IHttpContentHeaderCollection **content );
HRESULT http_try_send( IHttpFilter *filter, IHttpRequestMessage *request, BOOL headers_only,
        IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **out );

typedef IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress http_response_op;
HRESULT http_filter_send( IHttpFilter *filter, IHttpRequestMessage *request, BOOL headers_only, http_response_op **out );

struct http_async_result
{
    union
    {
        IUnknown *object;
        IHttpResponseMessage *response;
        __x_ABI_CWindows_CStorage_CStreams_CIBuffer *buffer;
    };
    HSTRING string;
    UINT64 size;
};
typedef HRESULT (*http_async_work)( void *context, HANDLE cancel, struct http_async_result *out );
HRESULT http_async_response( http_async_work work, void *context, void (*destroy)(void *), http_response_op **out );
HRESULT http_async_read_buffer( http_async_work work, void *context, void (*destroy)(void *),
                                IAsyncOperationWithProgress_IBuffer_UINT64 **out );
HRESULT http_async_read_string( http_async_work work, void *context, void (*destroy)(void *),
                                IAsyncOperationWithProgress_HSTRING_UINT64 **out );
HRESULT http_async_read_size( http_async_work work, void *context, void (*destroy)(void *),
                              IAsyncOperationWithProgress_UINT64_UINT64 **out );
HRESULT http_async_buffer( __x_ABI_CWindows_CStorage_CStreams_CIBuffer *buffer,
                           IAsyncOperationWithProgress_IBuffer_UINT64 **out );
HRESULT http_async_input( __x_ABI_CWindows_CStorage_CStreams_CIInputStream *stream,
                          IAsyncOperationWithProgress_IInputStream_UINT64 **out );
HRESULT http_async_input_read( http_async_work work, void *context, void (*destroy)(void *),
                               IAsyncOperationWithProgress_IBuffer_UINT32 **out );
HRESULT http_input_stream_create( IHttpContent *content, IAsyncOperationWithProgress_IInputStream_UINT64 **out );
HRESULT http_content_read( IHttpContent *content, HANDLE cancel, UINT32 offset, BYTE *data, UINT32 count,
                           BOOL partial, UINT32 *read );
HRESULT http_async_string( HSTRING string, IAsyncOperationWithProgress_HSTRING_UINT64 **out );
HRESULT http_async_size( UINT64 size, IAsyncOperationWithProgress_UINT64_UINT64 **out );
struct http_wire_response;
HRESULT http_response_create( struct http_wire_response *wire, IAgileReference *request, IHttpResponseMessage **out );

static inline const WCHAR *http_skip_token( const WCHAR *p, const WCHAR *end )
{
    while (p < end && ((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= 'a' && *p <= 'z') || (*p && wcschr( L"!#$%&'*+-.^_`|~", *p )))) ++p;
    return p;
}

static inline HRESULT http_copy_iids( const IID *const *src, ULONG size, ULONG *count, IID **out )
{
    ULONG i;

    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( size * sizeof(**out) ))) return E_OUTOFMEMORY;
    for (i = 0; i < size; ++i) (*out)[i] = *src[i];
    *count = size;
    return S_OK;
}

#endif
