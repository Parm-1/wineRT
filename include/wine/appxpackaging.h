/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_APPXPACKAGING_H
#define __WINE_APPXPACKAGING_H

#include <appxpackaging.h>
/* Borrow the stream during this call. Return one structural reader on success
 * and clear both outputs on failure. Hold the DLL until the reader is released. */
typedef HRESULT (WINAPI wine_create_appx_deployment_reader)(IStream *stream, IAppxPackageReader **package,
                                                            IAppxBundleReader **bundle);
wine_create_appx_deployment_reader __wine_create_appx_deployment_reader;

#include <wincrypt.h>

/* Version 2 additionally authenticates the held archive snapshot and returns
 * an owned signer context. Every output is cleared on failure. */
typedef HRESULT (WINAPI wine_create_appx_deployment_reader_v2)(IStream *stream, IAppxPackageReader **package,
                                                               IAppxBundleReader **bundle, PCCERT_CONTEXT *signer);
wine_create_appx_deployment_reader_v2 __wine_create_appx_deployment_reader_v2;

#endif
