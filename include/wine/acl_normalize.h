/*
 * File DACL normalization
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
 */

#ifndef __WINE_ACL_NORMALIZE_H
#define __WINE_ACL_NORMALIZE_H

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <ntstatus.h>
#include <windef.h>
#include "wine/rbtree.h"

struct wine_file_ace_entry
{
    struct rb_entry entry;
    const unsigned char *ace;
};

static inline WORD wine_file_acl_word( const unsigned char *bytes )
{
    WORD value;

    memcpy( &value, bytes, sizeof(value) );
    return value;
}

static inline int wine_compare_file_ace( const void *key, const struct rb_entry *entry )
{
    const unsigned char *left = key;
    const unsigned char *right = RB_ENTRY_VALUE( entry, const struct wine_file_ace_entry, entry )->ace;
    WORD left_size = wine_file_acl_word( left + offsetof( ACE_HEADER, AceSize ) );
    WORD right_size = wine_file_acl_word( right + offsetof( ACE_HEADER, AceSize ) );

    if (left_size != right_size) return left_size < right_size ? -1 : 1;
    return memcmp( left, right, left_size );
}

/* For an already validated mutable native-endian ACL. Keep the first copy
 * of each identical ordinary allow or deny ACE and retain the unused bytes
 * after the last ACE. Callback ACEs are never removed. */
static inline unsigned int wine_normalize_file_dacl( void *data )
{
    unsigned char *acl = data, *source = acl + sizeof(ACL), *target = source;
    WORD count = wine_file_acl_word( acl + offsetof( ACL, AceCount ) );
    WORD acl_size = wine_file_acl_word( acl + offsetof( ACL, AclSize ) );
    struct wine_file_ace_entry *entries;
    struct rb_tree tree;
    unsigned int i;
    WORD retained = 0;

    if (count < 2) return STATUS_SUCCESS;
    if (!(entries = malloc( count * sizeof(*entries) ))) return STATUS_NO_MEMORY;
    rb_init( &tree, wine_compare_file_ace );
    for (i = 0; i < count; ++i)
    {
        WORD size = wine_file_acl_word( source + offsetof( ACE_HEADER, AceSize ) );
        unsigned char type = source[offsetof( ACE_HEADER, AceType )];
        int ordinary = type == ACCESS_ALLOWED_ACE_TYPE || type == ACCESS_DENIED_ACE_TYPE;

        if (!ordinary || !rb_get( &tree, source ))
        {
            memmove( target, source, size );
            if (ordinary)
            {
                entries[retained].ace = target;
                rb_put( &tree, target, &entries[retained].entry );
            }
            target += size;
            ++retained;
        }
        source += size;
    }
    memmove( target, source, acl + acl_size - source );
    acl_size -= source - target;
    memcpy( acl + offsetof( ACL, AclSize ), &acl_size, sizeof(acl_size) );
    memcpy( acl + offsetof( ACL, AceCount ), &retained, sizeof(retained) );
    free( entries );
    return STATUS_SUCCESS;
}

#endif  /* __WINE_ACL_NORMALIZE_H */
