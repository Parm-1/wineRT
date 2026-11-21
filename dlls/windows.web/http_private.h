/* Windows.Web.Http implementation
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef __WINE_WINDOWS_WEB_HTTP_PRIVATE_H
#define __WINE_WINDOWS_WEB_HTTP_PRIVATE_H

#include "private.h"

#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Filters
#include "windows.web.http.h"

extern IActivationFactory *http_base_protocol_filter_factory;
extern IActivationFactory *http_client_factory;

HRESULT http_base_protocol_filter_create( IHttpBaseProtocolFilter **out );
HRESULT http_cache_control_create( IHttpCacheControl **out );

#endif
