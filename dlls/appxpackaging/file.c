/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include "archive_private.h"

struct appx_file
{
    IAppxFile IAppxFile_iface;
    LONG ref;
    IUnknown *owner;
    BOOL eof_success;
    const struct appx_file_data *file;
};

static struct appx_file *impl_from_IAppxFile(IAppxFile *iface)
{
    return CONTAINING_RECORD(iface, struct appx_file, IAppxFile_iface);
}

static HRESULT WINAPI file_QueryInterface(IAppxFile *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxFile, out);
}

static ULONG WINAPI file_AddRef(IAppxFile *iface)
{
    struct appx_file *file = impl_from_IAppxFile(iface);

    return InterlockedIncrement(&file->ref);
}

static ULONG WINAPI file_Release(IAppxFile *iface)
{
    struct appx_file *file = impl_from_IAppxFile(iface);
    ULONG ref = InterlockedDecrement(&file->ref);

    if (!ref)
    {
        IUnknown *owner = file->owner;

        free(file);
        IUnknown_Release(owner);
    }
    return ref;
}

static HRESULT WINAPI file_GetCompressionOption(IAppxFile *iface, APPX_COMPRESSION_OPTION *out)
{
    const struct appx_file_data *file = impl_from_IAppxFile(iface)->file;

    if (!out) return E_POINTER;
    *out = file->method == APPX_COMPRESSION_STORE ? APPX_COMPRESSION_OPTION_NONE : APPX_COMPRESSION_OPTION_NORMAL;
    return S_OK;
}

static HRESULT WINAPI file_GetContentType(IAppxFile *iface, WCHAR **out)
{
    return appx_copy_string(impl_from_IAppxFile(iface)->file->media_type, out);
}

static HRESULT WINAPI file_GetName(IAppxFile *iface, WCHAR **out)
{
    return appx_copy_string(impl_from_IAppxFile(iface)->file->name, out);
}

static HRESULT WINAPI file_GetSize(IAppxFile *iface, UINT64 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_IAppxFile(iface)->file->size;
    return S_OK;
}

static HRESULT WINAPI file_GetStream(IAppxFile *iface, IStream **out)
{
    struct appx_file *file = impl_from_IAppxFile(iface);

    if (file->eof_success) return appx_package_stream_create(file->owner, file->file->data, file->file->size, out);
    return appx_readonly_stream_create(file->owner, file->file->data, file->file->size, out);
}

static const IAppxFileVtbl file_vtbl =
{
    file_QueryInterface,
    file_AddRef,
    file_Release,
    file_GetCompressionOption,
    file_GetContentType,
    file_GetName,
    file_GetSize,
    file_GetStream,
};

HRESULT appx_file_create(IUnknown *owner, const struct appx_file_data *desc, BOOL eof_success, IAppxFile **out)
{
    struct appx_file *file;

    if (!(file = malloc(sizeof(*file)))) return E_OUTOFMEMORY;
    file->IAppxFile_iface.lpVtbl = &file_vtbl;
    file->ref = 1;
    file->owner = owner;
    file->eof_success = eof_success;
    file->file = desc;
    IUnknown_AddRef(owner);
    *out = &file->IAppxFile_iface;
    return S_OK;
}
