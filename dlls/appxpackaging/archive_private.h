/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_APPXPACKAGING_ARCHIVE_PRIVATE_H
#define __WINE_APPXPACKAGING_ARCHIVE_PRIVATE_H

#include "wine/unixlib.h"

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

enum archive_unix_call
{
    archive_unix_open,
    archive_unix_close,
    archive_unix_match_stored,
    archive_unix_read_entry,
    archive_unix_read_stored_entry,
    archive_unix_count
};

#ifndef WINE_UNIX_LIB

struct appx_archive
{
    unixlib_handle_t unixlib;
    BYTE *data;
    SIZE_T size;
    UINT64 catalogue;
};

struct appx_archive_range
{
    UINT64 offset, size;
};

enum appx_bundle_part
{
    APPX_BUNDLE_CONTENT_TYPES,
    APPX_BUNDLE_BLOCK_MAP,
    APPX_BUNDLE_MANIFEST
};

HRESULT appx_archive_read_bundle_part(const struct appx_archive *archive, enum appx_bundle_part part,
                                     SIZE_T limit, BYTE **data, SIZE_T *length, UINT *header_size);
/* Returns owned manifest bytes after the supported footprint checks succeed. */
HRESULT appx_archive_validate_bundle_footprint(const struct appx_archive *archive, UINT limit,
                                               BYTE **manifest, SIZE_T *length);

HRESULT appx_archive_open(unixlib_handle_t unixlib, IStream *input, SIZE_T limit, struct appx_archive *archive);
void appx_archive_close(struct appx_archive *archive);
/* Pass both child arguments for a nested manifest, or neither for the bundle manifest. */
HRESULT appx_archive_read_manifest(const struct appx_archive *archive, LPCWSTR child_name,
                                   const struct appx_archive_range *child, SIZE_T limit, BYTE **xml, SIZE_T *length);

#endif
#endif
