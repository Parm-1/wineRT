/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_APPXPACKAGING_H
#define __WINE_APPXPACKAGING_H

#include <appxpackaging.h>
#include <wincrypt.h>

/* Borrow the stream during this call. Return one reader and an owned signer
 * context on success; clear every output on failure. Hold the DLL until the
 * reader and signer have been released. */
typedef HRESULT (WINAPI wine_create_appx_deployment_reader)(IStream *stream, IAppxPackageReader **package,
                                                            IAppxBundleReader **bundle, PCCERT_CONTEXT *signer);
wine_create_appx_deployment_reader __wine_create_appx_deployment_reader;

#endif
