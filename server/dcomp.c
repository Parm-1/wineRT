/* Server-side DirectComposition shared-resource lifetime. */

#include "config.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#include "windef.h"

#include "handle.h"
#include "object.h"
#include "process.h"
#include "request.h"
#include "security.h"
#include "thread.h"
#include "user.h"
#include "wine/dcomp_shared.h"

static const WCHAR composition_name[] = {'C','o','m','p','o','s','i','t','i','o','n'};

static struct type_descr composition_type =
{
    { composition_name, sizeof(composition_name) },
    STANDARD_RIGHTS_REQUIRED | 3,
    { READ_CONTROL | 1, READ_CONTROL | 2, READ_CONTROL, STANDARD_RIGHTS_REQUIRED | 3 },
};

struct composition_input_sink
{
    struct object obj;
    struct luid luid;
    struct process *process;
    unsigned char records[4 * 0x38];
};

static void composition_input_sink_destroy( struct object *obj )
{
    struct composition_input_sink *sink = (struct composition_input_sink *)obj;

    release_object( sink->process );
}

static const struct object_ops composition_input_sink_ops =
{
    .size = sizeof(struct composition_input_sink),
    .type = &composition_type,
    .destroy = composition_input_sink_destroy,
};

DECL_HANDLER(composition_input_sink_create)
{
    struct composition_input_sink *sink;

    if (get_req_data_size() != sizeof(sink->records))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(sink = alloc_object( &composition_input_sink_ops ))) return;
    allocate_luid( &sink->luid );
    sink->process = (struct process *)grab_object( current->process );
    memcpy( sink->records, get_req_data(), sizeof(sink->records) );
    reply->handle = alloc_handle( current->process, sink, READ_CONTROL | 3, 0 );
    release_object( sink );
}

DECL_HANDLER(composition_input_sink_query_luid)
{
    struct composition_input_sink *sink;

    if (!(sink = (struct composition_input_sink *)get_handle_obj( current->process,
            req->handle, 1, &composition_input_sink_ops ))) return;
    reply->luid = sink->luid;
    release_object( sink );
}

DECL_HANDLER(dcomp_input_sink_retain)
{
    struct composition_input_sink *sink;

    if (!(sink = (struct composition_input_sink *)get_handle_obj( current->process,
            req->handle, 1, &composition_input_sink_ops ))) return;
    if (sink->process != current->process)
    {
        release_object( sink );
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    reply->retained = alloc_handle( current->process, sink, READ_CONTROL | 3, 0 );
    release_object( sink );
}

struct dcomp_input_entry
{
    struct composition_input_sink *sink;
    struct rectangle bounds;
    unsigned int scale[2], offset[2];
};

struct dcomp_input_target
{
    struct object obj;
    struct list entry;
    struct process *process;
    user_handle_t hwnd;
    unsigned int topmost, count;
    struct dcomp_input_entry *regions;
};

static struct list dcomp_input_targets = LIST_INIT(dcomp_input_targets);

static void dcomp_input_entries_free( struct dcomp_input_entry *regions, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; ++i) if (regions[i].sink) release_object( regions[i].sink );
    free( regions );
}

static void dcomp_input_target_destroy( struct object *obj )
{
    struct dcomp_input_target *target = (struct dcomp_input_target *)obj;

    list_remove( &target->entry );
    dcomp_input_entries_free( target->regions, target->count );
    release_object( target->process );
}

static const struct object_ops dcomp_input_target_ops =
{
    .size = sizeof(struct dcomp_input_target),
    .type = &no_type,
    .destroy = dcomp_input_target_destroy,
};

