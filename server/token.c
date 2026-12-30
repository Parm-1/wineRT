/*
 * Tokens
 *
 * Copyright (C) 1998 Alexandre Julliard
 * Copyright (C) 2003 Mike McCormack
 * Copyright (C) 2005 Robert Shearman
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

#include "config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/types.h>
#include <unistd.h>

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"
/* The autoconf version string conflicts with the Windows PACKAGE_VERSION type. */
#undef PACKAGE_VERSION
#include "appmodel.h"
#include "wine/appmodel.h"

#include "handle.h"
#include "file.h"
#include "thread.h"
#include "process.h"
#include "request.h"
#include "security.h"
#include "condition.h"
#include "unicode.h"

#define MAX_SUBAUTH_COUNT 1

const struct luid SeIncreaseQuotaPrivilege        = {  5, 0 };
const struct luid SeTcbPrivilege                  = {  7, 0 };
const struct luid SeSecurityPrivilege             = {  8, 0 };
const struct luid SeTakeOwnershipPrivilege        = {  9, 0 };
const struct luid SeLoadDriverPrivilege           = { 10, 0 };
const struct luid SeSystemProfilePrivilege        = { 11, 0 };
const struct luid SeSystemtimePrivilege           = { 12, 0 };
const struct luid SeProfileSingleProcessPrivilege = { 13, 0 };
const struct luid SeIncreaseBasePriorityPrivilege = { 14, 0 };
const struct luid SeCreatePagefilePrivilege       = { 15, 0 };
const struct luid SeBackupPrivilege               = { 17, 0 };
const struct luid SeRestorePrivilege              = { 18, 0 };
const struct luid SeShutdownPrivilege             = { 19, 0 };
const struct luid SeDebugPrivilege                = { 20, 0 };
const struct luid SeSystemEnvironmentPrivilege    = { 22, 0 };
const struct luid SeChangeNotifyPrivilege         = { 23, 0 };
const struct luid SeRemoteShutdownPrivilege       = { 24, 0 };
const struct luid SeUndockPrivilege               = { 25, 0 };
const struct luid SeManageVolumePrivilege         = { 28, 0 };
const struct luid SeImpersonatePrivilege          = { 29, 0 };
const struct luid SeCreateGlobalPrivilege         = { 30, 0 };

struct sid_attrs
{
    const struct sid *sid;
    unsigned int      attrs;
};

const struct sid world_sid = { SID_REVISION, 1, SECURITY_WORLD_SID_AUTHORITY, { SECURITY_WORLD_RID } };
const struct sid local_system_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_LOCAL_SYSTEM_RID } };
const struct sid local_user_sid = { SID_REVISION, 5, SECURITY_NT_AUTHORITY, { SECURITY_NT_NON_UNIQUE, 0, 0, 0, 1000 } };
const struct sid builtin_admins_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS } };
const struct sid builtin_users_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS } };
const struct sid domain_users_sid = { SID_REVISION, 5, SECURITY_NT_AUTHORITY, { SECURITY_NT_NON_UNIQUE, 0, 0, 0, DOMAIN_GROUP_RID_USERS } };

static const struct sid local_sid = { SID_REVISION, 1, SECURITY_LOCAL_SID_AUTHORITY, { SECURITY_LOCAL_RID } };
static const struct sid interactive_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_INTERACTIVE_RID } };
static const struct sid anonymous_logon_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_ANONYMOUS_LOGON_RID } };
static const struct sid authenticated_user_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_AUTHENTICATED_USER_RID } };
static const struct sid high_label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { SECURITY_MANDATORY_HIGH_RID } };
static const struct sid owner_rights_sid = { SID_REVISION, 1, SECURITY_CREATOR_SID_AUTHORITY, { SECURITY_CREATOR_OWNER_RIGHTS_RID } };

static struct luid prev_luid_value = { 1000, 0 };

static const WCHAR token_name[] = {'T','o','k','e','n'};

struct type_descr token_type =
{
    { token_name, sizeof(token_name) },   /* name */
    TOKEN_ALL_ACCESS | SYNCHRONIZE,       /* valid_access */
    {                                     /* mapping */
        STANDARD_RIGHTS_READ | TOKEN_QUERY_SOURCE | TOKEN_QUERY | TOKEN_DUPLICATE,
        STANDARD_RIGHTS_WRITE | TOKEN_ADJUST_SESSIONID | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_GROUPS
        | TOKEN_ADJUST_PRIVILEGES,
        STANDARD_RIGHTS_EXECUTE | TOKEN_IMPERSONATE | TOKEN_ASSIGN_PRIMARY,
        TOKEN_ALL_ACCESS
    },
};

/* Full-trust package identity is metadata, not an AppContainer security token.
 * Duplicated tokens share this immutable snapshot, independently of processes
 * and of later package registration changes. */
struct token_package
{
    unsigned int refs;
    data_size_t full_name_size;
    data_size_t app_id_size;
    data_size_t size;
    data_size_t family_size;
    data_size_t graph_size;
    bool checked_loose;
    struct wine_package_graph *graph;
    WCHAR data[];
};

static void release_package( struct token_package *package )
{
    if (package && !--package->refs)
    {
        free( package->graph );
        free( package );
    }
}

struct token
{
    struct object  obj;             /* object header */
    struct luid    token_id;        /* system-unique id of token */
    struct luid    modified_id;     /* new id allocated every time token is modified */
    struct list    privileges;      /* privileges available to the token */
    struct list    groups;          /* groups that the user of this token belongs to (sid_and_attributes) */
    struct sid    *user;            /* SID of user this token represents */
    struct sid    *owner;           /* SID of owner */
    struct sid    *primary_group;   /* SID of user's primary group */
    unsigned int   primary;         /* is this a primary or impersonation token? */
    unsigned int   session_id;      /* token session id */
    struct acl    *default_dacl;    /* the default DACL to assign to objects created by this user */
    int            impersonation_level; /* impersonation level this token is capable of if non-primary token */
    int            elevation;       /* elevation type */
    struct list    kernel_object;   /* list of kernel object pointers */
    struct token_package *package;   /* owned immutable package identity */
    struct dir    *launch_root;      /* retained only by the one-shot activation token */
    struct file   *launch_image;
    UINT64         launch_generation;
    bool           launch_com;
    GUID           launch_clsid;
};

struct privilege
{
    struct list entry;
    struct luid luid;
    unsigned    enabled  : 1; /* is the privilege currently enabled? */
    unsigned    def      : 1; /* is the privilege enabled by default? */
};

struct group
{
    struct list    entry;
    unsigned int   attrs;
    struct sid     sid;
};

static void token_dump( struct object *obj, int verbose );
static void token_destroy( struct object *obj );
static int token_set_sd( struct object *obj, const struct security_descriptor *sd,
                         unsigned int set_info );
static struct list *token_get_kernel_obj_list( struct object *obj );

static const struct object_ops token_ops =
{
    .size    = sizeof(struct token),
    .type    = &token_type,
    .dump    = token_dump,
    .set_sd  = token_set_sd,
    .get_kernel_obj_list = token_get_kernel_obj_list,
    .destroy = token_destroy,
};

static void token_dump( struct object *obj, int verbose )
{
    struct token *token = (struct token *)obj;
    assert( obj->ops == &token_ops );
    fprintf( stderr, "Token id=%d.%u primary=%u impersonation level=%d\n", token->token_id.high_part,
             token->token_id.low_part, token->primary, token->impersonation_level );
}

static int token_set_sd( struct object *obj, const struct security_descriptor *sd,
                         unsigned int set_info )
{
    return default_set_sd( obj, sd, set_info & ~LABEL_SECURITY_INFORMATION );
}

static struct list *token_get_kernel_obj_list( struct object *obj )
{
    struct token *token = (struct token *)obj;
    return &token->kernel_object;
}

void security_set_thread_token( struct thread *thread, obj_handle_t handle )
{
    if (!handle)
    {
        if (thread->token)
            release_object( thread->token );
        thread->token = NULL;
    }
    else
    {
        struct token *token = (struct token *)get_handle_obj( current->process,
                                                              handle,
                                                              TOKEN_IMPERSONATE,
                                                              &token_ops );
        if (token)
        {
            if (thread->token)
                release_object( thread->token );
            thread->token = token;
        }
    }
}

const struct sid *security_unix_uid_to_sid( uid_t uid )
{
    /* very simple mapping: either the current user or not the current user */
    if (uid == getuid())
        return &local_user_sid;
    else
        return &anonymous_logon_sid;
}

