/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#define WIN32_NO_STATUS
#include "private.h"
#undef WIN32_NO_STATUS
#include "ntstatus.h"
#include "archive_private.h"
#include "msopc.h"
#include <stdint.h>
#include <zlib.h>

static HRESULT archive_error(NTSTATUS status);

static HRESULT open_catalogue(unixlib_handle_t unixlib, enum archive_unix_call call, const BYTE *data,
                              SIZE_T size, UINT64 *catalogue, SIZE_T *count, enum appx_archive_kind *kind)
{
    struct archive_deployment_request args = {.archive = {.input = (ULONG_PTR)data, .input_size = size}};
    NTSTATUS status = __wine_unix_call(unixlib, call, &args);

    *catalogue = args.archive.catalogue;
    if (count) *count = args.archive.size;
    if (kind) *kind = args.kind;
    if (status == STATUS_NOT_FOUND && (call == archive_unix_open_package || call == archive_unix_open_deployment))
        return OPC_E_ZIP_MISSING_END_OF_CENTRAL_DIRECTORY;
    return archive_error(status);
}

static void close_catalogue(unixlib_handle_t unixlib, UINT64 catalogue)
{
    struct archive_request args = {.catalogue = catalogue};

    if (catalogue) __wine_unix_call(unixlib, archive_unix_close, &args);
}

static HRESULT open_stream_archive(unixlib_handle_t unixlib, enum archive_unix_call call, IStream *input,
                                   SIZE_T limit, struct appx_archive *archive, enum appx_archive_kind *kind)
{
    LARGE_INTEGER origin = {0};
    STATSTG stat = {0};
    SIZE_T pos = 0, size;
    BYTE *data;
    HRESULT hr;

    *archive = (struct appx_archive){0};
    if (!unixlib) return E_NOTIMPL;
    if (FAILED(hr = IStream_Stat(input, &stat, STATFLAG_NONAME))) return hr;
    if (!stat.cbSize.QuadPart || stat.cbSize.QuadPart > limit || stat.cbSize.QuadPart > INT_MAX)
        return APPX_E_INVALID_PACKAGING_LAYOUT;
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
    if (FAILED(hr = open_catalogue(unixlib, call, data, size, &archive->catalogue, &archive->count, kind))) goto failed;
    archive->data = data;
    archive->size = size;
    archive->unixlib = unixlib;
    return S_OK;

failed:
    free(data);
    return hr;
}

HRESULT appx_archive_open(unixlib_handle_t unixlib, IStream *input, SIZE_T limit, struct appx_archive *archive)
{
    return open_stream_archive(unixlib, archive_unix_open, input, limit, archive, NULL);
}

HRESULT appx_archive_open_package(unixlib_handle_t unixlib, IStream *input, SIZE_T limit, struct appx_archive *archive)
{
    return open_stream_archive(unixlib, archive_unix_open_package, input, limit, archive, NULL);
}

HRESULT appx_archive_open_deployment(unixlib_handle_t unixlib, IStream *input, SIZE_T limit,
                                     struct appx_archive *archive, enum appx_archive_kind *kind)
{
    return open_stream_archive(unixlib, archive_unix_open_deployment, input, limit, archive, kind);
}

