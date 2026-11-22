/*
 * Advanced Local Procedure Call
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
 */

#if 0
#pragma makedep unix
#endif

#include "ntstatus.h"
#include "wine/debug.h"
#include "wine/server.h"
#include "unix_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(alpc);

static void trace_alpc_payload( const char *direction, const void *data, SIZE_T size )
{
    const char *bytes = data;
    SIZE_T offset;

    if (!TRACE_ON(alpc)) return;
    for (offset = 0; offset < size; offset += 32)
        TRACE( "%s payload +%04lx %s.\n", direction, (unsigned long)offset,
               debugstr_an( bytes + offset, min( size - offset, 32 ) ) );
}

static ALPC_CONTEXT_ATTR *get_alpc_context_attr( ALPC_MESSAGE_ATTRIBUTES *attributes )
{
    unsigned char *ptr;

    if (!attributes || !(attributes->AllocatedAttributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)) return NULL;
    ptr = (unsigned char *)(attributes + 1);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_SECURITY_ATTRIBUTE) ptr += sizeof(ALPC_SECURITY_ATTR);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_VIEW_ATTRIBUTE) ptr += sizeof(ALPC_VIEW_ATTR);
    return (ALPC_CONTEXT_ATTR *)ptr;
}

static ALPC_WORK_ON_BEHALF_ATTR *get_alpc_work_on_behalf_attr( ALPC_MESSAGE_ATTRIBUTES *attributes )
{
    unsigned char *ptr;

    if (!attributes || !(attributes->AllocatedAttributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE))
        return NULL;
    ptr = (unsigned char *)(attributes + 1);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_SECURITY_ATTRIBUTE) ptr += sizeof(ALPC_SECURITY_ATTR);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_VIEW_ATTRIBUTE) ptr += sizeof(ALPC_VIEW_ATTR);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE) ptr += sizeof(ALPC_CONTEXT_ATTR);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_HANDLE_ATTRIBUTE) ptr += sizeof(ALPC_HANDLE_ATTR);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_TOKEN_ATTRIBUTE) ptr += sizeof(ALPC_TOKEN_ATTR);
    if (attributes->AllocatedAttributes & ALPC_MESSAGE_DIRECT_ATTRIBUTE) ptr += sizeof(ALPC_DIRECT_ATTR);
    return (ALPC_WORK_ON_BEHALF_ATTR *)ptr;
}

static client_ptr_t get_alpc_message_context( ALPC_MESSAGE_ATTRIBUTES *attributes )
{
    ALPC_CONTEXT_ATTR *context;

    if (!attributes || !(attributes->ValidAttributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)) return 0;
    if (!(context = get_alpc_context_attr( attributes ))) return 0;
    return wine_server_client_ptr( context->MessageContext );
}

static void set_alpc_context_attr( ALPC_MESSAGE_ATTRIBUTES *attributes, client_ptr_t port_context,
                                   client_ptr_t message_context, unsigned int sequence,
                                   unsigned int message_id, unsigned int callback_id,
                                   unsigned int valid_attributes )
{
    ALPC_CONTEXT_ATTR *context;

    if (!(context = get_alpc_context_attr( attributes ))) return;
    context->PortContext = wine_server_get_ptr( port_context );
    context->MessageContext = wine_server_get_ptr( message_context );
    context->Sequence = sequence;
    context->MessageId = message_id;
    context->CallbackId = callback_id;
    attributes->ValidAttributes &= ~ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    attributes->ValidAttributes |= valid_attributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    TRACE( "context attr port %p message %p sequence %u id %u callback %u valid %#x.\n",
           context->PortContext, context->MessageContext, context->Sequence,
           context->MessageId, context->CallbackId, attributes->ValidAttributes );
}

static void set_alpc_work_on_behalf_attr( ALPC_MESSAGE_ATTRIBUTES *attributes,
                                          apc_param_t ticket, unsigned int valid_attributes )
{
    ALPC_WORK_ON_BEHALF_ATTR *work;

    if (!(work = get_alpc_work_on_behalf_attr( attributes ))) return;
    work->Ticket = (valid_attributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE) ? ticket : 0;
    attributes->ValidAttributes &= ~ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE;
    attributes->ValidAttributes |= valid_attributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE;
    TRACE( "work-on-behalf attr ticket %s valid %#x.\n",
           wine_dbgstr_longlong( work->Ticket ), attributes->ValidAttributes );
}