static int acl_is_valid( const struct acl *acl, data_size_t size )
{
    ULONG i;
    const struct ace *ace;

    if (size < sizeof(*acl) || acl->size < sizeof(*acl) || acl->size > size) return FALSE;

    size = acl->size - sizeof(*acl);

    for (i = 0, ace = ace_first( acl ); i < acl->count; i++, ace = ace_next( ace ))
    {
        if (size < sizeof(*ace) || ace->size < sizeof(*ace) || size < ace->size) return FALSE;
        size -= ace->size;
        switch (ace->type)
        {
        case ACCESS_DENIED_ACE_TYPE:
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
        case SYSTEM_AUDIT_ACE_TYPE:
        case SYSTEM_ALARM_ACE_TYPE:
        case SYSTEM_MANDATORY_LABEL_ACE_TYPE:
            break;
        default:
            return FALSE;
        }
        if (!sid_valid_size( (const struct sid *)(ace + 1), ace->size - sizeof(*ace) )) return FALSE;
    }
    return TRUE;
}

static unsigned int get_sid_count( const struct sid *sid, data_size_t size )
{
    unsigned int count;

    for (count = 0; sid_valid_size( sid, size ); count++)
    {
        size -= sid_len( sid );
        sid = (const struct sid *)((char *)sid + sid_len( sid ));
    }
    return count;
}

/* checks whether all members of a security descriptor fit inside the size
 * of memory specified, returning the corresponding request status */
unsigned int sd_get_validation_status( const struct security_descriptor *sd, data_size_t size )
{
    size_t offset = sizeof(struct security_descriptor);
    const struct sid *group;
    const struct sid *owner;
    const struct acl *sacl;
    const struct acl *dacl;
    int dummy;

    if (size < offset) return STATUS_ACCESS_VIOLATION;

    if (sd->owner_len >= offsetof(struct sid, sub_auth[255])) return STATUS_ACCESS_VIOLATION;
    if (sd->owner_len > size - offset) return STATUS_ACCESS_VIOLATION;
    owner = sd_get_owner( sd );
    offset += sd->owner_len;
    if (owner && !sid_valid_size( owner, sd->owner_len )) return STATUS_ACCESS_VIOLATION;

    if (sd->group_len >= offsetof(struct sid, sub_auth[255])) return STATUS_ACCESS_VIOLATION;
    if (sd->group_len > size - offset) return STATUS_ACCESS_VIOLATION;
    group = sd_get_group( sd );
    offset += sd->group_len;
    if (group && !sid_valid_size( group, sd->group_len )) return STATUS_ACCESS_VIOLATION;

    if (sd->sacl_len >= MAX_ACL_LEN) return STATUS_INVALID_ACL;
    if (sd->sacl_len > size - offset) return STATUS_ACCESS_VIOLATION;
    sacl = sd_get_sacl( sd, &dummy );
    if (sacl && !acl_is_valid( sacl, sd->sacl_len )) return STATUS_INVALID_ACL;
    offset += sd->sacl_len;

    if (sd->dacl_len >= MAX_ACL_LEN) return STATUS_INVALID_ACL;
    if (sd->dacl_len > size - offset) return STATUS_ACCESS_VIOLATION;
    dacl = sd_get_dacl( sd, &dummy );
    if (dacl && !acl_is_valid( dacl, sd->dacl_len )) return STATUS_INVALID_ACL;

    return STATUS_SUCCESS;
}

/* checks whether all members of a security descriptor fit inside the size
 * of memory specified */
int sd_is_valid( const struct security_descriptor *sd, data_size_t size )
{
    return sd_get_validation_status( sd, size ) == STATUS_SUCCESS;
}

/* extract security labels from SACL */
struct acl *extract_security_labels( const struct acl *sacl )
{
    size_t size = sizeof(*sacl);
    const struct ace *ace;
    struct ace *label_ace;
    unsigned int i, count = 0;
    struct acl *label_acl;

    for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
    {
        if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
        {
            size += ace->size;
            count++;
        }
    }

    label_acl = mem_alloc( size );
    if (!label_acl) return NULL;

    label_acl->revision = sacl->revision;
    label_acl->pad1     = 0;
    label_acl->size     = size;
    label_acl->count    = count;
    label_acl->pad2     = 0;

    label_ace = ace_first( label_acl );
    for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
        if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            label_ace = mem_append( label_ace, ace, ace->size );

    return label_acl;
}

/* replace security labels in an existing SACL */
struct acl *replace_security_labels( const struct acl *old_sacl, const struct acl *new_sacl )
{
    const struct ace *ace;
    struct ace *replaced_ace;
    unsigned int i, count = 0;
    unsigned char revision = ACL_REVISION;
    struct acl *replaced_acl;
    data_size_t size = sizeof(*replaced_acl);

    if (old_sacl)
    {
        revision = max( revision, old_sacl->revision );
        for (i = 0, ace = ace_first( old_sacl ); i < old_sacl->count; i++, ace = ace_next( ace ))
        {
            if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
            size += ace->size;
            count++;
        }
    }

    if (new_sacl)
    {
        revision = max( revision, new_sacl->revision );
        for (i = 0, ace = ace_first( new_sacl ); i < new_sacl->count; i++, ace = ace_next( ace ))
        {
            if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
            size += ace->size;
            count++;
        }
    }
    if (size > MAX_ACL_LEN)
    {
        set_error( STATUS_INVALID_ACL );
        return NULL;
    }

    replaced_acl = mem_alloc( size );
    if (!replaced_acl) return NULL;

    replaced_acl->revision = revision;
    replaced_acl->pad1     = 0;
    replaced_acl->size     = size;
    replaced_acl->count    = count;
    replaced_acl->pad2     = 0;

    replaced_ace = (struct ace *)(replaced_acl + 1);
    if (old_sacl)
    {
        for (i = 0, ace = ace_first( old_sacl ); i < old_sacl->count; i++, ace = ace_next( ace ))
            if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                replaced_ace = mem_append( replaced_ace, ace, ace->size );
    }

    if (new_sacl)
    {
        for (i = 0, ace = ace_first( new_sacl ); i < new_sacl->count; i++, ace = ace_next( ace ))
            if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                replaced_ace = mem_append( replaced_ace, ace, ace->size );
    }

    return replaced_acl;
}

static inline int is_equal_luid( struct luid luid1, struct luid luid2 )
{
    return (luid1.low_part == luid2.low_part && luid1.high_part == luid2.high_part);
}

void allocate_luid( struct luid *luid )
{
    prev_luid_value.low_part++;
    *luid = prev_luid_value;
}

DECL_HANDLER( allocate_locally_unique_id )
{
    allocate_luid( &reply->luid );
}

static inline struct luid_attr luid_and_attr_from_privilege( const struct privilege *in )
{
    struct luid_attr ret = { in->luid };

    ret.attrs = (in->enabled ? SE_PRIVILEGE_ENABLED : 0) |
                (in->def ? SE_PRIVILEGE_ENABLED_BY_DEFAULT : 0);
    return ret;
}

static struct privilege *privilege_add( struct token *token, struct luid luid, int enabled )
{
    struct privilege *privilege = mem_alloc( sizeof(*privilege) );
    if (privilege)
    {
        privilege->luid = luid;
        privilege->def = privilege->enabled = (enabled != 0);
        list_add_tail( &token->privileges, &privilege->entry );
    }
    return privilege;
}

static inline void privilege_remove( struct privilege *privilege )
{
    list_remove( &privilege->entry );
    free( privilege );
}

static void token_destroy( struct object *obj )
{
    struct token* token;
    struct list *cursor, *cursor_next;

    assert( obj->ops == &token_ops );
    token = (struct token *)obj;

    free( token->user );
    free( token->owner );
    free( token->primary_group );

    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->privileges )
    {
        struct privilege *privilege = LIST_ENTRY( cursor, struct privilege, entry );
        privilege_remove( privilege );
    }

    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->groups )
    {
        struct group *group = LIST_ENTRY( cursor, struct group, entry );
        list_remove( &group->entry );
        free( group );
    }

    free( token->default_dacl );
    release_package( token->package );
    if (token->launch_root) release_object( token->launch_root );
    if (token->launch_image) release_object( token->launch_image );
}

/* creates a new token.
 *  groups may be NULL if group_count is 0.
 *  privs may be NULL if priv_count is 0.
 *  default_dacl may be NULL, indicating that all objects created by the user
 *   are unsecured.
 *  modified_id may be NULL, indicating that a new modified_id luid should be
 *   allocated.
 */