DECL_HANDLER(dcomp_input_regions_set)
{
    const struct dcomp_input_region *wire = get_req_data();
    struct dcomp_input_entry *regions = NULL;
    struct dcomp_input_target *target = NULL;
    struct thread *thread;
    unsigned int count, i, j;

    if (get_req_data_size() % sizeof(*wire) || req->topmost > 1
            || get_req_data_size() / sizeof(*wire) > WINE_DCOMP_INPUT_MAX_REGIONS)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    count = get_req_data_size() / sizeof(*wire);
    if (!(thread = get_window_thread( req->hwnd )))
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    if (thread->process != current->process)
    {
        release_object( thread );
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    release_object( thread );
    if (req->handle)
    {
        if (!(target = (struct dcomp_input_target *)get_handle_obj( current->process,
                req->handle, 0, &dcomp_input_target_ops ))) return;
        if (target->process != current->process || target->hwnd != req->hwnd
                || target->topmost != req->topmost)
        {
            set_error( target->process != current->process ? STATUS_ACCESS_DENIED : STATUS_INVALID_PARAMETER );
            goto done;
        }
    }
    if (count && !(regions = mem_alloc( count * sizeof(*regions) ))) goto done;
    if (regions) memset( regions, 0, count * sizeof(*regions) );
    for (i = 0; i < count; ++i)
    {
        if (wire[i].bounds.left > wire[i].bounds.right || wire[i].bounds.top > wire[i].bounds.bottom)
        {
            set_error( STATUS_INVALID_PARAMETER );
            goto done;
        }
        for (j = 0; j < 2; ++j)
        {
            if ((wire[i].scale[j] & 0x7f800000) == 0x7f800000 ||
                (wire[i].offset[j] & 0x7f800000) == 0x7f800000 ||
                wire[i].scale[j] > 0x80000000)
            {
                set_error( STATUS_INVALID_PARAMETER );
                goto done;
            }
        }
        if (!(regions[i].sink = (struct composition_input_sink *)get_handle_obj( current->process,
                wire[i].sink, 1, &composition_input_sink_ops ))) goto done;
        if (regions[i].sink->process != current->process)
        {
            set_error( STATUS_ACCESS_DENIED );
            goto done;
        }
        regions[i].bounds = wire[i].bounds;
        memcpy( regions[i].scale, wire[i].scale, sizeof(regions[i].scale) );
        memcpy( regions[i].offset, wire[i].offset, sizeof(regions[i].offset) );
    }
    if (!target)
    {
        if (!(target = alloc_object( &dcomp_input_target_ops ))) goto done;
        list_init( &target->entry );
        target->process = (struct process *)grab_object( current->process );
        target->hwnd = req->hwnd;
        target->topmost = req->topmost;
        target->regions = NULL;
        target->count = 0;
        if (!(reply->retained = alloc_handle( current->process, target, STANDARD_RIGHTS_ALL, 0 ))) goto done;
        if (target->topmost) list_add_head( &dcomp_input_targets, &target->entry );
        else list_add_tail( &dcomp_input_targets, &target->entry );
    }
    else reply->retained = req->handle;
    dcomp_input_entries_free( target->regions, target->count );
    target->regions = regions;
    target->count = count;
    regions = NULL;
done:
    if (regions) dcomp_input_entries_free( regions, count );
    if (target) release_object( target );
}

user_handle_t dcomp_input_window_from_point( user_handle_t scope, user_handle_t hit, int x, int y,
                                             struct hardware_msg_data *data )
{
    struct dcomp_input_target *target;
    unsigned int i, type;
    client_ptr_t hwnd;
    int cx, cy, origin[2];

    if (!scope) return 0;
    LIST_FOR_EACH_ENTRY(target, &dcomp_input_targets, struct dcomp_input_target, entry)
    {
        /* A sibling covering a nested target must keep the input. */
        if (target->hwnd != scope && (!is_child_window( scope, target->hwnd )
                || (hit != target->hwnd && !is_child_window( target->hwnd, hit )))) continue;
        cx = x;
        cy = y;
        if (!dcomp_window_client_point( target->hwnd, &cx, &cy, origin )) continue;
        for (i = target->count; i; --i)
        {
            struct dcomp_input_entry *region = &target->regions[i - 1];

            if (cx < region->bounds.left || cy < region->bounds.top
                    || cx >= region->bounds.right || cy >= region->bounds.bottom) continue;
            memcpy( &type, region->sink->records, sizeof(type) );
            if (type != 2) continue;
            memcpy( &hwnd, region->sink->records + 8, sizeof(hwnd) );
            data->composition = 1;
            if (!dcomp_input_sink_window_valid( hwnd, target->process )) return 0;
            memcpy( data->transform.scale, region->scale, sizeof(region->scale) );
            memcpy( data->transform.offset, region->offset, sizeof(region->offset) );
            memcpy( data->transform.origin, origin, sizeof(origin) );
            return hwnd;
        }
    }
    return 0;
}

/* Cursor changes can arrive without a mouse message, even after a visual
 * has been detached. Avoid walking the window tree on ordinary desktops. */
user_handle_t dcomp_cursor_window_from_point( user_handle_t scope, int x, int y )
{
    struct hardware_msg_data data;

    if (!scope || list_empty( &dcomp_input_targets )) return 0;
    return dcomp_input_window_from_point( scope, window_handle_from_point( scope, x, y ), x, y, &data );
}

struct dcomp_shared_resource;

struct dcomp_shared_endpoint
{
    struct object obj;
    struct dcomp_shared_resource *resource;
    unsigned int role;
};

struct dcomp_shared_resource
{
    struct object obj;
    unsigned int resource_type;
    object_id_t id;
    struct process *client;
    struct event *destroyed;
    struct dcomp_shared_endpoint *producer;
    struct dcomp_shared_endpoint *consumer;
};

static const struct object_ops dcomp_shared_resource_ops;
static object_id_t next_shared_id;

static void dcomp_shared_endpoint_destroy( struct object *obj )
{
    struct dcomp_shared_endpoint *endpoint = (struct dcomp_shared_endpoint *)obj;

    if (endpoint->role == WINE_DCOMP_SHARED_TARGET)
    {
        assert( endpoint->resource->producer == endpoint );
        endpoint->resource->producer = NULL;
    }
    else
    {
        assert( endpoint->resource->consumer == endpoint );
        endpoint->resource->consumer = NULL;
    }
    release_object( endpoint->resource );
}

static const struct object_ops dcomp_shared_endpoint_ops =
{
    .size = sizeof(struct dcomp_shared_endpoint),
    .type = &no_type,
    .destroy = dcomp_shared_endpoint_destroy,
};

static void dcomp_shared_resource_destroy( struct object *obj )
{
    struct dcomp_shared_resource *resource = (struct dcomp_shared_resource *)obj;

    assert( obj->ops == &dcomp_shared_resource_ops );
    assert( !resource->producer );
    assert( !resource->consumer );
    if (resource->destroyed)
    {
        set_event( resource->destroyed );
        release_object( resource->destroyed );
    }
    if (resource->client) release_object( resource->client );
}

static const struct object_ops dcomp_shared_resource_ops =
{
    .size = sizeof(struct dcomp_shared_resource),
    .type = &no_type,
    .destroy = dcomp_shared_resource_destroy,
};

static void dcomp_shared_reap_client( struct dcomp_shared_resource *resource )
{
    if (!resource->client || resource->client->running_threads) return;
    release_object( resource->client );
    resource->client = NULL;
    if (resource->destroyed)
    {
        release_object( resource->destroyed );
        resource->destroyed = NULL;
    }
}

DECL_HANDLER(dcomp_shared_resource_create)
{
    struct dcomp_shared_resource *resource;

    if (req->resource_type != 0xb8)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return;
    }
    if (next_shared_id == ~(object_id_t)0)
    {
        set_error( STATUS_NO_MEMORY );
        return;
    }
    if (!(resource = alloc_object( &dcomp_shared_resource_ops ))) return;
    resource->resource_type = req->resource_type;
    resource->id = ++next_shared_id;
    resource->client = NULL;
    resource->destroyed = NULL;
    resource->producer = NULL;
    resource->consumer = NULL;
    reply->handle = alloc_handle( current->process, resource, STANDARD_RIGHTS_ALL, OBJ_INHERIT );
    release_object( resource );
}

