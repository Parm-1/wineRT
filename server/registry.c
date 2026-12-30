/*
 * Server-side registry management
 *
 * Copyright (C) 1999 Alexandre Julliard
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

/* To do:
 * - symbolic links
 */

#include "config.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef HAVE_SYS_PERSONALITY_H
#include <sys/personality.h>
#endif

#include "ntstatus.h"
#include "object.h"
#include "file.h"
#include "handle.h"
#include "request.h"
#include "process.h"
#include "unicode.h"
#include "security.h"

#include "winternl.h"
#undef PACKAGE_VERSION
#include "wine/appmodel.h"
#include "wine/appx_file_plan.h"
#include "wine/appx_loose.h"
#include "wine/appx_recovery.h"

struct notify
{
    struct list       entry;    /* entry in list of notifications */
    struct event    **events;   /* events to set when changing this key */
    unsigned int      event_count; /* number of events */
    int               subtree;  /* true if subtree notification */
    unsigned int      filter;   /* which events to notify on */
    obj_handle_t      hkey;     /* hkey associated with this notification */
    struct process   *process;  /* process in which the hkey is valid */
};

static const WCHAR key_name[] = {'K','e','y'};

struct type_descr key_type =
{
    { key_name, sizeof(key_name) },   /* name */
    KEY_ALL_ACCESS | SYNCHRONIZE,     /* valid_access */
    {                                 /* mapping */
        STANDARD_RIGHTS_READ | KEY_NOTIFY | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE,
        STANDARD_RIGHTS_WRITE | KEY_CREATE_SUB_KEY | KEY_SET_VALUE,
        STANDARD_RIGHTS_EXECUTE | KEY_CREATE_LINK | KEY_NOTIFY | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE,
        KEY_ALL_ACCESS
    },
};

/* a registry key */
struct key
{
    struct object     obj;         /* object header */
    WCHAR            *class;       /* key class */
    data_size_t       classlen;    /* length of class name */
    int               last_subkey; /* last in use subkey */
    int               nb_subkeys;  /* count of allocated subkeys */
    struct key      **subkeys;     /* subkeys array */
    struct key       *wow6432node; /* Wow6432Node subkey */
    int               last_value;  /* last in use value */
    int               nb_values;   /* count of allocated values in array */
    struct key_value *values;      /* values array */
    unsigned int      flags;       /* flags */
    timeout_t         modif;       /* last modification time */
    struct list       notify_list; /* list of notifications */
};

/* key flags */
#define KEY_VOLATILE 0x0001  /* key is volatile (not saved to disk) */
#define KEY_DELETED  0x0002  /* key has been deleted */
#define KEY_DIRTY    0x0004  /* key has been modified */
#define KEY_SYMLINK  0x0008  /* key is a symbolic link */
#define KEY_WOWSHARE 0x0010  /* key is a Wow64 shared key (used for Software\Classes) */
#define KEY_PREDEF   0x0020  /* key is marked as predefined */

#define OBJ_KEY_WOW64 0x100000 /* magic flag added to attributes for WoW64 redirection */

/* a key value */
struct key_value
{
    WCHAR            *name;    /* value name */
    unsigned short    namelen; /* length of value name */
    unsigned int      type;    /* value type */
    data_size_t       len;     /* value data length in bytes */
    void             *data;    /* pointer to value data */
};

#define MIN_SUBKEYS  8   /* min. number of allocated subkeys per key */
#define MIN_VALUES   8   /* min. number of allocated values per key */

#define MAX_NAME_LEN  256    /* max. length of a key name */
#define MAX_VALUE_LEN 16383  /* max. length of a value name */

/* the root of the registry tree */
static struct key *root_key;

static const timeout_t ticks_1601_to_1970 = (timeout_t)86400 * (369 * 365 + 89) * TICKS_PER_SEC;
static const timeout_t save_period = 30 * -TICKS_PER_SEC;  /* delay between periodic saves */
static struct timeout_user *save_timeout_user;  /* saving timer */
static enum prefix_type { PREFIX_UNKNOWN, PREFIX_32BIT, PREFIX_64BIT } prefix_type;

static const WCHAR wow6432node[] = {'W','o','w','6','4','3','2','N','o','d','e'};
static const WCHAR symlink_value[] = {'S','y','m','b','o','l','i','c','L','i','n','k','V','a','l','u','e'};
static const struct unicode_str symlink_str = { symlink_value, sizeof(symlink_value) };
static const WCHAR appx_recovery_key[] = {'_','_','W','i','n','e','A','p','p','x','R','e','c','o','v','e','r','y'};
static const struct unicode_str appx_recovery_key_name = { appx_recovery_key, sizeof(appx_recovery_key) };

static void set_periodic_save_timer(void);
static int stat_registry_target( const char *name, struct stat *st );
static struct key_value *find_value( const struct key *key, struct unicode_str name, int *index );

#define APPX_HIVE_PREFIX  ";; Wine-AppX-"
#define APPX_HIVE_COMMENT APPX_HIVE_PREFIX "Recovery"
#define OWNERSHIP_HIVE_PREFIX ";; Wine-AppXOwned-"
#define OWNERSHIP_HIVE_COMMENT OWNERSHIP_HIVE_PREFIX "Install"
#define LOCALSTATE_HIVE_PREFIX ";; Wine-LocalState-"
#define LOCALSTATE_HIVE_COMMENT LOCALSTATE_HIVE_PREFIX "Provenance"
#define LOOSE_HIVE_PREFIX ";; Wine-AppXLoose-"
#define LOOSE_HIVE_COMMENT LOOSE_HIVE_PREFIX "Receipt"
#define LOCALSTATE_MAX_RECORDS 256

/* Provenance describes an exclusive creation in the checked transaction
 * of this user hive. It cannot authenticate direct edits to a prefix. */
struct localstate_record
{
    WCHAR profile[MAX_PATH];
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    WCHAR reserved;
    struct package_localstate_identity identity;
};
C_ASSERT( sizeof(WCHAR) == 2 && sizeof(struct package_file_identity) == 148 );
C_ASSERT( offsetof(struct localstate_record, identity) == 652 && sizeof(struct localstate_record) == 1392 );

struct checked_hive_format
{
    const char *prefix, *comment;
    data_size_t limit;
};

static const struct checked_hive_format appx_hive_format =
    {APPX_HIVE_PREFIX, APPX_HIVE_COMMENT, APPX_RECOVERY_MAX_BYTES};
static const struct checked_hive_format ownership_hive_format =
    {OWNERSHIP_HIVE_PREFIX, OWNERSHIP_HIVE_COMMENT, APPX_RECOVERY_MAX_BYTES};
static const struct checked_hive_format localstate_hive_format =
    {LOCALSTATE_HIVE_PREFIX, LOCALSTATE_HIVE_COMMENT, LOCALSTATE_MAX_RECORDS * sizeof(struct localstate_record)};

#define APPX_LOOSE_RECEIPT_TAG 0x434c4641u /* AFLC */
#define APPX_LOOSE_INTENT_TAG  0x494c4641u /* AFLI */
#define APPX_LOOSE_RECEIPT_VERSION 1u
#define APPX_LOOSE_INTENT_VERSION 1u

/* An empty receipt preserves the last generation across unregister/re-register.
 * The live receipt follows the header with scope, members, selectors and V5
 * metadata in that order. No client handles or traversal-local IDs persist. */
struct appx_loose_receipt
{
    UINT32 tag, version, size, record_size, member_count, selector_count;
    UINT64 generation;
    UINT32 reserved[2];
};

struct appx_loose_scope
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    struct package_file_identity drive, root;
};

struct appx_loose_member
{
    UINT32 path;
    struct package_file_identity identity;
};

C_ASSERT( sizeof(struct appx_loose_receipt) == 40 );
C_ASSERT( sizeof(struct appx_loose_scope) == 552 );
C_ASSERT( sizeof(struct appx_loose_member) == 152 );

#define APPX_LOOSE_RECEIPT_LIMIT (sizeof(struct appx_loose_receipt) + sizeof(struct appx_loose_scope) + \
        APPX_LOOSE_MAX_MEMBERS * (sizeof(struct appx_loose_member) + sizeof(struct appx_loose_selector)) + \
        WINE_PACKAGE_V5_MAX_SIZE)

static const struct checked_hive_format loose_hive_format =
    {LOOSE_HIVE_PREFIX, LOOSE_HIVE_COMMENT, APPX_LOOSE_RECEIPT_LIMIT};

enum appx_hive_state
{
    APPX_HIVE_LEGACY,
    APPX_HIVE_ADOPTED,
    APPX_HIVE_MALFORMED,
    APPX_HIVE_QUARANTINED, /* Framed loose data preserved without receipt authority. */
};

/* Only the registered user hive can load this record. It is never a key or
 * value. The server owns data, and transitions replace the whole record. */
struct appx_hive_record
{
    enum appx_hive_state state;
    data_size_t size;
    unsigned char *data;
    bool install_pending; /* Retain a recognized envelope even on a failed load. */
};

/* information about where to save a registry branch */
struct save_branch_info
{
    struct key  *key;
    const char  *filename;
    bool         load_incomplete;
    bool         checked_admitted;
    bool         checked_adopted;
    bool         sync_pending;
    struct appx_hive_record appx_record;
    struct appx_hive_record localstate_record;
    struct appx_hive_record ownership_record;
    struct appx_hive_record loose_receipt;
};

#define MAX_SAVE_BRANCH_INFO 3
static int save_branch_count;
static struct save_branch_info save_branch_info[MAX_SAVE_BRANCH_INFO];

unsigned int supported_machines_count = 0;
unsigned short supported_machines[8];
unsigned short native_machine = 0;

/* information about a file being loaded */
struct file_load_info
{
    const char *filename; /* input file name */
    FILE       *file;     /* input file */
    char       *buffer;   /* line buffer */
    int         len;      /* buffer length */
    int         line;     /* current input line */
    WCHAR      *tmp;      /* temp buffer to use while parsing input */
    size_t      tmplen;   /* length of temp buffer */
};


struct key_init_data
{
    unsigned int options;
    data_size_t  classlen;
    const WCHAR *class;
    timeout_t    modif;
};

static void key_dump( struct object *obj, int verbose );
static bool key_init( struct object *obj, const void *init_data );
static unsigned int key_map_access( struct object *obj, unsigned int access );
static struct security_descriptor *key_get_sd( struct object *obj );
static WCHAR *key_get_full_name( struct object *obj, data_size_t max, data_size_t *len );
static struct object *key_lookup_name( struct object *obj, struct unicode_str *name,
                                       unsigned int attr, struct object *root );
static int key_link_name( struct object *obj, struct object_name *name, struct object *parent );
static void key_unlink_name( struct object *obj, struct object_name *name );
static int key_close_handle( struct object *obj, struct process *process, obj_handle_t handle );
static void key_destroy( struct object *obj );

static const struct object_ops key_ops =
{
    .size          = sizeof(struct key),
    .type          = &key_type,
    .dump          = key_dump,
    .init          = key_init,
    .map_access    = key_map_access,
    .get_sd        = key_get_sd,
    .get_full_name = key_get_full_name,
    .lookup_name   = key_lookup_name,
    .link_name     = key_link_name,
    .unlink_name   = key_unlink_name,
    .close_handle  = key_close_handle,
    .destroy       = key_destroy,
};


static inline int is_wow6432node( const WCHAR *name, unsigned int len )
{
    len = get_path_element( name, len );
    return (len == sizeof(wow6432node) && !memicmp_strW( name, wow6432node, sizeof( wow6432node )));
}

static inline struct key *get_parent( const struct key *key )
{
    struct object *parent = key->obj.name->parent;

    if (!parent || parent->ops != &key_ops) return NULL;
    return (struct key *)parent;
}

/*
 * The registry text file format v2 used by this code is similar to the one
 * used by REGEDIT import/export functionality, with the following differences:
 * - strings and key names can contain \x escapes for Unicode
 * - key names use escapes too in order to support Unicode
 * - the modification time optionally follows the key name
 * - REG_EXPAND_SZ and REG_MULTI_SZ are saved as strings instead of hex
 */

/* dump the full path of a key */
static void dump_path( const struct key *key, const struct key *base, FILE *f )
{
    if (get_parent( key ) && get_parent( key ) != base)
    {
        dump_path( get_parent( key ), base, f );
        fprintf( f, "\\\\" );
    }
    dump_strW( key->obj.name->name, key->obj.name->len, f, "[]" );
}

/* dump a value to a text file */
static void dump_value( const struct key_value *value, FILE *f )
{
    unsigned int i, dw;
    int count;

    if (value->namelen)
    {
        fputc( '\"', f );
        count = 1 + dump_strW( value->name, value->namelen, f, "\"\"" );
        count += fprintf( f, "\"=" );
    }
    else count = fprintf( f, "@=" );

    switch(value->type)
    {
    case REG_SZ:
    case REG_EXPAND_SZ:
    case REG_MULTI_SZ:
        /* only output properly terminated strings in string format */
        if (value->len < sizeof(WCHAR)) break;
        if (value->len % sizeof(WCHAR)) break;
        if (((WCHAR *)value->data)[value->len / sizeof(WCHAR) - 1]) break;
        if (value->type != REG_SZ) fprintf( f, "str(%x):", value->type );
        fputc( '\"', f );
        dump_strW( (WCHAR *)value->data, value->len - sizeof(WCHAR), f, "\"\"" );
        fprintf( f, "\"\n" );
        return;

    case REG_DWORD:
        if (value->len != sizeof(dw)) break;
        memcpy( &dw, value->data, sizeof(dw) );
        fprintf( f, "dword:%08x\n", dw );
        return;
    }

    if (value->type == REG_BINARY) count += fprintf( f, "hex:" );
    else count += fprintf( f, "hex(%x):", value->type );
    for (i = 0; i < value->len; i++)
    {
        count += fprintf( f, "%02x", *((unsigned char *)value->data + i) );
        if (i < value->len-1)
        {
            fputc( ',', f );
            if (++count > 76)
            {
                fprintf( f, "\\\n  " );
                count = 2;
            }
        }
    }
    fputc( '\n', f );
}

/* find the named child of a given key and return its index */
static struct key *find_subkey( const struct key *key, struct unicode_str name, int *index )
{
    int i, min, max, res;
    data_size_t len;

    min = 0;
    max = key->last_subkey;
    while (min <= max)
    {
        i = (min + max) / 2;
        len = min( key->subkeys[i]->obj.name->len, name.len );
        res = memicmp_strW( key->subkeys[i]->obj.name->name, name.str, len );
        if (!res) res = key->subkeys[i]->obj.name->len - name.len;
        if (!res)
        {
            *index = i;
            return key->subkeys[i];
        }
        if (res > 0) max = i - 1;
        else min = i + 1;
    }
    *index = min;  /* this is where we should insert it */
    return NULL;
}

/* try to grow the array of subkeys; return 1 if OK, 0 on error */
static int grow_subkeys( struct key *key )
{
    struct key **new_subkeys;
    int nb_subkeys;

    if (key->nb_subkeys)
    {
        nb_subkeys = key->nb_subkeys + (key->nb_subkeys / 2);  /* grow by 50% */
        if (!(new_subkeys = realloc( key->subkeys, nb_subkeys * sizeof(*new_subkeys) )))
        {
            set_error( STATUS_NO_MEMORY );
            return 0;
        }
    }
    else
    {
        nb_subkeys = MIN_SUBKEYS;
        if (!(new_subkeys = mem_alloc( nb_subkeys * sizeof(*new_subkeys) ))) return 0;
    }
    key->subkeys    = new_subkeys;
    key->nb_subkeys = nb_subkeys;
    return 1;
}

/* save a registry and all its subkeys to a text file */
static void save_subkeys( const struct key *key, const struct key *base, FILE *f, bool exact_keys )
{
    int i;

    if (key->flags & KEY_VOLATILE) return;
    /* Checked snapshots include empty persistent keys even when all their
     * children are volatile. Legacy snapshots can imply parents via children. */
    if (exact_keys || key->last_value >= 0 || key->last_subkey == -1 || key->class || (key->flags & KEY_SYMLINK))
    {
        fprintf( f, "\n[" );
        if (key != base) dump_path( key, base, f );
        fprintf( f, "] %u\n", (unsigned int)((key->modif - ticks_1601_to_1970) / TICKS_PER_SEC) );
        fprintf( f, "#time=%x%08x\n", (unsigned int)(key->modif >> 32), (unsigned int)key->modif );
        if (key->class)
        {
            fprintf( f, "#class=\"" );
            dump_strW( key->class, key->classlen, f, "\"\"" );
            fprintf( f, "\"\n" );
        }
        if (key->flags & KEY_SYMLINK) fputs( "#link\n", f );
        for (i = 0; i <= key->last_value; i++) dump_value( &key->values[i], f );
    }
    for (i = 0; i <= key->last_subkey; i++) save_subkeys( key->subkeys[i], base, f, exact_keys );
}

static void dump_operation( const struct key *key, const struct key_value *value, const char *op )
{
    fprintf( stderr, "%s key ", op );
    if (key) dump_path( key, NULL, stderr );
    else fprintf( stderr, "ERROR" );
    if (value)
    {
        fprintf( stderr, " value ");
        dump_value( value, stderr );
    }
    else fprintf( stderr, "\n" );
}

static void key_dump( struct object *obj, int verbose )
{
    struct key *key = (struct key *)obj;
    assert( obj->ops == &key_ops );
    fprintf( stderr, "Key flags=%x ", key->flags );
    dump_path( key, NULL, stderr );
    fprintf( stderr, "\n" );
}

static bool key_init( struct object *obj, const void *init_data )
{
    struct key *key = (struct key *)obj;
    struct key *parent = get_parent( key );
    const struct key_init_data *data = init_data;

    key->class       = NULL;
    key->flags       = 0;
    key->last_subkey = -1;
    key->nb_subkeys  = 0;
    key->subkeys     = NULL;
    key->wow6432node = NULL;
    key->nb_values   = 0;
    key->last_value  = -1;
    key->values      = NULL;
    key->modif       = data->modif;
    list_init( &key->notify_list );

    if ((key->classlen = (data->classlen / sizeof(WCHAR)) * sizeof(WCHAR)) &&
        !(key->class = memdup( data->class, key->classlen ))) return false;

    if (data->options & REG_OPTION_CREATE_LINK) key->flags |= KEY_SYMLINK;
    if (data->options & REG_OPTION_VOLATILE) key->flags |= KEY_VOLATILE;
    else if (parent && parent->flags & KEY_VOLATILE)
    {
        set_error( STATUS_CHILD_MUST_BE_VOLATILE );
        return false;
    }
    else key->flags |= KEY_DIRTY;

    return true;
}

/* notify waiter and maybe delete the notification */
static void do_notification( struct key *key, struct notify *notify, int del )
{
    unsigned int i;

    for (i = 0; i < notify->event_count; ++i)
    {
        set_event( notify->events[i] );
        release_object( notify->events[i] );
    }
    free( notify->events );
    notify->events = NULL;
    notify->event_count = 0;

    if (del)
    {
        list_remove( &notify->entry );
        free( notify );
    }
}

static inline struct notify *find_notify( struct key *key, struct process *process, obj_handle_t hkey )
{
    struct notify *notify;

    LIST_FOR_EACH_ENTRY( notify, &key->notify_list, struct notify, entry )
    {
        if (notify->process == process && notify->hkey == hkey) return notify;
    }
    return NULL;
}

static unsigned int key_map_access( struct object *obj, unsigned int access )
{
    access = default_map_access( obj, access );
    /* filter the WOW64 masks, as they aren't real access bits */
    return access & ~(KEY_WOW64_64KEY | KEY_WOW64_32KEY);
}

static struct security_descriptor *key_get_sd( struct object *obj )
{
    static struct security_descriptor *key_default_sd;

    if (obj->sd) return obj->sd;

    if (!key_default_sd)
    {
        struct acl *dacl;
        struct ace *ace;
        struct sid *sid;
        size_t users_sid_len = sid_len( &builtin_users_sid );
        size_t admins_sid_len = sid_len( &builtin_admins_sid );
        size_t dacl_len = sizeof(*dacl) + 2 * sizeof(*ace) + users_sid_len + admins_sid_len;

        key_default_sd = mem_alloc( sizeof(*key_default_sd) + 2 * admins_sid_len + dacl_len );
        key_default_sd->control   = SE_DACL_PRESENT;
        key_default_sd->owner_len = admins_sid_len;
        key_default_sd->group_len = admins_sid_len;
        key_default_sd->sacl_len  = 0;
        key_default_sd->dacl_len  = dacl_len;
        sid = (struct sid *)(key_default_sd + 1);
        sid = copy_sid( sid, &builtin_admins_sid );
        copy_sid( sid, &builtin_admins_sid );

        dacl = (struct acl *)((char *)(key_default_sd + 1) + 2 * admins_sid_len);
        dacl->revision = ACL_REVISION;
        dacl->pad1     = 0;
        dacl->size     = dacl_len;
        dacl->count    = 2;
        dacl->pad2     = 0;
        ace = set_ace( ace_first( dacl ), &builtin_users_sid, ACCESS_ALLOWED_ACE_TYPE,
                       INHERIT_ONLY_ACE | CONTAINER_INHERIT_ACE, GENERIC_READ );
        set_ace( ace_next( ace ), &builtin_admins_sid, ACCESS_ALLOWED_ACE_TYPE, 0, KEY_ALL_ACCESS );
    }
    return key_default_sd;
}

static WCHAR *key_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len )
{
    struct key *key = (struct key *) obj;

    if (key->flags & KEY_DELETED)
    {
        set_error( STATUS_KEY_DELETED );
        return NULL;
    }
    return default_get_full_name( obj, max, ret_len );
}

static struct object *key_lookup_name( struct object *obj, struct unicode_str *name,
                                       unsigned int attr, struct object *root )
{
    struct key *found, *key = (struct key *)obj;
    struct unicode_str tmp;
    data_size_t next;
    int index;

    assert( obj->ops == &key_ops );

    if (!name) return NULL;  /* open the key itself */

    if (key->flags & KEY_DELETED)
    {
        set_error( STATUS_KEY_DELETED );
        return NULL;
    }

    if (key->flags & KEY_SYMLINK)
    {
        struct unicode_str name_left;
        struct key_value *value;

        if (!name->len && (attr & OBJ_OPENLINK)) return NULL;

        if (!(value = find_value( key, symlink_str, &index )) ||
            value->len < sizeof(WCHAR) || *(WCHAR *)value->data != '\\')
        {
            set_error( STATUS_OBJECT_NAME_NOT_FOUND );
            return NULL;
        }
        tmp.str = value->data;
        tmp.len = (value->len / sizeof(WCHAR)) * sizeof(WCHAR);
        if ((obj = lookup_named_object( NULL, tmp, OBJ_CASE_INSENSITIVE, &name_left )))
        {
            if (!name->len) *name = name_left;  /* symlink destination can be created if missing */
            else if (name_left.len)  /* symlink must have been resolved completely */
            {
                release_object( obj );
                obj = NULL;
                set_error( STATUS_OBJECT_NAME_NOT_FOUND );
            }
        }

        key = (struct key *)obj;
        if (key && (key->flags & KEY_WOWSHARE) && (attr & OBJ_KEY_WOW64) && !name->str)
        {
            key = get_parent( key );
            release_object( obj );
            return grab_object( key );
        }

        return obj;
    }

    if (!name->str) return NULL;

    tmp.str = name->str;
    tmp.len = get_path_element( name->str, name->len );

    if (tmp.len > MAX_NAME_LEN * sizeof(WCHAR))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return 0;
    }

    /* skip trailing backslashes */
    for (next = tmp.len; next < name->len; next += sizeof(WCHAR))
        if (name->str[next / sizeof(WCHAR)] != '\\') break;

    if (!(found = find_subkey( key, tmp, &index )))
    {
        if ((key->flags & KEY_WOWSHARE) && (attr & OBJ_KEY_WOW64))
        {
            /* try in the 64-bit parent */
            key = get_parent( key );
            if (!(found = find_subkey( key, tmp, &index ))) return grab_object( key );
        }
    }

    if (!found)
    {
        if (next < name->len)  /* path still has elements */
            set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        else  /* only trailing backslashes */
            name->len = tmp.len;
        return NULL;
    }

    if (next < name->len)  /* move to the next element */
    {
        name->str += next / sizeof(WCHAR);
        name->len -= next;
        if ((attr & OBJ_KEY_WOW64) && found->wow6432node && !is_wow6432node( name->str, name->len ))
            found = found->wow6432node;
    }
    else
    {
        name->str = NULL;
        name->len = 0;
    }
    return grab_object( found );
}

static int key_link_name( struct object *obj, struct object_name *name, struct object *parent )
{
    struct key *key = (struct key *)obj;
    struct key *parent_key = (struct key *)parent;
    struct unicode_str tmp;
    int i, index;

    if (parent->ops != &key_ops)
    {
        /* only the root key can be created inside a normal directory */
        if (!root_key) return directory_link_name( obj, name, parent );
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        return 0;
    }

    if (parent_key->last_subkey + 1 == parent_key->nb_subkeys)
    {
        /* need to grow the array */
        if (!grow_subkeys( parent_key )) return 0;
    }
    tmp.str = name->name;
    tmp.len = name->len;
    find_subkey( parent_key, tmp, &index );

    for (i = ++parent_key->last_subkey; i > index; i--)
        parent_key->subkeys[i] = parent_key->subkeys[i - 1];
    parent_key->subkeys[index] = (struct key *)grab_object( key );
    if (is_wow6432node( name->name, name->len ) &&
        !is_wow6432node( parent_key->obj.name->name, parent_key->obj.name->len ))
        parent_key->wow6432node = key;
    name->parent = parent;
    return 1;
}

static void key_unlink_name( struct object *obj, struct object_name *name )
{
    struct key *key = (struct key *)obj;
    struct key *parent = (struct key *)name->parent;
    int i, nb_subkeys;

    if (!parent) return;

    if (parent->obj.ops != &key_ops)
    {
        unlink_name( name );
        return;
    }

    for (i = 0; i <= parent->last_subkey; i++) if (parent->subkeys[i] == key) break;
    assert( i <= parent->last_subkey );
    for ( ; i < parent->last_subkey; i++) parent->subkeys[i] = parent->subkeys[i + 1];
    parent->last_subkey--;
    name->parent = NULL;
    if (parent->wow6432node == key) parent->wow6432node = NULL;
    release_object( key );

    /* try to shrink the array */
    nb_subkeys = parent->nb_subkeys;
    if (nb_subkeys > MIN_SUBKEYS && parent->last_subkey < nb_subkeys / 2)
    {
        struct key **new_subkeys;
        nb_subkeys -= nb_subkeys / 3;  /* shrink by 33% */
        if (nb_subkeys < MIN_SUBKEYS) nb_subkeys = MIN_SUBKEYS;
        if (!(new_subkeys = realloc( parent->subkeys, nb_subkeys * sizeof(*new_subkeys) ))) return;
        parent->subkeys = new_subkeys;
        parent->nb_subkeys = nb_subkeys;
    }
}

/* close the notification associated with a handle */
static int key_close_handle( struct object *obj, struct process *process, obj_handle_t handle )
{
    struct key * key = (struct key *) obj;
    struct notify *notify = find_notify( key, process, handle );
    if (notify) do_notification( key, notify, 1 );
    return 1;  /* ok to close */
}

static void key_destroy( struct object *obj )
{
    int i;
    struct list *ptr;
    struct key *key = (struct key *)obj;
    assert( obj->ops == &key_ops );

    free( key->class );
    for (i = 0; i <= key->last_value; i++)
    {
        free( key->values[i].name );
        free( key->values[i].data );
    }
    free( key->values );
    for (i = 0; i <= key->last_subkey; i++)
    {
        key->subkeys[i]->obj.name->parent = NULL;
        release_object( key->subkeys[i] );
    }
    free( key->subkeys );
    /* unconditionally notify everything waiting on this key */
    while ((ptr = list_head( &key->notify_list )))
    {
        struct notify *notify = LIST_ENTRY( ptr, struct notify, entry );
        do_notification( key, notify, 1 );
    }
}

/* mark a key and all its parents as dirty (modified) */
static void make_dirty( struct key *key )
{
    while (key)
    {
        if (key->flags & (KEY_DIRTY|KEY_VOLATILE)) return;  /* nothing to do */
        key->flags |= KEY_DIRTY;
        key = get_parent( key );
    }
}

/* mark a key and all its subkeys as clean (not modified) */
static void make_clean( struct key *key )
{
    int i;

    if (key->flags & KEY_VOLATILE) return;
    if (!(key->flags & KEY_DIRTY)) return;
    key->flags &= ~KEY_DIRTY;
    for (i = 0; i <= key->last_subkey; i++) make_clean( key->subkeys[i] );
}

/* go through all the notifications and send them if necessary */
static void check_notify( struct key *key, unsigned int change, int not_subtree )
{
    struct list *ptr, *next;

    LIST_FOR_EACH_SAFE( ptr, next, &key->notify_list )
    {
        struct notify *n = LIST_ENTRY( ptr, struct notify, entry );
        if ( ( not_subtree || n->subtree ) && ( change & n->filter ) )
            do_notification( key, n, 0 );
    }
}

/* update key modification time */
static void touch_key( struct key *key, unsigned int change )
{
    key->modif = current_time;
    make_dirty( key );

    /* do notifications */
    check_notify( key, change, 1 );
    for (key = get_parent( key ); key; key = get_parent( key )) check_notify( key, change, 0 );
}

/* get the wow6432node key if any, grabbing it and releasing the original key */
static struct key *grab_wow6432node( struct key *key )
{
    struct key *ret = key->wow6432node;

    if (!ret) return key;
    if (ret->flags & KEY_WOWSHARE) return key;
    grab_object( ret );
    release_object( key );
    return ret;
}

/* recursively obtain the wow6432node parent key if any */
static struct key *get_wow6432node( struct key *key )
{
    struct key *parent, *ret;
    struct unicode_str name;
    int index;

    if (!key)
        return NULL;

    if (key->wow6432node)
        return key->wow6432node;

    parent = get_parent( key );
    if (parent && key == parent->wow6432node)
        return key;

    if (!(ret = get_wow6432node( parent )))
        return key;

    name.str = key->obj.name->name;
    name.len = key->obj.name->len;
    return find_subkey( ret, name, &index );
}

/* get the real parent key, taking wow6432node into account */
static struct object *get_wow6432_parent( struct key *parent, unsigned int access, struct unicode_str name )
{
    if (parent && !(access & KEY_WOW64_64KEY) && !is_wow6432node( name.str, name.len ))
    {
        struct key *key = get_wow6432node( parent );
        if (key && ((access & KEY_WOW64_32KEY) || (key->flags & KEY_WOWSHARE))) return &key->obj;
    }
    return &parent->obj;
}

/* recursively create a subkey (for internal use only) */
static struct key *create_key_recursive( struct key *root, struct unicode_str name, timeout_t modif )
{
    struct key *key, *parent = (struct key *)grab_object( root );
    struct key_init_data data = { .modif = modif };
    struct object_params params = { .ops = &key_ops, .name = name, .attr = OBJ_OPENIF, .init_data = &data };
    data_size_t len = name.len;