static struct token *create_token( unsigned int primary, unsigned int session_id, const struct sid *user,
                                   const struct sid *owner, const struct sid *primary_group,
                                   const struct sid_attrs *groups, unsigned int group_count,
                                   const struct luid_attr *privs, unsigned int priv_count,
                                   const struct acl *default_dacl, const struct luid *modified_id,
                                   int impersonation_level, int elevation )
{
    struct token *token = alloc_object( &token_ops );
    if (token)
    {
        unsigned int i;

        allocate_luid( &token->token_id );
        if (modified_id)
            token->modified_id = *modified_id;
        else
            allocate_luid( &token->modified_id );
        list_init( &token->privileges );
        list_init( &token->groups );
        list_init( &token->kernel_object );
        token->primary = primary;
        token->session_id = session_id;
        /* primary tokens don't have impersonation levels */
        if (primary)
            token->impersonation_level = -1;
        else
            token->impersonation_level = impersonation_level;
        token->default_dacl = NULL;
        token->elevation = elevation;
        token->package = NULL;
        token->launch_root = NULL;
        token->launch_image = NULL;
        token->launch_generation = 0;
        token->launch_com = false;

        /* copy user */
        token->user = memdup( user, sid_len( user ));
        if (!token->user)
        {
            release_object( token );
            return NULL;
        }

        /* copy owner */
        token->owner = memdup( owner, sid_len( owner ));
        if (!token->owner)
        {
            release_object( token );
            return NULL;
        }

        /* copy primary group */
        token->primary_group = memdup( primary_group, sid_len( primary_group ));
        if (!token->primary_group)
        {
            release_object( token );
            return NULL;
        }

        /* copy groups */
        for (i = 0; i < group_count; i++)
        {
            size_t size = offsetof( struct group, sid.sub_auth[groups[i].sid->sub_count] );
            struct group *group = mem_alloc( size );

            if (!group)
            {
                release_object( token );
                return NULL;
            }
            group->attrs = groups[i].attrs;
            copy_sid( &group->sid, groups[i].sid );
            list_add_tail( &token->groups, &group->entry );
        }

        /* copy privileges */
        for (i = 0; i < priv_count; i++)
        {
            /* note: we don't check uniqueness: the caller must make sure
             * privs doesn't contain any duplicate luids */
            if (!privilege_add( token, privs[i].luid, privs[i].attrs & SE_PRIVILEGE_ENABLED ))
            {
                release_object( token );
                return NULL;
            }
        }

        if (default_dacl)
        {
            token->default_dacl = memdup( default_dacl, default_dacl->size );
            if (!token->default_dacl)
            {
                release_object( token );
                return NULL;
            }
        }
    }
    return token;
}

static int filter_group( struct group *group, const struct sid *filter, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; i++)
    {
        if (equal_sid( &group->sid, filter )) return 1;
        filter = (const struct sid *)((char *)filter + sid_len( filter ));
    }

    return 0;
}

static int filter_privilege( struct privilege *privilege, const struct luid_attr *filter, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; i++)
        if (is_equal_luid( privilege->luid, filter[i].luid )) return 1;

    return 0;
}

struct token *token_duplicate( struct token *src_token, unsigned primary,
                               int impersonation_level, const struct security_descriptor *sd,
                               const struct luid_attr *remove_privs, unsigned int remove_priv_count,
                               const struct sid *remove_groups, unsigned int remove_group_count)
{
    const struct luid *modified_id =
        primary || (impersonation_level == src_token->impersonation_level) ?
            &src_token->modified_id : NULL;
    struct token *token = NULL;
    struct privilege *privilege;
    struct group *group;

    if (!primary &&
        (impersonation_level < SecurityAnonymous ||
         impersonation_level > SecurityDelegation ||
         (!src_token->primary && (impersonation_level > src_token->impersonation_level))))
    {
        set_error( STATUS_BAD_IMPERSONATION_LEVEL );
        return NULL;
    }

    token = create_token( primary, src_token->session_id, src_token->user, src_token->owner,
                          src_token->primary_group, NULL, 0, NULL, 0, src_token->default_dacl,
                          modified_id, impersonation_level, src_token->elevation );
    if (!token) return token;

    if ((token->package = src_token->package)) token->package->refs++;

    /* copy groups */
    LIST_FOR_EACH_ENTRY( group, &src_token->groups, struct group, entry )
    {
        size_t size = offsetof( struct group, sid.sub_auth[group->sid.sub_count] );
        struct group *newgroup = mem_alloc( size );
        if (!newgroup)
        {
            release_object( token );
            return NULL;
        }
        memcpy( newgroup, group, size );
        if (filter_group( group, remove_groups, remove_group_count ))
        {
            newgroup->attrs &= ~(SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT);
            newgroup->attrs |= SE_GROUP_USE_FOR_DENY_ONLY;
        }
        list_add_tail( &token->groups, &newgroup->entry );
    }

    /* copy privileges */
    LIST_FOR_EACH_ENTRY( privilege, &src_token->privileges, struct privilege, entry )
    {
        if (filter_privilege( privilege, remove_privs, remove_priv_count )) continue;
        if (!privilege_add( token, privilege->luid, privilege->enabled ))
        {
            release_object( token );
            return NULL;
        }
    }

    if (sd) default_set_sd( &token->obj, sd, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                            DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION );

    if (src_token->obj.sd)
    {
        const struct acl *sacl;
        const struct ace *ace;
        unsigned int i;
        int present;

        sacl = sd_get_sacl( src_token->obj.sd, &present );
        if (present)
        {
            for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
            {
                if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
                token_assign_label( token, (const struct sid *)(ace + 1) );
            }
        }
    }

    return token;
}

static struct acl *create_default_dacl( const struct sid *user )
{
    struct ace *ace;
    struct acl *default_dacl;
    size_t default_dacl_size = sizeof(*default_dacl) + 2 * sizeof(*ace) +
                               sid_len( &local_system_sid ) + sid_len( user );

    default_dacl = mem_alloc( default_dacl_size );
    if (!default_dacl) return NULL;

    default_dacl->revision = ACL_REVISION;
    default_dacl->pad1     = 0;
    default_dacl->size     = default_dacl_size;
    default_dacl->count    = 2;
    default_dacl->pad2     = 0;

    /* GENERIC_ALL for Local System */
    ace = set_ace( ace_first( default_dacl ), &local_system_sid, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    /* GENERIC_ALL for specified user */
    set_ace( ace_next( ace ), user, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );

    return default_dacl;
}

struct sid_data
{
    SID_IDENTIFIER_AUTHORITY idauth;
    int count;
    unsigned int subauth[MAX_SUBAUTH_COUNT];
};

static struct security_descriptor *create_security_label_sd( struct token *token, const struct sid *label_sid )
{
    size_t sid_size = sid_len( label_sid ), sacl_size, sd_size;
    struct security_descriptor *sd;
    struct acl *sacl;

    sacl_size = sizeof(*sacl) + sizeof(struct ace) + sid_size;
    sd_size = sizeof(struct security_descriptor) + sacl_size;
    if (!(sd = mem_alloc( sd_size )))
        return NULL;

    sd->control   = SE_SACL_PRESENT;
    sd->owner_len = 0;
    sd->group_len = 0;
    sd->sacl_len  = sacl_size;
    sd->dacl_len  = 0;

    sacl = (struct acl *)(sd + 1);
    sacl->revision = ACL_REVISION;
    sacl->pad1     = 0;
    sacl->size     = sacl_size;
    sacl->count    = 1;
    sacl->pad2     = 0;