static NTSTATUS alpc_receive_message( HANDLE port_handle, ALPC_PORT_MESSAGE *message,
                                      SIZE_T *message_size, ALPC_MESSAGE_ATTRIBUTES *attributes,
                                      LARGE_INTEGER *timeout, BOOL wait_for_sync_reply )
{
    HANDLE wait_handle;
    data_size_t received_size;
    client_ptr_t port_context, message_context;
    unsigned int sequence, callback_id, valid_attributes;
    apc_param_t work_on_behalf;
    unsigned int status;

    if (!message || !message_size) return STATUS_INVALID_PARAMETER;

    for (;;)
    {
        wait_handle = NULL;
        received_size = 0;
        port_context = message_context = 0;
        sequence = callback_id = valid_attributes = 0;
        work_on_behalf = 0;
        SERVER_START_REQ( alpc_receive )
        {
            req->port = wine_server_obj_handle( port_handle );
            wine_server_set_reply( req, message, min( *message_size, ~(data_size_t)0 ) );
            status = wine_server_call( req );
            wait_handle = wine_server_ptr_handle( reply->wait_handle );
            received_size = reply->message_len;
            port_context = reply->port_context;
            message_context = reply->message_context;
            sequence = reply->sequence;
            callback_id = reply->callback_id;
            valid_attributes = reply->valid_attributes;
            work_on_behalf = reply->work_on_behalf;
        }
        SERVER_END_REQ;

        if (status != STATUS_PENDING)
        {
            *message_size = received_size;
            if (!status)
                set_alpc_context_attr( attributes, port_context, message_context, sequence,
                                       message->MessageId, callback_id, valid_attributes );
            if (!status)
                set_alpc_work_on_behalf_attr( attributes, work_on_behalf, valid_attributes );
            if (!status)
            {
                TRACE( "received length %u data %u type %#x id %u callback %u client %p/%p.\n",
                       message->TotalLength, message->DataLength, message->Type,
                       message->MessageId, message->CallbackId,
                       message->ClientId.UniqueProcess, message->ClientId.UniqueThread );
                trace_alpc_payload( "receive", message + 1, message->DataLength );
            }
            return status;
        }
        if (!timeout)
        {
            if (!wait_for_sync_reply) return STATUS_UNSUCCESSFUL;
            status = server_wait_for_object( wait_handle, FALSE, NULL );
        }
        else if (timeout->QuadPart)
            status = server_wait_for_object( wait_handle, FALSE, timeout );
        else
            status = STATUS_TIMEOUT;
        if (status != WAIT_OBJECT_0) return status;
    }
}

