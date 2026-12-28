/*
 * Server-side file definitions
 *
 * Copyright (C) 2003 Alexandre Julliard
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

#ifndef __WINE_SERVER_FILE_H
#define __WINE_SERVER_FILE_H

#include <stdbool.h>
#include <sys/types.h>

#include "object.h"

struct fd;
struct dir;
struct mapping;
struct async_queue;
struct completion;
struct reserve;
struct package_file_tree;

#ifndef XATTR_USER_PREFIX
# define XATTR_USER_PREFIX "user."
#endif
#ifndef XATTR_USER_PREFIX_LEN
# define XATTR_USER_PREFIX_LEN (sizeof(XATTR_USER_PREFIX) - 1)
#endif

#define XATTR_REPARSE XATTR_USER_PREFIX "WINEREPARSE"

/* server-side representation of I/O status block */
struct iosb
{
    struct object obj;          /* object header */
    unsigned int  status;       /* resulting status (or STATUS_PENDING) */
    data_size_t   result;       /* size of result (input or output depending on the type) */
    data_size_t   in_size;      /* size of input data */
    void         *in_data;      /* input data */
    data_size_t   out_size;     /* size of output data */
    void         *out_data;     /* output data */
};

struct async_queue
{
    struct list queue;          /* queue of async objects */
};

/* operations valid on file descriptor objects */
struct fd_ops
{
    /* get the events we want to poll() for on this object */
    int  (*get_poll_events)(struct fd *);
    /* a poll() event occurred */
    void (*poll_event)(struct fd *,int event);
    /* get file information */
    enum server_fd_type (*get_fd_type)(struct fd *fd);
    /* perform an asynchronous create */
    void (*create)( struct fd *, struct async *, unsigned int access, unsigned int sharing, unsigned int options );
    /* perform a read on the file */
    void (*read)(struct fd *, struct async *, file_pos_t );
    /* perform a write on the file */
    void (*write)(struct fd *, struct async *, file_pos_t );
    /* flush the object buffers */
    void (*flush)(struct fd *, struct async *);
    /* query file info */
    void (*get_file_info)( struct fd *, obj_handle_t, unsigned int );
    /* set file info */
    void (*set_file_info)( struct fd *, struct async *, unsigned int );
    /* query volume info */
    void (*get_volume_info)( struct fd *, struct async *, unsigned int );
    /* perform an ioctl on the file */
    void (*ioctl)(struct fd *fd, ioctl_code_t code, struct async *async );
    /* cancel an async operation */
    void (*cancel_async)(struct fd *fd, struct async *async);
    /* queue an async operation */
    void (*queue_async)(struct fd *, struct async *async, int type, int count);
    /* selected events for async i/o need an update */
    void (*reselect_async)( struct fd *, struct async_queue *queue );
};

/* file descriptor functions */

struct file_creation_security
{
    struct security_descriptor *sd;
    void *xattr;
    size_t xattr_size;
    unsigned int access;
};

extern struct fd *alloc_pseudo_fd( const struct fd_ops *fd_user_ops, struct object *user,
                                   unsigned int options );
extern struct fd *open_fd( struct fd *root, const char *name, struct unicode_str nt_name,
                           mode_t *mode, unsigned int access, unsigned int sharing,
                           unsigned int disposition, unsigned int options,
                           const struct security_descriptor *creator,
                           struct security_descriptor **sd, struct file_open_access *granted );
extern void finish_file_creation( struct file_open_access *granted, int published );
extern int check_file_access( int unix_fd, int parent_fd, unsigned int *access,
                              struct security_descriptor **sd );
extern int prepare_file_creation_security( int parent_fd, int directory, unsigned int access,
                                           const struct security_descriptor *creator,
                                           struct file_creation_security *security );
extern int store_file_creation_security( int unix_fd, struct file_creation_security *security,
                                         mode_t mode, uid_t uid );
extern struct fd *create_anonymous_fd( const struct fd_ops *fd_user_ops,
                                       int unix_fd, struct object *user, unsigned int options );
extern struct fd *dup_fd_object( struct fd *orig, unsigned int access, unsigned int sharing,
                                 unsigned int options );