    set_ace( ace_first( sacl ), label_sid, SYSTEM_MANDATORY_LABEL_ACE_TYPE, 0,
             SYSTEM_MANDATORY_LABEL_NO_WRITE_UP );
    assert( sd_is_valid( sd, sd_size ) );
    return sd;
}

int token_assign_label( struct token *token, const struct sid *label )
{
    struct security_descriptor *sd;
    int ret = 0;

    if ((sd = create_security_label_sd( token, label )))
    {
        ret = set_sd_defaults_from_token( &token->obj, sd, LABEL_SECURITY_INFORMATION, token );
        free( sd );
    }

    return ret;
}

struct token *get_token_obj( struct process *process, obj_handle_t handle, unsigned int access )
{
    return (struct token *)get_handle_obj( process, handle, access, &token_ops );
}

static int package_string_valid( const WCHAR *str, data_size_t size, data_size_t max_len )
{
    data_size_t i, len = size / sizeof(*str);

    if (size % sizeof(*str) || !len || len > max_len + 1 || str[len - 1]) return 0;
    for (i = 0; i < len - 1; i++) if (!str[i]) return 0;
    return 1;
}

static data_size_t package_family_name( const WCHAR *name, data_size_t size, WCHAR *family )
{
    data_size_t i, length = size / sizeof(WCHAR) - 1, first = length, last = length;

    for (i = 0; i < length; i++)
        if (name[i] == '_')
        {
            if (first == length) first = i;
            last = i;
        }
    if (!first || first == length || first == last || last == length - 1 ||
        first + length - last > PACKAGE_FAMILY_NAME_MAX_LENGTH) return 0;
    memcpy( family, name, first * sizeof(WCHAR) );
    memcpy( family + first, name + last, (length - last + 1) * sizeof(WCHAR) );
    return (first + length - last + 1) * sizeof(WCHAR);
}

struct package_condition_context
{
    struct token *token;
    struct condition_value values[3];
};

static int package_condition_lookup( void *data, enum condition_scope scope, const WCHAR *name,
                                     size_t length, struct condition_attribute *attribute )
{
    static const WCHAR sysappid[] = {'W','I','N',':','/','/','S','Y','S','A','P','P','I','D'};
    struct package_condition_context *context = data;

    if (scope != CONDITION_LOCAL || length != ARRAY_SIZE(sysappid) ||
        memicmp_strW( name, sysappid, sizeof(sysappid) )) return -2;
    attribute->values = context->values;
    attribute->count = ARRAY_SIZE(context->values);
    attribute->case_sensitive = 0;
    return 1;
}

static int package_condition_compare( void *data, const WCHAR *left, const WCHAR *right, size_t length )
{
    return memicmp_strW( left, right, length * sizeof(WCHAR) );
}

static enum condition_result package_condition_member( void *data, int device, const void *sid, size_t size )
{
    struct package_condition_context *context = data;

    if (device) return CONDITION_UNKNOWN;
    return token_sid_present( context->token, sid, FALSE ) ? CONDITION_TRUE : CONDITION_FALSE;
}

int token_has_package( struct token *token )
{
    return !!token->package;
}

static void clear_token_package( struct token *token )
{
    release_package( token->package );
    token->package = NULL;
    allocate_luid( &token->modified_id );
}

/* Apply the image's association to a new process token. Ordinary token
 * duplication retains the immutable package snapshot and does not call this. */
int token_filter_package( struct token *token, const struct security_descriptor *sd )
{
    const struct token_package *package = token->package;
    struct package_condition_context data = { .token = token };
    struct condition_context context = { &data, package_condition_lookup,
                                        package_condition_member, package_condition_compare };
    const struct acl *dacl;
    const struct ace *ace;
    enum condition_result result;
    enum condition_status status;
    unsigned int i, offset;
    int present;

    if (!package) return 1;
    data.values[0].type = data.values[1].type = data.values[2].type = CONDITION_STRING;
    data.values[0].u.bytes.data = package->data;
    data.values[0].u.bytes.size = package->full_name_size - sizeof(WCHAR);
    data.values[1].u.bytes.data = (const char *)package->data + package->full_name_size;
    data.values[1].u.bytes.size = package->app_id_size - sizeof(WCHAR);
    data.values[2].u.bytes.data = (const char *)package->data + package->size;
    data.values[2].u.bytes.size = package->family_size - sizeof(WCHAR);
    if (sd && (dacl = sd_get_dacl( sd, &present )) && present)
    {
        for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
        {
            const struct sid *sid = (const struct sid *)(ace + 1);

            if (ace->type != ACCESS_ALLOWED_CALLBACK_ACE_TYPE || (ace->flags & INHERIT_ONLY_ACE)) continue;
            if (ace->size < sizeof(*ace) || !sid_valid_size( sid, ace->size - sizeof(*ace) )) continue;
            offset = sizeof(*ace) + sid_len( sid );
            status = evaluate_condition( (const char *)ace + offset, ace->size - offset, &context, &result );
            if (status == CONDITION_NO_MEMORY)
            {
                set_error( STATUS_NO_MEMORY );
                return 0;
            }
            if (status == CONDITION_UNSUPPORTED)
            {
                set_error( STATUS_NOT_IMPLEMENTED );
                return 0;
            }
            if (status == CONDITION_SUCCESS && result == CONDITION_TRUE) return 1;
        }
    }
    clear_token_package( token );
    return 1;
}

DECL_HANDLER(create_package_token)
{
    const WCHAR *names = get_req_data();
    data_size_t size = get_req_data_size(), path_size;
    struct wine_package_graph *graph = NULL;
    const struct wine_package_data *head;
    const WCHAR *app_id, *path, *record_path, *id;
    unsigned int i;
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    data_size_t family_size;
    struct token *source, *token;
    struct token_package *package;

    if (!(source = get_token_obj( current->process, req->token, TOKEN_DUPLICATE ))) return;
    if (req->graph_size > size || req->graph_size > WINE_PACKAGE_GRAPH_MAX_BYTES) goto invalid;
    size -= req->graph_size;
    if (req->full_name_size > size || req->app_id_size > size - req->full_name_size)
        goto invalid;
    path_size = size - req->full_name_size - req->app_id_size;
    if (req->full_name_size < 2 * sizeof(WCHAR) || path_size < 2 * sizeof(WCHAR) ||
        !package_string_valid( names, req->full_name_size, PACKAGE_FULL_NAME_MAX_LENGTH ) ||
        !package_string_valid( names + req->full_name_size / sizeof(WCHAR),
                               req->app_id_size, PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH ) ||
        !package_string_valid( names + (req->full_name_size + req->app_id_size) / sizeof(WCHAR),
                               path_size, 32767 )) goto invalid;
    if (!(family_size = package_family_name( names, req->full_name_size, family ))) goto invalid;
    if (appx_loose_family_reserved( token_get_user( source ),
                                    (struct unicode_str){family, family_size - sizeof(WCHAR)} ))
    {
        set_error( STATUS_ACCESS_DENIED );
        goto done;
    }
    if (req->graph_size)
    {
        /* The names in the request need not leave the graph aligned. */
        if (!(graph = memdup( (const char *)names + size, req->graph_size ))) goto done;
        if (!wine_package_graph_valid( graph, req->graph_size )) goto invalid;
        head = wine_package_graph_entry( graph, 0 );
        if (!wine_package_value_identity( names, head )) goto invalid;
        app_id = names + req->full_name_size / sizeof(WCHAR);
        path = app_id + req->app_id_size / sizeof(WCHAR);
        record_path = wine_package_string( head, head->path );
        if (wine_package_strlen( record_path ) != path_size / sizeof(WCHAR) - 1 ||
            memcmp( path, record_path, path_size )) goto invalid;
        for (i = 0; i < head->application_count; ++i)
        {
            id = wine_package_string( head, head->applications[i].id );
            if (wine_package_strlen( id ) == req->app_id_size / sizeof(WCHAR) - 1 &&
                !memicmp_strW( id, app_id, req->app_id_size )) break;
        }
        if (i == head->application_count) goto invalid;
    }
    if (!(package = mem_alloc( sizeof(*package) + size + family_size ))) goto done;
    package->refs = 1;
    package->full_name_size = req->full_name_size;
    package->app_id_size = req->app_id_size;
    package->size = size;
    package->family_size = family_size;
    package->graph_size = req->graph_size;
    package->checked_loose = false;
    package->graph = graph;
    graph = NULL;
    memcpy( package->data, names, size );
    memcpy( (char *)package->data + size, family, family_size );
    if ((token = token_duplicate( source, 1, -1, NULL, NULL, 0, NULL, 0 )))
    {
        release_package( token->package );
        token->package = package;
        allocate_luid( &token->modified_id );
        reply->handle = alloc_handle( current->process, token, req->access, 0 );
        release_object( token );
    }
    else release_package( package );
done:
    free( graph );
    release_object( source );
    return;
invalid:
    set_error( STATUS_INVALID_PARAMETER );
    goto done;
}

DECL_HANDLER(create_loose_package_token)
{
    const WCHAR *name, *app, *path, *canonical_app;
    GUID clsid;
    data_size_t size = get_req_data_size(), full_name_size = req->name_size, app_size, path_size, graph_size;
    struct wine_package_graph *graph = NULL;
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    const struct wine_package_data *head;
    struct token *source, *token, *effective;
    struct token_package *package;
    struct dir *root = NULL;
    struct file *image = NULL;
    data_size_t family_size;
    unsigned int i;

    if (req->clsid_size)
    {
        if (req->clsid_size != sizeof(clsid) || size < sizeof(clsid))
        {
            set_error( STATUS_INVALID_PARAMETER );
            return;
        }
        memcpy( &clsid, get_req_data(), sizeof(clsid) );
        size -= sizeof(clsid);
    }
    name = (const WCHAR *)((const char *)get_req_data() + req->clsid_size);
    if (!req->generation || full_name_size >= size ||
        !package_string_valid( name, full_name_size, PACKAGE_FULL_NAME_MAX_LENGTH ) ||
        !package_string_valid( name + full_name_size / sizeof(WCHAR), size - full_name_size,
                               PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH ) ||
        !(family_size = package_family_name( name, full_name_size, family )))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    app = name + full_name_size / sizeof(WCHAR);
    if (!*app)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(source = get_token_obj( current->process, req->token, TOKEN_DUPLICATE ))) return;
    effective = current->token ? current->token : current->process->token;
    if (!equal_sid( token_get_user( effective ), token_get_user( source ) ))
    {
        set_error( STATUS_ACCESS_DENIED );
        goto done;
    }
    if (!(root = get_dir_obj( current->process, req->root, FILE_TRAVERSE | FILE_READ_ATTRIBUTES ))) goto done;
    if (!(image = get_file_obj( current->process, req->image, FILE_READ_DATA | FILE_READ_ATTRIBUTES | FILE_EXECUTE )))
        goto done;
    if (!(graph = get_loose_package_launch_graph( req->user, req->generation, name, app,
                                                  req->clsid_size ? &clsid : NULL, root, image, &graph_size )))
        goto done;
    head = wine_package_graph_entry( graph, 0 );
    canonical_app = NULL;
    for (i = 0; i < head->application_count; ++i)
    {
        canonical_app = wine_package_string( head, head->applications[i].id );
        if (wine_package_names_equal( app, canonical_app )) break;
    }
    assert( i < head->application_count );
    app_size = (wine_package_strlen( canonical_app ) + 1) * sizeof(WCHAR);
    path = wine_package_string( head, head->path );
    path_size = (wine_package_strlen( path ) + 1) * sizeof(WCHAR);
    size = full_name_size + app_size + path_size;
    if (!(package = mem_alloc( sizeof(*package) + size + family_size ))) goto done;
    *package = (struct token_package){.refs = 1, .full_name_size = full_name_size, .app_id_size = app_size,
                  .size = size, .family_size = family_size, .graph_size = graph_size, .checked_loose = true, .graph = graph};
    graph = NULL;
    memcpy( package->data, name, full_name_size );
    memcpy( (char *)package->data + full_name_size, canonical_app, app_size );
    memcpy( (char *)package->data + full_name_size + app_size, path, path_size );
    memcpy( (char *)package->data + size, family, family_size );
    if ((token = token_duplicate( source, 1, -1, NULL, NULL, 0, NULL, 0 )))
    {
        release_package( token->package );
        token->package = package;
        token->launch_root = (struct dir *)grab_object( root );
        token->launch_image = (struct file *)grab_object( image );
        token->launch_generation = req->generation;
        token->launch_com = !!req->clsid_size;
        if (token->launch_com) token->launch_clsid = clsid;
        allocate_luid( &token->modified_id );
        reply->handle = alloc_handle( current->process, token, TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, 0 );
        release_object( token );
    }
    else release_package( package );

done:
    if (image) release_object( image );
    if (root) release_object( root );
    free( graph );
    release_object( source );
}