    while (len)
    {
        params.name.len = get_path_element( params.name.str, len );
        params.root = &parent->obj;
        key = create_named_object( &params );
        release_object( parent );
        if (!key) return NULL;
        parent = key;

        /* skip trailing \\ and move to the next element */
        if (params.name.len < len)
        {
            params.name.len += sizeof(WCHAR);
            params.name.str += params.name.len / sizeof(WCHAR);
            len -= params.name.len;
        }
        else break;
    }
    return parent;
}

/* query information about a key or a subkey */
static void enum_key( struct key *key, int index, int info_class, struct enum_key_reply *reply )
{
    int i;
    data_size_t len, namelen, classlen;
    data_size_t max_subkey = 0, max_class = 0;
    data_size_t max_value = 0, max_data = 0;
    WCHAR *fullname = NULL;
    char *data;

    if (key->flags & KEY_PREDEF)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }

    if (index != -1)  /* -1 means use the specified key directly */
    {
        if ((index < 0) || (index > key->last_subkey))
        {
            set_error( STATUS_NO_MORE_ENTRIES );
            return;
        }
        key = key->subkeys[index];
    }

    namelen = key->obj.name->len;
    classlen = key->classlen;

    switch(info_class)
    {
    case KeyNameInformation:
        if (!(fullname = key_get_full_name( &key->obj, ~0u, &namelen ))) return;
        /* fall through */
    case KeyBasicInformation:
        classlen = 0; /* only return the name */
        /* fall through */
    case KeyNodeInformation:
        reply->max_subkey = 0;
        reply->max_class  = 0;
        reply->max_value  = 0;
        reply->max_data   = 0;
        break;
    case KeyFullInformation:
    case KeyCachedInformation:
        for (i = 0; i <= key->last_subkey; i++)
        {
            if (key->subkeys[i]->obj.name->len > max_subkey) max_subkey = key->subkeys[i]->obj.name->len;
            if (key->subkeys[i]->classlen > max_class) max_class = key->subkeys[i]->classlen;
        }
        for (i = 0; i <= key->last_value; i++)
        {
            if (key->values[i].namelen > max_value) max_value = key->values[i].namelen;
            if (key->values[i].len > max_data) max_data = key->values[i].len;
        }
        reply->max_subkey = max_subkey;
        reply->max_class  = max_class;
        reply->max_value  = max_value;
        reply->max_data   = max_data;
        reply->namelen    = namelen;
        if (info_class == KeyCachedInformation)
            classlen = 0; /* don't return any data, only its size */
        namelen = 0;  /* don't return name */
        break;
    default:
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    reply->subkeys = key->last_subkey + 1;
    reply->values  = key->last_value + 1;
    reply->modif   = key->modif;
    reply->total   = namelen + classlen;

    len = min( reply->total, get_reply_max_size() );
    if (len && (data = set_reply_data_size( len )))
    {
        if (len > namelen)
        {
            reply->namelen = namelen;
            data = mem_append( data, key->obj.name->name, namelen );
            memcpy( data, key->class, len - namelen );
        }
        else if (info_class == KeyNameInformation)
        {
            reply->namelen = namelen;
            memcpy( data, fullname, len );
        }
        else
        {
            reply->namelen = len;
            memcpy( data, key->obj.name->name, len );
        }
    }
    free( fullname );
    if (debug_level > 1) dump_operation( key, NULL, "Enum" );
}

/* rename a key and its values */
static void rename_key( struct key *key, struct unicode_str new_name )
{
    struct object_name *new_name_ptr;
    struct key *parent = get_parent( key );
    data_size_t len;
    int i, index, cur_index;

    /* changing to a path is not allowed */
    len = get_path_element( new_name.str, new_name.len );
    if (!len || len != new_name.len || len > MAX_NAME_LEN * sizeof(WCHAR))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    /* check for existing subkey with the same name */
    if (!parent || find_subkey( parent, new_name, &index ))
    {
        set_error( STATUS_CANNOT_DELETE );
        return;
    }

    if (key == parent->wow6432node || is_wow6432node( new_name.str, new_name.len ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (!(new_name_ptr = mem_alloc( offsetof( struct object_name, name[new_name.len / sizeof(WCHAR)] ))))
        return;

    new_name_ptr->obj = &key->obj;
    new_name_ptr->len = new_name.len;
    new_name_ptr->parent = &parent->obj;
    memcpy( new_name_ptr->name, new_name.str, new_name.len );

    for (cur_index = 0; cur_index <= parent->last_subkey; cur_index++)
        if (parent->subkeys[cur_index] == key) break;

    if (cur_index < index)
    {
        --index;
        for (i = cur_index; i < index; ++i) parent->subkeys[i] = parent->subkeys[i+1];
    }
    else if (cur_index > index)
    {
        for (i = cur_index; i > index; --i) parent->subkeys[i] = parent->subkeys[i-1];
    }
    parent->subkeys[index] = key;

    free( key->obj.name );
    key->obj.name = new_name_ptr;

    if (debug_level > 1) dump_operation( key, NULL, "Rename" );
    touch_key( key, REG_NOTIFY_CHANGE_NAME );
}

/* delete a key and its values */
static int delete_key( struct key *key, int recurse )
{
    struct key *parent;

    if (key->flags & KEY_DELETED) return 1;

    if (!(parent = get_parent( key )))
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    if (key->flags & KEY_PREDEF)
    {
        set_error( STATUS_INVALID_HANDLE );
        return 0;
    }

    if (recurse)
    {
        while (key->last_subkey >= 0)
            if (!delete_key( key->subkeys[key->last_subkey], 1 )) return 0;
    }
    else if (key->last_subkey >= 0)  /* we can only delete a key that has no subkeys */
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }

    if (debug_level > 1) dump_operation( key, NULL, "Delete" );
    key->flags |= KEY_DELETED;
    unlink_named_object( &key->obj );
    touch_key( parent, REG_NOTIFY_CHANGE_NAME );
    return 1;
}

/* try to grow the array of values; return 1 if OK, 0 on error */
static int grow_values( struct key *key )
{
    struct key_value *new_val;
    int nb_values;

    if (key->nb_values)
    {
        nb_values = key->nb_values + (key->nb_values / 2);  /* grow by 50% */
        if (!(new_val = realloc( key->values, nb_values * sizeof(*new_val) )))
        {
            set_error( STATUS_NO_MEMORY );
            return 0;
        }
    }
    else
    {
        nb_values = MIN_VALUES;
        if (!(new_val = mem_alloc( nb_values * sizeof(*new_val) ))) return 0;
    }
    key->values = new_val;
    key->nb_values = nb_values;
    return 1;
}

static int compare_registry_value_names( struct unicode_str first, struct unicode_str second )
{
    int ret = memicmp_strW( first.str, second.str, min( first.len, second.len ) );

    return ret ? ret : (first.len > second.len) - (first.len < second.len);
}

/* find the named value of a given key and return its index in the array */
static struct key_value *find_value( const struct key *key, struct unicode_str name, int *index )
{
    int i, min, max, res;

    min = 0;
    max = key->last_value;
    while (min <= max)
    {
        i = min + (max - min) / 2;
        res = compare_registry_value_names( (struct unicode_str){key->values[i].name, key->values[i].namelen}, name );
        if (!res)
        {
            *index = i;
            return &key->values[i];
        }
        if (res > 0) max = i - 1;
        else min = i + 1;
    }
    *index = min;  /* this is where we should insert it */
    return NULL;
}

/* insert a new value; the index must have been returned by find_value */
static struct key_value *insert_value( struct key *key, struct unicode_str name, int index )
{
    struct key_value *value;
    WCHAR *new_name = NULL;
    int i;

    if (name.len > MAX_VALUE_LEN * sizeof(WCHAR))
    {
        set_error( STATUS_NAME_TOO_LONG );
        return NULL;
    }
    if (key->last_value + 1 == key->nb_values)
    {
        if (!grow_values( key )) return NULL;
    }
    if (name.len && !(new_name = memdup( name.str, name.len ))) return NULL;
    for (i = ++key->last_value; i > index; i--) key->values[i] = key->values[i - 1];
    value = &key->values[index];
    value->name    = new_name;
    value->namelen = name.len;
    value->len     = 0;
    value->data    = NULL;
    return value;
}

/* set a key value */
static void set_value( struct key *key, struct unicode_str name,
                       int type, const void *data, data_size_t len )
{
    struct key_value *value;
    void *ptr = NULL;
    int index;

    if (key->flags & KEY_PREDEF)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }

    if ((value = find_value( key, name, &index )))
    {
        /* check if the new value is identical to the existing one */
        if (value->type == type && value->len == len &&
            value->data && !memcmp( value->data, data, len ))
        {
            if (debug_level > 1) dump_operation( key, value, "Skip setting" );
            return;
        }
    }

    if (key->flags & KEY_SYMLINK)
    {
        if (type != REG_LINK || name.len != symlink_str.len ||
            memicmp_strW( name.str, symlink_str.str, name.len ))
        {
            set_error( STATUS_ACCESS_DENIED );
            return;
        }
    }

    if (len && !(ptr = memdup( data, len ))) return;

    if (!value)
    {
        if (!(value = insert_value( key, name, index )))
        {
            free( ptr );
            return;
        }
    }
    else free( value->data ); /* already existing, free previous data */

    value->type  = type;
    value->len   = len;
    value->data  = ptr;
    touch_key( key, REG_NOTIFY_CHANGE_LAST_SET );
    if (debug_level > 1) dump_operation( key, value, "Set" );
}

/* get a key value */
static void get_value( struct key *key, struct unicode_str name, int *type, data_size_t *len )
{
    struct key_value *value;
    int index;

    if (key->flags & KEY_PREDEF)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }

    if ((value = find_value( key, name, &index )))
    {
        *type = value->type;
        *len  = value->len;
        if (value->data) set_reply_data( value->data, min( value->len, get_reply_max_size() ));
        if (debug_level > 1) dump_operation( key, value, "Get" );
    }
    else
    {
        *type = -1;
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
    }
}

/* enumerate a key value */
static void enum_value( struct key *key, int i, int info_class, struct enum_key_value_reply *reply )
{
    struct key_value *value;

    if (key->flags & KEY_PREDEF)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }

    if (i < 0 || i > key->last_value) set_error( STATUS_NO_MORE_ENTRIES );
    else
    {
        void *data;
        data_size_t namelen, maxlen;

        value = &key->values[i];
        reply->type = value->type;
        namelen = value->namelen;

        switch(info_class)
        {
        case KeyValueBasicInformation:
            reply->total = namelen;
            break;
        case KeyValueFullInformation:
            reply->total = namelen + value->len;
            break;
        case KeyValuePartialInformation:
            reply->total = value->len;
            namelen = 0;
            break;
        default:
            set_error( STATUS_INVALID_PARAMETER );
            return;
        }

        maxlen = min( reply->total, get_reply_max_size() );
        if (maxlen && ((data = set_reply_data_size( maxlen ))))
        {
            if (maxlen > namelen)
            {
                reply->namelen = namelen;
                data = mem_append( data, value->name, namelen );
                memcpy( data, value->data, maxlen - namelen );
            }
            else
            {
                reply->namelen = maxlen;
                memcpy( data, value->name, maxlen );
            }
        }
        if (debug_level > 1) dump_operation( key, value, "Enum" );
    }
}

/* delete a value */
static void delete_value( struct key *key, struct unicode_str name )
{
    struct key_value *value;
    int i, index, nb_values;

    if (key->flags & KEY_PREDEF)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }

    if (!(value = find_value( key, name, &index )))
    {
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        return;
    }
    if (debug_level > 1) dump_operation( key, value, "Delete" );
    free( value->name );
    free( value->data );
    for (i = index; i < key->last_value; i++) key->values[i] = key->values[i + 1];
    key->last_value--;
    touch_key( key, REG_NOTIFY_CHANGE_LAST_SET );

    /* try to shrink the array */
    nb_values = key->nb_values;
    if (nb_values > MIN_VALUES && key->last_value < nb_values / 2)
    {
        struct key_value *new_val;
        nb_values -= nb_values / 3;  /* shrink by 33% */
        if (nb_values < MIN_VALUES) nb_values = MIN_VALUES;
        if (!(new_val = realloc( key->values, nb_values * sizeof(*new_val) ))) return;
        key->values = new_val;
        key->nb_values = nb_values;
    }
}

/* get the registry key corresponding to an hkey handle */
static struct key *get_hkey_obj( obj_handle_t hkey, unsigned int access )
{
    struct key *key = (struct key *)get_handle_obj( current->process, hkey, access, &key_ops );

    if (key && key->flags & KEY_DELETED)
    {
        set_error( STATUS_KEY_DELETED );
        release_object( key );
        key = NULL;
    }
    return key;
}

/* read a line from the input file */
static int read_next_line( struct file_load_info *info )
{
    char *newbuf;
    int newlen, pos = 0;

    info->line++;
    for (;;)
    {
        if (!fgets( info->buffer + pos, info->len - pos, info->file ))
            return (pos != 0);  /* EOF */
        pos = strlen(info->buffer);
        if (!pos) return -1;  /* malformed input beginning with NUL */
        if (info->buffer[pos-1] == '\n')
        {
            /* got a full line */
            info->buffer[--pos] = 0;
            if (pos > 0 && info->buffer[pos-1] == '\r') info->buffer[pos-1] = 0;
            return 1;
        }
        if (pos < info->len - 1) return 1;  /* EOF but something was read */

        /* need to enlarge the buffer */
        newlen = info->len + info->len / 2;
        if (!(newbuf = realloc( info->buffer, newlen )))
        {
            set_error( STATUS_NO_MEMORY );
            return -1;
        }
        info->buffer = newbuf;
        info->len = newlen;
    }
}

/* make sure the temp buffer holds enough space */
static int get_file_tmp_space( struct file_load_info *info, size_t size )
{
    WCHAR *tmp;
    if (info->tmplen >= size) return 1;
    if (!(tmp = realloc( info->tmp, size )))
    {
        set_error( STATUS_NO_MEMORY );
        return 0;
    }
    info->tmp = tmp;
    info->tmplen = size;
    return 1;
}

/* report an error while loading an input file */
static void file_read_error( const char *err, struct file_load_info *info )
{
    const char *line = info->buffer, *start = line;

    while (isspace( (unsigned char)*start )) ++start;
    if (!strncmp( start, APPX_HIVE_PREFIX, sizeof(APPX_HIVE_PREFIX) - 1 ) ||
        !strncmp( start, OWNERSHIP_HIVE_PREFIX, sizeof(OWNERSHIP_HIVE_PREFIX) - 1 )) line = "(private AppX metadata)";
    if (info->filename)
        fprintf( stderr, "%s:%d: %s '%s'\n", info->filename, info->line, err, line );
    else
        fprintf( stderr, "<fd>:%d: %s '%s'\n", info->line, err, line );
}

/* convert a data type tag to a value type */
static int get_data_type( const char *buffer, int *type, int *parse_type )
{
    struct data_type { const char *tag; int len; int type; int parse_type; };

    static const struct data_type data_types[] =
    {                   /* actual type */  /* type to assume for parsing */
        { "\"",        1,   REG_SZ,              REG_SZ },
        { "str:\"",    5,   REG_SZ,              REG_SZ },
        { "str(2):\"", 8,   REG_EXPAND_SZ,       REG_SZ },
        { "str(7):\"", 8,   REG_MULTI_SZ,        REG_SZ },
        { "hex:",      4,   REG_BINARY,          REG_BINARY },
        { "dword:",    6,   REG_DWORD,           REG_DWORD },
        { "hex(",      4,   -1,                  REG_BINARY },
        { NULL,        0,    0,                  0 }
    };

    const struct data_type *ptr;
    char *end;

    for (ptr = data_types; ptr->tag; ptr++)
    {
        if (strncmp( ptr->tag, buffer, ptr->len )) continue;
        *parse_type = ptr->parse_type;
        if ((*type = ptr->type) != -1) return ptr->len;
        /* "hex(xx):" is special */
        *type = (int)strtoul( buffer + 4, &end, 16 );
        if ((end <= buffer) || strncmp( end, "):", 2 )) return 0;
        return end + 2 - buffer;
    }
    return 0;
}

/* load and create a key from the input file */
static struct key *load_key( struct key *base, const char *buffer, int prefix_len,
                             struct file_load_info *info, timeout_t *modif )
{
    WCHAR *p;
    struct unicode_str name;
    int res;
    unsigned int mod;
    data_size_t len;

    if (!get_file_tmp_space( info, strlen(buffer) * sizeof(WCHAR) )) return NULL;

    len = info->tmplen;
    if ((res = parse_strW( info->tmp, &len, buffer, ']' )) == -1)
    {
        file_read_error( "Malformed key", info );
        return NULL;
    }
    if (sscanf( buffer + res, " %u", &mod ) == 1)
        *modif = (timeout_t)mod * TICKS_PER_SEC + ticks_1601_to_1970;
    else
        *modif = current_time;

    p = info->tmp;
    while (prefix_len && *p) { if (*p++ == '\\') prefix_len--; }

    if (!*p)
    {
        if (prefix_len > 1)
        {
            file_read_error( "Malformed key", info );
            return NULL;
        }
        /* empty key name, return base key */
        return (struct key *)grab_object( base );
    }
    name.str = p;
    name.len = len - (p - info->tmp + 1) * sizeof(WCHAR);
    return create_key_recursive( base, name, 0 );
}

/* update the modification time of a key (and its parents) after it has been loaded from a file */
static void update_key_time( struct key *key, timeout_t modif )
{
    while (key && !key->modif)
    {
        key->modif = modif;
        key = get_parent( key );
    }
}

/* load a global option from the input file */
static int load_global_option( const char *buffer, struct file_load_info *info )
{
    const char *p;

    if (!strncmp( buffer, "#arch=", 6 ))
    {
        enum prefix_type type;
        p = buffer + 6;
        if (!strcmp( p, "win32" )) type = PREFIX_32BIT;
        else if (!strcmp( p, "win64" )) type = PREFIX_64BIT;
        else
        {
            file_read_error( "Unknown architecture", info );
            set_error( STATUS_NOT_REGISTRY_FILE );
            return 0;
        }
        if (prefix_type == PREFIX_UNKNOWN) prefix_type = type;
        else if (type != prefix_type)
        {
            file_read_error( "Mismatched architecture", info );
            set_error( STATUS_NOT_REGISTRY_FILE );
            return 0;
        }
    }
    /* ignore unknown options */
    return 1;
}

/* load a key option from the input file */
static int load_key_option( struct key *key, const char *buffer, struct file_load_info *info )
{
    const char *p;
    data_size_t len;

    if (!strncmp( buffer, "#time=", 6 ))
    {
        timeout_t modif = 0;
        for (p = buffer + 6; *p; p++)
        {
            if (*p >= '0' && *p <= '9') modif = (modif << 4) | (*p - '0');
            else if (*p >= 'A' && *p <= 'F') modif = (modif << 4) | (*p - 'A' + 10);
            else if (*p >= 'a' && *p <= 'f') modif = (modif << 4) | (*p - 'a' + 10);
            else break;
        }
        update_key_time( key, modif );
    }
    if (!strncmp( buffer, "#class=", 7 ))
    {
        p = buffer + 7;
        if (*p++ != '"') return 0;
        if (!get_file_tmp_space( info, strlen(p) * sizeof(WCHAR) )) return 0;
        len = info->tmplen;
        if (parse_strW( info->tmp, &len, p, '\"' ) == -1) return 0;
        free( key->class );
        if (!(key->class = memdup( info->tmp, len )))
        {
            key->classlen = 0;
            return 0;
        }
        key->classlen = len;
    }
    if (!strncmp( buffer, "#link", 5 )) key->flags |= KEY_SYMLINK;
    /* ignore unknown options */
    return 1;
}

/* parse a comma-separated list of hex digits */
static int parse_hex( unsigned char *dest, data_size_t *len, const char *buffer )
{
    const char *p = buffer;
    data_size_t count = 0;
    char *end;

    while (isxdigit(*p))
    {
        unsigned int val = strtoul( p, &end, 16 );
        if (end == p || val > 0xff) return -1;
        if (count++ >= *len) return -1;  /* dest buffer overflow */
        *dest++ = val;
        p = end;
        while (isspace(*p)) p++;
        if (*p == ',') p++;
        while (isspace(*p)) p++;
    }
    *len = count;
    return p - buffer;
}

/* parse a value name and create the corresponding value */
static struct key_value *parse_value_name( struct key *key, const char *buffer, data_size_t *len,
                                           struct file_load_info *info )
{
    struct key_value *value;
    struct unicode_str name;
    int index;

    if (!get_file_tmp_space( info, strlen(buffer) * sizeof(WCHAR) )) return NULL;
    name.str = info->tmp;
    name.len = info->tmplen;
    if (buffer[0] == '@')
    {
        name.len = 0;
        *len = 1;
    }
    else
    {
        int r = parse_strW( info->tmp, &name.len, buffer + 1, '\"' );
        if (r == -1) goto error;
        *len = r + 1; /* for initial quote */
        name.len -= sizeof(WCHAR);  /* terminating null */
    }
    while (isspace(buffer[*len])) (*len)++;
    if (buffer[*len] != '=') goto error;
    (*len)++;
    while (isspace(buffer[*len])) (*len)++;
    if (!(value = find_value( key, name, &index ))) value = insert_value( key, name, index );
    return value;

 error:
    file_read_error( "Malformed value name", info );
    return NULL;
}

/* load a value from the input file */
static int load_value( struct key *key, const char *buffer, struct file_load_info *info )
{
    DWORD dw;
    void *ptr, *newptr;
    int res, type, parse_type;
    data_size_t maxlen, len;
    struct key_value *value;

    if (!(value = parse_value_name( key, buffer, &len, info ))) return 0;
    if (!(res = get_data_type( buffer + len, &type, &parse_type ))) goto error;
    buffer += len + res;

    switch(parse_type)
    {
    case REG_SZ:
        if (!get_file_tmp_space( info, strlen(buffer) * sizeof(WCHAR) )) return 0;
        len = info->tmplen;
        if (parse_strW( info->tmp, &len, buffer, '\"' ) == -1) goto error;
        ptr = info->tmp;
        break;
    case REG_DWORD:
        dw = strtoul( buffer, NULL, 16 );
        ptr = &dw;
        len = sizeof(dw);
        break;
    case REG_BINARY:  /* hex digits */
        len = 0;
        for (;;)
        {
            maxlen = 1 + strlen(buffer) / 2;  /* at least 2 chars for one hex byte */
            if (!get_file_tmp_space( info, len + maxlen )) return 0;
            if ((res = parse_hex( (unsigned char *)info->tmp + len, &maxlen, buffer )) == -1) goto error;
            len += maxlen;
            buffer += res;
            while (isspace(*buffer)) buffer++;
            if (!*buffer) break;
            if (*buffer != '\\') goto error;
            if (read_next_line( info) != 1) goto error;
            buffer = info->buffer;
            while (isspace(*buffer)) buffer++;
        }
        ptr = info->tmp;
        break;
    default:
        assert(0);
        ptr = NULL;  /* keep compiler quiet */
        break;
    }

    if (!len) newptr = NULL;
    else if (!(newptr = memdup( ptr, len ))) return 0;

    free( value->data );
    value->data = newptr;
    value->len  = len;
    value->type = type;
    return 1;

 error:
    file_read_error( "Malformed value", info );
    free( value->data );
    value->data = NULL;
    value->len  = 0;
    value->type = REG_NONE;
    return 0;
}

/* return the length (in path elements) of name that is part of the key name */
/* for instance if key is USER\foo\bar and name is foo\bar\baz, return 2 */
static int get_prefix_len( struct key *key, const char *name, struct file_load_info *info )
{
    WCHAR *p;
    int res;
    data_size_t len;

    if (!get_file_tmp_space( info, strlen(name) * sizeof(WCHAR) )) return 0;

    len = info->tmplen;
    if (parse_strW( info->tmp, &len, name, ']' ) == -1)
    {
        file_read_error( "Malformed key", info );
        return 0;
    }
    for (p = info->tmp; *p; p++) if (*p == '\\') break;
    len = (p - info->tmp) * sizeof(WCHAR);
    for (res = 1; key != root_key; res++)
    {
        if (len == key->obj.name->len && !memicmp_strW( info->tmp, key->obj.name->name, len )) break;
        key = get_parent( key );
    }
    if (key == root_key) res = 0;  /* no matching name */
    return res;
}

/* The checked snapshot emits this envelope immediately after the signature.
 * Comments keep it out of registry import. Read it with exact byte counts so
 * NUL, short reads and overlong lines cannot be mistaken for a complete record. */
#define APPX_HIVE_HEADER  " 1 "
#define APPX_INSTALL_HEADER " 2 "
#define APPX_HIVE_DATA    " + "
#define APPX_HIVE_END     " end\n"
#define APPX_HIVE_CHUNK   64

static int appx_hive_hex_digit( char digit )
{
    if (digit >= '0' && digit <= '9') return digit - '0';
    if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
    return -1;
}

static bool load_checked_hive_record( FILE *file, struct appx_hive_record *record,
                                      const struct checked_hive_format *format )
{
    char line[sizeof(LOCALSTATE_HIVE_COMMENT APPX_HIVE_DATA) + APPX_HIVE_CHUNK * 2];
    const size_t prefix = strlen( format->prefix ), comment = strlen( format->comment );
    const size_t header = sizeof(APPX_HIVE_HEADER) - 1;
    const size_t data_prefix = comment + sizeof(APPX_HIVE_DATA) - 1;
    data_size_t size = 0, offset, count, i;
    unsigned char *data = NULL;
    fpos_t pos;
    size_t len;
    int high, low;

    if (fgetpos( file, &pos )) return false;
    len = fread( line, 1, comment, file );
    if (ferror( file )) return false;
    if (len < prefix || memcmp( line, format->prefix, prefix ))
        return !fsetpos( file, &pos );

    record->state = APPX_HIVE_MALFORMED;
    if (len != comment || memcmp( line, format->comment, comment )) return false;
    len = header + 8 + 1;
    count = fread( line, 1, len, file );
    if (format == &appx_hive_format && count >= header && !memcmp( line, APPX_INSTALL_HEADER, header ))
        record->install_pending = true;
    if (count != len || ferror( file ) ||
        (!record->install_pending && memcmp( line, APPX_HIVE_HEADER, header )) || line[len - 1] != '\n') return false;
    for (i = 0; i < 8; ++i)
    {
        if ((low = appx_hive_hex_digit( line[header + i] )) < 0) return false;
        size = (size << 4) | low;
    }
    if (size > format->limit) return false;
    if (size && !(data = mem_alloc( size ))) return false;

    for (offset = 0; offset < size; offset += count)
    {
        count = min( APPX_HIVE_CHUNK, size - offset );
        len = data_prefix + count * 2 + 1;
        if (fread( line, 1, len, file ) != len ||
            memcmp( line, format->comment, comment ) ||
            memcmp( line + comment, APPX_HIVE_DATA, sizeof(APPX_HIVE_DATA) - 1 ) ||
            line[len - 1] != '\n') goto malformed;
        for (i = 0; i < count; ++i)
        {
            high = appx_hive_hex_digit( line[data_prefix + i * 2] );
            low = appx_hive_hex_digit( line[data_prefix + i * 2 + 1] );
            if (high < 0 || low < 0) goto malformed;
            data[offset + i] = (high << 4) | low;
        }
    }
    len = comment + sizeof(APPX_HIVE_END) - 1;
    if (fread( line, 1, len, file ) != len || memcmp( line, format->comment, comment ) ||
        memcmp( line + comment, APPX_HIVE_END, sizeof(APPX_HIVE_END) - 1 )) goto malformed;

    record->state = APPX_HIVE_ADOPTED;
    record->size = size;
    record->data = data;
    return true;

malformed:
    free( data );
    return false;
}

static void save_checked_hive_record( FILE *file, const struct appx_hive_record *record,
                                      const struct checked_hive_format *format )
{
    static const char hex[] = "0123456789abcdef";
    char line[APPX_HIVE_CHUNK * 2 + 1];
    data_size_t offset, count, i;

    if (!record || (record->state != APPX_HIVE_ADOPTED &&
                    (format != &loose_hive_format || record->state != APPX_HIVE_QUARANTINED))) return;
    fprintf( file, "%s%s%08x\n", format->comment,
             record->install_pending ? APPX_INSTALL_HEADER : APPX_HIVE_HEADER, record->size );
    for (offset = 0; offset < record->size && !ferror( file ); offset += count)
    {
        count = min( APPX_HIVE_CHUNK, record->size - offset );
        for (i = 0; i < count; ++i)
        {
            line[i * 2] = hex[record->data[offset + i] >> 4];
            line[i * 2 + 1] = hex[record->data[offset + i] & 15];
        }
        line[count * 2] = '\n';
        fputs( format->comment, file );
        fputs( APPX_HIVE_DATA, file );
        fwrite( line, 1, count * 2 + 1, file );
    }
    fputs( format->comment, file );
    fputs( APPX_HIVE_END, file );
}

static const WCHAR localstate_users[] = {'C',':','\\','u','s','e','r','s','\\'};
static const WCHAR localstate_default[] = {'\\','A','p','p','D','a','t','a','\\','L','o','c','a','l'};

static size_t localstate_string_length( const WCHAR *string, size_t capacity )
{
    size_t end = 0, i;

    while (end < capacity && string[end]) ++end;
    if (end == capacity) return 0;
    for (i = end + 1; i < capacity; ++i) if (string[i]) return 0;
    return end;
}

static bool valid_localstate_userprofile( const WCHAR *profile, size_t length )
{
    size_t i;

    if (length <= ARRAY_SIZE(localstate_users) ||
        memicmp_strW( profile, localstate_users, sizeof(localstate_users) ) ||
        profile[length - 1] == '.' || profile[length - 1] == ' ') return false;
    for (i = ARRAY_SIZE(localstate_users); i < length; ++i)
        if (profile[i] < ' ' || profile[i] > '~' || strchr( "\\/\"*:<>?|", profile[i] )) return false;
    return true;
}

