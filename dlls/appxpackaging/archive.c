/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#define WIN32_NO_STATUS
#include "private.h"
#undef WIN32_NO_STATUS
#include "ntstatus.h"
#include "archive_private.h"

HRESULT appx_archive_open(unixlib_handle_t unixlib, IStream *input, SIZE_T limit, struct appx_archive *archive)
{
    LARGE_INTEGER origin = {0};
    STATSTG stat;
    SIZE_T pos = 0, size;
    BYTE *data;
    HRESULT hr;

    *archive = (struct appx_archive){0};
    if (!unixlib) return E_NOTIMPL;
    if (FAILED(hr = IStream_Stat(input, &stat, STATFLAG_NONAME))) return hr;
    if (!stat.cbSize.QuadPart || stat.cbSize.QuadPart > limit) return APPX_E_INVALID_PACKAGING_LAYOUT;
    size = stat.cbSize.QuadPart;
    if (FAILED(hr = IStream_Seek(input, origin, STREAM_SEEK_SET, NULL))) return hr;
    if (!(data = malloc(size))) return E_OUTOFMEMORY;

    while (pos < size)
    {
        ULONG got = 0, count = min(size - pos, 1024 * 1024);
        if (FAILED(hr = IStream_Read(input, data + pos, count, &got))) goto failed;
        if (!got || got > count)
        {
            hr = APPX_E_INVALID_PACKAGING_LAYOUT;
            goto failed;
        }
        pos += got;
    }
    archive->data = data;
    archive->size = size;
    archive->unixlib = unixlib;
    return S_OK;

failed:
    free(data);
    return hr;
}

void appx_archive_close(struct appx_archive *archive)
{
    free(archive->data);
    *archive = (struct appx_archive){0};
}

static HRESULT archive_error(NTSTATUS status)
{
    switch (status)
    {
        case STATUS_SUCCESS: return S_OK;
        case STATUS_NO_MEMORY: return E_OUTOFMEMORY;
        case STATUS_NOT_SUPPORTED: return E_NOTIMPL;
        case STATUS_OBJECT_NAME_NOT_FOUND: return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        default: return APPX_E_INVALID_PACKAGING_LAYOUT;
    }
}

static HRESULT match_child(const struct appx_archive *archive, LPCWSTR name,
                           const struct appx_archive_range *declared)
{
    struct archive_request args =
    {
        .input = (ULONG_PTR)archive->data,
        .input_size = archive->size,
        .offset = declared->offset,
        .size = declared->size,
    };
    char *encoded;
    int length;
    NTSTATUS status;

    if (!declared->offset || !declared->size || declared->offset > archive->size ||
        declared->size > archive->size - declared->offset) return APPX_E_INVALID_PACKAGING_LAYOUT;
    if (!(length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, NULL, 0, NULL, NULL)))
        return HRESULT_FROM_WIN32(GetLastError());
    if (!(encoded = malloc(length))) return E_OUTOFMEMORY;
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, encoded, length, NULL, NULL))
    {
        HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        free(encoded);
        return hr;
    }
    args.name = (ULONG_PTR)encoded;
    status = __wine_unix_call(archive->unixlib, archive_unix_match_stored, &args);
    free(encoded);
    return archive_error(status);
}

HRESULT appx_archive_read_manifest(const struct appx_archive *archive, LPCWSTR child_name,
                                   const struct appx_archive_range *child, SIZE_T limit, BYTE **xml, SIZE_T *length)
{
    static const char outer_name[] = "AppxMetadata/AppxBundleManifest.xml";
    static const char inner_name[] = "AppxManifest.xml";
    struct archive_request args = {0};
    BYTE *buffer;
    NTSTATUS status;
    HRESULT hr;

    *xml = NULL;
    *length = 0;
    if (!archive->unixlib) return E_NOTIMPL;
    if (!!child_name != !!child) return E_INVALIDARG;
    if (child)
    {
        if (FAILED(hr = match_child(archive, child_name, child))) return hr;
        args.input = (ULONG_PTR)(archive->data + child->offset);
        args.input_size = child->size;
        args.name = (ULONG_PTR)inner_name;
    }
    else
    {
        args.input = (ULONG_PTR)archive->data;
        args.input_size = archive->size;
        args.name = (ULONG_PTR)outer_name;
    }

    status = __wine_unix_call(archive->unixlib, archive_unix_read_entry, &args);
    if (status != STATUS_BUFFER_TOO_SMALL) return archive_error(status);
    if (!args.size || args.size > limit) return APPX_E_INVALID_PACKAGING_LAYOUT;
    if (!(buffer = malloc(args.size))) return E_OUTOFMEMORY;
    args.output = (ULONG_PTR)buffer;
    args.capacity = args.size;
    status = __wine_unix_call(archive->unixlib, archive_unix_read_entry, &args);
    if (status)
    {
        free(buffer);
        return archive_error(status);
    }
    *xml = buffer;
    *length = args.size;
    return S_OK;
}