bool token_is_loose_package( const struct token *token )
{
    return token && token->package && token->package->checked_loose;
}

void strip_inherited_loose_package( struct token *token )
{
    if (!token_is_loose_package( token )) return;
    /* The duplicate carries credentials only. Startup authorization belongs
     * to an explicit launch token and token_duplicate does not copy it. */
    assert( !token->launch_root && !token->launch_image && !token->launch_generation );
    clear_token_package( token );
}

bool token_has_reserved_legacy_package( const struct token *token )
{
    const struct token_package *package;

    if (!token || !(package = token->package) || package->checked_loose) return false;
    return appx_loose_family_reserved( token_get_user( token ),
                (struct unicode_str){package->data + package->size / sizeof(WCHAR),
                                     package->family_size - sizeof(WCHAR)} );
}

/* Neither token duplication nor process token capture copies these two
 * handles. An issued launch can initialize one process only. */
NTSTATUS consume_loose_package_launch( struct token *token, struct fd *image )
{
    const struct token_package *package = token->package;
    struct fd *admitted;
    NTSTATUS status;
    bool matches;

    if (!image || !token->launch_image || !token->launch_root) return STATUS_ACCESS_DENIED;
    if (!(admitted = get_obj_fd( (struct object *)token->launch_image ))) return get_error();
    matches = is_same_file_fd( admitted, image );
    release_object( admitted );
    if (!matches) return STATUS_INVALID_IMAGE_FORMAT;
    status = check_loose_package_launch( token->launch_generation, package->data,
                package->data + package->full_name_size / sizeof(WCHAR),
                token->launch_com ? &token->launch_clsid : NULL, token->launch_root, token->launch_image, package->graph );
    if (status) return status;
    release_object( token->launch_root );
    release_object( token->launch_image );
    token->launch_root = NULL;
    token->launch_image = NULL;
    return STATUS_SUCCESS;
}

void capture_process_package( struct process *process )
{
    struct token_package *package = process->token->package;

    if (!package || !package->graph_size) return;
    package->refs++;
    process->package_snapshot = package;
}

void release_process_package( struct process *process )
{
    struct token_package *package = process->package_snapshot;

    process->package_snapshot = NULL;
    release_package( package );
}

DECL_HANDLER(get_process_package_graph)
{
    const struct token_package *package = current->process->package_snapshot;

    if (!package) set_error( STATUS_NOT_FOUND );
    else
    {
        reply->size = package->graph_size;
        if (package->graph_size > get_reply_max_size()) set_error( STATUS_BUFFER_TOO_SMALL );
        else set_reply_data( package->graph, package->graph_size );
    }
}

DECL_HANDLER(get_token_package)
{
    struct token *token;
    const struct token_package *package;
    const void *data;
    data_size_t size;

    if (!(token = get_token_obj( current->process, req->token, TOKEN_QUERY ))) return;
    if (!(package = token->package))
        set_error( STATUS_NOT_FOUND );
    else
    {
        switch (req->info_class)
        {
        case TOKEN_PACKAGE_INFO_IDENTITY:
            reply->full_name_size = package->full_name_size;
            reply->app_id_size = package->app_id_size;
            data = package->data;
            size = package->full_name_size + package->app_id_size;
            break;
        case TOKEN_PACKAGE_INFO_PATH:
            size = reply->path_size = package->size - package->full_name_size - package->app_id_size;
            data = (const char *)package->data + package->full_name_size + package->app_id_size;
            break;
        default:
            set_error( STATUS_INVALID_INFO_CLASS );
            release_object( token );
            return;
        }
        if (size > get_reply_max_size()) set_error( STATUS_BUFFER_TOO_SMALL );
        else set_reply_data( data, size );
    }
    release_object( token );
}

