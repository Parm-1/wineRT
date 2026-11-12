/*
 * Windows.Foundation.Deferral tests
 *
 * Copyright 2026 W4AM contributors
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
#define COBJMACROS
#include "roapi.h"
#include "winstring.h"
#include "weakreference.h"
#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#include "wine/test.h"

struct handler
{
    IDeferralCompletedHandler IDeferralCompletedHandler_iface;
    LONG refs, calls;
    HRESULT result, reentry_result, release_reentry_result;
    IDeferral *deferral;
    BOOL reenter, release_reenter, cross_thread;
    DWORD callback_thread;
    HANDLE entered, resume, cross_thread_handle;
};

static struct handler *impl_from_handler( IDeferralCompletedHandler *iface )
{
    return CONTAINING_RECORD(iface, struct handler, IDeferralCompletedHandler_iface);
}

static HRESULT WINAPI handler_QueryInterface( IDeferralCompletedHandler *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IAgileObject )
            && !IsEqualGUID( iid, &IID_IDeferralCompletedHandler )) return E_NOINTERFACE;
    *out = iface;
    IDeferralCompletedHandler_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI handler_AddRef( IDeferralCompletedHandler *iface )
{
    return InterlockedIncrement( &impl_from_handler( iface )->refs );
}

static ULONG WINAPI handler_Release( IDeferralCompletedHandler *iface )
{
    struct handler *impl = impl_from_handler( iface );
    ULONG ref = InterlockedDecrement( &impl->refs );
    if (impl->release_reenter)
        impl->release_reentry_result = IDeferral_Complete( impl->deferral );
    return ref;
}

static DWORD WINAPI reenter_thread( void *param )
{
    struct handler *impl = param;
    IClosable *closable;
    HRESULT hr;

    hr = IDeferral_Complete( impl->deferral );
    ok(hr == RO_E_CLOSED, "concurrent Complete returned %#lx.\n", hr);
    hr = IDeferral_QueryInterface( impl->deferral, &IID_IClosable, (void **)&closable );
    ok(hr == S_OK, "QI returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IClosable_Close( closable );
        ok(hr == S_OK, "concurrent Close returned %#lx.\n", hr);
        IClosable_Release( closable );
    }
    IDeferral_Release( impl->deferral );
    return 0;
}

static HRESULT WINAPI handler_Invoke( IDeferralCompletedHandler *iface )
{
    struct handler *impl = impl_from_handler( iface );
    HANDLE thread;
    DWORD wait;

    InterlockedIncrement( &impl->calls );
    impl->callback_thread = GetCurrentThreadId();
    if (impl->reenter) impl->reentry_result = IDeferral_Complete( impl->deferral );
    if (impl->cross_thread)
    {
        IDeferral_AddRef( impl->deferral );
        thread = CreateThread( NULL, 0, reenter_thread, impl, 0, NULL );
        ok(!!thread, "CreateThread failed %lu.\n", GetLastError());
        if (thread)
        {
            wait = WaitForSingleObject( thread, 5000 );
            ok(wait == WAIT_OBJECT_0, "object held a lock across Invoke, wait %#lx.\n", wait);
            impl->cross_thread_handle = thread;
        }
        else IDeferral_Release( impl->deferral );
    }
    if (impl->entered)
    {
        SetEvent( impl->entered );
        wait = WaitForSingleObject( impl->resume, 5000 );
        ok(wait == WAIT_OBJECT_0, "resume wait %#lx.\n", wait);
    }
    return impl->result;
}

static const IDeferralCompletedHandlerVtbl handler_vtbl =
{
    handler_QueryInterface,
    handler_AddRef,
    handler_Release,
    handler_Invoke,
};

static void init_handler( struct handler *handler )
{
    memset( handler, 0, sizeof(*handler) );
    handler->IDeferralCompletedHandler_iface.lpVtbl = &handler_vtbl;
    handler->refs = 1;
    handler->reentry_result = handler->release_reentry_result = 0xdeadbeef;
}

static IDeferral *create_deferral( IDeferralFactory *factory, struct handler *handler )
{
    IDeferral *deferral = NULL;
    HRESULT hr;

    hr = IDeferralFactory_Create( factory, &handler->IDeferralCompletedHandler_iface, &deferral );
    ok(hr == S_OK, "Create returned %#lx.\n", hr);
    ok(!!deferral, "no deferral.\n");
    ok(handler->refs == 2, "handler refs %ld.\n", handler->refs);
    ok(!handler->calls, "handler called before completion.\n");
    handler->deferral = deferral;
    return deferral;
}

/* A failed join cannot release handles or return stack-backed callback state.
 * Stop only this test process; the surrounding test runner owns its bounded
 * shutdown. TerminateProcess avoids DLL detach callbacks on a stuck worker. */
static void join_thread( HANDLE thread, const char *label )
{
    DWORD wait = WaitForSingleObject( thread, 5000 );

    ok(wait == WAIT_OBJECT_0, "%s wait %#lx.\n", label, wait);
    if (wait != WAIT_OBJECT_0)
    {
        trace("Unjoined worker (%s); terminating test process before cleanup.\n", label);
        fflush( stdout );
        TerminateProcess( GetCurrentProcess(), 77 );
        abort(); /* Do not return even if self-termination fails. */
    }
    CloseHandle( thread );
}

