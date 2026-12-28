/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include "archive_private.h"

#define MAX_BUNDLE_ARCHIVE_SIZE INT_MAX
#define MAX_BUNDLE_FOOTPRINT_SIZE MAX_BUNDLE_MANIFEST_SIZE

struct bundle_reader
{
    IAppxBundleReader IAppxBundleReader_iface;
    LONG ref;
    struct appx_archive archive;
    struct appx_bundle_view view;
};

struct bundle_files_enum
{
    IAppxFilesEnumerator IAppxFilesEnumerator_iface;
    LONG ref;
    LONG current;
    struct bundle_reader *bundle;
};

static struct bundle_reader *impl_from_IAppxBundleReader(IAppxBundleReader *iface)
{
    return CONTAINING_RECORD(iface, struct bundle_reader, IAppxBundleReader_iface);
}

static struct bundle_files_enum *impl_from_IAppxFilesEnumerator(IAppxFilesEnumerator *iface)
{
    return CONTAINING_RECORD(iface, struct bundle_files_enum, IAppxFilesEnumerator_iface);
}

static HRESULT bundle_file_create(struct bundle_reader *bundle, const struct appx_file_data *desc, IAppxFile **out)
{
    return appx_file_create((IUnknown *)&bundle->IAppxBundleReader_iface, desc, FALSE, out);
}

static HRESULT WINAPI files_enum_QueryInterface(IAppxFilesEnumerator *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxFilesEnumerator, out);
}

static ULONG WINAPI files_enum_AddRef(IAppxFilesEnumerator *iface)
{
    struct bundle_files_enum *enumerator = impl_from_IAppxFilesEnumerator(iface);

    return InterlockedIncrement(&enumerator->ref);
}

static ULONG WINAPI files_enum_Release(IAppxFilesEnumerator *iface)
{
    struct bundle_files_enum *enumerator = impl_from_IAppxFilesEnumerator(iface);
    ULONG ref = InterlockedDecrement(&enumerator->ref);

    if (!ref)
    {
        IAppxBundleReader *owner = &enumerator->bundle->IAppxBundleReader_iface;

        free(enumerator);
        IAppxBundleReader_Release(owner);
    }
    return ref;
}

static HRESULT WINAPI files_enum_GetCurrent(IAppxFilesEnumerator *iface, IAppxFile **out)
{
    struct bundle_files_enum *enumerator = impl_from_IAppxFilesEnumerator(iface);
    struct bundle_reader *bundle = enumerator->bundle;
    ULONG index;

    if (!out) return E_POINTER;
    *out = NULL;
    index = InterlockedCompareExchange(&enumerator->current, 0, 0);
    if (index == bundle->view.payload_count) return E_BOUNDS;
    return bundle_file_create(bundle, bundle->view.payloads + index, out);
}

static HRESULT WINAPI files_enum_GetHasCurrent(IAppxFilesEnumerator *iface, BOOL *out)
{
    struct bundle_files_enum *enumerator = impl_from_IAppxFilesEnumerator(iface);

    if (!out) return E_POINTER;
    *out = (ULONG)InterlockedCompareExchange(&enumerator->current, 0, 0) < enumerator->bundle->view.payload_count;
    return S_OK;
}

static HRESULT WINAPI files_enum_MoveNext(IAppxFilesEnumerator *iface, BOOL *out)
{
    struct bundle_files_enum *enumerator = impl_from_IAppxFilesEnumerator(iface);

    return appx_enum_advance(&enumerator->current, enumerator->bundle->view.payload_count, out);
}

static const IAppxFilesEnumeratorVtbl files_enum_vtbl =
{
    files_enum_QueryInterface,
    files_enum_AddRef,
    files_enum_Release,
    files_enum_GetCurrent,
    files_enum_GetHasCurrent,
    files_enum_MoveNext,
};

static HRESULT WINAPI reader_QueryInterface(IAppxBundleReader *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBundleReader, out);
}

static ULONG WINAPI reader_AddRef(IAppxBundleReader *iface)
{
    struct bundle_reader *bundle = impl_from_IAppxBundleReader(iface);

    return InterlockedIncrement(&bundle->ref);
}

static ULONG WINAPI reader_Release(IAppxBundleReader *iface)
{
    struct bundle_reader *bundle = impl_from_IAppxBundleReader(iface);
    ULONG ref = InterlockedDecrement(&bundle->ref);

    if (!ref)
    {
        appx_bundle_view_clear(&bundle->view);
        appx_archive_close(&bundle->archive);
        free(bundle);
        appx_object_release();
    }
    return ref;
}