extern struct fd *get_fd_object_for_mapping( struct fd *fd, unsigned int access, unsigned int sharing );
extern void *get_fd_user( struct fd *fd );
extern void set_fd_user( struct fd *fd, const struct fd_ops *ops, struct object *user );
extern void restrict_fd_access( struct fd *fd, unsigned int access );
extern unsigned int get_fd_options( struct fd *fd );
extern unsigned int get_fd_comp_flags( struct fd *fd );
extern int is_fd_overlapped( struct fd *fd );
extern int get_unix_fd( struct fd *fd );
extern int set_fd_xattr( int unix_fd, const char *name, const void *value, size_t size );
extern ssize_t get_fd_xattr( int unix_fd, const char *name, void *value, size_t size );
extern int remove_fd_xattr( int unix_fd, const char *name );
extern client_ptr_t get_fd_map_address( struct fd *fd );
extern void set_fd_map_address( struct fd *fd, client_ptr_t addr, mem_size_t size );
extern int is_same_file_fd( struct fd *fd1, struct fd *fd2 );
extern int has_file_identity( struct fd *fd );
extern int is_fd_removable( struct fd *fd );
extern int check_fd_events( struct fd *fd, int events );
extern void set_fd_events( struct fd *fd, int events );
extern obj_handle_t lock_fd( struct fd *fd, file_pos_t offset, file_pos_t count, int shared, int wait );
extern void unlock_fd( struct fd *fd, file_pos_t offset, file_pos_t count );
extern void allow_fd_caching( struct fd *fd );
extern void set_fd_signaled( struct fd *fd, int signaled );
extern char *dup_fd_name( struct fd *root, const char *name ) __WINE_DEALLOC(free) __WINE_MALLOC;
extern struct unicode_str get_nt_name( struct fd *fd );

extern struct object *default_fd_get_sync( struct object *obj );
extern WCHAR *default_fd_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len );
extern int default_fd_get_poll_events( struct fd *fd );
extern void default_poll_event( struct fd *fd, int event );
extern void fd_cancel_async( struct fd *fd, struct async *async );
extern void fd_queue_async( struct fd *fd, struct async *async, int type );
extern void fd_async_wake_up( struct fd *fd, int type, unsigned int status );
extern void fd_reselect_async( struct fd *fd, struct async_queue *queue );
extern void default_fd_get_file_info( struct fd *fd, obj_handle_t handle, unsigned int info_class );
extern void default_fd_set_file_info( struct fd *fd, struct async *async, unsigned int info_class );
extern void default_fd_ioctl( struct fd *fd, ioctl_code_t code, struct async *async );
extern void default_fd_queue_async( struct fd *fd, struct async *async, int type, int count );
extern void default_fd_reselect_async( struct fd *fd, struct async_queue *queue );
extern void main_loop(void);
extern void remove_process_locks( struct process *process );

/* timeout functions */

struct timeout_user;
extern timeout_t current_time;
extern timeout_t monotonic_time;
extern struct _KUSER_SHARED_DATA *user_shared_data;

#define TICKS_PER_SEC 10000000

typedef void (*timeout_callback)( void *private );

static inline abstime_t timeout_to_abstime( timeout_t timeout )
{
    return timeout > 0 ? timeout : timeout - monotonic_time;
}

static inline timeout_t abstime_to_timeout( abstime_t abstime )
{
    if (abstime > 0) return abstime;
    return -abstime < monotonic_time ? 0 : abstime + monotonic_time;
}

extern void set_current_time( void );
extern struct timeout_user *add_timeout_user( timeout_t when, timeout_callback func, void *private );
extern struct timeout_user *alloc_timeout_user( timeout_callback func, void *private );
extern void set_timeout_user( struct timeout_user *user, timeout_t when );
extern void remove_timeout_user( struct timeout_user *user );
extern const char *get_timeout_str( timeout_t timeout );

/* file functions */

extern struct file *get_file_obj( struct process *process, obj_handle_t handle,
                                  unsigned int access );
extern int get_file_unix_fd( struct file *file );
extern struct file *create_file_for_fd( int fd, unsigned int access, unsigned int sharing );
extern struct file *create_file_for_fd_obj( struct fd *fd, unsigned int access, unsigned int sharing );
extern void file_set_error(void);
extern struct security_descriptor *get_file_security_descriptor( struct object *obj, int unix_fd,
                                                                 mode_t *mode, uid_t *uid );
extern int set_file_security_descriptor( struct object *obj, int unix_fd,
                                         const struct security_descriptor *sd, unsigned int set_info,
                                         mode_t *cached_mode, uid_t *cached_uid );
extern struct security_descriptor *mode_to_sd( mode_t mode, const struct sid *user, const struct sid *group );
extern mode_t sd_to_mode( const struct security_descriptor *sd, const struct sid *owner );
extern int is_file_executable( const char *name );

/* A prepared tree borrows its input plan through release. Persist the
 * serialized record and confirm its sync before applying the tree. An
 * apply failure can leave a partially applied tree for later recovery. */
