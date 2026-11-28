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

/* Preflight borrows the structural reader synchronously. Exactly one reader
 * is passed for an opened archive. On success the caller receives that reader,
 * an owned signer context and a read-only stream of the authenticated bytes.
 * Hold the DLL until all readers, streams and their derivatives are released.
 * Every supplied output slot is cleared on failure. */
typedef HRESULT (WINAPI wine_appx_deployment_preflight)(IAppxPackageReader *package,
                                                        IAppxBundleReader *bundle, void *context);
typedef HRESULT (WINAPI wine_create_appx_deployment_reader_v3)(IStream *input,
        wine_appx_deployment_preflight *preflight, void *context, IAppxPackageReader **package,
        IAppxBundleReader **bundle, PCCERT_CONTEXT *signer, IStream **snapshot);
wine_create_appx_deployment_reader_v3 __wine_create_appx_deployment_reader_v3;

/* Visit decoded payload entries from the package reader's held, authenticated
 * catalogue. Names, media types, and bytes are borrowed for the synchronous
 * callback only. The visitor never reopens the package path or snapshot. */
typedef HRESULT (WINAPI wine_appx_deployment_payload_callback)(const WCHAR *name, const WCHAR *media_type,
                                                               const BYTE *data, SIZE_T size, void *context);
typedef HRESULT (WINAPI wine_visit_appx_deployment_payloads)(IAppxPackageReader *package, SIZE_T entry_limit,
        wine_appx_deployment_payload_callback *callback, void *context);
wine_visit_appx_deployment_payloads __wine_visit_appx_deployment_payloads;

#endif