static HRESULT WINAPI reader_GetFootprintFile(IAppxBundleReader *iface, APPX_BUNDLE_FOOTPRINT_FILE_TYPE type,
                                               IAppxFile **out)
{
    struct bundle_reader *bundle = impl_from_IAppxBundleReader(iface);

    if (!out) return E_POINTER;
    if (type == APPX_BUNDLE_FOOTPRINT_FILE_TYPE_SIGNATURE && !bundle->view.signature_file.data)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    *out = NULL;
    switch (type)
    {
    case APPX_BUNDLE_FOOTPRINT_FILE_TYPE_MANIFEST:
        return bundle_file_create(bundle, &bundle->view.manifest_file, out);
    case APPX_BUNDLE_FOOTPRINT_FILE_TYPE_BLOCKMAP:
        return bundle_file_create(bundle, &bundle->view.block_map_file, out);
    case APPX_BUNDLE_FOOTPRINT_FILE_TYPE_SIGNATURE:
        return bundle_file_create(bundle, &bundle->view.signature_file, out);
    default:
        return E_INVALIDARG;
    }
}

static HRESULT WINAPI reader_GetBlockMap(IAppxBundleReader *iface, IAppxBlockMapReader **out)
{
    struct bundle_reader *bundle = impl_from_IAppxBundleReader(iface);

    if (!out) return E_POINTER;
    *out = bundle->view.block_map;
    IAppxBlockMapReader_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI reader_GetManifest(IAppxBundleReader *iface, IAppxBundleManifestReader **out)
{
    struct bundle_reader *bundle = impl_from_IAppxBundleReader(iface);

    if (!out) return E_POINTER;
    *out = bundle->view.manifest;
    IAppxBundleManifestReader_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI reader_GetPayloadPackages(IAppxBundleReader *iface, IAppxFilesEnumerator **out)
{
    struct bundle_files_enum *enumerator;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(enumerator = calloc(1, sizeof(*enumerator)))) return E_OUTOFMEMORY;
    enumerator->IAppxFilesEnumerator_iface.lpVtbl = &files_enum_vtbl;
    enumerator->ref = 1;
    enumerator->bundle = impl_from_IAppxBundleReader(iface);
    IAppxBundleReader_AddRef(iface);
    *out = &enumerator->IAppxFilesEnumerator_iface;
    return S_OK;
}

static HRESULT WINAPI reader_GetPayloadPackage(IAppxBundleReader *iface, const WCHAR *name, IAppxFile **out)
{
    struct bundle_reader *bundle = impl_from_IAppxBundleReader(iface);
    ULONG i;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!name) return E_INVALIDARG;
    for (i = 0; i < bundle->view.payload_count; ++i)
        if (!appx_archive_compare_name(name, bundle->view.payloads[i].name))
            return bundle_file_create(bundle, bundle->view.payloads + i, out);
    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static const IAppxBundleReaderVtbl bundle_reader_vtbl =
{
    reader_QueryInterface,
    reader_AddRef,
    reader_Release,
    reader_GetFootprintFile,
    reader_GetBlockMap,
    reader_GetManifest,
    reader_GetPayloadPackages,
    reader_GetPayloadPackage,
};

HRESULT appx_bundle_reader_create_from_archive(struct appx_archive *archive, IAppxBundleReader **out)
{
    struct bundle_reader *bundle;
    HRESULT hr;

    if (!(bundle = calloc(1, sizeof(*bundle)))) return E_OUTOFMEMORY;
    bundle->IAppxBundleReader_iface.lpVtbl = &bundle_reader_vtbl;
    bundle->ref = 1;
    appx_object_addref();
    if (FAILED(hr = appx_archive_validate_public_bundle(archive, MAX_BUNDLE_FOOTPRINT_SIZE, &bundle->view)))
    {
        IAppxBundleReader_Release(&bundle->IAppxBundleReader_iface);
        return hr;
    }
    bundle->archive = *archive;
    *archive = (struct appx_archive){0};
    *out = &bundle->IAppxBundleReader_iface;
    return S_OK;
}

HRESULT appx_bundle_reader_create(unixlib_handle_t unixlib, IStream *input, IAppxBundleReader **out)
{
    struct appx_archive archive;
    HRESULT hr;

    if (FAILED(hr = appx_archive_open(unixlib, input, MAX_BUNDLE_ARCHIVE_SIZE, &archive))) return hr;
    hr = appx_bundle_reader_create_from_archive(&archive, out);
    appx_archive_close(&archive);
    return hr;
}

const struct appx_archive *appx_bundle_reader_archive(IAppxBundleReader *iface)
{
    return &impl_from_IAppxBundleReader(iface)->archive;
}
