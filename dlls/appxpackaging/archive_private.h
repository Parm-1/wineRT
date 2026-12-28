/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_APPXPACKAGING_ARCHIVE_PRIVATE_H
#define __WINE_APPXPACKAGING_ARCHIVE_PRIVATE_H

#include "wine/unixlib.h"
#include "wine/appxpackaging.h"

/* Requests from the PE wrapper borrow only addresses in this process. All
 * fields, including the widened addresses, have the same native/WoW64 layout. */
struct archive_request
{
    UINT64 input, input_size;
    UINT64 name;
    UINT64 offset, size;
    UINT64 output, capacity;
    UINT64 catalogue, header_size;
};

struct archive_member_request
{
    UINT64 catalogue, index;
    UINT64 offset, compressed, size, header_size, crc, method;
};

/* Raw archive spans used to reproduce the package-signing digest.  The Unix
 * catalogue has already proved that every local and central record is bounded
 * and contiguous before publishing these offsets. */
struct archive_signature_request
{
    UINT64 catalogue;
    UINT64 signature_header, signature_central;
    UINT64 directory, directory_end;
    UINT64 zip64_end, legacy_end;
    UINT64 count;
};

enum appx_archive_kind
{
    APPX_ARCHIVE_PACKAGE,
    APPX_ARCHIVE_BUNDLE,
};

struct archive_deployment_request
{
    struct archive_request archive;
    UINT64 kind;
};

enum appx_compression
{
    APPX_COMPRESSION_STORE,
    APPX_COMPRESSION_DEFLATE,
};

/* The open slot answers this request without creating a catalogue. An older
 * backend rejects the null archive address before dereferencing it. */
#define APPX_ARCHIVE_UNIX_ABI 1
#define APPX_PACKAGE_ARCHIVE_UNIX_ABI 2
#define APPX_DEPLOYMENT_ARCHIVE_UNIX_ABI 3
#define APPX_AUTHENTICATION_ARCHIVE_UNIX_ABI 4

enum archive_unix_call
{
    archive_unix_open,
    archive_unix_close,
    archive_unix_match_stored,
    archive_unix_read_entry,
    archive_unix_read_stored_entry,
    archive_unix_get_member_name,
    archive_unix_get_member_span,
    archive_unix_open_package,
    archive_unix_open_deployment,
    archive_unix_get_signature_layout,
    archive_unix_count
};

