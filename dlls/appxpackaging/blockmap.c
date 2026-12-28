/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include <string.h>
#include <wchar.h>
#include "blockmap_private.h"

struct block_map
{
    IAppxBlockMapReader IAppxBlockMapReader_iface;
    IAppxBlockMapFile IAppxBlockMapFile_iface;
    LONG ref;
    struct outer_block_map data;
};

struct map_block
{
    IAppxBlockMapBlock IAppxBlockMapBlock_iface;
    LONG ref;
    struct block_map *map;
    const struct outer_map_block *data;
};

struct map_blocks
{
    IAppxBlockMapBlocksEnumerator IAppxBlockMapBlocksEnumerator_iface;
    LONG ref, current;
    struct block_map *map;
};

struct map_files
{
    IAppxBlockMapFilesEnumerator IAppxBlockMapFilesEnumerator_iface;
    LONG ref, current;
    struct block_map *map;
};

static ULONG map_addref(struct block_map *map)
{
    return InterlockedIncrement(&map->ref);
}

static ULONG map_release(struct block_map *map)
{
    ULONG ref = InterlockedDecrement(&map->ref);

    if (!ref)
    {
        free(map->data.blocks);
        free(map->data.name);
        free(map->data.xml);
        free(map);
        appx_object_release();
    }
    return ref;
}

static struct map_block *impl_from_block(IAppxBlockMapBlock *iface)
{
    return CONTAINING_RECORD(iface, struct map_block, IAppxBlockMapBlock_iface);
}

static HRESULT WINAPI block_QueryInterface(IAppxBlockMapBlock *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBlockMapBlock, out);
}

static ULONG WINAPI block_AddRef(IAppxBlockMapBlock *iface)
{
    return InterlockedIncrement(&impl_from_block(iface)->ref);
}

static ULONG WINAPI block_Release(IAppxBlockMapBlock *iface)
{
    struct map_block *block = impl_from_block(iface);
    ULONG ref = InterlockedDecrement(&block->ref);

    if (!ref)
    {
        struct block_map *map = block->map;

        free(block);
        map_release(map);
    }
    return ref;
}

static HRESULT WINAPI block_GetHash(IAppxBlockMapBlock *iface, UINT32 *size, BYTE **out)
{
    const struct outer_map_block *data = impl_from_block(iface)->data;

    if (size) *size = 0;
    if (out) *out = NULL;
    if (!size || !out) return E_POINTER;
    if (!(*out = CoTaskMemAlloc(sizeof(data->digest)))) return E_OUTOFMEMORY;
    memcpy(*out, data->digest, sizeof(data->digest));
    *size = sizeof(data->digest);
    return S_OK;
}

static HRESULT WINAPI block_GetCompressedSize(IAppxBlockMapBlock *iface, UINT32 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_block(iface)->data->compressed_length;
    return S_OK;
}

static const IAppxBlockMapBlockVtbl block_vtbl =
{
    block_QueryInterface,
    block_AddRef,
    block_Release,
    block_GetHash,
    block_GetCompressedSize,
};

static struct map_blocks *impl_from_blocks(IAppxBlockMapBlocksEnumerator *iface)
{
    return CONTAINING_RECORD(iface, struct map_blocks, IAppxBlockMapBlocksEnumerator_iface);
}

static HRESULT WINAPI blocks_QueryInterface(IAppxBlockMapBlocksEnumerator *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBlockMapBlocksEnumerator, out);
}

static ULONG WINAPI blocks_AddRef(IAppxBlockMapBlocksEnumerator *iface)
{
    return InterlockedIncrement(&impl_from_blocks(iface)->ref);
}

static ULONG WINAPI blocks_Release(IAppxBlockMapBlocksEnumerator *iface)
{
    struct map_blocks *enumerator = impl_from_blocks(iface);
    ULONG ref = InterlockedDecrement(&enumerator->ref);

    if (!ref)
    {
        struct block_map *map = enumerator->map;

        free(enumerator);
        map_release(map);
    }
    return ref;
}

static HRESULT WINAPI blocks_GetCurrent(IAppxBlockMapBlocksEnumerator *iface, IAppxBlockMapBlock **out)
{
    struct map_blocks *enumerator = impl_from_blocks(iface);
    struct block_map *map = enumerator->map;
    ULONG index = InterlockedCompareExchange(&enumerator->current, 0, 0);
    struct map_block *block;

    if (!out) return E_POINTER;
    *out = NULL;
    if (index >= map->data.block_count) return E_BOUNDS;
    if (!(block = malloc(sizeof(*block)))) return E_OUTOFMEMORY;
    block->IAppxBlockMapBlock_iface.lpVtbl = &block_vtbl;
    block->ref = 1;
    block->map = map;
    block->data = map->data.blocks + index;
    map_addref(map);
    *out = &block->IAppxBlockMapBlock_iface;
    return S_OK;
}

