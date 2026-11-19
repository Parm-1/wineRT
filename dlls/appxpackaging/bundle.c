/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include <string.h>
#include <wchar.h>

#define MAX_BUNDLE_MANIFEST_SIZE (16 * 1024 * 1024)

struct package_enum
{
    IAppxBundleManifestPackageInfoEnumerator IAppxBundleManifestPackageInfoEnumerator_iface;
    struct bundle_manifest *bundle;
    LONG ref, current;
};

struct resource_enum
{
    IAppxManifestQualifiedResourcesEnumerator IAppxManifestQualifiedResourcesEnumerator_iface;
    struct bundle_package *package;
    LONG ref, current;
};

HRESULT appx_copy_string(const WCHAR *text, WCHAR **out)
{
    size_t size;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!text) return S_OK;
    size = (wcslen(text) + 1) * sizeof(*text);
    if (!(*out = CoTaskMemAlloc(size))) return E_OUTOFMEMORY;
    memcpy(*out, text, size);
    return S_OK;
}

HRESULT appx_query_interface(IUnknown *iface, REFIID iid, REFIID interface_iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, interface_iid)) return E_NOINTERFACE;
    IUnknown_AddRef(iface);
    *out = iface;
    return S_OK;
}

HRESULT appx_enum_advance(LONG *current, ULONG total, BOOL *out)
{
    ULONG index;

    if (!out) return E_POINTER;
    *out = FALSE;
    do
    {
        index = InterlockedCompareExchange(current, 0, 0);
        if (index == total) return E_BOUNDS;
    } while ((ULONG)InterlockedCompareExchange(current, index + 1, index) != index);
    *out = index + 1 < total;
    return S_OK;
}

static struct bundle_resource *impl_from_IAppxManifestQualifiedResource(IAppxManifestQualifiedResource *iface)
{
    return CONTAINING_RECORD(iface, struct bundle_resource, IAppxManifestQualifiedResource_iface);
}

static HRESULT WINAPI resource_QueryInterface(IAppxManifestQualifiedResource *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxManifestQualifiedResource, out);
}

static ULONG WINAPI resource_AddRef(IAppxManifestQualifiedResource *iface)
{
    struct bundle_resource *resource = impl_from_IAppxManifestQualifiedResource(iface);
    return IAppxBundleManifestReader_AddRef(&resource->owner->IAppxBundleManifestReader_iface);
}

static ULONG WINAPI resource_Release(IAppxManifestQualifiedResource *iface)
{
    struct bundle_resource *resource = impl_from_IAppxManifestQualifiedResource(iface);
    return IAppxBundleManifestReader_Release(&resource->owner->IAppxBundleManifestReader_iface);
}

static HRESULT WINAPI resource_GetLanguage(IAppxManifestQualifiedResource *iface, WCHAR **out)
{
    return appx_copy_string(impl_from_IAppxManifestQualifiedResource(iface)->language, out);
}

static HRESULT WINAPI resource_GetScale(IAppxManifestQualifiedResource *iface, UINT32 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxManifestQualifiedResource(iface)->scale;
    return S_OK;
}

static HRESULT WINAPI resource_GetDXFeatureLevel(IAppxManifestQualifiedResource *iface, DX_FEATURE_LEVEL *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxManifestQualifiedResource(iface)->feature;
    return S_OK;
}

static const IAppxManifestQualifiedResourceVtbl resource_vtbl =
{
    resource_QueryInterface,
    resource_AddRef,
    resource_Release,
    resource_GetLanguage,
    resource_GetScale,
    resource_GetDXFeatureLevel,
};

static struct resource_enum *impl_from_IAppxManifestQualifiedResourcesEnumerator(
    IAppxManifestQualifiedResourcesEnumerator *iface)
{
    return CONTAINING_RECORD(iface, struct resource_enum, IAppxManifestQualifiedResourcesEnumerator_iface);
}

static HRESULT WINAPI resources_QueryInterface(IAppxManifestQualifiedResourcesEnumerator *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxManifestQualifiedResourcesEnumerator, out);
}

static ULONG WINAPI resources_AddRef(IAppxManifestQualifiedResourcesEnumerator *iface)
{
    struct resource_enum *enumerator = impl_from_IAppxManifestQualifiedResourcesEnumerator(iface);
    return InterlockedIncrement(&enumerator->ref);
}

