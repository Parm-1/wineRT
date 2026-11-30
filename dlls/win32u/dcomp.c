/* Server-backed DirectComposition shared-resource bridge. */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include "ntstatus.h"
#include "win32u_private.h"
#include "wine/dcomp_shared.h"

C_ASSERT( sizeof(struct wine_dcomp_shared_attach) == 48 );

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
