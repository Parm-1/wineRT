/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_APPXPACKAGING_BLOCKMAP_PRIVATE_H
#define __WINE_APPXPACKAGING_BLOCKMAP_PRIVATE_H

#include "bcrypt.h"

#define APPX_BLOCK_SIZE 65536

/* The outer profile has one STORE row and does not admit a wire Size
 * attribute on a Block. length describes the physical and decoded span. */
struct outer_map_block
{
    BYTE digest[32];
    UINT length;
};

struct outer_block_map
{
    BYTE *xml;
    SIZE_T xml_size;
    const WCHAR *hash_method;
    WCHAR *name;
    UINT lfh_size, size;
    struct outer_map_block *blocks;
    UINT block_count;
};

HRESULT appx_block_crypto_failure(NTSTATUS status);
HRESULT appx_check_block_hash(BCRYPT_ALG_HANDLE alg, const BYTE *data, UINT size, const BYTE *expected);
/* Moves the verified backing into the reader on success. */
HRESULT appx_outer_block_map_create(struct outer_block_map *map, IAppxBlockMapReader **out);

#endif
