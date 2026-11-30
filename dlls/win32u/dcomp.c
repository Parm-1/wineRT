/* Server-backed DirectComposition shared-resource bridge. */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <string.h>

#include "ntstatus.h"
#include "win32u_private.h"
#include "ntuser_private.h"
#include "wine/dcomp_shared.h"

C_ASSERT( sizeof(struct wine_dcomp_shared_attach) == 48 );

struct composition_input_record
{
    UINT type, reserved;
    UINT64 hwnd;
    BYTE opaque[0x28];
};

struct composition_input_descriptor
{
    UINT64 metadata;
    struct composition_input_record records[4];
};

C_ASSERT( sizeof(struct composition_input_record) == 0x38 );
C_ASSERT( sizeof(struct composition_input_descriptor) == 0xe8 );

NTSTATUS WINAPI NtCreateCompositionInputSink( const void *info, HANDLE *sink )
{
    struct composition_input_descriptor descriptor;
    unsigned int i, j;
    NTSTATUS status;

    if (!sink) return STATUS_INVALID_PARAMETER;
    *sink = INVALID_HANDLE_VALUE;
    if (!info) return STATUS_INVALID_PARAMETER;
    memcpy( &descriptor, info, sizeof(descriptor) );
    for (i = 0; i < ARRAY_SIZE(descriptor.records); ++i)
    {
        const struct composition_input_record *record = &descriptor.records[i];
        HWND hwnd = (HWND)(UINT_PTR)record->hwnd;

        /* Only the measured explicit same-process window record is supported. */
        if (record->reserved) return STATUS_NOT_IMPLEMENTED;
        for (j = 0; j < sizeof(record->opaque); ++j)
            if (record->opaque[j]) return STATUS_NOT_IMPLEMENTED;
        if (!record->type)
        {
            if (record->hwnd) return STATUS_NOT_IMPLEMENTED;
            continue;
        }
        if (record->type != 2) return STATUS_NOT_IMPLEMENTED;
        if (!is_window( hwnd )) return STATUS_INVALID_PARAMETER;
        if (NtUserQueryWindow( hwnd, WindowProcess ) != NtCurrentTeb()->ClientId.UniqueProcess)
            return STATUS_NOT_SUPPORTED;
    }
    SERVER_START_REQ( composition_input_sink_create )
    {
        wine_server_add_data( req, descriptor.records, sizeof(descriptor.records) );
        status = wine_server_call( req );
        if (!status) *sink = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    return status;
}

NTSTATUS WINAPI NtQueryCompositionInputSinkLuid( HANDLE sink, LUID *luid )
{
    NTSTATUS status;

    SERVER_START_REQ( composition_input_sink_query_luid )
    {
        req->handle = wine_server_obj_handle( sink );
        status = wine_server_call( req );
        if (!status)
        {
            if (!luid) status = STATUS_ACCESS_VIOLATION;
            else
            {
                luid->LowPart = reply->luid.low_part;
                luid->HighPart = reply->luid.high_part;
            }
        }
    }
    SERVER_END_REQ;
    return status;
}

NTSTATUS WINAPI NtCloseCompositionInputSink( HANDLE sink )
{
    return NtClose( sink );
}

NTSTATUS WINAPI NtDCompositionCreateSharedResourceHandle( ULONG resource_type, HANDLE *handle )
{
    NTSTATUS status;

    if (!handle) return STATUS_INVALID_PARAMETER;
    *handle = NULL;
    SERVER_START_REQ( dcomp_shared_resource_create )
    {
        req->resource_type = resource_type;
        status = wine_server_call( req );
        if (!status) *handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    return status;
}

NTSTATUS WINAPI NtWineDCompAttach( void *buffer, UINT size )
{
    struct wine_dcomp_shared_attach *params = buffer;
    NTSTATUS status;

    if (params && size >= sizeof(struct wine_dcomp_input_update)
            && params->version == WINE_DCOMP_INPUT_VERSION) return STATUS_NOT_IMPLEMENTED;
    if (!params || size != sizeof(*params) || params->version != WINE_DCOMP_SHARED_VERSION
            || params->reserved || params->role > WINE_DCOMP_SHARED_TARGET)
        return STATUS_INVALID_PARAMETER;
    params->resource_id = params->retained_handle = params->first_binding = 0;
    SERVER_START_REQ( dcomp_shared_resource_attach )
    {
        req->handle = wine_server_obj_handle( (HANDLE)(UINT_PTR)params->handle );
        req->destroyed = wine_server_obj_handle( (HANDLE)(UINT_PTR)params->destroyed_event );
        req->role = params->role;
        status = wine_server_call( req );
        if (!status)
        {
            params->resource_id = reply->resource_id;
            params->retained_handle = (UINT_PTR)wine_server_ptr_handle( reply->retained );
            params->first_binding = reply->first_binding;
        }
    }
    SERVER_END_REQ;
    return status;
}