static ULONG WINAPI resources_Release(IAppxManifestQualifiedResourcesEnumerator *iface)
{
    struct resource_enum *enumerator = impl_from_IAppxManifestQualifiedResourcesEnumerator(iface);
    ULONG ref = InterlockedDecrement(&enumerator->ref);

    if (!ref)
    {
        IAppxBundleManifestPackageInfo_Release(&enumerator->package->IAppxBundleManifestPackageInfo_iface);
        free(enumerator);
    }
    return ref;
}

static HRESULT WINAPI resources_GetCurrent(IAppxManifestQualifiedResourcesEnumerator *iface,
                                            IAppxManifestQualifiedResource **out)
{
    struct resource_enum *enumerator = impl_from_IAppxManifestQualifiedResourcesEnumerator(iface);
    ULONG index = InterlockedCompareExchange(&enumerator->current, 0, 0);

    if (!out) return E_POINTER;
    *out = NULL;
    if (index == enumerator->package->resource_count) return E_BOUNDS;
    *out = &enumerator->package->resources[index].IAppxManifestQualifiedResource_iface;
    IAppxManifestQualifiedResource_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI resources_GetHasCurrent(IAppxManifestQualifiedResourcesEnumerator *iface, BOOL *out)
{
    struct resource_enum *enumerator = impl_from_IAppxManifestQualifiedResourcesEnumerator(iface);

    if (!out) return E_POINTER;
    *out = (ULONG)InterlockedCompareExchange(&enumerator->current, 0, 0) < enumerator->package->resource_count;
    return S_OK;
}

static HRESULT WINAPI resources_MoveNext(IAppxManifestQualifiedResourcesEnumerator *iface, BOOL *out)
{
    struct resource_enum *enumerator = impl_from_IAppxManifestQualifiedResourcesEnumerator(iface);

    return appx_enum_advance(&enumerator->current, enumerator->package->resource_count, out);
}

static const IAppxManifestQualifiedResourcesEnumeratorVtbl resources_vtbl =
{
    resources_QueryInterface,
    resources_AddRef,
    resources_Release,
    resources_GetCurrent,
    resources_GetHasCurrent,
    resources_MoveNext,
};

static struct bundle_package *impl_from_IAppxManifestPackageId(IAppxManifestPackageId *iface)
{
    return CONTAINING_RECORD(iface, struct bundle_package, IAppxManifestPackageId_iface);
}

static HRESULT WINAPI package_id_QueryInterface(IAppxManifestPackageId *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxManifestPackageId, out);
}

static ULONG WINAPI package_id_AddRef(IAppxManifestPackageId *iface)
{
    struct bundle_package *package = impl_from_IAppxManifestPackageId(iface);
    return IAppxBundleManifestReader_AddRef(&package->owner->IAppxBundleManifestReader_iface);
}

static ULONG WINAPI package_id_Release(IAppxManifestPackageId *iface)
{
    struct bundle_package *package = impl_from_IAppxManifestPackageId(iface);
    return IAppxBundleManifestReader_Release(&package->owner->IAppxBundleManifestReader_iface);
}

static HRESULT WINAPI package_id_GetName(IAppxManifestPackageId *iface, WCHAR **out)
{
    return appx_copy_string(impl_from_IAppxManifestPackageId(iface)->owner->name, out);
}

static HRESULT WINAPI package_id_GetArchitecture(IAppxManifestPackageId *iface, APPX_PACKAGE_ARCHITECTURE *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxManifestPackageId(iface)->architecture;
    return S_OK;
}

static HRESULT WINAPI package_id_GetPublisher(IAppxManifestPackageId *iface, WCHAR **out)
{
    return appx_copy_string(impl_from_IAppxManifestPackageId(iface)->owner->publisher, out);
}

static HRESULT WINAPI package_id_GetVersion(IAppxManifestPackageId *iface, UINT64 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxManifestPackageId(iface)->version.Version;
    return S_OK;
}

static const WCHAR *package_resource_id(const struct bundle_package *package)
{
    if (package == &package->owner->identity) return L"~";
    return package->resource_id ? package->resource_id : L"";
}

static HRESULT WINAPI package_id_GetResourceId(IAppxManifestPackageId *iface, WCHAR **out)
{
    return appx_copy_string(package_resource_id(impl_from_IAppxManifestPackageId(iface)), out);
}

static HRESULT WINAPI package_id_ComparePublisher(IAppxManifestPackageId *iface, const WCHAR *other, BOOL *out)
{
    struct bundle_package *package = impl_from_IAppxManifestPackageId(iface);

    if (!out) return E_POINTER;
    *out = FALSE;
    if (!other) return E_INVALIDARG;
    *out = !wcscmp(package->owner->publisher, other);
    return S_OK;
}