static bool valid_localstate_provenance( const struct appx_hive_record *data )
{
    const struct localstate_record *records = (const struct localstate_record *)data->data;
    const struct localstate_record *record;
    unsigned int i, j;
    size_t profile, family, name_len;

    if (data->state == APPX_HIVE_LEGACY) return !data->size && !data->data;
    if (data->state != APPX_HIVE_ADOPTED || !data->size || !data->data ||
        data->size > localstate_hive_format.limit || data->size % sizeof(*records)) return false;
    for (i = 0; i < data->size / sizeof(*records); ++i)
    {
        WCHAR name[PACKAGE_NAME_MAX_LENGTH + 1];
        const struct package_file_identity *id[5];

        record = &records[i];
        id[0] = &record->identity.drive;
        id[1] = &record->identity.profile;
        id[2] = &record->identity.packages;
        id[3] = &record->identity.family;
        id[4] = &record->identity.leaf;
        profile = localstate_string_length( record->profile, ARRAY_SIZE(record->profile) );
        family = localstate_string_length( record->family, ARRAY_SIZE(record->family) );
        if (record->reserved || profile <= ARRAY_SIZE(localstate_default) ||
            !valid_localstate_userprofile( record->profile, profile - ARRAY_SIZE(localstate_default) ) ||
            memicmp_strW( record->profile + profile - ARRAY_SIZE(localstate_default),
                          localstate_default, sizeof(localstate_default) ) ||
            family <= PACKAGE_PUBLISHERID_MAX_LENGTH + 1) return false;
        name_len = family - PACKAGE_PUBLISHERID_MAX_LENGTH - 1;
        if (name_len > PACKAGE_NAME_MAX_LENGTH || record->family[name_len] != '_') return false;
        memcpy( name, record->family, name_len * sizeof(WCHAR) );
        name[name_len] = 0;
        if (!wine_package_valid_string( name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
            !wine_package_valid_publisher_id( record->family + name_len + 1 )) return false;
        for (j = 0; j < ARRAY_SIZE(id); ++j)
            if (!valid_package_file_drive_anchor( id[j] ) || id[j]->fs_type != id[0]->fs_type ||
                memcmp( id[j]->fsid, id[0]->fsid, sizeof(id[j]->fsid) )) return false;
        for (j = 0; j < i; ++j)
            if (wine_package_names_equal( record->family, records[j].family )) return false;
    }
    return true;
}

static void reject_hive_record( struct appx_hive_record *record )
{
    free( record->data );
    *record = (struct appx_hive_record){.state = APPX_HIVE_MALFORMED};
}

struct appx_loose_view
{
    const struct appx_loose_receipt *header;
    const struct appx_loose_scope *scope;
    const struct appx_loose_member *members;
    const struct appx_loose_selector *selectors;
    const struct wine_package_data *data;
};

static bool get_loose_package_name( const struct wine_package_data *data, WCHAR *name )
{
    const WCHAR *package = wine_package_string( data, data->name );
    const WCHAR *resource = wine_package_string( data, data->resource_id );
    const WCHAR *publisher = wine_package_string( data, data->publisher_id );
    unsigned int package_len = wine_package_strlen( package ), resource_len = wine_package_strlen( resource );
    unsigned int publisher_len = wine_package_strlen( publisher ), i;
    char version[48];
    int len;

    len = snprintf( version, sizeof(version), "_%u.%u.%u.%u_x64_", (UINT)(data->version >> 48),
                    (UINT)(data->version >> 32 & 0xffff), (UINT)(data->version >> 16 & 0xffff),
                    (UINT)(data->version & 0xffff) );
    if (len < 0 || len >= sizeof(version) ||
        package_len + len + resource_len + 1 + publisher_len > PACKAGE_FULL_NAME_MAX_LENGTH) return false;

    memcpy( name, package, package_len * sizeof(WCHAR) );
    name += package_len;
    for (i = 0; i < len; ++i) *name++ = version[i];
    memcpy( name, resource, resource_len * sizeof(WCHAR) );
    name += resource_len;
    *name++ = '_';
    memcpy( name, publisher, (publisher_len + 1) * sizeof(WCHAR) );
    return true;
}

static bool loose_same_filesystem( const struct package_file_identity *a, const struct package_file_identity *b )
{
    return a->fs_type == b->fs_type && !memcmp( a->fsid, b->fsid, sizeof(a->fsid) );
}

static bool read_loose_receipt( const void *data, data_size_t size, struct appx_loose_view *view )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1] = {0};
    const struct appx_loose_receipt *header = data;
    struct appx_loose_members derived;
    data_size_t offset;
    unsigned int i, j;

    *view = (struct appx_loose_view){0};
#ifdef WORDS_BIGENDIAN
    return false;
#endif
    if (size < sizeof(*header) || size > loose_hive_format.limit ||
        header->tag != APPX_LOOSE_RECEIPT_TAG || header->version != APPX_LOOSE_RECEIPT_VERSION ||
        header->size != size || !header->generation || header->reserved[0] || header->reserved[1] ||
        header->member_count > APPX_LOOSE_MAX_MEMBERS || header->selector_count > APPX_LOOSE_MAX_MEMBERS)
        return false;
    view->header = header;
    if (!header->record_size) return size == sizeof(*header) && !header->member_count && !header->selector_count;
    offset = sizeof(*header) + sizeof(*view->scope) + header->member_count * sizeof(*view->members) +
             header->selector_count * sizeof(*view->selectors);
    if (offset > size || size - offset != header->record_size) return false;

    view->scope = (const struct appx_loose_scope *)(header + 1);
    view->members = (const struct appx_loose_member *)(view->scope + 1);
    view->selectors = (const struct appx_loose_selector *)(view->members + header->member_count);
    view->data = (const struct wine_package_data *)(view->selectors + header->selector_count);
    if (!wine_package_validate_record( view->data, header->record_size ) ||
        view->data->format != WINE_PACKAGE_DATA_VERSION_5 || view->data->architecture != PROCESSOR_ARCHITECTURE_AMD64 ||
        !get_loose_package_name( view->data, name ) || memcmp( name, view->scope->name, sizeof(name) ) ||
        !valid_package_file_drive_anchor( &view->scope->drive ) ||
        !valid_package_file_drive_anchor( &view->scope->root ) ||
        !loose_same_filesystem( &view->scope->root, &view->scope->drive )) return false;
    appx_loose_collect_members( view->data, &derived, memicmp_upper_strW );
    if (header->member_count != derived.member_count || header->selector_count != derived.selector_count ||
        memcmp( view->selectors, derived.selectors, header->selector_count * sizeof(*view->selectors) )) return false;
    for (i = 0; i < header->member_count; ++i)
    {
        const struct appx_loose_member *member = &view->members[i];

        if (member->path != derived.paths[i] || !valid_package_file_drive_anchor( &member->identity ) ||
            !loose_same_filesystem( &member->identity, &view->scope->root ) ||
            !memcmp( &member->identity, &view->scope->root, sizeof(member->identity) )) return false;
        for (j = 0; j < i; ++j)
            if (!memcmp( &member->identity, &view->members[j].identity, sizeof(member->identity) )) return false;
    }
    return true;
}

/* load all the keys from the input file */
/* prefix_len is the number of key name prefixes to skip, or -1 for autodetection */
static bool load_keys( struct key *key, const char *filename, FILE *f, int prefix_len,
                       struct appx_hive_record *appx_record, struct appx_hive_record *localstate,
                       struct appx_hive_record *ownership, struct appx_hive_record *loose )
{
    struct key *subkey = NULL;
    struct file_load_info info;
    timeout_t modif = current_time;
    bool valid = true, complete = false;
    char *p;
    int ret;

    info.filename = filename;
    info.file   = f;
    info.len    = 4;
    info.tmplen = 4;
    info.line   = 0;
    if (!(info.buffer = mem_alloc( info.len ))) return false;
    if (!(info.tmp = mem_alloc( info.tmplen )))
    {
        free( info.buffer );
        return false;
    }

    if ((read_next_line( &info ) != 1) ||
        strcmp( info.buffer, "WINE REGISTRY Version 2" ))
    {
        set_error( STATUS_NOT_REGISTRY_FILE );
        goto done;
    }

    if (appx_record)
    {
        unsigned int saved_error = get_error();
        fpos_t record_pos;

        if (!load_checked_hive_record( f, appx_record, &appx_hive_format )) goto done;
        if (appx_record->state == APPX_HIVE_ADOPTED)
            info.line += 2 + (appx_record->size + APPX_HIVE_CHUNK - 1) / APPX_HIVE_CHUNK;
        /* If the optional envelope cannot be decoded, replay it as ordinary
         * comments. The decoder may have read past the last comment. */
        if (fgetpos( f, &record_pos )) goto done;
        if (!load_checked_hive_record( f, localstate, &localstate_hive_format ))
        {
            if (ferror( f ) || fsetpos( f, &record_pos )) goto done;
            reject_hive_record( localstate );
            set_error( saved_error );
        }
        else if (localstate->state == APPX_HIVE_ADOPTED)
        {
            info.line += 2 + (localstate->size + APPX_HIVE_CHUNK - 1) / APPX_HIVE_CHUNK;
            if (appx_record->state != APPX_HIVE_ADOPTED || !valid_localstate_provenance( localstate ))
                reject_hive_record( localstate );
        }
        if (fgetpos( f, &record_pos )) goto done;
        if (!load_checked_hive_record( f, ownership, &ownership_hive_format ))
        {
            if (ferror( f ) || fsetpos( f, &record_pos )) goto done;
            reject_hive_record( ownership );
            set_error( saved_error );
        }
        else if (ownership->state == APPX_HIVE_ADOPTED)
        {
            info.line += 2 + (ownership->size + APPX_HIVE_CHUNK - 1) / APPX_HIVE_CHUNK;
            if (appx_record->state != APPX_HIVE_ADOPTED || !ownership->size) reject_hive_record( ownership );
        }
        if (fgetpos( f, &record_pos )) goto done;
        if (!load_checked_hive_record( f, loose, &loose_hive_format ))
        {
            if (ferror( f ) || fsetpos( f, &record_pos )) goto done;
            reject_hive_record( loose );
            set_error( saved_error );
        }
        else if (loose->state == APPX_HIVE_ADOPTED)
        {
            struct appx_loose_view view;

            info.line += 2 + (loose->size + APPX_HIVE_CHUNK - 1) / APPX_HIVE_CHUNK;
            /* The existing main envelope must already bind this receipt to
             * the checked hive. Never let a later legacy save supply it. */
            if (appx_record->state != APPX_HIVE_ADOPTED) reject_hive_record( loose );
            else if (!read_loose_receipt( loose->data, loose->size, &view ))
                loose->state = APPX_HIVE_QUARANTINED;
        }
    }
    while ((ret = read_next_line( &info )) == 1)
    {
        p = info.buffer;
        while (*p && isspace(*p)) p++;
        switch(*p)
        {
        case '[':   /* new key */
            if (subkey)
            {
                update_key_time( subkey, modif );
                release_object( subkey );
            }
            if (prefix_len == -1) prefix_len = get_prefix_len( key, p + 1, &info );
            if (!(subkey = load_key( key, p + 1, prefix_len, &info, &modif )))
            {
                file_read_error( "Error creating key", &info );
                valid = false;
            }
            break;
        case '@':   /* default value */
        case '\"':  /* value */
            if (subkey)
            {
                if (!load_value( subkey, p, &info )) valid = false;
            }
            else
            {
                file_read_error( "Value without key", &info );
                valid = false;
            }
            break;
        case '#':   /* option */
            if (subkey)
            {
                if (!load_key_option( subkey, p, &info )) valid = false;
            }
            else if (!load_global_option( p, &info )) goto done;
            break;
        case ';':   /* comment */
            if (appx_record && !strncmp( p, APPX_HIVE_PREFIX, sizeof(APPX_HIVE_PREFIX) - 1 ))
            {
                appx_record->state = APPX_HIVE_MALFORMED;
                goto done;
            }
            if (localstate && !strncmp( p, LOCALSTATE_HIVE_PREFIX, sizeof(LOCALSTATE_HIVE_PREFIX) - 1 ))
                reject_hive_record( localstate );
            if (ownership && !strncmp( p, OWNERSHIP_HIVE_PREFIX, sizeof(OWNERSHIP_HIVE_PREFIX) - 1 ))
                reject_hive_record( ownership );
            if (loose && !strncmp( p, LOOSE_HIVE_PREFIX, sizeof(LOOSE_HIVE_PREFIX) - 1 ))
                reject_hive_record( loose );
            break;
        case 0:     /* empty line */
            break;
        default:
            file_read_error( "Unrecognized input", &info );
            valid = false;
            break;
        }
    }
    complete = !ret && !ferror( f );

 done:
    if (subkey)
    {
        update_key_time( subkey, modif );
        release_object( subkey );
    }
    free( info.buffer );
    free( info.tmp );
    if (appx_record && !(valid && complete) && appx_record->state != APPX_HIVE_LEGACY)
    {
        free( appx_record->data );
        *appx_record = (struct appx_hive_record){.state = APPX_HIVE_MALFORMED,
                                                .install_pending = appx_record->install_pending};
    }
    if (localstate && !(valid && complete) && localstate->state != APPX_HIVE_LEGACY)
        reject_hive_record( localstate );
    if (ownership && !(valid && complete) && ownership->state != APPX_HIVE_LEGACY)
        reject_hive_record( ownership );
    if (loose && !(valid && complete) && loose->state != APPX_HIVE_LEGACY) reject_hive_record( loose );
    return valid && complete;
}

/* load a part of the registry from a file */
static void load_registry( struct key *key, obj_handle_t handle )
{
    struct file *file;
    int fd;

    if (!(file = get_file_obj( current->process, handle, FILE_READ_DATA ))) return;
    fd = dup( get_file_unix_fd( file ) );
    release_object( file );
    if (fd != -1)
    {
        FILE *f = fdopen( fd, "r" );
        if (f)
        {
            load_keys( key, NULL, f, -1, NULL, NULL, NULL, NULL );
            fclose( f );
        }
        else file_set_error();
    }
}

/* load one of the initial registry files */
static int load_init_registry_from_file( const char *filename, struct key *key )
{
    bool user_hive = !strcmp( filename, "user.reg" ), admitted = false, loaded = false;
    struct save_branch_info *branch;
    struct appx_hive_record appx_record = {0};
    struct appx_hive_record localstate = {0}, ownership = {0}, loose = {0};
    struct stat before, opened, after;
    struct key *recovery;
    int target = -1, index;
    FILE *f;

    if (user_hive) target = stat_registry_target( filename, &before );
    if ((f = fopen( filename, "r" )))
    {
        bool ordinary = target == 1 && !fstat( fileno(f), &opened ) && S_ISREG(opened.st_mode) &&
                        opened.st_nlink == 1 && before.st_dev == opened.st_dev && before.st_ino == opened.st_ino;
        bool valid = load_keys( key, filename, f, 0, user_hive ? &appx_record : NULL,
                                user_hive ? &localstate : NULL, user_hive ? &ownership : NULL, user_hive ? &loose : NULL );

        if (fclose( f )) valid = false;
        if (get_error() == STATUS_NOT_REGISTRY_FILE)
        {
            fprintf( stderr, "%s is not a valid registry file\n", filename );
            free( appx_record.data );
            free( localstate.data );
            free( ownership.data );
            free( loose.data );
            return 1;
        }
        loaded = valid;
        admitted = ordinary && loaded && stat_registry_target( filename, &after ) == 1 &&
                   opened.st_dev == after.st_dev && opened.st_ino == after.st_ino;
    }
    else if (!target && errno == ENOENT)
        admitted = loaded = true;

    assert( save_branch_count < MAX_SAVE_BRANCH_INFO );

    branch = &save_branch_info[save_branch_count++];
    branch->filename = filename;
    branch->key = (struct key *)grab_object( key );
    make_object_permanent( &key->obj );

    if (user_hive)
    {
        recovery = find_subkey( key, appx_recovery_key_name, &index );
        /* A partial load may have failed before reaching the adoption key.
         * Never replace the unreadable prior user hive with that partial image. */
        branch->load_incomplete = !loaded;
        /* A recognized envelope in an unsupported or replaced backing
         * file must gate writes, but its payload is not admitted. */
        if (!admitted && appx_record.state != APPX_HIVE_LEGACY)
        {
            free( appx_record.data );
            appx_record = (struct appx_hive_record){.state = APPX_HIVE_MALFORMED,
                                                   .install_pending = appx_record.install_pending};
        }
        if (!admitted && localstate.state != APPX_HIVE_LEGACY)
            reject_hive_record( &localstate );
        if (!admitted && ownership.state != APPX_HIVE_LEGACY)
            reject_hive_record( &ownership );
        if (!admitted && loose.state != APPX_HIVE_LEGACY) reject_hive_record( &loose );
        branch->appx_record = appx_record;
        branch->localstate_record = localstate;
        branch->ownership_record = ownership;
        branch->loose_receipt = loose;
        branch->checked_adopted = recovery || appx_record.state != APPX_HIVE_LEGACY ||
                                  ownership.state != APPX_HIVE_LEGACY || loose.state != APPX_HIVE_LEGACY;
        branch->checked_admitted = admitted && (appx_record.state == APPX_HIVE_ADOPTED ||
            (!recovery || !(recovery->flags & (KEY_VOLATILE | KEY_DELETED | KEY_SYMLINK | KEY_PREDEF))));
    }
    return (f != NULL);
}

static WCHAR *format_user_registry_path( const struct sid *sid, struct unicode_str *path )
{
    char buffer[7 + 11 + 11 + 11 * ARRAY_SIZE(sid->sub_auth)];
    unsigned int i;
    int len;

    len = snprintf( buffer, sizeof(buffer), "User\\S-%u-%u", sid->revision,
                    ((unsigned int)sid->id_auth[2] << 24) |
                    ((unsigned int)sid->id_auth[3] << 16) |
                    ((unsigned int)sid->id_auth[4] << 8) |
                    ((unsigned int)sid->id_auth[5]) );
    for (i = 0; i < sid->sub_count; i++) len += snprintf( buffer + len, sizeof(buffer) - len, "-%u", sid->sub_auth[i] );
    return ascii_to_unicode_str( buffer, path );
}

#ifdef __aarch64__
static bool supports_aarch32(void)
{
#if defined(HAVE_SYS_PERSONALITY_H)
    int old = personality( PER_LINUX32 );
    if (old == -1) return false;
    personality( old );
    return true;
#endif
    return false;
}
#endif

static void init_supported_machines(void)
{
    unsigned int count = 0;
#ifdef __i386__
    if (prefix_type == PREFIX_32BIT) supported_machines[count++] = IMAGE_FILE_MACHINE_I386;
#elif defined(__x86_64__)
    if (prefix_type == PREFIX_64BIT) supported_machines[count++] = IMAGE_FILE_MACHINE_AMD64;
    supported_machines[count++] = IMAGE_FILE_MACHINE_I386;
#elif defined(__arm__)
    if (prefix_type == PREFIX_32BIT) supported_machines[count++] = IMAGE_FILE_MACHINE_ARMNT;
#elif defined(__aarch64__)
    if (prefix_type == PREFIX_64BIT)
    {
        supported_machines[count++] = IMAGE_FILE_MACHINE_ARM64;
        supported_machines[count++] = IMAGE_FILE_MACHINE_I386;
        if (supports_aarch32()) supported_machines[count++] = IMAGE_FILE_MACHINE_ARMNT;
        supported_machines[count++] = IMAGE_FILE_MACHINE_AMD64;
    }
#else
#error Unsupported machine
#endif
    supported_machines_count = count;
    native_machine = supported_machines[0];
}

static void recover_appx_install_at_startup( struct key *user );

/* registry initialisation */
void init_registry(void)
{
    static const WCHAR REGISTRY[] = {'\\','R','E','G','I','S','T','R','Y'};
    static const WCHAR HKLM[] = { 'M','a','c','h','i','n','e' };
    static const WCHAR HKU_default[] = { 'U','s','e','r','\\','.','D','e','f','a','u','l','t' };
    static const WCHAR classes_i386[] = {'S','o','f','t','w','a','r','e','\\',
                                         'C','l','a','s','s','e','s','\\',
                                         'W','o','w','6','4','3','2','N','o','d','e'};
    static const WCHAR classes_arm[] = {'S','o','f','t','w','a','r','e','\\',
                                        'C','l','a','s','s','e','s','\\',
                                        'W','o','w','A','A','3','2','N','o','d','e'};
    static const WCHAR perflib[] = {'S','o','f','t','w','a','r','e','\\',
                                    'M','i','c','r','o','s','o','f','t','\\',
                                    'W','i','n','d','o','w','s',' ','N','T','\\',
                                    'C','u','r','r','e','n','t','V','e','r','s','i','o','n','\\',
                                    'P','e','r','f','l','i','b','\\',
                                    '0','0','9'};
    static const WCHAR controlset[] = {'S','y','s','t','e','m','\\',
                                       'C','u','r','r','e','n','t','C','o','n','t','r','o','l','S','e','t'};
    static const WCHAR controlset001_path[] = {'\\','R','e','g','i','s','t','r','y','\\',
                                               'M','a','c','h','i','n','e','\\',
                                               'S','y','s','t','e','m','\\',
                                               'C','o','n','t','r','o','l','S','e','t','0','0','1'};
    static const struct unicode_str root_name = { REGISTRY, sizeof(REGISTRY) };
    static const struct unicode_str HKLM_name = { HKLM, sizeof(HKLM) };
    static const struct unicode_str HKU_name = { HKU_default, sizeof(HKU_default) };
    static const struct unicode_str perflib_name = { perflib, sizeof(perflib) };
    static const struct unicode_str controlset_name = { controlset, sizeof(controlset) };

    WCHAR *current_user_path;
    struct unicode_str current_user_str;
    struct key *key, *hklm, *hkcu;
    unsigned int i;
    char *p;
    struct key_init_data data = { .modif = current_time };
    struct object_params params = { .ops = &key_ops, .name = root_name,
                                    .attr = OBJ_PERMANENT, .init_data = &data };


    /* switch to the config dir */

    if (fchdir( config_dir_fd ) == -1) fatal_error( "chdir to config dir: %s\n", strerror( errno ));

    /* create the root key */
    root_key = create_named_object( &params );
    assert( root_key );
    release_object( root_key );

    /* load system.reg into Registry\Machine */

    if (!(hklm = create_key_recursive( root_key, HKLM_name, current_time )))
        fatal_error( "could not create Machine registry key\n" );

    if (!load_init_registry_from_file( "system.reg", hklm ))
    {
        if ((p = getenv( "WINEARCH" )) && !strcmp( p, "win32" ))
            prefix_type = PREFIX_32BIT;
        else
            prefix_type = sizeof(void *) > sizeof(int) ? PREFIX_64BIT : PREFIX_32BIT;

        if ((key = create_key_recursive( hklm, controlset_name, current_time )))
        {
            key->flags |= KEY_SYMLINK;
            set_value( key, symlink_str, REG_LINK, controlset001_path, sizeof(controlset001_path) );
            release_object( key );
        }
    }
    else if (prefix_type == PREFIX_UNKNOWN)
        prefix_type = PREFIX_32BIT;

    init_supported_machines();

    /* load userdef.reg into Registry\User\.Default */

    if (!(key = create_key_recursive( root_key, HKU_name, current_time )))
        fatal_error( "could not create User\\.Default registry key\n" );

    load_init_registry_from_file( "userdef.reg", key );
    release_object( key );

    /* load user.reg into HKEY_CURRENT_USER */

    /* FIXME: match default user in token.c. should get from process token instead */
    current_user_path = format_user_registry_path( &local_user_sid, &current_user_str );
    if (!current_user_path ||
        !(hkcu = create_key_recursive( root_key, current_user_str, current_time )))
        fatal_error( "could not create HKEY_CURRENT_USER registry key\n" );
    free( current_user_path );
    load_init_registry_from_file( "user.reg", hkcu );
    recover_appx_install_at_startup( hkcu );

    /* set the shared flag on Software\Classes\Wow6432Node for all platforms */
    for (i = 1; i < supported_machines_count; i++)
    {
        struct unicode_str name;

        switch (supported_machines[i])
        {
        case IMAGE_FILE_MACHINE_I386:  name.str = classes_i386;  name.len = sizeof(classes_i386);  break;
        case IMAGE_FILE_MACHINE_ARMNT: name.str = classes_arm;   name.len = sizeof(classes_arm);   break;
        default: continue;
        }
        if ((key = create_key_recursive( hklm, name, current_time )))
        {
            key->flags |= KEY_WOWSHARE;
            release_object( key );
        }
        /* FIXME: handle HKCU too */
    }

    if ((key = create_key_recursive( hklm, perflib_name, current_time )))
    {
        key->flags |= KEY_PREDEF;
        release_object( key );
    }

    release_object( hklm );
    release_object( hkcu );

    /* start the periodic save timer */
    set_periodic_save_timer();

    /* create windows directories */

    if (!mkdir( "drive_c/windows", 0777 ))
    {
        mkdir( "drive_c/windows/system32", 0777 );
        for (i = 1; i < supported_machines_count; i++)
        {
            switch (supported_machines[i])
            {
            case IMAGE_FILE_MACHINE_I386:  mkdir( "drive_c/windows/syswow64", 0777 ); break;
            case IMAGE_FILE_MACHINE_ARMNT: mkdir( "drive_c/windows/sysarm32", 0777 ); break;
            }
        }
    }

    /* go back to the server dir */
    if (fchdir( server_dir_fd ) == -1) fatal_error( "chdir to server dir: %s\n", strerror( errno ));
}

/* save a registry branch to a file */
static void save_all_subkeys( struct key *key, FILE *f, bool exact_keys,
                              const struct save_branch_info *branch )
{
    fprintf( f, "WINE REGISTRY Version 2\n" );
    if (branch)
    {
        save_checked_hive_record( f, &branch->appx_record, &appx_hive_format );
        save_checked_hive_record( f, &branch->localstate_record, &localstate_hive_format );
        save_checked_hive_record( f, &branch->ownership_record, &ownership_hive_format );
        save_checked_hive_record( f, &branch->loose_receipt, &loose_hive_format );
    }
    fprintf( f, ";; All keys relative to " );
    dump_path( key, NULL, f );
    fprintf( f, "\n" );
    switch (prefix_type)
    {
    case PREFIX_32BIT:
        fprintf( f, "\n#arch=win32\n" );
        break;
    case PREFIX_64BIT:
        fprintf( f, "\n#arch=win64\n" );
        break;
    default:
        break;
    }
    save_subkeys( key, key, f, exact_keys );
}

enum registry_publication
{
    REGISTRY_UNPUBLISHED,
    REGISTRY_PUBLISHED_UNSYNCED,
    REGISTRY_PUBLISHED_SYNCED,
};

static int stat_registry_target( const char *name, struct stat *st )
{
    int ret;

    do ret = fstatat( config_dir_fd, name, st, AT_SYMLINK_NOFOLLOW );
    while (ret == -1 && errno == EINTR);
    if (ret == -1) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st->st_mode) || st->st_nlink != 1)
    {
        errno = EINVAL;
        return -1;
    }
    return 1;
}

static int sync_registry_fd( int fd )
{
    int ret;

    do ret = fsync( fd );
    while (ret == -1 && errno == EINTR);
    return ret;
}

/* Publish a resolved persistent branch. The caller owns in-memory state and
 * interprets errno on either failure result. A successful rename is the
 * publication point, even if the following directory sync fails. */
static enum registry_publication save_branch_checked( const struct save_branch_info *branch )
{
    struct stat before, after;
    const struct appx_hive_record *record = &branch->appx_record;
    const struct appx_hive_record *localstate = &branch->localstate_record;
    const struct appx_hive_record *ownership = &branch->ownership_record;
    const struct appx_hive_record *loose = &branch->loose_receipt;
    const char *name = branch->filename;
    unsigned int count;
    char tmp[48];
    int fd = -1, exists, current, error;
    FILE *file;

    if (record->state == APPX_HIVE_MALFORMED || record->size > APPX_RECOVERY_MAX_BYTES ||
        (record->state == APPX_HIVE_ADOPTED ? strcmp( name, "user.reg" )
                                          : record->state != APPX_HIVE_LEGACY || record->size) ||
        (!!record->size != !!record->data) || localstate->size > localstate_hive_format.limit ||
        (localstate->state == APPX_HIVE_ADOPTED ? record->state != APPX_HIVE_ADOPTED || !localstate->size
                                              : (localstate->state != APPX_HIVE_LEGACY &&
                                                 localstate->state != APPX_HIVE_MALFORMED) || localstate->size) ||
        (!!localstate->size != !!localstate->data) ||
        ownership->size > ownership_hive_format.limit || ownership->install_pending ||
        (!!ownership->size != !!ownership->data) ||
        (ownership->state == APPX_HIVE_ADOPTED ? record->state != APPX_HIVE_ADOPTED || !ownership->size
                                             : ownership->state != APPX_HIVE_LEGACY || ownership->size) ||
        loose->size > loose_hive_format.limit || loose->install_pending || (!!loose->size != !!loose->data) ||
        (loose->state == APPX_HIVE_ADOPTED ? record->state != APPX_HIVE_ADOPTED || !loose->size
         : loose->state != APPX_HIVE_QUARANTINED && (loose->state != APPX_HIVE_LEGACY || loose->size)))
    {
        errno = EINVAL;
        return REGISTRY_UNPUBLISHED;
    }
    if (!name[0] || strchr( name, '/' ) || !strcmp( name, "." ) || !strcmp( name, ".." ))
    {
        errno = EINVAL;
        return REGISTRY_UNPUBLISHED;
    }
    if ((exists = stat_registry_target( name, &before )) == -1) return REGISTRY_UNPUBLISHED;

    for (count = 0; count < 256; ++count)
    {
        snprintf( tmp, sizeof(tmp), "reg-checked-%lx-%02x.tmp", (unsigned long)getpid(), count );
        if (!strcmp( tmp, name )) continue;
        do fd = openat( config_dir_fd, tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600 );
        while (fd == -1 && errno == EINTR);
        if (fd != -1) break;
        if (errno != EEXIST) return REGISTRY_UNPUBLISHED;
    }
    if (fd == -1)
    {
        errno = EEXIST;
        return REGISTRY_UNPUBLISHED;
    }
    /* A restrictive umask must not leave a successfully published hive
     * unreadable on restart. */
    if (fchmod( fd, 0600 ) == -1 || !(file = fdopen( fd, "w" )))
    {
        error = errno;
        close( fd );
        goto failed;
    }

    errno = 0;
    save_all_subkeys( branch->key, file, true, branch );
    error = ferror( file ) ? (errno ? errno : EIO) : 0;
    if (!error && fflush( file ) == EOF) error = errno;
    if (!error && sync_registry_fd( fd ) == -1) error = errno;
    if (fclose( file ) == EOF && !error) error = errno;
    if (error) goto failed;

    /* Detect a changed target before rename. The prefix directory is owned
     * by the caller; this check does not serialize outside Unix writers. */
    if ((current = stat_registry_target( name, &after )) == -1)
    {
        error = errno;
        goto failed;
    }
    if (current != exists || (exists && (before.st_dev != after.st_dev || before.st_ino != after.st_ino)))
    {
        error = EBUSY;
        goto failed;
    }
    if (renameat( config_dir_fd, tmp, config_dir_fd, name ) == -1)
    {
        error = errno;
        goto failed;
    }

    if (sync_registry_fd( config_dir_fd ) == -1) return REGISTRY_PUBLISHED_UNSYNCED;
    return REGISTRY_PUBLISHED_SYNCED;

failed:
    unlinkat( config_dir_fd, tmp, 0 );
    errno = error;
    return REGISTRY_UNPUBLISHED;
}

/* A directory-only retry confirms the already published snapshot. Later
 * changes may still need saving, so it must not clear the dirty flags. */
static bool sync_registered_branch( struct save_branch_info *branch )
{
    if (!branch->sync_pending) return true;
    if (sync_registry_fd( config_dir_fd ) == -1) return false;
    branch->sync_pending = false;
    return true;
}