static void test_completion( IDeferralFactory *factory )
{
    struct handler handler;
    IClosable *closable;
    IDeferral *deferral;
    HRESULT hr;
    ULONG ref;
    unsigned int mode;

    deferral = (void *)0xdeadbeef;
    hr = IDeferralFactory_Create( factory, NULL, &deferral );
    ok(hr == E_POINTER, "null handler returned %#lx.\n", hr);
    ok(!deferral, "result %p.\n", deferral);

    for (mode = 0; mode < 6; ++mode)
    {
        winetest_push_context( "mode %u", mode );
        init_handler( &handler );
        handler.result = mode == 3 ? E_FAIL : S_OK;
        handler.reenter = mode == 4;
        handler.cross_thread = mode == 5;
        deferral = create_deferral( factory, &handler );
        if (!deferral) { winetest_pop_context(); continue; }
        handler.release_reenter = TRUE;
        hr = IDeferral_QueryInterface( deferral, &IID_IClosable, (void **)&closable );
        ok(hr == S_OK, "QI returned %#lx.\n", hr);
        if (mode != 2)
        {
            hr = mode == 1 ? IClosable_Close( closable ) : IDeferral_Complete( deferral );
            ok(hr == S_OK, "completion returned %#lx.\n", hr);
            if (handler.cross_thread_handle)
            {
                join_thread( handler.cross_thread_handle, "cross-thread exit" );
            }
            ok(handler.calls == 1, "calls %ld.\n", handler.calls);
            ok(handler.refs == 1, "refs %ld.\n", handler.refs);
            ok(handler.callback_thread == GetCurrentThreadId(), "callback was asynchronous.\n");
            if (handler.reenter) ok(handler.reentry_result == RO_E_CLOSED, "reentry %#lx.\n", handler.reentry_result);
            hr = IDeferral_Complete( deferral );
            ok(hr == RO_E_CLOSED, "second Complete returned %#lx.\n", hr);
            hr = IClosable_Close( closable );
            ok(hr == S_OK, "Close returned %#lx.\n", hr);
            hr = IClosable_Close( closable );
            ok(hr == S_OK, "second Close returned %#lx.\n", hr);
        }
        IClosable_Release( closable );
        ref = IDeferral_Release( deferral );
        ok(!ref, "deferral ref %lu.\n", ref);
        ok(handler.calls == 1, "final calls %ld.\n", handler.calls);
        ok(handler.refs == 1, "final refs %ld.\n", handler.refs);
        ok(handler.release_reentry_result == RO_E_CLOSED, "Release reentry %#lx.\n", handler.release_reentry_result);
        winetest_pop_context();
    }
}

static DWORD WINAPI complete_thread( void *param )
{
    IDeferral *deferral = param;
    HRESULT hr = IDeferral_Complete( deferral );
    ok(hr == S_OK, "worker Complete returned %#lx.\n", hr);
    IDeferral_Release( deferral );
    return 0;
}

static void test_callback_lifetime( IDeferralFactory *factory )
{
    struct handler handler;
    IWeakReferenceSource *source;
    IWeakReference *weak;
    IInspectable *resolved;
    IDeferral *deferral;
    HANDLE thread;
    HRESULT hr;
    DWORD wait;

    init_handler( &handler );
    handler.entered = CreateEventW( NULL, TRUE, FALSE, NULL );
    handler.resume = CreateEventW( NULL, TRUE, FALSE, NULL );
    deferral = create_deferral( factory, &handler );
    if (!deferral) goto done;
    hr = IDeferral_QueryInterface( deferral, &IID_IWeakReferenceSource, (void **)&source );
    ok(hr == S_OK, "weak source QI %#lx.\n", hr);
    if (FAILED(hr)) { IDeferral_Release( deferral ); goto done; }
    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok(hr == S_OK, "GetWeakReference %#lx.\n", hr);
    IWeakReferenceSource_Release( source );
    IDeferral_AddRef( deferral ); /* worker owns its call's reference */
    thread = CreateThread( NULL, 0, complete_thread, deferral, 0, NULL );
    ok(!!thread, "CreateThread failed %lu.\n", GetLastError());
    if (!thread)
    {
        IDeferral_Release( deferral );
        SetEvent( handler.resume );
        IDeferral_Release( deferral );
        IWeakReference_Release( weak );
        goto done;
    }
    wait = WaitForSingleObject( handler.entered, 5000 );
    ok(wait == WAIT_OBJECT_0, "callback entry wait %#lx.\n", wait);
    IDeferral_Release( deferral ); /* only worker reference remains during Invoke */
    hr = IWeakReference_Resolve( weak, &IID_IDeferral, &resolved );
    ok(hr == S_OK && !!resolved, "live Resolve %#lx, %p.\n", hr, resolved);
    if (resolved) IInspectable_Release( resolved );
    SetEvent( handler.resume );
    join_thread( thread, "worker exit" );
    hr = IWeakReference_Resolve( weak, &IID_IDeferral, &resolved );
    ok(hr == S_OK && !resolved, "dead Resolve %#lx, %p.\n", hr, resolved);
    if (resolved) IInspectable_Release( resolved );
    ok(handler.calls == 1, "calls %ld.\n", handler.calls);
    ok(handler.refs == 1, "refs %ld.\n", handler.refs);
    IWeakReference_Release( weak );
done:
    CloseHandle( handler.entered );
    CloseHandle( handler.resume );
}

START_TEST(deferral)
{
    IDeferralFactory *factory = NULL;
    HSTRING name;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok(hr == S_OK, "RoInitialize %#lx.\n", hr);
    WindowsCreateString( L"Windows.Foundation.Deferral", 27, &name );
    hr = RoGetActivationFactory( name, &IID_IDeferralFactory, (void **)&factory );
    WindowsDeleteString( name );
    ok(hr == S_OK, "activation returned %#lx.\n", hr);
    if (factory)
    {
        test_completion( factory );
        test_callback_lifetime( factory );
        IDeferralFactory_Release( factory );
    }
    RoUninitialize();
}
