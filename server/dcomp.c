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
    unsigned char records[4 * 0x38];
};

static const struct object_ops composition_input_sink_ops =
{
    .size = sizeof(struct composition_input_sink),
    .type = &composition_type,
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