static enum registry_publication publish_checked_branch( struct save_branch_info *branch )
{
    enum registry_publication publication;

    if (!branch->checked_admitted)
    {
        errno = EINVAL;
        return REGISTRY_UNPUBLISHED;
    }
    if (!sync_registered_branch( branch )) return REGISTRY_UNPUBLISHED;

    publication = save_branch_checked( branch );
    if (publication != REGISTRY_UNPUBLISHED)
    {
        branch->checked_adopted = true;
        branch->sync_pending = publication == REGISTRY_PUBLISHED_UNSYNCED;
    }
    return publication;
}

struct registry_value_image
{
    unsigned int type;
    data_size_t len;
    const void *data;
    bool present;
};

struct registry_value_change
{
    struct key *key;
    struct unicode_str name;
    struct registry_value_image before, after;
};

/* The newly allocated array initially shares all unchanged elements with the
 * live key. Track ownership of the one changed element independently. */
struct staged_value_change
{
    struct key *key;
    struct key_value *values;
    int nb_values, last_value;
    timeout_t modif;
    void *new_name, *new_data;
    void *old_name, *old_data;
};

static bool registry_value_matches( const struct key_value *value, const struct registry_value_image *image )
{
    if (!value) return !image->present;
    return image->present && value->type == image->type && value->len == image->len &&
           (!image->len || !memcmp( value->data, image->data, image->len ));
}

static struct save_branch_info *find_user_save_branch( struct key *key )
{
    int i;

    for (; key; key = get_parent( key ))
    {
        if (key->flags & (KEY_DELETED | KEY_VOLATILE | KEY_PREDEF | KEY_SYMLINK)) return NULL;
        for (i = 0; i < save_branch_count; ++i)
            if (key == save_branch_info[i].key)
                return !strcmp( save_branch_info[i].filename, "user.reg" ) ? &save_branch_info[i] : NULL;
    }
    return NULL;
}

static NTSTATUS stage_registry_value( const struct registry_value_change *change, struct staged_value_change *stage )
{
    const struct registry_value_image *after = &change->after;
    struct key *key = change->key;
    struct key_value *value;
    int count, index, tail;

    if (change->name.len > MAX_VALUE_LEN * sizeof(WCHAR)) return STATUS_NAME_TOO_LONG;
    if (change->name.len % sizeof(WCHAR)) return STATUS_INVALID_PARAMETER;
    value = find_value( key, change->name, &index );
    if (!registry_value_matches( value, &change->before )) return STATUS_TRANSACTIONAL_CONFLICT;
    if (registry_value_matches( value, after )) return STATUS_SUCCESS;

    count = key->last_value + 1 + after->present - (value != NULL);
    stage->nb_values = max( MIN_VALUES, count );
    if (!(stage->values = malloc( (size_t)stage->nb_values * sizeof(*stage->values) ))) return STATUS_NO_MEMORY;

    if (after->present)
    {
        struct key_value next;

        if (value) next.name = value->name;
        else
        {
            if (change->name.len && !(stage->new_name = memdup( change->name.str, change->name.len )))
                return STATUS_NO_MEMORY;
            next.name = stage->new_name;
        }
        if (after->len && !(stage->new_data = memdup( after->data, after->len ))) return STATUS_NO_MEMORY;
        next.namelen = change->name.len;
        next.type = after->type;
        next.len = after->len;
        next.data = stage->new_data;
        stage->values[index] = next;
    }
    if (index) memcpy( stage->values, key->values, index * sizeof(*stage->values) );
    tail = key->last_value + 1 - index - (value != NULL);
    if (tail)
        memcpy( stage->values + index + after->present, key->values + index + (value != NULL),
                tail * sizeof(*stage->values) );
    if (value)
    {
        if (!after->present) stage->old_name = value->name;
        stage->old_data = value->data;
    }
    stage->last_value = count - 1;
    stage->modif = current_time;
    stage->key = key;
    return STATUS_SUCCESS;
}

static void swap_staged_value( struct staged_value_change *stage )
{
    struct key *key = stage->key;
    struct key_value *values;
    timeout_t modif;
    int nb_values, last_value;

    if (!key) return;
    values = key->values;
    nb_values = key->nb_values;
    last_value = key->last_value;
    modif = key->modif;
    key->values = stage->values;
    key->nb_values = stage->nb_values;
    key->last_value = stage->last_value;
    key->modif = stage->modif;
    stage->values = values;
    stage->nb_values = nb_values;
    stage->last_value = last_value;
    stage->modif = modif;
}

static void release_staged_value( struct staged_value_change *stage, enum registry_publication publication )
{
    if (publication == REGISTRY_UNPUBLISHED)
    {
        free( stage->new_name );
        free( stage->new_data );
    }
    else
    {
        free( stage->old_name );
        free( stage->old_data );
    }
    free( stage->values );
}

/* Called in one server request, with access to both distinct keys already
 * checked. The resolver and save run without exposing the staged values
 * through a notification or another request. */
static NTSTATUS publish_registry_pair( const struct registry_value_change *first,
                                       const struct registry_value_change *second,
                                       enum registry_publication *publication )
{
    const struct registry_value_change *changes[] = {first, second};
    struct staged_value_change staged[ARRAY_SIZE(changes)] = {{0}};
    struct save_branch_info *branch;
    unsigned int i;
    int error;
    NTSTATUS status;

    *publication = REGISTRY_UNPUBLISHED;
    if (first->key == second->key) return STATUS_INVALID_PARAMETER;
    if (!first->key && (first->before.present || first->after.present)) return STATUS_TRANSACTIONAL_CONFLICT;
    if (!(branch = find_user_save_branch( second->key )) ||
        (first->key && branch != find_user_save_branch( first->key )) || !branch->checked_admitted)
        return STATUS_NOT_SUPPORTED;

    for (i = 0; i < ARRAY_SIZE(changes); ++i)
        if (changes[i]->key && (status = stage_registry_value( changes[i], &staged[i] ))) goto done;

    for (i = 0; i < ARRAY_SIZE(staged); ++i) swap_staged_value( &staged[i] );
    *publication = publish_checked_branch( branch );
    error = errno;
    if (*publication == REGISTRY_UNPUBLISHED)
        for (i = 0; i < ARRAY_SIZE(staged); ++i) swap_staged_value( &staged[i] );
    else
    {
        /* Both assignments are already visible together to the next server
         * request. Only a confirmed save may clear the branch dirty bits. */
        for (i = 0; i < ARRAY_SIZE(staged); ++i)
            if (staged[i].key) touch_key( staged[i].key, REG_NOTIFY_CHANGE_LAST_SET );
        if (*publication == REGISTRY_PUBLISHED_SYNCED) make_clean( branch->key );
    }
    if (*publication != REGISTRY_PUBLISHED_SYNCED)
    {
        errno = error;
        file_set_error();
        status = get_error();
    }

done:
    for (i = 0; i < ARRAY_SIZE(staged); ++i)
        release_staged_value( &staged[i], *publication );
    return status;
}

/* Unchanged values and the names of replacements are borrowed from the live
 * array. Keep explicit ownership of allocated names/data and retired payloads. */
struct staged_catalog_entry
{
    const struct key_value *old;
    int index;
    bool changed;
    void *new_name, *new_data;
    void *old_name, *old_data;
};

static NTSTATUS stage_appx_catalog_batch( const struct registry_value_change *changes, unsigned int count,
                                         struct staged_value_change *stage, struct staged_catalog_entry *entries )
{
    struct key *key = changes[0].key;
    struct key_value *next;
    size_t value_count = key->last_value + 1;
    unsigned int i;
    int source = 0, span;
    bool changed = false;

    /* Indices refer to the original array throughout. Strict ordering also
     * excludes two changes to the same case-insensitive registry name. */
    for (i = 0; i < count; ++i)
    {
        const struct registry_value_change *change = &changes[i];
        struct staged_catalog_entry *entry = &entries[i];

        if (change->key != key) return STATUS_INVALID_PARAMETER;
        if (change->name.len > MAX_VALUE_LEN * sizeof(WCHAR)) return STATUS_NAME_TOO_LONG;
        if (change->name.len % sizeof(WCHAR) || (change->name.len && !change->name.str) ||
            (change->before.present && change->before.len && !change->before.data) ||
            (change->after.present && change->after.len && !change->after.data)) return STATUS_INVALID_PARAMETER;
        if (i && compare_registry_value_names( changes[i - 1].name, change->name ) >= 0)
            return STATUS_INVALID_PARAMETER;
        entry->old = find_value( key, change->name, &entry->index );
        if (!registry_value_matches( entry->old, &change->before )) return STATUS_TRANSACTIONAL_CONFLICT;
        if (registry_value_matches( entry->old, &change->after )) continue;

        entry->changed = changed = true;
        if (!entry->old) ++value_count;
        else if (!change->after.present) --value_count;
    }

    if (!changed) return STATUS_SUCCESS;
    if (value_count > INT_MAX || max( MIN_VALUES, value_count ) > SIZE_MAX / sizeof(*stage->values))
        return STATUS_NO_MEMORY;
    stage->nb_values = max( MIN_VALUES, value_count );
    if (!(stage->values = malloc( (size_t)stage->nb_values * sizeof(*stage->values) ))) return STATUS_NO_MEMORY;

    next = stage->values;
    for (i = 0; i < count; ++i)
    {
        const struct registry_value_change *change = &changes[i];
        const struct registry_value_image *after = &change->after;
        struct staged_catalog_entry *entry = &entries[i];

        if (!entry->changed) continue;
        span = entry->index - source;
        if (span) memcpy( next, key->values + source, span * sizeof(*next) );
        next += span;
        source = entry->index + (entry->old != NULL);

        if (entry->old)
        {
            if (!after->present) entry->old_name = entry->old->name;
            entry->old_data = entry->old->data;
        }
        if (!after->present) continue;
        if (!entry->old && change->name.len &&
            !(entry->new_name = memdup( change->name.str, change->name.len ))) return STATUS_NO_MEMORY;
        if (after->len && !(entry->new_data = memdup( after->data, after->len ))) return STATUS_NO_MEMORY;
        *next++ = (struct key_value){.name = entry->old ? entry->old->name : entry->new_name,
                                     .namelen = change->name.len, .type = after->type,
                                     .len = after->len, .data = entry->new_data};
    }
    span = key->last_value + 1 - source;
    if (span) memcpy( next, key->values + source, span * sizeof(*next) );
    stage->last_value = (int)value_count - 1;
    stage->modif = current_time;
    stage->key = key;
    return STATUS_SUCCESS;
}

static void release_appx_catalog_entries( struct staged_catalog_entry *entries, unsigned int count,
                                          enum registry_publication publication )
{
    unsigned int i;

    if (!entries) return;
    for (i = 0; i < count; ++i)
    {
        if (publication == REGISTRY_UNPUBLISHED)
        {
            free( entries[i].new_name );
            free( entries[i].new_data );
        }
        else
        {
            free( entries[i].old_name );
            free( entries[i].old_data );
        }
    }
    free( entries );
}

/* save a registry branch to a file handle */
static void save_registry( struct key *key, obj_handle_t handle )
{
    struct file *file;
    int fd;

    if (!(file = get_file_obj( current->process, handle, FILE_WRITE_DATA ))) return;
    fd = dup( get_file_unix_fd( file ) );
    release_object( file );
    if (fd != -1)
    {
        FILE *f = fdopen( fd, "w" );
        if (f)
        {
            save_all_subkeys( key, f, false, NULL );
            if (fclose( f )) file_set_error();
        }
        else
        {
            file_set_error();
            close( fd );
        }
    }
}

/* save a registry branch to a file */
static int save_branch( struct key *key, const char *filename )
{
    struct stat st;
    char tmp[32];
    int fd, count = 0, ret = 0;
    FILE *f;

    if (!(key->flags & KEY_DIRTY))
    {
        if (debug_level > 1) dump_operation( key, NULL, "Not saving clean" );
        return 1;
    }
    tmp[0] = 0;

    /* test the file type */

    if ((fd = open( filename, O_WRONLY )) != -1)
    {
        /* if file is not a regular file or has multiple links or is accessed
         * via symbolic links, write directly into it; otherwise use a temp file */
        if (!lstat( filename, &st ) && (!S_ISREG(st.st_mode) || st.st_nlink > 1))
        {
            ftruncate( fd, 0 );
            goto save;
        }
        close( fd );
    }

    /* create a temp file */

    for (;;)
    {
        snprintf( tmp, sizeof(tmp), "reg%lx%04x.tmp", (long) getpid(), count++ );
        if ((fd = open( tmp, O_CREAT | O_EXCL | O_WRONLY, 0666 )) != -1) break;
        if (errno != EEXIST) goto done;
        close( fd );
    }

    /* now save to it */

 save:
    if (!(f = fdopen( fd, "w" )))
    {
        if (tmp[0]) unlink( tmp );
        close( fd );
        goto done;
    }

    if (debug_level > 1)
    {
        fprintf( stderr, "%s: ", filename );
        dump_operation( key, NULL, "saving" );
    }

    save_all_subkeys( key, f, false, NULL );
    ret = !fclose(f);

    if (tmp[0])
    {
        /* if successfully written, rename to final name */
        if (ret) ret = !rename( tmp, filename );
        if (!ret) unlink( tmp );
    }

done:
    if (ret) make_clean( key );
    return ret;
}

static bool save_registered_branch( struct save_branch_info *branch )
{
    if (branch->load_incomplete)
    {
        errno = EIO;
        return false;
    }
    if (!branch->checked_adopted) return save_branch( branch->key, branch->filename );
    if (!branch->checked_admitted)
    {
        errno = EINVAL;
        return false;
    }
    if (!sync_registered_branch( branch )) return false;
    if (!(branch->key->flags & KEY_DIRTY)) return true;
    if (publish_checked_branch( branch ) != REGISTRY_PUBLISHED_SYNCED) return false;
    make_clean( branch->key );
    return true;
}

/* periodic saving of the registry */
static void periodic_save( void *arg )
{
    int i;

    if (fchdir( config_dir_fd ) == -1) return;
    save_timeout_user = NULL;
    for (i = 0; i < save_branch_count; i++)
        save_registered_branch( &save_branch_info[i] );
    if (fchdir( server_dir_fd ) == -1) fatal_error( "chdir to server dir: %s\n", strerror( errno ));
    set_periodic_save_timer();
}

/* start the periodic save timer */
static void set_periodic_save_timer(void)
{
    if (save_timeout_user) remove_timeout_user( save_timeout_user );
    save_timeout_user = add_timeout_user( save_period, periodic_save, NULL );
}

/* save the modified registry branches to disk */
void flush_registry(void)
{
    int i;

    if (fchdir( config_dir_fd ) == -1) return;
    for (i = 0; i < save_branch_count; i++)
    {
        if (!save_registered_branch( &save_branch_info[i] ))
        {
            fprintf( stderr, "wineserver: could not save registry branch to %s",
                     save_branch_info[i].filename );
            perror( " " );
        }
    }
    if (fchdir( server_dir_fd ) == -1) fatal_error( "chdir to server dir: %s\n", strerror( errno ));
}


/* create a registry key */
DECL_HANDLER(create_key)
{
    struct key *key, *parent = NULL;
    unsigned int access = req->access;
    struct key_init_data data = { .options = req->options, .modif = current_time };
    struct object_params params = { .ops = &key_ops, .init_data = &data };

    if (!get_req_object_attributes( &params )) return;
    if (params.root) release_object( params.root );
    data.class = get_req_data_after_objattr( &params, &data.classlen );

    if (!is_wow64_process( current->process )) access = (access & ~KEY_WOW64_32KEY) | KEY_WOW64_64KEY;
    if (!(access & KEY_WOW64_64KEY)) params.attr |= OBJ_KEY_WOW64;
    if (req->options & REG_OPTION_CREATE_LINK) params.attr = (params.attr & ~OBJ_OPENIF) | OBJ_OPENLINK;

    if (params.objattr->rootdir)
    {
        if (!(parent = get_hkey_obj( params.objattr->rootdir, 0 ))) return;
        params.root = get_wow6432_parent( parent, access, params.name );
    }

    if ((key = params.name.len ? create_named_object( &params ) : open_named_object( &params )))
    {
        if (!params.name.len || get_error() == STATUS_OBJECT_NAME_EXISTS)
        {
            if (key->flags & KEY_PREDEF) set_error( STATUS_PREDEFINED_HANDLE );
            if (!(access & KEY_WOW64_64KEY)) key = grab_wow6432node( key );
            reply->hkey = alloc_handle( current->process, key, access, params.attr );
        }
        else
        {
            reply->hkey = alloc_handle_no_access_check( current->process, key,
                                                        access, params.attr );
            if (parent) touch_key( get_parent( key ), REG_NOTIFY_CHANGE_NAME );
            if (debug_level > 1) dump_operation( key, NULL, "Create" );
        }
        release_object( key );
    }

    if (parent) release_object( parent );
}

/* open a registry key */
DECL_HANDLER(open_key)
{
    struct key *key, *parent = NULL;
    unsigned int access = req->access;
    struct object_params params = { .ops = &key_ops, .name = get_req_unicode_str(),
                                    .attr = req->attributes };

    if (!is_wow64_process( current->process )) access = (access & ~KEY_WOW64_32KEY) | KEY_WOW64_64KEY;
    if (!(access & KEY_WOW64_64KEY)) params.attr |= OBJ_KEY_WOW64;

    if (req->parent)
    {
        if (!(parent = get_hkey_obj( req->parent, 0 ))) return;
        params.root = get_wow6432_parent( parent, access, params.name );
    }

    if ((key = open_named_object( &params )))
    {
        if (!(access & KEY_WOW64_64KEY)) key = grab_wow6432node( key );
        if (key->flags & KEY_PREDEF) set_error( STATUS_PREDEFINED_HANDLE );
        reply->hkey = alloc_handle( current->process, key, access, req->attributes );
        if (debug_level > 1) dump_operation( key, NULL, "Open" );
        release_object( key );
    }
    if (parent) release_object( parent );
}

/* delete a registry key */
DECL_HANDLER(delete_key)
{
    struct key *key = (struct key *)get_handle_obj( current->process, req->hkey, DELETE, &key_ops );

    if (key)
    {
        delete_key( key, 0 );
        release_object( key );
    }
}

/* flush a registry key */
DECL_HANDLER(flush_key)
{
    struct key *key = get_hkey_obj( req->hkey, 0 );
    if (key)
    {
        /* we don't need to do anything here with the current implementation */
        release_object( key );
    }
}

/* enumerate registry subkeys */
DECL_HANDLER(enum_key)
{
    struct key *key;

    if ((key = get_hkey_obj( req->hkey, req->index == -1 ? 0 : KEY_ENUMERATE_SUB_KEYS )))
    {
        enum_key( key, req->index, req->info_class, reply );
        release_object( key );
    }
}

/* set a value of a registry key */
DECL_HANDLER(set_key_value)
{
    struct key *key;
    struct unicode_str name;

    if (req->namelen > get_req_data_size())
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    name.str = get_req_data();
    name.len = (req->namelen / sizeof(WCHAR)) * sizeof(WCHAR);

    if ((key = get_hkey_obj( req->hkey, KEY_SET_VALUE )))
    {
        data_size_t datalen = get_req_data_size() - req->namelen;
        const char *data = (const char *)get_req_data() + req->namelen;

        set_value( key, name, req->type, data, datalen );
        release_object( key );
    }
}

/* retrieve the value of a registry key */
DECL_HANDLER(get_key_value)
{
    struct key *key;
    struct unicode_str name = get_req_unicode_str();

    reply->total = 0;
    if ((key = get_hkey_obj( req->hkey, KEY_QUERY_VALUE )))
    {
        get_value( key, name, &reply->type, &reply->total );
        release_object( key );
    }
}

/* enumerate the value of a registry key */
DECL_HANDLER(enum_key_value)
{
    struct key *key;

    if ((key = get_hkey_obj( req->hkey, KEY_QUERY_VALUE )))
    {
        enum_value( key, req->index, req->info_class, reply );
        release_object( key );
    }
}

/* delete a value of a registry key */
DECL_HANDLER(delete_key_value)
{
    struct key *key;
    struct unicode_str name = get_req_unicode_str();

    if ((key = get_hkey_obj( req->hkey, KEY_SET_VALUE )))
    {
        delete_value( key, name );
        release_object( key );
    }
}

/* load a registry branch from a file */
DECL_HANDLER(load_registry)
{
    struct key *key, *parent = NULL;
    struct key_init_data data = { .modif = current_time };
    struct object_params params = { .ops = &key_ops, .init_data = &data };

    if (!get_req_object_attributes( &params )) return;
    if (params.root) release_object( params.root );

    if (!thread_single_check_privilege( current, SeRestorePrivilege ))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return;
    }
    if (params.objattr->rootdir)
    {
        if (!(parent = get_hkey_obj( params.objattr->rootdir, 0 ))) return;
        params.root = &parent->obj;
    }

    if ((key = create_named_object( &params )))
    {
        load_registry( key, req->file );
        release_object( key );
    }
    if (parent) release_object( parent );
}

DECL_HANDLER(unload_registry)
{
    struct key *key, *parent = NULL;
    struct object_params params = { .ops = &key_ops, .name = get_req_unicode_str(),
                                    .attr = req->attributes };

    if (!thread_single_check_privilege( current, SeRestorePrivilege ))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return;
    }

    if (req->parent)
    {
        if (!(parent = get_hkey_obj( req->parent, 0 ))) return;
        params.root = &parent->obj;
    }

    if ((key = open_named_object( &params )))
    {
        if (key->obj.handle_count)
            set_error( STATUS_CANNOT_DELETE );
        else if (key->obj.is_permanent)
            set_error( STATUS_ACCESS_DENIED );
        else
            delete_key( key, 1 );     /* FIXME */
        release_object( key );
    }
    if (parent) release_object( parent );
}

/* save a registry branch to a file */
DECL_HANDLER(save_registry)
{
    struct key *key;

    if (!thread_single_check_privilege( current, SeBackupPrivilege ))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return;
    }

    if ((key = get_hkey_obj( req->hkey, 0 )))
    {
        save_registry( key, req->file );
        release_object( key );
    }
}

/* add a registry key change notification */
DECL_HANDLER(set_registry_notification)
{
    struct key *key;
    struct event *event;
    struct notify *notify;

    key = get_hkey_obj( req->hkey, KEY_NOTIFY );
    if (key)
    {
        event = get_event_obj( current->process, req->event, SYNCHRONIZE );
        if (event)
        {
            notify = find_notify( key, current->process, req->hkey );
            if (!notify)
            {
                notify = mem_alloc( sizeof(*notify) );
                if (notify)
                {
                    notify->events  = NULL;
                    notify->event_count = 0;
                    notify->subtree = req->subtree;
                    notify->filter  = req->filter;
                    notify->hkey    = req->hkey;
                    notify->process = current->process;
                    list_add_head( &key->notify_list, &notify->entry );
                }
            }
            if (notify)
            {
                struct event **new_array;

                if ((new_array = realloc( notify->events, (notify->event_count + 1) * sizeof(*notify->events) )))
                {
                    notify->events = new_array;
                    notify->events[notify->event_count++] = (struct event *)grab_object( event );
                    reset_event( event );
                    set_error( STATUS_PENDING );
                }
                else set_error( STATUS_NO_MEMORY );
            }
            release_object( event );
        }
        release_object( key );
    }
}

/* rename a registry key */
DECL_HANDLER(rename_key)
{
    struct unicode_str name = get_req_unicode_str();
    struct key *key;

    key = get_hkey_obj( req->hkey, KEY_WRITE );
    if (key)
    {
        rename_key( key, name );
        release_object( key );
    }
}


/* Only these physical names can be modified by the package recovery request. */
static const WCHAR appx_softwareW[] = {'S','o','f','t','w','a','r','e'};
static const WCHAR appx_wineW[] = {'W','i','n','e'};
static const WCHAR appx_appmodelW[] = {'A','p','p','M','o','d','e','l'};
static const WCHAR appx_packagesW[] = {'P','a','c','k','a','g','e','s'};
static const WCHAR appx_preparedW[] = {'P','r','e','p','a','r','e','d'};
static const struct unicode_str appx_catalog_path[] =
{
    {appx_softwareW, sizeof(appx_softwareW)}, {appx_wineW, sizeof(appx_wineW)},
    {appx_appmodelW, sizeof(appx_appmodelW)}, {appx_packagesW, sizeof(appx_packagesW)},
};
static const struct unicode_str appx_prepared = {appx_preparedW, sizeof(appx_preparedW)};

struct appx_created_keys
{
    struct
    {
        struct key *key, *parent;
        timeout_t parent_modif;
    } entries[ARRAY_SIZE(appx_catalog_path) + 1];
    unsigned int count;
};

static NTSTATUS find_appx_child( struct key *parent, struct unicode_str name, struct key **key )
{
    int index;

    *key = find_subkey( parent, name, &index );
    if (*key && ((*key)->flags & (KEY_DELETED | KEY_VOLATILE | KEY_PREDEF | KEY_SYMLINK)))
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

static NTSTATUS open_appx_catalog( struct key *user, struct key **catalog, unsigned int *depth )
{
    struct key *parent = user, *key;
    NTSTATUS status;

    for (*depth = 0; *depth < ARRAY_SIZE(appx_catalog_path); ++*depth)
    {
        if ((status = find_appx_child( parent, appx_catalog_path[*depth], &key ))) return status;
        if (!key) break;
        parent = key;
    }
    *catalog = parent;
    return STATUS_SUCCESS;
}

static struct unicode_str appx_package_family( const struct wine_package_data *data, WCHAR *family )
{
    const WCHAR *name = wine_package_string( data, data->name );
    const WCHAR *publisher = wine_package_string( data, data->publisher_id );
    unsigned int len = wine_package_strlen( name );

    memcpy( family, name, len * sizeof(WCHAR) );
    family[len++] = '_';
    memcpy( family + len, publisher, (PACKAGE_PUBLISHERID_MAX_LENGTH + 1) * sizeof(WCHAR) );
    return (struct unicode_str){family, (len + PACKAGE_PUBLISHERID_MAX_LENGTH) * sizeof(WCHAR)};
}

static bool equal_appx_names( struct unicode_str left, struct unicode_str right )
{
    return left.len == right.len && !memicmp_strW( left.str, right.str, left.len );
}

static bool appx_full_name_in_family( struct unicode_str full_name, struct unicode_str family )
{
    unsigned int i, count = full_name.len / sizeof(WCHAR), first = count, last = count;

    for (i = 0; i < count; ++i)
        if (full_name.str[i] == '_')
        {
            if (first == count) first = i;
            last = i;
        }
    return first && first < last && last + 1 < count && (first + count - last) * sizeof(WCHAR) == family.len &&
           !memicmp_strW( full_name.str, family.str, first * sizeof(WCHAR) ) &&
           !memicmp_strW( full_name.str + last, family.str + first, (count - last) * sizeof(WCHAR) );
}

static const struct wine_package_data *get_catalog_package( struct unicode_str name, unsigned int type,
                                                           const void *data, data_size_t size )
{
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];

    if (type != REG_BINARY || name.len >= sizeof(full_name) || name.len % sizeof(WCHAR) ||
        !wine_package_validate( data, size )) return NULL;
    memcpy( full_name, name.str, name.len );
    full_name[name.len / sizeof(WCHAR)] = 0;
    if (wine_package_strlen( full_name ) * sizeof(WCHAR) != name.len ||
        !wine_package_value_identity( full_name, data )) return NULL;
    return data;
}

/* The server owns this snapshot for the duration of the request. Resolve
 * every dependency to one explicit framework in declaration order. */
static NTSTATUS resolve_loose_frameworks( struct key *user, const struct wine_package_data *data,
                                          const struct wine_package_data **frameworks, unsigned int *count )
{
    WCHAR name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], candidate[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    struct unicode_str family = appx_package_family( data, name );
    const struct wine_package_data *package;
    const struct wine_package_dependency *dependencies = wine_package_dependencies( data, count );
    enum wine_package_dependency_match match;
    const struct key_value *value;
    struct key *key;
    unsigned int depth, j, access = KEY_QUERY_VALUE;
    NTSTATUS status;
    int i;

    if ((status = open_appx_catalog( user, &key, &depth ))) return status;
    if (depth < ARRAY_SIZE(appx_catalog_path)) return frameworks && *count ?
                                                   STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
    if (!check_object_access( NULL, &key->obj, &access )) return get_error();
    if (frameworks) memset( frameworks, 0, *count * sizeof(*frameworks) );
    for (i = 0; i <= key->last_value; ++i)
    {
        value = &key->values[i];
        if (!(package = get_catalog_package( (struct unicode_str){value->name, value->namelen},
                                             value->type, value->data, value->len ))) return STATUS_DATA_ERROR;
        if (equal_appx_names( family, appx_package_family( package, candidate ) ))
            return STATUS_OBJECT_NAME_COLLISION;
        if (!frameworks) continue;
        for (j = 0; j < *count; ++j)
        {
            match = wine_package_dependency_match( data, &dependencies[j], package );
            if (match == WINE_PACKAGE_DEPENDENCY_NONE) continue;
            if (match != WINE_PACKAGE_DEPENDENCY_CONCRETE || wine_package_is_implicit( package ) || frameworks[j])
                return STATUS_DUPLICATE_NAME;
            frameworks[j] = package;
            break;
        }
    }
    if (frameworks) for (j = 0; j < *count; ++j) if (!frameworks[j]) return STATUS_OBJECT_NAME_NOT_FOUND;
    return STATUS_SUCCESS;
}