void appx_archive_close(struct appx_archive *archive)
{
    close_catalogue(archive->unixlib, archive->catalogue);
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

HRESULT appx_archive_match_child(const struct appx_archive *archive, const WCHAR *name,
                                 const struct appx_archive_range *declared)
{
    struct archive_request args =
    {
        .catalogue = archive->catalogue,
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

HRESULT appx_archive_open_child(const struct appx_archive *parent, const WCHAR *name,
                                const struct appx_archive_range *range, struct appx_archive *child)
{
    HRESULT hr;

    *child = (struct appx_archive){0};
    if (!parent->unixlib) return E_NOTIMPL;
    if (!parent->data) return E_INVALIDARG;
    if (FAILED(hr = appx_archive_match_child(parent, name, range))) return hr;
    if (FAILED(hr = open_catalogue(parent->unixlib, archive_unix_open, parent->data + range->offset, range->size,
                                   &child->catalogue, &child->count, NULL))) return hr;
    child->view = parent->data + range->offset;
    child->size = range->size;
    child->unixlib = parent->unixlib;
    return S_OK;
}

HRESULT appx_archive_get_member_span(const struct appx_archive *archive, SIZE_T index, struct appx_member_span *span)
{
    struct archive_member_request args = {.catalogue = archive->catalogue, .index = index};
    const BYTE *data = archive->data ? archive->data : archive->view;
    NTSTATUS status;

    *span = (struct appx_member_span){0};
    if (!data || index >= archive->count) return E_INVALIDARG;
    status = __wine_unix_call(archive->unixlib, archive_unix_get_member_span, &args);
    if (status) return archive_error(status);
    if (args.offset > archive->size || args.compressed > archive->size - args.offset ||
        args.size > SIZE_MAX || args.header_size > UINT_MAX || args.crc > UINT_MAX ||
        args.method > APPX_COMPRESSION_DEFLATE) return APPX_E_INVALID_PACKAGING_LAYOUT;
    span->data = data + args.offset;
    span->compressed = args.compressed;
    span->size = args.size;
    span->header_size = args.header_size;
    span->crc = args.crc;
    span->method = args.method;
    return S_OK;
}

static void *archive_inflate_alloc(void *opaque, unsigned int items, unsigned int size)
{
    return calloc(items, size);
}

static void archive_inflate_free(void *opaque, void *address)
{
    free(address);
}

HRESULT appx_archive_read_member(const struct appx_archive *archive, SIZE_T index, SIZE_T limit,
                                 BYTE **data, SIZE_T *size)
{
    struct appx_member_span span;
    BYTE *buffer;
    HRESULT hr;

    *data = NULL;
    *size = 0;
    if (FAILED(hr = appx_archive_get_member_span(archive, index, &span))) return hr;
    /* The current zlib ABI reports total output in a 32-bit uLong. Keep this
     * whole-entry interface fail-closed until staging owns a streaming path. */
    if (span.size > limit || span.size > UINT_MAX) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    if (!(buffer = malloc(span.size ? span.size : 1))) return E_OUTOFMEMORY;

    if (span.method == APPX_COMPRESSION_STORE)
    {
        if (span.compressed != span.size) hr = APPX_E_INVALID_PACKAGING_LAYOUT;
        else
        {
            memcpy(buffer, span.data, span.size);
            hr = S_OK;
        }
    }
    else
    {
        z_stream stream = {0};
        SIZE_T input = 0, output = 0;
        int result;

        stream.zalloc = archive_inflate_alloc;
        stream.zfree = archive_inflate_free;
        if ((result = inflateInit2(&stream, -MAX_WBITS)) != Z_OK)
            hr = result == Z_MEM_ERROR ? E_OUTOFMEMORY : E_FAIL;
        else
        {
            do
            {
                if (!stream.avail_in && input < span.compressed)
                {
                    stream.next_in = (Bytef *)span.data + input;
                    stream.avail_in = min(span.compressed - input, UINT_MAX);
                    input += stream.avail_in;
                }
                if (!stream.avail_out && output < span.size)
                {
                    stream.next_out = buffer + output;
                    stream.avail_out = min(span.size - output, UINT_MAX);
                    output += stream.avail_out;
                }
                /* An empty file still needs one byte of output capacity so
                 * zlib can consume the raw stream terminator. */
                if (!stream.avail_out && !span.size)
                {
                    stream.next_out = buffer;
                    stream.avail_out = 1;
                }
                result = inflate(&stream, Z_NO_FLUSH);
            } while (result == Z_OK && (stream.avail_in || input < span.compressed));
            if (result == Z_MEM_ERROR) hr = E_OUTOFMEMORY;
            else hr = result == Z_STREAM_END && stream.total_in == span.compressed &&
                      stream.total_out == span.size ? S_OK : APPX_E_INVALID_PACKAGING_LAYOUT;
            inflateEnd(&stream);
        }
    }
    if (SUCCEEDED(hr))
    {
        SIZE_T offset = 0;
        UINT crc = crc32(0, NULL, 0);

        do
        {
            UINT chunk = min(span.size - offset, UINT_MAX);

            crc = crc32(crc, buffer + offset, chunk);
            offset += chunk;
        } while (offset < span.size);
        if (crc != span.crc) hr = APPX_E_INVALID_PACKAGING_LAYOUT;
    }
    if (FAILED(hr)) free(buffer);
    else
    {
        *data = buffer;
        *size = span.size;
    }
    return hr;
}

HRESULT appx_archive_get_signature_layout(const struct appx_archive *archive, struct appx_signature_layout *layout)
{
    struct archive_signature_request args = {.catalogue = archive->catalogue};
    const BYTE *data = archive->data ? archive->data : archive->view;
    NTSTATUS status;

    *layout = (struct appx_signature_layout){0};
    if (!data || !archive->catalogue) return E_INVALIDARG;
    status = __wine_unix_call(archive->unixlib, archive_unix_get_signature_layout, &args);
    if (status) return archive_error(status);
    if (!args.count || args.count != archive->count ||
        args.signature_header >= args.directory ||
        args.directory > args.signature_central ||
        args.signature_central >= args.directory_end ||
        args.directory_end > args.legacy_end || args.legacy_end >= archive->size ||
        (args.zip64_end && (args.directory_end != args.zip64_end || args.zip64_end >= args.legacy_end)) ||
        (!args.zip64_end && args.directory_end != args.legacy_end))
        return APPX_E_INVALID_PACKAGING_LAYOUT;
    *layout = (struct appx_signature_layout)
    {
        args.signature_header, args.signature_central,
        args.directory, args.directory_end,
        args.zip64_end, args.legacy_end, args.count
    };
    return S_OK;
}

/* The Unix catalogue is immutable. The two calls carry an ordinal and then
 * copy a NUL-terminated name into caller storage, with capacity in WCHARs. */
HRESULT appx_archive_get_member_name(const struct appx_archive *archive, SIZE_T index, WCHAR **name)
{
    struct archive_request args = {.catalogue = archive->catalogue, .offset = index};
    NTSTATUS status;
    WCHAR *copy;

    *name = NULL;
    if (!archive->unixlib) return E_NOTIMPL;
    if (index >= archive->count) return E_INVALIDARG;
    status = __wine_unix_call(archive->unixlib, archive_unix_get_member_name, &args);
    if (status != STATUS_BUFFER_TOO_SMALL || args.size < 2 || args.size > (UINT64)UINT16_MAX + 1)
        return APPX_E_INVALID_PACKAGING_LAYOUT;
    if (!(copy = malloc(args.size * sizeof(*copy)))) return E_OUTOFMEMORY;
    args.output = (ULONG_PTR)copy;
    args.capacity = args.size;
    status = __wine_unix_call(archive->unixlib, archive_unix_get_member_name, &args);
    if (status || args.size != args.capacity)
    {
        free(copy);
        return status ? archive_error(status) : APPX_E_INVALID_PACKAGING_LAYOUT;
    }
    *name = copy;
    return S_OK;
}

static HRESULT read_archive_part(unixlib_handle_t unixlib, enum archive_unix_call call,
                                 UINT64 catalogue, const char *name, SIZE_T limit,
                                 BYTE **data, SIZE_T *length, UINT *header_size)
{
    struct archive_request args =
    {
        .catalogue = catalogue,
        .name = (ULONG_PTR)name,
    };
    NTSTATUS status;
    BYTE *buffer;

    status = __wine_unix_call(unixlib, call, &args);
    if (status != STATUS_BUFFER_TOO_SMALL)
        return status ? archive_error(status) : APPX_E_INVALID_PACKAGING_LAYOUT;
    if (!args.size || args.size > limit) return APPX_E_INVALID_PACKAGING_LAYOUT;
    if (!(buffer = malloc(args.size))) return E_OUTOFMEMORY;
    args.output = (ULONG_PTR)buffer;
    args.capacity = args.size;
    status = __wine_unix_call(unixlib, call, &args);
    if (status || args.size != args.capacity)
    {
        free(buffer);
        return status ? archive_error(status) : APPX_E_INVALID_PACKAGING_LAYOUT;
    }
    *data = buffer;
    *length = args.size;
    if (header_size) *header_size = args.header_size;
    return S_OK;
}

HRESULT appx_archive_read_bundle_part(const struct appx_archive *archive, enum appx_bundle_part part,
                                     SIZE_T limit, BYTE **data, SIZE_T *length)
{
    static const char *const names[] =
    {
        "[Content_Types].xml", "AppxBlockMap.xml"
    };
    HRESULT hr;

    *data = NULL;
    *length = 0;
    if ((unsigned int)part >= ARRAY_SIZE(names)) return E_INVALIDARG;
    if (!archive->unixlib) return E_NOTIMPL;
    hr = read_archive_part(archive->unixlib, archive_unix_read_entry,
                           archive->catalogue, names[part], limit, data, length, NULL);
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? APPX_E_MISSING_REQUIRED_FILE : hr;
}

HRESULT appx_archive_read_manifest(const struct appx_archive *archive, LPCWSTR child_name,
                                   const struct appx_archive_range *child, SIZE_T limit, BYTE **xml, SIZE_T *length)
{
    struct appx_archive nested;
    HRESULT hr;

    *xml = NULL;
    *length = 0;
    if (!archive->unixlib) return E_NOTIMPL;
    if (!!child_name != !!child) return E_INVALIDARG;
    if (!child)
        return read_archive_part(archive->unixlib, archive_unix_read_entry, archive->catalogue,
                                 "AppxMetadata/AppxBundleManifest.xml", limit, xml, length, NULL);
    if (FAILED(hr = appx_archive_open_child(archive, child_name, child, &nested))) return hr;
    hr = read_archive_part(nested.unixlib, archive_unix_read_entry, nested.catalogue,
                           "AppxManifest.xml", limit, xml, length, NULL);
    appx_archive_close(&nested);
    return hr;
}

HRESULT appx_archive_read_package_part(const struct appx_archive *archive, enum appx_part_role role,
                                     SIZE_T limit, BYTE **data, SIZE_T *length, UINT *header_size)
{
    static const char *const names[] =
    {
        [PART_CONTENT_TYPES] = "[Content_Types].xml",
        [PART_MANIFEST] = "AppxManifest.xml",
        [PART_BLOCK_MAP] = "AppxBlockMap.xml",
        [PART_SIGNATURE] = "AppxSignature.p7x",
        [PART_CODE_INTEGRITY] = "AppxMetadata/CodeIntegrity.cat",
    };
    HRESULT hr;

    *data = NULL;
    *length = 0;
    if (header_size) *header_size = 0;
    if ((unsigned int)role >= ARRAY_SIZE(names) || !names[role]) return E_INVALIDARG;
    if (!archive->unixlib) return E_NOTIMPL;
    hr = read_archive_part(archive->unixlib, archive_unix_read_entry, archive->catalogue,
                           names[role], limit, data, length, header_size);
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? APPX_E_MISSING_REQUIRED_FILE : hr;
}