DECL_HANDLER(dcomp_shared_resource_attach)
{
    struct dcomp_shared_resource *resource;
    struct dcomp_shared_endpoint *endpoint;
    struct event *event = NULL;
    obj_handle_t retained = 0;

    if (req->role > WINE_DCOMP_SHARED_TARGET)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(resource = (struct dcomp_shared_resource *)get_handle_obj( current->process,
            req->handle, 0, &dcomp_shared_resource_ops ))) return;
    dcomp_shared_reap_client( resource );
    if (resource->resource_type != 0xb8)
        set_error( STATUS_INVALID_PARAMETER );
    else if (resource->client && resource->client != current->process)
        set_error( STATUS_NOT_SUPPORTED );
    else if (req->role == WINE_DCOMP_SHARED_TARGET ? resource->producer : resource->consumer)
        set_error( STATUS_ACCESS_DENIED );
    else if ((event = get_event_obj( current->process, req->destroyed, EVENT_MODIFY_STATE )))
    {
        if ((endpoint = alloc_object( &dcomp_shared_endpoint_ops )))
        {
            endpoint->resource = (struct dcomp_shared_resource *)grab_object( resource );
            endpoint->role = req->role;
            if (req->role == WINE_DCOMP_SHARED_TARGET) resource->producer = endpoint;
            else resource->consumer = endpoint;
            retained = alloc_handle( current->process, endpoint, STANDARD_RIGHTS_ALL, 0 );
            release_object( endpoint );
        }
        if (retained)
        {
            if (!resource->client)
            {
                resource->client = (struct process *)grab_object( current->process );
                resource->destroyed = (struct event *)grab_object( event );
                reply->first_binding = 1;
            }
            reply->resource_id = resource->id;
            reply->retained = retained;
        }
    }
    if (event) release_object( event );
    release_object( resource );
}
