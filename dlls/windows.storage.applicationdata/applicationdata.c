/* WinRT Windows.Storage.ApplicationData ApplicationData Implementation
 *
 * Copyright (C) 2023 Mohamad Al-Jaf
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

#include <stdint.h>
#include "private.h"
#include "roapi.h"
#include "wine/list.h"
#include "winreg.h"
#include "winternl.h"
#include "localstate.h"
#include "weakref.h"
#include "wine/appmodel.h"
#include "wine/appx_recovery.h"
#include "wine/storage.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(data);

struct application_data_statics
{
    IActivationFactory IActivationFactory_iface;
    IApplicationDataStatics IApplicationDataStatics_iface;
    LONG ref;
};

static inline struct application_data_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct application_data_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct application_data_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IApplicationDataStatics ))
    {
        *out = &impl->IApplicationDataStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct application_data_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct application_data_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

struct application_data
{
    IApplicationData IApplicationData_iface;
    IApplicationData2 IApplicationData2_iface;
    struct weak_reference_source weak_source;

    SRWLOCK lock;
    struct list handlers;
    INT64 next_token;
    PTP_WAIT wait;
    HANDLE event;
    HKEY key;
    LONG watch_error;
};

struct change_handler
{
    struct list entry;
    EventRegistrationToken token;
    IAgileReference *reference;
};

static void free_change_handler( struct change_handler *handler )
{
    IAgileReference_Release( handler->reference );
    free( handler );
}

static inline struct application_data *impl_from_IApplicationData( IApplicationData *iface )
{
    return CONTAINING_RECORD( iface, struct application_data, IApplicationData_iface );
}

static HRESULT WINAPI application_data_QueryInterface( IApplicationData *iface, REFIID iid, void **out )
{
    struct application_data *impl = impl_from_IApplicationData( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IApplicationData ))
    {
        *out = &impl->IApplicationData_iface;
    }
    else if (IsEqualGUID( iid, &IID_IApplicationData2 ))
        *out = &impl->IApplicationData2_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IApplicationData_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI application_data_AddRef( IApplicationData *iface )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI application_data_Release( IApplicationData *iface )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        struct change_handler *entry, *next;

        if (impl->wait)
        {
            SetThreadpoolWait( impl->wait, NULL, NULL );
            WaitForThreadpoolWaitCallbacks( impl->wait, TRUE );
            CloseThreadpoolWait( impl->wait );
            RegCloseKey( impl->key );
            CloseHandle( impl->event );
            IWeakReference_Release( impl->weak_source.weak_reference );
        }
        LIST_FOR_EACH_ENTRY_SAFE( entry, next, &impl->handlers, struct change_handler, entry )
        {
            list_remove( &entry->entry );
            free_change_handler( entry );
        }
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI application_data_GetIids( IApplicationData *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_GetRuntimeClassName( IApplicationData *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_GetTrustLevel( IApplicationData *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_get_Version( IApplicationData *iface, UINT32 *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_SetVersionAsync( IApplicationData *iface, UINT32 version, IApplicationDataSetVersionHandler *handler,
                                                        IAsyncAction **operation )
{
    FIXME( "iface %p, version %d, handler %p, operation %p stub!\n", iface, version, handler, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_ClearAllAsync( IApplicationData *iface, IAsyncAction **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_ClearAsync( IApplicationData *iface, ApplicationDataLocality locality, IAsyncAction **operation )
{
    FIXME( "iface %p, %d locality, operation %p stub!\n", iface, locality, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_get_RoamingSettings( IApplicationData *iface, IApplicationDataContainer **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

/* The package graph is fixed for the lifetime of the process. Require its
 * head to identify the same ordinary application as the primary token. */
