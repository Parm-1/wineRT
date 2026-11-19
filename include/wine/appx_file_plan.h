/*
 * Wine AppX file plan transport
 *
 * Copyright 2026 Parminder Sandhal
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_APPX_FILE_PLAN_H
#define __WINE_APPX_FILE_PLAN_H

#include <string.h>
#include <windef.h>
#include <wine/server_protocol.h>

#define APPX_FILE_PLAN_VERSION          1u
#define APPX_FILE_PLAN_MAX_PATH         4095u
#define APPX_FILE_PLAN_NO_PARENT        (~0u)
#define APPX_FILE_PLAN_DIRECTORY        0x01u
#define APPX_FILE_PLAN_ENUMERATED       0x02u

/* Optional prefix to a single execute request, counted in plan_size.
 * The following plan and comparison use their original encodings. */
#define APPX_LOCALSTATE_PLAN             0x3154534cu /* LST1 */
#define APPX_LOCALSTATE_QUERY            (~0u)       /* reserved plan_size, no request data */
#define APPX_LOCALSTATE_AVAILABLE        0x04u        /* capability query reply only */
#define APPX_LOCALSTATE_DECLINED         0x08u        /* no mutation; use normal provisioning */

struct appx_localstate_plan
{
    UINT32 version;
    obj_handle_t handles[3]; /* profile, Packages, family */
};
C_ASSERT( sizeof(struct appx_localstate_plan) == 16 );

/* The plan begins at the aligned start of the request data. A plan header
 * and an optional outside-parent witness precede the entries. Each entry
 * contains its header, relative Unix path bytes (without NUL), comparison
 * descriptor, and optional DACL assignment, in order. Each variable field
 * is padded to four bytes with zeros. Its length excludes padding.
 *
 * The first entry is the package root. Other entries name an earlier
 * parent index. An enumerated directory claims a complete direct-child
 * inventory. The server must verify that claim and the authorized handles
 * and paths, including any cut at an unenumerated directory. */
struct appx_file_plan_header
{
    UINT32 version, count;
    obj_handle_t outside_parent;
    UINT32 outside_witness_size;
};

struct appx_file_plan_entry_header
{
    obj_handle_t file;
    UINT32 parent, flags;
    UINT32 path_size, witness_size, assignment_size;
};

C_ASSERT( sizeof(struct appx_file_plan_header) == 16 );
C_ASSERT( sizeof(struct appx_file_plan_entry_header) == 24 );

/* The V2 batch starts with this header and one frame per tree,
 * in catalog value-name order. Each frame is followed by the aligned
 * file plan (execute request) or undo record (saved intent), then the
 * catalog comparison padded to four bytes with zeros. */
#define APPX_FILE_BATCH_INTENT_VERSION 2u
struct appx_file_batch_intent_header
{
    UINT32 version, tree_count, reserved0, reserved1;
};

struct appx_file_intent_frame
{
    UINT32 file_size, catalog_size;
};

C_ASSERT( sizeof(struct appx_file_batch_intent_header) == 16 );
C_ASSERT( sizeof(struct appx_file_intent_frame) == 8 );

/* V3 has a physical tree table followed by a catalog retirement table.
 * A tree header precedes each aligned file plan or undo record. A binding
 * header precedes each comparison, padded to four bytes with zeros, and
 * its optional anchor. A tree's root_binding selects the catalog row
 * for reopening its node 0. Only the undo's other rows carry anchors. */
#define APPX_FILE_CONTAINED_INTENT_VERSION 3u
#define APPX_FILE_CONTAINED_MAX_COUNT      4096u
#define APPX_FILE_CONTAINED_ANCHOR_SIZE    148u

enum appx_file_contained_mode
{
    APPX_FILE_CONTAINED_REQUEST,
    APPX_FILE_CONTAINED_UNDO,
};

struct appx_file_contained_intent_header
{
    UINT32 version, tree_count, retirement_count, reserved;
};

struct appx_file_contained_tree_header
{
    UINT32 file_size, root_binding;
};

struct appx_file_contained_binding_header
{
    UINT32 comparison_size, tree_index, node_index, anchor_size;
};

C_ASSERT( sizeof(struct appx_file_contained_intent_header) == 16 );
C_ASSERT( sizeof(struct appx_file_contained_tree_header) == 8 );
C_ASSERT( sizeof(struct appx_file_contained_binding_header) == 16 );

struct appx_file_plan_cursor
{
    const unsigned char *data;
    data_size_t remaining;
    UINT32 count, index;
};

struct appx_file_plan_view
{
    struct appx_file_plan_header header;
    const void *outside_witness;
    struct appx_file_plan_cursor cursor;
};

struct appx_file_plan_entry
{
    struct appx_file_plan_entry_header header;
    const char *path;
    const void *witness, *assignment;
};