extern struct package_file_tree *prepare_package_file_tree( const void *data, data_size_t size,
                                                           const WCHAR *catalog_path, size_t path_length );
extern void release_package_file_tree( struct package_file_tree *tree );
extern unsigned char *serialize_package_file_tree( const struct package_file_tree *tree, data_size_t maximum,
                                                   data_size_t *size );
extern bool apply_package_file_tree( struct package_file_tree *tree );

/* Server-private native-endian identity. Live mount IDs are traversal-local. */
#define PACKAGE_FILE_HANDLE_MAX 128
struct package_file_identity
{
    unsigned int fs_type, handle_type, handle_size;
    unsigned char fsid[8], handle[PACKAGE_FILE_HANDLE_MAX];
};

extern bool get_package_file_tree_identity( struct package_file_tree *tree, struct package_file_identity *drive,
                                            struct package_file_identity *root );
extern bool verify_package_executable_member( const struct package_file_tree *tree, obj_handle_t handle,
                                              const WCHAR *path, size_t length, struct package_file_identity *identity );
extern bool match_package_file_record_identity( const void *record, data_size_t size,
                                                const struct package_file_identity *drive,
                                                const struct package_file_identity *root );

#define APPX_INSTALL_LEAF_MAX 127

struct package_install_location
{
    struct package_file_identity drive, final_parent, stage_parent;
};

extern bool package_inode_is_idle( dev_t dev, ino_t ino );
enum package_inode_busy
{
    PACKAGE_INODE_IDLE, PACKAGE_INODE_PASSIVE_READ, PACKAGE_INODE_BUSY,
};
extern enum package_inode_busy package_inode_busy( dev_t dev, ino_t ino );
extern bool prepare_package_install( obj_handle_t final_parent, obj_handle_t stage_parent,
                                     const char *leaf, const void *plan, data_size_t plan_size,
                                     struct package_install_location *location, data_size_t limit,
                                     unsigned char **record, data_size_t *record_size );
extern bool move_package_install( const char *leaf, const struct package_install_location *location,
                                  const void *record, data_size_t record_size, bool rollback, bool *moved );
extern unsigned int move_package_stage( obj_handle_t final_parent, obj_handle_t stage_parent, const char *leaf,
                                        file_pos_t file_id, const unsigned char *nonce, bool claim );
extern unsigned char *make_package_install_inventory( const void *record, data_size_t size, data_size_t *out_size );

enum package_retirement_mode
{
    PACKAGE_RETIRE_ADMIT, PACKAGE_RETIRE_ROLLBACK, PACKAGE_RETIRE_CLEANUP,
};
struct package_retirement;
extern struct package_retirement *open_package_retirement( const struct package_install_location *location,
                                                           const char *leaf, const unsigned char *nonce,
                                                           const void *inventory, data_size_t size,
                                                           enum package_retirement_mode mode,
                                                           obj_handle_t target, obj_handle_t stage );
extern void close_package_retirement( struct package_retirement *retirement );
extern bool package_retirement_is_idle( const struct package_retirement *retirement );
extern bool move_package_retirement( struct package_retirement *retirement, bool rollback, unsigned int *movement );
extern bool delete_package_retirement( struct package_retirement *retirement );

/* Check the canonical shape accepted for a persisted V3 drive anchor. */
extern bool valid_package_file_drive_anchor( const struct package_file_identity *anchor );
extern bool verify_loose_package_image( struct dir *directory, const WCHAR *root_path, size_t root_length,
                                        const struct package_file_identity *drive, const struct package_file_identity *root,
                                        struct file *image, const WCHAR *path, size_t length,
                                        const struct package_file_identity *member );

struct package_localstate_identity
{
    struct package_file_identity drive, profile, packages, family, leaf;
};

/* Create a literal LocalState through ordinary checked file creation. A
 * decline is possible only before creation, with no directory change. */
extern unsigned int create_package_localstate( const struct package_file_tree *tree, struct unicode_str profile,
                                               struct unicode_str family, const obj_handle_t handles[3],
                                               struct package_localstate_identity *identity, bool *declined );

/* Bind an independent catalog path to a directory in a prepared tree.
 * Persist its captured anchor with the path and node index. During recovery,
 * pass that saved anchor and the same binding against the reopened tree.
 * Both anchor arguments are optional. Capture writes only on success. */
extern bool verify_package_file_tree_locator( const struct package_file_tree *tree, unsigned int index,
                                              const WCHAR *catalog_path, size_t path_length,
                                              const struct package_file_identity *saved_anchor,
                                              struct package_file_identity *captured_anchor );

struct package_file_plan_parcel
{
    const void *plan;
    data_size_t size;
    const WCHAR *catalog_path;
    size_t path_length;
};

