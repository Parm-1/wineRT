/*
 * ACL inheritance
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

#include "config.h"

#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#include "object.h"
#include "thread.h"
#include "security.h"
#include "wine/rbtree.h"

struct inherited_entry
{
    struct rb_entry entry;
    struct rb_entry effective_entry;
    struct ace *ace;
};

struct acl_builder
{
    struct rb_tree tree;
    struct rb_tree effective_tree;
    struct inherited_entry *entries;
    struct acl *acl;
    struct ace *scratch;
    size_t capacity, used;
    int deduplicate;
};

static int compare_entry( const void *key, const struct rb_entry *entry )
{
    const struct ace *left = key;
    const struct ace *right = RB_ENTRY_VALUE( entry, const struct inherited_entry, entry )->ace;

    if (left->size != right->size) return left->size < right->size ? -1 : 1;
    return memcmp( left, right, left->size );
}

static int compare_effective_entry( const void *key, const struct rb_entry *entry )
{
    const struct ace *left = key;
    const struct ace *right = RB_ENTRY_VALUE( entry, const struct inherited_entry, effective_entry )->ace;
    unsigned int inheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE | INHERIT_ONLY_ACE;

    if (left->size != right->size) return left->size < right->size ? -1 : 1;
    if (left->type != right->type) return left->type < right->type ? -1 : 1;
    if ((left->flags & ~inheritance) != (right->flags & ~inheritance))
        return (left->flags & ~inheritance) < (right->flags & ~inheritance) ? -1 : 1;
    return memcmp( &left->mask, &right->mask, left->size - offsetof( struct ace, mask ) );
}

static int valid_sid( const struct sid *sid, size_t available )
{
    return available >= offsetof( struct sid, sub_auth[0] ) && sid->revision == SID_REVISION &&
           sid->sub_count <= SID_MAX_SUB_AUTHORITIES && sid_len( sid ) <= available;
}

static unsigned int map_creator( const struct sid *sid, const struct sid *owner,
                                  const struct sid *group, const struct sid **mapped )
{
    static const unsigned char creator_authority[6] = {0,0,0,0,0,3};

    *mapped = sid;
    if (sid->sub_count != 1 || memcmp( sid->id_auth, creator_authority, sizeof(creator_authority) )) return STATUS_SUCCESS;
    switch (sid->sub_auth[0])
    {
    case SECURITY_CREATOR_OWNER_RID: *mapped = owner; break;
    case SECURITY_CREATOR_GROUP_RID: *mapped = group; break;
    case SECURITY_CREATOR_OWNER_SERVER_RID:
    case SECURITY_CREATOR_GROUP_SERVER_RID:
        return STATUS_NOT_IMPLEMENTED;
    }
    return *mapped ? STATUS_SUCCESS : STATUS_INVALID_SID;
}

static unsigned int append_entry( struct acl_builder *builder, const struct ace *source,
                                  unsigned int flags, unsigned int mask, const struct sid *sid )
{
    const struct sid *old_sid = (const struct sid *)(source + 1);
    struct inherited_entry *entry;
    struct rb_entry *found;
    struct ace *ace = builder->scratch;
    unsigned int inheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
    size_t old_size = sid_len( old_sid ), new_size = sid_len( sid );
    size_t tail_size = source->size - sizeof(*source) - old_size;
    size_t size = sizeof(*ace) + new_size + tail_size;

    if (size > MAX_ACL_LEN) return STATUS_INVALID_ACL;
    *ace = *source;
    ace->flags = flags;
    ace->mask = mask;
    ace->size = size;
    memcpy( ace + 1, sid, new_size );
    memcpy( (char *)(ace + 1) + new_size, (const char *)(source + 1) + old_size, tail_size );

    if (!builder->deduplicate || ace->type == ACCESS_ALLOWED_CALLBACK_ACE_TYPE ||
        ace->type == ACCESS_DENIED_CALLBACK_ACE_TYPE)
    {
        if (size > builder->capacity - builder->used) return STATUS_INVALID_ACL;
        memcpy( (char *)builder->acl + builder->used, ace, size );
        builder->used += size;
        builder->acl->count++;
        return STATUS_SUCCESS;
    }

    /* An already-effective entry can make this copy inherit-only, but must
     * not discard permissions that still need to reach the next generation. */
    if (rb_get( &builder->tree, ace )) return STATUS_SUCCESS;
    if (!(ace->flags & INHERIT_ONLY_ACE) && (found = rb_get( &builder->effective_tree, ace )))
    {
        entry = RB_ENTRY_VALUE( found, struct inherited_entry, effective_entry );
        if ((entry->ace->flags & ace->flags & inheritance) == (ace->flags & inheritance)) return STATUS_SUCCESS;
        ace->flags |= INHERIT_ONLY_ACE;
    }
    /* Preserve encounter order; the tree never orders allow and deny entries. */
    if (rb_get( &builder->tree, ace )) return STATUS_SUCCESS;
    if (size > builder->capacity - builder->used) return STATUS_INVALID_ACL;
    entry = &builder->entries[builder->acl->count];
    entry->ace = (struct ace *)((char *)builder->acl + builder->used);
    memcpy( entry->ace, ace, size );
    rb_put( &builder->tree, entry->ace, &entry->entry );
    if (!(entry->ace->flags & INHERIT_ONLY_ACE))
        rb_put( &builder->effective_tree, entry->ace, &entry->effective_entry );
    builder->used += size;
    builder->acl->count++;
    return STATUS_SUCCESS;
}