struct appx_file_contained_view
{
    struct appx_file_contained_intent_header header;
    struct appx_file_plan_cursor trees, bindings;
};

struct appx_file_contained_tree
{
    struct appx_file_contained_tree_header header;
    const void *file;
};

struct appx_file_contained_binding
{
    struct appx_file_contained_binding_header header;
    const void *comparison, *anchor;
};

static inline BOOL appx_file_plan_take( struct appx_file_plan_cursor *cursor, data_size_t size, const void **field )
{
    data_size_t padding = (4 - (size & 3)) & 3, i;

    if (size > cursor->remaining || padding > cursor->remaining - size) return FALSE;
    for (i = 0; i < padding; ++i)
        if (cursor->data[size + i]) return FALSE;

    *field = size ? cursor->data : NULL;
    cursor->data += size + padding;
    cursor->remaining -= size + padding;
    return TRUE;
}

static inline BOOL appx_file_plan_begin( const void *data, data_size_t size, struct appx_file_plan_view *view )
{
    struct appx_file_plan_view decoded;
    struct appx_file_plan_header *header = &decoded.header;

    if (!data || (ULONG_PTR)data % 4 || size < sizeof(*header) || size > APPX_RECOVERY_MAX_BYTES)
        return FALSE;
    memcpy( header, data, sizeof(*header) );
    if (header->version != APPX_FILE_PLAN_VERSION || !header->count || header->count > APPX_FILE_PLAN_MAX_ENTRIES ||
        !!header->outside_parent != !!header->outside_witness_size ||
        (header->outside_witness_size && header->outside_witness_size < sizeof(struct security_descriptor)))
        return FALSE;

    decoded.cursor = (struct appx_file_plan_cursor){(const unsigned char *)data + sizeof(*header),
                                                   size - sizeof(*header), header->count, 0};
    if (!appx_file_plan_take( &decoded.cursor, header->outside_witness_size, &decoded.outside_witness ) ||
        header->count > decoded.cursor.remaining / (sizeof(struct appx_file_plan_entry_header) +
                                                     sizeof(struct security_descriptor)))
        return FALSE;
    *view = decoded;
    return TRUE;
}

static inline BOOL appx_file_plan_next( struct appx_file_plan_cursor *cursor, struct appx_file_plan_entry *entry )
{
    struct appx_file_plan_entry decoded;
    struct appx_file_plan_entry_header *header = &decoded.header;
    struct appx_file_plan_cursor next = *cursor;
    const void *path;

    if (next.index >= next.count || next.remaining < sizeof(*header)) return FALSE;
    memcpy( header, next.data, sizeof(*header) );
    next.data += sizeof(*header);
    next.remaining -= sizeof(*header);
    if (!header->file || (header->flags & ~(APPX_FILE_PLAN_DIRECTORY | APPX_FILE_PLAN_ENUMERATED)) ||
        ((header->flags & APPX_FILE_PLAN_ENUMERATED) && !(header->flags & APPX_FILE_PLAN_DIRECTORY)) ||
        header->path_size > APPX_FILE_PLAN_MAX_PATH || header->witness_size < sizeof(struct security_descriptor) ||
        (header->assignment_size && header->assignment_size < sizeof(struct security_descriptor)))
        return FALSE;
    if (!next.index)
    {
        if (header->parent != APPX_FILE_PLAN_NO_PARENT || header->path_size ||
            !(header->flags & APPX_FILE_PLAN_DIRECTORY)) return FALSE;
    }
    else if (header->parent >= next.index || !header->path_size) return FALSE;

    if (!appx_file_plan_take( &next, header->path_size, &path ) ||
        (header->path_size && memchr( path, 0, header->path_size )) ||
        !appx_file_plan_take( &next, header->witness_size, &decoded.witness ) ||
        !appx_file_plan_take( &next, header->assignment_size, &decoded.assignment )) return FALSE;
    ++next.index;
    if (next.index == next.count && next.remaining) return FALSE;
    decoded.path = path;
    *entry = decoded;
    *cursor = next;
    return TRUE;
}

/* Check the outer envelope and size caller scratch. Only begin validates
 * the complete framing and prepares the borrowed table cursors. */
static inline BOOL appx_file_contained_read_header( const void *data, data_size_t size,
                                                   struct appx_file_contained_intent_header *header )
{
    struct appx_file_contained_intent_header decoded;
    data_size_t minimum;

