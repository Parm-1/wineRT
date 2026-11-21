/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_APPXPACKAGING_PRIVATE_H
#define __WINE_APPXPACKAGING_PRIVATE_H

#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "appmodel.h"
#include "appxpackaging.h"

#define MAX_BUNDLE_MANIFEST_SIZE (16 * 1024 * 1024)

struct bundle_manifest;

struct bundle_resource
{
    IAppxManifestQualifiedResource IAppxManifestQualifiedResource_iface;
    struct bundle_manifest *owner;
    WCHAR *language;
    UINT32 scale;
    DX_FEATURE_LEVEL feature;
};

struct bundle_package
{
    IAppxManifestPackageId IAppxManifestPackageId_iface;
    IAppxBundleManifestPackageInfo IAppxBundleManifestPackageInfo_iface;
    struct bundle_manifest *owner;
    APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE type;
    APPX_PACKAGE_ARCHITECTURE architecture;
    PACKAGE_VERSION version;
    WCHAR *resource_id;
    WCHAR *filename;
    UINT64 offset, size;
    struct bundle_resource *resources;
    ULONG resource_count;
    size_t resource_capacity;
};

struct bundle_manifest
{
    IAppxBundleManifestReader IAppxBundleManifestReader_iface;
    LONG ref;
    WCHAR *name, *publisher;
    WCHAR publisher_id[PACKAGE_PUBLISHERID_MAX_LENGTH + 1];
    struct bundle_package identity;
    struct bundle_package *packages;
    ULONG package_count;
    size_t package_capacity;
    BYTE *xml;
    ULONG xml_size;
};

void appx_object_addref(void);
void appx_object_release(void);
HRESULT bundle_manifest_create(IStream *source, IAppxBundleManifestReader **out);
HRESULT bundle_manifest_read(struct bundle_manifest *bundle, IStream *stream);
HRESULT appx_copy_string(const WCHAR *text, WCHAR **out);
HRESULT appx_query_interface(IUnknown *iface, REFIID iid, REFIID interface_iid, void **out);
HRESULT appx_enum_advance(LONG *current, ULONG total, BOOL *out);
HRESULT appx_readonly_stream_create(IUnknown *owner, const BYTE *data, SIZE_T size, IStream **out);
HRESULT appx_package_stream_create(IUnknown *owner, const BYTE *data, SIZE_T size, IStream **out);
HRESULT bundle_stream_create(struct bundle_manifest *bundle, IStream **out);

#endif
