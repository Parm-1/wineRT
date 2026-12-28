/*
 * Server-side advanced local procedure call management
 *
 * Copyright 2026 Zhiyi Zhang for CodeWeavers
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
 *
 */

#include "config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/types.h>

#include "windef.h"
#include "winternl.h"
#include "ntstatus.h"

#include "handle.h"
#include "process.h"
#include "thread.h"
#include "security.h"
#include "request.h"

static const WCHAR alpc_port_name[] = {'A','L','P','C',' ','P','o','r','t'};

struct type_descr alpc_port_type =
{
    { alpc_port_name, sizeof(alpc_port_name) }, /* name */
    ALPC_PORT_ALL_ACCESS,                       /* valid_access */
    {                                           /* mapping */
         STANDARD_RIGHTS_READ | ALPC_PORT_QUERY_STATE,
         DELETE | ALPC_PORT_QUERY_STATE,
         0,
         ALPC_PORT_ALL_ACCESS
    },
};

enum alpc_port_enum_type
{
    CONNECTION_PORT,
    CLIENT_COMMUNICATION_PORT,
    SERVER_COMMUNICATION_PORT
};

enum alpc_port_status
{
    UNINITIALIZED,
    CONNECTED,
    REFUSED,
    DISCONNECTED
};

struct alpc_port
{
    struct object            obj;                   /* object header */
    enum alpc_port_enum_type type;                  /* communication port or connection port */
    enum alpc_port_status    status;                /* port status */
    struct thread           *thread;                /* thread owning the port */
    unsigned int             flags;                 /* flags in port attributes */
    mem_size_t               max_msg_len;           /* max message length in port attributes */
    struct list              queue;                 /* received messages */
    struct list              received;              /* messages delivered to this port */
    struct list              pending;               /* pending connection ports */
    struct list              pending_entry;         /* entry in a connection port */
    struct alpc_port         *connection;            /* named connection port */
    struct alpc_port         *client;                /* client paired with a server port */
    client_ptr_t              port_context;          /* server context for client messages */
    client_ptr_t              connect_message_context;
    obj_handle_t              client_handle;         /* handle value in the client process */
    unsigned int              send_sequence;
    unsigned int              receive_sequence;
    unsigned int              connect_callback_id;
    unsigned int             connect_message_id;    /* pending connection request id */
    void                    *connect_data;           /* saved connection request */
    data_size_t              connect_data_size;
};

struct alpc_port_init_data
{
    enum alpc_port_enum_type type;
    unsigned int             flags;
    mem_size_t               max_msg_len;
};

struct alpc_message
{
    struct list       entry;
    struct token     *sender_token;
    struct alpc_port *sender_port;
    client_ptr_t      port_context;
    client_ptr_t      message_context;
    client_ptr_t      reply_context;
    unsigned int      sequence;
    unsigned int      callback_id;
    unsigned int      valid_attributes;
    apc_param_t       work_on_behalf;
    data_size_t       size;
    unsigned char     data[1];
};

static unsigned int next_message_id = 1;
static unsigned int next_callback_id = 1;

static void alpc_port_dump( struct object *obj, int verbose );
static bool alpc_port_init( struct object *obj, const void *init_data );
static int alpc_port_signaled( struct object *obj, struct wait_queue_entry *entry );
static void alpc_port_destroy( struct object *obj );

static const struct object_ops alpc_port_ops =
{
    .size         = sizeof(struct alpc_port),
    .type         = &alpc_port_type,
    .dump         = alpc_port_dump,
    .init         = alpc_port_init,
    .add_queue    = add_queue,
    .remove_queue = remove_queue,
    .signaled     = alpc_port_signaled,
    .destroy      = alpc_port_destroy
};

static void alpc_port_dump( struct object *obj, int verbose )
{
    struct alpc_port *port = (struct alpc_port *)obj;
    assert( obj->ops == &alpc_port_ops );
    fprintf( stderr, "ALPC Port type=%d status=%d\n", port->type, port->status );
}

