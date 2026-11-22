/*
 * Wait completion packet tests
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

#include <stdarg.h>
#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wine/test.h"

static NTSTATUS (WINAPI *pNtCreateWaitCompletionPacket)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *);
static NTSTATUS (WINAPI *pNtAssociateWaitCompletionPacket)(HANDLE, HANDLE, HANDLE, void *, void *,
                                                         NTSTATUS, ULONG_PTR, BOOLEAN *);
static NTSTATUS (WINAPI *pNtCancelWaitCompletionPacket)(HANDLE, BOOLEAN);
static NTSTATUS (WINAPI *pNtCreateIoCompletion)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, ULONG);
static NTSTATUS (WINAPI *pNtRemoveIoCompletion)(HANDLE, ULONG_PTR *, ULONG_PTR *, IO_STATUS_BLOCK *, LARGE_INTEGER *);

static unsigned int take_completion( HANDLE port, NTSTATUS expected, unsigned int received )
{
    LARGE_INTEGER timeout = {.QuadPart = expected ? -1000000 : -20000000};
    ULONG_PTR key = 0, value = 0;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;

    memset( &iosb, 0xcc, sizeof(iosb) );
    status = pNtRemoveIoCompletion( port, &key, &value, &iosb, &timeout );
    ok( status == expected, "Got status %#lx, expected %#lx.\n", status, expected );
    if (status) return received;
    ok( key == 1 || key == 2, "Unexpected key %Iu.\n", key );
    ok( value == 0x1234, "Unexpected value %Iu.\n", value );
    ok( !iosb.Status && iosb.Information == 17, "Unexpected payload %#lx/%Iu.\n",
        iosb.Status, iosb.Information );
    if (key != 1 && key != 2) return received;
    ok( !(received & (1 << key)), "Duplicate key %Iu.\n", key );
    return received | (1 << key);
}

static void test_shared_target( const char *kind )
{
    BOOL semaphore = !strcmp( kind, "semaphore" ), manual = !strcmp( kind, "manual" );
    HANDLE port = NULL, packets[2] = {NULL, NULL}, target = NULL;
    unsigned int i, received = 0;
    BOOLEAN signaled;
    NTSTATUS status;
    BOOL ret;

    winetest_push_context( "%s", kind );
    status = pNtCreateIoCompletion( &port, GENERIC_ALL, NULL, 1 );
    ok( !status, "Create port failed: %#lx.\n", status );
    if (status) goto done;
    target = semaphore ? CreateSemaphoreW( NULL, 0, 2, NULL ) : CreateEventW( NULL, manual, FALSE, NULL );
    ok( !!target, "Create target failed: %lu.\n", GetLastError() );
    if (!target) goto done;
    for (i = 0; i < ARRAY_SIZE(packets); ++i)
    {
        status = pNtCreateWaitCompletionPacket( packets + i, GENERIC_ALL, NULL );
        ok( !status, "Create packet %u failed: %#lx.\n", i, status );
        if (status) goto done;
        status = pNtCancelWaitCompletionPacket( packets[i], FALSE );
        ok( status == STATUS_CANCELLED, "Cancel unused packet: %#lx.\n", status );
        signaled = 0xcc;
        status = pNtAssociateWaitCompletionPacket( packets[i], port, target, (void *)(ULONG_PTR)(i + 1),
                                                   (void *)0x1234, STATUS_SUCCESS, 17, &signaled );
        ok( !status, "Associate packet %u failed: %#lx.\n", i, status );
        if (status) goto done;
        ok( !signaled, "Target was already signaled: %u.\n", signaled );
    }

    take_completion( port, STATUS_TIMEOUT, 0 );
    ret = semaphore ? ReleaseSemaphore( target, 1, NULL ) : SetEvent( target );
    ok( ret, "Signal failed: %lu.\n", GetLastError() );
    received = take_completion( port, STATUS_SUCCESS, received );
    received = take_completion( port, manual ? STATUS_SUCCESS : STATUS_TIMEOUT, received );
    if (!manual)
    {
        /* One signal cannot satisfy both associations on a consumable target. */
        ret = semaphore ? ReleaseSemaphore( target, 1, NULL ) : SetEvent( target );
        ok( ret, "Second signal failed: %lu.\n", GetLastError() );
        received = take_completion( port, STATUS_SUCCESS, received );
    }
    ok( received == 6, "Did not receive both distinct packets: %#x.\n", received );
    take_completion( port, STATUS_TIMEOUT, received );
    for (i = 0; i < ARRAY_SIZE(packets); ++i)
    {
        status = pNtCancelWaitCompletionPacket( packets[i], TRUE );
        ok( status == STATUS_CANCELLED, "Cancel completed packet %u: %#lx.\n", i, status );
    }

