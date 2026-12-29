/*
 * Server-side file management
 *
 * Copyright (C) 1998 Alexandre Julliard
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
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__) && defined(HAVE_SYS_SYSCALL_H)
#include <sys/syscall.h>
#endif
#if defined(__linux__) && defined(HAVE_SYS_VFS_H)
#include <sys/vfs.h>
#endif
#if defined(__linux__) && defined(HAVE_SYS_XATTR_H)
#include <sys/xattr.h>
#endif
#ifdef HAVE_UTIME_H
#include <utime.h>
#endif
#include <poll.h>

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"
#include "wine/appx_file_plan.h"
#include "wine/confined_file.h"
#include "wine/openat2.h"

#include "file.h"
#include "handle.h"
#include "thread.h"
#include "request.h"
#include "process.h"
#include "security.h"

static const WCHAR file_name[] = {'F','i','l','e'};

#define XATTR_SECURITY_DESCRIPTOR XATTR_USER_PREFIX "WINESECURITY"
#define FILE_SD_MODE_MASK (S_IRWXU | S_IRWXG | S_IRWXO)

static const unsigned char file_sd_xattr_magic[8] =
{
    'W', 'I', 'N', 'E', 'S', 'D', 1,
#ifdef WORDS_BIGENDIAN
    2
#else
    1
#endif
};

#define FILE_SD_XATTR_HEADER_SIZE (sizeof(file_sd_xattr_magic) + 3 * sizeof(unsigned int))
C_ASSERT( FILE_SD_XATTR_HEADER_SIZE % _Alignof(struct security_descriptor) == 0 );

struct type_descr file_type =
{
    { file_name, sizeof(file_name) },   /* name */
    FILE_ALL_ACCESS,                    /* valid_access */
    {                                   /* mapping */
        FILE_GENERIC_READ,
        FILE_GENERIC_WRITE,
        FILE_GENERIC_EXECUTE,
        FILE_ALL_ACCESS
    },
};

struct file
{
    struct object       obj;            /* object header */
    struct fd          *fd;             /* file descriptor for this file */
    unsigned int        access;         /* file access (FILE_READ_DATA etc.) */
    mode_t              mode;           /* file stat.st_mode */
    uid_t               uid;            /* file stat.st_uid */
    struct list         kernel_object;  /* list of kernel object pointers */
};

static void file_dump( struct object *obj, int verbose );
static struct fd *file_get_fd( struct object *obj );
static struct security_descriptor *file_get_sd( struct object *obj );
static int file_set_sd( struct object *obj, const struct security_descriptor *sd, unsigned int set_info );
static struct object *file_lookup_name( struct object *obj, struct unicode_str *name,
                                      unsigned int attr, struct object *root );
static struct object *file_open_file( struct object *obj, unsigned int access,
                                      unsigned int sharing, unsigned int options,
                                      struct file_open_access *granted );
static struct list *file_get_kernel_obj_list( struct object *obj );
static void file_destroy( struct object *obj );

static enum server_fd_type file_get_fd_type( struct fd *fd );

static const struct object_ops file_ops =
{
    .size                = sizeof(struct file),
    .type                = &file_type,
    .dump                = file_dump,
    .get_fd              = file_get_fd,
    .get_sync            = default_fd_get_sync,
    .get_sd              = file_get_sd,
    .set_sd              = file_set_sd,
    .get_full_name       = default_fd_get_full_name,
    .lookup_name         = file_lookup_name,
    .open_file           = file_open_file,
    .get_kernel_obj_list = file_get_kernel_obj_list,
    .destroy             = file_destroy,
};

static const struct fd_ops file_fd_ops =
{
    .get_fd_type   = file_get_fd_type,
    .get_file_info = default_fd_get_file_info,
    .set_file_info = default_fd_set_file_info,
    .ioctl         = default_fd_ioctl,
    .queue_async   = default_fd_queue_async,
};

/* create a file from a file descriptor */
/* if the function fails the fd is closed */
struct file *create_file_for_fd( int fd, unsigned int access, unsigned int sharing )
{
    struct file *file;
    struct stat st;

    if (fstat( fd, &st ) == -1)
    {
        file_set_error();
        close( fd );
        return NULL;
    }

    if (!(file = alloc_object( &file_ops )))
    {
        close( fd );
        return NULL;
    }

    file->mode = st.st_mode;
    file->access = default_map_access( &file->obj, access );
    list_init( &file->kernel_object );
    if (!(file->fd = create_anonymous_fd( &file_fd_ops, fd, &file->obj,
                                          FILE_SYNCHRONOUS_IO_NONALERT )))
    {
        release_object( file );
        return NULL;
    }
    allow_fd_caching( file->fd );
    return file;
}

/* create a file by duplicating an fd object */
struct file *create_file_for_fd_obj( struct fd *fd, unsigned int access, unsigned int sharing )
{
    struct file *file;
    struct stat st;

    if (fstat( get_unix_fd(fd), &st ) == -1)
    {
        file_set_error();
        return NULL;
    }

    if ((file = alloc_object( &file_ops )))
    {
        file->mode = st.st_mode;
        file->access = default_map_access( &file->obj, access );
        list_init( &file->kernel_object );
        if (!(file->fd = dup_fd_object( fd, access, sharing, FILE_SYNCHRONOUS_IO_NONALERT )))
        {
            release_object( file );
            return NULL;
        }
        set_fd_user( file->fd, &file_fd_ops, &file->obj );
    }
    return file;
}

static struct object *create_file_obj( struct fd *fd, unsigned int access, mode_t mode )
{
    struct file *file = alloc_object( &file_ops );

    if (!file) return NULL;
    file->access  = access;
    file->mode    = mode;
    file->uid     = ~(uid_t)0;
    file->fd      = fd;
    list_init( &file->kernel_object );
    grab_object( fd );
    set_fd_user( fd, &file_fd_ops, &file->obj );
    return &file->obj;
}

int is_file_executable( const char *name )
{
    int len = strlen( name );
    return len >= 4 && (!strcasecmp( name + len - 4, ".exe") || !strcasecmp( name + len - 4, ".com" ));
}

static struct object *create_file( struct fd *root, const char *nameptr, data_size_t len,
                                   struct unicode_str nt_name, unsigned int access,
                                   unsigned int sharing, unsigned int disposition,
                                   unsigned int options, unsigned int attrs,
                                   const struct security_descriptor *sd, struct file_open_access *granted )
{
    struct object *obj = NULL;
    struct security_descriptor *file_sd = NULL;
    struct fd *fd;
    char *name;
    mode_t mode;
    unsigned int requested = map_access( access, &file_type.mapping );

    if (!len || ((nameptr[0] == '/') ^ !root) || (nt_name.len && ((nt_name.str[0] == '\\') ^ !root)))
    {
        set_error( STATUS_OBJECT_PATH_SYNTAX_BAD );
        return NULL;
    }
    if (!(name = mem_alloc( len + 1 ))) return NULL;
    memcpy( name, nameptr, len );
    name[len] = 0;

    if (options & FILE_DIRECTORY_FILE)
        mode = (attrs & FILE_ATTRIBUTE_READONLY) ? 0555 : 0777;
    else
        mode = (attrs & FILE_ATTRIBUTE_READONLY) ? 0444 : 0666;

    if (is_file_executable( name ))
    {
        if (mode & S_IRUSR)
            mode |= S_IXUSR;
        if (mode & S_IRGRP)
            mode |= S_IXGRP;
        if (mode & S_IROTH)
            mode |= S_IXOTH;
    }

    access = requested;
    fd = open_fd( root, name, nt_name, &mode, access, sharing, disposition, options, sd, &file_sd, granted );
    if (!fd) goto done;
    if (granted->checked)
    {
        if (!(requested & MAXIMUM_ALLOWED)) granted->access &= requested;
        access = granted->access;
        restrict_fd_access( fd, access );
    }

    if (S_ISDIR(mode))
        obj = create_dir_obj( fd, access, mode );
    else if (S_ISCHR(mode) && is_serial_fd( fd ))
        obj = create_serial( fd );
    else
        obj = create_file_obj( fd, access, mode );

    if (obj) obj->sd = file_sd;
    else free( file_sd );
    release_object( fd );

done:
    free( name );
    return obj;
}

static void file_dump( struct object *obj, int verbose )
{
    struct file *file = (struct file *)obj;
    assert( obj->ops == &file_ops );
    fprintf( stderr, "File fd=%p\n", file->fd );
}

static enum server_fd_type file_get_fd_type( struct fd *fd )
{
    struct file *file = get_fd_user( fd );

    if (S_ISREG(file->mode) || S_ISBLK(file->mode)) return FD_TYPE_FILE;
    if (S_ISDIR(file->mode)) return FD_TYPE_DIR;
    return FD_TYPE_CHAR;
}

static struct fd *file_get_fd( struct object *obj )
{
    struct file *file = (struct file *)obj;
    assert( obj->ops == &file_ops );
    return (struct fd *)grab_object( file->fd );
}

struct security_descriptor *mode_to_sd( mode_t mode, const struct sid *user, const struct sid *group )
{
    struct security_descriptor *sd;
    unsigned char flags;
    size_t dacl_size;
    struct ace *ace;
    struct acl *dacl;
    char *ptr;

    dacl_size = sizeof(*dacl) + sizeof(*ace) + sid_len( &local_system_sid );
    if (mode & S_IRWXU) dacl_size += sizeof(*ace) + sid_len( user );
    if ((!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH))) ||
        (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH))) ||
        (!(mode & S_IXUSR) && (mode & (S_IXGRP|S_IXOTH))))
        dacl_size += sizeof(*ace) + sid_len( user );
    if (mode & S_IRWXO) dacl_size += sizeof(*ace) + sid_len( &world_sid );

    sd = mem_alloc( sizeof(*sd) + sid_len( user ) + sid_len( group ) + dacl_size );
    if (!sd) return sd;

    sd->control = SE_DACL_PRESENT;
    sd->owner_len = sid_len( user );
    sd->group_len = sid_len( group );
    sd->sacl_len = 0;
    sd->dacl_len = dacl_size;

    ptr = mem_append( sd + 1, user, sd->owner_len );
    ptr = mem_append( ptr, group, sd->group_len );

    dacl = (struct acl *)ptr;
    dacl->revision = ACL_REVISION;
    dacl->pad1     = 0;
    dacl->size     = dacl_size;
    dacl->count    = 1;
    dacl->pad2     = 0;
    if (mode & S_IRWXU) dacl->count++;
    if ((!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH))) ||
        (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH))) ||
        (!(mode & S_IXUSR) && (mode & (S_IXGRP|S_IXOTH))))
        dacl->count++;
    if (mode & S_IRWXO) dacl->count++;

    flags = (mode & S_IFDIR) ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0;

    /* always give FILE_ALL_ACCESS for Local System */
    ace = set_ace( (struct ace *)(dacl + 1), &local_system_sid,
                   ACCESS_ALLOWED_ACE_TYPE, flags, FILE_ALL_ACCESS );

    if (mode & S_IRWXU)
    {
        /* appropriate access rights for the user */
        ace = set_ace( ace_next( ace ), user, ACCESS_ALLOWED_ACE_TYPE, flags, WRITE_DAC | WRITE_OWNER );
        if (mode & S_IRUSR) ace->mask |= FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        if (mode & S_IWUSR) ace->mask |= FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD;
    }
    if ((!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH))) ||
        (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH))) ||
        (!(mode & S_IXUSR) && (mode & (S_IXGRP|S_IXOTH))))
    {
        /* deny just in case the user is a member of the group */
        ace = set_ace( ace_next( ace ), user, ACCESS_DENIED_ACE_TYPE, flags, 0 );
        if (!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH)))
            ace->mask |= FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        if (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH)))
            ace->mask |= FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD;
        ace->mask &= ~STANDARD_RIGHTS_ALL; /* never deny standard rights */
    }
    if (mode & S_IRWXO)
    {
        /* appropriate access rights for Everyone */
        ace = set_ace( ace_next( ace ), &world_sid, ACCESS_ALLOWED_ACE_TYPE, flags, 0 );
        if (mode & S_IROTH) ace->mask |= FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        if (mode & S_IWOTH) ace->mask |= FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD;
    }

    return sd;
}

static int is_missing_file_sd_xattr( int err )
{
#ifdef ENODATA
    if (err == ENODATA) return 1;
#endif
#ifdef ENOATTR
    if (err == ENOATTR) return 1;
#endif
#ifdef ENOTSUP
    if (err == ENOTSUP) return 1;
#endif
#ifdef EOPNOTSUPP
    if (err == EOPNOTSUPP) return 1;
#endif
    return err == ENOSYS;
}

static void file_set_xattr_error(void)
{
    switch (errno)
    {
#ifdef E2BIG
    case E2BIG:      set_error( STATUS_EA_TOO_LARGE ); break;
#endif
#ifdef EDQUOT
    case EDQUOT:     set_error( STATUS_QUOTA_EXCEEDED ); break;
#endif
#ifdef EOPNOTSUPP
    case EOPNOTSUPP: set_error( STATUS_NOT_SUPPORTED ); break;
#endif
#if defined(ENOTSUP) && (!defined(EOPNOTSUPP) || ENOTSUP != EOPNOTSUPP)
    case ENOTSUP:    set_error( STATUS_NOT_SUPPORTED ); break;
#endif
    case ENOSYS:     set_error( STATUS_NOT_IMPLEMENTED ); break;
    default:         file_set_error(); break;
    }
}

#define PACKAGE_FILE_XATTR_MAX  (64u * 1024u) /* Linux VFS XATTR_SIZE_MAX */

struct package_file_image
{
    struct stat stat;
    struct package_file_identity identity;
    int mount_id; /* live traversal check only; this number can change across reopen */
    bool xattr_present;
    size_t xattr_size;
    unsigned char *xattr;
};

#define PACKAGE_BTRFS_MAGIC  0x9123683e
#define BTRFS_FID_TYPE       0x4d /* FILEID_BTRFS_WITHOUT_PARENT */
#define BTRFS_FID_SIZE       20   /* object id, subvolume id and generation */
#define PACKAGE_EXT4_MAGIC   0xef53
#define EXT4_FID_TYPE        1    /* FILEID_INO32_GEN */
#define EXT4_FID_SIZE        8    /* inode number and generation */

static bool package_file_handle_format( unsigned int fs_type, int *type, unsigned int *size )
{
    switch (fs_type)
    {
    case PACKAGE_BTRFS_MAGIC:
        *type = BTRFS_FID_TYPE;
        *size = BTRFS_FID_SIZE;
        return true;
    case PACKAGE_EXT4_MAGIC:
        *type = EXT4_FID_TYPE;
        *size = EXT4_FID_SIZE;
        return true;
    default:
        return false;
    }
}

bool valid_package_file_drive_anchor( const struct package_file_identity *anchor )
{
    unsigned int i, size;
    int type;

    if (!package_file_handle_format( anchor->fs_type, &type, &size ) ||
        anchor->handle_type != (unsigned int)type || anchor->handle_size != size) return false;
    for (i = size; i < sizeof(anchor->handle); ++i)
        if (anchor->handle[i]) return false;
    return true;
}

#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
#ifndef AT_HANDLE_FID
#define AT_HANDLE_FID 0x200
#endif
static bool capture_package_file_identity( int fd, struct package_file_image *image )
{
    struct
    {
        unsigned int handle_bytes;
        int handle_type;
        unsigned char bytes[PACKAGE_FILE_HANDLE_MAX];
    } handle = { .handle_bytes = sizeof(handle.bytes) };
    struct statfs fs;
    unsigned int expected_size;
    int expected_type, ret;

    C_ASSERT( sizeof(fs.f_fsid) == sizeof(image->identity.fsid) );

    if (fstatfs( fd, &fs ) == -1)
    {
        file_set_error();
        return false;
    }
    if (!package_file_handle_format( fs.f_type, &expected_type, &expected_size ))
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }
    do ret = syscall( SYS_name_to_handle_at, fd, "", &handle, &image->mount_id, AT_EMPTY_PATH | AT_HANDLE_FID );
    while (ret == -1 && errno == EINTR);
    if (ret == -1)
    {
        switch (errno)
        {
        case EINVAL:
        case ENOSYS:
        case EOPNOTSUPP:
        case EOVERFLOW:
            set_error( STATUS_NOT_SUPPORTED );
            break;
        default:
            file_set_error();
            break;
        }
        return false;
    }
    if (handle.handle_type != expected_type || handle.handle_bytes != expected_size || image->mount_id <= 0)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }

    image->identity.fs_type = fs.f_type;
    memcpy( image->identity.fsid, &fs.f_fsid, sizeof(image->identity.fsid) );
    image->identity.handle_type = handle.handle_type;
    image->identity.handle_size = handle.handle_bytes;
    memcpy( image->identity.handle, handle.bytes, handle.handle_bytes );
    memset( image->identity.handle + handle.handle_bytes, 0, sizeof(image->identity.handle) - handle.handle_bytes );
    return true;
}

/* Unlike the generic descriptor lookup, unsupported storage is not absence. */
static ssize_t query_package_xattr( int fd, const char *name, void *buffer, size_t size )
{
    ssize_t ret;

    do ret = get_fd_xattr( fd, name, buffer, size );
    while (ret == -1 && errno == EINTR);
    return ret;
}

static bool capture_package_file_xattr( int fd, struct package_file_image *image )
{
    ssize_t size, ret;

    if (query_package_xattr( fd, XATTR_REPARSE, NULL, 0 ) >= 0)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }
    if (errno != ENODATA) goto xattr_error;

    size = query_package_xattr( fd, XATTR_SECURITY_DESCRIPTOR, NULL, 0 );
    if (size < 0)
    {
        if (errno == ENODATA) return true;
        goto xattr_error;
    }
    if (size > PACKAGE_FILE_XATTR_MAX)
    {
        set_error( STATUS_EA_TOO_LARGE );
        return false;
    }

    image->xattr_present = true;
    image->xattr_size = size;
    if (size && !(image->xattr = mem_alloc( size ))) return false;
    ret = query_package_xattr( fd, XATTR_SECURITY_DESCRIPTOR, image->xattr, size );
    if (ret == size) return true;
    if (ret < 0 && errno != ENODATA && errno != ERANGE) goto xattr_error;
    set_error( STATUS_FILE_LOCK_CONFLICT );
    return false;

xattr_error:
    file_set_xattr_error();
    return false;
}

static bool package_file_unchanged( const struct stat *before, const struct stat *after )
{
    return before->st_dev == after->st_dev && before->st_ino == after->st_ino &&
           before->st_mode == after->st_mode && before->st_uid == after->st_uid &&
           before->st_gid == after->st_gid && before->st_nlink == after->st_nlink &&
           before->st_size == after->st_size && before->st_ctim.tv_sec == after->st_ctim.tv_sec &&
           before->st_ctim.tv_nsec == after->st_ctim.tv_nsec &&
           before->st_mtim.tv_sec == after->st_mtim.tv_sec && before->st_mtim.tv_nsec == after->st_mtim.tv_nsec;
}
#endif

/* The caller retains and authorizes the fd, checks its relationship to the
 * package root, and frees the returned xattr bytes after a successful capture.
 * Leave the result untouched on failure. Do not interpret the stored bytes as
 * a descriptor here; even a stale or empty xattr differs from absence. */
static bool capture_package_file_image( int fd, struct package_file_image *out )
{
#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
    struct package_file_image image = {0};
    struct stat after;

    if (fstat( fd, &image.stat ) == -1)
    {
        file_set_error();
        return false;
    }
    if ((!S_ISREG(image.stat.st_mode) && !S_ISDIR(image.stat.st_mode)) ||
        !image.stat.st_nlink || (S_ISREG(image.stat.st_mode) && image.stat.st_nlink != 1))
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }
    if (!capture_package_file_identity( fd, &image ) || !capture_package_file_xattr( fd, &image )) goto failed;
    if (fstat( fd, &after ) == -1)
    {
        file_set_error();
        goto failed;
    }
    if (!package_file_unchanged( &image.stat, &after ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto failed;
    }
    *out = image;
    return true;

failed:
    free( image.xattr );
#else
    set_error( STATUS_NOT_SUPPORTED );
#endif
    return false;
}

static size_t security_descriptor_size( const struct security_descriptor *sd )
{
    return sizeof(*sd) + sd->owner_len + sd->group_len + sd->sacl_len + sd->dacl_len;
}

/* A valid image may be stale after a host chmod or ownership change. */
static int unpack_file_sd_xattr( const unsigned char *buffer, size_t size, mode_t mode, uid_t uid,
                                 const struct security_descriptor **ret )
{
    const size_t header_size = FILE_SD_XATTR_HEADER_SIZE;
    const struct security_descriptor *sd;
    unsigned int stored_mode, uid_low, uid_high, status;
    unsigned long long stored_uid;

    *ret = NULL;
    if (size < header_size + sizeof(*sd))
    {
        set_error( STATUS_INVALID_SECURITY_DESCR );
        return -1;
    }
    if (memcmp( buffer, file_sd_xattr_magic, sizeof(file_sd_xattr_magic) ))
    {
        set_error( STATUS_REVISION_MISMATCH );
        return -1;
    }
    memcpy( &stored_mode, buffer + sizeof(file_sd_xattr_magic), sizeof(stored_mode) );
    memcpy( &uid_low, buffer + sizeof(file_sd_xattr_magic) + sizeof(stored_mode), sizeof(uid_low) );
    memcpy( &uid_high, buffer + sizeof(file_sd_xattr_magic) + sizeof(stored_mode) + sizeof(uid_low),
            sizeof(uid_high) );
    stored_uid = uid_low | ((unsigned long long)uid_high << 32);
    if (stored_mode & ~FILE_SD_MODE_MASK)
    {
        set_error( STATUS_INVALID_SECURITY_DESCR );
        return -1;
    }
    if (stored_mode != ((unsigned int)mode & FILE_SD_MODE_MASK) || stored_uid != (unsigned long long)uid) return 0;

    sd = (const struct security_descriptor *)(buffer + header_size);
    size -= header_size;
    if ((status = sd_get_validation_status( sd, size )))
    {
        set_error( status );
        return -1;
    }
    if (security_descriptor_size( sd ) != size)
    {
        set_error( STATUS_INVALID_SECURITY_DESCR );
        return -1;
    }
    *ret = sd;
    return 1;
}

/* Return 1 for a descriptor, 0 when the filesystem has none, and -1 on error. */
static int read_file_sd_xattr( int unix_fd, mode_t mode, uid_t uid,
                               struct security_descriptor **ret )
{
    const struct security_descriptor *sd;
    unsigned char *buffer;
    ssize_t size, read_size;
    unsigned int attempt;
    int result;

    *ret = NULL;
    for (attempt = 0; attempt < 3; attempt++)
    {
        if ((size = get_fd_xattr( unix_fd, XATTR_SECURITY_DESCRIPTOR, NULL, 0 )) < 0)
        {
            if (is_missing_file_sd_xattr( errno )) return 0;
            file_set_error();
            return -1;
        }
        if ((size_t)size < FILE_SD_XATTR_HEADER_SIZE + sizeof(struct security_descriptor))
        {
            set_error( STATUS_INVALID_SECURITY_DESCR );
            return -1;
        }
        if (!(buffer = mem_alloc( size ))) return -1;

        if ((read_size = get_fd_xattr( unix_fd, XATTR_SECURITY_DESCRIPTOR, buffer, size )) < 0)
        {
            int err = errno;
            free( buffer );
            if (err == ERANGE) continue;
            if (is_missing_file_sd_xattr( err )) return 0;
            errno = err;
            file_set_error();
            return -1;
        }
        result = unpack_file_sd_xattr( buffer, read_size, mode, uid, &sd );
        if (result > 0) *ret = memmove( buffer, sd, read_size - FILE_SD_XATTR_HEADER_SIZE );
        else free( buffer );
        return result;
    }
    set_error( STATUS_FILE_LOCK_CONFLICT );
    return -1;
}