static HRESULT WINAPI blocks_GetHasCurrent(IAppxBlockMapBlocksEnumerator *iface, BOOL *out)
{
    struct map_blocks *enumerator = impl_from_blocks(iface);

    if (!out) return E_POINTER;
    *out = (ULONG)InterlockedCompareExchange(&enumerator->current, 0, 0) < enumerator->map->data.block_count;
    return S_OK;
}

static HRESULT WINAPI blocks_MoveNext(IAppxBlockMapBlocksEnumerator *iface, BOOL *out)
{
    struct map_blocks *enumerator = impl_from_blocks(iface);

    return appx_enum_advance(&enumerator->current, enumerator->map->data.block_count, out);
}

static const IAppxBlockMapBlocksEnumeratorVtbl blocks_vtbl =
{
    blocks_QueryInterface,
    blocks_AddRef,
    blocks_Release,
    blocks_GetCurrent,
    blocks_GetHasCurrent,
    blocks_MoveNext,
};

static struct block_map *impl_from_file(IAppxBlockMapFile *iface)
{
    return CONTAINING_RECORD(iface, struct block_map, IAppxBlockMapFile_iface);
}

static HRESULT WINAPI file_QueryInterface(IAppxBlockMapFile *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBlockMapFile, out);
}

static ULONG WINAPI file_AddRef(IAppxBlockMapFile *iface)
{
    return map_addref(impl_from_file(iface));
}

static ULONG WINAPI file_Release(IAppxBlockMapFile *iface)
{
    return map_release(impl_from_file(iface));
}

static HRESULT WINAPI file_GetBlocks(IAppxBlockMapFile *iface, IAppxBlockMapBlocksEnumerator **out)
{
    struct block_map *map = impl_from_file(iface);
    struct map_blocks *enumerator;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(enumerator = calloc(1, sizeof(*enumerator)))) return E_OUTOFMEMORY;
    enumerator->IAppxBlockMapBlocksEnumerator_iface.lpVtbl = &blocks_vtbl;
    enumerator->ref = 1;
    enumerator->map = map;
    map_addref(map);
    *out = &enumerator->IAppxBlockMapBlocksEnumerator_iface;
    return S_OK;
}

static HRESULT WINAPI file_GetLocalFileHeaderSize(IAppxBlockMapFile *iface, UINT32 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_file(iface)->data.lfh_size;
    return S_OK;
}

static HRESULT WINAPI file_GetName(IAppxBlockMapFile *iface, WCHAR **out)
{
    return appx_copy_string(impl_from_file(iface)->data.name, out);
}

static HRESULT WINAPI file_GetUncompressedSize(IAppxBlockMapFile *iface, UINT64 *out)
{
    if (!out) return E_POINTER;
    *out = impl_from_file(iface)->data.size;
    return S_OK;
}

static HRESULT read_block(IStream *stream, BYTE *buffer, UINT size)
{
    ULONG got, pos = 0;
    HRESULT hr;

    while (pos < size)
    {
        got = 0;
        if (FAILED(hr = IStream_Read(stream, buffer + pos, size - pos, &got))) return hr;
        if (!got || got > size - pos) return STG_E_READFAULT;
        pos += got;
    }
    return S_OK;
}

