/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include "archive_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appxpackaging);

struct package_reader
{
    IAppxPackageReader IAppxPackageReader_iface;
    LONG ref;
    struct appx_package_view view;
    struct appx_archive archive;
};

static struct package_reader *impl_from_IAppxPackageReader(IAppxPackageReader *iface)
{
    return CONTAINING_RECORD(iface, struct package_reader, IAppxPackageReader_iface);
}

static HRESULT WINAPI reader_QueryInterface(IAppxPackageReader *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxPackageReader, out);
}

static ULONG WINAPI reader_AddRef(IAppxPackageReader *iface)
{
    struct package_reader *reader = impl_from_IAppxPackageReader(iface);

    return InterlockedIncrement(&reader->ref);
}

static ULONG WINAPI reader_Release(IAppxPackageReader *iface)
{
    struct package_reader *reader = impl_from_IAppxPackageReader(iface);
    ULONG ref = InterlockedDecrement(&reader->ref);

    if (!ref)
    {
        appx_package_view_clear(&reader->view);
        appx_archive_close(&reader->archive);
        free(reader);
        appx_object_release();
    }
    return ref;
}

static HRESULT WINAPI reader_GetBlockMap(IAppxPackageReader *iface, IAppxBlockMapReader **out)
{
    FIXME("iface %p, out %p stub.\n", iface, out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI reader_GetFootprintFile(IAppxPackageReader *iface, APPX_FOOTPRINT_FILE_TYPE type, IAppxFile **out)
{
    struct package_reader *reader = impl_from_IAppxPackageReader(iface);

    if (!out) return E_POINTER;
    /* Leave the caller's slot alone when an optional footprint is absent. */
    if ((type == APPX_FOOTPRINT_FILE_TYPE_SIGNATURE && !reader->view.signature.data) ||
        (type == APPX_FOOTPRINT_FILE_TYPE_CODEINTEGRITY && !reader->view.has_code_integrity))
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    *out = NULL;
    switch (type)
    {
    case APPX_FOOTPRINT_FILE_TYPE_MANIFEST:
        return appx_file_create((IUnknown *)iface, &reader->view.manifest, TRUE, out);
    case APPX_FOOTPRINT_FILE_TYPE_SIGNATURE:
        return appx_file_create((IUnknown *)iface, &reader->view.signature, TRUE, out);
    case APPX_FOOTPRINT_FILE_TYPE_BLOCKMAP:
    case APPX_FOOTPRINT_FILE_TYPE_CODEINTEGRITY:
    case APPX_FOOTPRINT_FILE_TYPE_CONTENTGROUPMAP:
        FIXME("Unsupported footprint type %u.\n", type);
        return E_NOTIMPL;
    default:
        return E_INVALIDARG;
    }
}

static HRESULT WINAPI reader_GetPayloadFile(IAppxPackageReader *iface, LPCWSTR name, IAppxFile **out)
{
    FIXME("iface %p, name %s, out %p stub.\n", iface, debugstr_w(name), out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI reader_GetPayloadFiles(IAppxPackageReader *iface, IAppxFilesEnumerator **out)
{
    FIXME("iface %p, out %p stub.\n", iface, out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI reader_GetManifest(IAppxPackageReader *iface, IAppxManifestReader **out)
{
    FIXME("iface %p, out %p stub.\n", iface, out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IAppxPackageReaderVtbl reader_vtbl =
{
    reader_QueryInterface,
    reader_AddRef,
    reader_Release,
    reader_GetBlockMap,
    reader_GetFootprintFile,
    reader_GetPayloadFile,
    reader_GetPayloadFiles,
    reader_GetManifest,
};

HRESULT appx_package_reader_create_from_archive(const struct appx_archive *archive, IAppxPackageReader **out)
{
    struct package_reader *reader;
    HRESULT hr;

    if (!(reader = calloc(1, sizeof(*reader))))
    {
        *out = NULL;
        return E_OUTOFMEMORY;
    }
    hr = appx_archive_get_package_footprints(archive, MAX_BUNDLE_MANIFEST_SIZE, &reader->view);
    if (FAILED(hr))
    {
        free(reader);
        if (hr != HRESULT_FROM_WIN32(ERROR_BAD_FORMAT)) *out = NULL;
        return hr;
    }

    reader->IAppxPackageReader_iface.lpVtbl = &reader_vtbl;
    reader->ref = 1;
    appx_object_addref();
    *out = &reader->IAppxPackageReader_iface;
    return S_OK;
}

void appx_package_reader_adopt_archive(IAppxPackageReader *iface, struct appx_archive *archive)
{
    struct package_reader *reader = impl_from_IAppxPackageReader(iface);

    reader->archive = *archive;
    *archive = (struct appx_archive){0};
}

HRESULT appx_package_reader_visit_payloads(IAppxPackageReader *iface, SIZE_T entry_limit,
        wine_appx_deployment_payload_callback *callback, void *context)
{
    struct package_reader *reader;
    SIZE_T i, size;
    BYTE *data;
    HRESULT hr;

    if (!iface || iface->lpVtbl != &reader_vtbl || !callback || !entry_limit) return E_INVALIDARG;
    reader = impl_from_IAppxPackageReader(iface);
    if (!reader->archive.catalogue || reader->view.part_count != reader->archive.count) return E_UNEXPECTED;
    for (i = 0; i < reader->view.part_count; ++i)
    {
        const struct appx_opc_member *part = reader->view.parts + i;

        if (part->role != PART_PAYLOAD) continue;
        if (FAILED(hr = appx_archive_read_member(&reader->archive, i, entry_limit, &data, &size))) return hr;
        hr = callback(part->name, part->media_type, data, size, context);
        free(data);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

HRESULT appx_package_reader_create(unixlib_handle_t unixlib, IStream *input, IAppxPackageReader **out)
{
    struct appx_archive archive;
    HRESULT hr;

    if (FAILED(hr = appx_archive_open_package(unixlib, input, INT_MAX, &archive)))
    {
        *out = NULL;
        return hr;
    }
    hr = appx_package_reader_create_from_archive(&archive, out);
    appx_archive_close(&archive);
    return hr;
}