struct token *token_create_admin( unsigned primary, int impersonation_level, int elevation, unsigned int session_id )
{
    struct token *token = NULL;
    struct sid alias_admins_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS }};
    struct sid alias_users_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS }};
    /* on Windows, this value changes every time the user logs on */
    struct sid logon_sid = { SID_REVISION, 3, SECURITY_NT_AUTHORITY, { SECURITY_LOGON_IDS_RID, 0, 0 /* FIXME: should be randomly generated when tokens are inherited by new processes */ }};
    const struct sid *user_sid = security_unix_uid_to_sid( getuid() );
    struct acl *default_dacl = create_default_dacl( &domain_users_sid );
    const struct luid_attr admin_privs[] =
    {
        { SeChangeNotifyPrivilege, SE_PRIVILEGE_ENABLED },
        { SeTcbPrivilege, 0 },
        { SeSecurityPrivilege, 0 },
        { SeBackupPrivilege, 0 },
        { SeRestorePrivilege, 0 },
        { SeSystemtimePrivilege, 0 },
        { SeShutdownPrivilege, 0 },
        { SeRemoteShutdownPrivilege, 0 },
        { SeTakeOwnershipPrivilege, 0 },
        { SeDebugPrivilege, 0 },
        { SeSystemEnvironmentPrivilege, 0 },
        { SeSystemProfilePrivilege, 0 },
        { SeProfileSingleProcessPrivilege, 0 },
        { SeIncreaseBasePriorityPrivilege, 0 },
        { SeLoadDriverPrivilege, SE_PRIVILEGE_ENABLED },
        { SeCreatePagefilePrivilege, 0 },
        { SeIncreaseQuotaPrivilege, 0 },
        { SeUndockPrivilege, 0 },
        { SeManageVolumePrivilege, 0 },
        { SeImpersonatePrivilege, SE_PRIVILEGE_ENABLED },
        { SeCreateGlobalPrivilege, SE_PRIVILEGE_ENABLED },
    };
    /* note: we don't include non-builtin groups here for the user -
     * telling us these is the job of a client-side program */
    const struct sid_attrs admin_groups[] =
    {
        { &world_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &local_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &interactive_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &authenticated_user_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &domain_users_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY|SE_GROUP_OWNER },
        { &alias_admins_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY|SE_GROUP_OWNER },
        { &alias_users_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &logon_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY|SE_GROUP_LOGON_ID },
    };

    token = create_token( primary, session_id, user_sid, &domain_users_sid, &domain_users_sid,
                          admin_groups, ARRAY_SIZE( admin_groups ), admin_privs, ARRAY_SIZE( admin_privs ),
                          default_dacl, NULL, impersonation_level, elevation );

    /* Assign a high security label to the token. The default would be medium
     * but Wine provides admin access to all applications right now so high
     * makes more sense for the time being. */
    if (!token_assign_label( token, &high_label_sid ))
    {
        release_object( token );
        return NULL;
    }

    free( default_dacl );
    return token;
}

static struct privilege *token_find_privilege( struct token *token, struct luid luid, int enabled_only )
{
    struct privilege *privilege;
    LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
    {
        if (is_equal_luid( luid, privilege->luid ))
        {
            if (enabled_only && !privilege->enabled)
                return NULL;
            return privilege;
        }
    }
    return NULL;
}

static unsigned int token_adjust_privileges( struct token *token, const struct luid_attr *privs,
                                             unsigned int count, struct luid_attr *mod_privs,
                                             unsigned int mod_privs_count )
{
    unsigned int i, modified_count = 0;

    /* mark as modified */
    allocate_luid( &token->modified_id );

    for (i = 0; i < count; i++)
    {
        struct privilege *privilege = token_find_privilege( token, privs[i].luid, FALSE );
        if (!privilege)
        {
            set_error( STATUS_NOT_ALL_ASSIGNED );
            continue;
        }

        if (privs[i].attrs & SE_PRIVILEGE_REMOVED) privilege_remove( privilege );
        else
        {
            /* save previous state for caller */
            if (mod_privs_count)
            {
                *mod_privs++ = luid_and_attr_from_privilege( privilege );
                mod_privs_count--;
                modified_count++;
            }
            privilege->enabled = !!(privs[i].attrs & SE_PRIVILEGE_ENABLED);
        }
    }
    return modified_count;
}

static void token_disable_privileges( struct token *token )
{
    struct privilege *privilege;

    /* mark as modified */
    allocate_luid( &token->modified_id );

    LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
        privilege->enabled = FALSE;
}

int token_check_privileges( struct token *token, int all_required, const struct luid_attr *reqprivs,
                            unsigned int count, struct luid_attr *usedprivs)
{
    unsigned int i, enabled_count = 0;

    for (i = 0; i < count; i++)
    {
        struct privilege *privilege = token_find_privilege( token, reqprivs[i].luid, TRUE );

        if (usedprivs)
            usedprivs[i] = reqprivs[i];

        if (privilege && privilege->enabled)
        {
            enabled_count++;
            if (usedprivs) usedprivs[i].attrs |= SE_PRIVILEGE_USED_FOR_ACCESS;
        }
    }

    if (all_required)
        return (enabled_count == count);
    else
        return (enabled_count > 0);
}

int token_sid_present( struct token *token, const struct sid *sid, int deny )
{
    struct group *group;

    if (equal_sid( token->user, sid )) return TRUE;

    LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
    {
        if (!(group->attrs & SE_GROUP_ENABLED)) continue;
        if (!deny && (group->attrs & SE_GROUP_USE_FOR_DENY_ONLY)) continue;
        if (equal_sid( &group->sid, sid )) return TRUE;
    }

    return FALSE;
}

int token_is_valid_owner( struct token *token, const struct sid *sid )
{
    struct group *group;

    if (equal_sid( token->user, sid )) return TRUE;

    LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
        if ((group->attrs & SE_GROUP_OWNER) && equal_sid( &group->sid, sid )) return TRUE;

    return FALSE;
}

/* Checks access to a security descriptor. 'sd' must have been validated by
 * caller. It returns STATUS_SUCCESS if call succeeded or an error indicating
 * the reason. 'status' parameter will indicate if access is granted or denied.
 *
 * If both returned value and 'status' are STATUS_SUCCESS then access is granted.
 */
unsigned int token_access_check( struct token *token,
                                 const struct security_descriptor *sd,
                                 unsigned int desired_access,
                                 struct luid_attr *privs,
                                 unsigned int *priv_count,
                                 const struct generic_map *mapping,
                                 unsigned int *granted_access,
                                 unsigned int *status )
{
    unsigned int current_access = 0;
    unsigned int denied_access = 0;
    ULONG i;
    const struct acl *dacl;
    int dacl_present, is_owner;
    const struct ace *ace;
    const struct sid *owner;

    /* assume no access rights */
    *granted_access = 0;

    /* fail if desired_access contains generic rights */
    if (desired_access & (GENERIC_READ|GENERIC_WRITE|GENERIC_EXECUTE|GENERIC_ALL))
    {
        if (priv_count) *priv_count = 0;
        return STATUS_GENERIC_NOT_MAPPED;
    }

    dacl = sd_get_dacl( sd, &dacl_present );
    owner = sd_get_owner( sd );
    if (!owner || !sd_get_group( sd ))
    {
        if (priv_count) *priv_count = 0;
        return STATUS_INVALID_SECURITY_DESCR;
    }

    /* 1: Check if caller wants access to system security part. Note: access
     * is only granted if specifically asked for */
    if (desired_access & ACCESS_SYSTEM_SECURITY)
    {
        const struct luid_attr security_priv = { SeSecurityPrivilege, 0 };
        struct luid_attr retpriv = security_priv;
        if (token_check_privileges( token, TRUE, &security_priv, 1, &retpriv ))
        {
            if (priv_count)
            {
                /* assumes that there will only be one privilege to return */
                if (*priv_count >= 1)
                {
                    *priv_count = 1;
                    *privs = retpriv;
                }
                else
                {
                    *priv_count = 1;
                    return STATUS_BUFFER_TOO_SMALL;
                }
            }
            current_access |= ACCESS_SYSTEM_SECURITY;
            if (desired_access == current_access)
            {
                *granted_access = current_access;
                return *status = STATUS_SUCCESS;
            }
        }
        else
        {
            if (priv_count) *priv_count = 0;
            *status = STATUS_PRIVILEGE_NOT_HELD;
            return STATUS_SUCCESS;
        }
    }
    else if (priv_count) *priv_count = 0;

    /* 2: An unprotected DACL grants ordinary rights, not privileges. */
    if (!dacl_present || !dacl)
    {
        if (desired_access & MAXIMUM_ALLOWED)
            *granted_access = mapping->all | current_access;
        else
            *granted_access = desired_access;
        return *status = STATUS_SUCCESS;
    }

    /* 3: Check whether the token is the owner */
    /* NOTE: SeTakeOwnershipPrivilege is not checked for here - it is instead
     * checked when a "set owner" call is made, overriding the access rights
     * determined here. */
    is_owner = token_sid_present( token, owner, FALSE );
    if (is_owner)
    {
        /* An effective OWNER RIGHTS ACE replaces the owner's implicit rights. */
        for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
        {
            if (ace->flags & INHERIT_ONLY_ACE) continue;
            if (ace->type != ACCESS_ALLOWED_ACE_TYPE && ace->type != ACCESS_DENIED_ACE_TYPE) continue;
            if (equal_sid( (const struct sid *)(ace + 1), &owner_rights_sid )) break;
        }
        if (i == dacl->count) current_access |= READ_CONTROL | WRITE_DAC;
        if (!(desired_access & ~current_access)) goto done;
    }

    /* 4: Grant rights according to the DACL */
    for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
    {
        const struct sid *sid = (const struct sid *)(ace + 1);

        if (ace->flags & INHERIT_ONLY_ACE) continue;

        switch (ace->type)
        {
        case ACCESS_DENIED_ACE_TYPE:
            if (equal_sid( sid, &owner_rights_sid ) ? is_owner : token_sid_present( token, sid, TRUE ))
            {
                unsigned int access = map_access( ace->mask, mapping );
                denied_access |= access & ~current_access;
                if (!(desired_access & MAXIMUM_ALLOWED) && (desired_access & denied_access)) goto done;
            }
            break;
        case ACCESS_ALLOWED_ACE_TYPE:
            if (equal_sid( sid, &owner_rights_sid ) ? is_owner : token_sid_present( token, sid, FALSE ))
            {
                unsigned int access = map_access( ace->mask, mapping );
                current_access |= access & ~denied_access;
            }
            break;
        }

        /* don't bother carrying on checking if we've already got all of
            * rights we need */
        if (!(desired_access & ~current_access))
            break;
    }

done:
    if (!(desired_access & ~(current_access | MAXIMUM_ALLOWED)))
        *granted_access = (desired_access & MAXIMUM_ALLOWED) ? current_access : desired_access;

    *status = *granted_access ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    return STATUS_SUCCESS;
}