    if (!data || (ULONG_PTR)data % 4 || size % 4 || size < sizeof(decoded) || size > APPX_RECOVERY_MAX_BYTES)
        return FALSE;
    memcpy( &decoded, data, sizeof(decoded) );
    if (decoded.version != APPX_FILE_CONTAINED_INTENT_VERSION || decoded.reserved ||
        !decoded.tree_count || decoded.tree_count > APPX_FILE_CONTAINED_MAX_COUNT ||
        !decoded.retirement_count || decoded.retirement_count > APPX_FILE_CONTAINED_MAX_COUNT)
        return FALSE;
    minimum = sizeof(decoded) + decoded.tree_count * (sizeof(struct appx_file_contained_tree_header) + 4) +
              decoded.retirement_count * (sizeof(struct appx_file_contained_binding_header) + 4);
    if (size < minimum) return FALSE;
    *header = decoded;
    return TRUE;
}

static inline BOOL appx_file_contained_next_tree( struct appx_file_plan_cursor *cursor,
                                                 struct appx_file_contained_tree *tree )
{
    struct appx_file_plan_cursor next = *cursor;
    struct appx_file_contained_tree decoded;
    const void *field;

    if (next.index >= next.count || !appx_file_plan_take( &next, sizeof(decoded.header), &field )) return FALSE;
    memcpy( &decoded.header, field, sizeof(decoded.header) );
    if (!decoded.header.file_size || decoded.header.file_size % 4 ||
        !appx_file_plan_take( &next, decoded.header.file_size, &decoded.file )) return FALSE;
    ++next.index;
    *tree = decoded;
    *cursor = next;
    return TRUE;
}

static inline BOOL appx_file_contained_next_binding( struct appx_file_plan_cursor *cursor,
                                                    struct appx_file_contained_binding *binding )
{
    struct appx_file_plan_cursor next = *cursor;
    struct appx_file_contained_binding decoded;
    const void *field;

    if (next.index >= next.count || !appx_file_plan_take( &next, sizeof(decoded.header), &field )) return FALSE;
    memcpy( &decoded.header, field, sizeof(decoded.header) );
    if (!decoded.header.comparison_size ||
        (decoded.header.anchor_size && decoded.header.anchor_size != APPX_FILE_CONTAINED_ANCHOR_SIZE) ||
        decoded.header.node_index >= APPX_FILE_CONTAINED_MAX_COUNT ||
        !appx_file_plan_take( &next, decoded.header.comparison_size, &decoded.comparison ) ||
        !appx_file_plan_take( &next, decoded.header.anchor_size, &decoded.anchor )) return FALSE;
    ++next.index;
    *binding = decoded;
    *cursor = next;
    return TRUE;
}

/* The input stays immutable while any view is in use. The caller supplies
 * at least tree_count scratch elements, disjoint from the input and view.
 * The scratch can be reused after this call. The trusted caller selects
 * the request or undo grammar. File, comparison and anchor semantics,
 * including each tree's actual node count, belong to the consumers. */
static inline BOOL appx_file_contained_begin( const void *data, data_size_t size,
                                             enum appx_file_contained_mode mode, UINT16 *root_bindings,
                                             UINT32 root_capacity, struct appx_file_contained_view *view )
{
    struct appx_file_contained_view decoded;
    struct appx_file_contained_binding binding;
    struct appx_file_contained_tree tree;
    struct appx_file_plan_cursor cursor;
    UINT32 i, roots_found = 0;

    if ((mode != APPX_FILE_CONTAINED_REQUEST && mode != APPX_FILE_CONTAINED_UNDO) ||
        !appx_file_contained_read_header( data, size, &decoded.header ) ||
        !root_bindings || root_capacity < decoded.header.tree_count) return FALSE;

    decoded.trees = (struct appx_file_plan_cursor){(const unsigned char *)data + sizeof(decoded.header),
                                                  size - sizeof(decoded.header), decoded.header.tree_count, 0};
    cursor = decoded.trees;
    for (i = 0; i < decoded.header.tree_count; ++i)
    {
        if (!appx_file_contained_next_tree( &cursor, &tree ) ||
            tree.header.root_binding >= decoded.header.retirement_count) return FALSE;
        root_bindings[i] = tree.header.root_binding;
    }

    decoded.trees.remaining -= cursor.remaining;
    decoded.bindings = (struct appx_file_plan_cursor){cursor.data, cursor.remaining, decoded.header.retirement_count, 0};
    cursor = decoded.bindings;
    for (i = 0; i < decoded.header.retirement_count; ++i)
    {
        BOOL designated;

        if (!appx_file_contained_next_binding( &cursor, &binding ) ||
            binding.header.tree_index >= decoded.header.tree_count) return FALSE;
        designated = root_bindings[binding.header.tree_index] == i;
        if (!!binding.header.anchor_size != (mode == APPX_FILE_CONTAINED_UNDO && !designated)) return FALSE;
        if (!designated) continue;
        if (binding.header.node_index) return FALSE;
        ++roots_found;
    }
    if (cursor.remaining || roots_found != decoded.header.tree_count) return FALSE;
    *view = decoded;
    return TRUE;
}

#endif /* __WINE_APPX_FILE_PLAN_H */
