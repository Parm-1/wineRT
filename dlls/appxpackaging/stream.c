/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include <stdint.h>
#include <string.h>

struct bundle_stream
{
    IStream IStream_iface;
    IUnknown *owner;
    const BYTE *data;
    SIZE_T size;
    SRWLOCK lock;
    UINT64 position;
    LONG ref;
    BOOL eof_success;
};

static struct bundle_stream *impl_from_IStream(IStream *iface)
{
    return CONTAINING_RECORD(iface, struct bundle_stream, IStream_iface);
}

static HRESULT WINAPI stream_QueryInterface(IStream *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_ISequentialStream) &&
        !IsEqualGUID(iid, &IID_IStream)) return E_NOINTERFACE;
    IStream_AddRef(iface);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI stream_AddRef(IStream *iface)
{
    struct bundle_stream *stream = impl_from_IStream(iface);
    return InterlockedIncrement(&stream->ref);
}

static ULONG WINAPI stream_Release(IStream *iface)
{
    struct bundle_stream *stream = impl_from_IStream(iface);
    ULONG ref = InterlockedDecrement(&stream->ref);

    if (!ref)
    {
        IUnknown *owner = stream->owner;

        free(stream);
        IUnknown_Release(owner);
    }
    return ref;
}

static HRESULT WINAPI stream_Read(IStream *iface, void *data, ULONG size, ULONG *out)
{
    struct bundle_stream *stream = impl_from_IStream(iface);
    ULONG read = 0;
    BOOL at_eof;

    if (!data && size) return STG_E_INVALIDPOINTER;
    AcquireSRWLockExclusive(&stream->lock);
    at_eof = stream->position == stream->size;
    if (size && stream->position < stream->size)
    {
        read = min(size, stream->size - stream->position);
        memcpy(data, stream->data + stream->position, read);
        stream->position += read;
    }
    ReleaseSRWLockExclusive(&stream->lock);
    if (out) *out = read;
    return read == size || (stream->eof_success && at_eof) ? S_OK : S_FALSE;
}

static HRESULT WINAPI stream_Write(IStream *iface, const void *data, ULONG size, ULONG *written)
{
    if (written) *written = 0;
    return STG_E_ACCESSDENIED;
}

static HRESULT WINAPI stream_Seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
    struct bundle_stream *stream = impl_from_IStream(iface);
    UINT64 base, displacement;
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive(&stream->lock);
    switch (origin)
    {
        case STREAM_SEEK_SET:
            stream->position = (UINT64)move.QuadPart;
            goto done;
        case STREAM_SEEK_CUR: base = stream->position; break;
        case STREAM_SEEK_END: base = stream->size; break;
        default: hr = STG_E_INVALIDFUNCTION; goto done;
    }
    if (move.QuadPart < 0)
    {
        displacement = 0 - (UINT64)move.QuadPart;
        if (displacement > base) hr = STG_E_INVALIDFUNCTION;
        else stream->position = base - displacement;
    }
    else if (move.QuadPart > UINT64_MAX - base) hr = STG_E_INVALIDFUNCTION;
    else stream->position = base + move.QuadPart;

done:
    if (SUCCEEDED(hr) && position) position->QuadPart = stream->position;
    ReleaseSRWLockExclusive(&stream->lock);
    return hr;
}

static HRESULT WINAPI stream_SetSize(IStream *iface, ULARGE_INTEGER size)
{
    return STG_E_ACCESSDENIED;
}