NTSTATUS WINAPI NtAlpcAcceptConnectPort( HANDLE *communication_port, HANDLE connection_port,
                                         DWORD flags, OBJECT_ATTRIBUTES *obj_attr,
                                         ALPC_PORT_ATTRIBUTES *port_attr, void *port_context,
                                         ALPC_PORT_MESSAGE *send_msg,
                                         ALPC_MESSAGE_ATTRIBUTES *send_msg_attr, BOOLEAN accept )
{
    unsigned int status;

    TRACE( "%p, %p, %#x, %p, %p, %p, %p, %p, %d.\n", communication_port, connection_port,
           (unsigned int)flags, obj_attr, port_attr, port_context, send_msg, send_msg_attr, accept );

    if (!communication_port || !send_msg) return STATUS_INVALID_PARAMETER;
    *communication_port = NULL;
    if (obj_attr || port_attr || send_msg_attr)
        FIXME( "ignoring accept attributes.\n" );

    SERVER_START_REQ( alpc_accept )
    {
        req->connection = wine_server_obj_handle( connection_port );
        req->message_id = send_msg->MessageId;
        req->port_context = wine_server_client_ptr( port_context );
        req->accept = accept;
        if (!(status = wine_server_call( req )) && accept)
            *communication_port = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    return status;
}

NTSTATUS WINAPI NtAlpcConnectPort( HANDLE *port_handle, UNICODE_STRING *port_name,
                                   OBJECT_ATTRIBUTES *obj_attr, ALPC_PORT_ATTRIBUTES *port_attr,
                                   DWORD flags, PSID required_server_sid,
                                   ALPC_PORT_MESSAGE *connect_msg, SIZE_T *connect_msg_size,
                                   ALPC_MESSAGE_ATTRIBUTES *send_msg_attr,
                                   ALPC_MESSAGE_ATTRIBUTES *recv_msg_attr, LARGE_INTEGER *timeout )
{
    data_size_t message_size, name_size;
    HANDLE handle = NULL;
    unsigned int status;

    TRACE( "%p, %s, %p, %p, %#x, %p, %p, %p, %p, %p, %p.\n", port_handle,
           debugstr_us( port_name ), obj_attr, port_attr, (unsigned int)flags, required_server_sid,
           connect_msg, connect_msg_size, send_msg_attr, recv_msg_attr, timeout );

    if (!port_handle || !port_name || !connect_msg || !connect_msg_size)
        return STATUS_INVALID_PARAMETER;
    *port_handle = NULL;
    if (connect_msg->TotalLength < sizeof(*connect_msg) ||
        connect_msg->TotalLength > *connect_msg_size)
        return STATUS_INVALID_PARAMETER;
    if (port_name->Length && !port_name->Buffer) return STATUS_INVALID_PARAMETER;
    if (obj_attr || required_server_sid ||
        (send_msg_attr && (send_msg_attr->ValidAttributes & ~ALPC_MESSAGE_CONTEXT_ATTRIBUTE)))
        FIXME( "ignoring connect attributes.\n" );

    message_size = connect_msg->TotalLength;
    name_size = port_name->Length;
    SERVER_START_REQ( alpc_connect )
    {
        req->flags = flags;
        req->max_msg_len = port_attr ? port_attr->MaxMessageLength : 65535;
        req->message_context = get_alpc_message_context( send_msg_attr );
        req->name_len = name_size;
        req->message_len = message_size;
        wine_server_add_data( req, port_name->Buffer, name_size );
        wine_server_add_data( req, connect_msg, message_size );
        status = wine_server_call( req );
        handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;

    if (status == STATUS_PENDING)
    {
        if (!timeout || timeout->QuadPart)
            status = server_wait_for_object( handle, FALSE, timeout );
        else
            status = STATUS_TIMEOUT;
        if (status == WAIT_OBJECT_0)
            status = alpc_receive_message( handle, connect_msg, connect_msg_size, recv_msg_attr, timeout, FALSE );
    }
    if (status)
    {
        if (handle) NtClose( handle );
        return status;
    }
    *port_handle = handle;
    return STATUS_SUCCESS;
}

NTSTATUS WINAPI NtAlpcConnectPortEx( HANDLE *port_handle, OBJECT_ATTRIBUTES *connection_attr,
                                     OBJECT_ATTRIBUTES *client_attr, ALPC_PORT_ATTRIBUTES *port_attr,
                                     DWORD flags, SECURITY_DESCRIPTOR *server_security,
                                     ALPC_PORT_MESSAGE *connect_msg, SIZE_T *connect_msg_size,
                                     ALPC_MESSAGE_ATTRIBUTES *send_msg_attr,
                                     ALPC_MESSAGE_ATTRIBUTES *recv_msg_attr, LARGE_INTEGER *timeout )
{
    NTSTATUS status;

    TRACE( "%p, %p, %p, %p, %#x, %p, %p, %p, %p, %p, %p.\n", port_handle,
           connection_attr, client_attr, port_attr, (unsigned int)flags, server_security,
           connect_msg, connect_msg_size, send_msg_attr, recv_msg_attr, timeout );

    if (!connection_attr || !connection_attr->ObjectName) return STATUS_INVALID_PARAMETER;
    if (server_security) FIXME( "ignoring server security descriptor.\n" );

    status = NtAlpcConnectPort( port_handle, connection_attr->ObjectName, client_attr, port_attr, flags, NULL,
                                connect_msg, connect_msg_size, send_msg_attr, recv_msg_attr, timeout );
    TRACE( "returning %#x.\n", (unsigned int)status );
    return status;
}

NTSTATUS WINAPI NtAlpcCreatePort( HANDLE *port_handle, OBJECT_ATTRIBUTES *attr, ALPC_PORT_ATTRIBUTES *port_attr )
{
    struct object_attributes *objattr = NULL;
    unsigned int status;
    data_size_t len = 0;

    TRACE( "%p, %p, %p.\n", port_handle, attr, port_attr );

    if (!port_handle) return STATUS_ACCESS_VIOLATION;

    *port_handle = NULL;

    if (port_attr)
        TRACE( "port attributes: flags %#x qos (length %#x impersonation_level %d tracking_mode %d "
               "effective only %d) max_msg_length %#lx memory_bandwidth %#lx max_pool_usage %#lx "
               "max_section_size %#lx max_view_size %#lx max_total_section_size %#lx.\n",
               port_attr->Flags, port_attr->SecurityQos.Length, port_attr->SecurityQos.ImpersonationLevel,
               port_attr->SecurityQos.ContextTrackingMode, port_attr->SecurityQos.EffectiveOnly,
               port_attr->MaxMessageLength, port_attr->MemoryBandwidth, port_attr->MaxPoolUsage,
               port_attr->MaxSectionSize, port_attr->MaxViewSize, port_attr->MaxTotalSectionSize );

    if (port_attr && port_attr->Flags & 0x100000) return STATUS_INVALID_PARAMETER;

    if (attr)
    {
        if (attr->ObjectName) TRACE( "name %s.\n", debugstr_us( attr->ObjectName ) );
        if ((status = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return status;
    }

    SERVER_START_REQ( alpc_create_port )
    {
        if (port_attr)
        {
            req->flags = port_attr->Flags;
            req->max_msg_len = port_attr->MaxMessageLength;
        }
        else
        {
            req->flags = 0;
            req->max_msg_len = 65535;
        }
        wine_server_add_data( req, objattr, len );
        if (!(status = wine_server_call( req )))
        {
            *port_handle = wine_server_ptr_handle( reply->handle );
            TRACE( "created %p.\n", *port_handle );
        }
        else
        {
            WARN( "status %#x.\n", status );
        }
    }
    SERVER_END_REQ;
    free( objattr );
    return status;
}

NTSTATUS WINAPI NtAlpcDisconnectPort( HANDLE port_handle, ULONG flags )
{
    unsigned int status;

    TRACE( "%p, %#x.\n", port_handle, (unsigned int)flags );
    SERVER_START_REQ( alpc_disconnect )
    {
        req->port = wine_server_obj_handle( port_handle );
        status = wine_server_call( req );
    }
    SERVER_END_REQ;
    return status;
}

NTSTATUS WINAPI NtAlpcSendWaitReceivePort( HANDLE port_handle, ULONG flags,
                                           ALPC_PORT_MESSAGE *send_msg,
                                           ALPC_MESSAGE_ATTRIBUTES *send_msg_attr,
                                           ALPC_PORT_MESSAGE *recv_msg, SIZE_T *recv_buffer_size,
                                           ALPC_MESSAGE_ATTRIBUTES *recv_msg_attr,
                                           LARGE_INTEGER *timeout )
{
    unsigned int status = STATUS_SUCCESS;

    TRACE( "%p, %#x, %p, %p, %p, %p, %p, %p.\n", port_handle, (unsigned int)flags, send_msg,
           send_msg_attr, recv_msg, recv_buffer_size, recv_msg_attr, timeout );
    if (send_msg_attr && (send_msg_attr->ValidAttributes &
                          ~(ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE)))
        FIXME( "ignoring unsupported send message attributes %#x.\n",
               send_msg_attr->ValidAttributes &
               ~(ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE) );

    if (send_msg)
    {
        TRACE( "send length %u data %u type %#x id %u callback %u client %p/%p.\n",
               send_msg->TotalLength, send_msg->DataLength, send_msg->Type,
               send_msg->MessageId, send_msg->CallbackId,
               send_msg->ClientId.UniqueProcess, send_msg->ClientId.UniqueThread );
        trace_alpc_payload( "send", send_msg + 1, send_msg->DataLength );
        if (send_msg->TotalLength < sizeof(*send_msg)) return STATUS_INVALID_PARAMETER;
        SERVER_START_REQ( alpc_send )
        {
            req->port = wine_server_obj_handle( port_handle );
            req->flags = flags;
            req->valid_attributes = send_msg_attr ? send_msg_attr->ValidAttributes &
                                    ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE : 0;
            req->message_context = get_alpc_message_context( send_msg_attr );
            req->message_len = send_msg->TotalLength;
            wine_server_add_data( req, send_msg, send_msg->TotalLength );
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
        TRACE( "send status %#x.\n", status );
        if (status) return status;
    }

    if (recv_msg) return alpc_receive_message( port_handle, recv_msg, recv_buffer_size, recv_msg_attr,
                                               timeout, send_msg && (flags & ALPC_MSGFLG_SYNC_REQUEST) );
    return status;
}

NTSTATUS WINAPI NtAlpcImpersonateClientOfPort( HANDLE port_handle, ALPC_PORT_MESSAGE *msg, void *reserved )
{
    unsigned int status;

    TRACE( "%p, %p, %p.\n", port_handle, msg, reserved );
    if (!msg) return STATUS_INVALID_PARAMETER;
    if (reserved) FIXME( "ignoring reserved argument %p.\n", reserved );

    SERVER_START_REQ( alpc_impersonate )
    {
        req->port = wine_server_obj_handle( port_handle );
        req->message_id = msg->MessageId;
        status = wine_server_call( req );
    }
    SERVER_END_REQ;
    return status;
}
