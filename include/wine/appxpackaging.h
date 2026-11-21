/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_APPXPACKAGING_H
#define __WINE_APPXPACKAGING_H

#include <appxpackaging.h>

/* Borrow the stream during this call. Return one reader on success and
 * clear both outputs on failure. Hold the DLL until the reader is released. */
typedef HRESULT (WINAPI wine_create_appx_deployment_reader)(IStream *stream, IAppxPackageReader **package,
                                                          IAppxBundleReader **bundle);
wine_create_appx_deployment_reader __wine_create_appx_deployment_reader;

#endif