static unsigned char *pack_file_sd_xattr( const struct security_descriptor *sd, mode_t mode,
                                          uid_t uid, size_t *size )
{
    const size_t header_size = FILE_SD_XATTR_HEADER_SIZE;
    unsigned int stored_mode = mode & FILE_SD_MODE_MASK;
    unsigned int uid_low = (unsigned long long)uid;
    unsigned int uid_high = (unsigned long long)uid >> 32;
    unsigned char *buffer;

    *size = header_size + security_descriptor_size( sd );
    if (!(buffer = mem_alloc( *size ))) return NULL;
    memcpy( buffer, file_sd_xattr_magic, sizeof(file_sd_xattr_magic) );
    memcpy( buffer + sizeof(file_sd_xattr_magic), &stored_mode, sizeof(stored_mode) );
    memcpy( buffer + sizeof(file_sd_xattr_magic) + sizeof(stored_mode), &uid_low, sizeof(uid_low) );
    memcpy( buffer + sizeof(file_sd_xattr_magic) + sizeof(stored_mode) + sizeof(uid_low), &uid_high,
            sizeof(uid_high) );
    memcpy( buffer + header_size, sd, *size - header_size );
    return buffer;
}

static void set_file_sd_xattr_identity( unsigned char *buffer, mode_t mode, uid_t uid )
{
    unsigned int stored_mode = mode & FILE_SD_MODE_MASK;
    unsigned int uid_low = (unsigned long long)uid, uid_high = (unsigned long long)uid >> 32;

    buffer += sizeof(file_sd_xattr_magic);
    memcpy( buffer, &stored_mode, sizeof(stored_mode) );
    memcpy( buffer + sizeof(stored_mode), &uid_low, sizeof(uid_low) );
    memcpy( buffer + sizeof(stored_mode) + sizeof(uid_low), &uid_high, sizeof(uid_high) );
}

/* Windows WRITE_DAC does not imply FILE_WRITE_DATA. A Unix owner can still
 * update security on a read-only file, but user xattrs need write permission. */
static int write_file_sd_xattr( int unix_fd, const void *data, size_t size,
                                mode_t mode, uid_t uid )
{
    int ret, err, chmod_done = !(mode & S_IWUSR) && uid == geteuid();

    if (chmod_done && fchmod( unix_fd, mode | S_IWUSR ) == -1)
    {
        file_set_error();
        return 0;
    }
    ret = set_fd_xattr( unix_fd, XATTR_SECURITY_DESCRIPTOR, data, size );
    err = errno;
    if (chmod_done && fchmod( unix_fd, mode ) == -1)
    {
        file_set_error();
        return 0;
    }
    if (ret < 0)
    {
        errno = err;
        file_set_xattr_error();
        return 0;
    }
    return 1;
}

static struct security_descriptor *read_file_security_descriptor( int unix_fd,
                                                                  mode_t *mode, uid_t *uid )
{
    struct stat st, new_st;
    struct security_descriptor *sd;
    unsigned int attempt;
    int ret = 0;

    for (attempt = 0; attempt < 3; attempt++)
    {
        if (fstat( unix_fd, &st ) == -1)
        {
            file_set_error();
            return NULL;
        }

        ret = read_file_sd_xattr( unix_fd, st.st_mode, st.st_uid, &sd );
        if (ret < 0) return NULL;
        if (fstat( unix_fd, &new_st ) == -1)
        {
            free( sd );
            file_set_error();
            return NULL;
        }
        if (((st.st_mode ^ new_st.st_mode) & FILE_SD_MODE_MASK) || st.st_uid != new_st.st_uid)
        {
            free( sd );
            continue;
        }
        if (!ret)
            sd = mode_to_sd( new_st.st_mode, security_unix_uid_to_sid( new_st.st_uid ),
                             token_get_primary_group( current->process->token ));
        if (!sd) return NULL;

        *mode = new_st.st_mode;
        *uid = new_st.st_uid;
        return sd;
    }
    set_error( STATUS_FILE_LOCK_CONFLICT );
    return NULL;
}

struct security_descriptor *get_file_security_descriptor( struct object *obj, int unix_fd,
                                                          mode_t *cached_mode, uid_t *cached_uid )
{
    struct security_descriptor *sd;

    if (unix_fd == -1) return obj->sd;
    if ((sd = read_file_security_descriptor( unix_fd, cached_mode, cached_uid )))
    {
        free( obj->sd );
        obj->sd = sd;
    }
    return obj->sd;
}

static void copy_file_acl( struct acl *dest, const struct acl *source, data_size_t size,
                           unsigned int set_flags, unsigned int clear_flags )
{
    struct ace *ace;
    unsigned int i;

    memcpy( dest, source, size );
    dest->size = size;
    for (i = 0, ace = ace_first( dest ); i < dest->count; i++, ace = ace_next( ace ))
    {
        ace->flags = (ace->flags & ~clear_flags) | set_flags;
        if (!(ace->flags & INHERIT_ONLY_ACE)) ace->mask = map_access( ace->mask, &file_type.mapping );
    }
}

int prepare_file_creation_security( int parent_fd, int directory, unsigned int access,
                                    const struct security_descriptor *creator,
                                    struct file_creation_security *security )
{
    static const struct security_descriptor empty;
    struct token *token = thread_get_impersonation_token( current );
    struct security_descriptor *parent = NULL, *sd = NULL;
    const struct acl *parent_acl, *creator_acl, *dacl, *sacl;
    const struct sid *owner, *group;
    struct acl *inherited = NULL, *inherited_sacl = NULL;
    const struct ace *ace;
    char *ptr;
    unsigned int ret, status, granted, control, i;
    data_size_t sacl_size, dacl_size;
    mode_t mode;
    uid_t uid;
    int present, explicit_dacl, explicit_sacl, defaulted_sacl;

    memset( security, 0, sizeof(*security) );
    if (!creator) creator = &empty;
    if (!(parent = read_file_security_descriptor( parent_fd, &mode, &uid ))) return 0;
    ret = token_access_check( token, parent, directory ? FILE_ADD_SUBDIRECTORY : FILE_ADD_FILE,
                              NULL, NULL, &file_type.mapping, &granted, &status );
    if (ret || status)
    {
        set_error( ret ? ret : status );
        goto done;
    }
    if (((access & ACCESS_SYSTEM_SECURITY) || (creator->control & (SE_SACL_PRESENT | SE_SACL_PROTECTED))) &&
        !thread_single_check_privilege( current, SeSecurityPrivilege ))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        goto done;
    }
    owner = sd_get_owner( creator );
    group = sd_get_group( creator );
    if (owner && !token_is_valid_owner( token, owner ) &&
        !thread_single_check_privilege( current, SeRestorePrivilege ))
    {
        set_error( STATUS_INVALID_OWNER );
        goto done;
    }
    if (!owner) owner = token_get_owner( token );
    if (!group) group = token_get_primary_group( token );
    if (!owner || !group)
    {
        set_error( STATUS_INVALID_SECURITY_DESCR );
        goto done;
    }
    parent_acl = sd_get_dacl( parent, &present );
    creator_acl = sd_get_dacl( creator, &explicit_dacl );
    control = creator->control & ~(SE_OWNER_DEFAULTED | SE_GROUP_DEFAULTED | SE_SACL_AUTO_INHERITED);
    if (!(control & SE_DACL_PROTECTED) && (!explicit_dacl || (control & SE_DACL_DEFAULTED)))
    {
        status = inherit_dacl( parent_acl, parent->dacl_len, directory, owner, group, &file_type.mapping, &inherited );
        if (status)
        {
            set_error( status );
            goto done;
        }
    }
    if (explicit_dacl && !(control & SE_DACL_DEFAULTED))
    {
        /* Explicit creator entries are stored as supplied. Legacy conversion
         * and inferred protection belong to the Win32 query view. */
        dacl = creator_acl;
        control &= ~SE_DACL_AUTO_INHERITED;
    }
    else
    {
        dacl = inherited && inherited->count ? inherited : explicit_dacl ? creator_acl : token_get_default_dacl( token );
        control = (control & ~SE_DACL_DEFAULTED) | SE_DACL_AUTO_INHERITED;
        /* An inherited-only DACL retains the parent's inheritance model. */
        if (inherited && inherited->count)
            control = (control & ~SE_DACL_AUTO_INHERITED) | (parent->control & SE_DACL_AUTO_INHERITED);
    }
    parent_acl = sd_get_sacl( parent, &present );
    if (!present) parent_acl = NULL;
    sacl = sd_get_sacl( creator, &explicit_sacl );
    if (!explicit_sacl) sacl = NULL;
    defaulted_sacl = explicit_sacl && (control & SE_SACL_DEFAULTED);
    if (!explicit_sacl) control |= parent->control & SE_SACL_AUTO_INHERITED;
    /* A defaulted SACL uses legacy selection even with an automatic parent.
     * Protection suppresses inherited-only selection in the automatic model. */
    if (defaulted_sacl || (!explicit_sacl &&
        (!(control & SE_SACL_PROTECTED) || !(control & SE_SACL_AUTO_INHERITED))))
    {
        status = inherit_sacl( parent_acl, parent->sacl_len, directory, owner, group,
                               &file_type.mapping, &inherited_sacl );
        if (status)
        {
            set_error( status );
            goto done;
        }
        if (inherited_sacl && inherited_sacl->count)
        {
            sacl = inherited_sacl;
            if (defaulted_sacl) control &= ~SE_SACL_PROTECTED;
        }
    }
    if (sacl)
        for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
            if (ace->type != SYSTEM_AUDIT_ACE_TYPE)
            {
                set_error( STATUS_NOT_IMPLEMENTED );
                goto done;
            }

    present = sacl || defaulted_sacl || (control & SE_SACL_PROTECTED);
    control &= ~(SE_SELF_RELATIVE | SE_DACL_AUTO_INHERIT_REQ | SE_SACL_PRESENT |
                 SE_SACL_DEFAULTED | SE_SACL_AUTO_INHERIT_REQ);
    if (present) control |= SE_SACL_PRESENT;
    sacl_size = sacl && sacl->count ? acl_size_used( sacl ) : 0;
    dacl_size = dacl ? acl_size_used( dacl ) : 0;
    if (!(sd = mem_alloc( sizeof(*sd) + sid_len( owner ) + sid_len( group ) +
                          sacl_size + dacl_size ))) goto done;
    memset( sd, 0, sizeof(*sd) );
    sd->control = control | SE_DACL_PRESENT;
    sd->owner_len = sid_len( owner );
    sd->group_len = sid_len( group );
    sd->sacl_len = sacl_size;
    sd->dacl_len = dacl_size;
    ptr = (char *)(sd + 1);
    memcpy( ptr, owner, sd->owner_len );
    ptr += sd->owner_len;
    memcpy( ptr, group, sd->group_len );
    ptr += sd->group_len;
    if (sd->sacl_len)
        copy_file_acl( (struct acl *)ptr, sacl, sd->sacl_len,
                       control & SE_SACL_AUTO_INHERITED ? INHERITED_ACE : 0, 0 );
    ptr += sd->sacl_len;
    if (sd->dacl_len)
        copy_file_acl( (struct acl *)ptr, dacl, sd->dacl_len, 0,
                       dacl == inherited && !(control & SE_DACL_AUTO_INHERITED) ? INHERITED_ACE : 0 );
    if (!(security->xattr = pack_file_sd_xattr( sd, 0, 0, &security->xattr_size ))) goto done;
    security->sd = sd;
    sd = NULL;
    security->access = (access & MAXIMUM_ALLOWED) ? (access & ~MAXIMUM_ALLOWED) | FILE_ALL_ACCESS : access;
done:
    free( sd );
    free( inherited );
    free( inherited_sacl );
    free( parent );
    return security->sd != NULL;
}

int store_file_creation_security( int unix_fd, struct file_creation_security *security,
                                  mode_t mode, uid_t uid )
{
    set_file_sd_xattr_identity( security->xattr, mode, uid );
    return write_file_sd_xattr( unix_fd, security->xattr, security->xattr_size, mode, uid );
}

int check_file_access( int unix_fd, int parent_fd, unsigned int *access, struct security_descriptor **sd )
{
    struct token *token = thread_get_impersonation_token( current );
    struct security_descriptor *parent_sd;
    unsigned int ret, status, parent_status, granted = 0, parent_access = 0, requested = *access;
    mode_t mode;
    uid_t uid;

    if (!(*sd = read_file_security_descriptor( unix_fd, &mode, &uid ))) return 0;

    ret = token_access_check( token, *sd, requested, NULL, NULL, &file_type.mapping, &granted, &status );
    if (ret || (status && status != STATUS_ACCESS_DENIED))
    {
        set_error( ret ? ret : status );
        return 0;
    }
    /* The parent can add rights, but cannot revoke an access already granted. */
    if (!status && (!(requested & MAXIMUM_ALLOWED) ||
                    (granted & (FILE_READ_ATTRIBUTES | DELETE)) == (FILE_READ_ATTRIBUTES | DELETE)))
    {
        *access = granted;
        return 1;
    }

    if (parent_fd != -1 && (requested & (MAXIMUM_ALLOWED | FILE_READ_ATTRIBUTES | DELETE)))
    {
        if ((parent_sd = read_file_security_descriptor( parent_fd, &mode, &uid )))
        {
            ret = token_access_check( token, parent_sd, MAXIMUM_ALLOWED, NULL, NULL,
                                      &file_type.mapping, &parent_access, &parent_status );
            free( parent_sd );
            if (ret)
            {
                set_error( ret );
                return 0;
            }
            if (parent_status) parent_access = 0;
            parent_access = ((parent_access & FILE_LIST_DIRECTORY) ? FILE_READ_ATTRIBUTES : 0) |
                            ((parent_access & FILE_DELETE_CHILD) ? DELETE : 0);
            if (!(requested & MAXIMUM_ALLOWED)) parent_access &= requested;
        }
        else if (get_error() == STATUS_ACCESS_DENIED)
            clear_error();  /* Host permissions can prevent reading the parent's descriptor. */
        else return 0;
    }

    if (!status)
    {
        *access = granted | parent_access;
        return 1;
    }
    if (!parent_access)
    {
        set_error( status );
        return 0;
    }
    if (requested & ~parent_access)
    {
        ret = token_access_check( token, *sd, requested & ~parent_access, NULL, NULL,
                                  &file_type.mapping, &granted, &status );
        /* A maximum-access request can be satisfied entirely by the parent. */
        if (!ret && status == STATUS_ACCESS_DENIED && parent_access &&
            !(requested & ~(MAXIMUM_ALLOWED | parent_access))) status = STATUS_SUCCESS;
    }
    else ret = status = STATUS_SUCCESS;
    if (ret) status = ret;
    if (status) set_error( status );
    else *access = granted | parent_access;
    return !status;
}

static struct security_descriptor *file_get_sd( struct object *obj )
{
    struct file *file = (struct file *)obj;

    assert( obj->ops == &file_ops );
    return get_file_security_descriptor( obj, get_file_unix_fd( file ), &file->mode, &file->uid );
}

static mode_t file_access_to_mode( unsigned int access )
{
    mode_t mode = 0;

    access = map_access( access, &file_type.mapping );
    if (access & FILE_READ_DATA)  mode |= 4;
    if (access & (FILE_WRITE_DATA|FILE_APPEND_DATA)) mode |= 2;
    if (access & FILE_EXECUTE)    mode |= 1;
    return mode;
}

mode_t sd_to_mode( const struct security_descriptor *sd, const struct sid *owner )
{
    mode_t new_mode = 0;
    mode_t bits_to_set = ~0;
    mode_t mode;
    int present;
    const struct acl *dacl = sd_get_dacl( sd, &present );

    if (present && dacl)
    {
        const struct ace *ace = (const struct ace *)(dacl + 1);
        unsigned int i;

        for (i = 0; i < dacl->count; i++, ace = ace_next( ace ))
        {
            const struct sid *sid = (const struct sid *)(ace + 1);

            if (ace->flags & INHERIT_ONLY_ACE) continue;

            mode = file_access_to_mode( ace->mask );
            switch (ace->type)
            {
                case ACCESS_DENIED_ACE_TYPE:
                    if (equal_sid( sid, &world_sid ))
                    {
                        bits_to_set &= ~((mode << 6) | (mode << 3) | mode); /* all */
                    }
                    else if (token_sid_present( current->process->token, owner, TRUE ) &&
                             token_sid_present( current->process->token, sid, TRUE ))
                    {
                        bits_to_set &= ~((mode << 6) | (mode << 3));  /* user + group */
                    }
                    else if (equal_sid( sid, owner ))
                    {
                        bits_to_set &= ~(mode << 6);  /* user only */
                    }
                    break;
                case ACCESS_ALLOWED_ACE_TYPE:
                    if (equal_sid( sid, &world_sid ))
                    {
                        mode = (mode << 6) | (mode << 3) | mode;  /* all */
                        new_mode |= mode & bits_to_set;
                        bits_to_set &= ~mode;
                    }
                    else if (token_sid_present( current->process->token, owner, FALSE ) &&
                             token_sid_present( current->process->token, sid, FALSE ))
                    {
                        mode = (mode << 6) | (mode << 3);  /* user + group */
                        new_mode |= mode & bits_to_set;
                        bits_to_set &= ~mode;
                    }
                    else if (equal_sid( sid, owner ))
                    {
                        mode = (mode << 6);  /* user only */
                        new_mode |= mode & bits_to_set;
                        bits_to_set &= ~mode;
                    }
                    break;
            }
        }
    }
    else
        /* no ACL means full access rights to anyone */
        new_mode = S_IRWXU | S_IRWXG | S_IRWXO;

    return new_mode;
}

static struct security_descriptor *project_file_security_descriptor( const struct security_descriptor *old,
                                                                      const struct security_descriptor *sd,
                                                                      unsigned int set_info, struct token *token )
{
    struct security_descriptor *new_sd;

    if (!(new_sd = merge_security_descriptor( old, sd, set_info, token ))) return NULL;
    if (set_info & DACL_SECURITY_INFORMATION)
    {
        struct acl *dacl;
        unsigned int size, status;
        int present;

        new_sd->control &= ~SE_DACL_AUTO_INHERIT_REQ;
        if (!(sd->control & SE_DACL_AUTO_INHERIT_REQ)) new_sd->control &= ~SE_DACL_AUTO_INHERITED;
        dacl = (struct acl *)sd_get_dacl( new_sd, &present );
        if (dacl && (new_sd->control & SE_DACL_AUTO_INHERITED))
        {
            size = dacl->size;
            if ((status = normalize_file_dacl( dacl )))
            {
                free( new_sd );
                set_error( status );
                return NULL;
            }
            new_sd->dacl_len -= size - dacl->size;
        }
    }
    if (set_info & SACL_SECURITY_INFORMATION)
    {
        const struct acl *sacl;
        int present;

        /* The request bit selects the supplied inheritance model; it is not stored. */
        new_sd->control &= ~SE_SACL_AUTO_INHERIT_REQ;
        if (!(sd->control & SE_SACL_AUTO_INHERIT_REQ)) new_sd->control &= ~SE_SACL_AUTO_INHERITED;
        sacl = sd_get_sacl( new_sd, &present );
        if (present && sacl && !sacl->count)
        {
            char *ptr = (char *)(new_sd + 1) + new_sd->owner_len + new_sd->group_len;

            /* Empty file SACLs retain presence but have no stored ACL body. */
            memmove( ptr, ptr + new_sd->sacl_len, new_sd->dacl_len );
            new_sd->sacl_len = 0;
        }
    }
    if ((set_info & OWNER_SECURITY_INFORMATION) && !sd_get_owner( new_sd ))
    {
        free( new_sd );
        set_error( STATUS_INVALID_SECURITY_DESCR );
        return NULL;
    }

    return new_sd;
}

static const struct security_descriptor *package_file_effective_sd( const struct package_file_image *image,
                                                                     struct token *token,
                                                                     struct security_descriptor **allocated )
{
    const struct security_descriptor *before = NULL;

    *allocated = NULL;
    if (image->xattr_present && unpack_file_sd_xattr( image->xattr, image->xattr_size, image->stat.st_mode,
                                                     image->stat.st_uid, &before ) < 0) return NULL;
    if (before) return before;
    *allocated = mode_to_sd( image->stat.st_mode, security_unix_uid_to_sid( image->stat.st_uid ),
                             token_get_primary_group( token ) );
    return *allocated;
}

static bool project_package_file_dacl( const struct package_file_image *image,
                                       const struct security_descriptor *before,
                                       const struct security_descriptor *sd, struct token *token,
                                       unsigned char **data, size_t *size )
{
    struct security_descriptor *projected;
    unsigned char *xattr;
    size_t len;

    if (!(projected = project_file_security_descriptor( before, sd, DACL_SECURITY_INFORMATION, token ))) return false;

    if (security_descriptor_size( projected ) > PACKAGE_FILE_XATTR_MAX - FILE_SD_XATTR_HEADER_SIZE)
    {
        free( projected );
        set_error( STATUS_EA_TOO_LARGE );
        return false;
    }
    xattr = pack_file_sd_xattr( projected, image->stat.st_mode, image->stat.st_uid, &len );
    free( projected );
    if (!xattr) return false;
    *data = xattr;
    *size = len;
    return true;
}

struct package_dacl_update
{
    const struct package_file_image *before;
    const unsigned char *after;
    size_t after_size;
};

static bool package_file_identity_matches( const struct package_file_identity *left,
                                           const struct package_file_identity *right )
{
    return left->fs_type == right->fs_type && left->handle_type == right->handle_type &&
           left->handle_size == right->handle_size && left->handle_size <= sizeof(left->handle) &&
           !memcmp( left->fsid, right->fsid, sizeof(left->fsid) ) &&
           !memcmp( left->handle, right->handle, left->handle_size );
}

#define PACKAGE_LOCATOR_MAX_DEPTH 64
#define PACKAGE_LOCATOR_COMPONENT_MAX 255

static char package_ascii_lower( char c )
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && defined(O_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
static bool verify_package_locator_image( int fd, const struct package_file_image *root,
                                          const struct package_file_image *expected )
{
    struct package_file_image actual = {0};

    if (fstat( fd, &actual.stat ) == -1)
    {
        file_set_error();
        return false;
    }
    if ((!S_ISREG(actual.stat.st_mode) && !S_ISDIR(actual.stat.st_mode)) ||
        !actual.stat.st_nlink || (S_ISREG(actual.stat.st_mode) && actual.stat.st_nlink != 1))
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }
    if (!capture_package_file_identity( fd, &actual )) return false;
    if (actual.mount_id != root->mount_id || actual.stat.st_dev != root->stat.st_dev ||
        (expected && !package_file_identity_matches( &actual.identity, &expected->identity )))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    return true;
}
static bool verify_package_no_reparse( int fd )
{
    if (query_package_xattr( fd, XATTR_REPARSE, NULL, 0 ) >= 0)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }
    if (errno == ENODATA) return true;
    file_set_xattr_error();
    return false;
}