static void alpc_port_destroy( struct object *obj )
{
    struct alpc_port *port = (struct alpc_port *)obj;
    struct alpc_message *msg, *next;
    struct alpc_port *client, *client_next;

    assert( obj->ops == &alpc_port_ops );
    LIST_FOR_EACH_ENTRY_SAFE( msg, next, &port->queue, struct alpc_message, entry )
    {
        release_object( msg->sender_token );
        if (msg->sender_port) release_object( msg->sender_port );
        free( msg );
    }
    LIST_FOR_EACH_ENTRY_SAFE( msg, next, &port->received, struct alpc_message, entry )
    {
        release_object( msg->sender_token );
        if (msg->sender_port) release_object( msg->sender_port );
        free( msg );
    }
    if (port->type == CONNECTION_PORT)
    {
        LIST_FOR_EACH_ENTRY_SAFE( client, client_next, &port->pending, struct alpc_port, pending_entry )
        {
            list_remove( &client->pending_entry );
            list_init( &client->pending_entry );
            client->status = REFUSED;
            wake_up( &client->obj, 0 );
            release_object( client );
        }
    }
    free( port->connect_data );
    if (port->connection) release_object( port->connection );
    if (port->client) release_object( port->client );
    release_object( port->thread );
}

static int alpc_port_signaled( struct object *obj, struct wait_queue_entry *entry )
{
    struct alpc_port *port = (struct alpc_port *)obj;

    return !list_empty( &port->queue ) || port->status == REFUSED || port->status == DISCONNECTED;
}

static void init_alpc_port( struct alpc_port *port, enum alpc_port_enum_type type,
                            unsigned int flags, mem_size_t max_msg_len )
{
    port->type = type;
    port->status = UNINITIALIZED;
    port->thread = (struct thread *)grab_object( current );
    port->flags = flags;
    port->max_msg_len = max_msg_len;
    list_init( &port->queue );
    list_init( &port->received );
    list_init( &port->pending );
    list_init( &port->pending_entry );
    port->connection = NULL;
    port->client = NULL;
    port->port_context = 0;
    port->connect_message_context = 0;
    port->client_handle = 0;
    port->send_sequence = 0;
    port->receive_sequence = 0;
    port->connect_callback_id = 0;
    port->connect_message_id = 0;
    port->connect_data = NULL;
    port->connect_data_size = 0;
}

static bool alpc_port_init( struct object *obj, const void *init_data )
{
    const struct alpc_port_init_data *data = init_data;

    init_alpc_port( (struct alpc_port *)obj, data->type, data->flags, data->max_msg_len );
    return true;
}

static struct alpc_message *alloc_alpc_message( const void *data, data_size_t size )
{
    struct alpc_message *msg;

    if (!(msg = mem_alloc( offsetof( struct alpc_message, data[size] ) ))) return NULL;
    msg->sender_token = (struct token *)grab_object( thread_get_impersonation_token( current ) );
    msg->sender_port = NULL;
    msg->port_context = 0;
    msg->message_context = 0;
    msg->reply_context = 0;
    msg->sequence = 0;
    msg->callback_id = 0;
    msg->valid_attributes = 0;
    msg->work_on_behalf = ((apc_param_t)current->process->id << 32) | current->id;
    msg->size = size;
    memcpy( msg->data, data, size );
    return msg;
}

static void free_alpc_message( struct alpc_message *msg )
{
    if (!msg) return;
    release_object( msg->sender_token );
    if (msg->sender_port) release_object( msg->sender_port );
    free( msg );
}

static struct alpc_message *find_alpc_message( struct list *list, unsigned int message_id )
{
    struct alpc_message *msg;

    LIST_FOR_EACH_ENTRY( msg, list, struct alpc_message, entry )
    {
        ALPC_PORT_MESSAGE *header;

        if (msg->size < sizeof(*header)) continue;
        header = (ALPC_PORT_MESSAGE *)msg->data;
        if (header->MessageId == message_id) return msg;
    }
    return NULL;
}

static void queue_alpc_message( struct alpc_port *port, struct alpc_message *msg )
{
    list_add_tail( &port->queue, &msg->entry );
    wake_up( &port->obj, 0 );
}

static void stamp_alpc_message( struct alpc_message *msg, unsigned int type,
                                unsigned int message_id )
{
    ALPC_PORT_MESSAGE *header;

    if (msg->size < sizeof(*header)) return;
    header = (ALPC_PORT_MESSAGE *)msg->data;
    header->Type = type;
    header->ClientId.UniqueProcess = ULongToHandle( current->process->id );
    header->ClientId.UniqueThread = ULongToHandle( current->id );
    header->MessageId = message_id;
    header->CallbackId = msg->callback_id;
}

static struct alpc_port *alpc_create_port( struct object *root, struct unicode_str name,
                                           unsigned int attr, const struct security_descriptor *sd,
                                           enum alpc_port_enum_type type, unsigned int flags,
                                           mem_size_t max_msg_len )
{
    struct alpc_port *port;
    struct alpc_port_init_data data = { .type = type, .flags = flags, .max_msg_len = max_msg_len };
    struct object_params params = { .ops = &alpc_port_ops, .root = root, .name = name,
                                    .attr = attr, .sd = sd, .init_data = &data };

    port = create_named_object( &params );
    if (port)
    {
        if (get_error() == STATUS_OBJECT_NAME_EXISTS)
        {
            release_object( port );
            return NULL;
        }
    }

    return port;
}