const struct acl *token_get_default_dacl( struct token *token )
{
    return token->default_dacl;
}

const struct sid *token_get_user( const struct token *token )
{
    return token->user;
}

const struct sid *token_get_owner( struct token *token )
{
    return token->owner;
}

const struct sid *token_get_primary_group( struct token *token )
{
    return token->primary_group;
}

unsigned int token_get_session_id( struct token *token )
{
    return token->session_id;
}

int check_object_access(struct token *token, struct object *obj, unsigned int *access)
{
    struct generic_map mapping;
    unsigned int status;
    int res;

    if (!token)
        token = current->token ? current->token : current->process->token;

    mapping.all = map_obj_access( obj, GENERIC_ALL );

    if (!obj->sd)
    {
        if (*access & MAXIMUM_ALLOWED) *access = mapping.all;
        return TRUE;
    }

    mapping.read  = map_obj_access( obj, GENERIC_READ );
    mapping.write = map_obj_access( obj, GENERIC_WRITE );
    mapping.exec  = map_obj_access( obj, GENERIC_EXECUTE );

    res = token_access_check( token, obj->sd, *access, NULL, NULL,
                              &mapping, access, &status ) == STATUS_SUCCESS &&
          status == STATUS_SUCCESS;

    if (!res) set_error( STATUS_ACCESS_DENIED );
    return res;
}


/* create a security token */
DECL_HANDLER(create_token)
{
    struct token *token;
    struct object_params params;
    struct sid *user;
    struct sid *owner;
    struct sid *primary_group;
    struct sid_attrs *groups;
    struct luid_attr *privs;
    struct acl *dacl = NULL;
    unsigned int i;
    data_size_t data_size, groups_size;
    struct acl *default_dacl = NULL;
    unsigned int *attrs;
    struct sid *sid;

    if (!get_req_object_attributes( &params )) return;
    if (params.root) release_object( params.root );  /* unused */

    user = (struct sid *)get_req_data_after_objattr( &params, &data_size );

    if (!user || !sid_valid_size( user, data_size ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    data_size -= sid_len( user );

    owner = (struct sid *)((char *)user + sid_len( user ));
    if (!sid_valid_size( owner, data_size ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    data_size -= sid_len( owner );

    primary_group = (struct sid *)((char *)owner + sid_len( owner ));
    if (!sid_valid_size( primary_group, data_size ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    data_size -= sid_len( primary_group );

    groups_size = req->group_count * sizeof( attrs[0] );

    if (data_size < groups_size)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    groups = mem_alloc( req->group_count * sizeof( groups[0] ) );
    if (!groups) return;

    attrs = (unsigned int *)((char *)primary_group + sid_len( primary_group ));
    sid = (struct sid *)&attrs[req->group_count];

    for (i = 0; i < req->group_count; i++)
    {
        groups[i].attrs = attrs[i];
        groups[i].sid = sid;

        if (!sid_valid_size( sid, data_size - groups_size ))
        {
            free( groups );
            set_error( STATUS_INVALID_PARAMETER );
            return;
        }

        groups_size += sid_len( sid );
        sid = (struct sid *)((char *)sid + sid_len( sid ));
    }

    data_size -= groups_size;

    if (data_size < req->priv_count * sizeof( privs[0] ))
    {
        free( groups );
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    privs = (struct luid_attr *)((char *)attrs + groups_size);
    data_size -= req->priv_count * sizeof( privs[0] );

    if (data_size)
    {
        dacl = (struct acl *)((char *)privs + req->priv_count * sizeof(privs[0]));
        if (!acl_is_valid( dacl, data_size ))
        {
            free( groups );
            set_error( STATUS_INVALID_PARAMETER );
            return;
        }
    }
    else
        dacl = default_dacl = create_default_dacl( &domain_users_sid );

    token = create_token( req->primary, default_session_id, user, owner, primary_group, groups,
                          req->group_count, privs, req->priv_count, dacl, NULL,
                          req->impersonation_level, TokenElevationTypeFull );
    if (token)
    {
        reply->token = alloc_handle( current->process, token, req->access, params.attr );
        release_object( token );
    }
    free( default_dacl );
    free( groups );
}


/* open a security token */
DECL_HANDLER(open_token)
{
    if (req->flags & OPEN_TOKEN_THREAD)
    {
        struct thread *thread = get_thread_from_handle( req->handle, 0 );
        if (thread)
        {
            if (thread->token)
            {
                if (!thread->token->primary && thread->token->impersonation_level <= SecurityAnonymous)
                    set_error( STATUS_CANT_OPEN_ANONYMOUS );
                else
                    reply->token = alloc_handle( current->process, thread->token,
                                                 req->access, req->attributes );
            }
            else
                set_error( STATUS_NO_TOKEN );
            release_object( thread );
        }
    }
    else
    {
        struct process *process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION );
        if (process)
        {
            if (process->token)
                reply->token = alloc_handle( current->process, process->token, req->access,
                                             req->attributes );
            else
                set_error( STATUS_NO_TOKEN );
            release_object( process );
        }
    }
}

/* adjust the privileges held by a token */
DECL_HANDLER(adjust_token_privileges)
{
    struct token *token;
    unsigned int access = TOKEN_ADJUST_PRIVILEGES;

    if (req->get_modified_state) access |= TOKEN_QUERY;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 access, &token_ops )))
    {
        const struct luid_attr *privs = get_req_data();
        struct luid_attr *modified_privs = NULL;
        unsigned int priv_count = get_req_data_size() / sizeof(*privs);
        unsigned int modified_priv_count = 0;

        if (req->get_modified_state && !req->disable_all)
        {
            unsigned int i;
            /* count modified privs */
            for (i = 0; i < priv_count; i++)
            {
                struct privilege *privilege = token_find_privilege( token, privs[i].luid, FALSE );
                if (privilege && req->get_modified_state)
                    modified_priv_count++;
            }
            reply->len = modified_priv_count;
            modified_priv_count = min( modified_priv_count, get_reply_max_size() / sizeof(*modified_privs) );
            if (modified_priv_count)
                modified_privs = set_reply_data_size( modified_priv_count * sizeof(*modified_privs) );
        }
        reply->len = modified_priv_count * sizeof(*modified_privs);

        if (req->disable_all)
            token_disable_privileges( token );
        else
            token_adjust_privileges( token, privs, priv_count, modified_privs, modified_priv_count );

        release_object( token );
    }
}

/* retrieves the list of privileges that may be held be the token */
DECL_HANDLER(get_token_privileges)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY,
                                                 &token_ops )))
    {
        int priv_count = 0;
        struct luid_attr *privs;
        struct privilege *privilege;

        LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
            priv_count++;

        reply->len = priv_count * sizeof(*privs);
        if (reply->len <= get_reply_max_size())
        {
            privs = set_reply_data_size( priv_count * sizeof(*privs) );
            if (privs)
                LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
                    *privs++ = luid_and_attr_from_privilege( privilege );
        }
        else
            set_error(STATUS_BUFFER_TOO_SMALL);

        release_object( token );
    }
}