/* On success, the caller owns one prepared tree per parcel. The plans
 * must survive through release. Persist all trees in one intent before
 * applying them, and leave that intent pending on failure. */
extern bool prepare_package_file_trees( const struct package_file_plan_parcel *parcels, unsigned int count,
                                        struct package_file_tree **trees );
extern bool apply_package_file_trees( struct package_file_tree * const *trees, unsigned int count );

/* Validate a V3 physical record and its designated catalog root. The caller
 * supplies capacity bytes for the directory index and discards it on failure. */
extern bool inspect_contained_package_file_record( const void *record, data_size_t size, const WCHAR *catalog_path,
                                                   size_t path_length, unsigned char *directories,
                                                   unsigned int capacity, unsigned int *count );

extern bool describe_package_file_record( const void *record, data_size_t size, const WCHAR *catalog_path,
                                         size_t path_length, obj_handle_t root, unsigned int *count,
                                         unsigned int *has_outside, unsigned int *root_access,
                                         struct appx_reopen_entry **entries );
extern bool restore_package_file_tree( const void *record, data_size_t size, const WCHAR *catalog_path,
                                      size_t path_length, obj_handle_t outside, const obj_handle_t *handles,
                                      unsigned int count );

struct package_file_restore_parcel
{
    const void *record;
    data_size_t size;
    const WCHAR *catalog_path;
    size_t path_length;
    obj_handle_t outside;
    const obj_handle_t *handles;
    unsigned int count;
};

/* Borrow the parcel data and handles through the call. The caller must
 * retain its recovery journal on failure, including after partial writes. */
extern bool restore_package_file_trees( const struct package_file_restore_parcel *parcels, unsigned int count );

struct package_file_restore_binding
{
    const WCHAR *catalog_path;
    size_t path_length;
    unsigned int tree_index, node_index;
    struct package_file_identity anchor;
};

/* Non-designated V3 bindings are already checked against the pending
 * catalog. Paths and bindings stay valid through restore verification. */
extern bool restore_contained_package_file_trees( const struct package_file_restore_parcel *parcels,
                                                  unsigned int count, const struct package_file_restore_binding *bindings,
                                                  unsigned int binding_count );

/* Prepare captures the non-designated V3 anchors from the held locators.
 * Discard the captured anchors on failure. Keep the bindings and their paths
 * unchanged through apply, and persist the complete undo before applying. */
extern bool prepare_contained_package_file_trees( const struct package_file_plan_parcel *parcels, unsigned int count,
                                                  struct package_file_restore_binding *bindings, unsigned int binding_count,
                                                  struct package_file_tree **trees );
extern bool apply_contained_package_file_trees( struct package_file_tree * const *trees, unsigned int count,
                                                const struct package_file_restore_binding *bindings,
                                                unsigned int binding_count );

/* file mapping functions */

struct memory_view;

extern void init_memory(void);
extern int grow_file( int unix_fd, file_pos_t new_size );
extern void free_map_addr( client_ptr_t base, mem_size_t size );
extern struct memory_view *find_mapped_view( struct process *process, client_ptr_t base );
extern struct memory_view *get_exe_view( struct process *process );
extern struct file *get_view_file( const struct memory_view *view, unsigned int access, unsigned int sharing );
extern const struct pe_image_info *get_view_image_info( const struct memory_view *view, client_ptr_t *base );
extern int get_view_nt_name( const struct memory_view *view, struct unicode_str *name );
extern void free_mapped_views( struct process *process );
extern int has_startup_image_view( struct process *process );
extern size_t get_page_size(void);
extern struct mapping *create_fd_mapping( struct object *root, struct unicode_str name, struct fd *fd,
                                          unsigned int attr, const struct security_descriptor *sd );
extern struct object *create_user_data_mapping( struct object *root, struct unicode_str name,
                                                unsigned int attr, const struct security_descriptor *sd );
extern struct mapping *create_session_mapping( struct object *root, struct unicode_str name,
                                               unsigned int attr, const struct security_descriptor *sd );
extern void set_session_mapping( struct mapping *mapping );

extern session_shm_t *shared_session;
extern volatile void *alloc_shared_object( mem_size_t shm_size );
extern void free_shared_object( volatile void *object_shm );
extern void invalidate_shared_object( volatile void *object_shm );
extern struct obj_locator get_shared_object_locator( volatile void *object_shm );