/* Automatic file updates remove identical ordinary ACEs without coalescing
 * callback entries or changing the order of the remaining entries. */
unsigned int normalize_file_dacl( struct acl *acl )
{
    struct inherited_entry *entries;
    struct rb_tree tree;
    struct ace *source, *target, *next;
    unsigned int i, count = 0, size, removed;
    int ordinary;

    if (acl->count < 2) return STATUS_SUCCESS;
    if (!(entries = malloc( acl->count * sizeof(*entries) ))) return STATUS_NO_MEMORY;
    rb_init( &tree, compare_entry );
    source = target = ace_first( acl );
    for (i = 0; i < acl->count; i++, source = next)
    {
        next = ace_next( source );
        size = source->size;
        ordinary = source->type == ACCESS_ALLOWED_ACE_TYPE || source->type == ACCESS_DENIED_ACE_TYPE;
        if (ordinary && rb_get( &tree, source )) continue;
        memmove( target, source, size );
        if (ordinary)
        {
            entries[count].ace = target;
            rb_put( &tree, target, &entries[count].entry );
        }
        target = ace_next( target );
        count++;
    }
    removed = (char *)source - (char *)target;
    memmove( target, source, (char *)acl + acl->size - (char *)source );
    acl->size -= removed;
    acl->count = count;
    free( entries );
    return STATUS_SUCCESS;
}

/* Transform only the parent's inheritable entries. Protection, explicit
 * child entries and absent/null ACL selection belong to the caller. Returned
 * ACLs are owned allocations; borrowed input bytes are never changed. */
