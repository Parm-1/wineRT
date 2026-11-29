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

/* Version 4 keeps the certificate material needed for deployment trust policy.
 * A non-null timestamp context means the RFC 3161 token was cryptographically
 * verified against the primary signer's exact encrypted hash. The caller must
 * retain its HMODULE through __wine_free_appx_authentication_evidence; the
 * evidence additionally keeps DllCanUnloadNow false until that cleanup. */
struct wine_appx_authentication_evidence
{
    PCCERT_CONTEXT signer;
    HCERTSTORE message_store;
    PCRYPT_TIMESTAMP_CONTEXT timestamp;
    PCCERT_CONTEXT timestamp_signer;
    HCERTSTORE timestamp_store;
};
typedef HRESULT (WINAPI wine_create_appx_deployment_reader_v4)(IStream *input,
        wine_appx_deployment_preflight *preflight, void *context, IAppxPackageReader **package,
        IAppxBundleReader **bundle, struct wine_appx_authentication_evidence **evidence, IStream **snapshot);
typedef void (WINAPI wine_free_appx_authentication_evidence)(struct wine_appx_authentication_evidence *evidence);
wine_create_appx_deployment_reader_v4 __wine_create_appx_deployment_reader_v4;
wine_free_appx_authentication_evidence __wine_free_appx_authentication_evidence;

/* Visit decoded payload entries from the package reader's held, authenticated
 * catalogue. Names, media types, and bytes are borrowed for the synchronous
 * callback only. The visitor never reopens the package path or snapshot. */
typedef HRESULT (WINAPI wine_appx_deployment_payload_callback)(const WCHAR *name, const WCHAR *media_type,
                                                               const BYTE *data, SIZE_T size, void *context);
typedef HRESULT (WINAPI wine_visit_appx_deployment_payloads)(IAppxPackageReader *package, SIZE_T entry_limit,
        wine_appx_deployment_payload_callback *callback, void *context);
wine_visit_appx_deployment_payloads __wine_visit_appx_deployment_payloads;

#endif