static inline int archive_ascii_lower(unsigned int c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

#ifndef WINE_UNIX_LIB

#include "wincrypt.h"

struct appx_archive
{
    unixlib_handle_t unixlib;
    BYTE *data; /* Owned backing bytes. NULL for a borrowed child catalogue. */
    const BYTE *view; /* Borrowed from the parent after its stored member check. */
    SIZE_T size, count;
    UINT64 catalogue;
};

struct appx_member_span
{
    const BYTE *data;
    SIZE_T compressed, size;
    UINT header_size, crc;
    enum appx_compression method;
};

struct appx_archive_range
{
    UINT64 offset, size;
};

struct appx_signature_layout
{
    UINT64 signature_header, signature_central;
    UINT64 directory, directory_end;
    UINT64 zip64_end, legacy_end;
    UINT64 count;
};

enum appx_bundle_part
{
    APPX_BUNDLE_CONTENT_TYPES,
    APPX_BUNDLE_BLOCK_MAP
};

enum appx_part_role
{
    PART_PAYLOAD,
    PART_CONTENT_TYPES,
    PART_MANIFEST,
    PART_BLOCK_MAP,
    PART_SIGNATURE,
    PART_CODE_INTEGRITY,
};

struct appx_opc_member
{
    WCHAR *name, *media_type;
    enum appx_part_role role;
    BOOL bound; /* Outer bundle package binding. */
};

struct appx_file_data
{
    const WCHAR *name;
    WCHAR *media_type;
    const BYTE *data;
    SIZE_T size;
    enum appx_compression method;
};

struct appx_package_view
{
    struct appx_file_data manifest, signature;
    struct appx_opc_member *parts;
    SIZE_T part_count;
    BOOL has_code_integrity;
};

struct appx_bundle_view
{
    IAppxBundleManifestReader *manifest;
    IAppxBlockMapReader *block_map;
    struct appx_file_data manifest_file, block_map_file, signature_file, *payloads;
    ULONG payload_count;
};

int appx_archive_compare_name(const WCHAR *a, const WCHAR *b);
HRESULT appx_archive_read_bundle_part(const struct appx_archive *archive, enum appx_bundle_part part,
                                     SIZE_T limit, BYTE **data, SIZE_T *length);
HRESULT appx_archive_get_member_name(const struct appx_archive *archive, SIZE_T index, WCHAR **name);
/* The span borrows bytes for the lifetime of the held outer or child catalogue. */
HRESULT appx_archive_get_member_span(const struct appx_archive *archive, SIZE_T index, struct appx_member_span *span);
HRESULT appx_archive_read_member(const struct appx_archive *archive, SIZE_T index, SIZE_T limit,
                                 BYTE **data, SIZE_T *size);
HRESULT appx_archive_get_signature_layout(const struct appx_archive *archive, struct appx_signature_layout *layout);
HRESULT appx_archive_authenticate(const struct appx_archive *archive, enum appx_archive_kind kind,
                                  PCCERT_CONTEXT *signer);
HRESULT appx_archive_authenticate_evidence(const struct appx_archive *archive, enum appx_archive_kind kind,
                                           struct wine_appx_authentication_evidence **evidence);
void appx_authentication_evidence_free(struct wine_appx_authentication_evidence *evidence);
HRESULT appx_archive_match_child(const struct appx_archive *archive, const WCHAR *name,
                                 const struct appx_archive_range *declared);
/* Keep the parent open until the child catalogue has been closed. */
HRESULT appx_archive_open_child(const struct appx_archive *parent, const WCHAR *name,
                                const struct appx_archive_range *range, struct appx_archive *child);
HRESULT appx_archive_read_package_part(const struct appx_archive *archive, enum appx_part_role role,
                                     SIZE_T limit, BYTE **data, SIZE_T *length, UINT *header_size);
/* The parent must remain open throughout the synchronous call. The callback
 * borrows the child and its inventory only for the duration of the callback. */
typedef HRESULT (*appx_child_parts_callback)(const struct appx_archive *child,
                                             const struct appx_opc_member *parts, void *context);
HRESULT appx_archive_visit_child_parts(const struct appx_archive *parent, const WCHAR *name,
                                       const struct appx_archive_range *range, UINT limit,
                                       appx_child_parts_callback callback, void *context);
/* Bind all held parts before returning the verified outer manifest snapshot. */
HRESULT appx_archive_validate_bundle(const struct appx_archive *archive, UINT limit,
                                     IAppxBundleManifestReader **manifest);
/* Optionally retain the verified outer map from the same admission pass. */
HRESULT appx_archive_validate_bundle_with_map(const struct appx_archive *archive, UINT limit,
                                              IAppxBundleManifestReader **manifest,
                                              IAppxBlockMapReader **block_map);
/* Publish a view only after structural bundle admission succeeds.
 * Its payload spans borrow the held archive. */
HRESULT appx_archive_validate_public_bundle(const struct appx_archive *archive, UINT limit,
                                            struct appx_bundle_view *view);
/* The public bundle reader checks the child package role. Deployment binds the
 * remaining child identity fields after authenticating the retained archive. */
HRESULT appx_archive_bind_bundle_identities(const struct appx_archive *archive,
                                            IAppxBundleManifestReader *manifest, UINT limit);
HRESULT appx_archive_get_package_footprints(const struct appx_archive *archive, UINT limit,
                                            struct appx_package_view *view);
void appx_package_view_clear(struct appx_package_view *view);
HRESULT appx_file_create(IUnknown *owner, const struct appx_file_data *desc, BOOL eof_success, IAppxFile **out);
HRESULT appx_package_reader_create(unixlib_handle_t unixlib, IStream *input, IAppxPackageReader **out);
HRESULT appx_package_reader_create_from_archive(const struct appx_archive *archive, IAppxPackageReader **out);
void appx_package_reader_adopt_archive(IAppxPackageReader *reader, struct appx_archive *archive);
HRESULT appx_package_reader_visit_payloads(IAppxPackageReader *reader, SIZE_T entry_limit,
        wine_appx_deployment_payload_callback *callback, void *context);
void appx_bundle_view_clear(struct appx_bundle_view *view);
HRESULT appx_bundle_reader_create(unixlib_handle_t unixlib, IStream *input, IAppxBundleReader **out);
/* Transfer the held archive into the reader on success. */
HRESULT appx_bundle_reader_create_from_archive(struct appx_archive *archive, IAppxBundleReader **out);
const struct appx_archive *appx_bundle_reader_archive(IAppxBundleReader *reader);
struct bundle_manifest;
HRESULT appx_archive_check_bundle_parts(const struct appx_archive *archive, const struct bundle_manifest *manifest,
                                        const BYTE *types, UINT types_length);

HRESULT appx_archive_open(unixlib_handle_t unixlib, IStream *input, SIZE_T limit, struct appx_archive *archive);
HRESULT appx_archive_open_package(unixlib_handle_t unixlib, IStream *input, SIZE_T limit, struct appx_archive *archive);
HRESULT appx_archive_open_deployment(unixlib_handle_t unixlib, IStream *input, SIZE_T limit,
                                     struct appx_archive *archive, enum appx_archive_kind *kind);
void appx_archive_close(struct appx_archive *archive);
/* Pass both child arguments for a nested manifest, or neither for the bundle manifest. */
HRESULT appx_archive_read_manifest(const struct appx_archive *archive, LPCWSTR child_name,
                                   const struct appx_archive_range *child, SIZE_T limit, BYTE **xml, SIZE_T *length);

#endif
#endif