static HRESULT WINAPI stream_CopyTo(IStream *iface, IStream *dest, ULARGE_INTEGER size, ULARGE_INTEGER *total_read,
                                    ULARGE_INTEGER *total_written)
{
    UINT64 bytes_read = 0, bytes_written = 0;
    ULONG read, written;
    BYTE buffer[4096];
    HRESULT hr = S_OK;

    if (total_read) total_read->QuadPart = 0;
    if (total_written) total_written->QuadPart = 0;
    if (!dest) return STG_E_INVALIDPOINTER;
    while (bytes_read < size.QuadPart)
    {
        if (FAILED(hr = IStream_Read(iface, buffer, min(sizeof(buffer), size.QuadPart - bytes_read), &read)) || !read)
            break;
        bytes_read += read;
        written = 0;
        hr = IStream_Write(dest, buffer, read, &written);
        bytes_written += written;
        if (FAILED(hr)) break;
        if (written != read)
        {
            hr = STG_E_MEDIUMFULL;
            break;
        }
    }
    if (total_read) total_read->QuadPart = bytes_read;
    if (total_written) total_written->QuadPart = bytes_written;
    return hr;
}

static HRESULT WINAPI stream_Commit(IStream *iface, DWORD flags)
{
    return S_OK;
}

static HRESULT WINAPI stream_Revert(IStream *iface)
{
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI stream_LockRegion(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD type)
{
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI stream_UnlockRegion(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD type)
{
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI stream_Stat(IStream *iface, STATSTG *stat, DWORD flags)
{
    struct bundle_stream *stream = impl_from_IStream(iface);

    if (!stat) return STG_E_INVALIDPOINTER;
    if (flags != STATFLAG_DEFAULT && flags != STATFLAG_NONAME) return STG_E_INVALIDFLAG;
    memset(stat, 0, sizeof(*stat));
    stat->type = STGTY_STREAM;
    stat->cbSize.QuadPart = stream->size;
    stat->grfMode = STGM_READ;
    return S_OK;
}

static HRESULT stream_create(IUnknown *owner, const BYTE *data, SIZE_T size, BOOL eof_success, IStream **out);

static HRESULT WINAPI stream_Clone(IStream *iface, IStream **out)
{
    struct bundle_stream *stream = impl_from_IStream(iface);
    HRESULT hr;

    if (!out) return STG_E_INVALIDPOINTER;
    if (FAILED(hr = stream_create(stream->owner, stream->data, stream->size, stream->eof_success, out))) return hr;
    AcquireSRWLockShared(&stream->lock);
    impl_from_IStream(*out)->position = stream->position;
    ReleaseSRWLockShared(&stream->lock);
    return S_OK;
}

static const IStreamVtbl stream_vtbl =
{
    stream_QueryInterface,
    stream_AddRef,
    stream_Release,
    stream_Read,
    stream_Write,
    stream_Seek,
    stream_SetSize,
    stream_CopyTo,
    stream_Commit,
    stream_Revert,
    stream_LockRegion,
    stream_UnlockRegion,
    stream_Stat,
    stream_Clone,
};

static HRESULT stream_create(IUnknown *owner, const BYTE *data, SIZE_T size, BOOL eof_success, IStream **out)
{
    struct bundle_stream *stream;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(stream = calloc(1, sizeof(*stream)))) return E_OUTOFMEMORY;
    stream->IStream_iface.lpVtbl = &stream_vtbl;
    stream->owner = owner;
    stream->data = data;
    stream->size = size;
    stream->ref = 1;
    stream->eof_success = eof_success;
    InitializeSRWLock(&stream->lock);
    IUnknown_AddRef(owner);
    *out = &stream->IStream_iface;
    return S_OK;
}

HRESULT appx_readonly_stream_create(IUnknown *owner, const BYTE *data, SIZE_T size, IStream **out)
{
    return stream_create(owner, data, size, FALSE, out);
}

HRESULT appx_package_stream_create(IUnknown *owner, const BYTE *data, SIZE_T size, IStream **out)
{
    /* Package manifest streams return success with zero bytes at EOF. */
    return stream_create(owner, data, size, TRUE, out);
}

HRESULT bundle_stream_create(struct bundle_manifest *bundle, IStream **out)
{
    return appx_readonly_stream_create((IUnknown *)&bundle->IAppxBundleManifestReader_iface,
                                       bundle->xml, bundle->xml_size, out);
}