#define SHARED_WRITE_BEGIN( object_shm, type )                          \
    do {                                                                \
        type *shared = (object_shm);                                    \
        shared_object_t *__obj = CONTAINING_RECORD( shared, shared_object_t, shm );  \
        LONG64 __seq = __obj->seq + 1, __end = __seq + 1;               \
        assert( (__seq & 1) != 0 );                                     \
        WriteRelease64( &__obj->seq, __seq );                           \
        do

#define SHARED_WRITE_END                                                \
        while(0);                                                       \
        assert( __seq == __obj->seq );                                  \
        WriteRelease64( &__obj->seq, __end );                           \
    } while(0)

/* device functions */

extern struct object *create_named_pipe_device( struct object *root, struct unicode_str name,
                                                unsigned int attr, const struct security_descriptor *sd );
extern struct object *create_mailslot_device( struct object *root, struct unicode_str name,
                                              unsigned int attr, const struct security_descriptor *sd );
extern struct object *create_console_device( struct object *root, struct unicode_str name,
                                              unsigned int attr, const struct security_descriptor *sd );
extern struct object *create_socket_device( struct object *root, struct unicode_str name,
                                              unsigned int attr, const struct security_descriptor *sd );
extern struct object *create_unix_device( struct object *root, struct unicode_str name,
                                          unsigned int attr, const struct security_descriptor *sd, const char *unix_path );

/* change notification functions */

extern void do_change_notify( int unix_fd );
extern void sigio_callback(void);
extern struct object *create_dir_obj( struct fd *fd, unsigned int access, mode_t mode );
extern struct dir *get_dir_obj( struct process *process, obj_handle_t handle, unsigned int access );

/* completion */

extern struct completion *get_completion_obj( struct process *process, obj_handle_t handle, unsigned int access );
extern struct reserve *get_completion_reserve_obj( struct process *process, obj_handle_t handle, unsigned int access );
extern void add_completion( struct completion *completion, apc_param_t ckey, apc_param_t cvalue,
                            unsigned int status, apc_param_t information );
extern void cleanup_thread_completion( struct thread *thread );

/* serial port functions */

extern int is_serial_fd( struct fd *fd );
extern struct object *create_serial( struct fd *fd );

/* async I/O functions */

typedef void (*async_completion_callback)( void *private );

extern void free_async_queue( struct async_queue *queue );
extern struct async *create_async( struct fd *fd, struct thread *thread, const struct async_data *data, struct iosb *iosb );
extern struct async *create_request_async( struct fd *fd, const struct async_data *data, int is_system );
extern obj_handle_t async_handoff( struct async *async, data_size_t *result, int force_blocking );
extern void queue_async( struct async_queue *queue, struct async *async );
extern void async_set_timeout( struct async *async, timeout_t timeout, unsigned int status );
extern void async_set_result( struct object *obj, unsigned int status, apc_param_t total );
extern void async_set_completion_callback( struct async *async, async_completion_callback func, void *private );
extern void async_set_unknown_status( struct async *async );
extern void set_async_pending( struct async *async );
extern void async_set_initial_status( struct async *async, unsigned int status );
extern void async_wake_obj( struct async *async );
extern int async_waiting( struct async_queue *queue );
extern int async_queue_has_waiting_asyncs( struct async_queue *queue );
extern void async_terminate( struct async *async, unsigned int status );
extern void async_request_complete( struct async *async, unsigned int status, data_size_t result,
                                    data_size_t out_size, void *out_data );
extern void async_request_complete_alloc( struct async *async, unsigned int status, data_size_t result,
                                          data_size_t out_size, const void *out_data );
extern void async_wake_up( struct async_queue *queue, unsigned int status );
extern struct completion *fd_get_completion( struct fd *fd, apc_param_t *p_key );
extern void fd_copy_completion( struct fd *src, struct fd *dst );
extern struct iosb *async_get_iosb( struct async *async );
extern struct thread *async_get_thread( struct async *async );
extern struct async *find_pending_async( struct async_queue *queue );
extern void cancel_terminating_process_asyncs( struct process *process );
extern void cancel_terminating_thread_asyncs( struct thread *thread );
extern int async_close_obj_handle( struct object *obj, struct process *process, obj_handle_t handle );

static inline void init_async_queue( struct async_queue *queue )
{
    list_init( &queue->queue );
}

static inline int async_queued( struct async_queue *queue )
{
    return !list_empty( &queue->queue );
}


/* magic file access rights for mappings */
#define FILE_MAPPING_IMAGE  0x80000000  /* set for SEC_IMAGE mappings */
#define FILE_MAPPING_WRITE  0x40000000  /* set for writable shared mappings */
#define FILE_MAPPING_ACCESS 0x20000000  /* set for all mappings */

#endif  /* __WINE_SERVER_FILE_H */