/* Create an ALPC port */
DECL_HANDLER(alpc_create_port)
{
    struct alpc_port *alpc_port;
    struct alpc_port_init_data data = { .type = CONNECTION_PORT, .flags = req->flags,
                                        .max_msg_len = req->max_msg_len };
    struct object_params params = { .ops = &alpc_port_ops, .init_data = &data };

    if (!get_req_object_attributes( &params )) return;

    if ((alpc_port = alpc_create_port( params.root, params.name, params.attr, params.sd,
                                       data.type, data.flags, data.max_msg_len )))
    {
        reply->handle = alloc_handle( current->process, alpc_port, ALPC_PORT_ALL_ACCESS, params.attr );
        release_object( alpc_port );
    }

    if (params.root) release_object( params.root );
}

DECL_HANDLER(alpc_connect)
{
    const unsigned char *data = get_req_data();
    data_size_t data_size = get_req_data_size();
    struct alpc_port *connection = NULL, *client = NULL;
    struct alpc_message *msg = NULL;
    struct unicode_str name;
    struct object_params params = { .ops = &alpc_port_ops, .attr = OBJ_CASE_INSENSITIVE };

    if (req->name_len > data_size || req->message_len > data_size - req->name_len ||
        req->message_len < sizeof(ALPC_PORT_MESSAGE))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    name.str = (const WCHAR *)data;
    name.len = req->name_len;
    params.name = name;
    if (!(connection = open_named_object( &params ))) return;
    if (connection->type != CONNECTION_PORT)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        goto done;
    }
    if (req->message_len > connection->max_msg_len)
    {
        set_error( STATUS_PORT_MESSAGE_TOO_LONG );
        goto done;
    }
    if (!(client = alloc_object( &alpc_port_ops ))) goto done;
    init_alpc_port( client, CLIENT_COMMUNICATION_PORT, req->flags, req->max_msg_len );
    client->connection = (struct alpc_port *)grab_object( connection );
    client->connect_message_context = req->message_context;
    client->connect_message_id = next_message_id++;
    if (!(client->connect_data = memdup( data + req->name_len, req->message_len ))) goto done;
    client->connect_data_size = req->message_len;
    if (!(msg = alloc_alpc_message( client->connect_data, client->connect_data_size ))) goto done;
    msg->sequence = ++connection->receive_sequence;
    msg->callback_id = next_callback_id++;
    msg->valid_attributes = ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE;
    client->connect_callback_id = msg->callback_id;
    stamp_alpc_message( msg, ALPC_MESSAGE_TYPE_CONNECTION_REQUEST |
                       ((req->flags & ALPC_SYNC_CONNECTION) ? 0x2000 : 0),
                       client->connect_message_id );

    if (!(reply->handle = alloc_handle( current->process, client, ALPC_PORT_ALL_ACCESS, 0 ))) goto done;
    client->client_handle = reply->handle;
    list_add_tail( &connection->pending, &client->pending_entry );
    grab_object( client );
    queue_alpc_message( connection, msg );
    msg = NULL;
    set_error( STATUS_PENDING );

done:
    free_alpc_message( msg );
    if (client) release_object( client );
    if (connection) release_object( connection );
}