static HRESULT get_process_family( WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1] )
{
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1], token_family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    UINT32 length = ARRAY_SIZE(full_name), family_length = ARRAY_SIZE(token_family);
    PACKAGE_INFO *head;
    UINT32 size = 0, count;
    LONG status;
    HANDLE token;
    DWORD error;

    if (OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
    {
        CloseHandle( token );
        return HRESULT_FROM_WIN32( ERROR_NOT_SUPPORTED );
    }
    if ((error = GetLastError()) != ERROR_NO_TOKEN) return HRESULT_FROM_WIN32( error );
    if ((status = GetCurrentPackageFullName( &length, full_name )) ||
        (status = GetCurrentPackageFamilyName( &family_length, token_family )))
        return HRESULT_FROM_WIN32( status );
    status = GetCurrentPackageInfo( PACKAGE_FILTER_HEAD, &size, NULL, &count );
    if (status != ERROR_INSUFFICIENT_BUFFER || count != 1 || size < sizeof(*head))
        return HRESULT_FROM_WIN32( status && status != ERROR_INSUFFICIENT_BUFFER ? status : ERROR_INVALID_DATA );
    if (!(head = malloc( size ))) return E_OUTOFMEMORY;
    status = GetCurrentPackageInfo( PACKAGE_FILTER_HEAD, &size, (BYTE *)head, &count );
    if (!status && (count != 1 || !head->packageFullName || !head->packageFamilyName ||
                    !wine_package_names_equal( head->packageFullName, full_name ) ||
                    !package_local_state_family( &head->packageId, family ) ||
                    !wine_package_names_equal( head->packageFamilyName, family ) ||
                    !wine_package_names_equal( token_family, family )))
        status = ERROR_INVALID_DATA;
    free( head );
    return HRESULT_FROM_WIN32( status );
}

static HRESULT WINAPI application_data_get_LocalSettings( IApplicationData *iface, IApplicationDataContainer **value )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = get_process_family( family ))) return hr;
    return application_data_create_local_settings( family, value );
}

static HRESULT get_local_folder( BOOL cache, IStorageFolder **value )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], *local_appdata;
    struct package_local_state local_state = {0};
    wine_create_storage_folder *create_folder;
    HSTRING_HEADER header;
    HSTRING path;
    HKEY user;
    DWORD error;
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = get_process_family( family ))) return hr;
    if ((error = wine_appx_open_user( KEY_READ, &user ))) return HRESULT_FROM_WIN32( error );
    hr = package_local_state_get_profile( user, &local_appdata );
    RegCloseKey( user );
    if (FAILED(hr)) return hr;
    if (cache) hr = package_local_cache_open( local_appdata, family, &local_state );
    else hr = package_local_state_open( local_appdata, family, NULL, &local_state );
    if (SUCCEEDED(hr))
    {
        if (!(create_folder = wine_get_storage_folder_constructor())) hr = HRESULT_FROM_WIN32( ERROR_PROC_NOT_FOUND );
        else if (SUCCEEDED(hr = WindowsCreateStringReference( local_state.path, wcslen( local_state.path ),
                                                              &header, &path )))
            hr = create_folder( path, value );
    }
    package_local_state_close( &local_state, FALSE );
    free( local_appdata );
    return hr;
}

static HRESULT WINAPI application_data_get_LocalFolder( IApplicationData *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_local_folder( FALSE, value );
}