static bool verify_package_component_spelling( int parent, const char *name, int opened )
{
    struct dirent *entry;
    struct stat st;
    DIR *dir;
    int fd, error;
    bool found;

    if (fstat( opened, &st ) == -1 ||
        (fd = openat( parent, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1)
    {
        file_set_error();
        return false;
    }
    if (!(dir = fdopendir( fd )))
    {
        file_set_error();
        close( fd );
        return false;
    }
    errno = 0;
    while ((entry = readdir( dir )))
        if (entry->d_ino == st.st_ino && !strcmp( entry->d_name, name )) break;
    found = !!entry;
    error = errno;
    closedir( dir );
    if (found) return true;
    if (error)
    {
        errno = error;
        file_set_error();
    }
    else set_error( STATUS_FILE_LOCK_CONFLICT );
    return false;
}

/* Loose receipt locators admit ASCII components. The invariant NLS case
 * pairs in this range match ASCII folding. Refuse case collisions even
 * when one of the directory entries matches the supplied spelling exactly. */
static bool find_loose_component_spelling( int parent, const char *name, size_t length, char *spelling )
{
    struct dirent *entry;
    DIR *dir;
    size_t i;
    int fd, error;
    bool found = false, ambiguous = false;

    if ((fd = openat( parent, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1)
    {
        file_set_error();
        return false;
    }
    if (!(dir = fdopendir( fd )))
    {
        file_set_error();
        close( fd );
        return false;
    }
    errno = 0;
    while ((entry = readdir( dir )))
    {
        if (strlen( entry->d_name ) != length) continue;
        for (i = 0; i < length; ++i)
            if (package_ascii_lower( name[i] ) != package_ascii_lower( entry->d_name[i] )) break;
        if (i != length) continue;
        if (found)
        {
            ambiguous = true;
            break;
        }
        memcpy( spelling, entry->d_name, length );
        found = true;
    }
    error = errno;
    closedir( dir );
    if (found && !error && !ambiguous) return true;
    if (error)
    {
        errno = error;
        file_set_error();
    }
    else set_error( STATUS_FILE_LOCK_CONFLICT );
    return false;
}

/* Reopen the whole relative path under one kernel resolution. Individual
 * component checks can still walk through an intermediate directory after
 * it has been renamed away. This is a point-in-time check. */
static bool verify_package_whole_locator( int root_fd, const struct package_file_image *root,
                                          const struct package_file_image *expected,
                                          const char *relative, size_t length )
{
    char path[APPX_FILE_PLAN_MAX_PATH + 1];
    bool valid;
    int named;

    memcpy( path, relative, length );
    path[length] = 0;
    do named = open_confined_path( root_fd, path, O_PATH | O_CLOEXEC );
    while (named == -1 && errno == EINTR);
    if (named == -1)
    {
        if (errno == ENOSYS) set_error( STATUS_NOT_SUPPORTED );
        else file_set_error();
        return false;
    }
    valid = verify_package_locator_image( named, root, expected );
    close( named );
    return valid;
}

#endif

/* Verify the current physical directory entry for a rights-checked file.
 * root is an admitted, live directory image. Resolve every component from
 * the held root, never from a cached pathname or the process directory.
 * This does not prove that the root itself still occupies its absolute path. */
static bool verify_package_file_locator_mode( int root_fd, const struct package_file_image *root,
                                              int file_fd, const struct package_file_image *file,
                                              const char *relative, size_t length, bool literal, char *case_path )
{
#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && defined(O_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
    int parent = root_fd, opened;
    unsigned int depth = 0;
    char component[PACKAGE_LOCATOR_COMPONENT_MAX + 1];
    const char *start = relative, *end, *slash;
    size_t size;
    bool ok = false;

    if (length > APPX_FILE_PLAN_MAX_PATH || (length && (!relative || memchr( relative, 0, length ))))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }
    if (!S_ISDIR(root->stat.st_mode))
    {
        set_error( STATUS_NOT_A_DIRECTORY );
        return false;
    }
    if (!verify_package_locator_image( root_fd, root, root )) return false;
    if (!verify_package_locator_image( file_fd, root, file )) return false;
    if (!verify_package_no_reparse( root_fd ) || !verify_package_no_reparse( file_fd )) return false;
    if (!length)
    {
        if (package_file_identity_matches( &root->identity, &file->identity )) return true;
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }

    end = relative + length;
    if (case_path)
    {
        memcpy( case_path, relative, length );
        case_path[length] = 0;
    }
    for (;;)
    {
        slash = memchr( relative, '/', end - relative );
        size = slash ? slash - relative : end - relative;
        if (++depth > PACKAGE_LOCATOR_MAX_DEPTH || !size || size > PACKAGE_LOCATOR_COMPONENT_MAX ||
            (size == 1 && relative[0] == '.') || (size == 2 && relative[0] == '.' && relative[1] == '.') ||
            (slash && slash + 1 == end))
        {
            set_error( STATUS_INVALID_PARAMETER );
            break;
        }
        if (case_path)
        {
            if (!find_loose_component_spelling( parent, relative, size, component )) break;
            memcpy( case_path + (relative - start), component, size );
        }
        else memcpy( component, relative, size );
        component[size] = 0;

        /* O_PATH on the leaf avoids opening disguised devices and FIFOs
         * for I/O. A path fd on a symbolic link fails the type check. */
        opened = openat( parent, component, O_NOFOLLOW | O_CLOEXEC |
                         (slash ? O_RDONLY | O_DIRECTORY : O_PATH) );
        if (opened == -1)
        {
            if (errno == ENOTDIR || errno == ELOOP || errno == ENOENT) set_error( STATUS_FILE_LOCK_CONFLICT );
            else file_set_error();
            break;
        }
        if (literal && !verify_package_component_spelling( parent, component, opened ))
        {
            close( opened );
            break;
        }
        if (parent != root_fd) close( parent );
        parent = opened;
        if (!verify_package_locator_image( parent, root, slash ? NULL : file )) break;
        if (!slash)
        {
            ok = true;
            break;
        }
        if (!verify_package_no_reparse( parent )) break;
        relative = slash + 1;
    }
    if (parent != root_fd) close( parent );
    return ok;
#else
    set_error( STATUS_NOT_SUPPORTED );
    return false;
#endif
}

static bool verify_package_file_locator( int root_fd, const struct package_file_image *root,
                                         int file_fd, const struct package_file_image *file,
                                         const char *relative, size_t length )
{
    return verify_package_file_locator_mode( root_fd, root, file_fd, file, relative, length, false, NULL );
}

static bool package_file_owner_matches( const struct stat *left, const struct stat *right )
{
    return left->st_uid == right->st_uid && left->st_gid == right->st_gid && left->st_nlink == right->st_nlink;
}

static bool package_xattr_matches( const struct package_file_image *image, bool present,
                                   const unsigned char *data, size_t size )
{
    return image->xattr_present == present &&
           (!present || (image->xattr_size == size && (!size || !memcmp( image->xattr, data, size ))));
}

static bool set_package_file_mode( int fd, const struct stat *original, mode_t expected, mode_t desired )
{
    struct stat current;
    int ret;

    if (fstat( fd, &current ) == -1)
    {
        file_set_error();
        return false;
    }
    if (current.st_dev != original->st_dev || current.st_ino != original->st_ino ||
        !package_file_owner_matches( &current, original ) || current.st_mode != expected)
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    do ret = fchmod( fd, desired & (S_IRWXU | S_IRWXG | S_IRWXO | S_ISUID | S_ISGID | S_ISVTX) );
    while (ret == -1 && errno == EINTR);
    if (ret == -1) file_set_error();
    return ret == 0;
}

/* Apply or restore one already-authorized DACL plan on a retained fd. The
 * caller must have persisted the complete plan and serialized cooperating
 * writers. On failure it must inspect the actual state before proceeding. */
static bool update_package_file_dacl( int fd, const struct package_dacl_update *update, bool restore )
{
    const struct package_file_image *before = update->before;
    struct package_file_image current;
    struct stat opened;
    mode_t mode = before->stat.st_mode, writable = mode | S_IWUSR;
    bool can_add_write, temporary, matches_before, matches_after, want_present, matches_wanted, valid;
    const unsigned char *want;
    size_t want_size;
    int ret = 0, xattr_error = 0;

    if (!update->after || !update->after_size || update->after_size > PACKAGE_FILE_XATTR_MAX ||
        before->xattr_size > PACKAGE_FILE_XATTR_MAX || (before->xattr_size && !before->xattr))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }

    if (!capture_package_file_image( fd, &current )) return false;
    opened = current.stat;
    can_add_write = mode != writable && before->stat.st_uid == geteuid() && !(mode & (S_ISUID | S_ISGID));
    temporary = restore && can_add_write && opened.st_mode == writable;
    matches_before = package_xattr_matches( &current, before->xattr_present, before->xattr, before->xattr_size );
    matches_after = package_xattr_matches( &current, true, update->after, update->after_size );
    valid = package_file_identity_matches( &current.identity, &before->identity ) &&
            package_file_owner_matches( &opened, &before->stat ) &&
            (opened.st_mode == mode || temporary) && (matches_before || matches_after);
    free( current.xattr );
    if (!valid) goto conflict;

    want_present = !restore || before->xattr_present;
    want = restore ? before->xattr : update->after;
    want_size = restore ? before->xattr_size : update->after_size;
    matches_wanted = restore ? matches_before : matches_after;
    if (!matches_wanted)
    {
        if (opened.st_mode != writable)
        {
            if (!can_add_write)
            {
                set_error( STATUS_NOT_SUPPORTED );
                return false;
            }
            if (!set_package_file_mode( fd, &opened, mode, writable )) return false;
            temporary = true;
            if (!capture_package_file_image( fd, &current ))
            {
                set_package_file_mode( fd, &opened, writable, mode );
                return false;
            }
            valid = package_file_identity_matches( &current.identity, &before->identity ) &&
                    package_file_owner_matches( &current.stat, &before->stat ) && current.stat.st_mode == writable &&
                    (restore ? package_xattr_matches( &current, true, update->after, update->after_size )
                             : package_xattr_matches( &current, before->xattr_present, before->xattr,
                                                      before->xattr_size ));
            free( current.xattr );
            if (!valid)
            {
                if (!set_package_file_mode( fd, &opened, writable, mode )) return false;
                goto conflict;
            }
        }

        do
        {
            if (want_present) ret = set_fd_xattr( fd, XATTR_SECURITY_DESCRIPTOR, want, want_size );
            else ret = remove_fd_xattr( fd, XATTR_SECURITY_DESCRIPTOR );
        } while (ret == -1 && errno == EINTR);
        if (ret == -1) xattr_error = errno;
    }

    if (temporary && !set_package_file_mode( fd, &opened, writable, mode )) return false;
    if (xattr_error)
    {
        errno = xattr_error;
        file_set_xattr_error();
        return false;
    }

    if (!capture_package_file_image( fd, &current )) return false;
    valid = package_file_identity_matches( &current.identity, &before->identity ) &&
            package_file_owner_matches( &current.stat, &before->stat ) && current.stat.st_mode == mode &&
            package_xattr_matches( &current, want_present, want, want_size );
    free( current.xattr );
    if (!valid) goto conflict;

    do ret = fsync( fd );
    while (ret == -1 && errno == EINTR);
    if (ret == -1) file_set_error();
    return ret == 0;

conflict:
    set_error( STATUS_FILE_LOCK_CONFLICT );
    return false;
}

struct package_file_preparation
{
    struct object *object; /* Retains the underlying file or filesystem directory fd. */
    int unix_fd;
    struct package_file_image before;
    unsigned char *after;
    size_t after_size;
    bool cuts_inheritance, protected_dacl, owns_unix_fd;
};

static void release_package_file_preparation( struct package_file_preparation *prepared )
{
    free( prepared->before.xattr );
    free( prepared->after );
    if (prepared->object) release_object( prepared->object );
    if (prepared->owns_unix_fd) close( prepared->unix_fd );
}

#define PACKAGE_DACL_CONTROL (SE_DACL_PRESENT | SE_DACL_DEFAULTED | SE_DACL_AUTO_INHERIT_REQ | \
                              SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED)

static bool package_sid_matches( const struct sid *left, const struct sid *right )
{
    return left && right ? equal_sid( left, right ) : left == right;
}

/* Ignore unused ACL tail space and header padding. The ACE records, their
 * revision and order, and the distinction between null and empty remain. */
static bool package_acl_matches( const struct acl *left, const struct acl *right )
{
    size_t left_size, right_size;

    if (!left || !right) return left == right;
    left_size = acl_size_used( left );
    right_size = acl_size_used( right );
    return left->revision == right->revision && left->count == right->count && left_size == right_size &&
           !memcmp( left + 1, right + 1, left_size - sizeof(*left) );
}

static bool package_descriptor_matches( const struct security_descriptor *before,
                                        const struct security_descriptor *other, bool witness )
{
    const unsigned int owner_group = SE_OWNER_DEFAULTED | SE_GROUP_DEFAULTED;
    const unsigned int sacl = SE_SACL_PRESENT | SE_SACL_DEFAULTED | SE_SACL_AUTO_INHERIT_REQ |
                              SE_SACL_AUTO_INHERITED | SE_SACL_PROTECTED | SE_RM_CONTROL_VALID;
    const unsigned int control = owner_group | (witness ? PACKAGE_DACL_CONTROL : sacl);
    const struct acl *before_acl, *other_acl;
    int present;

    if ((before->control ^ other->control) & control) return false;
    if (!package_sid_matches( sd_get_owner( before ), sd_get_owner( other ) ) ||
        !package_sid_matches( sd_get_group( before ), sd_get_group( other ) )) return false;
    if (witness)
    {
        before_acl = sd_get_dacl( before, &present );
        other_acl = sd_get_dacl( other, &present );
    }
    else
    {
        before_acl = sd_get_sacl( before, &present );
        other_acl = sd_get_sacl( other, &present );
    }
    return package_acl_matches( before_acl, other_acl );
}

static bool check_package_file_access( struct token *token, const struct security_descriptor *sd,
                                       unsigned int access )
{
    unsigned int ret, granted = 0, status;

    ret = token_access_check( token, sd, access, NULL, NULL, &file_type.mapping, &granted, &status );
    if (ret) status = ret;
    if (!status && (granted & access) != access) status = STATUS_ACCESS_DENIED;
    if (status) set_error( status );
    return !status;
}

/* Bound and align every typed read before using the common SD validator.
 * The package plan carries one exact descriptor per slice and no SACL. */
static unsigned int validate_package_file_descriptor( const void *data, data_size_t size )
{
    const struct security_descriptor *sd;
    const struct acl *dacl;
    const struct ace *ace;
    data_size_t remaining;
    unsigned int i;

    if (size < sizeof(*sd) || !data || (ULONG_PTR)data % _Alignof(struct security_descriptor))
        return STATUS_INVALID_SECURITY_DESCR;
    sd = data;
    if (sd->sacl_len || (sd->owner_len | sd->group_len) % sizeof(unsigned int))
        return STATUS_INVALID_SECURITY_DESCR;
    remaining = size - sizeof(*sd);
    if (sd->owner_len > remaining) return STATUS_INVALID_SECURITY_DESCR;
    remaining -= sd->owner_len;
    if (sd->group_len > remaining) return STATUS_INVALID_SECURITY_DESCR;
    remaining -= sd->group_len;
    if (sd->dacl_len != remaining) return STATUS_INVALID_SECURITY_DESCR;

    if (remaining)
    {
        if (!(sd->control & SE_DACL_PRESENT) || remaining < sizeof(*dacl) || remaining >= MAX_ACL_LEN)
            return STATUS_INVALID_ACL;
        dacl = (const struct acl *)((const char *)sd + (size - remaining));
        if (dacl->size != remaining) return STATUS_INVALID_ACL;
        remaining -= sizeof(*dacl);
        for (i = 0, ace = ace_first( dacl ); i < dacl->count; ++i, ace = ace_next( ace ))
        {
            if (remaining < sizeof(*ace) || ace->size < sizeof(*ace) ||
                ace->size > remaining || ace->size % sizeof(unsigned int))
                return STATUS_INVALID_ACL;
            remaining -= ace->size;
        }
    }
    return sd_get_validation_status( sd, size );
}

static unsigned int package_file_plan_access( unsigned int flags, bool update )
{
    unsigned int access = READ_CONTROL;

    if (update) access |= WRITE_DAC;
    if ((flags & APPX_FILE_PLAN_ENUMERATED) || (update && (flags & APPX_FILE_PLAN_DIRECTORY)))
        access |= FILE_LIST_DIRECTORY | FILE_TRAVERSE;
    return access;
}

/* The retained typed object owns the Unix fd for this request. */
static bool snapshot_package_file_handle( obj_handle_t handle, unsigned int flags, unsigned int access,
                                          struct package_file_preparation *file )
{
    bool directory = flags & APPX_FILE_PLAN_DIRECTORY;
    struct fd *opened;

    if (directory) file->object = (struct object *)get_dir_obj( current->process, handle, access );
    else file->object = (struct object *)get_file_obj( current->process, handle, access );
    if (!file->object) return false;
    if (!(opened = get_obj_fd( file->object ))) return false;
    file->unix_fd = get_unix_fd( opened );
    release_object( opened );
    if (file->unix_fd == -1 || !capture_package_file_image( file->unix_fd, &file->before )) return false;
    if (directory != !!S_ISDIR(file->before.stat.st_mode))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }

    return true;
}

/* Test the two final permissions and every mode used to finish the edit
 * or restore it. The before view itself is tested by the caller. */
static bool check_package_file_update_access( const struct package_file_image *original,
                                              const struct security_descriptor *before, const unsigned char *image,
                                              size_t after_size, struct token *token, unsigned int access )
{
    const struct security_descriptor *after;
    struct security_descriptor *intermediate = NULL;
    bool ok = false;

    if (unpack_file_sd_xattr( image, after_size, original->stat.st_mode,
                              original->stat.st_uid, &after ) != 1)
    {
        set_error( STATUS_INVALID_SECURITY_DESCR );
        goto done;
    }
    if (!package_descriptor_matches( before, after, false ))
    {
        set_error( STATUS_INVALID_SECURITY_DESCR );
        goto done;
    }
    if (!check_package_file_access( token, after, access )) goto done;

    if (!(original->stat.st_mode & S_IWUSR) &&
        !package_xattr_matches( original, true, image, after_size ))
    {
        struct package_file_image temporary = *original;
        const struct security_descriptor *during;

        if (original->stat.st_uid != geteuid() || (original->stat.st_mode & (S_ISUID | S_ISGID)))
        {
            set_error( STATUS_NOT_SUPPORTED );
            goto done;
        }
        /* A stale before xattr may become effective under this mode. The
         * projected image has the original sentinel and uses the fallback
         * until the temporary write permission is removed. */
        temporary.stat.st_mode |= S_IWUSR;
        during = package_file_effective_sd( &temporary, token, &intermediate );
        if (!during || !check_package_file_access( token, during, access )) goto done;
        if (!intermediate)
        {
            intermediate = mode_to_sd( temporary.stat.st_mode, security_unix_uid_to_sid( temporary.stat.st_uid ),
                                       token_get_primary_group( token ) );
            if (!intermediate || !check_package_file_access( token, intermediate, access )) goto done;
        }
    }

    ok = true;

done:
    free( intermediate );
    return ok;
}

static void set_package_file_cut( struct package_file_preparation *file, const struct security_descriptor *before )
{
    int present;
    const struct acl *dacl = sd_get_dacl( before, &present );

    file->protected_dacl = dacl && (before->control & SE_DACL_PROTECTED);
    file->cuts_inheritance = !dacl || file->protected_dacl;
}

/* Admit one decoded plan entry, including unchanged children observed for
 * inheritance or inventory. Path and tree membership are checked separately.
 * A comparison witness can only constrain the admitted Windows handle. */
static bool prepare_package_file_entry( const struct appx_file_plan_entry *entry,
                                        struct package_file_preparation *out )
{
    const struct appx_file_plan_entry_header *header = &entry->header;
    struct package_file_preparation prepared = {0};
    const struct security_descriptor *before;
    const struct security_descriptor *assignment = NULL;
    struct security_descriptor *fallback = NULL;
    struct token *token = current->process->token;
    unsigned int access = package_file_plan_access( header->flags, !!header->assignment_size ), status;