DECL_HANDLER(alpc_accept)
{
    struct alpc_port *connection, *client = NULL, *candidate, *server = NULL;
    struct alpc_message *connect_msg, *reply_msg = NULL;

    if (!(connection = (struct alpc_port *)get_handle_obj( current->process, req->connection,
                                                           0, &alpc_port_ops ))) return;
    LIST_FOR_EACH_ENTRY( candidate, &connection->pending, struct alpc_port, pending_entry )
    {
        if (candidate->connect_message_id != req->message_id) continue;
        client = candidate;
        break;
    }
    if (!client)
    {
        set_error( STATUS_REPLY_MESSAGE_MISMATCH );
        goto done;
    }

    if ((connect_msg = find_alpc_message( &connection->received, req->message_id )))
    {
        list_remove( &connect_msg->entry );
        free_alpc_message( connect_msg );
    }

    if (!req->accept)
    {
        list_remove( &client->pending_entry );
        list_init( &client->pending_entry );
        client->status = REFUSED;
        wake_up( &client->obj, 0 );
        release_object( client );
        goto done;
    }

    if (!(server = alloc_object( &alpc_port_ops ))) goto done;
    init_alpc_port( server, SERVER_COMMUNICATION_PORT, connection->flags, connection->max_msg_len );
    server->status = CONNECTED;
    server->connection = (struct alpc_port *)grab_object( connection );
    server->client = (struct alpc_port *)grab_object( client );
    server->port_context = req->port_context;
    client->port_context = req->port_context;
    if (!(reply_msg = alloc_alpc_message( client->connect_data, client->connect_data_size ))) goto done;
    reply_msg->port_context = client->client_handle;
    reply_msg->message_context = client->connect_message_context;
    reply_msg->sequence = ++client->receive_sequence;
    reply_msg->callback_id = client->connect_callback_id;
    reply_msg->valid_attributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    stamp_alpc_message( reply_msg, ALPC_MESSAGE_TYPE_CONNECTION_REPLY, client->connect_message_id );
    if (!(reply->handle = alloc_handle( current->process, server, ALPC_PORT_ALL_ACCESS, 0 ))) goto done;

    list_remove( &client->pending_entry );
    list_init( &client->pending_entry );
    client->status = CONNECTED;
    queue_alpc_message( client, reply_msg );
    reply_msg = NULL;
    release_object( client );

done:
    free_alpc_message( reply_msg );
    if (server) release_object( server );
    release_object( connection );
}

DECL_HANDLER(alpc_send)
{
    const void *data = get_req_data();
    data_size_t size = get_req_data_size();
    struct alpc_port *port, *destination = NULL, *destination_ref = NULL;
    struct alpc_message *msg, *request_msg;
    ALPC_PORT_MESSAGE *header;
    unsigned int type, message_id;

    if (size < sizeof(ALPC_PORT_MESSAGE) || size != req->message_len)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(port = (struct alpc_port *)get_handle_obj( current->process, req->port, 0,
                                                     &alpc_port_ops ))) return;
    if (size > port->max_msg_len)
    {
        set_error( STATUS_PORT_MESSAGE_TOO_LONG );
        goto done;
    }
    if (!(msg = alloc_alpc_message( data, size ))) goto done;
    header = (ALPC_PORT_MESSAGE *)msg->data;

    if (port->type == CLIENT_COMMUNICATION_PORT)
    {
        destination = port->connection;
        msg->sender_port = (struct alpc_port *)grab_object( port );
        msg->port_context = port->port_context;
        msg->reply_context = req->message_context;
        msg->sequence = ++port->send_sequence;
        msg->callback_id = next_callback_id++;
        msg->valid_attributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE |
                                (req->valid_attributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE);
        if (!(msg->valid_attributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE))
            msg->work_on_behalf = 0;
        type = (req->flags & ALPC_MSGFLG_SYNC_REQUEST) ?
               ALPC_MESSAGE_TYPE_REQUEST | 0x2000 : ALPC_MESSAGE_TYPE_DATAGRAM;
        message_id = port->connect_message_id;
    }
    else if (port->type == SERVER_COMMUNICATION_PORT)
    {
        destination = port->client;
        type = (req->flags & ALPC_MSGFLG_REPLY_MESSAGE) ?
               ALPC_MESSAGE_TYPE_REPLY : ALPC_MESSAGE_TYPE_DATAGRAM;
        message_id = header->MessageId ? header->MessageId : next_message_id++;
        if (req->flags & ALPC_MSGFLG_REPLY_MESSAGE)
        {
            request_msg = find_alpc_message( &port->connection->received, header->MessageId );
            if (request_msg)
            {
                msg->message_context = request_msg->reply_context;
                msg->callback_id = request_msg->callback_id;
                list_remove( &request_msg->entry );
                free_alpc_message( request_msg );
            }
            msg->port_context = port->client->client_handle;
            msg->sequence = ++port->client->receive_sequence;
            msg->valid_attributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
        }
    }
    else if (port->type == CONNECTION_PORT &&
             (req->flags & ALPC_MSGFLG_SYNC_REQUEST) &&
             !(req->flags & ALPC_MSGFLG_REPLY_MESSAGE))
    {
        destination = port;
        msg->sender_port = (struct alpc_port *)grab_object( port );
        msg->port_context = port->port_context;
        msg->reply_context = req->message_context;
        msg->sequence = ++port->send_sequence;
        msg->callback_id = next_callback_id++;
        msg->valid_attributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE |
                                (req->valid_attributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE);
        if (!(msg->valid_attributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE))
            msg->work_on_behalf = 0;
        type = ALPC_MESSAGE_TYPE_REQUEST | 0x2000;
        message_id = next_message_id++;
    }
    else if (port->type == CONNECTION_PORT && (req->flags & ALPC_MSGFLG_REPLY_MESSAGE))
    {
        if (!header->MessageId)
        {
            destination = port;
            type = ALPC_MESSAGE_TYPE_DATAGRAM;
            if (!port->connect_message_id) port->connect_message_id = next_message_id++;
            message_id = port->connect_message_id;
            msg->message_context = req->message_context;
            msg->sequence = ++port->receive_sequence;
            msg->callback_id = next_callback_id++;
        }
        else
        {
            request_msg = find_alpc_message( &port->received, header->MessageId );
            if (!request_msg || !request_msg->sender_port)
            {
                free_alpc_message( msg );
                set_error( STATUS_REPLY_MESSAGE_MISMATCH );
                goto done;
            }
            destination = destination_ref = (struct alpc_port *)grab_object( request_msg->sender_port );
            type = ALPC_MESSAGE_TYPE_REPLY;
            message_id = ((ALPC_PORT_MESSAGE *)request_msg->data)->MessageId;
            msg->port_context = destination->client_handle;
            msg->message_context = request_msg->reply_context;
            msg->sequence = ++destination->receive_sequence;
            msg->callback_id = request_msg->callback_id;
            msg->valid_attributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
            list_remove( &request_msg->entry );
            free_alpc_message( request_msg );
        }
    }
    else
    {
        free_alpc_message( msg );
        set_error( STATUS_INVALID_PORT_HANDLE );
        goto done;
    }

    stamp_alpc_message( msg, type, message_id );
    queue_alpc_message( destination, msg );
    if (destination_ref) release_object( destination_ref );