static HRESULT WINAPI package_id_GetPackageFullName(IAppxManifestPackageId *iface, WCHAR **out)
{
    struct bundle_package *package = impl_from_IAppxManifestPackageId(iface);
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    UINT32 chars = ARRAY_SIZE(full_name);
    PACKAGE_ID id = {0};
    LONG status;

    if (!out) return E_POINTER;
    *out = NULL;
    id.processorArchitecture = package->architecture;
    id.version = package->version;
    id.name = package->owner->name;
    id.resourceId = (WCHAR *)package_resource_id(package);
    id.publisherId = package->owner->publisher_id;
    if ((status = PackageFullNameFromId(&id, &chars, full_name))) return HRESULT_FROM_WIN32(status);
    return appx_copy_string(full_name, out);
}

static HRESULT WINAPI package_id_GetPackageFamilyName(IAppxManifestPackageId *iface, WCHAR **out)
{
    struct bundle_package *package = impl_from_IAppxManifestPackageId(iface);
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];

    swprintf(family, ARRAY_SIZE(family), L"%s_%s", package->owner->name, package->owner->publisher_id);
    return appx_copy_string(family, out);
}

static const IAppxManifestPackageIdVtbl package_id_vtbl =
{
    package_id_QueryInterface,
    package_id_AddRef,
    package_id_Release,
    package_id_GetName,
    package_id_GetArchitecture,
    package_id_GetPublisher,
    package_id_GetVersion,
    package_id_GetResourceId,
    package_id_ComparePublisher,
    package_id_GetPackageFullName,
    package_id_GetPackageFamilyName,
};

static struct bundle_package *impl_from_IAppxBundleManifestPackageInfo(IAppxBundleManifestPackageInfo *iface)
{
    return CONTAINING_RECORD(iface, struct bundle_package, IAppxBundleManifestPackageInfo_iface);
}

static HRESULT WINAPI package_QueryInterface(IAppxBundleManifestPackageInfo *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBundleManifestPackageInfo, out);
}

static ULONG WINAPI package_AddRef(IAppxBundleManifestPackageInfo *iface)
{
    struct bundle_package *package = impl_from_IAppxBundleManifestPackageInfo(iface);
    return IAppxBundleManifestReader_AddRef(&package->owner->IAppxBundleManifestReader_iface);
}

static ULONG WINAPI package_Release(IAppxBundleManifestPackageInfo *iface)
{
    struct bundle_package *package = impl_from_IAppxBundleManifestPackageInfo(iface);
    return IAppxBundleManifestReader_Release(&package->owner->IAppxBundleManifestReader_iface);
}

static HRESULT WINAPI package_GetPackageType(IAppxBundleManifestPackageInfo *iface, APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxBundleManifestPackageInfo(iface)->type;
    return S_OK;
}

static HRESULT WINAPI package_GetPackageId(IAppxBundleManifestPackageInfo *iface, IAppxManifestPackageId **out)
{
    struct bundle_package *package = impl_from_IAppxBundleManifestPackageInfo(iface);

    if (!out) return E_POINTER;
    *out = &package->IAppxManifestPackageId_iface;
    IAppxManifestPackageId_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI package_GetFileName(IAppxBundleManifestPackageInfo *iface, WCHAR **out)
{
    return appx_copy_string(impl_from_IAppxBundleManifestPackageInfo(iface)->filename, out);
}

static HRESULT WINAPI package_GetOffset(IAppxBundleManifestPackageInfo *iface, UINT64 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxBundleManifestPackageInfo(iface)->offset;
    return S_OK;
}

static HRESULT WINAPI package_GetSize(IAppxBundleManifestPackageInfo *iface, UINT64 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxBundleManifestPackageInfo(iface)->size;
    return S_OK;
}

static HRESULT WINAPI package_GetResources(IAppxBundleManifestPackageInfo *iface,
                                            IAppxManifestQualifiedResourcesEnumerator **out)
{
    struct resource_enum *enumerator;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(enumerator = calloc(1, sizeof(*enumerator)))) return E_OUTOFMEMORY;
    enumerator->IAppxManifestQualifiedResourcesEnumerator_iface.lpVtbl = &resources_vtbl;
    enumerator->package = impl_from_IAppxBundleManifestPackageInfo(iface);
    enumerator->ref = 1;
    IAppxBundleManifestPackageInfo_AddRef(iface);
    *out = &enumerator->IAppxManifestQualifiedResourcesEnumerator_iface;
    return S_OK;
}