static HRESULT WINAPI application_data_get_RoamingFolder( IApplicationData *iface, IStorageFolder **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI application_data_get_TemporaryFolder( IApplicationData *iface, IStorageFolder **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

/* A volatile value gives each user and package family a notification channel
 * across processes. Settings writes themselves must not signal DataChanged. */
static HRESULT open_signal_key( REGSAM access, HKEY *key )
{
    static const WCHAR prefix[] = L"Software\\Wine\\WinRT\\DataChanged\\";
    WCHAR path[ARRAY_SIZE(prefix) + PACKAGE_FAMILY_NAME_MAX_LENGTH];
    HKEY user;
    HRESULT hr;
    LONG status;

    memcpy( path, prefix, sizeof(prefix) );
    if (FAILED(hr = get_process_family( path + ARRAY_SIZE(prefix) - 1 ))) return hr;
    if ((status = wine_appx_open_user( KEY_CREATE_SUB_KEY, &user ))) return HRESULT_FROM_WIN32( status );
    status = RegCreateKeyExW( user, path, 0, NULL, REG_OPTION_VOLATILE, access, NULL, key, NULL );
    RegCloseKey( user );
    return HRESULT_FROM_WIN32( status );
}

static void notify_data_changed( struct application_data *impl )
{
    ITypedEventHandler_ApplicationData_IInspectable *handler;
    struct change_handler *entry;
    IAgileReference **snapshot;
    unsigned int count, i = 0;
    HRESULT hr;

    /* The agile references are owned by combase. Resolve and call the
     * delegates outside the lock, as they can unregister themselves. */
    AcquireSRWLockShared( &impl->lock );
    count = list_count( &impl->handlers );
    snapshot = count ? calloc( count, sizeof(*snapshot) ) : NULL;
    if (snapshot)
    {
        LIST_FOR_EACH_ENTRY( entry, &impl->handlers, struct change_handler, entry )
        {
            IAgileReference_AddRef( entry->reference );
            snapshot[i++] = entry->reference;
        }
    }
    ReleaseSRWLockShared( &impl->lock );
    if (!snapshot)
    {
        if (count) WARN( "Failed to allocate DataChanged snapshot.\n" );
        return;
    }

    for (i = 0; i < count; ++i)
    {
        hr = IAgileReference_Resolve( snapshot[i], &IID_ITypedEventHandler_ApplicationData_IInspectable,
                                      (void **)&handler );
        if (SUCCEEDED(hr))
        {
            hr = ITypedEventHandler_ApplicationData_IInspectable_Invoke( handler, &impl->IApplicationData_iface, NULL );
            ITypedEventHandler_ApplicationData_IInspectable_Release( handler );
        }
        if (FAILED(hr)) WARN( "DataChanged handler failed, hr %#lx.\n", hr );
        IAgileReference_Release( snapshot[i] );
    }
    free( snapshot );
}

static LONG watch_signal( struct application_data *impl )
{
    return RegNotifyChangeKeyValue( impl->key, FALSE, REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC,
                                    impl->event, TRUE );
}

static void CALLBACK signal_callback( PTP_CALLBACK_INSTANCE instance, void *context, PTP_WAIT wait, TP_WAIT_RESULT result )
{
    IWeakReference *weak = context;
    struct application_data *impl;
    IApplicationData *data;
    HMODULE module;
    LONG status;
    HRESULT hr;

    if (result != WAIT_OBJECT_0) return;
    if (!GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)signal_callback, &module )) return;
    FreeLibraryWhenCallbackReturns( instance, module );
    if (FAILED(IWeakReference_Resolve( weak, &IID_IApplicationData, (IInspectable **)&data )) || !data) return;
    impl = impl_from_IApplicationData( data );

    /* Collect another signal during delivery, but serialize callbacks. */
    status = watch_signal( impl );
    hr = RoInitialize( RO_INIT_MULTITHREADED );
    if (SUCCEEDED(hr)) notify_data_changed( impl );
    else WARN( "Failed to initialize callback apartment, hr %#lx.\n", hr );
    if (status)
    {
        WARN( "Failed to rearm DataChanged, error %ld.\n", status );
        InterlockedExchange( &impl->watch_error, status );
    }
    else SetThreadpoolWait( wait, impl->event, NULL );

    /* A handler may have dropped the last external reference. Never
     * wait for this callback from the destructor. */
    DisassociateCurrentThreadFromCallback( instance );
    IApplicationData_Release( data );
    if (SUCCEEDED(hr)) RoUninitialize();
}

static HRESULT start_signal_watch( struct application_data *impl )
{
    HRESULT hr;

    if (impl->wait) return HRESULT_FROM_WIN32( ReadAcquire( &impl->watch_error ) );
    if (FAILED(hr = open_signal_key( KEY_NOTIFY, &impl->key ))) return hr;
    if (!(impl->event = CreateEventW( NULL, FALSE, FALSE, NULL )) ||
        !(impl->wait = CreateThreadpoolWait( signal_callback, impl->weak_source.weak_reference, NULL )))
        hr = HRESULT_FROM_WIN32( GetLastError() );
    else if (SUCCEEDED(hr = HRESULT_FROM_WIN32( watch_signal( impl ) )))
    {
        /* The wait can outlive the final strong reference until drained. */
        IWeakReference_AddRef( impl->weak_source.weak_reference );
        SetThreadpoolWait( impl->wait, impl->event, NULL );
        return S_OK;
    }
    if (impl->wait) CloseThreadpoolWait( impl->wait );
    impl->wait = NULL;
    if (impl->event) CloseHandle( impl->event );
    RegCloseKey( impl->key );
    return hr;
}

static HRESULT WINAPI application_data_add_DataChanged( IApplicationData *iface, ITypedEventHandler_ApplicationData_IInspectable *handler,
                                                          EventRegistrationToken *token )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    struct change_handler *entry;
    HRESULT hr;

    if (!handler || !token) return E_INVALIDARG;
    if (!(entry = malloc( sizeof(*entry) ))) return E_OUTOFMEMORY;

    hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &IID_ITypedEventHandler_ApplicationData_IInspectable,
                              (IUnknown *)handler, &entry->reference );
    if (FAILED(hr))
    {
        free( entry );
        return hr;
    }

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->next_token == INT64_MAX) hr = E_UNEXPECTED;
    else if (SUCCEEDED(hr = start_signal_watch( impl )))
    {
        entry->token.value = ++impl->next_token;
        *token = entry->token;
        list_add_tail( &impl->handlers, &entry->entry );
    }
    ReleaseSRWLockExclusive( &impl->lock );
    if (FAILED(hr)) free_change_handler( entry );
    return hr;
}