done:
    release_object( port );
}

DECL_HANDLER(alpc_receive)
{
    struct alpc_port *port;
    struct list *entry;
    struct alpc_message *msg;

    if (!(port = (struct alpc_port *)get_handle_obj( current->process, req->port, 0,
                                                     &alpc_port_ops ))) return;
    if (!(entry = list_head( &port->queue )))
    {
        if (port->status == REFUSED) set_error( STATUS_PORT_CONNECTION_REFUSED );
        else if (port->status == DISCONNECTED) set_error( STATUS_PORT_DISCONNECTED );
        else
        {
            reply->wait_handle = req->port;
            set_error( STATUS_PENDING );
        }
        release_object( port );
        return;
    }

    msg = LIST_ENTRY( entry, struct alpc_message, entry );
    reply->message_len = msg->size;
    reply->port_context = msg->port_context;
    reply->message_context = msg->message_context;
    reply->sequence = msg->sequence;
    reply->callback_id = msg->callback_id;
    reply->valid_attributes = msg->valid_attributes;
    reply->work_on_behalf = msg->work_on_behalf;
    if (msg->size > get_reply_max_size()) set_error( STATUS_BUFFER_TOO_SMALL );
    else
    {
        list_remove( entry );
        set_reply_data( msg->data, msg->size );
        list_add_tail( &port->received, &msg->entry );
    }
    release_object( port );
}

DECL_HANDLER(alpc_impersonate)
{
    struct alpc_port *port;
    struct alpc_message *msg;
    struct list *received;
    struct token *token;

    if (!(port = (struct alpc_port *)get_handle_obj( current->process, req->port, 0,
                                                     &alpc_port_ops ))) return;
    received = &port->received;
    if (port->type == SERVER_COMMUNICATION_PORT && port->connection)
        received = &port->connection->received;
    if (!(msg = find_alpc_message( received, req->message_id )))
    {
        set_error( STATUS_REPLY_MESSAGE_MISMATCH );
        release_object( port );
        return;
    }
    if (!(token = token_duplicate( msg->sender_token, 0, SecurityImpersonation,
                                   NULL, NULL, 0, NULL, 0 )))
    {
        release_object( port );
        return;
    }
    if (current->token) release_object( current->token );
    current->token = token;
    release_object( port );
}

DECL_HANDLER(alpc_disconnect)
{
    struct alpc_port *port;

    if (!(port = (struct alpc_port *)get_handle_obj( current->process, req->port, 0,
                                                     &alpc_port_ops ))) return;
    port->status = DISCONNECTED;
    wake_up( &port->obj, 0 );
    if (port->type == SERVER_COMMUNICATION_PORT && port->client)
    {
        port->client->status = DISCONNECTED;
        wake_up( &port->client->obj, 0 );
    }
    release_object( port );
}
