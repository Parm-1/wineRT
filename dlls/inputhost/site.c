/*
 * Composition input sites
 *
 * Copyright 2026 Parm-1
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <stdarg.h>
#include <stdlib.h>

#define COBJMACROS
#define WIDL_using_Windows_Foundation
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "windows.foundation.h"
#include "ntuser.h"
#include "wine/debug.h"
#include "wine/list.h"
#include "inputhost_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(inputhost);

struct configuration
{
    IInspectable IInspectable_iface;
    IClosable IClosable_iface;
    LONG ref;
    BOOL closed;
    INT32 first, second;
};

struct input_site
{
    IInspectable IInspectable_iface;
    LONG ref;
    struct list entry;
    HANDLE sink;
    LUID id;
    struct configuration *configuration;
};

static SRWLOCK sites_lock = SRWLOCK_INIT;
static struct list sites = LIST_INIT( sites );

static HRESULT copy_iids( const IID *ids, ULONG size, ULONG *count, IID **out )
{
    if (!count || !out) return E_POINTER;
    *count = 0;
    if (!(*out = CoTaskMemAlloc( size * sizeof(**out) ))) return E_OUTOFMEMORY;
    memcpy( *out, ids, size * sizeof(**out) );
    *count = size;
    return S_OK;
}

static HRESULT WINAPI object_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static struct configuration *configuration_from_iface( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct configuration, IInspectable_iface );
}

static HRESULT WINAPI configuration_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct configuration *config = configuration_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable )
            || IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_input_configuration ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IClosable ))
        *out = &config->IClosable_iface;
    else
        return E_NOINTERFACE;
    IInspectable_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI configuration_AddRef( IInspectable *iface )
{
    return InterlockedIncrement( &configuration_from_iface( iface )->ref );
}

static ULONG WINAPI configuration_Release( IInspectable *iface )
{
    struct configuration *config = configuration_from_iface( iface );
    ULONG ref = InterlockedDecrement( &config->ref );

    if (!ref) free( config );
    return ref;
}

static HRESULT WINAPI configuration_GetIids( IInspectable *iface, ULONG *count, IID **out )
{
    const IID ids[] = {IID_input_configuration, IID_IClosable, IID_IUnknown, IID_IInspectable};
    return copy_iids( ids, ARRAY_SIZE(ids), count, out );
}

static HRESULT WINAPI configuration_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return WindowsCreateString( configuration_name, ARRAY_SIZE(configuration_name) - 1, name );
}

static HRESULT read_setting( struct configuration *config, const INT32 *setting, INT32 *value )
{
    HRESULT hr = S_OK;

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &sites_lock );
    if (config->closed) hr = RO_E_CLOSED;
    else *value = *setting;
    ReleaseSRWLockShared( &sites_lock );
    return hr;
}

static HRESULT write_setting( struct configuration *config, INT32 *setting, INT32 value )
{
    HRESULT hr = S_OK;

    AcquireSRWLockExclusive( &sites_lock );
    if (config->closed) hr = RO_E_CLOSED;
    else *setting = value;
    ReleaseSRWLockExclusive( &sites_lock );
    return hr;
}

static HRESULT WINAPI configuration_get_First( IInspectable *iface, INT32 *value )
{
    struct configuration *config = configuration_from_iface( iface );
    return read_setting( config, &config->first, value );
}

static HRESULT WINAPI configuration_put_First( IInspectable *iface, INT32 value )
{
    struct configuration *config = configuration_from_iface( iface );
    return write_setting( config, &config->first, value );
}

static HRESULT WINAPI configuration_get_Second( IInspectable *iface, INT32 *value )
{
    struct configuration *config = configuration_from_iface( iface );
    return read_setting( config, &config->second, value );
}

static HRESULT WINAPI configuration_put_Second( IInspectable *iface, INT32 value )
{
    struct configuration *config = configuration_from_iface( iface );
    return write_setting( config, &config->second, value );
}

static const struct input_configuration_vtbl configuration_vtbl =
{
    {
        configuration_QueryInterface,
        configuration_AddRef,
        configuration_Release,
        configuration_GetIids,
        configuration_GetRuntimeClassName,
        object_GetTrustLevel,
    },
    configuration_get_First,
    configuration_put_First,
    configuration_get_Second,
    configuration_put_Second,
};

static IInspectable *configuration_from_closable( IClosable *iface )
{
    return &CONTAINING_RECORD( iface, struct configuration, IClosable_iface )->IInspectable_iface;
}

static HRESULT WINAPI closable_QueryInterface( IClosable *iface, REFIID iid, void **out )
{
    return configuration_QueryInterface( configuration_from_closable( iface ), iid, out );
}

static ULONG WINAPI closable_AddRef( IClosable *iface )
{
    return configuration_AddRef( configuration_from_closable( iface ) );
}

static ULONG WINAPI closable_Release( IClosable *iface )
{
    return configuration_Release( configuration_from_closable( iface ) );
}

static HRESULT WINAPI closable_GetIids( IClosable *iface, ULONG *count, IID **out )
{
    return configuration_GetIids( configuration_from_closable( iface ), count, out );
}

static HRESULT WINAPI closable_GetRuntimeClassName( IClosable *iface, HSTRING *name )
{
    return configuration_GetRuntimeClassName( configuration_from_closable( iface ), name );
}

static HRESULT WINAPI closable_GetTrustLevel( IClosable *iface, TrustLevel *level )
{
    return object_GetTrustLevel( configuration_from_closable( iface ), level );
}

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct configuration *config = CONTAINING_RECORD( iface, struct configuration, IClosable_iface );

    AcquireSRWLockExclusive( &sites_lock );
    config->closed = TRUE;
    ReleaseSRWLockExclusive( &sites_lock );
    return S_OK;
}

static const IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    closable_Close,
};

static struct input_site *site_from_iface( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct input_site, IInspectable_iface );
}

static HRESULT WINAPI site_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IInspectable )
            && !IsEqualIID( iid, &IID_IAgileObject ) && !IsEqualIID( iid, &IID_input_site ))
    {
        FIXME( "Unsupported site interface %s.\n", debugstr_guid(iid) );
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( iface );
    *out = iface;
    return S_OK;
}

static ULONG WINAPI site_AddRef( IInspectable *iface )
{
    return InterlockedIncrement( &site_from_iface( iface )->ref );
}

static ULONG WINAPI site_Release( IInspectable *iface )
{
    struct input_site *site = site_from_iface( iface );
    ULONG ref = InterlockedDecrement( &site->ref );

    if (!ref)
    {
        if (site->configuration) IInspectable_Release( &site->configuration->IInspectable_iface );
        free( site );
    }
    return ref;
}

static HRESULT WINAPI site_GetIids( IInspectable *iface, ULONG *count, IID **out )
{
    const IID ids[] = {IID_input_site, IID_IUnknown, IID_IInspectable};
    return copy_iids( ids, ARRAY_SIZE(ids), count, out );
}

static HRESULT WINAPI site_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return WindowsCreateString( site_name, ARRAY_SIZE(site_name) - 1, name );
}

static const IInspectableVtbl site_vtbl =
{
    site_QueryInterface,
    site_AddRef,
    site_Release,
    site_GetIids,
    site_GetRuntimeClassName,
    object_GetTrustLevel,
};

HRESULT WINAPI get_input_configuration( IInspectable *iface, IInspectable *arg, IInspectable **out )
{
    struct configuration *config;
    struct input_site *site;
    HRESULT hr = S_OK;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!arg || arg->lpVtbl != &site_vtbl) return E_INVALIDARG;
    site = site_from_iface( arg );

    AcquireSRWLockExclusive( &sites_lock );
    if (site->configuration && site->configuration->closed)
    {
        IInspectable_Release( &site->configuration->IInspectable_iface );
        site->configuration = NULL;
    }
    config = site->configuration;
    if (!config && (config = calloc( 1, sizeof(*config) )))
    {
        config->IInspectable_iface.lpVtbl = &configuration_vtbl.base;
        config->IClosable_iface.lpVtbl = &closable_vtbl;
        config->ref = 1;
        site->configuration = config;
    }
    if (config)
    {
        *out = &config->IInspectable_iface;
        IInspectable_AddRef( *out );
    }
    else hr = E_OUTOFMEMORY;
    ReleaseSRWLockExclusive( &sites_lock );
    return hr;
}

static HRESULT get_host_sink( IInspectable *arg, HANDLE *sink )
{
    const struct input_sink_provider_vtbl *provider_vtbl;
    const struct input_host_vtbl *host_vtbl;
    IInspectable *host, *object = NULL, *provider;
    HRESULT hr;

    /* Both callbacks are requested from the original host. The site retains
     * neither the returned object nor the caller's sink handle. */
    if (FAILED(hr = IInspectable_QueryInterface( arg, &IID_input_host, (void **)&host ))) return hr;
    host_vtbl = (const struct input_host_vtbl *)host->lpVtbl;
    hr = host_vtbl->GetHostObject( host, &object );
    IInspectable_Release( host );
    if (FAILED(hr)) return hr;
    if (!object) return E_UNEXPECTED;
    IInspectable_Release( object );

    if (FAILED(hr = IInspectable_QueryInterface( arg, &IID_input_sink_provider, (void **)&provider ))) return hr;
    provider_vtbl = (const struct input_sink_provider_vtbl *)provider->lpVtbl;
    hr = provider_vtbl->GetSink( provider, sink );
    IInspectable_Release( provider );
    return hr;
}