/* creates a duplicate of the token */
DECL_HANDLER(duplicate_token)
{
    struct token *src_token;
    struct object_params params;

    if (!get_req_object_attributes( &params )) return;

    if ((src_token = (struct token *)get_handle_obj( current->process, req->handle,
                                                     TOKEN_DUPLICATE,
                                                     &token_ops )))
    {
        struct token *token = token_duplicate( src_token, req->primary, req->impersonation_level, params.sd, NULL, 0, NULL, 0 );
        if (token)
        {
            unsigned int access = req->access ? req->access : get_handle_access( current->process, req->handle );
            reply->new_handle = alloc_handle_no_access_check( current->process, token, access, params.attr );
            release_object( token );
        }
        release_object( src_token );
    }
    if (params.root) release_object( params.root );
}

/* creates a restricted version of a token */
DECL_HANDLER(filter_token)
{
    struct token *src_token;

    if ((src_token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_DUPLICATE, &token_ops )))
    {
        const struct luid_attr *filter_privileges = get_req_data();
        unsigned int priv_count, group_count;
        const struct sid *filter_groups;
        struct token *token;

        priv_count = min( req->privileges_size, get_req_data_size() ) / sizeof(struct luid_attr);
        filter_groups = (const struct sid *)((char *)filter_privileges + priv_count * sizeof(struct luid_attr));
        group_count = get_sid_count( filter_groups, get_req_data_size() - priv_count * sizeof(struct luid_attr) );

        token = token_duplicate( src_token, src_token->primary, src_token->impersonation_level, NULL,
                                 filter_privileges, priv_count, filter_groups, group_count );
        if (token)
        {
            unsigned int access = get_handle_access( current->process, req->handle );
            reply->new_handle = alloc_handle_no_access_check( current->process, token, access, 0 );
            release_object( token );
        }
        release_object( src_token );
    }
}

/* checks the specified privileges are held by the token */
DECL_HANDLER(check_token_privileges)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY,
                                                 &token_ops )))
    {
        unsigned int count = get_req_data_size() / sizeof(struct luid_attr);

        if (!token->primary && token->impersonation_level <= SecurityAnonymous)
            set_error( STATUS_BAD_IMPERSONATION_LEVEL );
        else if (get_reply_max_size() >= count * sizeof(struct luid_attr))
        {
            struct luid_attr *usedprivs = set_reply_data_size( count * sizeof(*usedprivs) );
            reply->has_privileges = token_check_privileges( token, req->all_required, get_req_data(), count, usedprivs );
        }
        else
            set_error( STATUS_BUFFER_OVERFLOW );
        release_object( token );
    }
}

/* checks that a user represented by a token is allowed to access an object
 * represented by a security descriptor */
DECL_HANDLER(access_check)
{
    data_size_t sd_size = get_req_data_size();
    const struct security_descriptor *sd = get_req_data();
    struct token *token;

    if (!sd_is_valid( sd, sd_size ))
    {
        set_error( STATUS_ACCESS_VIOLATION );
        return;
    }

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY,
                                                 &token_ops )))
    {
        unsigned int status;
        struct luid_attr priv;
        unsigned int priv_count = 1;

        memset(&priv, 0, sizeof(priv));

        /* only impersonation tokens may be used with this function */
        if (token->primary)
        {
            set_error( STATUS_NO_IMPERSONATION_TOKEN );
            release_object( token );
            return;
        }
        /* anonymous impersonation tokens can't be used */
        if (token->impersonation_level <= SecurityAnonymous)
        {
            set_error( STATUS_BAD_IMPERSONATION_LEVEL );
            release_object( token );
            return;
        }

        status = token_access_check( token, sd, req->desired_access, &priv, &priv_count, &req->mapping,
                                     &reply->access_granted, &reply->access_status );

        reply->privileges_len = priv_count*sizeof(struct luid_attr);

        if ((priv_count > 0) && (reply->privileges_len <= get_reply_max_size()))
        {
            struct luid_attr *privs = set_reply_data_size( priv_count * sizeof(*privs) );
            memcpy( privs, &priv, sizeof(priv) );
        }

        set_error( status );
        release_object( token );
    }
}

/* retrieves an SID from the token */
DECL_HANDLER(get_token_sid)
{
    struct token *token;

    reply->sid_len = 0;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_QUERY, &token_ops )))
    {
        const struct sid *sid = NULL;

        switch (req->which_sid)
        {
        case TokenUser:
            assert(token->user);
            sid = token->user;
            break;
        case TokenPrimaryGroup:
            sid = token->primary_group;
            break;
        case TokenOwner:
            sid = token->owner;
            break;
        default:
            set_error( STATUS_INVALID_PARAMETER );
            break;
        }

        if (sid)
        {
            reply->sid_len = sid_len( sid );
            if (reply->sid_len <= get_reply_max_size()) set_reply_data( sid, reply->sid_len );
            else set_error( STATUS_BUFFER_TOO_SMALL );
        }
        release_object( token );
    }
}

/* retrieves the groups that the user represented by the token belongs to */
DECL_HANDLER(get_token_groups)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_QUERY, &token_ops )))
    {
        unsigned int group_count = 0;
        const struct group *group;

        LIST_FOR_EACH_ENTRY( group, &token->groups, const struct group, entry )
        {
            if (req->attr_mask && !(group->attrs & req->attr_mask)) continue;
            group_count++;
            reply->sid_len += sid_len( &group->sid );
        }
        reply->attr_len = sizeof(unsigned int) * group_count;

        if (reply->attr_len + reply->sid_len <= get_reply_max_size())
        {
            unsigned int *attr_ptr = set_reply_data_size( reply->attr_len + reply->sid_len );
            struct sid *sid = (struct sid *)(attr_ptr + group_count);

            if (attr_ptr)
            {
                LIST_FOR_EACH_ENTRY( group, &token->groups, const struct group, entry )
                {
                    if (req->attr_mask && !(group->attrs & req->attr_mask)) continue;
                    sid = copy_sid( sid, &group->sid );
                    *attr_ptr++ = group->attrs;
                }
            }
        }
        else set_error( STATUS_BUFFER_TOO_SMALL );

        release_object( token );
    }
}

DECL_HANDLER(get_token_info)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_QUERY, &token_ops )))
    {
        reply->token_id = token->token_id;
        reply->modified_id = token->modified_id;
        reply->session_id = token->session_id;
        reply->primary = token->primary;
        reply->impersonation_level = token->impersonation_level;
        reply->elevation_type = token->elevation;
        /* Tokens with TokenElevationTypeDefault are considered elevated for the
           purposes of GetTokenInformation(TokenElevation) if they belong to the
           admins group. */
        if (token->elevation == TokenElevationTypeDefault)
            reply->is_elevated = token_sid_present( token, &builtin_admins_sid, FALSE );
        else
            reply->is_elevated = token->elevation == TokenElevationTypeFull;
        reply->group_count = list_count( &token->groups );
        reply->privilege_count = list_count( &token->privileges );
        release_object( token );
    }
}

DECL_HANDLER(get_token_default_dacl)
{
    struct token *token;

    if (!(token = (struct token *)get_handle_obj( current->process, req->handle,
                                                  TOKEN_QUERY, &token_ops )))
        return;

    if (token->default_dacl)
    {
        reply->acl_len = token->default_dacl->size;
        if (reply->acl_len <= get_reply_max_size())
        {
            struct acl *acl_reply = set_reply_data_size( reply->acl_len );
            if (acl_reply) memcpy( acl_reply, token->default_dacl, reply->acl_len );
        }
        else set_error( STATUS_BUFFER_TOO_SMALL );
    }
    release_object( token );
}

DECL_HANDLER(set_token_default_dacl)
{
    struct token *token;
    const struct acl *acl = get_req_data();
    unsigned int acl_size = get_req_data_size();

    if (acl_size && !acl_is_valid( acl, acl_size ))
    {
        set_error( STATUS_INVALID_ACL );
        return;
    }

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_ADJUST_DEFAULT,
                                                 &token_ops )))
    {
        free( token->default_dacl );
        token->default_dacl = NULL;

        if (acl_size)
            token->default_dacl = memdup( acl, acl_size );

        release_object( token );
    }
}

DECL_HANDLER(create_linked_token)
{
    struct token *token, *linked;
    int elevation;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY, &token_ops )))
    {
        switch (token->elevation)
        {
        case TokenElevationTypeFull:
            elevation = TokenElevationTypeLimited;
            break;
        case TokenElevationTypeLimited:
            elevation = TokenElevationTypeFull;
            break;
        default:
            release_object( token );
            return;
        }
        if ((linked = token_create_admin( FALSE, SecurityIdentification, elevation, token->session_id )))
        {
            reply->linked = alloc_handle( current->process, linked, TOKEN_ALL_ACCESS, 0 );
            release_object( linked );
        }
        release_object( token );
    }
}