static const IAppxBundleManifestPackageInfoVtbl package_vtbl =
{
    package_QueryInterface,
    package_AddRef,
    package_Release,
    package_GetPackageType,
    package_GetPackageId,
    package_GetFileName,
    package_GetOffset,
    package_GetSize,
    package_GetResources,
};

static struct package_enum *impl_from_IAppxBundleManifestPackageInfoEnumerator(
    IAppxBundleManifestPackageInfoEnumerator *iface)
{
    return CONTAINING_RECORD(iface, struct package_enum, IAppxBundleManifestPackageInfoEnumerator_iface);
}

static HRESULT WINAPI packages_QueryInterface(IAppxBundleManifestPackageInfoEnumerator *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBundleManifestPackageInfoEnumerator, out);
}

static ULONG WINAPI packages_AddRef(IAppxBundleManifestPackageInfoEnumerator *iface)
{
    struct package_enum *enumerator = impl_from_IAppxBundleManifestPackageInfoEnumerator(iface);
    return InterlockedIncrement(&enumerator->ref);
}

static ULONG WINAPI packages_Release(IAppxBundleManifestPackageInfoEnumerator *iface)
{
    struct package_enum *enumerator = impl_from_IAppxBundleManifestPackageInfoEnumerator(iface);
    ULONG ref = InterlockedDecrement(&enumerator->ref);

    if (!ref)
    {
        IAppxBundleManifestReader_Release(&enumerator->bundle->IAppxBundleManifestReader_iface);
        free(enumerator);
    }
    return ref;
}

static HRESULT WINAPI packages_GetCurrent(IAppxBundleManifestPackageInfoEnumerator *iface,
                                           IAppxBundleManifestPackageInfo **out)
{
    struct package_enum *enumerator = impl_from_IAppxBundleManifestPackageInfoEnumerator(iface);
    ULONG index = InterlockedCompareExchange(&enumerator->current, 0, 0);

    if (!out) return E_POINTER;
    *out = NULL;
    if (index == enumerator->bundle->package_count) return E_BOUNDS;
    *out = &enumerator->bundle->packages[index].IAppxBundleManifestPackageInfo_iface;
    IAppxBundleManifestPackageInfo_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI packages_GetHasCurrent(IAppxBundleManifestPackageInfoEnumerator *iface, BOOL *out)
{
    struct package_enum *enumerator = impl_from_IAppxBundleManifestPackageInfoEnumerator(iface);

    if (!out) return E_POINTER;
    *out = (ULONG)InterlockedCompareExchange(&enumerator->current, 0, 0) < enumerator->bundle->package_count;
    return S_OK;
}

static HRESULT WINAPI packages_MoveNext(IAppxBundleManifestPackageInfoEnumerator *iface, BOOL *out)
{
    struct package_enum *enumerator = impl_from_IAppxBundleManifestPackageInfoEnumerator(iface);

    return appx_enum_advance(&enumerator->current, enumerator->bundle->package_count, out);
}

static const IAppxBundleManifestPackageInfoEnumeratorVtbl packages_vtbl =
{
    packages_QueryInterface,
    packages_AddRef,
    packages_Release,
    packages_GetCurrent,
    packages_GetHasCurrent,
    packages_MoveNext,
};

static struct bundle_manifest *impl_from_IAppxBundleManifestReader(IAppxBundleManifestReader *iface)
{
    return CONTAINING_RECORD(iface, struct bundle_manifest, IAppxBundleManifestReader_iface);
}

static HRESULT WINAPI manifest_QueryInterface(IAppxBundleManifestReader *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBundleManifestReader, out);
}

static ULONG WINAPI manifest_AddRef(IAppxBundleManifestReader *iface)
{
    struct bundle_manifest *bundle = impl_from_IAppxBundleManifestReader(iface);
    return InterlockedIncrement(&bundle->ref);
}

static ULONG WINAPI manifest_Release(IAppxBundleManifestReader *iface)
{
    struct bundle_manifest *bundle = impl_from_IAppxBundleManifestReader(iface);
    ULONG i, j, ref = InterlockedDecrement(&bundle->ref);

    if (!ref)
    {
        for (i = 0; i < bundle->package_count; ++i)
        {
            struct bundle_package *package = &bundle->packages[i];
            for (j = 0; j < package->resource_count; ++j)
                free(package->resources[j].language);
            free(package->resources);
            free(package->filename);
            free(package->resource_id);
        }
        free(bundle->packages);
        free(bundle->name);
        free(bundle->publisher);
        free(bundle->xml);
        free(bundle);
        appx_object_release();
    }
    return ref;
}