static BOOL same_id( const LUID *a, const LUID *b )
{
    return a->LowPart == b->LowPart && a->HighPart == b->HighPart;
}

/* A sink keeps its settings even when all client references are released.
 * Do not keep the sink itself alive. Discard stale entries on subsequent
 * lookups and use the server's LUID to distinguish reused handles. */
static struct input_site *find_site( HANDLE sink, const LUID *id )
{
    struct input_site *site, *next, *found = NULL;
    LUID current;

    LIST_FOR_EACH_ENTRY_SAFE( site, next, &sites, struct input_site, entry )
    {
        if (same_id( &site->id, id ))
        {
            site->sink = sink;
            found = site;
        }
        else if (NtQueryCompositionInputSinkLuid( site->sink, &current ) || !same_id( &site->id, &current ))
        {
            list_remove( &site->entry );
            IInspectable_Release( &site->IInspectable_iface );
        }
    }
    return found;
}

HRESULT WINAPI get_input_site( IInspectable *iface, IInspectable *arg, IInspectable **out )
{
    struct input_site *site;
    HANDLE sink = NULL;
    NTSTATUS status;
    HRESULT hr;
    LUID id;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!arg) return E_INVALIDARG;
    if (FAILED(hr = get_host_sink( arg, &sink ))) return hr;
    if (!sink)
    {
        FIXME( "Creating a sink for a host without one is not implemented.\n" );
        return E_NOTIMPL;
    }
    if ((status = NtQueryCompositionInputSinkLuid( sink, &id )))
        return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );

    TRACE( "host %p, sink %p, id %08lx:%08lx.\n", arg, sink, id.HighPart, id.LowPart );
    AcquireSRWLockExclusive( &sites_lock );
    site = find_site( sink, &id );
    if (!site && (site = calloc( 1, sizeof(*site) )))
    {
        site->IInspectable_iface.lpVtbl = &site_vtbl;
        site->ref = 1;
        site->id = id;
        site->sink = sink;
        list_add_head( &sites, &site->entry );
    }
    if (site)
    {
        *out = &site->IInspectable_iface;
        IInspectable_AddRef( *out );
    }
    ReleaseSRWLockExclusive( &sites_lock );
    return site ? S_OK : E_OUTOFMEMORY;
}

BOOL WINAPI DllMain( HINSTANCE instance, DWORD reason, void *reserved )
{
    struct input_site *site, *next;

    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls( instance );
    if (reason == DLL_PROCESS_DETACH && !reserved)
    {
        LIST_FOR_EACH_ENTRY_SAFE( site, next, &sites, struct input_site, entry )
        {
            list_remove( &site->entry );
            IInspectable_Release( &site->IInspectable_iface );
        }
    }
    return TRUE;
}