static HRESULT WINAPI file_ValidateFileHash(IAppxBlockMapFile *iface, IStream *stream, BOOL *out)
{
    const struct outer_block_map *map = &impl_from_file(iface)->data;
    LARGE_INTEGER origin = {{0}};
    BCRYPT_ALG_HANDLE alg;
    STATSTG stat = {0};
    BOOL valid = TRUE;
    NTSTATUS status;
    BYTE *buffer;
    unsigned int i;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = FALSE;
    if (!stream) return E_POINTER;
    if (FAILED(hr = IStream_Stat(stream, &stat, STATFLAG_NONAME))) return hr;
    if (stat.cbSize.QuadPart != map->size) return S_OK;
    if (FAILED(hr = IStream_Seek(stream, origin, STREAM_SEEK_SET, NULL))) return hr;

    if ((status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        return appx_block_crypto_failure(status);
    if (!(buffer = malloc(min(map->size, APPX_BLOCK_SIZE))))
    {
        BCryptCloseAlgorithmProvider(alg, 0);
        return E_OUTOFMEMORY;
    }

    for (i = 0; i < map->block_count; ++i)
    {
        const struct outer_map_block *block = map->blocks + i;

        if (FAILED(hr = read_block(stream, buffer, block->length))) break;
        hr = appx_check_block_hash(alg, buffer, block->length, block->digest);
        if (hr == APPX_E_BLOCK_HASH_INVALID)
        {
            valid = FALSE;
            hr = S_OK;
        }
        if (FAILED(hr)) break;
    }
    free(buffer);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (FAILED(hr)) return hr;
    *out = valid;
    return S_OK;
}

static const IAppxBlockMapFileVtbl file_vtbl =
{
    file_QueryInterface,
    file_AddRef,
    file_Release,
    file_GetBlocks,
    file_GetLocalFileHeaderSize,
    file_GetName,
    file_GetUncompressedSize,
    file_ValidateFileHash,
};

static struct map_files *impl_from_files(IAppxBlockMapFilesEnumerator *iface)
{
    return CONTAINING_RECORD(iface, struct map_files, IAppxBlockMapFilesEnumerator_iface);
}

static HRESULT WINAPI files_QueryInterface(IAppxBlockMapFilesEnumerator *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBlockMapFilesEnumerator, out);
}

static ULONG WINAPI files_AddRef(IAppxBlockMapFilesEnumerator *iface)
{
    return InterlockedIncrement(&impl_from_files(iface)->ref);
}

static ULONG WINAPI files_Release(IAppxBlockMapFilesEnumerator *iface)
{
    struct map_files *enumerator = impl_from_files(iface);
    ULONG ref = InterlockedDecrement(&enumerator->ref);

    if (!ref)
    {
        struct block_map *map = enumerator->map;

        free(enumerator);
        map_release(map);
    }
    return ref;
}

static HRESULT WINAPI files_GetCurrent(IAppxBlockMapFilesEnumerator *iface, IAppxBlockMapFile **out)
{
    struct map_files *enumerator = impl_from_files(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (InterlockedCompareExchange(&enumerator->current, 0, 0)) return E_BOUNDS;
    *out = &enumerator->map->IAppxBlockMapFile_iface;
    map_addref(enumerator->map);
    return S_OK;
}

static HRESULT WINAPI files_GetHasCurrent(IAppxBlockMapFilesEnumerator *iface, BOOL *out)
{
    if (!out) return E_POINTER;
    *out = !InterlockedCompareExchange(&impl_from_files(iface)->current, 0, 0);
    return S_OK;
}

static HRESULT WINAPI files_MoveNext(IAppxBlockMapFilesEnumerator *iface, BOOL *out)
{
    return appx_enum_advance(&impl_from_files(iface)->current, 1, out);
}

static const IAppxBlockMapFilesEnumeratorVtbl files_vtbl =
{
    files_QueryInterface,
    files_AddRef,
    files_Release,
    files_GetCurrent,
    files_GetHasCurrent,
    files_MoveNext,
};

static struct block_map *impl_from_map(IAppxBlockMapReader *iface)
{
    return CONTAINING_RECORD(iface, struct block_map, IAppxBlockMapReader_iface);
}

static HRESULT WINAPI map_QueryInterface(IAppxBlockMapReader *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxBlockMapReader, out);
}

static ULONG WINAPI map_AddRef(IAppxBlockMapReader *iface)
{
    return map_addref(impl_from_map(iface));
}

static ULONG WINAPI map_Release(IAppxBlockMapReader *iface)
{
    return map_release(impl_from_map(iface));
}

static HRESULT WINAPI map_GetFile(IAppxBlockMapReader *iface, const WCHAR *name, IAppxBlockMapFile **out)
{
    struct block_map *map = impl_from_map(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (!name) return E_POINTER;
    if (wcscmp(name, map->data.name)) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    *out = &map->IAppxBlockMapFile_iface;
    map_addref(map);
    return S_OK;
}

static HRESULT WINAPI map_GetFiles(IAppxBlockMapReader *iface, IAppxBlockMapFilesEnumerator **out)
{
    struct block_map *map = impl_from_map(iface);
    struct map_files *enumerator;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(enumerator = calloc(1, sizeof(*enumerator)))) return E_OUTOFMEMORY;
    enumerator->IAppxBlockMapFilesEnumerator_iface.lpVtbl = &files_vtbl;
    enumerator->ref = 1;
    enumerator->map = map;
    map_addref(map);
    *out = &enumerator->IAppxBlockMapFilesEnumerator_iface;
    return S_OK;
}

static HRESULT WINAPI map_GetHashMethod(IAppxBlockMapReader *iface, IUri **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    return CreateUri(impl_from_map(iface)->data.hash_method, 0, 0, out);
}

static HRESULT WINAPI map_GetStream(IAppxBlockMapReader *iface, IStream **out)
{
    const struct outer_block_map *map = &impl_from_map(iface)->data;

    return appx_readonly_stream_create((IUnknown *)iface, map->xml, map->xml_size, out);
}

static const IAppxBlockMapReaderVtbl map_vtbl =
{
    map_QueryInterface,
    map_AddRef,
    map_Release,
    map_GetFile,
    map_GetFiles,
    map_GetHashMethod,
    map_GetStream,
};

HRESULT appx_outer_block_map_create(struct outer_block_map *data, IAppxBlockMapReader **out)
{
    struct block_map *map;

    *out = NULL;
    if (!(map = malloc(sizeof(*map)))) return E_OUTOFMEMORY;
    map->IAppxBlockMapReader_iface.lpVtbl = &map_vtbl;
    map->IAppxBlockMapFile_iface.lpVtbl = &file_vtbl;
    map->ref = 1;
    map->data = *data;
    *data = (struct outer_block_map){0};
    appx_object_addref();
    *out = &map->IAppxBlockMapReader_iface;
    return S_OK;
}