static unsigned int inherit_acl( const struct acl *parent, size_t size, int container, int dacl,
                                 const struct sid *owner, const struct sid *group,
                                 const struct generic_map *mapping, struct acl **result )
{
    const struct ace *ace;
    const struct sid *sid, *mapped_sid;
    struct acl_builder builder;
    unsigned int i, flags, mask, status = STATUS_SUCCESS;
    size_t available, source_size, scratch_size = sizeof(struct ace) + sizeof(struct sid);
    size_t capacity = sizeof(struct acl), entry_count = 0, entries_size;
    void *workspace;

    *result = NULL;
    if (!parent) return STATUS_SUCCESS;
    if (!mapping) return STATUS_INVALID_PARAMETER;
    if ((owner && !valid_sid( owner, sizeof(*owner) )) || (group && !valid_sid( group, sizeof(*group) )))
        return STATUS_INVALID_SID;
    if (((ULONG_PTR)parent & (sizeof(unsigned int) - 1)) || size < sizeof(*parent) ||
        parent->size < sizeof(*parent) || parent->size > size ||
        (parent->revision != ACL_REVISION && parent->revision != ACL_REVISION4)) return STATUS_INVALID_ACL;
    available = parent->size - sizeof(*parent);
    for (i = 0, ace = ace_first( parent ); i < parent->count; i++, ace = ace_next( ace ))
    {
        if (available < sizeof(*ace) || ace->size < sizeof(*ace) || ace->size > available ||
            ace->size % sizeof(unsigned int))
            return STATUS_INVALID_ACL;
        available -= ace->size;
        if (!(ace->flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE))) continue;
        if (!container && !(ace->flags & OBJECT_INHERIT_ACE)) continue;
        if (container && !(ace->flags & CONTAINER_INHERIT_ACE) && (ace->flags & NO_PROPAGATE_INHERIT_ACE)) continue;
        if (dacl)
        {
            switch (ace->type)
            {
            case ACCESS_ALLOWED_ACE_TYPE:
            case ACCESS_DENIED_ACE_TYPE:
            case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
            case ACCESS_DENIED_CALLBACK_ACE_TYPE:
                break;
            default:
                return STATUS_NOT_IMPLEMENTED;
            }
        }
        else if (ace->type != SYSTEM_AUDIT_ACE_TYPE) return STATUS_NOT_IMPLEMENTED;
        sid = (const struct sid *)(ace + 1);
        if (!valid_sid( sid, ace->size - sizeof(*ace) )) return STATUS_INVALID_ACL;
        /* A replacement SID cannot exceed the largest valid Windows SID. */
        source_size = ace->size - sid_len( sid ) + sizeof(struct sid);
        if (source_size > scratch_size) scratch_size = source_size;
        capacity += 2 * source_size;
        entry_count += 2;
    }
    capacity = min( capacity, MAX_ACL_LEN );
    scratch_size = (scratch_size + sizeof(unsigned int) - 1) & ~(sizeof(unsigned int) - 1);
    entries_size = dacl ? entry_count * sizeof(*builder.entries) : 0;
    if (!(workspace = malloc( entries_size + scratch_size + capacity ))) return STATUS_NO_MEMORY;
    builder.entries = workspace;
    builder.scratch = (struct ace *)((char *)workspace + entries_size);
    builder.acl = (struct acl *)((char *)builder.scratch + scratch_size);
    builder.capacity = capacity;
    builder.used = sizeof(*builder.acl);
    builder.deduplicate = dacl;
    memset( builder.acl, 0, sizeof(*builder.acl) );
    builder.acl->revision = parent->revision;
    rb_init( &builder.tree, compare_entry );
    rb_init( &builder.effective_tree, compare_effective_entry );

    for (i = 0, ace = ace_first( parent ); i < parent->count; i++, ace = ace_next( ace ))
    {
        flags = ace->flags;
        if (!(flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE))) continue;
        if (!container && !(flags & OBJECT_INHERIT_ACE)) continue;
        if (container && !(flags & CONTAINER_INHERIT_ACE) && (flags & NO_PROPAGATE_INHERIT_ACE)) continue;
        sid = (const struct sid *)(ace + 1);
        if (dacl) flags |= INHERITED_ACE;
        if (container && !(flags & CONTAINER_INHERIT_ACE))
        {
            status = append_entry( &builder, ace, flags | INHERIT_ONLY_ACE, ace->mask, sid );
            if (status) break;
            continue;
        }
        flags &= ~INHERIT_ONLY_ACE;
        if (!container || (flags & NO_PROPAGATE_INHERIT_ACE))
            flags &= ~(OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE);
        if ((status = map_creator( sid, owner, group, &mapped_sid ))) break;
        mask = map_access( ace->mask, mapping );
        if ((flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) &&
            (mask != ace->mask || mapped_sid != sid))
        {
            unsigned int effective = flags & ~(OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);

            if ((status = append_entry( &builder, ace, effective, mask, mapped_sid ))) break;
            status = append_entry( &builder, ace, flags | INHERIT_ONLY_ACE, ace->mask, sid );
        }
        else status = append_entry( &builder, ace, flags, mask, mapped_sid );
        if (status) break;
    }
    if (!status)
    {
        builder.acl->size = builder.used;
        if ((*result = malloc( builder.used ))) memcpy( *result, builder.acl, builder.used );
        else status = STATUS_NO_MEMORY;
    }
    free( workspace );
    return status;
}

unsigned int inherit_dacl( const struct acl *parent, size_t size, int container,
                           const struct sid *owner, const struct sid *group,
                           const struct generic_map *mapping, struct acl **result )
{
    return inherit_acl( parent, size, container, 1, owner, group, mapping, result );
}

unsigned int inherit_sacl( const struct acl *parent, size_t size, int container,
                           const struct sid *owner, const struct sid *group,
                           const struct generic_map *mapping, struct acl **result )
{
    return inherit_acl( parent, size, container, 0, owner, group, mapping, result );
}