static HRESULT WINAPI application_data_remove_DataChanged( IApplicationData *iface, EventRegistrationToken token )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    struct change_handler *entry;

    AcquireSRWLockExclusive( &impl->lock );
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers, struct change_handler, entry )
    {
        if (entry->token.value != token.value) continue;
        list_remove( &entry->entry );
        ReleaseSRWLockExclusive( &impl->lock );
        free_change_handler( entry );
        return S_OK;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI application_data_SignalDataChanged( IApplicationData *iface )
{
    GUID value;
    HKEY key;
    HRESULT hr;
    LONG status;

    TRACE( "iface %p.\n", iface );

    /* A new value is required even for successive signals from one process. */
    if (FAILED(hr = CoCreateGuid( &value ))) return hr;
    if (FAILED(hr = open_signal_key( KEY_SET_VALUE, &key ))) return hr;
    status = RegSetValueExW( key, NULL, 0, REG_BINARY, (const BYTE *)&value, sizeof(value) );
    RegCloseKey( key );
    return HRESULT_FROM_WIN32( status );
}

static HRESULT WINAPI application_data_get_RoamingStorageQuota( IApplicationData *iface, UINT64 *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static const struct IApplicationDataVtbl application_data_vtbl =
{
    application_data_QueryInterface,
    application_data_AddRef,
    application_data_Release,
    /* IInspectable methods */
    application_data_GetIids,
    application_data_GetRuntimeClassName,
    application_data_GetTrustLevel,
    /* IApplicationData methods */
    application_data_get_Version,
    application_data_SetVersionAsync,
    application_data_ClearAllAsync,
    application_data_ClearAsync,
    application_data_get_LocalSettings,
    application_data_get_RoamingSettings,
    application_data_get_LocalFolder,
    application_data_get_RoamingFolder,
    application_data_get_TemporaryFolder,
    application_data_add_DataChanged,
    application_data_remove_DataChanged,
    application_data_SignalDataChanged,
    application_data_get_RoamingStorageQuota,
};

DEFINE_IINSPECTABLE( application_data2, IApplicationData2, struct application_data, IApplicationData_iface )

static HRESULT WINAPI application_data2_get_LocalCacheFolder( IApplicationData2 *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_local_folder( TRUE, value );
}

static const IApplicationData2Vtbl application_data2_vtbl =
{
    application_data2_QueryInterface,
    application_data2_AddRef,
    application_data2_Release,
    application_data2_GetIids,
    application_data2_GetRuntimeClassName,
    application_data2_GetTrustLevel,
    application_data2_get_LocalCacheFolder,
};

DEFINE_IINSPECTABLE( application_data_statics, IApplicationDataStatics, struct application_data_statics, IActivationFactory_iface )

static HRESULT WINAPI application_data_statics_get_Current( IApplicationDataStatics *iface, IApplicationData **value )
{
    struct application_data *impl;
    UINT32 length = 0;
    LONG status;
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_INVALIDARG;
    *value = NULL;
    status = GetCurrentPackageFullName( &length, NULL );
    if (status != ERROR_INSUFFICIENT_BUFFER)
        return status ? HRESULT_FROM_WIN32( status ) : E_UNEXPECTED;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    list_init( &impl->handlers );
    impl->IApplicationData_iface.lpVtbl = &application_data_vtbl;
    impl->IApplicationData2_iface.lpVtbl = &application_data2_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)&impl->IApplicationData_iface )))
    {
        free( impl );
        return hr;
    }

    *value = &impl->IApplicationData_iface;
    TRACE( "created IApplicationData %p.\n", *value );
    return S_OK;
}

static const struct IApplicationDataStaticsVtbl application_data_statics_vtbl =
{
    application_data_statics_QueryInterface,
    application_data_statics_AddRef,
    application_data_statics_Release,
    /* IInspectable methods */
    application_data_statics_GetIids,
    application_data_statics_GetRuntimeClassName,
    application_data_statics_GetTrustLevel,
    /* IApplicationDataStatics methods */
    application_data_statics_get_Current,
};

static struct application_data_statics application_data_statics =
{
    {&factory_vtbl},
    {&application_data_statics_vtbl},
    1,
};

IActivationFactory *application_data_factory = &application_data_statics.IActivationFactory_iface;