static HRESULT WINAPI manifest_GetPackageId(IAppxBundleManifestReader *iface, IAppxManifestPackageId **out)
{
    struct bundle_manifest *bundle = impl_from_IAppxBundleManifestReader(iface);

    if (!out) return E_POINTER;
    *out = &bundle->identity.IAppxManifestPackageId_iface;
    IAppxManifestPackageId_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI manifest_GetPackageInfoItems(IAppxBundleManifestReader *iface,
                                                    IAppxBundleManifestPackageInfoEnumerator **out)
{
    struct package_enum *enumerator;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(enumerator = calloc(1, sizeof(*enumerator)))) return E_OUTOFMEMORY;
    enumerator->IAppxBundleManifestPackageInfoEnumerator_iface.lpVtbl = &packages_vtbl;
    enumerator->bundle = impl_from_IAppxBundleManifestReader(iface);
    enumerator->ref = 1;
    IAppxBundleManifestReader_AddRef(iface);
    *out = &enumerator->IAppxBundleManifestPackageInfoEnumerator_iface;
    return S_OK;
}

static HRESULT WINAPI manifest_GetStream(IAppxBundleManifestReader *iface, IStream **out)
{
    if (!out) return E_POINTER;
    return bundle_stream_create(impl_from_IAppxBundleManifestReader(iface), out);
}

static const IAppxBundleManifestReaderVtbl manifest_vtbl =
{
    manifest_QueryInterface,
    manifest_AddRef,
    manifest_Release,
    manifest_GetPackageId,
    manifest_GetPackageInfoItems,
    manifest_GetStream,
};

/* Snapshot the documented stream once so parsed values and GetStream agree.
 * The caller's IStream and cursor need not live as long as any returned object. */
static HRESULT read_source(IStream *source, struct bundle_manifest *bundle)
{
    LARGE_INTEGER start = {0};
    ULONG pos = 0, read;
    STATSTG stat = {0};
    HRESULT hr;

    if (FAILED(hr = IStream_Stat(source, &stat, STATFLAG_NONAME))) return hr;
    if (!stat.cbSize.QuadPart) return APPX_E_INVALID_MANIFEST;
    if (stat.cbSize.QuadPart > MAX_BUNDLE_MANIFEST_SIZE) return E_NOTIMPL;
    if (FAILED(hr = IStream_Seek(source, start, STREAM_SEEK_SET, NULL))) return hr;
    bundle->xml_size = stat.cbSize.QuadPart;
    if (!(bundle->xml = malloc(bundle->xml_size))) return E_OUTOFMEMORY;
    while (pos < bundle->xml_size)
    {
        read = 0;
        if (FAILED(hr = IStream_Read(source, bundle->xml + pos, bundle->xml_size - pos, &read))) return hr;
        if (!read || read > bundle->xml_size - pos) return STG_E_READFAULT;
        pos += read;
    }
    return S_OK;
}

HRESULT bundle_manifest_create(IStream *source, IAppxBundleManifestReader **out)
{
    struct bundle_manifest *bundle;
    IStream *stream;
    HRESULT hr;
    ULONG i, j;

    if (!(bundle = calloc(1, sizeof(*bundle)))) return E_OUTOFMEMORY;
    appx_object_addref();
    bundle->IAppxBundleManifestReader_iface.lpVtbl = &manifest_vtbl;
    bundle->ref = 1;
    if (SUCCEEDED(hr = read_source(source, bundle)) &&
        SUCCEEDED(hr = bundle_stream_create(bundle, &stream)))
    {
        hr = bundle_manifest_read(bundle, stream);
        IStream_Release(stream);
    }
    if (FAILED(hr))
    {
        IAppxBundleManifestReader_Release(&bundle->IAppxBundleManifestReader_iface);
        return hr;
    }
    bundle->identity.IAppxManifestPackageId_iface.lpVtbl = &package_id_vtbl;
    bundle->identity.owner = bundle;
    for (i = 0; i < bundle->package_count; ++i)
    {
        struct bundle_package *package = &bundle->packages[i];
        package->IAppxManifestPackageId_iface.lpVtbl = &package_id_vtbl;
        package->IAppxBundleManifestPackageInfo_iface.lpVtbl = &package_vtbl;
        package->owner = bundle;
        for (j = 0; j < package->resource_count; ++j)
        {
            package->resources[j].IAppxManifestQualifiedResource_iface.lpVtbl = &resource_vtbl;
            package->resources[j].owner = bundle;
        }
    }
    *out = &bundle->IAppxBundleManifestReader_iface;
    return S_OK;
}