done:
    for (i = 0; i < ARRAY_SIZE(packets); ++i)
    {
        if (!packets[i]) continue;
        pNtCancelWaitCompletionPacket( packets[i], TRUE );
        CloseHandle( packets[i] );
    }
    if (target) CloseHandle( target );
    if (port) CloseHandle( port );
    winetest_pop_context();
}

static void test_packet_lifetime(void)
{
    HANDLE port = NULL, target = NULL, packet = NULL;
    unsigned int action;
    BOOLEAN signaled;
    NTSTATUS status;

    status = pNtCreateIoCompletion( &port, GENERIC_ALL, NULL, 1 );
    ok( !status, "Create port failed: %#lx.\n", status );
    if (status) return;
    target = CreateEventW( NULL, FALSE, FALSE, NULL );
    ok( !!target, "Create event failed: %lu.\n", GetLastError() );
    if (!target) goto done;

    for (action = 0; action < 6; ++action)
    {
        winetest_push_context( "lifetime %u", action );
        ResetEvent( target );
        status = pNtCreateWaitCompletionPacket( &packet, GENERIC_ALL, NULL );
        ok( !status, "Create packet failed: %#lx.\n", status );
        if (status) goto next;
        status = pNtAssociateWaitCompletionPacket( packet, port, target, (void *)1, (void *)0x1234,
                                                   STATUS_SUCCESS, 17, &signaled );
        ok( !status, "Associate failed: %#lx.\n", status );
        if (status) goto next;
        if (action >= 3) SetEvent( target );

        if (action == 2 || action == 4)
        {
            CloseHandle( packet );
            packet = NULL;
        }
        else if (action != 5)
        {
            status = pNtCancelWaitCompletionPacket( packet, action != 0 );
            ok( !status, "Cancel failed: %#lx.\n", status );
        }
        if (action < 3) SetEvent( target );
        take_completion( port, action >= 4 ? STATUS_SUCCESS : STATUS_TIMEOUT, 0 );
        take_completion( port, STATUS_TIMEOUT, 0 );

        if (packet)
        {
            status = pNtCancelWaitCompletionPacket( packet, TRUE );
            ok( status == STATUS_CANCELLED, "Cancel idle packet returned %#lx.\n", status );
            SetEvent( target );
            signaled = 0xcc;
            status = pNtAssociateWaitCompletionPacket( packet, port, target, (void *)1, (void *)0x1234,
                                                       STATUS_SUCCESS, 17, &signaled );
            ok( !status, "Reuse failed: %#lx.\n", status );
            ok( signaled == TRUE, "Expected a signaled target, got %u.\n", signaled );
            if (!status) take_completion( port, STATUS_SUCCESS, 0 );
        }
next:
        if (packet) CloseHandle( packet );
        packet = NULL;
        winetest_pop_context();
    }
done:
    if (target) CloseHandle( target );
    CloseHandle( port );
}

START_TEST(wait_completion)
{
    HMODULE module = GetModuleHandleW( L"ntdll.dll" );
    char **argv;
    int argc = winetest_get_mainargs( &argv );

#define LOAD_PROC(name) p##name = (void *)GetProcAddress( module, #name )
    LOAD_PROC(NtCreateWaitCompletionPacket);
    LOAD_PROC(NtAssociateWaitCompletionPacket);
    LOAD_PROC(NtCancelWaitCompletionPacket);
    LOAD_PROC(NtCreateIoCompletion);
    LOAD_PROC(NtRemoveIoCompletion);
#undef LOAD_PROC
    if (!pNtCreateWaitCompletionPacket || !pNtAssociateWaitCompletionPacket || !pNtCancelWaitCompletionPacket)
    {
        win_skip( "Wait completion packet exports are unavailable.\n" );
        return;
    }
    if (argc > 2 && !strcmp( argv[2], "lifetime" )) test_packet_lifetime();
    else if (argc > 2) test_shared_target( argv[2] );
    else
    {
        test_shared_target( "manual" );
        test_shared_target( "auto" );
        test_shared_target( "semaphore" );
        test_packet_lifetime();
    }
}