    if (current->token || !equal_sid( token_get_user( token ), &local_user_sid ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return false;
    }
    status = validate_package_file_descriptor( entry->witness, header->witness_size );
    if (!status && header->assignment_size)
        status = validate_package_file_descriptor( entry->assignment, header->assignment_size );
    if (status)
    {
        set_error( status );
        return false;
    }
    if (header->assignment_size)
    {
        assignment = entry->assignment;
        if (assignment->owner_len || assignment->group_len ||
            (assignment->control & ~(PACKAGE_DACL_CONTROL | SE_SELF_RELATIVE)) ||
            !(assignment->control & SE_DACL_PRESENT))
        {
            set_error( STATUS_INVALID_SECURITY_DESCR );
            return false;
        }
    }
    if (!snapshot_package_file_handle( header->file, header->flags, access, &prepared )) goto failed;

    before = package_file_effective_sd( &prepared.before, token, &fallback );
    if (!before) goto failed;
    if (!package_descriptor_matches( before, entry->witness, true ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto failed;
    }
    if (!check_package_file_access( token, before, access )) goto failed;
    set_package_file_cut( &prepared, before );
    if (!assignment) goto done;
    if (!project_package_file_dacl( &prepared.before, before, assignment, token,
                                    &prepared.after, &prepared.after_size )) goto failed;
    if (!check_package_file_update_access( &prepared.before, before, prepared.after, prepared.after_size,
                                           token, access )) goto failed;

done:
    free( fallback );
    *out = prepared;
    return true;

failed:
    free( fallback );
    release_package_file_preparation( &prepared );
    return false;
}

struct package_file_tree_entry
{
    struct package_file_preparation file;
    const char *path, *name;
    unsigned int parent, flags, path_size, name_size, depth;
    bool seen, bound_origin;
};

struct package_drive_binding
{
    struct package_file_identity identity;
    unsigned int length, parent_length;
    char drive[3], path[APPX_FILE_PLAN_MAX_PATH];
};

struct package_file_tree
{
    unsigned int count;
    struct package_file_preparation outside;
    struct package_drive_binding drive;
    struct package_file_tree_entry **links;
    struct package_file_tree_entry entries[];
};

/* Reject DOS device aliases instead of treating their literal Unix
 * spellings as ordinary package directory components. */
static bool package_dos_device_component( const char *name, unsigned int size )
{
    const char *dot = memchr( name, '.', size );
    char stem[8];
    unsigned int i;

    if (dot) size = dot - name;
    while (size && name[size - 1] == ' ') --size;
    if (size >= sizeof(stem)) return false;
    for (i = 0; i < size; ++i) stem[i] = package_ascii_lower( name[i] );
    stem[size] = 0;
    if (!strcmp( stem, "aux" ) || !strcmp( stem, "con" ) || !strcmp( stem, "nul" ) ||
        !strcmp( stem, "prn" ) || !strcmp( stem, "conin$" ) || !strcmp( stem, "conout$" )) return true;
    return i == 4 && stem[3] >= '1' && stem[3] <= '9' &&
           (!memcmp( stem, "com", 3 ) || !memcmp( stem, "lpt", 3 ));
}

/* This branch can independently resolve exact local-drive ASCII spellings.
 * DOS normalization, 8.3 aliases and codepage lookup are client operations. */
static bool set_package_relative_path( char *out, size_t capacity, const WCHAR *path, size_t length,
                                       unsigned int *parent_length )
{
    size_t i, start = 0, parent = 0, depth = 0;
    WCHAR ch;

    if (!length || length > capacity) return false;
    for (i = 0; i <= length; ++i)
    {
        ch = i == length ? '\\' : path[i];
        if (ch == '\\')
        {
            if (i == start || i - start > PACKAGE_LOCATOR_COMPONENT_MAX || ++depth > PACKAGE_LOCATOR_MAX_DEPTH ||
                out[i - 1] == '.' || out[i - 1] == ' ' ||
                package_dos_device_component( out + start, i - start )) return false;
            if (i == length) break;
            parent = i;
            start = i + 1;
            out[i] = '/';
        }
        else
        {
            if (ch < ' ' || ch > '~' || strchr( "\"*/:<>?|", ch )) return false;
            out[i] = ch;
        }
    }
    if (parent_length) *parent_length = parent;
    return true;
}

static bool set_package_drive_path( struct package_drive_binding *drive, const WCHAR *path, size_t length )
{
    char letter;

    if (!path || length < 4 || path[0] > 0x7f || path[1] != ':' || path[2] != '\\') goto unsupported;
    letter = package_ascii_lower( path[0] );
    if (letter < 'a' || letter > 'z' ||
        !set_package_relative_path( drive->path, sizeof(drive->path), path + 3, length - 3, &drive->parent_length ))
        goto unsupported;
    drive->length = length - 3;
    drive->drive[0] = letter;
    drive->drive[1] = ':';
    drive->drive[2] = 0;
    return true;

unsupported:
    set_error( STATUS_NOT_SUPPORTED );
    return false;
}

static bool verify_package_drive_locator_mode( const struct package_drive_binding *drive,
                                               const struct package_file_preparation *leaf,
                                               const struct package_file_preparation *parent,
                                               const struct package_file_identity *saved_anchor,
                                               struct package_file_identity *captured_anchor, bool literal )
{
#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && defined(O_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
    struct package_file_image anchor = {0};
    int dosdevices, fd, error;
    bool ok = false;

    dosdevices = openat( config_dir_fd, "dosdevices", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
    if (dosdevices == -1)
    {
        file_set_error();
        return false;
    }
    /* The configured drive mapping may be a symlink. The held anchor and
     * all lookups beneath it use physical identity and no-follow walks. */
    fd = openat( dosdevices, drive->drive, O_RDONLY | O_DIRECTORY | O_CLOEXEC );
    error = errno;
    close( dosdevices );
    if (fd == -1)
    {
        errno = error;
        file_set_error();
        return false;
    }
    if (fstat( fd, &anchor.stat ) == -1)
    {
        file_set_error();
        goto done;
    }
    if (!capture_package_file_identity( fd, &anchor )) goto done;
    if (saved_anchor && !package_file_identity_matches( saved_anchor, &anchor.identity ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto done;
    }
    if (!verify_package_file_locator_mode( fd, &anchor, leaf->unix_fd, &leaf->before,
                                           drive->path, drive->length, literal, NULL )) goto done;
    if (parent &&
        !verify_package_file_locator( fd, &anchor, parent->unix_fd, &parent->before,
                                      drive->path, drive->parent_length )) goto done;
    if (literal && !verify_package_whole_locator( fd, &anchor, &leaf->before, drive->path, drive->length )) goto done;
    if (captured_anchor) *captured_anchor = anchor.identity;
    ok = true;

done:
    close( fd );
    return ok;
#else
    set_error( STATUS_NOT_SUPPORTED );
    return false;
#endif
}

static bool verify_package_drive_locator( const struct package_drive_binding *drive,
                                          const struct package_file_preparation *leaf,
                                          const struct package_file_preparation *parent,
                                          const struct package_file_identity *saved_anchor,
                                          struct package_file_identity *captured_anchor )
{
    return verify_package_drive_locator_mode( drive, leaf, parent, saved_anchor, captured_anchor, false );
}

static bool verify_package_tree_drive( struct package_file_tree *tree, bool initial )
{
    const struct package_file_preparation *parent = tree->outside.object ? &tree->outside : NULL;

    return verify_package_drive_locator( &tree->drive, &tree->entries[0].file, parent,
                                         initial ? NULL : &tree->drive.identity,
                                         initial ? &tree->drive.identity : NULL );
}

bool verify_package_file_tree_locator( const struct package_file_tree *tree, unsigned int index,
                                       const WCHAR *catalog_path, size_t path_length,
                                       const struct package_file_identity *saved_anchor,
                                       struct package_file_identity *captured_anchor )
{
    const struct package_file_preparation *parent = NULL;
    const struct package_file_tree_entry *entry;
    struct package_drive_binding drive;

    if (!tree || index >= tree->count || (saved_anchor && !valid_package_file_drive_anchor( saved_anchor )))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }
    entry = &tree->entries[index];
    if (!(entry->flags & APPX_FILE_PLAN_DIRECTORY))
    {
        set_error( STATUS_NOT_A_DIRECTORY );
        return false;
    }
    if (index) parent = &tree->entries[entry->parent].file;
    else if (tree->outside.object) parent = &tree->outside;

    if (!set_package_drive_path( &drive, catalog_path, path_length )) return false;
    return verify_package_drive_locator( &drive, &entry->file, parent, saved_anchor, captured_anchor );
}

#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && defined(O_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
static bool sync_package_directory( int fd )
{
    int ret;

    do ret = fsync( fd );
    while (ret == -1 && errno == EINTR);
    if (ret == -1) file_set_error();
    return ret == 0;
}

static bool localstate_parent_empty( int fd )
{
    struct dirent *entry;
    int opened, error = 0;
    bool empty;
    DIR *dir;

    /* Reopen for an independent directory position. An empty parent also
     * rules out all alternate case and DOS aliases of the literal leaf. */
    if ((opened = openat( fd, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC )) == -1)
    {
        file_set_error();
        return false;
    }
    if (!(dir = fdopendir( opened )))
    {
        error = errno;
        close( opened );
        errno = error;
        file_set_error();
        return false;
    }
    errno = 0;
    while ((entry = readdir( dir )))
        if (strcmp( entry->d_name, "." ) && strcmp( entry->d_name, ".." )) break;
    empty = !entry;
    if (empty) error = errno;
    else set_error( STATUS_NOT_SUPPORTED );
    closedir( dir );
    if (error)
    {
        errno = error;
        file_set_error();
    }
    return empty && !error;
}

static bool localstate_outside_install( int fd, const struct stat *install )
{
    struct stat child, parent;
    int current = dup( fd ), next;
    unsigned int depth;
    bool ok = false;

    if (current == -1) goto failed;
    if (fstat( current, &child ) == -1) goto failed;
    for (depth = 0; depth < PACKAGE_LOCATOR_MAX_DEPTH; ++depth)
    {
        if (child.st_dev == install->st_dev && child.st_ino == install->st_ino)
        {
            set_error( STATUS_INVALID_PARAMETER );
            goto done;
        }
        /* Only inspect the ancestor identity. Traversable ancestors do
         * not have to be readable. */
        if ((next = openat( current, "..", O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC )) == -1)
            goto failed;
        close( current );
        current = next;
        if (fstat( current, &parent ) == -1) goto failed;
        if (parent.st_dev == child.st_dev && parent.st_ino == child.st_ino)
        {
            ok = true;
            goto done;
        }
        child = parent;
    }
    set_error( STATUS_NOT_SUPPORTED );
    goto done;

failed:
    file_set_error();
done:
    if (current != -1) close( current );
    return ok;
}
#endif

unsigned int create_package_localstate( const struct package_file_tree *tree, struct unicode_str profile,
                                        struct unicode_str family, const obj_handle_t handles[3],
                                        struct package_localstate_identity *identity, bool *declined )
{
#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && defined(O_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
    static const WCHAR packagesW[] = {'\\','P','a','c','k','a','g','e','s'};
    static const WCHAR localW[] = {'L','o','c','a','l','S','t','a','t','e'};
    static const WCHAR roamingW[] = {'R','o','a','m','i','n','g','S','t','a','t','e'};
    static const struct
    {
        const char *name;
        struct unicode_str unicode;
    } folders[] =
    {
        {"LocalState", {localW, sizeof(localW)}},
        {"RoamingState", {roamingW, sizeof(roamingW)}},
    };
    static const struct security_descriptor sd;
    struct package_file_preparation dirs[3 + ARRAY_SIZE(folders)] = {0};
    struct package_file_image prefix_drive = {0};
    struct package_drive_binding drive;
    struct fd *fds[ARRAY_SIZE(dirs)] = {0};
    WCHAR path[MAX_PATH];
    size_t length = profile.len / sizeof(WCHAR);
    unsigned int i, status;
    bool attempted = false;
    int disk;

    if (length + ARRAY_SIZE(packagesW) + 2 + family.len / sizeof(WCHAR) + ARRAY_SIZE(roamingW) > ARRAY_SIZE(path))
        goto unsupported;
    memcpy( path, profile.str, profile.len );
    for (i = 0; i < 3; ++i)
    {
        struct package_file_preparation *dir = &dirs[i];

        if (!(dir->object = (struct object *)get_dir_obj( current->process, handles[i],
                                                         FILE_READ_ATTRIBUTES | FILE_TRAVERSE ))) goto failed;
        if (!(fds[i] = get_obj_fd( dir->object ))) goto failed;
        if ((dir->unix_fd = get_unix_fd( fds[i] )) == -1) goto failed;
        if (fstat( dir->unix_fd, &dir->before.stat ) == -1)
        {
            file_set_error();
            goto failed;
        }
        if (!capture_package_file_identity( dir->unix_fd, &dir->before ) ||
            !set_package_drive_path( &drive, path, length ) ||
            !verify_package_drive_locator( &drive, dir, NULL, i ? &identity->drive : NULL,
                                           i ? NULL : &identity->drive )) goto failed;
        if (!i)
        {
            memcpy( path + length, packagesW, sizeof(packagesW) );
            length += ARRAY_SIZE(packagesW);
        }
        else if (i == 1)
        {
            path[length++] = '\\';
            memcpy( path + length, family.str, family.len );
            length += family.len / sizeof(WCHAR);
        }
    }

    /* Only the ordinary prefix drive is eligible. The ordinary registration
     * path still works in other mappings without producing provenance. */
    if ((disk = openat( config_dir_fd, "drive_c", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC )) == -1)
        goto unsupported;
    if (!capture_package_file_identity( disk, &prefix_drive ) ||
        !package_file_identity_matches( &prefix_drive.identity, &identity->drive ))
    {
        close( disk );
        goto unsupported;
    }
    close( disk );
    if (!localstate_outside_install( dirs[2].unix_fd, &tree->entries[0].file.before.stat ) ||
        !localstate_parent_empty( dirs[2].unix_fd )) goto failed;

    /* Create both siblings after the empty-family check. Only LocalState
     * contributes a leaf identity to the provenance record. */
    attempted = true;
    path[length++] = '\\';
    for (i = 0; i < ARRAY_SIZE(folders); ++i)
    {
        struct package_file_preparation *dir = &dirs[3 + i];
        struct file_open_access granted = {0};

        dir->object = create_file( fds[2], folders[i].name, strlen(folders[i].name), folders[i].unicode,
                                   FILE_READ_ATTRIBUTES | FILE_TRAVERSE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   FILE_CREATE, FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, 0, &sd, &granted );
        finish_file_creation( &granted, !!dir->object );
        if (!dir->object || !(fds[3 + i] = get_obj_fd( dir->object )) ||
            (dir->unix_fd = get_unix_fd( fds[3 + i] )) == -1) goto failed;
        if (fstat( dir->unix_fd, &dir->before.stat ) == -1)
        {
            file_set_error();
            goto failed;
        }
        if (!granted.created || !S_ISDIR(dir->before.stat.st_mode))
        {
            set_error( STATUS_FILE_LOCK_CONFLICT );
            goto failed;
        }
        memcpy( path + length, folders[i].unicode.str, folders[i].unicode.len );
        if (!capture_package_file_identity( dir->unix_fd, &dir->before ) ||
            !set_package_drive_path( &drive, path, length + folders[i].unicode.len / sizeof(WCHAR) ) ||
            !verify_package_drive_locator( &drive, dir, &dirs[2], &identity->drive, NULL )) goto failed;
    }
    for (i = ARRAY_SIZE(dirs); i; --i)
        if (!sync_package_directory( dirs[i - 1].unix_fd )) goto failed;
    identity->profile = dirs[0].before.identity;
    identity->packages = dirs[1].before.identity;
    identity->family = dirs[2].before.identity;
    identity->leaf = dirs[3].before.identity;
    status = STATUS_SUCCESS;
    goto done;

unsupported:
    set_error( STATUS_NOT_SUPPORTED );
failed:
    status = get_error();
    if (!attempted && (status == STATUS_NOT_SUPPORTED || status == STATUS_FILE_LOCK_CONFLICT))
    {
        status = STATUS_NOT_SUPPORTED;
        *declined = true;
    }
done:
    for (i = 0; i < ARRAY_SIZE(fds); ++i)
    {
        if (fds[i]) release_object( fds[i] );
        release_package_file_preparation( &dirs[i] );
    }
    return status;
#else
    *declined = true;
    return STATUS_NOT_SUPPORTED;
#endif
}
void release_package_file_tree( struct package_file_tree *tree )
{
    unsigned int i;

    for (i = 0; i < tree->count; ++i) release_package_file_preparation( &tree->entries[i].file );
    release_package_file_preparation( &tree->outside );
    free( tree->links );
    free( tree );
}

static bool retain_package_tree_image( const struct package_file_preparation *file, size_t *remaining )
{
    size_t size = file->before.xattr_size + file->after_size;

    if (size > *remaining)
    {
        set_error( STATUS_BUFFER_OVERFLOW );
        return false;
    }
    *remaining -= size;
    return true;
}

static int compare_package_file_id( const struct package_file_identity *a, const struct package_file_identity *b )
{
    int ret;

    if (a->fs_type != b->fs_type) return a->fs_type < b->fs_type ? -1 : 1;
    if (a->handle_type != b->handle_type) return a->handle_type < b->handle_type ? -1 : 1;
    if (a->handle_size != b->handle_size) return a->handle_size < b->handle_size ? -1 : 1;
    if ((ret = memcmp( a->fsid, b->fsid, sizeof(a->fsid) ))) return ret;
    return memcmp( a->handle, b->handle, a->handle_size );
}

static int compare_package_tree_id( const void *left, const void *right )
{
    const struct package_file_tree_entry *a = *(struct package_file_tree_entry * const *)left;
    const struct package_file_tree_entry *b = *(struct package_file_tree_entry * const *)right;

    return compare_package_file_id( &a->file.before.identity, &b->file.before.identity );
}

static int compare_package_tree_name( const void *left, const void *right )
{
    const struct package_file_tree_entry *a = *(struct package_file_tree_entry * const *)left;
    const struct package_file_tree_entry *b = *(struct package_file_tree_entry * const *)right;

    if (a->parent != b->parent) return a->parent < b->parent ? -1 : 1;
    if (a->name_size != b->name_size) return a->name_size < b->name_size ? -1 : 1;
    return memcmp( a->name, b->name, a->name_size );
}

/* Use an independent directory description. A dup would share the Windows
 * enumeration offset. The retained directory has already passed access
 * checks and every declared child is checked against its own retained fd. */
static bool verify_package_tree_inventory( const struct package_file_tree_entry *parent, unsigned int index,
                                           struct package_file_tree_entry **links, unsigned int count )
{
    struct package_file_tree_entry key = {.parent = index}, *lookup = &key, **found;
    struct dirent *ent;
    DIR *dir;
    int fd, error = 0;

    if ((fd = openat( parent->file.unix_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1)
    {
        file_set_error();
        return false;
    }
    if (!(dir = fdopendir( fd )))
    {
        error = errno;
        close( fd );
        errno = error;
        file_set_error();
        return false;
    }
    for (;;)
    {
        errno = 0;
        if (!(ent = readdir( dir )))
        {
            error = errno;
            break;
        }
        if (!strcmp( ent->d_name, "." ) || !strcmp( ent->d_name, ".." )) continue;
        key.name = ent->d_name;
        key.name_size = strlen( key.name );
        found = bsearch( &lookup, links, count, sizeof(*links), compare_package_tree_name );
        if (!found || (*found)->seen)
        {
            closedir( dir );
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return false;
        }
        (*found)->seen = true;
    }
    if (closedir( dir ) == -1 && !error) error = errno;
    if (!error) return true;
    errno = error;
    file_set_error();
    return false;
}

static bool verify_package_file_tree( struct package_file_tree *tree, bool initial )
{
    struct package_file_tree_entry *entry, *parent;
    unsigned int i;

    for (i = 0; i < tree->count; ++i)
    {
        entry = &tree->entries[i];
        parent = i ? &tree->entries[entry->parent] : entry;
        entry->seen = false;
        if (!verify_package_file_locator( parent->file.unix_fd, &parent->file.before,
                                          entry->file.unix_fd, &entry->file.before,
                                          entry->name, entry->name_size )) return false;
    }
    for (i = 0; i < tree->count; ++i)
    {
        entry = &tree->entries[i];
        if ((entry->flags & APPX_FILE_PLAN_ENUMERATED) &&
            !verify_package_tree_inventory( entry, i, tree->links, tree->count - 1 )) return false;
    }
    for (i = 1; i < tree->count; ++i)
        if (!tree->entries[i].seen)
        {
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return false;
        }
    return verify_package_tree_drive( tree, initial );
}

static struct package_file_tree *alloc_package_file_tree( unsigned int count )
{
    struct package_file_tree *tree;

    if (!(tree = calloc( 1, sizeof(*tree) + count * sizeof(*tree->entries) )))
    {
        set_error( STATUS_NO_MEMORY );
        return NULL;
    }
    tree->count = count;
    if (!(tree->links = mem_alloc( count * sizeof(*tree->links) )))
    {
        free( tree );
        return NULL;
    }
    return tree;
}

struct package_tree_edge
{
    const char *path;
    unsigned int path_size, flags, depth;
};

static bool get_package_tree_edge_offset( const struct package_tree_edge *parent, const char *path,
                                          unsigned int path_size, unsigned int *offset )
{
    unsigned int start = parent->path_size ? parent->path_size + 1 : 0;

    if (!(parent->flags & APPX_FILE_PLAN_ENUMERATED) || start >= path_size ||
        (start && (memcmp( path, parent->path, parent->path_size ) || path[parent->path_size] != '/')) ||
        parent->depth >= PACKAGE_LOCATOR_MAX_DEPTH || path_size - start > PACKAGE_LOCATOR_COMPONENT_MAX ||
        memchr( path + start, '/', path_size - start )) return false;
    *offset = start;
    return true;
}

static bool set_package_tree_entry( struct package_file_tree *tree, unsigned int index, unsigned int parent_index,
                                    unsigned int flags, const char *path, unsigned int path_size )
{
    struct package_file_tree_entry *entry = &tree->entries[index];
    const struct package_file_tree_entry *parent;
    struct package_tree_edge edge;
    unsigned int offset;

    entry->parent = parent_index;
    entry->flags = flags;
    entry->path = path;
    entry->path_size = path_size;
    if (!index) return true;
    parent = &tree->entries[parent_index];
    edge = (struct package_tree_edge){ parent->path, parent->path_size, parent->flags, parent->depth };
    if (!get_package_tree_edge_offset( &edge, path, path_size, &offset ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }
    entry->name = path + offset;
    entry->name_size = path_size - offset;
    entry->depth = parent->depth + 1;
    return true;
}

static bool package_projected_dacl_protected( const struct package_file_image *original, const unsigned char *image,
                                               size_t size )
{
    const struct security_descriptor *after;
    int present;

    return unpack_file_sd_xattr( image, size, original->stat.st_mode, original->stat.st_uid, &after ) == 1 &&
           (after->control & SE_DACL_PROTECTED) && sd_get_dacl( after, &present );
}

static bool check_package_tree_cut( const struct package_file_tree *tree, unsigned int index,
                                    const struct package_file_image *original, const unsigned char *after,
                                    size_t after_size )
{
    const struct package_file_tree_entry *entry = &tree->entries[index];
    const bool enumerated = entry->flags & APPX_FILE_PLAN_ENUMERATED, changed = !!after_size;

    if (index && entry->file.cuts_inheritance)
    {
        if (!changed && !enumerated) return true;
        if (!enumerated || !entry->bound_origin || !entry->file.protected_dacl ||
            (changed && !package_projected_dacl_protected( original, after, after_size ))) goto invalid;
    }
    else if ((entry->flags & APPX_FILE_PLAN_DIRECTORY) && !enumerated && (index || tree->count != 1 || changed))
        goto invalid;
    return true;

invalid:
    set_error( STATUS_INVALID_PARAMETER );
    return false;
}

static bool index_package_tree( struct package_file_tree *tree )
{
    struct package_file_tree_entry **links = tree->links;
    unsigned int i, count = tree->count;

    for (i = 0; i < count; ++i) links[i] = &tree->entries[i];
    qsort( links, count, sizeof(*links), compare_package_tree_id );
    for (i = 1; i < count; ++i)
        if (!compare_package_tree_id( &links[i - 1], &links[i] )) goto conflict;

    for (i = 1; i < count; ++i) links[i - 1] = &tree->entries[i];
    qsort( links, count - 1, sizeof(*links), compare_package_tree_name );
    for (i = 1; i < count - 1; ++i)
        if (!compare_package_tree_name( &links[i - 1], &links[i] )) goto conflict;
    return true;

conflict:
    set_error( STATUS_FILE_LOCK_CONFLICT );
    return false;
}

/* Entry paths borrow the plan buffer for the duration of this dispatch.
 * catalog_path is from the validated target catalog image. */
static struct package_file_tree *prepare_package_file_tree_limited( const void *data, data_size_t size,
                                                                    const WCHAR *catalog_path, size_t path_length,
                                                                    unsigned int *entries, size_t *images,
                                                                    bool defer_cuts )
{
    struct appx_file_plan_entry decoded;
    struct appx_file_plan_view plan;
    struct package_file_tree *tree;
    unsigned int i;

    if (!appx_file_plan_begin( data, size, &plan ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return NULL;
    }
    if (plan.header.count > *entries)
    {
        set_error( STATUS_BUFFER_OVERFLOW );
        return NULL;
    }
    *entries -= plan.header.count;
    if (!(tree = alloc_package_file_tree( plan.header.count ))) return NULL;
    if (!set_package_drive_path( &tree->drive, catalog_path, path_length )) goto failed;
    if (plan.header.outside_parent)
    {
        decoded = (struct appx_file_plan_entry){.header = {.file = plan.header.outside_parent,
                   .flags = APPX_FILE_PLAN_DIRECTORY, .witness_size = plan.header.outside_witness_size},
                   .witness = plan.outside_witness};
        if (!prepare_package_file_entry( &decoded, &tree->outside ) ||
            !retain_package_tree_image( &tree->outside, images )) goto failed;
    }
    for (i = 0; i < tree->count; ++i)
    {
        struct package_file_preparation *file = &tree->entries[i].file;

        if (!appx_file_plan_next( &plan.cursor, &decoded ))
        {
            set_error( STATUS_INVALID_PARAMETER );
            goto failed;
        }
        if (!set_package_tree_entry( tree, i, decoded.header.parent, decoded.header.flags,
                                     decoded.path, decoded.header.path_size ) ||
            !prepare_package_file_entry( &decoded, file ) ||
            !retain_package_tree_image( file, images ) ||
            (!defer_cuts && !check_package_tree_cut( tree, i, &file->before, file->after, file->after_size )))
            goto failed;
    }
    if (!index_package_tree( tree ) || !verify_package_file_tree( tree, true )) goto failed;
    return tree;

failed:
    release_package_file_tree( tree );
    return NULL;
}

struct package_file_tree *prepare_package_file_tree( const void *data, data_size_t size,
                                                     const WCHAR *catalog_path, size_t path_length )
{
    unsigned int entries = APPX_FILE_PLAN_MAX_ENTRIES;
    size_t images = APPX_RECOVERY_MAX_BYTES;

    return prepare_package_file_tree_limited( data, size, catalog_path, path_length, &entries, &images, false );
}

bool get_package_file_tree_identity( struct package_file_tree *tree, struct package_file_identity *drive,
                                     struct package_file_identity *root )
{
    const struct package_file_preparation *parent = tree->outside.object ? &tree->outside : NULL;

    if (!verify_package_drive_locator_mode( &tree->drive, &tree->entries[0].file, parent, &tree->drive.identity,
                                            NULL, true )) return false;
    *drive = tree->drive.identity;
    *root = tree->entries[0].file.before.identity;
    return true;
}

#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && defined(O_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM)
static bool read_package_image_header( int fd, void *data, size_t size, off_t offset )
{
    ssize_t ret;

    do ret = pread( fd, data, size, offset );
    while (ret == -1 && errno == EINTR);
    if (ret == (ssize_t)size) return true;
    if (ret == -1) file_set_error();
    else set_error( STATUS_INVALID_IMAGE_FORMAT );
    return false;
}

static bool verify_package_member_image( int fd, off_t size )
{
    const size_t fixed = offsetof( IMAGE_NT_HEADERS64, OptionalHeader.DataDirectory );
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    off_t offset;

    if (!read_package_image_header( fd, &dos, sizeof(dos), 0 )) return false;
    offset = dos.e_lfanew;
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || offset < (off_t)sizeof(dos) || offset >= RTL_IMAGE_MAX_DOS_HEADER ||
        offset > size || size - offset < (off_t)fixed) goto invalid;
    if (!read_package_image_header( fd, &nt, fixed, offset )) return false;
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC || !nt.FileHeader.NumberOfSections ||
        !(nt.FileHeader.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) ||
        (nt.FileHeader.Characteristics & IMAGE_FILE_DLL) ||
        nt.FileHeader.SizeOfOptionalHeader < fixed - offsetof( IMAGE_NT_HEADERS64, OptionalHeader ) ||
        nt.OptionalHeader.NumberOfRvaAndSizes >
        (nt.FileHeader.SizeOfOptionalHeader - (fixed - offsetof( IMAGE_NT_HEADERS64, OptionalHeader ))) /
        sizeof(IMAGE_DATA_DIRECTORY)) goto invalid;
    offset += offsetof( IMAGE_NT_HEADERS64, OptionalHeader ) + nt.FileHeader.SizeOfOptionalHeader;
    if (offset > size || nt.FileHeader.NumberOfSections > (size - offset) / sizeof(IMAGE_SECTION_HEADER)) goto invalid;
    return true;

invalid:
    set_error( STATUS_INVALID_IMAGE_FORMAT );
    return false;
}
#endif

static bool verify_package_executable_at( const struct package_file_preparation *root, struct file *file,
                                          const WCHAR *path, size_t length, struct package_file_identity *identity )
{
#if defined(__linux__) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && defined(O_PATH) && \
    defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && defined(HAVE_STRUCT_STAT_ST_CTIM) && \
    !defined(WORDS_BIGENDIAN)
    struct package_file_image image = {0};
    char relative[APPX_FILE_PLAN_MAX_PATH + 1], case_path[APPX_FILE_PLAN_MAX_PATH + 1];
    int fd;

    if (!set_package_relative_path( relative, sizeof(relative) - 1, path, length, NULL ))
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }
    if ((fd = get_file_unix_fd( file )) == -1) return false;
    if (fstat( fd, &image.stat ) == -1)
    {
        file_set_error();
        return false;
    }
    if (!S_ISREG(image.stat.st_mode) || image.stat.st_nlink != 1)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return false;
    }
    if (!capture_package_file_identity( fd, &image ) ||
        !verify_package_file_locator_mode( root->unix_fd, &root->before, fd, &image, relative, length, false, case_path ) ||
        !verify_package_member_image( fd, image.stat.st_size ) ||
        !verify_package_whole_locator( root->unix_fd, &root->before, &image, case_path, length ))
        return false;
    *identity = image.identity;
    return true;
#else
    set_error( STATUS_NOT_SUPPORTED );
    return false;
#endif
}

bool verify_package_executable_member( const struct package_file_tree *tree, obj_handle_t handle,
                                       const WCHAR *path, size_t length, struct package_file_identity *identity )
{
    struct file *file;
    bool valid;

    if (!(file = get_file_obj( current->process, handle, FILE_READ_DATA | FILE_READ_ATTRIBUTES | FILE_EXECUTE )))
        return false;
    valid = verify_package_executable_at( &tree->entries[0].file, file, path, length, identity );
    release_object( file );
    return valid;
}

bool verify_loose_package_image( struct dir *directory, const WCHAR *root_path, size_t root_length,
                                 const struct package_file_identity *drive_id, const struct package_file_identity *root_id,
                                 struct file *image, const WCHAR *path, size_t length,
                                 const struct package_file_identity *member_id )
{
    struct package_file_preparation root = {0};
    struct package_drive_binding drive = {0};
    struct package_file_identity member;
    struct fd *fd;

    if (!set_package_drive_path( &drive, root_path, root_length )) return false;
    if (!(fd = get_obj_fd( (struct object *)directory ))) return false;
    root.unix_fd = get_unix_fd( fd );
    release_object( fd );
    if (root.unix_fd == -1) return false;
    if (fstat( root.unix_fd, &root.before.stat ) == -1)
    {
        file_set_error();
        return false;
    }
    if (!capture_package_file_identity( root.unix_fd, &root.before )) return false;
    if (!S_ISDIR(root.before.stat.st_mode) || !package_file_identity_matches( &root.before.identity, root_id ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    if (!verify_package_drive_locator_mode( &drive, &root, NULL, drive_id, NULL, true ) ||
        !verify_package_executable_at( &root, image, path, length, &member )) return false;
    if (package_file_identity_matches( &member, member_id )) return true;
    set_error( STATUS_FILE_LOCK_CONFLICT );
    return false;
}

static bool verify_package_file_image( int fd, const struct package_file_image *expected, bool present,
                                       const unsigned char *xattr, size_t size )
{
    struct package_file_image current;
    bool matches;

    if (!capture_package_file_image( fd, &current )) return false;
    matches = package_file_identity_matches( &current.identity, &expected->identity ) &&
              package_file_owner_matches( &current.stat, &expected->stat ) &&
              current.stat.st_mode == expected->stat.st_mode && package_xattr_matches( &current, present, xattr, size );
    free( current.xattr );
    if (!matches) set_error( STATUS_FILE_LOCK_CONFLICT );
    return matches;
}

static bool verify_package_file_state( const struct package_file_preparation *file, bool applied )
{
    const struct package_file_image *before = &file->before;

    if (applied && file->after)
        return verify_package_file_image( file->unix_fd, before, true, file->after, file->after_size );
    return verify_package_file_image( file->unix_fd, before, before->xattr_present, before->xattr, before->xattr_size );
}

static bool verify_package_file_tree_state( struct package_file_tree *tree, bool applied )
{
    unsigned int i;

    if (!verify_package_file_tree( tree, false )) return false;
    if (tree->outside.object && !verify_package_file_state( &tree->outside, applied )) return false;
    for (i = 0; i < tree->count; ++i)
        if (!verify_package_file_state( &tree->entries[i].file, applied )) return false;
    return true;
}

static bool apply_package_file_tree_dacls( struct package_file_tree *tree )
{
    unsigned int i;

    for (i = 0; i < tree->count; ++i)
    {
        const struct package_file_preparation *file = &tree->entries[i].file;
        const struct package_dacl_update update = {&file->before, file->after, file->after_size};

        if (file->after && !update_package_file_dacl( file->unix_fd, &update, false )) return false;
    }
    return true;
}

bool apply_package_file_tree( struct package_file_tree *tree )
{
    return verify_package_file_tree_state( tree, false ) && apply_package_file_tree_dacls( tree ) &&
           verify_package_file_tree_state( tree, true );
}

#define PACKAGE_FILE_RECORD_VERSION 1u

/* Server-private disk record. The native-endian version must match, just as
 * the raw WINESECURITY bytes are native-endian. Never persist an fd, pointer,
 * struct stat, or the mount number from a live traversal. */
struct package_file_record_header
{
    UINT32 version, count, has_outside, drive, path_size;
    struct package_file_identity anchor;
};

struct package_file_record_entry
{
    UINT32 parent, flags, path_size, mode, uid, gid, links, before_present, before_size, after_size;
    struct package_file_identity identity;
};

C_ASSERT( sizeof(struct package_file_identity) == APPX_FILE_CONTAINED_ANCHOR_SIZE );
C_ASSERT( sizeof(struct package_file_record_header) == 168 );
C_ASSERT( sizeof(struct package_file_record_entry) == 188 );
C_ASSERT( sizeof(struct appx_reopen_entry) == 16 );

struct package_file_record_entry_view
{
    struct package_file_record_entry entry;
    const void *path, *before, *after;
};

struct package_file_record_view
{
    struct package_file_record_header header;
    const void *path;
    struct package_file_record_entry_view outside;
    struct appx_file_plan_cursor entries;
};

static size_t package_record_extent( size_t len )
{
    return (len + 3) & ~(size_t)3;
}

static size_t package_record_entry_extent( const struct package_file_preparation *file, unsigned int path_size )
{
    return sizeof(struct package_file_record_entry) + package_record_extent( path_size ) +
           package_record_extent( file->before.xattr_size ) + package_record_extent( file->after_size );
}

static void write_package_record_bytes( unsigned char **cursor, const void *data, size_t len )
{
    if (len) memcpy( *cursor, data, len );
    *cursor += package_record_extent( len );
}

static void write_package_record_entry( unsigned char **cursor, const struct package_file_preparation *file,
                                        unsigned int parent, unsigned int flags, const char *path, unsigned int len )
{
    struct package_file_record_entry entry =
    {
        .parent = parent, .flags = flags, .path_size = len, .mode = file->before.stat.st_mode,
        .uid = file->before.stat.st_uid, .gid = file->before.stat.st_gid, .links = file->before.stat.st_nlink,
        .before_present = file->before.xattr_present, .before_size = file->before.xattr_size,
        .after_size = file->after_size, .identity = file->before.identity
    };

    write_package_record_bytes( cursor, &entry, sizeof(entry) );
    write_package_record_bytes( cursor, path, len );
    write_package_record_bytes( cursor, file->before.xattr, file->before.xattr_size );
    write_package_record_bytes( cursor, file->after, file->after_size );
}

static bool package_record_stat_fits( const struct stat *st )
{
    return st->st_mode == (UINT32)st->st_mode && st->st_uid == (UINT32)st->st_uid &&
           st->st_gid == (UINT32)st->st_gid && st->st_nlink == (UINT32)st->st_nlink;
}

/* Only preflighted, server-observed images may reach this encoder. The
 * enclosing checked hive transaction reserves space for its catalog data. */
unsigned char *serialize_package_file_tree( const struct package_file_tree *tree, data_size_t maximum,
                                            data_size_t *size )
{
    const struct package_file_record_header header =
    {
        .version = PACKAGE_FILE_RECORD_VERSION, .count = tree->count, .has_outside = !!tree->outside.object,
        .drive = tree->drive.drive[0], .path_size = tree->drive.length, .anchor = tree->drive.identity
    };
    const struct package_file_tree_entry *entry;
    size_t total = sizeof(header) + package_record_extent( header.path_size );
    unsigned char *data, *cursor;
    unsigned int i;

    if (header.has_outside)
    {
        if (!package_record_stat_fits( &tree->outside.before.stat )) goto unsupported;
        total += package_record_entry_extent( &tree->outside, 0 );
    }
    for (i = 0; i < tree->count; ++i)
    {
        entry = &tree->entries[i];
        if (!package_record_stat_fits( &entry->file.before.stat )) goto unsupported;
        total += package_record_entry_extent( &entry->file, entry->path_size );
    }
    if (total > maximum || total > APPX_RECOVERY_MAX_BYTES)
    {
        set_error( STATUS_BUFFER_OVERFLOW );
        return NULL;
    }
    if (!(data = calloc( 1, total )))
    {
        set_error( STATUS_NO_MEMORY );
        return NULL;
    }
    cursor = data;
    write_package_record_bytes( &cursor, &header, sizeof(header) );
    write_package_record_bytes( &cursor, tree->drive.path, header.path_size );
    if (header.has_outside)
        write_package_record_entry( &cursor, &tree->outside, APPX_FILE_PLAN_NO_PARENT,
                                    APPX_FILE_PLAN_DIRECTORY, NULL, 0 );
    for (i = 0; i < tree->count; ++i)
    {
        entry = &tree->entries[i];
        write_package_record_entry( &cursor, &entry->file, entry->parent, entry->flags, entry->path, entry->path_size );
    }
    *size = total;
    return data;

unsupported:
    set_error( STATUS_NOT_SUPPORTED );
    return NULL;
}

static bool valid_package_record_identity( const struct package_file_identity *id )
{
    return id->handle_size && id->handle_size <= sizeof(id->handle);
}

static bool read_package_record_entry( struct appx_file_plan_cursor *cursor,
                                       struct package_file_record_entry_view *view )
{
    struct appx_file_plan_cursor next = *cursor;
    struct package_file_record_entry_view decoded;
    struct package_file_record_entry *entry = &decoded.entry;
    const void *header;

    if (!appx_file_plan_take( &next, sizeof(*entry), &header )) return false;
    memcpy( entry, header, sizeof(*entry) );
    if (!valid_package_record_identity( &entry->identity ) || !entry->links ||
        (entry->flags & ~(APPX_FILE_PLAN_DIRECTORY | APPX_FILE_PLAN_ENUMERATED)) ||
        ((entry->flags & APPX_FILE_PLAN_DIRECTORY) ? !S_ISDIR(entry->mode) :
                                                   !S_ISREG(entry->mode) || entry->links != 1) ||
        ((entry->flags & APPX_FILE_PLAN_ENUMERATED) && !(entry->flags & APPX_FILE_PLAN_DIRECTORY)) ||
        entry->before_present > 1 || (!entry->before_present && entry->before_size) ||
        entry->path_size > APPX_FILE_PLAN_MAX_PATH || entry->before_size > PACKAGE_FILE_XATTR_MAX ||
        entry->after_size > PACKAGE_FILE_XATTR_MAX) return false;
    if (!appx_file_plan_take( &next, entry->path_size, &decoded.path ) ||
        (entry->path_size && memchr( decoded.path, 0, entry->path_size )) ||
        !appx_file_plan_take( &next, entry->before_size, &decoded.before ) ||
        !appx_file_plan_take( &next, entry->after_size, &decoded.after )) return false;
    *cursor = next;
    *view = decoded;
    return true;
}

/* Validate the complete record before returning any slices. The replay
 * consumer must still compare every identity, mode and applicable live
 * image against this record before attempting to restore anything. */
static bool read_package_file_record( const void *data, data_size_t size, struct package_file_record_view *view )
{
    struct package_file_record_view decoded = {0};
    struct package_file_record_header *header = &decoded.header;
    struct package_file_record_entry_view file;
    struct appx_file_plan_cursor cursor = {.data = data, .remaining = size};
    const void *bytes;
    unsigned int i;

    if (!data || (ULONG_PTR)data % 4 || size > APPX_RECOVERY_MAX_BYTES ||
        !appx_file_plan_take( &cursor, sizeof(*header), &bytes ))
        return false;
    memcpy( header, bytes, sizeof(*header) );
    if (header->version != PACKAGE_FILE_RECORD_VERSION || !header->count || header->count > APPX_FILE_PLAN_MAX_ENTRIES ||
        header->has_outside > 1 || header->drive < 'a' || header->drive > 'z' ||
        !valid_package_record_identity( &header->anchor ) || !header->path_size ||
        header->path_size > APPX_FILE_PLAN_MAX_PATH ||
        !appx_file_plan_take( &cursor, header->path_size, &decoded.path ) ||
        memchr( decoded.path, 0, header->path_size )) return false;
    if (header->has_outside &&
        (!read_package_record_entry( &cursor, &decoded.outside ) ||
         decoded.outside.entry.parent != APPX_FILE_PLAN_NO_PARENT ||
         decoded.outside.entry.flags != APPX_FILE_PLAN_DIRECTORY || decoded.outside.entry.path_size ||
         decoded.outside.entry.after_size)) return false;
    decoded.entries = cursor;
    for (i = 0; i < header->count; ++i)
    {
        if (!read_package_record_entry( &cursor, &file )) return false;
        if (i ? (file.entry.parent >= i || !file.entry.path_size) :
                (file.entry.parent != APPX_FILE_PLAN_NO_PARENT || file.entry.path_size ||
                 !(file.entry.flags & APPX_FILE_PLAN_DIRECTORY))) return false;
    }
    if (cursor.remaining) return false;
    *view = decoded;
    return true;
}

bool match_package_file_record_identity( const void *record, data_size_t size,
                                         const struct package_file_identity *drive,
                                         const struct package_file_identity *root )
{
    struct package_file_record_view view;
    struct package_file_record_entry_view entry;

    if (read_package_file_record( record, size, &view ) && read_package_record_entry( &view.entries, &entry ) &&
        !memcmp( &view.header.anchor, drive, sizeof(*drive) ) &&
        !memcmp( &entry.entry.identity, root, sizeof(*root) )) return true;
    set_error( STATUS_DATA_ERROR );
    return false;
}

/* The install commit keeps names and persistent identities without the
 * ACL rollback images. */
unsigned char *make_package_install_inventory( const void *record, data_size_t size, data_size_t *out_size )
{
    struct package_file_record_view view;
    struct package_file_record_entry_view entry;
    unsigned char *data, *cursor;
    unsigned int i;

    if (!read_package_file_record( record, size, &view ) || view.header.has_outside)
    {
        set_error( STATUS_DATA_ERROR );
        return NULL;
    }
    if (!(data = calloc( 1, size )))
    {
        set_error( STATUS_NO_MEMORY );
        return NULL;
    }
    cursor = data;
    write_package_record_bytes( &cursor, &view.header, sizeof(view.header) );
    write_package_record_bytes( &cursor, view.path, view.header.path_size );
    for (i = 0; i < view.header.count; ++i)
    {
        if (!read_package_record_entry( &view.entries, &entry ))
        {
            free( data );
            set_error( STATUS_DATA_ERROR );
            return NULL;
        }
        entry.entry.before_present = entry.entry.before_size = entry.entry.after_size = 0;
        write_package_record_bytes( &cursor, &entry.entry, sizeof(entry.entry) );
        write_package_record_bytes( &cursor, entry.path, entry.entry.path_size );
    }
    *out_size = cursor - data;
    return data;
}

static bool match_package_file_record_path( const struct package_file_record_view *record,
                                            const WCHAR *path, size_t length,
                                            struct package_drive_binding *drive )
{
    if (!set_package_drive_path( drive, path, length )) return false;
    if ((unsigned int)drive->drive[0] != record->header.drive || drive->length != record->header.path_size ||
        memcmp( drive->path, record->path, drive->length ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    drive->identity = record->header.anchor;
    return true;
}

bool inspect_contained_package_file_record( const void *record, data_size_t size, const WCHAR *catalog_path,
                                            size_t path_length, unsigned char *directories, unsigned int capacity,
                                            unsigned int *count )
{
    struct package_file_record_view decoded;
    struct package_file_record_entry_view file;
    struct package_drive_binding drive;
    struct package_tree_edge *edges;
    unsigned int i, offset;

    if (!directories || !read_package_file_record( record, size, &decoded ) ||
        decoded.header.count > capacity || !valid_package_file_drive_anchor( &decoded.header.anchor ))
    {
        set_error( STATUS_DATA_ERROR );
        return false;
    }
    if (!match_package_file_record_path( &decoded, catalog_path, path_length, &drive )) return false;
    if (!(edges = mem_alloc( decoded.header.count * sizeof(*edges) ))) return false;
    for (i = 0; i < decoded.header.count; ++i)
    {
        struct package_tree_edge *edge = &edges[i];

        if (!read_package_record_entry( &decoded.entries, &file )) break;
        *edge = (struct package_tree_edge){ file.path, file.entry.path_size, file.entry.flags, 0 };
        if (i)
        {
            const struct package_tree_edge *parent = &edges[file.entry.parent];

            if (!get_package_tree_edge_offset( parent, edge->path, edge->path_size, &offset )) break;
            edge->depth = parent->depth + 1;
        }
        directories[i] = !!(file.entry.flags & APPX_FILE_PLAN_DIRECTORY);
    }
    free( edges );
    if (i != decoded.header.count)
    {
        set_error( STATUS_DATA_ERROR );
        return false;
    }
    *count = i;
    return true;
}

struct package_file_restore
{
    struct package_file_image original;
    const unsigned char *after;
    size_t after_size;
};

/* A decoded record borrows its images from the admitted private hive.
 * Only retain the freshly reopened handle and its live image. */
static bool prepare_package_file_restore( const struct package_file_record_entry_view *record, obj_handle_t handle,
                                          struct package_file_preparation *live_out, struct package_file_restore *out )
{
    const struct package_file_record_entry *entry = &record->entry;
    struct package_file_preparation file = {0};
    struct package_file_restore restore = {0};
    struct package_file_image *live = &file.before, *original = &restore.original;
    const struct security_descriptor *observed, *before;
    struct security_descriptor *live_fallback = NULL, *original_fallback = NULL;
    struct token *token = current->process->token;
    unsigned int access = package_file_plan_access( entry->flags, !!entry->after_size );
    bool matched_before, matched_after, temporary;

    if (current->token || !equal_sid( token_get_user( token ), &local_user_sid ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return false;
    }
    if (!snapshot_package_file_handle( handle, entry->flags, access, &file )) goto failed;
    if (!package_file_identity_matches( &live->identity, &entry->identity ) ||
        live->stat.st_uid != entry->uid || live->stat.st_gid != entry->gid ||
        live->stat.st_nlink != entry->links) goto conflict;

    original->identity = entry->identity;
    original->stat.st_mode = entry->mode;
    original->stat.st_uid = entry->uid;
    original->stat.st_gid = entry->gid;
    original->stat.st_nlink = entry->links;
    original->xattr_present = entry->before_present;
    original->xattr_size = entry->before_size;
    original->xattr = (unsigned char *)record->before; /* Borrowed, never updated or freed. */
    restore.after = record->after;
    restore.after_size = entry->after_size;

    matched_before = package_xattr_matches( live, original->xattr_present, original->xattr, original->xattr_size );
    matched_after = restore.after_size && package_xattr_matches( live, true, restore.after, restore.after_size );
    temporary = restore.after_size && !(entry->mode & (S_IWUSR | S_ISUID | S_ISGID)) &&
                entry->uid == geteuid() && live->stat.st_mode == (entry->mode | S_IWUSR) &&
                !package_xattr_matches( original, true, restore.after, restore.after_size );
    if ((!matched_before && !matched_after) || (live->stat.st_mode != entry->mode && !temporary)) goto conflict;

    if (!(observed = package_file_effective_sd( live, token, &live_fallback )) ||
        !check_package_file_access( token, observed, access )) goto failed;
    before = observed;
    if (restore.after_size)
    {
        if (!(before = package_file_effective_sd( original, token, &original_fallback )) ||
            !check_package_file_access( token, before, access ) ||
            !check_package_file_update_access( original, before, restore.after, restore.after_size, token, access ))
            goto failed;
    }
    set_package_file_cut( &file, before );

    free( original_fallback );
    free( live_fallback );
    *live_out = file;
    *out = restore;
    return true;

conflict:
    set_error( STATUS_FILE_LOCK_CONFLICT );
failed:
    free( original_fallback );
    free( live_fallback );
    release_package_file_preparation( &file );
    return false;
}

struct package_reopen_item
{
    struct appx_reopen_entry entry;
    const char *path;
    unsigned int path_size;
};

static int compare_package_reopen_items( const void *left, const void *right )
{
    const struct package_reopen_item *a = left, *b = right;
    int order;

    if (a->entry.parent != b->entry.parent) return a->entry.parent < b->entry.parent ? -1 : 1;
    order = memcmp( a->path, b->path, min( a->path_size, b->path_size ) );
    if (order) return order;
    return (a->path_size > b->path_size) - (a->path_size < b->path_size);
}

static struct appx_reopen_entry *get_package_reopen_entries( const struct package_file_record_view *record )
{
    const unsigned int count = record->header.count;
    struct appx_file_plan_cursor cursor = record->entries;
    struct package_file_record_entry_view view;
    struct appx_reopen_entry *entries = NULL;
    struct package_reopen_item *items;
    unsigned int i;

    if (!(items = mem_alloc( count * sizeof(*items) ))) return NULL;
    for (i = 0; i < count; ++i)
    {
        if (!read_package_record_entry( &cursor, &view ))
        {
            set_error( STATUS_DATA_ERROR );
            goto done;
        }
        items[i] = (struct package_reopen_item)
        {
            { i, view.entry.parent, view.entry.flags, package_file_plan_access( view.entry.flags, !!view.entry.after_size ) },
            view.path, view.entry.path_size
        };
    }
    qsort( items + 1, count - 1, sizeof(*items), compare_package_reopen_items );
    if ((entries = mem_alloc( count * sizeof(*entries) )))
        for (i = 0; i < count; ++i) entries[i] = items[i].entry;

done:
    free( items );
    return entries;
}

bool describe_package_file_record( const void *record, data_size_t size, const WCHAR *catalog_path,
                                   size_t path_length, obj_handle_t root, unsigned int *count,
                                   unsigned int *has_outside, unsigned int *root_access,
                                   struct appx_reopen_entry **entries )
{
    struct package_file_record_view decoded;
    struct package_file_record_entry_view view;
    struct package_file_restore restore;
    struct package_drive_binding drive;
    struct appx_file_plan_cursor cursor;
    struct appx_reopen_entry *topology = NULL;
    struct package_file_tree *tree;
    bool valid;

    if (!read_package_file_record( record, size, &decoded ))
    {
        set_error( STATUS_DATA_ERROR );
        return false;
    }
    if (!match_package_file_record_path( &decoded, catalog_path, path_length, &drive )) return false;
    cursor = decoded.entries;
    if (!read_package_record_entry( &cursor, &view ))
    {
        set_error( STATUS_DATA_ERROR );
        return false;
    }
    if (root)
    {
        /* Do not describe descendants until the caller has reopened the
         * saved root with its ordinary Windows rights on the same drive. */
        if (!(tree = alloc_package_file_tree( 1 ))) return false;
        tree->drive = drive;
        valid = prepare_package_file_restore( &view, root, &tree->entries[0].file, &restore ) &&
                verify_package_tree_drive( tree, false );
        release_package_file_tree( tree );
        if (!valid || !(topology = get_package_reopen_entries( &decoded ))) return false;
    }

    *count = decoded.header.count;
    *has_outside = decoded.header.has_outside;
    *root_access = package_file_plan_access( view.entry.flags, !!view.entry.after_size );
    *entries = topology;
    return true;
}

struct package_tree_restore
{
    struct package_file_tree *tree;
    struct package_file_restore entries[];
};

static void release_package_tree_restore( struct package_tree_restore *restore )
{
    release_package_file_tree( restore->tree );
    free( restore );
}

/* The caller owns the admitted record throughout the dispatch. Bind and
 * validate all supplied objects before changing the first descriptor. */
static struct package_tree_restore *prepare_package_tree_restore( const void *record, data_size_t size,
                                                                  const WCHAR *catalog_path, size_t path_length,
                                                                  obj_handle_t outside, const obj_handle_t *handles,
                                                                  unsigned int count, size_t *remaining,
                                                                  bool defer_cuts )
{
    struct package_file_record_view decoded;
    struct package_file_record_entry_view entry;
    struct package_file_tree *tree;
    struct package_file_restore outside_image;
    struct package_tree_restore *restore;
    unsigned int i;

    if (!read_package_file_record( record, size, &decoded ))
    {
        set_error( STATUS_DATA_ERROR );
        return NULL;
    }
    if (!handles || count != decoded.header.count || !!outside != decoded.header.has_outside)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return NULL;
    }
    if (!(tree = alloc_package_file_tree( count ))) return NULL;
    if (!(restore = mem_alloc( sizeof(*restore) + count * sizeof(*restore->entries) )))
    {
        release_package_file_tree( tree );
        return NULL;
    }
    restore->tree = tree;
    if (!match_package_file_record_path( &decoded, catalog_path, path_length, &tree->drive )) goto done;
    if (outside && (!prepare_package_file_restore( &decoded.outside, outside, &tree->outside, &outside_image ) ||
                    !retain_package_tree_image( &tree->outside, remaining ))) goto done;
    for (i = 0; i < count; ++i)
    {
        struct package_file_preparation *file = &tree->entries[i].file;

        if (!read_package_record_entry( &decoded.entries, &entry ))
        {
            set_error( STATUS_DATA_ERROR );
            goto done;
        }
        if (!set_package_tree_entry( tree, i, entry.entry.parent, entry.entry.flags, entry.path, entry.entry.path_size ) ||
            !prepare_package_file_restore( &entry, handles[i], file, &restore->entries[i] ) ||
            !retain_package_tree_image( file, remaining ) ||
            (!defer_cuts && !check_package_tree_cut( tree, i, &restore->entries[i].original,
                                                      restore->entries[i].after, restore->entries[i].after_size )))
            goto done;
    }
    if (!index_package_tree( tree ) || !verify_package_file_tree_state( tree, false )) goto done;

    return restore;

done:
    release_package_tree_restore( restore );
    return NULL;
}

static bool apply_package_tree_restore( struct package_tree_restore *restore )
{
    struct package_file_tree *tree = restore->tree;
    unsigned int i;

    for (i = tree->count; i-- > 0;)
    {
        const struct package_file_restore *file = &restore->entries[i];
        const struct package_dacl_update update = {&file->original, file->after, file->after_size};

        if (file->after_size && !update_package_file_dacl( tree->entries[i].file.unix_fd, &update, true )) return false;
    }

    return true;
}

static bool verify_package_tree_restore( struct package_tree_restore *restore )
{
    struct package_file_tree *tree = restore->tree;
    unsigned int i;

    if (!verify_package_file_tree( tree, false )) return false;
    if (tree->outside.object && !verify_package_file_state( &tree->outside, false )) return false;
    for (i = 0; i < tree->count; ++i)
    {
        const struct package_file_image *original = &restore->entries[i].original;

        if (!verify_package_file_image( tree->entries[i].file.unix_fd, original, original->xattr_present,
                                        original->xattr, original->xattr_size )) return false;
    }
    return true;
}

/* The caller has checked catalog authority and synced any preceding
 * publication. Keep the record pending on failure. */
bool restore_package_file_tree( const void *record, data_size_t size, const WCHAR *catalog_path, size_t path_length,
                                obj_handle_t outside, const obj_handle_t *handles, unsigned int count )
{
    struct package_tree_restore *restore;
    size_t remaining = APPX_RECOVERY_MAX_BYTES;
    bool ok;

    if (!(restore = prepare_package_tree_restore( record, size, catalog_path, path_length, outside, handles, count,
                                                  &remaining, false )))
        return false;
    ok = apply_package_tree_restore( restore ) && verify_package_tree_restore( restore );
    release_package_tree_restore( restore );
    return ok;
}


#if defined(__linux__) && defined(SYS_renameat2) && defined(SYS_name_to_handle_at) && defined(AT_EMPTY_PATH) && \
    defined(O_PATH) && defined(HAVE_SYS_VFS_H) && defined(HAVE_FSTATFS) && defined(HAVE_SYS_XATTR_H) && \
    defined(HAVE_STRUCT_STAT_ST_CTIM)
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE 1
#endif

struct package_install_files
{
    int target, stage;
    struct package_file_image anchor;
};

static bool inspect_install_object( int fd, const struct package_file_image *anchor, bool directory,
                                    struct package_file_image *image )
{
    if (fstat( fd, &image->stat ) < 0)
    {
        file_set_error();
        return false;
    }
    if ((directory ? !S_ISDIR(image->stat.st_mode) :
         (!S_ISREG(image->stat.st_mode) || image->stat.st_nlink != 1)) ||
        image->stat.st_uid != geteuid() || (image->stat.st_mode & 0022))
    {
        set_error( STATUS_ACCESS_DENIED );
        return false;
    }
    if (!capture_package_file_identity( fd, image )) return false;
    if (anchor && (anchor->stat.st_dev != image->stat.st_dev || anchor->mount_id != image->mount_id))
    {
        set_error( STATUS_NOT_SAME_DEVICE );
        return false;
    }
    return verify_package_no_reparse( fd );
}

static DIR *open_install_listing( int parent )
{
    int fd;
    DIR *dir;

    if ((fd = openat( parent, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) < 0)
        file_set_error();
    else if ((dir = fdopendir( fd ))) return dir;
    else
    {
        file_set_error();
        close( fd );
    }
    return NULL;
}

/* Full package names are ASCII. Limit the installation roots to that namespace
 * so the ASCII Win32 name comparison does not miss a host spelling. */
static bool lookup_install_name( int parent, const char *name, bool *exists, unsigned int *available )
{
    struct dirent *entry;
    unsigned int remaining = APPX_FILE_PLAN_MAX_ENTRIES;
    DIR *dir;
    bool ok = true;

    *exists = false;
    if (!(dir = open_install_listing( parent ))) return false;
    for (;;)
    {
        const unsigned char *actual, *expected;

        errno = 0;
        if (!(entry = readdir( dir )))
        {
            if (errno)
            {
                file_set_error();
                ok = false;
            }
            break;
        }
        if (!remaining)
        {
            set_error( STATUS_BUFFER_OVERFLOW );
            ok = false;
            break;
        }
        --remaining;
        for (actual = (const unsigned char *)entry->d_name; *actual; ++actual)
            if (*actual >= 0x80) break;
        if (*actual)
        {
            set_error( STATUS_NOT_SUPPORTED );
            ok = false;
            break;
        }
        for (actual = (const unsigned char *)entry->d_name, expected = (const unsigned char *)name;
             *actual && package_ascii_lower(*actual) == package_ascii_lower(*expected); ++actual, ++expected) {}
        if (*actual || *expected) continue;
        if (strcmp( entry->d_name, name ))
        {
            set_error( STATUS_OBJECT_NAME_COLLISION );
            ok = false;
            break;
        }
        *exists = true;
    }
    closedir( dir );
    if (ok && available) *available = remaining;
    return ok;
}

static int open_install_directory( int parent, const char *name, const struct package_file_image *anchor,
                                   struct package_file_image *image )
{
    int fd;

    if ((fd = openat( parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC )) < 0)
        file_set_error();
    else if (inspect_install_object( fd, anchor, true, image )) return fd;
    else close( fd );
    return -1;
}

static void release_package_install_files( struct package_install_files *files )
{
    if (files->target >= 0) close( files->target );
    if (files->stage >= 0) close( files->stage );
    free( files );
}

/* A client resolves the configured prefix by pathname. Verify that its
 * spelling reaches our held directory without traversing a symlink or an
 * ancestor writable outside the prefix owner's trust boundary. */
static bool check_install_prefix( void )
{
    const char *part = config_dir_path;
    char name[PACKAGE_LOCATOR_COMPONENT_MAX + 1];
    struct stat actual, prefix;
    unsigned int depth = 0;
    size_t length;
    int fd, next;
    bool ok = false;

    if ((fd = open( "/", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) < 0)
    {
        file_set_error();
        return false;
    }
    for (;;)
    {
        if (fstat( fd, &actual ) < 0)
        {
            file_set_error();
            break;
        }
        if ((actual.st_uid && actual.st_uid != geteuid()) || (actual.st_mode & 0022))
        {
            set_error( STATUS_ACCESS_DENIED );
            break;
        }
        part += strspn( part, "/" );
        if (!*part)
        {
            if (fstat( config_dir_fd, &prefix ) < 0) file_set_error();
            else if (actual.st_uid != geteuid() || actual.st_dev != prefix.st_dev ||
                     actual.st_ino != prefix.st_ino) set_error( STATUS_ACCESS_DENIED );
            else ok = true;
            break;
        }
        length = strcspn( part, "/" );
        if (++depth > PACKAGE_LOCATOR_MAX_DEPTH || length > PACKAGE_LOCATOR_COMPONENT_MAX ||
            (length == 1 && part[0] == '.') || (length == 2 && part[0] == '.' && part[1] == '.'))
        {
            set_error( STATUS_ACCESS_DENIED );
            break;
        }
        memcpy( name, part, length );
        name[length] = 0;
        if ((next = openat( fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC )) < 0)
        {
            file_set_error();
            break;
        }
        close( fd );
        fd = next;
        part += length;
    }
    close( fd );
    return ok;
}

static struct package_install_files *open_install_locations( struct package_install_location *location,
                                                              bool recovering )
{
    static const char canonical_map[] = "../drive_c";
    char map[sizeof(canonical_map)];
    struct package_install_files *files;
    struct package_file_image drive, program, target, stage, dosdevices;
    int drive_fd = -1, devices_fd = -1, program_fd = -1;
    ssize_t map_size;
    bool found;

    if (!check_install_prefix() || !(files = mem_alloc( sizeof(*files) ))) return NULL;
    files->target = files->stage = -1;
    if ((devices_fd = open_install_directory( config_dir_fd, "dosdevices", NULL, &dosdevices )) < 0)
        goto failed;
    map_size = readlinkat( devices_fd, "c:", map, sizeof(map) );
    if (map_size < 0)
    {
        file_set_error();
        goto failed;
    }
    if (map_size != sizeof(canonical_map) - 1 || memcmp( map, canonical_map, map_size ))
    {
        set_error( STATUS_NOT_SUPPORTED );
        goto failed;
    }
    if ((drive_fd = open_install_directory( config_dir_fd, "drive_c", NULL, &drive )) < 0 ||
        !lookup_install_name( drive_fd, "Program Files", &found, NULL ) ||
        (program_fd = open_install_directory( drive_fd, "Program Files", &drive, &program )) < 0 ||
        !lookup_install_name( program_fd, "WindowsApps", &found, NULL ) ||
        (files->target = open_install_directory( program_fd, "WindowsApps", &drive, &target )) < 0 ||
        !lookup_install_name( files->target, ".wine-appx-stage", &found, NULL ) ||
        (files->stage = open_install_directory( files->target, ".wine-appx-stage", &drive, &stage )) < 0)
        goto failed;
    if (drive.identity.fs_type != PACKAGE_BTRFS_MAGIC)
    {
        set_error( STATUS_NOT_SUPPORTED );
        goto failed;
    }
    if ((stage.stat.st_mode & 0777) != 0700 ||
        (recovering && (!package_file_identity_matches( &drive.identity, &location->drive ) ||
                        !package_file_identity_matches( &target.identity, &location->final_parent ) ||
                        !package_file_identity_matches( &stage.identity, &location->stage_parent ))))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto failed;
    }
    *location = (struct package_install_location){drive.identity, target.identity, stage.identity};
    files->anchor = drive;
    close( program_fd );
    close( devices_fd );
    close( drive_fd );
    return files;

failed:
    if (program_fd >= 0) close( program_fd );
    if (devices_fd >= 0) close( devices_fd );
    if (drive_fd >= 0) close( drive_fd );
    release_package_install_files( files );
    return NULL;
}

static bool check_install_parent_handle( obj_handle_t handle, const struct package_file_image *anchor,
                                         const struct package_file_identity *identity )
{
    const unsigned int access = FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD;
    struct package_file_preparation parent = {0};
    struct security_descriptor *fallback = NULL;
    const struct security_descriptor *sd;
    struct token *token = current->process->token;
    bool ok = false;

    if (!snapshot_package_file_handle( handle, APPX_FILE_PLAN_DIRECTORY, access, &parent )) goto done;
    if (parent.before.mount_id != anchor->mount_id ||
        !package_file_identity_matches( &parent.before.identity, identity ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto done;
    }
    if (!(sd = package_file_effective_sd( &parent.before, token, &fallback ))) goto done;
    ok = check_package_file_access( token, sd, access );

done:
    free( fallback );
    release_package_file_preparation( &parent );
    return ok;
}

static bool rename_install_noreplace( int source, const char *old_name, int target, const char *new_name )
{
    if (syscall( SYS_renameat2, source, old_name, target, new_name, RENAME_NOREPLACE ) >= 0) return true;
    if (errno == ENOSYS || errno == EINVAL || errno == EOPNOTSUPP) set_error( STATUS_NOT_SUPPORTED );
    else file_set_error();
    return false;
}

static bool rename_install_entry( int source, int target, const struct package_install_files *files,
                                  const char *leaf, const struct package_file_identity *identity, bool *moved )
{
    struct package_file_image image;
    int fd;
    bool exists, same;

    if (!lookup_install_name( target, leaf, &exists, NULL )) return false;
    if (exists)
    {
        set_error( STATUS_OBJECT_NAME_COLLISION );
        return false;
    }
    if ((fd = open_install_directory( source, leaf, &files->anchor, &image )) < 0) return false;
    same = package_file_identity_matches( identity, &image.identity );
    close( fd );
    if (!same)
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    /* No other client request can run here. Same-UID host mutation is
     * outside this owned-prefix transaction. Never substitute plain rename. */
    if (!rename_install_noreplace( source, leaf, target, leaf )) return false;
    *moved = true;
    return sync_package_directory( source ) && sync_package_directory( target );
}

/* Native-endian, like the private install journal. The full Btrfs file
 * identities bind the claim to these directory generations across restarts. */
#define XATTR_APPX_STAGE XATTR_USER_PREFIX "WINEAPPXSTAGE"
#define APPX_STAGE_MARKER_VERSION 1

struct appx_stage_marker
{
    unsigned int version;
    struct package_file_identity parent, root;
    char leaf[APPX_INSTALL_LEAF_MAX + 1];
};

static void make_appx_sibling( char *name, const char *prefix, const unsigned char *nonce )
{
    static const char hex[] = "0123456789abcdef";
    unsigned int i;

    strcpy( name, prefix );
    name += strlen( prefix );
    for (i = 0; i < 16; ++i)
    {
        *name++ = hex[nonce[i] >> 4];
        *name++ = hex[nonce[i] & 15];
    }
    *name = 0;
}

static bool check_stage_tree_idle( int fd, const struct package_file_image *image,
                                  const struct package_file_image *anchor, unsigned int depth,
                                  unsigned int *remaining, bool empty )
{
    struct dirent *entry;
    DIR *dir;
    bool ok = false;

    if (!package_inode_is_idle( image->stat.st_dev, image->stat.st_ino ))
    {
        set_error( STATUS_SHARING_VIOLATION );
        return false;
    }
    if (!S_ISDIR(image->stat.st_mode)) return true;
    if (!(dir = open_install_listing( fd ))) return false;
    for (;;)
    {
        struct package_file_image child;
        struct stat stat;
        bool directory;
        int child_fd;

        errno = 0;
        if (!(entry = readdir( dir )))
        {
            if (errno) file_set_error();
            else ok = true;
            break;
        }
        if (!strcmp( entry->d_name, "." ) || !strcmp( entry->d_name, ".." )) continue;
        if (empty)
        {
            set_error( STATUS_DIRECTORY_NOT_EMPTY );
            break;
        }
        if (!*remaining || depth == PACKAGE_LOCATOR_MAX_DEPTH)
        {
            set_error( STATUS_BUFFER_OVERFLOW );
            break;
        }
        --*remaining;
        if (fstatat( fd, entry->d_name, &stat, AT_SYMLINK_NOFOLLOW ) < 0)
        {
            file_set_error();
            break;
        }
        directory = S_ISDIR(stat.st_mode);
        if (!directory && !S_ISREG(stat.st_mode))
        {
            set_error( STATUS_NOT_SUPPORTED );
            break;
        }
        if ((child_fd = openat( fd, entry->d_name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC |
                               (directory ? O_DIRECTORY : 0) )) < 0)
        {
            file_set_error();
            break;
        }
        if (!inspect_install_object( child_fd, anchor, directory, &child ) ||
            !check_stage_tree_idle( child_fd, &child, anchor, depth + 1, remaining, false ))
        {
            close( child_fd );
            break;
        }
        close( child_fd );
    }
    closedir( dir );
    return ok;
}

static bool validate_stage_marker( int fd, const struct appx_stage_marker *expected )
{
    struct appx_stage_marker marker;
    ssize_t size = fgetxattr( fd, XATTR_APPX_STAGE, &marker, sizeof(marker) );

    if (size < 0)
    {
        if (errno == ENODATA) set_error( STATUS_NOT_FOUND );
        else if (errno == ERANGE) set_error( STATUS_FILE_LOCK_CONFLICT );
        else file_set_xattr_error();
    }
    else if (size != sizeof(marker) || memcmp( &marker, expected, sizeof(marker) ))
        set_error( STATUS_FILE_LOCK_CONFLICT );
    else return true;
    return false;
}

unsigned int move_package_stage( obj_handle_t final_parent, obj_handle_t stage_parent, const char *leaf,
                                 file_pos_t file_id, const unsigned char *nonce, bool claim )
{
    struct appx_stage_marker marker = {.version = APPX_STAGE_MARKER_VERSION};
    char sibling[sizeof(".wine-appx-quarantine-") + 32];
    unsigned int remaining = APPX_FILE_PLAN_MAX_ENTRIES - 1, movement = APPX_STAGE_NO_MOVE;
    struct package_install_location location;
    struct package_install_files *files;
    struct package_file_image original, moved;
    const char *source, *target;
    int fd = -1, dest_fd = -1;
    bool exists;

    make_appx_sibling( sibling, claim ? ".wine-appx-build-" : ".wine-appx-quarantine-", nonce );
    source = claim ? sibling : leaf;
    target = claim ? leaf : sibling;

    if (!(files = open_install_locations( &location, false ))) return movement;
    if (!check_install_parent_handle( final_parent, &files->anchor, &location.final_parent ) ||
        !check_install_parent_handle( stage_parent, &files->anchor, &location.stage_parent ) ||
        !lookup_install_name( files->target, leaf, &exists, NULL )) goto done;
    if (exists)
    {
        set_error( STATUS_OBJECT_NAME_COLLISION );
        goto done;
    }
    if (!lookup_install_name( files->stage, source, &exists, NULL )) goto done;
    if (!exists)
    {
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        goto done;
    }
    if (!lookup_install_name( files->stage, target, &exists, NULL )) goto done;
    if (exists)
    {
        set_error( STATUS_OBJECT_NAME_COLLISION );
        goto done;
    }
    if ((fd = open_install_directory( files->stage, source, &files->anchor, &original )) < 0) goto done;
    if ((file_pos_t)original.stat.st_ino != file_id)
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto done;
    }
    marker.parent = location.stage_parent;
    marker.root = original.identity;
    strcpy( marker.leaf, leaf );
    if (!claim && !validate_stage_marker( fd, &marker )) goto done;
    if (!check_stage_tree_idle( fd, &original, &files->anchor, 0, &remaining, claim )) goto done;
    if (claim)
    {
        if (fsetxattr( fd, XATTR_APPX_STAGE, &marker, sizeof(marker), XATTR_CREATE ) < 0)
        {
            file_set_xattr_error();
            goto done;
        }
        if (!validate_stage_marker( fd, &marker ) || !sync_package_directory( fd )) goto done;
    }
    /* This dispatch excludes other Wine requests, and all stage inodes
     * were idle. The supported prefix excludes independent host writers. */
    if (!rename_install_noreplace( files->stage, source, files->stage, target )) goto done;
    movement = APPX_STAGE_MOVED_UNSYNCED;
    if (!lookup_install_name( files->stage, source, &exists, NULL )) goto done;
    if (exists)
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto done;
    }
    if (!lookup_install_name( files->stage, target, &exists, NULL )) goto done;
    if ((dest_fd = open_install_directory( files->stage, target, &files->anchor, &moved )) < 0) goto done;
    if (!package_file_identity_matches( &original.identity, &moved.identity ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto done;
    }
    if (sync_package_directory( files->stage )) movement = APPX_STAGE_MOVED_SYNCED;

done:
    if (dest_fd >= 0) close( dest_fd );
    if (fd >= 0) close( fd );
    release_package_install_files( files );
    return movement;
}



/* The journal records one exact plan relative to the private staging
 * path. Either physical location is legal during cold recovery. */
static size_t make_install_path( WCHAR *out, const char *leaf, bool staged )
{
    const char *root = staged ? "C:\\Program Files\\WindowsApps\\.wine-appx-stage\\" :
                                "C:\\Program Files\\WindowsApps\\";
    size_t length = 0;

    while (*root) out[length++] = *root++;
    while (*leaf) out[length++] = *leaf++;
    return length;
}

static bool install_name_state( const struct package_install_files *files, const char *leaf,
                                bool rollback, bool *staged )
{
    bool published;
    unsigned int stage_free, target_free;

    if (!lookup_install_name( files->stage, leaf, staged, &stage_free ) ||
        !lookup_install_name( files->target, leaf, &published, &target_free )) return false;
    if (!rollback && published)
    {
        set_error( STATUS_OBJECT_NAME_COLLISION );
        return false;
    }
    if (*staged == published)
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    if ((*staged && !rollback && !target_free) || (published && !stage_free))
    {
        set_error( STATUS_BUFFER_OVERFLOW );
        return false;
    }
    return true;
}

static int open_install_tree_entry( const struct package_install_files *files, const char *leaf,
                                    const struct package_file_tree *tree, unsigned int index, bool staged,
                                    struct package_file_image *image )
{
    const struct package_file_tree_entry *entry = &tree->entries[index];
    bool directory = entry->flags & APPX_FILE_PLAN_DIRECTORY;
    char name[PACKAGE_LOCATOR_COMPONENT_MAX + 1];
    struct stat stat;
    int fd, parent;

    if (index)
    {
        memcpy( name, entry->name, entry->name_size );
        name[entry->name_size] = 0;
        if (!entry->name_size || name[entry->name_size - 1] == '.' || name[entry->name_size - 1] == ' ' ||
            package_dos_device_component( name, entry->name_size ))
        {
            set_error( STATUS_INVALID_PARAMETER );
            return -1;
        }
        leaf = name;
        parent = tree->entries[entry->parent].file.unix_fd;
    }
    else parent = staged ? files->stage : files->target;
    if (fstatat( parent, leaf, &stat, AT_SYMLINK_NOFOLLOW ) < 0)
    {
        file_set_error();
        return -1;
    }
    if (directory ? !S_ISDIR(stat.st_mode) : !S_ISREG(stat.st_mode))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return -1;
    }
    if ((fd = openat( parent, leaf, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW |
                                   (directory ? O_DIRECTORY : 0) )) < 0)
        file_set_error();
    else if (inspect_install_object( fd, &files->anchor, directory, image )) return fd;
    else close( fd );
    return -1;
}

static bool complete_install_tree_entry( const struct package_file_tree_entry *entry )
{
    if ((entry->flags & APPX_FILE_PLAN_DIRECTORY) && !(entry->flags & APPX_FILE_PLAN_ENUMERATED))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }
    return true;
}

bool prepare_package_install( obj_handle_t final_parent, obj_handle_t stage_parent,
                              const char *leaf, const void *plan, data_size_t plan_size,
                              struct package_install_location *location, data_size_t limit,
                              unsigned char **record, data_size_t *record_size )
{
    struct package_install_files *files;
    struct package_file_tree *tree = NULL;
    struct package_file_image image;
    WCHAR path[MAX_PATH];
    struct package_file_preparation *root;
    size_t length = make_install_path( path, leaf, true );
    unsigned int i;
    int fd;
    bool staged;

    *record = NULL;
    *record_size = 0;
    if (!(files = open_install_locations( location, false ))) return false;
    if (!check_install_parent_handle( final_parent, &files->anchor, &location->final_parent ) ||
        !check_install_parent_handle( stage_parent, &files->anchor, &location->stage_parent ) ||
        !install_name_state( files, leaf, false, &staged ) ||
        !(tree = prepare_package_file_tree( plan, plan_size, path, length ))) goto done;
    root = &tree->entries[0].file;
    /* This lane admits a protected root only. Its DACL projection must
     * have the same meaning at either location without an outside witness. */
    if (tree->outside.object || !root->protected_dacl || !root->after_size ||
        !package_projected_dacl_protected( &root->before, root->after, root->after_size ) ||
        !package_file_identity_matches( &tree->drive.identity, &location->drive ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        goto done;
    }
    for (i = tree->count; i-- > 0;)
    {
        if (!complete_install_tree_entry( &tree->entries[i] ) ||
            (fd = open_install_tree_entry( files, leaf, tree, i, true, &image )) < 0) goto done;
        if (!package_file_identity_matches( &image.identity, &tree->entries[i].file.before.identity ))
        {
            close( fd );
            set_error( STATUS_FILE_LOCK_CONFLICT );
            goto done;
        }
        if (!sync_package_directory( fd ))
        {
            close( fd );
            goto done;
        }
        close( fd );
    }
    if (!sync_package_directory( files->stage ) || !sync_package_directory( files->target ) ||
        !verify_package_file_tree_state( tree, false )) goto done;
    *record = serialize_package_file_tree( tree, limit, record_size );

done:
    if (tree) release_package_file_tree( tree );
    release_package_install_files( files );
    return !!*record;
}

static bool capture_install_image( int fd, const struct package_file_record_entry_view *entry,
                                   struct package_file_preparation *file, struct package_file_restore *restore,
                                   bool rollback )
{
    const struct package_file_record_entry *expected = &entry->entry;
    struct package_file_image *original = &restore->original, *live = &file->before;
    bool matches_before, matches_after, temporary;

    file->unix_fd = fd;
    file->owns_unix_fd = true;
    if (!capture_package_file_image( fd, live )) return false;
    original->identity = expected->identity;
    original->stat.st_mode = expected->mode;
    original->stat.st_uid = expected->uid;
    original->stat.st_gid = expected->gid;
    original->stat.st_nlink = expected->links;
    original->xattr_present = expected->before_present;
    original->xattr_size = expected->before_size;
    original->xattr = (unsigned char *)entry->before;
    restore->after = entry->after;
    restore->after_size = expected->after_size;
    matches_before = package_xattr_matches( live, original->xattr_present, original->xattr, original->xattr_size );
    matches_after = rollback && restore->after_size &&
                    package_xattr_matches( live, true, restore->after, restore->after_size );
    temporary = rollback && restore->after_size && !(expected->mode & (S_IWUSR | S_ISUID | S_ISGID)) &&
                live->stat.st_mode == (expected->mode | S_IWUSR) &&
                !package_xattr_matches( original, true, restore->after, restore->after_size );
    if (!package_file_identity_matches( &live->identity, &original->identity ) ||
        !package_file_owner_matches( &live->stat, &original->stat ) || live->stat.st_nlink != expected->links ||
        (live->stat.st_mode != expected->mode && !temporary) || (!matches_before && !matches_after))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    return true;
}

static struct package_tree_restore *reopen_install_tree( const struct package_install_files *files,
                                                         const char *leaf, bool staged, bool rollback,
                                                         const void *record, data_size_t record_size )
{
    struct package_file_record_view decoded;
    struct package_file_record_entry_view entry;
    struct package_tree_restore *restore;
    struct package_file_tree *tree;
    struct package_file_image image;
    WCHAR path[MAX_PATH];
    unsigned int i;
    size_t length;
    int fd;

    if (!read_package_file_record( record, record_size, &decoded ) || decoded.header.has_outside)
    {
        set_error( STATUS_DATA_ERROR );
        return NULL;
    }
    if (!(restore = mem_alloc( sizeof(*restore) + decoded.header.count * sizeof(*restore->entries) ))) return NULL;
    if (!(restore->tree = tree = alloc_package_file_tree( decoded.header.count )))
    {
        free( restore );
        return NULL;
    }
    length = make_install_path( path, leaf, true );
    if (!match_package_file_record_path( &decoded, path, length, &tree->drive )) goto failed;
    if (!staged)
    {
        length = make_install_path( path, leaf, false );
        if (!set_package_drive_path( &tree->drive, path, length )) goto failed;
    }
    if (!package_file_identity_matches( &tree->drive.identity, &files->anchor.identity ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto failed;
    }
    for (i = 0; i < tree->count; ++i)
    {
        if (!read_package_record_entry( &decoded.entries, &entry ))
        {
            set_error( STATUS_DATA_ERROR );
            goto failed;
        }
        if (!set_package_tree_entry( tree, i, entry.entry.parent, entry.entry.flags, entry.path,
                                     entry.entry.path_size ) ||
            !complete_install_tree_entry( &tree->entries[i] ) ||
            (fd = open_install_tree_entry( files, leaf, tree, i, staged, &image )) < 0) goto failed;
        if (!package_inode_is_idle( image.stat.st_dev, image.stat.st_ino ))
        {
            close( fd );
            set_error( STATUS_SHARING_VIOLATION );
            goto failed;
        }
        if (!capture_install_image( fd, &entry, &tree->entries[i].file, &restore->entries[i], rollback )) goto failed;
    }
    if (!index_package_tree( tree ) || !verify_package_file_tree( tree, false )) goto failed;
    return restore;

failed:
    release_package_tree_restore( restore );
    return NULL;
}

bool move_package_install( const char *leaf, const struct package_install_location *location,
                           const void *record, data_size_t record_size, bool rollback, bool *moved )
{
    struct package_install_location bound = *location;
    struct package_install_files *files;
    struct package_tree_restore *restore = NULL;
    struct package_file_tree *tree;
    bool staged, ok = false;
    WCHAR path[MAX_PATH];
    size_t length;
    unsigned int i;

    *moved = false;
    if (!(files = open_install_locations( &bound, true ))) return false;
    if (!install_name_state( files, leaf, rollback, &staged ) ||
        !(restore = reopen_install_tree( files, leaf, staged, rollback, record, record_size ))) goto done;
    tree = restore->tree;
    if (rollback)
    {
        if (!apply_package_tree_restore( restore ) || !verify_package_tree_restore( restore )) goto done;
        if (!staged && !rename_install_entry( files->target, files->stage, files, leaf,
                                             &restore->entries[0].original.identity, moved )) goto done;
        length = make_install_path( path, leaf, true );
    }
    else
    {
        if (!rename_install_entry( files->stage, files->target, files, leaf,
                                    &restore->entries[0].original.identity, moved )) goto done;
        length = make_install_path( path, leaf, false );
    }
    if (!set_package_drive_path( &tree->drive, path, length ) || !verify_package_file_tree( tree, false )) goto done;
    if (rollback)
    {
        ok = sync_package_directory( files->stage ) && sync_package_directory( files->target );
        goto done;
    }
    for (i = 0; i < tree->count; ++i)
    {
        const struct package_file_restore *entry = &restore->entries[i];
        const struct package_dacl_update update = {&entry->original, entry->after, entry->after_size};

        if (entry->after_size && !update_package_file_dacl( tree->entries[i].file.unix_fd, &update, false )) goto done;
    }
    if (!verify_package_file_tree( tree, false )) goto done;
    for (i = 0; i < tree->count; ++i)
    {
        const struct package_file_restore *entry = &restore->entries[i];
        bool present = entry->after_size || entry->original.xattr_present;
        const unsigned char *data = entry->after_size ? entry->after : entry->original.xattr;
        size_t size = entry->after_size ? entry->after_size : entry->original.xattr_size;

        if (!verify_package_file_image( tree->entries[i].file.unix_fd, &entry->original, present, data, size )) goto done;
    }
    ok = true;

done:
    if (restore) release_package_tree_restore( restore );
    release_package_install_files( files );
    return ok;
}

struct package_retirement
{
    struct package_install_files *files;
    struct package_file_tree *tree;
    void *inventory;
    char leaf[APPX_INSTALL_LEAF_MAX + 1], reserved[sizeof(".wine-appx-retire-") + 32];
    bool retired, busy;
};

bool package_retirement_is_idle( const struct package_retirement *retirement )
{
    return !retirement->busy;
}

void close_package_retirement( struct package_retirement *retirement )
{
    if (retirement->tree) release_package_file_tree( retirement->tree );
    if (retirement->files) release_package_install_files( retirement->files );
    free( retirement->inventory );
    free( retirement );
}

/* Check the entire recorded tree before any mutation. In the committed
 * cleanup phase, missing recorded entries are legal, but an unrecorded
 * entry or a replacement of any recorded inode is still a conflict. */
static bool open_retirement_tree( struct package_retirement *retirement, const void *inventory, data_size_t size,
                                  bool exists, enum package_retirement_mode mode )
{
    const struct package_install_files *files = retirement->files;
    struct package_file_record_view view;
    struct package_file_record_entry_view entry;
    struct package_file_tree *tree;
    struct package_file_image image = {0};
    WCHAR path[MAX_PATH];
    size_t length = make_install_path( path, retirement->leaf, true );
    const char *root = retirement->retired ? retirement->reserved : retirement->leaf;
    enum package_inode_busy busy;
    unsigned int i;
    int fd;

    if (!read_package_file_record( inventory, size, &view ) || view.header.has_outside)
    {
        set_error( STATUS_DATA_ERROR );
        return false;
    }
    if (!(retirement->tree = tree = alloc_package_file_tree( view.header.count ))) return false;
    if (!match_package_file_record_path( &view, path, length, &tree->drive )) return false;
    if (!package_file_identity_matches( &tree->drive.identity, &files->anchor.identity ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    for (i = 0; i < tree->count; ++i)
    {
        struct package_file_tree_entry *node = &tree->entries[i];
        const struct package_file_record_entry *expected = &entry.entry;

        if (!read_package_record_entry( &view.entries, &entry ) ||
            !valid_package_file_drive_anchor( &expected->identity ) ||
            expected->before_present || expected->before_size || expected->after_size)
        {
            set_error( STATUS_DATA_ERROR );
            return false;
        }
        if (!set_package_tree_entry( tree, i, expected->parent, expected->flags, entry.path, expected->path_size ) ||
            !complete_install_tree_entry( node )) return false;
        if (node->name_size && (node->name[node->name_size - 1] == '.' || node->name[node->name_size - 1] == ' ' ||
                                package_dos_device_component( node->name, node->name_size )))
        {
            set_error( STATUS_DATA_ERROR );
            return false;
        }
        node->file.before.identity = expected->identity;
        if (!exists || (i && !tree->entries[node->parent].file.owns_unix_fd)) continue;
        if ((fd = open_install_tree_entry( files, root, tree, i, retirement->retired, &image )) < 0)
        {
            if (i && mode == PACKAGE_RETIRE_CLEANUP && get_error() == STATUS_NO_SUCH_FILE) continue;
            return false;
        }
        node->file.unix_fd = fd;
        node->file.owns_unix_fd = true;
        node->file.before = image;
        if (!package_file_identity_matches( &image.identity, &expected->identity ))
        {
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return false;
        }
        if ((busy = package_inode_busy( image.stat.st_dev, image.stat.st_ino )) != PACKAGE_INODE_IDLE)
        {
            if (mode != PACKAGE_RETIRE_ADMIT || busy != PACKAGE_INODE_PASSIVE_READ || !S_ISREG(image.stat.st_mode))
            {
                set_error( STATUS_SHARING_VIOLATION );
                return false;
            }
            retirement->busy = true;
        }
        if (S_ISDIR(image.stat.st_mode) && (image.stat.st_mode & S_IRWXU) != S_IRWXU)
        {
            set_error( STATUS_ACCESS_DENIED );
            return false;
        }
    }
    if (!index_package_tree( tree )) return false;
    for (i = 0; i < tree->count; ++i)
    {
        struct package_file_tree_entry *node = &tree->entries[i];

        if ((node->flags & APPX_FILE_PLAN_DIRECTORY) && node->file.owns_unix_fd &&
            !verify_package_tree_inventory( node, i, tree->links, tree->count - 1 )) return false;
    }
    for (i = 1; i < tree->count; ++i)
        if (tree->entries[i].seen != tree->entries[i].file.owns_unix_fd)
        {
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return false;
        }
    return true;
}

struct package_retirement *open_package_retirement( const struct package_install_location *location,
                                                    const char *leaf, const unsigned char *nonce,
                                                    const void *inventory, data_size_t size,
                                                    enum package_retirement_mode mode,
                                                    obj_handle_t target, obj_handle_t stage )
{
    struct package_install_location bound = *location;
    struct package_retirement *retirement;
    struct package_install_files *files;
    unsigned int target_free, stage_free;
    bool installed, retired;

    if (!(retirement = mem_alloc( sizeof(*retirement) ))) return NULL;
    *retirement = (struct package_retirement){0};
    if (!(retirement->files = files = open_install_locations( &bound, true ))) goto failed;
    if (mode == PACKAGE_RETIRE_ADMIT &&
        (!check_install_parent_handle( target, &files->anchor, &location->final_parent ) ||
         !check_install_parent_handle( stage, &files->anchor, &location->stage_parent ))) goto failed;
    strcpy( retirement->leaf, leaf );
    make_appx_sibling( retirement->reserved, ".wine-appx-retire-", nonce );
    if (!lookup_install_name( files->target, retirement->leaf, &installed, &target_free ) ||
        !lookup_install_name( files->stage, retirement->reserved, &retired, &stage_free )) goto failed;
    if (mode == PACKAGE_RETIRE_ADMIT && retired)
    {
        set_error( STATUS_OBJECT_NAME_COLLISION );
        goto failed;
    }
    if (mode == PACKAGE_RETIRE_CLEANUP ? installed : (installed == retired))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        goto failed;
    }
    if ((mode == PACKAGE_RETIRE_ADMIT && !stage_free) ||
        (mode == PACKAGE_RETIRE_ROLLBACK && retired && !target_free))
    {
        set_error( STATUS_BUFFER_OVERFLOW );
        goto failed;
    }
    retirement->retired = retired;
    /* Row withdrawal frees the hive's witness before cleanup uses these names. */
    if (!(retirement->inventory = memdup( inventory, size )) ||
        !open_retirement_tree( retirement, retirement->inventory, size, installed || retired, mode ))
        goto failed;
    set_error( STATUS_SUCCESS );
    return retirement;

failed:
    close_package_retirement( retirement );
    return NULL;
}

bool move_package_retirement( struct package_retirement *retirement, bool rollback, unsigned int *movement )
{
    const struct package_install_files *files = retirement->files;
    const struct package_file_preparation *root = &retirement->tree->entries[0].file;
    const char *from = rollback ? retirement->reserved : retirement->leaf;
    const char *to = rollback ? retirement->leaf : retirement->reserved;
    int source = rollback ? files->stage : files->target, target = rollback ? files->target : files->stage;
    struct package_file_image moved;
    bool exists;
    int fd;

    *movement = APPX_STAGE_NO_MOVE;
    if (retirement->busy)
    {
        set_error( STATUS_SHARING_VIOLATION );
        return false;
    }
    /* The admitted state and both names were checked in this dispatch.
     * Recovery can also encounter an already-restored canonical tree. */
    if (!rollback || retirement->retired)
    {
        if (!rename_install_noreplace( source, from, target, to )) return false;
        *movement = APPX_STAGE_MOVED_UNSYNCED;
        retirement->retired = !rollback;
        if (!lookup_install_name( source, from, &exists, NULL )) return false;
        if (exists)
        {
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return false;
        }
    }
    if (!lookup_install_name( target, to, &exists, NULL )) return false;
    if (!exists)
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    if ((fd = open_install_directory( target, to, &files->anchor, &moved )) < 0) return false;
    close( fd );
    if (!package_file_identity_matches( &moved.identity, &root->before.identity ))
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    if (!sync_package_directory( source ) || !sync_package_directory( target )) return false;
    if (*movement == APPX_STAGE_MOVED_UNSYNCED) *movement = APPX_STAGE_MOVED_SYNCED;
    return true;
}

bool delete_package_retirement( struct package_retirement *retirement )
{
    const struct package_install_files *files = retirement->files;
    struct package_file_tree *tree = retirement->tree;
    char component[PACKAGE_LOCATOR_COMPONENT_MAX + 1];
    const char *name;
    unsigned int i;
    bool directory, exists;
    int parent;

    for (i = tree->count; i-- > 0;)
    {
        const struct package_file_tree_entry *node = &tree->entries[i];

        if (!node->file.owns_unix_fd) continue;
        directory = node->flags & APPX_FILE_PLAN_DIRECTORY;
        if (directory && !sync_package_directory( node->file.unix_fd )) return false;
        if (i)
        {
            memcpy( component, node->name, node->name_size );
            component[node->name_size] = 0;
            name = component;
            parent = tree->entries[node->parent].file.unix_fd;
        }
        else
        {
            name = retirement->reserved;
            parent = files->stage;
        }
        if (unlinkat( parent, name, directory ? AT_REMOVEDIR : 0 ) < 0)
        {
            file_set_error();
            return false;
        }
    }
    if (!lookup_install_name( files->stage, retirement->reserved, &exists, NULL )) return false;
    if (exists)
    {
        set_error( STATUS_FILE_LOCK_CONFLICT );
        return false;
    }
    return sync_package_directory( files->stage );
}
#else
unsigned int move_package_stage( obj_handle_t final_parent, obj_handle_t stage_parent, const char *leaf,
                                 file_pos_t file_id, const unsigned char *nonce, bool claim )
{
    set_error( STATUS_NOT_SUPPORTED );
    return APPX_STAGE_NO_MOVE;
}

bool prepare_package_install( obj_handle_t final_parent, obj_handle_t stage_parent,
                              const char *leaf, const void *plan, data_size_t plan_size,
                              struct package_install_location *location, data_size_t limit,
                              unsigned char **record, data_size_t *record_size )
{
    set_error( STATUS_NOT_SUPPORTED );
    return false;
}

bool move_package_install( const char *leaf, const struct package_install_location *location,
                           const void *record, data_size_t record_size, bool rollback, bool *moved )
{
    *moved = false;
    set_error( STATUS_NOT_SUPPORTED );
    return false;
}

struct package_retirement *open_package_retirement( const struct package_install_location *location,
                                                    const char *leaf, const unsigned char *nonce,
                                                    const void *inventory, data_size_t size,
                                                    enum package_retirement_mode mode,
                                                    obj_handle_t target, obj_handle_t stage )
{
    set_error( STATUS_NOT_SUPPORTED );
    return NULL;
}

void close_package_retirement( struct package_retirement *retirement )
{
}

bool package_retirement_is_idle( const struct package_retirement *retirement )
{
    return false;
}

bool move_package_retirement( struct package_retirement *retirement, bool rollback, unsigned int *movement )
{
    *movement = APPX_STAGE_NO_MOVE;
    set_error( STATUS_NOT_SUPPORTED );
    return false;
}

bool delete_package_retirement( struct package_retirement *retirement )
{
    set_error( STATUS_NOT_SUPPORTED );
    return false;
}
#endif

struct package_tree_observation
{
    const struct package_file_identity *identity;
    unsigned int tree;
    bool writable;
};

static int compare_package_tree_observations( const void *left, const void *right )
{
    const struct package_tree_observation *a = left, *b = right;

    return compare_package_file_id( a->identity, b->identity );
}

static struct package_tree_observation *append_package_tree_observations( struct package_tree_observation *next,
                                                                         const struct package_file_tree *tree,
                                                                         const struct package_file_restore *restore,
                                                                         unsigned int index )
{
    unsigned int i;

    *next++ = (struct package_tree_observation){&tree->drive.identity, index, false};
    if (tree->outside.object)
        *next++ = (struct package_tree_observation){&tree->outside.before.identity, index, false};
    for (i = 0; i < tree->count; ++i)
    {
        const struct package_file_preparation *file = &tree->entries[i].file;
        bool writable = restore ? !!restore[i].after_size : !!file->after;

        *next++ = (struct package_tree_observation){&file->before.identity, index, writable};
    }
    return next;
}

static bool check_package_tree_observations( struct package_tree_observation *observations, unsigned int count )
{
    unsigned int i, j;

    qsort( observations, count, sizeof(*observations), compare_package_tree_observations );
    for (i = 0; i < count; i = j)
    {
        const struct package_tree_observation *first = &observations[i];
        bool writable = first->writable, shared = false;

        for (j = i + 1; j < count; ++j)
        {
            if (!package_file_identity_matches( first->identity, observations[j].identity )) break;
            writable |= observations[j].writable;
            shared |= first->tree != observations[j].tree;
        }
        if (writable && shared)
        {
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return false;
        }
    }
    return true;
}

static bool verify_package_tree_binding( const struct package_file_tree *tree,
                                         const struct package_file_restore_binding *binding,
                                         struct package_file_identity *capture )
{
    return verify_package_file_tree_locator( tree, binding->node_index, binding->catalog_path,
                                             binding->path_length, capture ? NULL : &binding->anchor, capture );
}

static bool valid_package_tree_binding_index( const struct package_file_restore_binding *binding, unsigned int count )
{
    if (binding->tree_index < count) return true;
    set_error( STATUS_INVALID_PARAMETER );
    return false;
}

bool prepare_contained_package_file_trees( const struct package_file_plan_parcel *parcels, unsigned int count,
                                           struct package_file_restore_binding *bindings, unsigned int binding_count,
                                           struct package_file_tree **trees )
{
    size_t plan_remaining = APPX_RECOVERY_MAX_BYTES, image_remaining = APPX_RECOVERY_MAX_BYTES;
    unsigned int prepared, i, observations = count + binding_count, entry_remaining = APPX_FILE_PLAN_MAX_ENTRIES;
    struct package_tree_observation *entries, *next;
    bool valid;

    if (!parcels || !trees || !count || count > APPX_FILE_PLAN_MAX_ENTRIES ||
        binding_count > APPX_FILE_CONTAINED_MAX_COUNT || (binding_count && !bindings))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }
    for (i = 0; i < count; ++i)
    {
        if (parcels[i].size > plan_remaining)
        {
            set_error( STATUS_BUFFER_OVERFLOW );
            return false;
        }
        plan_remaining -= parcels[i].size;
    }

    for (prepared = 0; prepared < count; ++prepared)
    {
        const struct package_file_plan_parcel *parcel = &parcels[prepared];

        if (!(trees[prepared] = prepare_package_file_tree_limited( parcel->plan, parcel->size, parcel->catalog_path,
                                                                   parcel->path_length, &entry_remaining,
                                                                   &image_remaining, !!binding_count ))) goto failed;
        observations += trees[prepared]->count + !!trees[prepared]->outside.object;
    }
    for (i = 0; i < binding_count; ++i)
    {
        struct package_file_restore_binding *binding = &bindings[i];
        struct package_file_tree *tree;

        if (!valid_package_tree_binding_index( binding, count )) goto failed;
        tree = trees[binding->tree_index];
        if (!verify_package_tree_binding( tree, binding, &binding->anchor )) goto failed;
        tree->entries[binding->node_index].bound_origin = true;
    }
    if (binding_count)
    {
        for (i = 0; i < count; ++i)
        {
            unsigned int j;
            struct package_file_tree *tree = trees[i];

            for (j = 0; j < tree->count; ++j)
            {
                const struct package_file_preparation *file = &tree->entries[j].file;
                if (!check_package_tree_cut( tree, j, &file->before, file->after, file->after_size )) goto failed;
            }
        }
    }
    if (count == 1) return true;
    if (!(entries = mem_alloc( observations * sizeof(*entries) ))) goto failed;
    next = entries;
    for (i = 0; i < count; ++i) next = append_package_tree_observations( next, trees[i], NULL, i );
    for (i = 0; i < binding_count; ++i)
        *next++ = (struct package_tree_observation){&bindings[i].anchor, bindings[i].tree_index, false};
    valid = check_package_tree_observations( entries, observations );
    free( entries );
    if (valid) return true;

failed:
    while (prepared)
    {
        release_package_file_tree( trees[--prepared] );
        trees[prepared] = NULL;
    }
    return false;
}

bool prepare_package_file_trees( const struct package_file_plan_parcel *parcels, unsigned int count,
                                 struct package_file_tree **trees )
{
    return prepare_contained_package_file_trees( parcels, count, NULL, 0, trees );
}

static bool verify_package_tree_bindings( struct package_file_tree * const *trees, unsigned int count,
                                          const struct package_file_restore_binding *bindings, unsigned int binding_count )
{
    unsigned int i;

    for (i = 0; i < binding_count; ++i)
    {
        const struct package_file_restore_binding *binding = &bindings[i];

        if (!valid_package_tree_binding_index( binding, count ) ||
            !verify_package_tree_binding( trees[binding->tree_index], binding, NULL )) return false;
    }
    return true;
}

bool apply_contained_package_file_trees( struct package_file_tree * const *trees, unsigned int count,
                                         const struct package_file_restore_binding *bindings, unsigned int binding_count )
{
    unsigned int i;

    if (!trees || !count || count > APPX_FILE_PLAN_MAX_ENTRIES ||
        binding_count > APPX_FILE_CONTAINED_MAX_COUNT || (binding_count && !bindings))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }
    for (i = 0; i < count; ++i)
        if (!verify_package_file_tree_state( trees[i], false )) return false;
    if (!verify_package_tree_bindings( trees, count, bindings, binding_count )) return false;
    for (i = 0; i < count; ++i)
        if (!apply_package_file_tree_dacls( trees[i] )) return false;
    for (i = 0; i < count; ++i)
        if (!verify_package_file_tree_state( trees[i], true )) return false;
    return verify_package_tree_bindings( trees, count, bindings, binding_count );
}

bool apply_package_file_trees( struct package_file_tree * const *trees, unsigned int count )
{
    return apply_contained_package_file_trees( trees, count, NULL, 0 );
}

static bool verify_package_restore_bindings( struct package_tree_restore * const *restores, unsigned int count,
                                             const struct package_file_restore_binding *bindings,
                                             unsigned int binding_count, bool admit )
{
    unsigned int i;

    for (i = 0; i < binding_count; ++i)
    {
        const struct package_file_restore_binding *binding = &bindings[i];
        struct package_tree_restore *restore;

        if (!valid_package_tree_binding_index( binding, count )) return false;
        restore = restores[binding->tree_index];
        if (!verify_package_tree_binding( restore->tree, binding, NULL )) return false;
        if (admit) restore->tree->entries[binding->node_index].bound_origin = true;
    }
    return true;
}

static bool check_package_restore_cuts( const struct package_tree_restore *restore )
{
    unsigned int i;

    for (i = 0; i < restore->tree->count; ++i)
    {
        const struct package_file_restore *file = &restore->entries[i];

        if (!check_package_tree_cut( restore->tree, i, &file->original, file->after, file->after_size )) return false;
    }
    return true;
}

bool restore_contained_package_file_trees( const struct package_file_restore_parcel *parcels, unsigned int count,
                                           const struct package_file_restore_binding *bindings, unsigned int binding_count )
{
    struct package_tree_restore **restores;
    struct package_tree_observation *entries, *next;
    const struct package_file_restore_parcel *parcel;
    size_t record_remaining = APPX_RECOVERY_MAX_BYTES, image_remaining = APPX_RECOVERY_MAX_BYTES;
    unsigned int entry_remaining = APPX_FILE_PLAN_MAX_ENTRIES;
    unsigned int i, prepared = 0, observations = count; /* One drive anchor per tree. */
    bool ok = false;

    if (!parcels || !count || count > APPX_FILE_PLAN_MAX_ENTRIES ||
        binding_count > APPX_FILE_CONTAINED_MAX_COUNT || (binding_count && !bindings))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return false;
    }
    if (count == 1 && !binding_count)
        return restore_package_file_tree( parcels->record, parcels->size, parcels->catalog_path,
                                          parcels->path_length, parcels->outside, parcels->handles, parcels->count );

    /* Each parcel has at most one outside parent and one designated
     * anchor. Each additional binding contributes one read-only anchor. */
    observations += binding_count;
    for (i = 0; i < count; ++i)
    {
        parcel = &parcels[i];
        if (parcel->size > record_remaining || parcel->count > entry_remaining)
        {
            set_error( STATUS_BUFFER_OVERFLOW );
            return false;
        }
        record_remaining -= parcel->size;
        entry_remaining -= parcel->count;
        observations += parcel->count + !!parcel->outside;
    }

    if (!(restores = mem_alloc( count * sizeof(*restores) ))) return false;
    for (prepared = 0; prepared < count; ++prepared)
    {
        parcel = &parcels[prepared];
        if (!(restores[prepared] = prepare_package_tree_restore( parcel->record, parcel->size, parcel->catalog_path,
                                                                 parcel->path_length, parcel->outside, parcel->handles,
                                                                 parcel->count, &image_remaining, !!binding_count ))) goto done;
    }
    if (binding_count)
    {
        if (!verify_package_restore_bindings( restores, count, bindings, binding_count, true )) goto done;
        for (i = 0; i < count; ++i)
            if (!check_package_restore_cuts( restores[i] ) ||
                !verify_package_file_tree_state( restores[i]->tree, false )) goto done;
    }
    if (!(entries = mem_alloc( observations * sizeof(*entries) ))) goto done;
    next = entries;
    for (i = 0; i < count; ++i)
        next = append_package_tree_observations( next, restores[i]->tree, restores[i]->entries, i );
    for (i = 0; i < binding_count; ++i)
        *next++ = (struct package_tree_observation){&bindings[i].anchor, bindings[i].tree_index, false};
    ok = check_package_tree_observations( entries, observations );
    free( entries );
    if (!ok) goto done;
    ok = false;
    for (i = count; i-- > 0;)
        if (!apply_package_tree_restore( restores[i] )) goto done;
    for (i = 0; i < count; ++i)
        if (!verify_package_tree_restore( restores[i] )) goto done;
    ok = verify_package_restore_bindings( restores, count, bindings, binding_count, false );

done:
    while (prepared) release_package_tree_restore( restores[--prepared] );
    free( restores );
    return ok;
}

bool restore_package_file_trees( const struct package_file_restore_parcel *parcels, unsigned int count )
{
    return restore_contained_package_file_trees( parcels, count, NULL, 0 );
}

int set_file_security_descriptor( struct object *obj, int unix_fd,
                                  const struct security_descriptor *sd, unsigned int set_info,
                                  mode_t *cached_mode, uid_t *cached_uid )
{
    struct security_descriptor *new_sd;
    unsigned char *xattr;
    struct stat st;
    size_t xattr_size;

    set_info &= OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;
    if (!set_info) return 1;
    if (unix_fd == -1)
    {
        set_error( STATUS_INVALID_HANDLE );
        return 0;
    }
    get_file_security_descriptor( obj, unix_fd, cached_mode, cached_uid );
    if (get_error()) return 0;
    if (fstat( unix_fd, &st ) == -1)
    {
        file_set_error();
        return 0;
    }
    if (!(new_sd = project_file_security_descriptor( obj->sd, sd, set_info, current->process->token ))) return 0;

    /* Persist the Windows DACL without changing data permissions or the DOS
     * read-only attribute. File opens check the persisted descriptor. */
    if (!(xattr = pack_file_sd_xattr( new_sd, st.st_mode, st.st_uid, &xattr_size )))
    {
        free( new_sd );
        return 0;
    }

    if (!write_file_sd_xattr( unix_fd, xattr, xattr_size, st.st_mode, st.st_uid ))
    {
        free( xattr );
        free( new_sd );
        return 0;
    }

    free( xattr );
    free( obj->sd );
    obj->sd = new_sd;
    if (fstat( unix_fd, &st ) == 0)
    {
        *cached_mode = st.st_mode;
        *cached_uid = st.st_uid;
    }
    return 1;
}

/* A Windows attribute update preserves the DACL, while an unrelated host
 * chmod still invalidates its mode sentinel. Keep this update in the server. */
static void set_file_readonly( int unix_fd, int readonly, mode_t mask )
{
    struct security_descriptor *sd = NULL;
    unsigned char *old_xattr = NULL, *new_xattr = NULL;
    size_t old_size, new_size;
    unsigned int status;
    struct stat st;
    mode_t mode;
    int ret;

    if (fstat( unix_fd, &st ) == -1)
    {
        file_set_error();
        return;
    }
    mode = st.st_mode;
    if (readonly)
    {
        if (!S_ISDIR(mode)) mode &= ~0222;
    }
    else mode |= (0600 | ((mode & 044) >> 1)) & ~(mask & 0777);
    if (mode == st.st_mode) return;

    if ((ret = read_file_sd_xattr( unix_fd, st.st_mode, st.st_uid, &sd )) < 0) return;
    if (ret)
    {
        if (!(old_xattr = pack_file_sd_xattr( sd, st.st_mode, st.st_uid, &old_size )) ||
            !(new_xattr = pack_file_sd_xattr( sd, mode, st.st_uid, &new_size ))) goto done;
    }
    if (fchmod( unix_fd, mode ) == -1)
    {
        file_set_error();
        goto done;
    }
    if (new_xattr && !write_file_sd_xattr( unix_fd, new_xattr, new_size, mode, st.st_uid ))
    {
        status = get_error();
        if (fchmod( unix_fd, st.st_mode ) == -1) file_set_error();
        else if (write_file_sd_xattr( unix_fd, old_xattr, old_size, st.st_mode, st.st_uid ))
            set_error( status );
    }
done:
    free( old_xattr );
    free( new_xattr );
    free( sd );
}

static int file_set_sd( struct object *obj, const struct security_descriptor *sd,
                        unsigned int set_info )
{
    struct file *file = (struct file *)obj;

    assert( obj->ops == &file_ops );
    return set_file_security_descriptor( obj, get_file_unix_fd( file ), sd, set_info,
                                         &file->mode, &file->uid );
}

static struct object *file_lookup_name( struct object *obj, struct unicode_str *name,
                                        unsigned int attr, struct object *root )
{
    if (!name || !name->len) return NULL;  /* open the file itself */

    set_error( STATUS_OBJECT_PATH_NOT_FOUND );
    return NULL;
}

static struct object *file_open_file( struct object *obj, unsigned int access,
                                      unsigned int sharing, unsigned int options,
                                      struct file_open_access *granted )
{
    struct file *file = (struct file *)obj;
    struct object *new_file = NULL;
    char *unix_name;

    assert( obj->ops == &file_ops );

    if ((unix_name = dup_fd_name( file->fd, "" )))
    {
        new_file = create_file( NULL, unix_name, strlen(unix_name), get_nt_name(file->fd), access,
                                sharing, FILE_OPEN, options, 0, NULL, granted );
        free( unix_name );
    }
    else set_error( STATUS_OBJECT_TYPE_MISMATCH );
    return new_file;
}

static struct list *file_get_kernel_obj_list( struct object *obj )
{
    struct file *file = (struct file *)obj;
    return &file->kernel_object;
}

static void file_destroy( struct object *obj )
{
    struct file *file = (struct file *)obj;
    assert( obj->ops == &file_ops );

    if (file->fd) release_object( file->fd );
}

/* set the last error depending on errno */
void file_set_error(void)
{
    switch (errno)
    {
    case ETXTBSY:
    case EAGAIN:    set_error( STATUS_SHARING_VIOLATION ); break;
    case EBADF:     set_error( STATUS_INVALID_HANDLE ); break;
    case ENOSPC:    set_error( STATUS_DISK_FULL ); break;
    case EACCES:
    case ESRCH:
    case EROFS:
    case EPERM:     set_error( STATUS_ACCESS_DENIED ); break;
    case EBUSY:     set_error( STATUS_FILE_LOCK_CONFLICT ); break;
    case ENOENT:    set_error( STATUS_NO_SUCH_FILE ); break;
    case EISDIR:    set_error( STATUS_FILE_IS_A_DIRECTORY ); break;
    case ENFILE:
    case EMFILE:    set_error( STATUS_TOO_MANY_OPENED_FILES ); break;
    case EEXIST:    set_error( STATUS_OBJECT_NAME_COLLISION ); break;
    case EINVAL:    set_error( STATUS_INVALID_PARAMETER ); break;
    case ESPIPE:    set_error( STATUS_ILLEGAL_FUNCTION ); break;
    case ENOTEMPTY: set_error( STATUS_DIRECTORY_NOT_EMPTY ); break;
    case EIO:       set_error( STATUS_ACCESS_VIOLATION ); break;
    case ENOTDIR:   set_error( STATUS_NOT_A_DIRECTORY ); break;
    case EFBIG:     set_error( STATUS_SECTION_TOO_BIG ); break;
    case ENODEV:    set_error( STATUS_NO_SUCH_DEVICE ); break;
    case ENXIO:     set_error( STATUS_NO_SUCH_DEVICE ); break;
    case EXDEV:     set_error( STATUS_NOT_SAME_DEVICE ); break;
    case ELOOP:     set_error( STATUS_REPARSE_POINT_NOT_RESOLVED ); break;
#ifdef EOVERFLOW
    case EOVERFLOW: set_error( STATUS_INVALID_PARAMETER ); break;
#endif
    default:
        perror("wineserver: file_set_error() can't map error");
        set_error( STATUS_UNSUCCESSFUL );
        break;
    }
}

struct file *get_file_obj( struct process *process, obj_handle_t handle, unsigned int access )
{
    return (struct file *)get_handle_obj( process, handle, access, &file_ops );
}

int get_file_unix_fd( struct file *file )
{
    return get_unix_fd( file->fd );
}

/* create a file */
DECL_HANDLER(create_file)
{
    struct object *file;
    struct file_open_access granted = {0};
    struct fd *root_fd = NULL;
    struct object_params params;
    const char *name;
    data_size_t name_len;

    if (!get_req_object_attributes( &params )) return;
    if (params.root) release_object( params.root );

    if (req->create < 0 || req->create > FILE_MAXIMUM_DISPOSITION)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (params.objattr->rootdir)
    {
        struct dir *root;
        unsigned int access = req->options & FILE_OPEN_WINE_CONFINED ? FILE_TRAVERSE : 0;

        if (!(root = get_dir_obj( current->process, params.objattr->rootdir, access ))) return;
        root_fd = get_obj_fd( (struct object *)root );
        release_object( root );
        if (!root_fd) return;
    }

    name = get_req_data_after_objattr( &params, &name_len );

    reply->handle = 0;
    reply->created = 0;
    file = create_file( root_fd, name, name_len, params.name, req->access, req->sharing,
                        req->create, req->options, req->attrs, params.sd, &granted );
    if (file)
    {
        if (granted.checked)
            reply->handle = alloc_handle_no_access_check( current->process, file, granted.access, params.attr );
        else
            reply->handle = alloc_handle( current->process, file, req->access, params.attr );
        if (reply->handle) reply->created = granted.created;
    }
    finish_file_creation( &granted, reply->handle != 0 );
    if (file) release_object( file );
    if (root_fd) release_object( root_fd );
}

/* allocate a file handle for a Unix fd */
DECL_HANDLER(alloc_file_handle)
{
    struct file *file;
    int fd;

    reply->handle = 0;
    if ((fd = thread_get_inflight_fd( current, req->fd )) == -1)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    if ((file = create_file_for_fd( fd, req->access, FILE_SHARE_READ | FILE_SHARE_WRITE )))
    {
        reply->handle = alloc_handle( current->process, file, req->access, req->attributes );
        release_object( file );
    }
}

DECL_HANDLER(set_fd_readonly)
{
    struct object *obj = get_handle_obj( current->process, req->handle, FILE_WRITE_ATTRIBUTES, NULL );
    struct fd *fd;
    int unix_fd;

    if (!obj) return;
    if ((fd = get_obj_fd( obj )))
    {
        if ((unix_fd = get_unix_fd( fd )) != -1) set_file_readonly( unix_fd, req->readonly, req->mask );
        release_object( fd );
    }
    release_object( obj );
}

/* lock a region of a file */
DECL_HANDLER(lock_file)
{
    struct file *file;

    if ((file = get_file_obj( current->process, req->handle, 0 )))
    {
        reply->handle = lock_fd( file->fd, req->offset, req->count, req->shared, req->wait );
        reply->overlapped = is_fd_overlapped( file->fd );
        release_object( file );
    }
}

/* unlock a region of a file */
DECL_HANDLER(unlock_file)
{
    struct file *file;

    if ((file = get_file_obj( current->process, req->handle, 0 )))
    {
        unlock_fd( file->fd, req->offset, req->count );
        release_object( file );
    }
}