static NTSTATUS check_loose_catalog_change( const struct save_branch_info *branch,
                                           const struct registry_value_change *changes, unsigned int count )
{
    const struct appx_hive_record *record = &branch->loose_receipt;
    WCHAR name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], candidate[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    const struct wine_package_dependency *dependencies;
    const struct wine_package_data *package;
    const struct registry_value_image *image;
    struct appx_loose_view view;
    struct unicode_str family;
    unsigned int i, j, k, dependency_count;
    NTSTATUS status;
    void *data;

    if (!count || !record->size || record->state == APPX_HIVE_QUARANTINED) return STATUS_SUCCESS;
    if (!read_loose_receipt( record->data, record->size, &view )) return STATUS_DATA_ERROR;
    if (!view.data) return STATUS_SUCCESS;
    family = appx_package_family( view.data, name );
    dependencies = wine_package_dependencies( view.data, &dependency_count );
    for (i = 0; i < count; ++i)
    {
        const struct registry_value_change *change = &changes[i];

        if (change->before.present && change->after.present &&
            change->before.type == change->after.type && change->before.len == change->after.len &&
            (!change->before.len || !memcmp( change->before.data, change->after.data, change->before.len ))) continue;
        for (j = 0; j < 2; ++j)
        {
            image = j ? &change->after : &change->before;
            if (!image->present) continue;
            /* The UTF-16 name in a transaction need not align its images. */
            if (!(data = memdup( image->data, image->len ))) return STATUS_NO_MEMORY;
            status = STATUS_SUCCESS;
            if (!(package = get_catalog_package( change->name, image->type, data, image->len )))
                status = STATUS_DATA_ERROR;
            else if (j && equal_appx_names( family, appx_package_family( package, candidate ) ))
                status = STATUS_OBJECT_NAME_COLLISION;
            else for (k = 0; k < dependency_count; ++k)
                if (wine_package_dependency_match( view.data, &dependencies[k], package ) != WINE_PACKAGE_DEPENDENCY_NONE)
                {
                    status = STATUS_TRANSACTIONAL_CONFLICT;
                    break;
                }
            free( data );
            if (status) return status;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS stage_appx_key( struct key *parent, struct unicode_str name, struct appx_created_keys *created,
                               struct key **key )
{
    struct key_init_data data = {.modif = current_time};
    struct object_params params = {.ops = &key_ops, .root = &parent->obj, .name = name,
                                   .attr = OBJ_CASE_INSENSITIVE, .init_data = &data};
    unsigned int access = KEY_CREATE_SUB_KEY, index = created->count;

    if (!check_object_access( NULL, &parent->obj, &access )) return get_error();
    if (!(*key = create_named_object( &params ))) return get_error();
    assert( index < ARRAY_SIZE(created->entries) );
    created->entries[index].key = *key;
    created->entries[index].parent = parent;
    created->entries[index].parent_modif = parent->modif;
    ++created->count;
    parent->modif = current_time;
    return STATUS_SUCCESS;
}

static void finish_appx_keys( struct appx_created_keys *created, enum registry_publication publication )
{
    while (created->count)
    {
        unsigned int index = --created->count;
        struct key *parent = created->entries[index].parent, *key = created->entries[index].key;

        if (publication == REGISTRY_UNPUBLISHED)
        {
            parent->modif = created->entries[index].parent_modif;
            unlink_named_object( &key->obj );
        }
        else touch_key( parent, REG_NOTIFY_CHANGE_NAME );
        release_object( key );
    }
}

/* Publish a server-owned pending record, or retire it with an optional
 * batch of changes to the same catalog key. The caller has checked the catalog and
 * handle authority. A visible rename transfers next's allocation to the
 * branch even when the directory sync subsequently fails. */
static NTSTATUS replace_appx_hive_records( struct save_branch_info *branch, const struct registry_value_change *changes,
                                           unsigned int count, struct appx_hive_record *next,
                                           struct appx_hive_record *localstate, struct appx_hive_record *ownership,
                                           struct appx_hive_record *loose,
                                           enum registry_publication *publication )
{
    struct appx_hive_record old = branch->appx_record;
    struct appx_hive_record old_localstate = branch->localstate_record;
    struct appx_hive_record old_ownership = branch->ownership_record;
    struct appx_hive_record old_loose = branch->loose_receipt;
    struct staged_value_change staged = {0};
    struct staged_catalog_entry *entries = NULL;
    struct key *legacy;
    NTSTATUS status;
    int index, error;

    *publication = REGISTRY_UNPUBLISHED;
    if (!branch->checked_admitted || branch->load_incomplete ||
        branch != find_user_save_branch( branch->key ) ||
        (old.state != APPX_HIVE_LEGACY && old.state != APPX_HIVE_ADOPTED) ||
        old_ownership.state == APPX_HIVE_MALFORMED || old_loose.state == APPX_HIVE_MALFORMED ||
        (loose && old_loose.state == APPX_HIVE_QUARANTINED))
        return STATUS_NOT_SUPPORTED;
    if (next->state != APPX_HIVE_ADOPTED || next->size > APPX_RECOVERY_MAX_BYTES ||
        !!next->size != !!next->data || (count && !changes)) return STATUS_INVALID_PARAMETER;
    if ((status = find_appx_child( branch->key, appx_recovery_key_name, &legacy ))) return status;
    if (legacy && find_value( legacy, appx_prepared, &index )) return STATUS_TRANSACTIONAL_CONFLICT;
    if (count)
    {
        if (find_user_save_branch( changes[0].key ) != branch) return STATUS_NOT_SUPPORTED;
        if ((status = check_loose_catalog_change( branch, changes, count ))) return status;
        if (count == 1) status = stage_registry_value( changes, &staged );
        else
        {
            if (!(entries = calloc( count, sizeof(*entries) ))) return STATUS_NO_MEMORY;
            status = stage_appx_catalog_batch( changes, count, &staged, entries );
        }
        if (status) goto done;
    }

    if (localstate) branch->localstate_record = *localstate;
    if (ownership) branch->ownership_record = *ownership;
    if (loose) branch->loose_receipt = *loose;
    branch->appx_record = *next;
    swap_staged_value( &staged );
    *publication = publish_checked_branch( branch );
    error = errno;
    if (*publication == REGISTRY_UNPUBLISHED)
    {
        branch->localstate_record = old_localstate;
        branch->ownership_record = old_ownership;
        branch->loose_receipt = old_loose;
        branch->appx_record = old;
        swap_staged_value( &staged );
    }
    else
    {
        if (localstate)
        {
            *localstate = (struct appx_hive_record){0};
            free( old_localstate.data );
        }
        if (ownership)
        {
            *ownership = (struct appx_hive_record){0};
            free( old_ownership.data );
        }
        if (loose)
        {
            *loose = (struct appx_hive_record){0};
            free( old_loose.data );
        }
        *next = (struct appx_hive_record){0};
        free( old.data );
        if (staged.key) touch_key( staged.key, REG_NOTIFY_CHANGE_LAST_SET );
        if (*publication == REGISTRY_PUBLISHED_SYNCED) make_clean( branch->key );
    }

    status = STATUS_SUCCESS;
    if (*publication != REGISTRY_PUBLISHED_SYNCED)
    {
        errno = error;
        file_set_error();
        status = get_error();
    }

done:
    release_appx_catalog_entries( entries, count, *publication );
    release_staged_value( &staged, *publication );
    return status;
}

static NTSTATUS publish_appx_hive_record( struct save_branch_info *branch, const struct registry_value_change *changes,
                                          unsigned int count, struct appx_hive_record *next,
                                          struct appx_hive_record *localstate,
                                          enum registry_publication *publication )
{
    *publication = REGISTRY_UNPUBLISHED;
    if (branch->ownership_record.state != APPX_HIVE_LEGACY) return STATUS_TRANSACTIONAL_CONFLICT;
    if (count && next->size) return STATUS_INVALID_PARAMETER;
    if (!!branch->appx_record.size == !!next->size) return STATUS_TRANSACTIONAL_CONFLICT;
    return replace_appx_hive_records( branch, changes, count, next, localstate, NULL, NULL, publication );
}

static NTSTATUS validate_appx_catalog_image( const struct wine_appx_recovery_view *view )
{
    struct wine_package_data *value;
    NTSTATUS status = STATUS_INVALID_PARAMETER;

    if (!view->header.after_size) return STATUS_SUCCESS;
    if (!(value = memdup( view->after, view->header.after_size ))) return STATUS_NO_MEMORY;
    if (wine_package_validate( value, view->header.after_size ) &&
        (value->format == WINE_PACKAGE_DATA_VERSION ||
         (value->format == WINE_PACKAGE_DATA_VERSION_2 && !wine_package_is_implicit( value ))) &&
        wine_package_value_identity( view->name, value )) status = STATUS_SUCCESS;
    free( value );
    return status;
}

static NTSTATUS transact_appx_catalog( struct key *user, struct key *recovery,
                                      const struct package_registry_transaction_request *req,
                                      enum registry_publication *publication )
{
    struct registry_value_change catalog = {0}, intent = {.key = recovery, .name = appx_prepared};
    struct wine_appx_recovery_view view;
    struct appx_created_keys created = {0};
    struct key *parent, *next;
    unsigned int depth, access;
    bool catalog_exists, prepare = req->operation == APPX_REGISTRY_PREPARE;
    bool commit = req->operation == APPX_REGISTRY_COMMIT;
    struct key_value *prepared;
    NTSTATUS status;
    int index;

    if (!wine_appx_recovery_decode( get_req_data(), get_req_data_size(), &view ))
        return STATUS_INVALID_PARAMETER;
    if ((status = open_appx_catalog( user, &parent, &depth ))) return status;
    catalog_exists = depth == ARRAY_SIZE(appx_catalog_path);
    if (catalog_exists != !!(view.header.flags & WINE_APPX_RECOVERY_BEFORE_KEY))
        return STATUS_TRANSACTIONAL_CONFLICT;
    if (catalog_exists)
    {
        access = KEY_QUERY_VALUE | (prepare || commit ? KEY_SET_VALUE : 0);
        if (!check_object_access( NULL, &parent->obj, &access )) return get_error();
        catalog.key = parent;
    }
    else if (prepare && (view.header.flags & WINE_APPX_RECOVERY_AFTER_VALUE))
    {
        access = KEY_CREATE_SUB_KEY;
        if (!check_object_access( NULL, &parent->obj, &access )) return get_error();
    }

    if (prepare)
        intent.after = (struct registry_value_image){REG_BINARY, get_req_data_size(), get_req_data(), true};
    else
        intent.before = (struct registry_value_image){REG_BINARY, get_req_data_size(), get_req_data(), true};
    if (recovery)
    {
        access = KEY_QUERY_VALUE | KEY_SET_VALUE;
        if (!check_object_access( NULL, &recovery->obj, &access )) return get_error();
        prepared = find_value( recovery, appx_prepared, &index );
        if (!registry_value_matches( prepared, &intent.before )) return STATUS_TRANSACTIONAL_CONFLICT;
    }
    else if (!prepare) return STATUS_TRANSACTIONAL_CONFLICT;

    if (prepare || commit)
        if ((status = validate_appx_catalog_image( &view ))) return status;

    catalog.name = (struct unicode_str){view.name, view.header.name_size};
    catalog.before = (struct registry_value_image){view.header.before_type, view.header.before_size, view.before,
                                                  !!(view.header.flags & WINE_APPX_RECOVERY_BEFORE_VALUE)};
    catalog.after = catalog.before;
    if (commit)
        catalog.after = (struct registry_value_image){REG_BINARY, view.header.after_size, view.after,
                                                     !!(view.header.flags & WINE_APPX_RECOVERY_AFTER_VALUE)};

    if (!recovery && (status = stage_appx_key( user, appx_recovery_key_name, &created, &intent.key ))) goto done;
    if (!catalog_exists && catalog.after.present)
    {
        for (; depth < ARRAY_SIZE(appx_catalog_path); ++depth)
        {
            if ((status = stage_appx_key( parent, appx_catalog_path[depth], &created, &next ))) goto done;
            parent = next;
        }
        catalog.key = parent;
    }
    status = publish_registry_pair( &catalog, &intent, publication );

done:
    finish_appx_keys( &created, *publication );
    if (*publication == REGISTRY_PUBLISHED_SYNCED) make_clean( user );
    return status;
}

DECL_HANDLER(package_registry_transaction)
{
    enum registry_publication publication = REGISTRY_UNPUBLISHED;
    bool query = req->operation == APPX_REGISTRY_QUERY;
    struct key *user, *recovery;
    struct save_branch_info *branch;
    struct token *token;
    unsigned int access = KEY_QUERY_VALUE;
    NTSTATUS status;
    int index;

    reply->cookie = APPX_REGISTRY_REPLY_COOKIE;
    reply->publication = APPX_REGISTRY_UNPUBLISHED;
    reply->state = 0;

    if (req->operation > APPX_REGISTRY_RETIRE || (query && get_req_data_size()) || get_reply_max_size())
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    token = current->token ? current->token : current->process->token;
    if (!equal_sid( token_get_user( token ), &local_user_sid ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (!query) access |= KEY_CREATE_SUB_KEY;
    if (!(user = get_hkey_obj( req->user, access ))) return;
    if (!(branch = find_user_save_branch( user )) || branch->key != user)
    {
        status = STATUS_NOT_SUPPORTED;
        goto done;
    }

    recovery = NULL;
    if (branch->appx_record.state == APPX_HIVE_MALFORMED ||
        (!query && (branch->appx_record.state == APPX_HIVE_ADOPTED || branch->ownership_record.state != APPX_HIVE_LEGACY)))
    {
        status = STATUS_NOT_SUPPORTED;
        goto done;
    }
    if (branch->appx_record.state == APPX_HIVE_LEGACY &&
        (status = find_appx_child( user, appx_recovery_key_name, &recovery ))) goto done;
    if (query)
    {
        struct key *catalog;
        unsigned int depth;

        access = KEY_QUERY_VALUE;
        if (!branch->checked_admitted) status = STATUS_NOT_SUPPORTED;
        else if (recovery && !check_object_access( NULL, &recovery->obj, &access )) status = get_error();
        else status = open_appx_catalog( user, &catalog, &depth );
    }
    else status = transact_appx_catalog( user, recovery, req, &publication );

    if (!status || publication != REGISTRY_UNPUBLISHED)
    {
        /* Staged creations can change the object link. Refresh, and gate on
         * any value named Prepared even if its type or layout is unknown. */
        if (branch->appx_record.state == APPX_HIVE_ADOPTED)
        {
            if (branch->appx_record.size) reply->state |= APPX_REGISTRY_HAS_INTENT;
        }
        else if (!find_appx_child( user, appx_recovery_key_name, &recovery ) &&
                 recovery && find_value( recovery, appx_prepared, &index )) reply->state |= APPX_REGISTRY_HAS_INTENT;
    }
    if (branch->sync_pending) reply->state |= APPX_REGISTRY_NEEDS_SYNC;
    if (publication == REGISTRY_PUBLISHED_UNSYNCED) reply->publication = APPX_REGISTRY_PUBLISHED_UNSYNCED;
    else if (publication == REGISTRY_PUBLISHED_SYNCED) reply->publication = APPX_REGISTRY_PUBLISHED_SYNCED;

done:
    release_object( user );
    set_error( status );
}

/* The server-owned file record starts at an aligned offset. The catalog
 * comparator follows it byte for byte and is decoded separately. */
#define APPX_FILE_INTENT_VERSION 1u
struct appx_file_intent_header
{
    UINT32 version, file_size, catalog_size, reserved;
};

C_ASSERT( sizeof(struct appx_file_intent_header) == 16 );

static NTSTATUS create_appx_file_intent( const struct package_file_tree *tree, const void *catalog,
                                         data_size_t catalog_size, struct appx_hive_record *intent )
{
    struct appx_file_intent_header header = {.version = APPX_FILE_INTENT_VERSION, .catalog_size = catalog_size};
    unsigned char *file, *data;
    data_size_t size;

    if (catalog_size > APPX_RECOVERY_MAX_BYTES - sizeof(header)) return STATUS_BUFFER_OVERFLOW;
    if (!(file = serialize_package_file_tree( tree, APPX_RECOVERY_MAX_BYTES - sizeof(header) - catalog_size,
                                             &header.file_size ))) return get_error();
    size = sizeof(header) + header.file_size + catalog_size;
    data = mem_alloc( size );
    if (data)
    {
        memcpy( data, &header, sizeof(header) );
        memcpy( data + sizeof(header), file, header.file_size );
        memcpy( data + sizeof(header) + header.file_size, catalog, catalog_size );
        *intent = (struct appx_hive_record){APPX_HIVE_ADOPTED, size, data};
    }
    free( file );
    return data ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

/* Registration binds the new catalog path. Removal binds only the exact
 * existing record, which has already passed the catalog comparison. */
static NTSTATUS get_appx_file_target( const struct wine_appx_recovery_view *view, struct wine_package_data **target )
{
    bool add = view->header.flags & WINE_APPX_RECOVERY_AFTER_VALUE;
    data_size_t size = add ? view->header.after_size : view->header.before_size;
    struct wine_package_data *value;

    if (!add && (!size || view->header.before_type != REG_BINARY)) return STATUS_INVALID_PARAMETER;
    if (!(value = memdup( add ? view->after : view->before, size ))) return STATUS_NO_MEMORY;
    /* An extension snapshot is readable, but has no checked executable
     * admission or activation consumer. Keep it out of the published catalog. */
    if (!wine_package_validate( value, size ) || (add && value->format == WINE_PACKAGE_DATA_VERSION_4) ||
        !wine_package_value_identity( view->name, value ))
    {
        free( value );
        return STATUS_INVALID_PARAMETER;
    }
    *target = value;
    return STATUS_SUCCESS;
}

static NTSTATUS compare_appx_file_catalog( struct key *user, const struct wine_appx_recovery_view *view,
                                          struct registry_value_change *catalog, struct key **parent,
                                          unsigned int *depth )
{
    unsigned int access;
    NTSTATUS status;
    bool exists;
    int index;

    if ((status = open_appx_catalog( user, parent, depth ))) return status;
    exists = *depth == ARRAY_SIZE(appx_catalog_path);
    if (exists != !!(view->header.flags & WINE_APPX_RECOVERY_BEFORE_KEY)) return STATUS_TRANSACTIONAL_CONFLICT;
    access = exists ? KEY_QUERY_VALUE | KEY_SET_VALUE : KEY_CREATE_SUB_KEY;
    if (!check_object_access( NULL, &(*parent)->obj, &access )) return get_error();
    catalog->name = (struct unicode_str){view->name, view->header.name_size};
    catalog->before = (struct registry_value_image){view->header.before_type, view->header.before_size, view->before,
                                                     !!(view->header.flags & WINE_APPX_RECOVERY_BEFORE_VALUE)};
    catalog->after = (struct registry_value_image){REG_BINARY, view->header.after_size, view->after,
                                                    !!(view->header.flags & WINE_APPX_RECOVERY_AFTER_VALUE)};
    if (exists)
    {
        if (!registry_value_matches( find_value( *parent, catalog->name, &index ), &catalog->before ))
            return STATUS_TRANSACTIONAL_CONFLICT;
        catalog->key = *parent;
    }
    return STATUS_SUCCESS;
}

static bool read_localstate_setting( struct key *user, const struct unicode_str *path, unsigned int count,
                                     struct unicode_str name, bool volatile_key, const struct key_value **value )
{
    unsigned int access = KEY_QUERY_VALUE;
    struct key *key = user;
    unsigned int i;
    int index;

    *value = NULL;
    for (i = 0; i < count; ++i)
    {
        if (!(key = find_subkey( key, path[i], &index ))) return true;
        if (key->flags & (KEY_DELETED | KEY_PREDEF | KEY_SYMLINK)) return false;
        if ((key->flags & KEY_VOLATILE) && !(volatile_key && i == count - 1)) return false;
    }
    if (!check_object_access( NULL, &key->obj, &access )) return false;
    *value = find_value( key, name, &index );
    return true;
}

/* Independently qualify Wine's ordinary local profile. The PE resolver
 * handles all other redirects normally, without producing a proof. */
static bool get_localstate_profile( struct key *user, WCHAR profile[MAX_PATH] )
{
    static const WCHAR volatileW[] = {'V','o','l','a','t','i','l','e',' ','E','n','v','i','r','o','n','m','e','n','t'};
    static const WCHAR profileW[] = {'U','S','E','R','P','R','O','F','I','L','E'};
    static const WCHAR microsoftW[] = {'M','i','c','r','o','s','o','f','t'};
    static const WCHAR windowsW[] = {'W','i','n','d','o','w','s'};
    static const WCHAR currentW[] = {'C','u','r','r','e','n','t','V','e','r','s','i','o','n'};
    static const WCHAR explorerW[] = {'E','x','p','l','o','r','e','r'};
    static const WCHAR foldersW[] = {'U','s','e','r',' ','S','h','e','l','l',' ','F','o','l','d','e','r','s'};
    static const WCHAR appdataW[] = {'L','o','c','a','l',' ','A','p','p','D','a','t','a'};
    static const WCHAR defaultW[] = {'%','U','S','E','R','P','R','O','F','I','L','E','%',
                                   '\\','A','p','p','D','a','t','a','\\','L','o','c','a','l',0};
    static const struct unicode_str volatile_path[] = {{volatileW, sizeof(volatileW)}};
    static const struct unicode_str shell_path[] =
    {
        {appx_softwareW, sizeof(appx_softwareW)}, {microsoftW, sizeof(microsoftW)}, {windowsW, sizeof(windowsW)},
        {currentW, sizeof(currentW)}, {explorerW, sizeof(explorerW)}, {foldersW, sizeof(foldersW)},
    };
    const struct key_value *value;
    size_t chars, length;

    if (!read_localstate_setting( user, volatile_path, ARRAY_SIZE(volatile_path),
                                  (struct unicode_str){profileW, sizeof(profileW)}, true, &value ) ||
        !value || value->type != REG_SZ || value->len % sizeof(WCHAR) ||
        (chars = value->len / sizeof(WCHAR)) > MAX_PATH - ARRAY_SIZE(localstate_default)) return false;
    length = localstate_string_length( value->data, chars );
    if (length != chars - 1 || !valid_localstate_userprofile( value->data, length )) return false;
    memcpy( profile, value->data, length * sizeof(WCHAR) );
    memcpy( profile + length, localstate_default, sizeof(localstate_default) );
    length += ARRAY_SIZE(localstate_default);
    if (!read_localstate_setting( user, shell_path, ARRAY_SIZE(shell_path),
                                  (struct unicode_str){appdataW, sizeof(appdataW)}, false, &value )) return false;
    if (!value) return true;
    if (value->type == REG_EXPAND_SZ && value->len == sizeof(defaultW) &&
        !memicmp_strW( value->data, defaultW, sizeof(defaultW) )) return true;
    if (value->type != REG_SZ || value->len != (length + 1) * sizeof(WCHAR) ||
        memicmp_strW( value->data, profile, value->len )) return false;
    /* Preserve the user's actual spelling for exact Unix lookup. */
    memcpy( profile, value->data, value->len );
    return true;
}

static NTSTATUS prepare_localstate_provenance( struct save_branch_info *branch, const struct package_file_tree *tree,
                                              const struct wine_package_data *target, const obj_handle_t handles[3],
                                              struct appx_hive_record *next, bool *declined )
{
    const struct appx_hive_record *old = &branch->localstate_record;
    struct localstate_record record = {0}, *records;
    unsigned int count = old->size / sizeof(record), i;
    size_t length;
    PACKAGE_ID id;
    NTSTATUS status;

#if defined(WORDS_BIGENDIAN)
    *declined = true;
    return STATUS_NOT_SUPPORTED;
#endif
    wine_package_fill_id( target, &id );
    length = wine_package_strlen( id.name );
    memcpy( record.family, id.name, length * sizeof(WCHAR) );
    record.family[length++] = '_';
    memcpy( record.family + length, id.publisherId, PACKAGE_PUBLISHERID_MAX_LENGTH * sizeof(WCHAR) );
    records = (struct localstate_record *)old->data;
    for (i = 0; i < count; ++i)
        if (wine_package_names_equal( record.family, records[i].family )) break;
    /* Skip proof creation for this server lifetime after rejecting optional
     * metadata. A normal snapshot drops the invalid envelope; a later server
     * may still record only directories it creates afresh. */
    if (old->state == APPX_HIVE_MALFORMED || (i == count && count == LOCALSTATE_MAX_RECORDS) ||
        !get_localstate_profile( branch->key, record.profile ))
    {
        *declined = true;
        return STATUS_NOT_SUPPORTED;
    }
    if (i == count) ++count;
    if (!(records = mem_alloc( count * sizeof(*records) ))) return STATUS_NO_MEMORY;
    if (old->size) memcpy( records, old->data, old->size );
    status = create_package_localstate( tree,
                  (struct unicode_str){record.profile, wine_package_strlen(record.profile) * sizeof(WCHAR)},
                  (struct unicode_str){record.family, (length + PACKAGE_PUBLISHERID_MAX_LENGTH) * sizeof(WCHAR)},
                  handles, &record.identity, declined );
    if (!status)
    {
        records[i] = record;
        *next = (struct appx_hive_record){APPX_HIVE_ADOPTED, count * sizeof(*records), (unsigned char *)records};
    }
    else free( records );
    return status;
}

static NTSTATUS execute_appx_file_plan( struct save_branch_info *branch, const void *data, data_size_t size,
                                        data_size_t plan_size, const obj_handle_t *localstate_handles,
                                        bool *declined, enum registry_publication *publication )
{
    enum registry_publication prepared;
    struct appx_hive_record intent = {0}, clear = {.state = APPX_HIVE_ADOPTED};
    struct appx_hive_record localstate = {0};
    struct registry_value_change catalog = {0};
    struct wine_appx_recovery_view view;
    struct appx_created_keys created = {0};
    struct wine_package_data *target = NULL;
    struct package_file_tree *tree = NULL;
    struct key *parent, *next;
    const WCHAR *path;
    const void *catalog_data;
    unsigned int depth;
    data_size_t catalog_size;
    NTSTATUS status;

    *publication = REGISTRY_UNPUBLISHED;
    if (!branch->checked_admitted || branch->load_incomplete || branch->appx_record.state == APPX_HIVE_MALFORMED)
        return STATUS_NOT_SUPPORTED;
    if (branch->appx_record.size) return STATUS_RETRY;
    if (!plan_size || plan_size >= size || plan_size % 4) return STATUS_INVALID_PARAMETER;
    catalog_data = (const unsigned char *)data + plan_size;
    catalog_size = size - plan_size;
    if (!wine_appx_recovery_decode( catalog_data, catalog_size, &view ) || view.header.plan_size)
        return STATUS_INVALID_PARAMETER;
    if ((status = compare_appx_file_catalog( branch->key, &view, &catalog, &parent, &depth ))) return status;
    if ((status = get_appx_file_target( &view, &target ))) return status;
    if ((status = check_loose_catalog_change( branch, &catalog, 1 ))) goto done;
    if (localstate_handles && (!catalog.after.present || wine_package_is_framework( target )))
    {
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }
    path = wine_package_string( target, target->path );
    if (!(tree = prepare_package_file_tree( data, plan_size, path, wine_package_strlen( path ) )))
    {
        status = get_error();
        goto done;
    }
    if ((status = create_appx_file_intent( tree, catalog_data, catalog_size, &intent ))) goto done;
    if (localstate_handles && (status = prepare_localstate_provenance( branch, tree, target, localstate_handles,
                                                                       &localstate, declined ))) goto done;
    if ((status = publish_appx_hive_record( branch, NULL, 0, &intent, NULL, &prepared ))) goto done;
    if (prepared != REGISTRY_PUBLISHED_SYNCED)
    {
        status = STATUS_UNSUCCESSFUL;
        goto done;
    }

    if (!catalog.key)
    {
        for (; depth < ARRAY_SIZE(appx_catalog_path); ++depth)
        {
            if ((status = stage_appx_key( parent, appx_catalog_path[depth], &created, &next ))) goto done;
            parent = next;
        }
        catalog.key = parent;
    }
    if (!apply_package_file_tree( tree ))
    {
        status = get_error();
        goto done;
    }
    status = publish_appx_hive_record( branch, &catalog, 1, &clear, localstate.data ? &localstate : NULL, publication );

done:
    finish_appx_keys( &created, *publication );
    if (*publication == REGISTRY_PUBLISHED_SYNCED) make_clean( branch->key );
    if (tree) release_package_file_tree( tree );
    free( localstate.data );
    free( intent.data );
    free( target );
    return status;
}

static struct save_branch_info *get_appx_file_branch( obj_handle_t handle )
{
    struct save_branch_info *branch;
    struct key *user;

    if (current->token || !equal_sid( token_get_user( current->process->token ), &local_user_sid ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return NULL;
    }
    if (!(user = get_hkey_obj( handle, KEY_QUERY_VALUE | KEY_CREATE_SUB_KEY ))) return NULL;
    if (!(branch = find_user_save_branch( user )) || branch->key != user)
    {
        set_error( STATUS_NOT_SUPPORTED );
        branch = NULL;
    }
    release_object( user );
    return branch;
}

static void appx_file_reply_state( const struct save_branch_info *branch, enum registry_publication publication,
                                   unsigned int *out, unsigned int *state )
{
    if (branch->appx_record.size) *state |= APPX_REGISTRY_HAS_INTENT;
    if (branch->sync_pending) *state |= APPX_REGISTRY_NEEDS_SYNC;
    if (publication == REGISTRY_PUBLISHED_UNSYNCED) *out = APPX_REGISTRY_PUBLISHED_UNSYNCED;
    else if (publication == REGISTRY_PUBLISHED_SYNCED) *out = APPX_REGISTRY_PUBLISHED_SYNCED;
}

static struct save_branch_info *get_loose_read_branch( obj_handle_t handle )
{
    struct token *token = current->token ? current->token : current->process->token;
    struct save_branch_info *branch;
    struct key *user;

    if (!equal_sid( token_get_user( token ), &local_user_sid ))
    {
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        return NULL;
    }
    if (!(user = get_hkey_obj( handle, KEY_QUERY_VALUE ))) return NULL;
    if (!(branch = find_user_save_branch( user )) || branch->key != user)
    {
        set_error( STATUS_ACCESS_DENIED );
        branch = NULL;
    }
    release_object( user );
    return branch;
}

static bool valid_loose_query( unsigned int match, struct unicode_str name )
{
    unsigned int i, count = name.len / sizeof(WCHAR);

    if (match == APPX_LOOSE_MATCH_SNAPSHOT) return !name.len;
    if (name.len % sizeof(WCHAR) || !count ||
        (match == APPX_LOOSE_MATCH_FULL_NAME && count > PACKAGE_FULL_NAME_MAX_LENGTH) ||
        (match == APPX_LOOSE_MATCH_FAMILY && count > PACKAGE_FAMILY_NAME_MAX_LENGTH) ||
        match > APPX_LOOSE_MATCH_FAMILY) return false;
    for (i = 0; i < count; ++i) if (!name.str[i]) return false;
    return true;
}

static NTSTATUS find_loose_package( struct save_branch_info *branch, unsigned int match,
                                   struct unicode_str name, struct appx_loose_view *view )
{
    const struct appx_hive_record *record = &branch->loose_receipt;
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    struct unicode_str actual;
    struct key *legacy;
    NTSTATUS status;
    int index;

    if (!branch->checked_admitted || branch->load_incomplete || record->state == APPX_HIVE_QUARANTINED ||
        record->state == APPX_HIVE_MALFORMED || branch->appx_record.state == APPX_HIVE_MALFORMED)
        return STATUS_NOT_SUPPORTED;
    if (!record->size) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (!read_loose_receipt( record->data, record->size, view )) return STATUS_DATA_ERROR;
    if (!view->data) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (match == APPX_LOOSE_MATCH_FULL_NAME)
    {
        actual = (struct unicode_str){view->scope->name, wine_package_strlen( view->scope->name ) * sizeof(WCHAR)};
        if (!equal_appx_names( actual, name )) return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if (match == APPX_LOOSE_MATCH_FAMILY &&
        !equal_appx_names( appx_package_family( view->data, family ), name )) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (branch->appx_record.size || branch->appx_record.install_pending || branch->sync_pending) return STATUS_RETRY;
    if ((status = find_appx_child( branch->key, appx_recovery_key_name, &legacy ))) return status;
    if (legacy && find_value( legacy, appx_prepared, &index )) return STATUS_RETRY;
    return STATUS_SUCCESS;
}

static struct save_branch_info *local_loose_branch(void)
{
    unsigned int i;

    for (i = 0; i < save_branch_count; ++i)
        if (!strcmp( save_branch_info[i].filename, "user.reg" )) return &save_branch_info[i];
    return NULL;
}

bool appx_loose_family_reserved( const struct sid *user, struct unicode_str family )
{
    struct save_branch_info *branch;
    const struct appx_hive_record *record;
    WCHAR name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    struct appx_loose_view view;

    if (!equal_sid( user, &local_user_sid ) || !(branch = local_loose_branch())) return false;
    record = &branch->loose_receipt;
    if (record->state != APPX_HIVE_ADOPTED || !record->size ||
        !read_loose_receipt( record->data, record->size, &view ) || !view.data) return false;
    return equal_appx_names( appx_package_family( view.data, name ), family );
}

static NTSTATUS select_loose_application( struct save_branch_info *branch, UINT64 generation,
        const WCHAR *name, const WCHAR *application, const GUID *clsid, struct dir *root, struct file *image,
        struct appx_loose_view *view, const struct wine_package_data **frameworks, unsigned int *count )
{
    struct unicode_str full_name = {name, wine_package_strlen( name ) * sizeof(WCHAR)};
    const struct appx_loose_member *member;
    const struct wine_package_data *data;
    const WCHAR *path, *directory;
    unsigned int i;
    NTSTATUS status;

    if ((status = find_loose_package( branch, APPX_LOOSE_MATCH_FULL_NAME, full_name, view ))) return status;
    if (view->header->generation != generation) return STATUS_TRANSACTIONAL_CONFLICT;
    data = view->data;
    for (i = 0; i < data->application_count; ++i)
        if (wine_package_names_equal( application, wine_package_string( data, data->applications[i].id ) )) break;
    if (i == data->application_count) return STATUS_NOT_FOUND;
    if (!wine_package_entry_point( wine_package_string( data, data->applications[i].entry_point ) ))
        return STATUS_NOT_SUPPORTED;
    if (clsid)
    {
        /* The optional COM selector follows the application selectors, even
         * when its executable is shared with an ordinary application. */
        const struct appx_loose_selector *selector;

        if (view->header->selector_count <= data->application_count) return STATUS_NOT_FOUND;
        selector = &view->selectors[data->application_count];
        if (selector->route != APPX_LOOSE_COM || selector->application != i ||
            memcmp( &selector->clsid, clsid, sizeof(*clsid) )) return STATUS_NOT_FOUND;
        i = data->application_count;
    }
    member = &view->members[view->selectors[i].member];
    path = wine_package_string( data, member->path );
    directory = wine_package_string( data, data->path );
    if ((status = resolve_loose_frameworks( branch->key, data, frameworks, count ))) return status;
    if (!verify_loose_package_image( root, directory, wine_package_strlen( directory ), &view->scope->drive,
                                     &view->scope->root, image, path, wine_package_strlen( path ), &member->identity ))
        return get_error();
    return STATUS_SUCCESS;
}

struct wine_package_graph *get_loose_package_launch_graph( obj_handle_t user, UINT64 generation, const WCHAR *name,
        const WCHAR *application, const GUID *clsid, struct dir *root, struct file *image,
        data_size_t *graph_size )
{
    const struct wine_package_data *frameworks[WINE_PACKAGE_V5_MAX_DEPENDENCIES], *data;
    struct save_branch_info *branch;
    struct wine_package_graph *graph;
    struct appx_loose_view view;
    unsigned int count, i;
    size_t offset, size;
    NTSTATUS status;

    if (!(branch = get_loose_read_branch( user ))) return NULL;
    if ((status = select_loose_application( branch, generation, name, application, clsid, root, image, &view,
                                            frameworks, &count )))
    {
        set_error( status );
        return NULL;
    }
    if (memcmp( name, view.scope->name, (wine_package_strlen( view.scope->name ) + 1) * sizeof(WCHAR) ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return NULL;
    }
    offset = size = wine_package_graph_align( offsetof(struct wine_package_graph, offsets[count + 1]) );
    for (i = 0; i <= count; ++i)
    {
        data = i ? frameworks[i - 1] : view.data;
        if (data->size > WINE_PACKAGE_GRAPH_MAX_BYTES - size)
        {
            set_error( STATUS_BUFFER_OVERFLOW );
            return NULL;
        }
        size = wine_package_graph_align( size + data->size );
    }
    if (!(graph = calloc( 1, size )))
    {
        set_error( STATUS_NO_MEMORY );
        return NULL;
    }
    graph->version = WINE_PACKAGE_GRAPH_VERSION;
    graph->count = count + 1;
    for (i = 0; i <= count; ++i)
    {
        data = i ? frameworks[i - 1] : view.data;
        graph->offsets[i] = offset;
        memcpy( (unsigned char *)graph + offset, data, data->size );
        offset = wine_package_graph_align( offset + data->size );
    }
    *graph_size = size;
    return graph;
}

NTSTATUS check_loose_package_launch( UINT64 generation, const WCHAR *name, const WCHAR *application,
                                     const GUID *clsid, struct dir *root, struct file *image,
                                     const struct wine_package_graph *graph )
{
    const struct wine_package_data *frameworks[WINE_PACKAGE_V5_MAX_DEPENDENCIES], *data, *snapshot;
    struct token *token = current->token ? current->token : current->process->token;
    struct save_branch_info *branch;
    struct appx_loose_view view;
    unsigned int count, i, access = KEY_QUERY_VALUE;
    NTSTATUS status;

    if (!equal_sid( token_get_user( token ), &local_user_sid ) || !(branch = local_loose_branch()))
        return STATUS_ACCESS_DENIED;
    if (!check_object_access( token, &branch->key->obj, &access )) return get_error();
    if ((status = select_loose_application( branch, generation, name, application, clsid, root, image, &view,
                                            frameworks, &count ))) return status;
    if (graph->count != count + 1) return STATUS_TRANSACTIONAL_CONFLICT;
    for (i = 0; i <= count; ++i)
    {
        data = i ? frameworks[i - 1] : view.data;
        snapshot = wine_package_graph_entry( graph, i );
        if (data->size != snapshot->size || memcmp( data, snapshot, data->size )) return STATUS_TRANSACTIONAL_CONFLICT;
    }
    return STATUS_SUCCESS;
}

DECL_HANDLER(query_loose_package)
{
    struct unicode_str name = {get_req_data(), get_req_data_size()};
    struct save_branch_info *branch;
    struct appx_loose_view view = {0};
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    unsigned int count;
    size_t offset, size;
    unsigned char *data;
    NTSTATUS status;

    if (!valid_loose_query( req->match, name ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(branch = get_loose_read_branch( req->user ))) return;
    status = find_loose_package( branch, req->match, name, &view );
    if (status == STATUS_OBJECT_NAME_NOT_FOUND && req->match == APPX_LOOSE_MATCH_FULL_NAME && view.data &&
        appx_full_name_in_family( name, appx_package_family( view.data, family ) ))
    {
        /* An exact lookup must not fall back to a contradictory legacy
         * registration of a different full name in the same family. */
        NTSTATUS collision = resolve_loose_frameworks( branch->key, view.data, NULL, &count );
        if (collision) status = collision;
    }
    if (!status) status = resolve_loose_frameworks( branch->key, view.data, NULL, &count );
    if (status)
    {
        /* Unavailability before a match allows legacy lookup. A matched
         * receipt remains authoritative while the catalog is inconsistent. */
        if (status == STATUS_NOT_SUPPORTED && view.data) status = STATUS_DATA_ERROR;
        set_error( status );
        return;
    }
    reply->generation = view.header->generation;
    reply->name_size = (wine_package_strlen( view.scope->name ) + 1) * sizeof(WCHAR);
    reply->record_size = view.data->size;
    offset = wine_package_graph_align( reply->name_size );
    size = offset + reply->record_size;
    if (get_reply_max_size() < size)
    {
        set_error( STATUS_BUFFER_TOO_SMALL );
        return;
    }
    if (!(data = set_reply_data_size( size ))) return;
    memcpy( data, view.scope->name, reply->name_size );
    memset( data + reply->name_size, 0, offset - reply->name_size );
    memcpy( data + offset, view.data, reply->record_size );
}


#define APPX_INSTALL_INTENT_TAG 0x31494641u /* AFI1 */
#define APPX_OWNED_INSTALL_TAG  0x314f4641u /* AFO1 */
#define APPX_RETAINED_INSTALL_TAG 0x31544641u /* AFT1 */
#define APPX_REMOVE_INTENT_TAG  0x31524641u /* AFR1 */

struct appx_remove_intent
{
    unsigned int tag, phase;
    unsigned char nonce[16];
};
C_ASSERT( sizeof(struct appx_remove_intent) == 24 );

struct appx_install_intent
{
    unsigned int tag, file_size, catalog_size;
    struct package_install_location location;
};

struct appx_install_view
{
    struct appx_install_intent intent;
    struct wine_appx_recovery_view comparison;
    const void *file, *catalog;
    char leaf[APPX_INSTALL_LEAF_MAX + 1];
};

static bool appx_record_tag( const struct appx_hive_record *record, unsigned int expected )
{
    unsigned int tag;

    if (record->size < sizeof(tag)) return false;
    memcpy( &tag, record->data, sizeof(tag) );
    return tag == expected;
}

static unsigned int appx_ownership_state( const struct appx_hive_record *record )
{
    if (record->state == APPX_HIVE_ADOPTED && appx_record_tag( record, APPX_OWNED_INSTALL_TAG ))
        return APPX_OWNERSHIP_ACTIVE;
    if (record->state == APPX_HIVE_ADOPTED && appx_record_tag( record, APPX_RETAINED_INSTALL_TAG ))
        return APPX_OWNERSHIP_RETAINED;
    return APPX_OWNERSHIP_NONE;
}

static NTSTATUS get_appx_install_leaf( const struct wine_appx_recovery_view *comparison, char *leaf )
{
    static const char root[] = "C:\\Program Files\\WindowsApps\\";
    const size_t prefix = sizeof(root) - 1;
    size_t i, length = comparison->header.name_size / sizeof(WCHAR);
    struct wine_package_data *package;
    const WCHAR *path;
    unsigned int dependencies;
    NTSTATUS status;

    if (comparison->header.plan_size || !(comparison->header.flags & WINE_APPX_RECOVERY_AFTER_VALUE) ||
        (comparison->header.flags & WINE_APPX_RECOVERY_BEFORE_VALUE)) return STATUS_INVALID_PARAMETER;
    if ((status = get_appx_file_target( comparison, &package ))) return status;
    wine_package_dependencies( package, &dependencies );
    if (native_machine != IMAGE_FILE_MACHINE_AMD64 || package->architecture != PROCESSOR_ARCHITECTURE_AMD64 ||
        !wine_package_is_framework( package ) || wine_package_is_implicit( package ) || dependencies ||
        *wine_package_string( package, package->resource_id ))
    {
        status = STATUS_NOT_SUPPORTED;
        goto done;
    }
    status = STATUS_INVALID_PARAMETER;
    path = wine_package_string( package, package->path );
    if (!length || length > APPX_INSTALL_LEAF_MAX ||
        comparison->name[0] == '.' || comparison->name[length - 1] == '.' ||
        wine_package_strlen( path ) != prefix + length) goto done;
    for (i = 0; i < prefix; ++i)
        if (path[i] != root[i]) goto done;
    for (i = 0; i < length; ++i)
    {
        WCHAR c = comparison->name[i];

        if (path[prefix + i] != c ||
            !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '-' || c == '_')) goto done;
        leaf[i] = c;
    }
    leaf[length] = 0;
    status = STATUS_SUCCESS;

done:
    free( package );
    return status;
}

static NTSTATUS read_appx_install_image( const struct appx_hive_record *record, unsigned int tag,
                                         struct appx_install_view *view )
{
    struct appx_file_plan_cursor cursor = {.data = record->data, .remaining = record->size};
    const void *field;

    if (record->state != APPX_HIVE_ADOPTED || !appx_record_tag( record, tag ) ||
        !appx_file_plan_take( &cursor, sizeof(view->intent), &field )) return STATUS_DATA_ERROR;
    memcpy( &view->intent, field, sizeof(view->intent) );
    if (!valid_package_file_drive_anchor( &view->intent.location.drive ) ||
        !valid_package_file_drive_anchor( &view->intent.location.final_parent ) ||
        !valid_package_file_drive_anchor( &view->intent.location.stage_parent ) ||
        !view->intent.file_size || !view->intent.catalog_size ||
        !appx_file_plan_take( &cursor, view->intent.file_size, &view->file ) ||
        !appx_file_plan_take( &cursor, view->intent.catalog_size, &view->catalog ) || cursor.remaining ||
        !wine_appx_recovery_decode( view->catalog, view->intent.catalog_size, &view->comparison ))
        return STATUS_DATA_ERROR;
    return get_appx_install_leaf( &view->comparison, view->leaf );
}

static NTSTATUS read_appx_install( const struct save_branch_info *branch, struct appx_install_view *view )
{
    if (!branch->checked_admitted || branch->load_incomplete || !branch->appx_record.install_pending)
        return STATUS_DATA_ERROR;
    return read_appx_install_image( &branch->appx_record, APPX_INSTALL_INTENT_TAG, view );
}

static NTSTATUS check_appx_install_catalog_empty( struct key *user )
{
    struct key *catalog;
    unsigned int depth;
    NTSTATUS status = open_appx_catalog( user, &catalog, &depth );

    if (status) return status;
    if (depth == ARRAY_SIZE(appx_catalog_path) && catalog->last_value >= 0) return STATUS_TRANSACTIONAL_CONFLICT;
    return STATUS_SUCCESS;
}

static NTSTATUS undo_appx_install( struct save_branch_info *branch )
{
    struct appx_hive_record clear = {.state = APPX_HIVE_ADOPTED};
    struct appx_install_view view;
    enum registry_publication publication;
    NTSTATUS status;
    bool moved;

    if ((status = read_appx_install( branch, &view )) ||
        (status = check_appx_install_catalog_empty( branch->key ))) return status;
    if (!sync_registered_branch( branch ))
    {
        file_set_error();
        return get_error();
    }
    if (!move_package_install( view.leaf, &view.intent.location, view.file,
                               view.intent.file_size, true, &moved )) return get_error();
    status = publish_appx_hive_record( branch, NULL, 0, &clear, NULL, &publication );
    if (publication == REGISTRY_PUBLISHED_UNSYNCED && sync_registered_branch( branch )) status = STATUS_SUCCESS;
    return status;
}

static NTSTATUS recover_appx_remove( struct save_branch_info *branch );

static void recover_appx_install_at_startup( struct key *user )
{
    struct save_branch_info *branch = find_user_save_branch( user );
    NTSTATUS status;

    if (!branch) return;
    if (appx_record_tag( &branch->appx_record, APPX_REMOVE_INTENT_TAG ))
    {
        if ((status = recover_appx_remove( branch )))
            fatal_error( "cannot recover pending AppX removal (status %#x)\n", status );
    }
    else if ((branch->appx_record.install_pending || appx_record_tag( &branch->appx_record, APPX_INSTALL_INTENT_TAG )) &&
             (status = undo_appx_install( branch )))
        fatal_error( "cannot recover pending AppX first install (status %#x)\n", status );
}

static NTSTATUS prepare_appx_install( struct save_branch_info *branch, obj_handle_t target, obj_handle_t stage,
                                      const void *data, data_size_t size, data_size_t plan_size )
{
    struct appx_hive_record pending = {.state = APPX_HIVE_ADOPTED, .install_pending = true};
    struct wine_appx_recovery_view comparison;
    struct appx_install_intent intent = {.tag = APPX_INSTALL_INTENT_TAG};
    struct registry_value_change catalog = {0};
    enum registry_publication publication;
    unsigned char *file = NULL;
    const void *catalog_data;
    struct key *parent;
    unsigned int depth;
    size_t catalog_extent, file_extent;
    char leaf[APPX_INSTALL_LEAF_MAX + 1];
    NTSTATUS status;

    if (!branch->checked_admitted || branch->load_incomplete || branch->appx_record.state == APPX_HIVE_MALFORMED)
        return STATUS_NOT_SUPPORTED;
    if (branch->appx_record.size) return STATUS_RETRY;
    if (branch->ownership_record.state != APPX_HIVE_LEGACY) return STATUS_TRANSACTIONAL_CONFLICT;
    if (!plan_size || plan_size >= size || plan_size % 4 || size > APPX_RECOVERY_MAX_BYTES)
        return STATUS_INVALID_PARAMETER;
    catalog_data = (const unsigned char *)data + plan_size;
    intent.catalog_size = size - plan_size;
    catalog_extent = (intent.catalog_size + 3) & ~(size_t)3;
    if (catalog_extent > APPX_RECOVERY_MAX_BYTES - sizeof(intent) - sizeof(struct appx_remove_intent))
        return STATUS_BUFFER_OVERFLOW;
    if (!wine_appx_recovery_decode( catalog_data, intent.catalog_size, &comparison )) return STATUS_INVALID_PARAMETER;
    if ((status = get_appx_install_leaf( &comparison, leaf )) ||
        (status = check_appx_install_catalog_empty( branch->key )) ||
        (status = compare_appx_file_catalog( branch->key, &comparison, &catalog, &parent, &depth )) ||
        (status = check_loose_catalog_change( branch, &catalog, 1 ))) return status;
    if (!prepare_package_install( target, stage, leaf, data, plan_size, &intent.location,
                                  APPX_RECOVERY_MAX_BYTES - sizeof(intent) - sizeof(struct appx_remove_intent) - catalog_extent,
                                  &file, &intent.file_size )) return get_error();
    file_extent = (intent.file_size + 3) & ~(size_t)3;
    pending.size = sizeof(intent) + file_extent + catalog_extent;
    if ((pending.data = calloc( 1, pending.size )))
    {
        memcpy( pending.data, &intent, sizeof(intent) );
        memcpy( pending.data + sizeof(intent), file, intent.file_size );
        memcpy( pending.data + sizeof(intent) + file_extent, catalog_data, intent.catalog_size );
        status = publish_appx_hive_record( branch, NULL, 0, &pending, NULL, &publication );
    }
    else status = STATUS_NO_MEMORY;
    free( pending.data );
    free( file );
    return status;
}

static NTSTATUS make_appx_ownership( const struct appx_install_view *view, struct appx_hive_record *ownership )
{
    struct appx_install_intent header = view->intent;
    unsigned char *inventory, *record;
    size_t file_extent, size;

    if (!(inventory = make_package_install_inventory( view->file, header.file_size, &header.file_size )))
        return get_error();
    header.tag = APPX_OWNED_INSTALL_TAG;
    file_extent = (header.file_size + 3) & ~(size_t)3;
    size = sizeof(header) + file_extent + ((header.catalog_size + 3) & ~(size_t)3);
    if (size > APPX_RECOVERY_MAX_BYTES - sizeof(struct appx_remove_intent))
    {
        free( inventory );
        return STATUS_BUFFER_OVERFLOW;
    }
    if ((record = calloc( 1, size )))
    {
        memcpy( record, &header, sizeof(header) );
        memcpy( record + sizeof(header), inventory, header.file_size );
        memcpy( record + sizeof(header) + file_extent, view->catalog, header.catalog_size );
        *ownership = (struct appx_hive_record){APPX_HIVE_ADOPTED, size, record};
    }
    free( inventory );
    return record ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

static NTSTATUS commit_appx_install( struct save_branch_info *branch, enum registry_publication *publication )
{
    struct appx_hive_record clear = {.state = APPX_HIVE_ADOPTED};
    struct appx_hive_record ownership = {0};
    struct appx_install_view view;
    struct registry_value_change catalog = {0};
    struct appx_created_keys created = {0};
    struct key *parent, *next;
    unsigned int depth;
    NTSTATUS status, cleanup;
    bool moved;

    if (branch->ownership_record.state != APPX_HIVE_LEGACY) return STATUS_TRANSACTIONAL_CONFLICT;
    if ((status = read_appx_install( branch, &view )) ||
        (status = check_appx_install_catalog_empty( branch->key )) ||
        (status = compare_appx_file_catalog( branch->key, &view.comparison, &catalog, &parent, &depth )) ||
        (status = check_loose_catalog_change( branch, &catalog, 1 ))) return status;
    if (!sync_registered_branch( branch ))
    {
        file_set_error();
        return get_error();
    }
    if ((status = make_appx_ownership( &view, &ownership ))) return status;
    for (; depth < ARRAY_SIZE(appx_catalog_path); ++depth)
    {
        if ((status = stage_appx_key( parent, appx_catalog_path[depth], &created, &next )))
        {
            finish_appx_keys( &created, REGISTRY_UNPUBLISHED );
            free( ownership.data );
            return status;
        }
        parent = next;
    }
    catalog.key = parent;
    if (!move_package_install( view.leaf, &view.intent.location, view.file,
                               view.intent.file_size, false, &moved )) status = get_error();
    else status = replace_appx_hive_records( branch, &catalog, 1, &clear, NULL, &ownership, NULL, publication );
    free( ownership.data );
    finish_appx_keys( &created, *publication );
    if (*publication == REGISTRY_PUBLISHED_SYNCED) make_clean( branch->key );
    if (*publication == REGISTRY_UNPUBLISHED && moved && (cleanup = undo_appx_install( branch )))
        fatal_error( "cannot reconcile pending AppX first install (status %#x)\n", cleanup );
    return status;
}

/* The private caller operates a quiescent prefix. The file plan proves
 * namespace and ACL authority. Authentication of source bytes belongs to
 * the producer and has no public deployment consumer for this request. */
DECL_HANDLER(execute_appx_install_transaction)
{
    enum registry_publication publication = REGISTRY_UNPUBLISHED;
    struct save_branch_info *branch;
    data_size_t size = get_req_data_size();
    NTSTATUS status;

    reply->cookie = APPX_REGISTRY_REPLY_COOKIE;
    reply->publication = APPX_REGISTRY_UNPUBLISHED;
    reply->state = 0;
    if (get_reply_max_size() || req->operation > APPX_INSTALL_ABORT ||
        (req->operation == APPX_INSTALL_PREPARE ? !req->target || !req->stage :
         size || req->target || req->stage || req->plan_size))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(branch = get_appx_file_branch( req->user ))) return;
    if (req->operation == APPX_INSTALL_PREPARE)
        status = prepare_appx_install( branch, req->target, req->stage, get_req_data(), size, req->plan_size );
    else if (!branch->appx_record.install_pending) status = STATUS_TRANSACTION_NOT_ACTIVE;
    else if (req->operation == APPX_INSTALL_COMMIT) status = commit_appx_install( branch, &publication );
    else status = undo_appx_install( branch );
    appx_file_reply_state( branch, publication, &reply->publication, &reply->state );
    set_error( status );
}

static NTSTATUS check_appx_remove_hive( const struct save_branch_info *branch )
{
    struct key *legacy;
    NTSTATUS status;
    int index;

    if (!branch->checked_admitted || branch->load_incomplete ||
        branch->appx_record.state == APPX_HIVE_MALFORMED || branch->ownership_record.state == APPX_HIVE_MALFORMED)
        return STATUS_NOT_SUPPORTED;
    if ((status = find_appx_child( branch->key, appx_recovery_key_name, &legacy ))) return status;
    if (legacy && find_value( legacy, appx_prepared, &index )) return STATUS_RETRY;
    return STATUS_SUCCESS;
}

static NTSTATUS check_owned_catalog( struct key *user, const struct appx_install_view *view, bool published,
                                     struct registry_value_change *change )
{
    const struct wine_appx_recovery_view *image = &view->comparison;
    struct key_value *value;
    struct key *key;
    unsigned int depth;
    NTSTATUS status;
    int index;

    if ((status = open_appx_catalog( user, &key, &depth ))) return status;
    if (depth != ARRAY_SIZE(appx_catalog_path) || key->last_value != (published ? 0 : -1))
        return STATUS_TRANSACTIONAL_CONFLICT;
    if (!published)
    {
        *change = (struct registry_value_change){.key = key};
        return STATUS_SUCCESS;
    }
    *change = (struct registry_value_change)
    {
        .key = key,
        .name = {image->name, image->header.name_size},
        .before = {REG_BINARY, image->header.after_size, image->after, true},
    };
    value = find_value( key, change->name, &index );
    if (!registry_value_matches( value, &change->before ) ||
        value->namelen != change->name.len || memcmp( value->name, change->name.str, value->namelen ))
        return STATUS_TRANSACTIONAL_CONFLICT;
    return STATUS_SUCCESS;
}

static unsigned int appx_remove_phase( const struct appx_hive_record *record )
{
    struct appx_remove_intent header;

    if (record->size < sizeof(header) || !appx_record_tag( record, APPX_REMOVE_INTENT_TAG ))
        return APPX_REMOVE_NONE;
    memcpy( &header, record->data, sizeof(header) );
    return header.phase;
}

static NTSTATUS clear_appx_remove( struct save_branch_info *branch )
{
    struct appx_hive_record clear = {.state = APPX_HIVE_ADOPTED};
    enum registry_publication publication;
    NTSTATUS status = replace_appx_hive_records( branch, NULL, 0, &clear, NULL, NULL, NULL, &publication );

    if (publication == REGISTRY_PUBLISHED_UNSYNCED && sync_registered_branch( branch )) return STATUS_SUCCESS;
    return status;
}

static NTSTATUS recover_appx_remove( struct save_branch_info *branch )
{
    const struct appx_hive_record *record = &branch->appx_record;
    struct registry_value_change catalog;
    struct appx_install_view view;
    struct appx_remove_intent intent;
    struct appx_hive_record image;
    struct package_retirement *retirement;
    unsigned int movement, tag;
    bool prepared, published, settled;
    NTSTATUS status;

    if ((status = check_appx_remove_hive( branch ))) return status;
    if (record->state != APPX_HIVE_ADOPTED || !record->install_pending || record->size < sizeof(intent))
        return STATUS_DATA_ERROR;
    memcpy( &intent, record->data, sizeof(intent) );
    published = intent.phase == APPX_REMOVE_PREPARED;
    prepared = published || intent.phase == APPX_REMOVE_RECLAIM_PREPARED;
    if (intent.tag != APPX_REMOVE_INTENT_TAG || (!prepared && intent.phase != APPX_REMOVE_CLEANUP))
        return STATUS_DATA_ERROR;
    image = (struct appx_hive_record){APPX_HIVE_ADOPTED, record->size - sizeof(intent), record->data + sizeof(intent)};
    if (prepared ? (branch->ownership_record.state != APPX_HIVE_ADOPTED ||
                    branch->ownership_record.size != image.size ||
                    memcmp( branch->ownership_record.data, image.data, image.size )) :
                   branch->ownership_record.state != APPX_HIVE_LEGACY)
        return STATUS_TRANSACTIONAL_CONFLICT;
    tag = published ? APPX_OWNED_INSTALL_TAG : APPX_RETAINED_INSTALL_TAG;
    if (!prepared && appx_record_tag( &image, APPX_OWNED_INSTALL_TAG )) tag = APPX_OWNED_INSTALL_TAG;
    if ((status = read_appx_install_image( &image, tag, &view )) ||
        (status = check_owned_catalog( branch->key, &view, published, &catalog ))) return status;
    if (!sync_registered_branch( branch ))
    {
        file_set_error();
        return get_error();
    }
    if (!(retirement = open_package_retirement( &view.intent.location, view.leaf, intent.nonce,
                                                view.file, view.intent.file_size,
                                                prepared ? PACKAGE_RETIRE_ROLLBACK : PACKAGE_RETIRE_CLEANUP, 0, 0 )))
        return get_error();
    settled = prepared ? move_package_retirement( retirement, true, &movement ) :
                         delete_package_retirement( retirement );
    status = settled ? clear_appx_remove( branch ) : get_error();
    close_package_retirement( retirement );
    return status;
}

static bool match_appx_remove_comparison( const struct wine_appx_recovery_view *input,
                                          const struct wine_appx_recovery_view *owned, bool reclaim )
{
    unsigned int flags = WINE_APPX_RECOVERY_BEFORE_KEY;

    flags |= reclaim ? WINE_APPX_RECOVERY_AFTER_VALUE : WINE_APPX_RECOVERY_BEFORE_VALUE;
    if (input->header.flags != flags || input->header.plan_size || input->header.name_size != owned->header.name_size ||
        memcmp( input->name, owned->name, input->header.name_size )) return false;
    if (reclaim)
        return input->header.after_size == owned->header.after_size &&
               !memcmp( input->after, owned->after, owned->header.after_size );
    return input->header.before_type == REG_BINARY && input->header.before_size == owned->header.after_size &&
           !memcmp( input->before, owned->after, owned->header.after_size );
}

/* A passive file holder does not confer permission to move the tree.
 * Settle the unregister decision and keep its exact install inventory for
 * a later authenticated Add. Nothing is queued for background deletion. */
static NTSTATUS retain_appx_install( struct save_branch_info *branch, const struct registry_value_change *catalog,
                                      enum registry_publication *publication )
{
    const unsigned int tag = APPX_RETAINED_INSTALL_TAG;
    struct appx_hive_record clear = {.state = APPX_HIVE_ADOPTED};
    struct appx_hive_record retained = branch->ownership_record;
    NTSTATUS status;

    if (!(retained.data = memdup( retained.data, retained.size ))) return get_error();
    memcpy( retained.data, &tag, sizeof(tag) );
    status = replace_appx_hive_records( branch, catalog, 1, &clear, NULL, &retained, NULL, publication );
    free( retained.data );
    return status;
}

static NTSTATUS execute_appx_remove( struct save_branch_info *branch, const struct wine_appx_recovery_view *comparison,
                                      obj_handle_t target, obj_handle_t stage, const unsigned char *nonce,
                                      bool reclaim, enum registry_publication *publication, unsigned int *movement )
{
    struct appx_hive_record pending = {.state = APPX_HIVE_ADOPTED, .install_pending = true}, cleanup = pending;
    struct appx_hive_record clear_ownership = {0};
    struct appx_remove_intent intent = {APPX_REMOVE_INTENT_TAG};
    const struct appx_hive_record *ownership = &branch->ownership_record;
    struct registry_value_change catalog;
    struct appx_install_view view;
    struct package_retirement *retirement;
    enum registry_publication prepared;
    NTSTATUS status, settle_status;
    unsigned int access = KEY_QUERY_VALUE | KEY_SET_VALUE;

    if (branch->appx_record.size || branch->appx_record.install_pending || branch->sync_pending) return STATUS_RETRY;
    if (appx_ownership_state( ownership ) != (reclaim ? APPX_OWNERSHIP_RETAINED : APPX_OWNERSHIP_ACTIVE))
        return STATUS_TRANSACTIONAL_CONFLICT;
    if ((status = read_appx_install_image( ownership, reclaim ? APPX_RETAINED_INSTALL_TAG : APPX_OWNED_INSTALL_TAG, &view )) ||
        (status = check_owned_catalog( branch->key, &view, !reclaim, &catalog ))) return status;
    if (!match_appx_remove_comparison( comparison, &view.comparison, reclaim )) return STATUS_TRANSACTIONAL_CONFLICT;
    if (!check_object_access( NULL, &catalog.key->obj, &access )) return get_error();
    if (!reclaim && (status = check_loose_catalog_change( branch, &catalog, 1 ))) return status;
    if (ownership->size > APPX_RECOVERY_MAX_BYTES - sizeof(intent)) return STATUS_DATA_ERROR;
    intent.phase = reclaim ? APPX_REMOVE_RECLAIM_PREPARED : APPX_REMOVE_PREPARED;
    memcpy( intent.nonce, nonce, sizeof(intent.nonce) );
    if (!(retirement = open_package_retirement( &view.intent.location, view.leaf, intent.nonce,
                                                view.file, view.intent.file_size, PACKAGE_RETIRE_ADMIT, target, stage )))
        return get_error();
    if (!package_retirement_is_idle( retirement ))
    {
        status = reclaim ? STATUS_SHARING_VIOLATION : retain_appx_install( branch, &catalog, publication );
        goto done;
    }
    pending.size = cleanup.size = sizeof(intent) + ownership->size;
    if (!(pending.data = mem_alloc( pending.size )) || !(cleanup.data = mem_alloc( cleanup.size )))
    {
        status = STATUS_NO_MEMORY;
        goto done;
    }
    memcpy( pending.data, &intent, sizeof(intent) );
    memcpy( pending.data + sizeof(intent), ownership->data, ownership->size );
    memcpy( cleanup.data, pending.data, pending.size );
    intent.phase = APPX_REMOVE_CLEANUP;
    memcpy( cleanup.data, &intent, sizeof(intent) );

    status = replace_appx_hive_records( branch, NULL, 0, &pending, NULL, NULL, NULL, &prepared );
    if (status) goto done;
    if (prepared != REGISTRY_PUBLISHED_SYNCED)
    {
        status = STATUS_UNSUCCESSFUL;
        goto done;
    }
    if (!move_package_retirement( retirement, false, movement )) status = get_error();
    else status = replace_appx_hive_records( branch, reclaim ? NULL : &catalog, reclaim ? 0 : 1,
                                             &cleanup, NULL, &clear_ownership, NULL, publication );

    if (*publication == REGISTRY_UNPUBLISHED)
    {
        /* A refused move did not alter either name, even if its destination
         * became occupied. A physical move requires identity-checked rollback. */
        settle_status = *movement == APPX_STAGE_NO_MOVE ? clear_appx_remove( branch ) : recover_appx_remove( branch );
        if (settle_status) status = settle_status;
    }
    else if (*publication == REGISTRY_PUBLISHED_SYNCED)
    {
        if (!delete_package_retirement( retirement )) status = get_error();
        else status = clear_appx_remove( branch );
    }

done:
    close_package_retirement( retirement );
    free( pending.data );
    free( cleanup.data );
    return status;
}

DECL_HANDLER(execute_appx_remove_transaction)
{
    enum registry_publication publication = REGISTRY_UNPUBLISHED;
    struct wine_appx_recovery_view comparison;
    struct save_branch_info *branch;
    data_size_t size = get_req_data_size();
    unsigned char nonce[16];
    NTSTATUS status;

    reply->cookie = APPX_REMOVE_REPLY_COOKIE;
    reply->publication = APPX_REGISTRY_UNPUBLISHED;
    reply->state = reply->witnessed = 0;
    reply->phase = APPX_REMOVE_NONE;
    reply->movement = APPX_STAGE_NO_MOVE;
    if (get_reply_max_size() || req->operation > APPX_REMOVE_RECLAIM ||
        (req->operation == APPX_REMOVE_QUERY ? size || req->target || req->stage || req->nonce_lo || req->nonce_hi :
         !req->target || !req->stage || !wine_appx_recovery_decode( get_req_data(), size, &comparison )))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(branch = get_appx_file_branch( req->user ))) return;
    status = check_appx_remove_hive( branch );
    if (!status && branch->ownership_record.state == APPX_HIVE_ADOPTED && !appx_ownership_state( &branch->ownership_record ))
        status = STATUS_DATA_ERROR;
    if (!status && req->operation != APPX_REMOVE_QUERY)
    {
        memcpy( nonce, &req->nonce_lo, sizeof(req->nonce_lo) );
        memcpy( nonce + sizeof(req->nonce_lo), &req->nonce_hi, sizeof(req->nonce_hi) );
        status = execute_appx_remove( branch, &comparison, req->target, req->stage, nonce,
                                      req->operation == APPX_REMOVE_RECLAIM, &publication, &reply->movement );
    }
    reply->phase = appx_remove_phase( &branch->appx_record );
    reply->witnessed = appx_ownership_state( &branch->ownership_record );
    appx_file_reply_state( branch, publication, &reply->publication, &reply->state );
    set_error( status );
}

DECL_HANDLER(move_appx_stage)
{
    struct wine_appx_recovery_view comparison;
    struct registry_value_change catalog = {0};
    struct save_branch_info *branch;
    data_size_t size = get_req_data_size();
    char leaf[APPX_INSTALL_LEAF_MAX + 1];
    unsigned char nonce[16];
    struct key *legacy, *parent;
    unsigned int depth;
    NTSTATUS status;
    int index;

    reply->cookie = APPX_STAGE_REPLY_COOKIE;
    reply->movement = APPX_STAGE_NO_MOVE;
    if (get_reply_max_size() || req->operation > APPX_STAGE_QUARANTINE || !req->target || !req->stage ||
        !req->file_id || size > APPX_RECOVERY_MAX_BYTES ||
        !wine_appx_recovery_decode( get_req_data(), size, &comparison ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(branch = get_appx_file_branch( req->user ))) return;
    if (!branch->checked_admitted || branch->load_incomplete ||
        (branch->appx_record.state != APPX_HIVE_LEGACY && branch->appx_record.state != APPX_HIVE_ADOPTED))
    {
        set_error( STATUS_NOT_SUPPORTED );
        return;
    }
    if ((status = find_appx_child( branch->key, appx_recovery_key_name, &legacy )))
    {
        set_error( status );
        return;
    }
    if (branch->sync_pending || branch->appx_record.size || branch->appx_record.install_pending ||
        (legacy && find_value( legacy, appx_prepared, &index )))
    {
        set_error( STATUS_RETRY );
        return;
    }
    if (branch->ownership_record.state != APPX_HIVE_LEGACY)
    {
        set_error( STATUS_TRANSACTIONAL_CONFLICT );
        return;
    }
    if ((status = get_appx_install_leaf( &comparison, leaf )) ||
        (status = check_appx_install_catalog_empty( branch->key )) ||
        (status = compare_appx_file_catalog( branch->key, &comparison, &catalog, &parent, &depth )) ||
        (status = check_loose_catalog_change( branch, &catalog, 1 )))
    {
        set_error( status );
        return;
    }
    memcpy( nonce, &req->nonce_lo, sizeof(req->nonce_lo) );
    memcpy( nonce + sizeof(req->nonce_lo), &req->nonce_hi, sizeof(req->nonce_hi) );
    reply->movement = move_package_stage( req->target, req->stage, leaf, req->file_id, nonce,
                                          req->operation == APPX_STAGE_CLAIM );
}

struct appx_file_batch_edit
{
    struct wine_appx_recovery_view comparison;
    const void *catalog;
    struct wine_package_data *target;
    unsigned char *record;
    struct appx_file_intent_frame frame;
};

static bool read_appx_file_batch_header( struct appx_file_plan_cursor *cursor, unsigned int *count )
{
    struct appx_file_batch_intent_header header;
    const void *field;

    if (!appx_file_plan_take( cursor, sizeof(header), &field )) return false;
    memcpy( &header, field, sizeof(header) );
    if (header.version != APPX_FILE_BATCH_INTENT_VERSION || header.reserved0 || header.reserved1 ||
        header.tree_count < 2 || header.tree_count > APPX_FILE_PLAN_MAX_ENTRIES ||
        header.tree_count > cursor->remaining / sizeof(struct appx_file_intent_frame)) return false;
    *count = header.tree_count;
    return true;
}

static bool read_appx_file_batch_frame( struct appx_file_plan_cursor *cursor, struct appx_file_intent_frame *frame,
                                       const void **file, const void **catalog )
{
    const void *field;

    if (!appx_file_plan_take( cursor, sizeof(*frame), &field )) return false;
    memcpy( frame, field, sizeof(*frame) );
    return frame->file_size && !(frame->file_size % 4) &&
           appx_file_plan_take( cursor, frame->file_size, file ) &&
           appx_file_plan_take( cursor, frame->catalog_size, catalog );
}

static NTSTATUS create_appx_file_batch_intent( struct appx_file_batch_edit *edits,
                                              struct package_file_tree * const *trees, unsigned int count,
                                              struct appx_hive_record *intent )
{
    const struct appx_file_batch_intent_header header = {APPX_FILE_BATCH_INTENT_VERSION, count, 0, 0};
    data_size_t total = sizeof(header), catalog_size;
    unsigned char *data, *p;
    unsigned int i;

    for (i = 0; i < count; ++i)
    {
        struct appx_file_intent_frame *frame = &edits[i].frame;

        catalog_size = (frame->catalog_size + 3) & ~3u;
        if (sizeof(*frame) + catalog_size > APPX_RECOVERY_MAX_BYTES - total) return STATUS_BUFFER_OVERFLOW;
        total += sizeof(*frame) + catalog_size;
        if (!(edits[i].record = serialize_package_file_tree( trees[i], APPX_RECOVERY_MAX_BYTES - total,
                                                            &frame->file_size ))) return get_error();
        total += frame->file_size;
    }
    if (!(data = mem_alloc( total ))) return STATUS_NO_MEMORY;
    memcpy( data, &header, sizeof(header) );
    p = data + sizeof(header);
    for (i = 0; i < count; ++i)
    {
        const struct appx_file_batch_edit *edit = &edits[i];

        catalog_size = (edit->frame.catalog_size + 3) & ~3u;
        memcpy( p, &edit->frame, sizeof(edit->frame) );
        p += sizeof(edit->frame);
        memcpy( p, edit->record, edit->frame.file_size );
        p += edit->frame.file_size;
        memcpy( p, edit->catalog, edit->frame.catalog_size );
        memset( p + edit->frame.catalog_size, 0, catalog_size - edit->frame.catalog_size );
        p += catalog_size;
    }
    *intent = (struct appx_hive_record){APPX_HIVE_ADOPTED, total, data};
    return STATUS_SUCCESS;
}

/* A zero plan_size selects framed execution. The input frames carry
 * live file plans. The persisted frames replace each plan with its
 * checked undo record before any ACL change is allowed. */
static NTSTATUS execute_appx_file_batch( struct save_branch_info *branch, const void *data, data_size_t size,
                                         enum registry_publication *publication )
{
    struct appx_file_plan_cursor cursor = {.data = data, .remaining = size};
    struct appx_hive_record intent = {0}, clear = {.state = APPX_HIVE_ADOPTED};
    struct appx_created_keys created = {0};
    struct appx_file_batch_edit *edits = NULL;
    struct package_file_plan_parcel *plans = NULL;
    struct package_file_tree **trees = NULL;
    struct registry_value_change *catalog = NULL;
    struct key *parent, *next;
    enum registry_publication prepared;
    const void *plan;
    unsigned int i, count, depth;
    bool held = false;
    NTSTATUS status;

    *publication = REGISTRY_UNPUBLISHED;
    if (!branch->checked_admitted || branch->load_incomplete || branch->appx_record.state == APPX_HIVE_MALFORMED)
        return STATUS_NOT_SUPPORTED;
    if (branch->appx_record.size) return STATUS_RETRY;
    if (!read_appx_file_batch_header( &cursor, &count )) return STATUS_INVALID_PARAMETER;

    status = STATUS_NO_MEMORY;
    if (!(edits = calloc( count, sizeof(*edits) )) || !(plans = calloc( count, sizeof(*plans) )) ||
        !(trees = calloc( count, sizeof(*trees) )) || !(catalog = calloc( count, sizeof(*catalog) ))) goto done;
    for (i = 0; i < count; ++i)
    {
        struct appx_file_batch_edit *edit = &edits[i];

        status = STATUS_INVALID_PARAMETER;
        if (!read_appx_file_batch_frame( &cursor, &edit->frame, &plan, &edit->catalog ) ||
            !wine_appx_recovery_decode( edit->catalog, edit->frame.catalog_size, &edit->comparison ) ||
            edit->comparison.header.plan_size) goto done;
        if ((status = compare_appx_file_catalog( branch->key, &edit->comparison, &catalog[i], &parent, &depth )))
            goto done;
        if (i && compare_registry_value_names( catalog[i - 1].name, catalog[i].name ) >= 0)
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }
        if ((status = get_appx_file_target( &edit->comparison, &edit->target ))) goto done;
        plans[i].plan = plan;
        plans[i].size = edit->frame.file_size;
        plans[i].catalog_path = wine_package_string( edit->target, edit->target->path );
        plans[i].path_length = wine_package_strlen( plans[i].catalog_path );
    }
    if (cursor.remaining)
    {
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }
    if ((status = check_loose_catalog_change( branch, catalog, count ))) goto done;
    if (!(held = prepare_package_file_trees( plans, count, trees )))
    {
        status = get_error();
        goto done;
    }
    if ((status = create_appx_file_batch_intent( edits, trees, count, &intent )) ||
        (status = publish_appx_hive_record( branch, NULL, 0, &intent, NULL, &prepared ))) goto done;
    if (prepared != REGISTRY_PUBLISHED_SYNCED)
    {
        status = STATUS_UNSUCCESSFUL;
        goto done;
    }

    for (; depth < ARRAY_SIZE(appx_catalog_path); ++depth)
    {
        if ((status = stage_appx_key( parent, appx_catalog_path[depth], &created, &next ))) goto done;
        parent = next;
    }
    for (i = 0; i < count; ++i) catalog[i].key = parent;
    if (!apply_package_file_trees( trees, count ))
    {
        status = get_error();
        goto done;
    }
    status = publish_appx_hive_record( branch, catalog, count, &clear, NULL, publication );

done:
    finish_appx_keys( &created, *publication );
    if (*publication == REGISTRY_PUBLISHED_SYNCED) make_clean( branch->key );
    if (held)
        for (i = 0; i < count; ++i) release_package_file_tree( trees[i] );
    if (edits)
        for (i = 0; i < count; ++i)
        {
            free( edits[i].record );
            free( edits[i].target );
        }
    free( intent.data );
    free( catalog );
    free( trees );
    free( plans );
    free( edits );
    return status;
}

struct appx_contained_file_edit
{
    struct wine_appx_recovery_view comparison;
    struct appx_file_contained_binding row;
    struct wine_package_data *target;
};

struct appx_contained_file_undo
{
    struct appx_file_contained_tree_header header;
    unsigned char *record;
};

static bool is_appx_contained_file_frame( const void *data, data_size_t size )
{
    UINT32 version;

    if (!data || size < sizeof(version)) return false;
    memcpy( &version, data, sizeof(version) );
    return version == APPX_FILE_CONTAINED_INTENT_VERSION;
}

static bool decode_appx_file_retirement( const struct appx_file_contained_binding *row,
                                        struct wine_appx_recovery_view *comparison )
{
    return wine_appx_recovery_decode( row->comparison, row->header.comparison_size, comparison ) &&
           comparison->header.flags == (WINE_APPX_RECOVERY_BEFORE_KEY | WINE_APPX_RECOVERY_BEFORE_VALUE) &&
           comparison->header.before_type == REG_BINARY && comparison->header.before_size &&
           !comparison->header.plan_size;
}

static NTSTATUS create_appx_contained_file_intent( const struct appx_file_contained_intent_header *header,
                                                  const struct appx_contained_file_edit *edits,
                                                  struct appx_contained_file_undo *undo,
                                                  struct package_file_tree * const *trees,
                                                  struct appx_hive_record *intent )
{
    data_size_t total = sizeof(*header) + header->tree_count * sizeof(undo->header), size, padded;
    unsigned char *data, *p;
    unsigned int i;

    /* Reserve the binding table, including all server-captured anchors,
     * before assigning a byte budget to the physical undo records. */
    for (i = 0; i < header->retirement_count; ++i)
    {
        const struct appx_file_contained_binding_header *row = &edits[i].row.header;

        padded = (row->comparison_size + 3) & ~3u;
        size = sizeof(*row) + padded + row->anchor_size;
        if (size > APPX_RECOVERY_MAX_BYTES - total) return STATUS_BUFFER_OVERFLOW;
        total += size;
    }
    for (i = 0; i < header->tree_count; ++i)
    {
        if (!(undo[i].record = serialize_package_file_tree( trees[i], APPX_RECOVERY_MAX_BYTES - total,
                                                            &undo[i].header.file_size ))) return get_error();
        total += undo[i].header.file_size;
    }
    if (!(data = mem_alloc( total ))) return STATUS_NO_MEMORY;
    memcpy( data, header, sizeof(*header) );
    p = data + sizeof(*header);
    for (i = 0; i < header->tree_count; ++i)
    {
        memcpy( p, &undo[i].header, sizeof(undo[i].header) );
        p += sizeof(undo[i].header);
        memcpy( p, undo[i].record, undo[i].header.file_size );
        p += undo[i].header.file_size;
    }
    for (i = 0; i < header->retirement_count; ++i)
    {
        const struct appx_file_contained_binding *row = &edits[i].row;
        const data_size_t comparison = row->header.comparison_size;

        padded = (comparison + 3) & ~3u;
        memcpy( p, &row->header, sizeof(row->header) );
        p += sizeof(row->header);
        memcpy( p, row->comparison, comparison );
        memset( p + comparison, 0, padded - comparison );
        p += padded;
        if (row->header.anchor_size)
        {
            memcpy( p, row->anchor, row->header.anchor_size );
            p += row->header.anchor_size;
        }
    }

    *intent = (struct appx_hive_record){APPX_HIVE_ADOPTED, total, data};
    return STATUS_SUCCESS;
}

static NTSTATUS execute_appx_contained_file_plan( struct save_branch_info *branch, const void *data, data_size_t size,
                                                 enum registry_publication *publication )
{
    struct appx_file_contained_intent_header header;
    struct appx_file_contained_view view;
    struct appx_contained_file_edit *edits = NULL;
    struct appx_contained_file_undo *undo = NULL;
    struct package_file_plan_parcel *plans = NULL;
    struct package_file_restore_binding *bindings = NULL;
    struct package_file_tree **trees = NULL;
    struct registry_value_change *catalog = NULL;
    struct appx_hive_record intent = {0}, clear = {.state = APPX_HIVE_ADOPTED};
    struct key *parent;
    enum registry_publication prepared;
    unsigned int i, depth, binding_count, next_binding = 0;
    UINT16 *roots = NULL;
    bool held = false;
    NTSTATUS status;

    *publication = REGISTRY_UNPUBLISHED;
    if (!branch->checked_admitted || branch->load_incomplete || branch->appx_record.state == APPX_HIVE_MALFORMED)
        return STATUS_NOT_SUPPORTED;
    if (branch->appx_record.size) return STATUS_RETRY;
    if (!appx_file_contained_read_header( data, size, &header )) return STATUS_INVALID_PARAMETER;

    status = STATUS_NO_MEMORY;
    if (!(roots = mem_alloc( header.tree_count * sizeof(*roots) ))) goto done;
    status = STATUS_INVALID_PARAMETER;
    if (!appx_file_contained_begin( data, size, APPX_FILE_CONTAINED_REQUEST, roots, header.tree_count, &view )) goto done;
    binding_count = header.retirement_count - header.tree_count;
    status = STATUS_NO_MEMORY;
    if (!(plans = calloc( header.tree_count, sizeof(*plans) )) ||
        !(trees = calloc( header.tree_count, sizeof(*trees) )) ||
        !(undo = calloc( header.tree_count, sizeof(*undo) )) ||
        !(edits = calloc( header.retirement_count, sizeof(*edits) )) ||
        !(catalog = calloc( header.retirement_count, sizeof(*catalog) )) ||
        (binding_count && !(bindings = calloc( binding_count, sizeof(*bindings) )))) goto done;

    for (i = 0; i < header.tree_count; ++i)
    {
        struct appx_file_contained_tree frame;

        status = STATUS_INVALID_PARAMETER;
        if (!appx_file_contained_next_tree( &view.trees, &frame )) goto done;
        plans[i].plan = frame.file;
        plans[i].size = frame.header.file_size;
        undo[i].header.root_binding = frame.header.root_binding;
    }
    for (i = 0; i < header.retirement_count; ++i)
    {
        struct appx_contained_file_edit *edit = &edits[i];
        const WCHAR *path;
        unsigned int index;

        status = STATUS_INVALID_PARAMETER;
        if (!appx_file_contained_next_binding( &view.bindings, &edit->row ) ||
            !decode_appx_file_retirement( &edit->row, &edit->comparison )) goto done;
        if ((status = compare_appx_file_catalog( branch->key, &edit->comparison, &catalog[i], &parent, &depth )))
            goto done;
        if (i && compare_registry_value_names( catalog[i - 1].name, catalog[i].name ) >= 0)
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }
        if ((status = get_appx_file_target( &edit->comparison, &edit->target ))) goto done;
        path = wine_package_string( edit->target, edit->target->path );
        index = edit->row.header.tree_index;
        if (i == roots[index])
        {
            plans[index].catalog_path = path;
            plans[index].path_length = wine_package_strlen( path );
        }
        else
        {
            struct package_file_restore_binding *binding = &bindings[next_binding++];

            binding->tree_index = index;
            binding->node_index = edit->row.header.node_index;
            binding->catalog_path = path;
            binding->path_length = wine_package_strlen( path );
            edit->row.header.anchor_size = sizeof(binding->anchor);
            edit->row.anchor = &binding->anchor;
        }
    }
    if ((status = check_loose_catalog_change( branch, catalog, header.retirement_count ))) goto done;
    if (!(held = prepare_contained_package_file_trees( plans, header.tree_count, bindings, binding_count, trees )))
    {
        status = get_error();
        goto done;
    }
    if ((status = create_appx_contained_file_intent( &header, edits, undo, trees, &intent )) ||
        (status = publish_appx_hive_record( branch, NULL, 0, &intent, NULL, &prepared ))) goto done;
    if (prepared != REGISTRY_PUBLISHED_SYNCED)
    {
        status = STATUS_UNSUCCESSFUL;
        goto done;
    }
    if (!apply_contained_package_file_trees( trees, header.tree_count, bindings, binding_count ))
    {
        status = get_error();
        goto done;
    }
    status = publish_appx_hive_record( branch, catalog, header.retirement_count, &clear, NULL, publication );

done:
    if (held)
        for (i = 0; i < header.tree_count; ++i) release_package_file_tree( trees[i] );
    if (undo)
        for (i = 0; i < header.tree_count; ++i) free( undo[i].record );
    if (edits)
        for (i = 0; i < header.retirement_count; ++i) free( edits[i].target );
    free( intent.data );
    free( bindings );
    free( catalog );
    free( edits );
    free( undo );
    free( trees );
    free( plans );
    free( roots );
    return status;
}

struct appx_loose_intent
{
    UINT32 tag, version, receipt_size, file_size, operation, had_receipt;
    UINT64 previous_generation;
};
C_ASSERT( sizeof(struct appx_loose_intent) == 32 );

static NTSTATUS build_loose_receipt( const struct wine_package_data *data, const struct appx_loose_members *derived,
                                     const obj_handle_t *handles, struct package_file_tree *tree, UINT64 generation,
                                     struct appx_hive_record *receipt )
{
    struct appx_loose_receipt *header;
    struct appx_loose_scope *scope;
    struct appx_loose_member *members;
    struct appx_loose_selector *selectors;
    data_size_t size;
    unsigned int i;
    const WCHAR *path;
    NTSTATUS status;

    size = sizeof(*header) + sizeof(*scope) + derived->member_count * sizeof(*members) +
           derived->selector_count * sizeof(*selectors) + data->size;
    if (!(header = calloc( 1, size ))) return STATUS_NO_MEMORY;
    *header = (struct appx_loose_receipt){.tag = APPX_LOOSE_RECEIPT_TAG, .version = APPX_LOOSE_RECEIPT_VERSION,
                 .size = size, .record_size = data->size, .member_count = derived->member_count,
                 .selector_count = derived->selector_count, .generation = generation};
    scope = (struct appx_loose_scope *)(header + 1);
    members = (struct appx_loose_member *)(scope + 1);
    selectors = (struct appx_loose_selector *)(members + derived->member_count);
    if (!get_loose_package_name( data, scope->name ))
    {
        status = STATUS_INVALID_PARAMETER;
        goto failed;
    }
    if (!get_package_file_tree_identity( tree, &scope->drive, &scope->root ))
    {
        status = get_error();
        goto failed;
    }
    for (i = 0; i < derived->member_count; ++i)
    {
        members[i].path = derived->paths[i];
        path = wine_package_string( data, members[i].path );
        if (!verify_package_executable_member( tree, handles[i], path, wine_package_strlen( path ),
                                               &members[i].identity ))
        {
            status = get_error();
            goto failed;
        }
    }
    memcpy( selectors, derived->selectors, derived->selector_count * sizeof(*selectors) );
    memcpy( selectors + derived->selector_count, data, data->size );
    *receipt = (struct appx_hive_record){APPX_HIVE_ADOPTED, size, (unsigned char *)header};
    return STATUS_SUCCESS;

failed:
    free( header );
    return status;
}

static NTSTATUS create_loose_intent( const struct package_file_tree *tree, const struct appx_hive_record *receipt,
                                     unsigned int op, UINT64 previous_generation, bool had_receipt,
                                     struct appx_hive_record *intent )
{
    struct appx_loose_intent header = {.tag = APPX_LOOSE_INTENT_TAG, .version = APPX_LOOSE_INTENT_VERSION,
                 .receipt_size = receipt->size, .operation = op, .had_receipt = had_receipt,
                 .previous_generation = previous_generation};
    data_size_t file_offset = sizeof(header) + ((receipt->size + 3) & ~3u), size;
    unsigned char *file, *data;

    if (!(file = serialize_package_file_tree( tree, APPX_RECOVERY_MAX_BYTES - file_offset, &header.file_size )))
        return get_error();
    size = file_offset + header.file_size;
    if ((data = calloc( 1, size )))
    {
        memcpy( data, &header, sizeof(header) );
        memcpy( data + sizeof(header), receipt->data, receipt->size );
        memcpy( data + file_offset, file, header.file_size );
        *intent = (struct appx_hive_record){APPX_HIVE_ADOPTED, size, data};
    }
    free( file );
    return data ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

static NTSTATUS verify_loose_tree( struct package_file_tree *tree, const struct appx_loose_view *view,
                                   const obj_handle_t *handles )
{
    struct package_file_identity drive, root, member;
    unsigned int i;
    const WCHAR *path;

    if (!get_package_file_tree_identity( tree, &drive, &root )) return get_error();
    if (memcmp( &drive, &view->scope->drive, sizeof(drive) ) ||
        memcmp( &root, &view->scope->root, sizeof(root) )) return STATUS_FILE_LOCK_CONFLICT;
    if (handles)
    {
        for (i = 0; i < view->header->member_count; ++i)
        {
            path = wine_package_string( view->data, view->members[i].path );
            if (!verify_package_executable_member( tree, handles[i], path, wine_package_strlen( path ), &member ))
                return get_error();
            if (memcmp( &member, &view->members[i].identity, sizeof(member) )) return STATUS_FILE_LOCK_CONFLICT;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS check_loose_registration( struct key *user, const struct wine_package_data *target, data_size_t size,
                                          const struct appx_loose_view *previous )
{
    const struct wine_package_data *frameworks[WINE_PACKAGE_V5_MAX_DEPENDENCIES];
    unsigned int count;

    if (!wine_package_validate_record( target, size ) || target->format != WINE_PACKAGE_DATA_VERSION_5 ||
        target->architecture != PROCESSOR_ARCHITECTURE_AMD64) return STATUS_INVALID_PARAMETER;
    if (previous->data && (previous->data->size != size || memcmp( previous->data, target, size )))
        return STATUS_TRANSACTIONAL_CONFLICT;
    return resolve_loose_frameworks( user, target, frameworks, &count );
}

static NTSTATUS transact_appx_loose_receipt( struct save_branch_info *branch, const struct appx_loose_request *header,
                                            const obj_handle_t *handles, const void *plan, data_size_t plan_size,
                                            const void *data, enum registry_publication *publication )
{
    const struct appx_hive_record *old = &branch->loose_receipt;
    struct appx_hive_record intent = {0}, receipt = {0}, clear = {.state = APPX_HIVE_ADOPTED};
    bool reg = header->operation == APPX_LOOSE_REGISTER;
    struct appx_loose_view previous = {0}, next;
    struct appx_loose_receipt *empty;
    struct appx_loose_members members;
    struct wine_package_data *target = NULL;
    struct package_file_tree *tree = NULL;
    enum registry_publication prepared;
    UINT64 previous_generation, generation = 0;
    const WCHAR *path;
    NTSTATUS status;

    if (old->size && !read_loose_receipt( old->data, old->size, &previous )) return STATUS_DATA_ERROR;
    previous_generation = previous.header ? previous.header->generation : 0;
    if (reg)
    {
        if (header->data_size > WINE_PACKAGE_V5_MAX_SIZE) return STATUS_INVALID_PARAMETER;
        if (!(target = memdup( data, header->data_size ))) return STATUS_NO_MEMORY;
        if ((status = check_loose_registration( branch->key, target, header->data_size, &previous ))) goto done;
        appx_loose_collect_members( target, &members, memicmp_upper_strW );
        if (header->member_count != members.member_count)
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }
        generation = previous_generation + !previous.data;
        if (!generation)
        {
            status = STATUS_INTEGER_OVERFLOW;
            goto done;
        }
    }
    else if (!previous.data || header->data_size != old->size || memcmp( old->data, data, old->size ))
        return STATUS_TRANSACTIONAL_CONFLICT;

    if (plan_size)
    {
        const struct wine_package_data *package = reg ? target : previous.data;

        path = wine_package_string( package, package->path );
        if (!(tree = prepare_package_file_tree( plan, plan_size, path, wine_package_strlen( path ) )))
        {
            status = get_error();
            goto done;
        }
    }
    if (reg)
    {
        if ((status = build_loose_receipt( target, &members, handles, tree, generation, &receipt ))) goto done;
        if (previous.data && (old->size != receipt.size || memcmp( old->data, receipt.data, receipt.size )))
        {
            status = STATUS_TRANSACTIONAL_CONFLICT;
            goto done;
        }
        if (!read_loose_receipt( receipt.data, receipt.size, &next ))
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }
    }
    else
    {
        next = previous;
        if (tree && (status = verify_loose_tree( tree, &previous, NULL ))) goto done;
        if (!(empty = calloc( 1, sizeof(*empty) )))
        {
            status = STATUS_NO_MEMORY;
            goto done;
        }
        *empty = (struct appx_loose_receipt){.tag = APPX_LOOSE_RECEIPT_TAG, .version = APPX_LOOSE_RECEIPT_VERSION,
                    .size = sizeof(*empty), .generation = previous_generation};
        receipt = (struct appx_hive_record){APPX_HIVE_ADOPTED, sizeof(*empty), (unsigned char *)empty};
    }
    if (tree)
    {
        status = create_loose_intent( tree, reg ? &receipt : old, header->operation, previous_generation,
                                      !!previous.data, &intent );
        if (status) goto done;
        status = replace_appx_hive_records( branch, NULL, 0, &intent, NULL, NULL, NULL, &prepared );
        if (status) goto done;
        if (!apply_package_file_tree( tree ))
        {
            status = get_error();
            goto done;
        }
        if ((status = verify_loose_tree( tree, &next, reg ? handles : NULL ))) goto done;
    }
    status = replace_appx_hive_records( branch, NULL, 0, &clear, NULL, NULL, &receipt, publication );

done:
    if (tree) release_package_file_tree( tree );
    free( intent.data );
    free( receipt.data );
    free( target );
    return status;
}

static NTSTATUS execute_appx_loose_frame( obj_handle_t user, const unsigned char *data, data_size_t size,
                                          data_size_t plan_size, struct execute_appx_file_transaction_reply *reply )
{
    enum registry_publication publication = REGISTRY_UNPUBLISHED;
    const obj_handle_t *members = NULL;
    struct appx_loose_request header;
    struct save_branch_info *branch;
    struct appx_loose_view view;
    data_size_t prefix;
    struct key *legacy;
    NTSTATUS status;
    int index;

    if (size < sizeof(header) || size > APPX_RECOVERY_MAX_BYTES) return STATUS_INVALID_PARAMETER;
    memcpy( &header, data, sizeof(header) );
    if (header.version != APPX_LOOSE_VERSION) return STATUS_NOT_SUPPORTED;
    if (header.reserved || header.member_count > APPX_LOOSE_MAX_MEMBERS) return STATUS_INVALID_PARAMETER;
    prefix = sizeof(header) + header.member_count * sizeof(obj_handle_t);
    switch (header.operation)
    {
    case APPX_LOOSE_QUERY:
    case APPX_LOOSE_READ:
        if (plan_size || header.member_count || header.data_size || size != sizeof(header) ||
            (header.operation == APPX_LOOSE_QUERY && get_reply_max_size()))
            return STATUS_INVALID_PARAMETER;
        break;
    case APPX_LOOSE_REGISTER:
    case APPX_LOOSE_REMOVE:
        if (plan_size < prefix || plan_size > size || plan_size % 4 || get_reply_max_size() ||
            !header.data_size || header.data_size != size - plan_size) return STATUS_INVALID_PARAMETER;
        if (header.operation == APPX_LOOSE_REGISTER)
        {
            if (!header.member_count || plan_size == prefix) return STATUS_INVALID_PARAMETER;
            members = (const obj_handle_t *)(data + sizeof(header));
        }
        else if (header.member_count) return STATUS_INVALID_PARAMETER;
        break;
    case APPX_LOOSE_PREFLIGHT:
    case APPX_LOOSE_REMOVE_GENERATION:
        if (header.member_count || plan_size != sizeof(header) || size <= plan_size ||
            header.data_size != size - plan_size || get_reply_max_size()) return STATUS_INVALID_PARAMETER;
        if (header.operation == APPX_LOOSE_PREFLIGHT && header.data_size > WINE_PACKAGE_V5_MAX_SIZE)
            return STATUS_INVALID_PARAMETER;
        break;
    default:
        return STATUS_NOT_SUPPORTED;
    }
    if (!(branch = get_appx_file_branch( user ))) return get_error();
    if (!branch->checked_admitted || branch->load_incomplete || branch->appx_record.state == APPX_HIVE_MALFORMED ||
        (branch->loose_receipt.state != APPX_HIVE_LEGACY && branch->loose_receipt.state != APPX_HIVE_ADOPTED))
        return STATUS_NOT_SUPPORTED;
    if ((status = find_appx_child( branch->key, appx_recovery_key_name, &legacy ))) return status;
    reply->cookie = APPX_LOOSE_REPLY_COOKIE;
    if (header.operation == APPX_LOOSE_QUERY)
    {
        reply->state = APPX_LOOSE_AVAILABLE;
        return STATUS_SUCCESS;
    }
    if (legacy && find_value( legacy, appx_prepared, &index )) reply->state |= APPX_REGISTRY_HAS_INTENT;
    if (reply->state || branch->appx_record.size || branch->appx_record.install_pending || branch->sync_pending)
        status = STATUS_RETRY;
    else if (header.operation == APPX_LOOSE_READ)
    {
        const struct appx_hive_record *record = &branch->loose_receipt;

        if (!record->size) status = STATUS_OBJECT_NAME_NOT_FOUND;
        else if (!read_loose_receipt( record->data, record->size, &view )) status = STATUS_DATA_ERROR;
        else if (!view.data) status = STATUS_OBJECT_NAME_NOT_FOUND;
        else if (get_reply_max_size() < record->size) status = STATUS_BUFFER_TOO_SMALL;
        else if (!set_reply_data( record->data, record->size )) status = STATUS_NO_MEMORY;
        else status = STATUS_SUCCESS;
    }
    else if (header.operation == APPX_LOOSE_PREFLIGHT)
    {
        const struct appx_hive_record *record = &branch->loose_receipt;

        view = (struct appx_loose_view){0};
        if (record->size && !read_loose_receipt( record->data, record->size, &view )) status = STATUS_DATA_ERROR;
        else status = check_loose_registration( branch->key, (const void *)(data + plan_size), header.data_size,
                                                &view );
    }
    else if (header.operation == APPX_LOOSE_REMOVE_GENERATION)
    {
        const struct appx_hive_record *record = &branch->loose_receipt;
        struct unicode_str name;
        UINT64 generation;

        if (header.data_size <= sizeof(generation)) return STATUS_INVALID_PARAMETER;
        memcpy( &generation, data + plan_size, sizeof(generation) );
        name = (struct unicode_str){(const WCHAR *)(data + plan_size + sizeof(generation)),
                                    header.data_size - sizeof(generation)};
        if (!generation || !valid_loose_query( APPX_LOOSE_MATCH_FULL_NAME, name )) return STATUS_INVALID_PARAMETER;
        if (!(status = find_loose_package( branch, APPX_LOOSE_MATCH_FULL_NAME, name, &view )))
        {
            if (view.header->generation != generation) status = STATUS_TRANSACTIONAL_CONFLICT;
            else
            {
                header.operation = APPX_LOOSE_REMOVE;
                header.data_size = record->size;
                status = transact_appx_loose_receipt( branch, &header, NULL, NULL, 0, record->data, &publication );
            }
        }
    }
    else status = transact_appx_loose_receipt( branch, &header, members, data + prefix, plan_size - prefix,
                                               data + plan_size, &publication );
    appx_file_reply_state( branch, publication, &reply->publication, &reply->state );
    return status;
}

DECL_HANDLER(execute_appx_file_transaction)
{
    enum registry_publication publication;
    const unsigned char *data = get_req_data();
    data_size_t size = get_req_data_size(), plan_size = req->plan_size;
    struct appx_localstate_plan offer;
    const obj_handle_t *localstate = NULL;
    bool declined = false;
    struct save_branch_info *branch;
    UINT32 version;
    NTSTATUS status;

    reply->cookie = APPX_REGISTRY_REPLY_COOKIE;
    reply->publication = APPX_REGISTRY_UNPUBLISHED;
    reply->state = 0;
    if (size >= sizeof(version))
    {
        memcpy( &version, data, sizeof(version) );
        if (version == APPX_LOOSE_REQUEST_TAG)
        {
            set_error( execute_appx_loose_frame( req->user, data, size, plan_size, reply ) );
            return;
        }
    }
    if (!get_reply_max_size() && !size && plan_size == APPX_LOCALSTATE_QUERY)
    {
        reply->state = APPX_LOCALSTATE_AVAILABLE;
        return;
    }
    if (get_reply_max_size() || size > APPX_RECOVERY_MAX_BYTES)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(branch = get_appx_file_branch( req->user ))) return;
    if (branch->ownership_record.state != APPX_HIVE_LEGACY)
    {
        set_error( STATUS_TRANSACTIONAL_CONFLICT );
        return;
    }
    if (plan_size && size >= sizeof(version))
    {
        memcpy( &version, data, sizeof(version) );
        if (version == APPX_LOCALSTATE_PLAN)
        {
            if (plan_size <= sizeof(offer) || plan_size >= size)
            {
                set_error( STATUS_INVALID_PARAMETER );
                return;
            }
            memcpy( &offer, data, sizeof(offer) );
            if (!offer.handles[0] || !offer.handles[1] || !offer.handles[2])
            {
                set_error( STATUS_INVALID_PARAMETER );
                return;
            }
            localstate = offer.handles;
            plan_size -= sizeof(offer);
            size -= sizeof(offer);
            data += sizeof(offer);
        }
    }
    if (plan_size) status = execute_appx_file_plan( branch, data, size, plan_size, localstate, &declined, &publication );
    else if (is_appx_contained_file_frame( data, size ))
        status = execute_appx_contained_file_plan( branch, data, size, &publication );
    else status = execute_appx_file_batch( branch, data, size, &publication );
    appx_file_reply_state( branch, publication, &reply->publication, &reply->state );
    if (declined) reply->state |= APPX_LOCALSTATE_DECLINED;
    set_error( status );
}

struct appx_file_recovery_tree
{
    const unsigned char *file;
    data_size_t file_size;
    struct wine_package_data *target;
};

static void release_appx_file_intent( struct appx_file_recovery_tree *trees, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; ++i) free( trees[i].target );
    free( trees );
}

/* A prepared loose operation left the old receipt visible. Validate that
 * preimage and the complete undo record before offering any restore. */
static NTSTATUS read_appx_loose_intent( struct save_branch_info *branch, struct appx_file_recovery_tree **out,
                                        unsigned int *tree_count )
{
    const struct appx_hive_record *intent = &branch->appx_record, *old = &branch->loose_receipt;
    struct appx_loose_view previous = {0}, view;
    struct appx_file_recovery_tree *tree;
    const unsigned char *receipt, *file;
    struct appx_loose_intent header;
    data_size_t offset, i;

    if (intent->size < sizeof(header) || intent->size > APPX_RECOVERY_MAX_BYTES) return STATUS_DATA_ERROR;
    memcpy( &header, intent->data, sizeof(header) );
    if (header.version != APPX_LOOSE_INTENT_VERSION || header.had_receipt > 1 ||
        (header.operation != APPX_LOOSE_REGISTER && header.operation != APPX_LOOSE_REMOVE) ||
        header.receipt_size > APPX_LOOSE_RECEIPT_LIMIT || header.receipt_size > intent->size - sizeof(header) ||
        !header.file_size || header.file_size % 4 ||
        (old->state != APPX_HIVE_LEGACY && old->state != APPX_HIVE_ADOPTED))
        return STATUS_DATA_ERROR;

    offset = sizeof(header) + ((header.receipt_size + 3) & ~3u);
    if (offset > intent->size || header.file_size != intent->size - offset) return STATUS_DATA_ERROR;
    for (i = sizeof(header) + header.receipt_size; i < offset; ++i)
        if (intent->data[i]) return STATUS_DATA_ERROR;
    receipt = intent->data + sizeof(header);
    file = intent->data + offset;
    if (!read_loose_receipt( receipt, header.receipt_size, &view ) || !view.data ||
        (old->size && !read_loose_receipt( old->data, old->size, &previous )) ||
        header.had_receipt != !!previous.data ||
        header.previous_generation != (previous.header ? previous.header->generation : 0)) return STATUS_DATA_ERROR;
    if (header.had_receipt)
    {
        if (old->size != header.receipt_size || memcmp( receipt, old->data, old->size )) return STATUS_DATA_ERROR;
    }
    else if (header.operation != APPX_LOOSE_REGISTER || view.header->generation != header.previous_generation + 1)
        return STATUS_DATA_ERROR;

    if (!match_package_file_record_identity( file, header.file_size, &view.scope->drive, &view.scope->root ))
        return get_error();
    if (!(tree = mem_alloc( sizeof(*tree) ))) return STATUS_NO_MEMORY;
    *tree = (struct appx_file_recovery_tree){.file = file, .file_size = header.file_size};
    if (!(tree->target = memdup( view.data, view.data->size )))
    {
        free( tree );
        return STATUS_NO_MEMORY;
    }
    *out = tree;
    *tree_count = 1;
    return STATUS_SUCCESS;
}

/* The singleton has no trailing alignment. In a batch, every frame starts
 * at a DWORD boundary and the catalog record is followed by zero padding. */
static NTSTATUS read_appx_file_intent( struct save_branch_info *branch, struct appx_file_recovery_tree **out,
                                        unsigned int *tree_count )
{
    const struct appx_hive_record *intent = &branch->appx_record;
    struct appx_file_plan_cursor cursor = {.data = intent->data, .remaining = intent->size};
    struct appx_file_intent_header header;
    struct wine_appx_recovery_view view, previous;
    struct appx_file_recovery_tree *trees;
    unsigned int count, i, depth, entries_left = APPX_FILE_PLAN_MAX_ENTRIES;
    const void *file, *catalog_data;
    struct key *parent;
    NTSTATUS status;
    bool batch;

    if (appx_record_tag( intent, APPX_LOOSE_INTENT_TAG )) return read_appx_loose_intent( branch, out, tree_count );
    if (!intent->data || intent->size < sizeof(header) || intent->size > APPX_RECOVERY_MAX_BYTES)
        return STATUS_DATA_ERROR;
    memcpy( &header, intent->data, sizeof(header) );
    batch = header.version == APPX_FILE_BATCH_INTENT_VERSION;
    if (batch)
    {
        if (!read_appx_file_batch_header( &cursor, &count )) return STATUS_DATA_ERROR;
    }
    else
    {
        if (header.version != APPX_FILE_INTENT_VERSION || header.reserved) return STATUS_DATA_ERROR;
        cursor.data += sizeof(header);
        cursor.remaining -= sizeof(header);
        count = 1;
    }
    if (!(trees = mem_alloc( count * sizeof(*trees) ))) return STATUS_NO_MEMORY;
    memset( trees, 0, count * sizeof(*trees) );

    for (i = 0; i < count; ++i)
    {
        struct appx_file_intent_frame frame;
        struct registry_value_change catalog = {0};
        struct appx_file_recovery_tree *tree = &trees[i];

        status = STATUS_DATA_ERROR;
        if (batch)
        {
            if (!read_appx_file_batch_frame( &cursor, &frame, &file, &catalog_data )) goto failed;
        }
        else
        {
            frame = (struct appx_file_intent_frame){header.file_size, header.catalog_size};
            if (!frame.file_size || frame.file_size % 4 || frame.file_size > cursor.remaining ||
                frame.catalog_size != cursor.remaining - frame.file_size) goto failed;
            file = cursor.data;
            catalog_data = cursor.data + frame.file_size;
            cursor.remaining = 0;
        }
        tree->file = file;
        tree->file_size = frame.file_size;
        if (!wine_appx_recovery_decode( catalog_data, frame.catalog_size, &view ) || view.header.plan_size) goto failed;
        if (i && compare_registry_value_names( (struct unicode_str){previous.name, previous.header.name_size},
                                               (struct unicode_str){view.name, view.header.name_size} ) >= 0)
            goto failed;
        previous = view;
        if ((status = compare_appx_file_catalog( branch->key, &view, &catalog, &parent, &depth ))) goto failed;
        if ((status = get_appx_file_target( &view, &tree->target ))) goto failed;
        if (batch)
        {
            const WCHAR *path = wine_package_string( tree->target, tree->target->path );
            unsigned int entries_count, has_outside, access;
            struct appx_reopen_entry *entries;

            /* Validate the bound paths and complete file records even when
             * the caller only asked for one tree's reopen description. */
            if (!describe_package_file_record( tree->file, tree->file_size, path, wine_package_strlen( path ), 0,
                                               &entries_count, &has_outside, &access, &entries ))
            {
                status = get_error();
                goto failed;
            }
            if (entries_count > entries_left)
            {
                status = STATUS_DATA_ERROR;
                goto failed;
            }
            entries_left -= entries_count;
        }
    }
    if (cursor.remaining)
    {
        status = STATUS_DATA_ERROR;
        goto failed;
    }

    *out = trees;
    *tree_count = count;
    return STATUS_SUCCESS;

failed:
    release_appx_file_intent( trees, count );
    return status;
}

struct appx_file_recovery_bindings
{
    struct package_file_restore_binding *entries;
    unsigned int count;
};

static void release_appx_file_recovery_bindings( struct appx_file_recovery_bindings *bindings )
{
    unsigned int i;

    for (i = 0; i < bindings->count; ++i) free( (void *)bindings->entries[i].catalog_path );
    free( bindings->entries );
}

/* Check every catalog row and physical record before exposing any tree.
 * Rollback also keeps independently owned non-designated paths and anchors. */
static NTSTATUS read_appx_contained_file_intent( struct save_branch_info *branch,
                                                struct appx_file_recovery_tree **out, unsigned int *tree_count,
                                                struct appx_file_recovery_bindings *out_bindings )
{
    const struct appx_hive_record *intent = &branch->appx_record;
    struct appx_file_contained_intent_header header;
    struct appx_file_contained_view view;
    struct appx_file_plan_cursor cursor;
    struct appx_file_contained_tree frame;
    struct appx_file_contained_binding binding;
    struct wine_appx_recovery_view comparison, previous;
    struct appx_file_recovery_tree *trees = NULL;
    struct appx_file_recovery_bindings bindings = {0};
    struct { unsigned int offset, count; } *nodes = NULL;
    UINT16 *roots = NULL;
    unsigned char *directories = NULL;
    unsigned int i, depth, entries = 0;
    struct key *parent;
    NTSTATUS status = STATUS_NO_MEMORY;

    if (!appx_file_contained_read_header( intent->data, intent->size, &header )) return STATUS_DATA_ERROR;
    if (!(roots = mem_alloc( header.tree_count * sizeof(*roots) ))) goto done;
    status = STATUS_DATA_ERROR;
    if (!appx_file_contained_begin( intent->data, intent->size, APPX_FILE_CONTAINED_UNDO, roots,
                                    header.tree_count, &view )) goto done;
    status = STATUS_NO_MEMORY;
    if (!(trees = calloc( header.tree_count, sizeof(*trees) )) ||
        !(nodes = mem_alloc( header.tree_count * sizeof(*nodes) )) ||
        !(directories = mem_alloc( APPX_FILE_PLAN_MAX_ENTRIES ))) goto done;
    /* The framing check established exactly one designated row per tree. */
    if (out_bindings && header.retirement_count > header.tree_count &&
        !(bindings.entries = mem_alloc( (header.retirement_count - header.tree_count) *
                                         sizeof(*bindings.entries) ))) goto done;

    cursor = view.bindings;
    for (i = 0; i < header.retirement_count; ++i)
    {
        struct registry_value_change catalog = {0};
        struct wine_package_data *target;
        struct package_file_identity anchor;
        unsigned int tree_index;
        bool designated;

        status = STATUS_DATA_ERROR;
        if (!appx_file_contained_next_binding( &cursor, &binding ) ||
            !decode_appx_file_retirement( &binding, &comparison )) goto done;
        if (i && compare_registry_value_names( (struct unicode_str){previous.name, previous.header.name_size},
                                               (struct unicode_str){comparison.name, comparison.header.name_size} ) >= 0)
            goto done;
        previous = comparison;
        tree_index = binding.header.tree_index;
        designated = i == roots[tree_index];
        if (!designated)
        {
            C_ASSERT( sizeof(anchor) == APPX_FILE_CONTAINED_ANCHOR_SIZE );
            memcpy( &anchor, binding.anchor, sizeof(anchor) );
            if (!valid_package_file_drive_anchor( &anchor )) goto done;
        }
        if ((status = compare_appx_file_catalog( branch->key, &comparison, &catalog, &parent, &depth ))) goto done;
        if ((status = get_appx_file_target( &comparison, &target ))) goto done;
        if (designated) trees[tree_index].target = target;
        else
        {
            if (bindings.entries)
            {
                const WCHAR *path = wine_package_string( target, target->path );
                const size_t length = wine_package_strlen( path );
                WCHAR *copy = memdup( path, (length + 1) * sizeof(*path) );

                if (!copy)
                {
                    free( target );
                    status = STATUS_NO_MEMORY;
                    goto done;
                }
                bindings.entries[bindings.count++] = (struct package_file_restore_binding)
                    {copy, length, tree_index, binding.header.node_index, anchor};
            }
            free( target );
        }
    }

    for (i = 0; i < header.tree_count; ++i)
    {
        struct appx_file_recovery_tree *tree = &trees[i];
        const WCHAR *path = wine_package_string( tree->target, tree->target->path );

        status = STATUS_DATA_ERROR;
        if (!appx_file_contained_next_tree( &view.trees, &frame )) goto done;
        tree->file = frame.file;
        tree->file_size = frame.header.file_size;
        nodes[i].offset = entries;
        if (!inspect_contained_package_file_record( tree->file, tree->file_size, path, wine_package_strlen( path ),
                                                    directories + entries, APPX_FILE_PLAN_MAX_ENTRIES - entries,
                                                    &nodes[i].count ))
        {
            status = get_error();
            goto done;
        }
        entries += nodes[i].count;
    }

    /* Use the indexed directory bytes for all rows without re-reading a
     * physical record for each nested binding. */
    cursor = view.bindings;
    status = STATUS_DATA_ERROR;
    for (i = 0; i < header.retirement_count; ++i)
    {
        unsigned int tree_index, node_index;

        if (!appx_file_contained_next_binding( &cursor, &binding )) goto done;
        tree_index = binding.header.tree_index;
        node_index = binding.header.node_index;
        if (node_index >= nodes[tree_index].count || !directories[nodes[tree_index].offset + node_index])
            goto done;
    }

    *out = trees;
    *tree_count = header.tree_count;
    trees = NULL;
    if (out_bindings)
    {
        *out_bindings = bindings;
        bindings = (struct appx_file_recovery_bindings){0};
    }
    status = STATUS_SUCCESS;

done:
    release_appx_file_recovery_bindings( &bindings );
    if (trees) release_appx_file_intent( trees, header.tree_count );
    free( directories );
    free( nodes );
    free( roots );
    return status;
}

/* The same walk validates the entire wire framing before actor admission,
 * and later borrows each verified handle slice for the restore call. */
static bool read_appx_reopen_groups( const void *data, data_size_t size, unsigned int count,
                                    struct package_file_restore_parcel *parcels )
{
    unsigned int i, entries_left = APPX_FILE_PLAN_MAX_ENTRIES;
    const unsigned char *p = data;

    if (count > APPX_FILE_PLAN_MAX_ENTRIES) return false;
    for (i = 0; i < count; ++i)
    {
        struct appx_reopen_group group;
        data_size_t handles_size;

        if (size < sizeof(group)) return false;
        memcpy( &group, p, sizeof(group) );
        p += sizeof(group);
        size -= sizeof(group);
        if (!group.count || group.count > entries_left || group.count > size / sizeof(obj_handle_t)) return false;
        if (parcels)
        {
            parcels[i].outside = group.outside;
            parcels[i].handles = (const obj_handle_t *)p;
            parcels[i].count = group.count;
        }
        handles_size = group.count * sizeof(obj_handle_t);
        p += handles_size;
        size -= handles_size;
        entries_left -= group.count;
    }
    return !size;
}

static NTSTATUS rollback_appx_file_plan( struct save_branch_info *branch, const void *groups, data_size_t groups_size,
                                         unsigned int count, enum registry_publication *publication )
{
    const struct appx_hive_record *intent = &branch->appx_record;
    struct appx_hive_record clear = {.state = APPX_HIVE_ADOPTED};
    struct package_file_restore_parcel *parcels = NULL;
    struct appx_file_recovery_tree *trees;
    struct appx_file_recovery_bindings bindings = {0};
    bool contained;
    unsigned int tree_count, i;
    NTSTATUS status;

    *publication = REGISTRY_UNPUBLISHED;
    if (!branch->checked_admitted || branch->load_incomplete || intent->state != APPX_HIVE_ADOPTED)
        return STATUS_NOT_SUPPORTED;
    if (!intent->size)
    {
        if (count) return STATUS_TRANSACTIONAL_CONFLICT;
        /* This settles a previously visible final decision without
         * claiming any publication for this request. */
        if (!sync_registered_branch( branch ))
        {
            file_set_error();
            return get_error();
        }
        return STATUS_SUCCESS;
    }
    if (!count) return STATUS_INVALID_PARAMETER;
    contained = is_appx_contained_file_frame( intent->data, intent->size );
    if (contained) status = read_appx_contained_file_intent( branch, &trees, &tree_count, &bindings );
    else status = read_appx_file_intent( branch, &trees, &tree_count );
    if (status) return status;
    if (count != tree_count)
    {
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }
    if (!(parcels = mem_alloc( count * sizeof(*parcels) )))
    {
        status = STATUS_NO_MEMORY;
        goto done;
    }
    if (!read_appx_reopen_groups( groups, groups_size, count, parcels ))
    {
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }
    for (i = 0; i < count; ++i)
    {
        const struct wine_package_data *target = trees[i].target;

        parcels[i].record = trees[i].file;
        parcels[i].size = trees[i].file_size;
        parcels[i].catalog_path = wine_package_string( target, target->path );
        parcels[i].path_length = wine_package_strlen( parcels[i].catalog_path );
    }
    if (!sync_registered_branch( branch ))
    {
        file_set_error();
        status = get_error();
    }
    else if (!(contained ? restore_contained_package_file_trees( parcels, count, bindings.entries, bindings.count ) :
                           restore_package_file_trees( parcels, count ))) status = get_error();
    else if (appx_record_tag( intent, APPX_LOOSE_INTENT_TAG ))
        status = replace_appx_hive_records( branch, NULL, 0, &clear, NULL, NULL, NULL, publication );
    else status = publish_appx_hive_record( branch, NULL, 0, &clear, NULL, publication );

done:
    release_appx_file_recovery_bindings( &bindings );
    free( parcels );
    release_appx_file_intent( trees, tree_count );
    return status;
}

DECL_HANDLER(rollback_appx_file_transaction)
{
    enum registry_publication publication = REGISTRY_UNPUBLISHED;
    struct save_branch_info *branch;
    data_size_t size = get_req_data_size();
    NTSTATUS status;

    reply->cookie = APPX_REGISTRY_REPLY_COOKIE;
    reply->publication = APPX_REGISTRY_UNPUBLISHED;
    reply->state = 0;
    if (get_reply_max_size() || !read_appx_reopen_groups( get_req_data(), size, req->tree_count, NULL ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(branch = get_appx_file_branch( req->user ))) return;
    if (appx_record_tag( &branch->appx_record, APPX_REMOVE_INTENT_TAG ))
        status = size || req->tree_count ? STATUS_INVALID_PARAMETER : recover_appx_remove( branch );
    else status = rollback_appx_file_plan( branch, get_req_data(), size, req->tree_count, &publication );
    appx_file_reply_state( branch, publication, &reply->publication, &reply->state );
    set_error( status );
}

static NTSTATUS describe_appx_file_plan( struct save_branch_info *branch, unsigned int tree_index, obj_handle_t root,
                                         struct describe_appx_file_transaction_reply *reply )
{
    const struct wine_package_data *target;
    struct appx_file_recovery_tree *trees, *tree;
    struct appx_reopen_entry *entries;
    const WCHAR *path;
    unsigned char *data;
    data_size_t path_size, entries_offset, size;
    unsigned int tree_count, count, has_outside, root_access, access = KEY_QUERY_VALUE;
    struct key *legacy, *catalog;
    size_t path_length;
    NTSTATUS status;
    unsigned int depth;
    int index;

    if (branch->sync_pending) reply->state |= APPX_REGISTRY_NEEDS_SYNC;
    if (!branch->checked_admitted || branch->load_incomplete) return STATUS_NOT_SUPPORTED;
    if (branch->appx_record.state == APPX_HIVE_LEGACY)
    {
        if ((status = find_appx_child( branch->key, appx_recovery_key_name, &legacy ))) return status;
        if (legacy && !check_object_access( NULL, &legacy->obj, &access )) return get_error();
        if ((status = open_appx_catalog( branch->key, &catalog, &depth ))) return status;
        if (legacy && find_value( legacy, appx_prepared, &index ))
        {
            reply->state |= APPX_REGISTRY_HAS_INTENT;
            return STATUS_RETRY;
        }
        return branch->sync_pending ? STATUS_RETRY : STATUS_SUCCESS;
    }
    if (branch->appx_record.state != APPX_HIVE_ADOPTED) return STATUS_NOT_SUPPORTED;
    if (!branch->appx_record.size) return open_appx_catalog( branch->key, &catalog, &depth );

    if (appx_record_tag( &branch->appx_record, APPX_REMOVE_INTENT_TAG ))
    {
        if (root || tree_index) return STATUS_INVALID_PARAMETER;
        reply->state |= APPX_REGISTRY_SERVER_RECOVERY;
        return STATUS_SUCCESS;
    }
    reply->state |= APPX_REGISTRY_HAS_INTENT;
    if (is_appx_contained_file_frame( branch->appx_record.data, branch->appx_record.size ))
        status = read_appx_contained_file_intent( branch, &trees, &tree_count, NULL );
    else
        status = read_appx_file_intent( branch, &trees, &tree_count );
    if (status) return status;
    if (tree_index >= tree_count)
    {
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }
    tree = &trees[tree_index];
    target = tree->target;
    path = wine_package_string( target, target->path );
    path_length = wine_package_strlen( path );
    if (!describe_package_file_record( tree->file, tree->file_size, path, path_length, root, &count, &has_outside,
                                       &root_access, &entries ))
        status = get_error();
    else
    {
        /* File-side validation has bounded the DOS root length. */
        path_size = path_length * sizeof(WCHAR);
        entries_offset = (path_size + 3) & ~3u;
        size = entries ? entries_offset + count * sizeof(*entries) : path_size;
        if (size > get_reply_max_size()) status = STATUS_BUFFER_TOO_SMALL;
        else if (!(data = set_reply_data_size( size ))) status = STATUS_NO_MEMORY;
        else
        {
            memcpy( data, path, path_size );
            if (entries)
            {
                memset( data + path_size, 0, entries_offset - path_size );
                memcpy( data + entries_offset, entries, count * sizeof(*entries) );
            }
            reply->tree_count = tree_count;
            reply->count = count;
            reply->has_outside = has_outside;
            reply->path_size = path_size;
            reply->root_access = root_access;
        }
        free( entries );
    }
done:
    release_appx_file_intent( trees, tree_count );
    return status;
}

DECL_HANDLER(describe_appx_file_transaction)
{
    struct save_branch_info *branch;

    reply->cookie = APPX_REGISTRY_REPLY_COOKIE;
    reply->state = reply->tree_count = reply->count = reply->has_outside = 0;
    reply->path_size = reply->root_access = 0;
    if (get_req_data_size())
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(branch = get_appx_file_branch( req->user ))) return;
    set_error( describe_appx_file_plan( branch, req->tree_index, req->root, reply ) );
}
