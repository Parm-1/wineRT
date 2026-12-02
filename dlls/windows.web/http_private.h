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

extern IActivationFactory *http_base_protocol_filter_factory;
extern IActivationFactory *http_client_factory;
extern IActivationFactory *http_method_factory;
extern IActivationFactory *http_request_message_factory;

HRESULT http_base_protocol_filter_create( IHttpBaseProtocolFilter **out );
HRESULT http_cache_control_create( IHttpCacheControl **out );
HRESULT http_method_create( HSTRING method, IHttpMethod **out );
HRESULT http_request_headers_create( IHttpRequestHeaderCollection **out );
HRESULT http_try_send( IHttpFilter *filter, IHttpRequestMessage *request,
        IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **out );

#endif
