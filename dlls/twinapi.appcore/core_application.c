/* WinRT Windows.ApplicationModel.Core.CoreApplication implementation
 *
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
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

#include "private.h"
#include "roapi.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

typedef struct ICoreApplicationPrivate ICoreApplicationPrivate;

typedef struct ICoreApplicationPrivateVtbl
{
    BEGIN_INTERFACE

    HRESULT (WINAPI *QueryInterface)( ICoreApplicationPrivate *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( ICoreApplicationPrivate *iface );
    ULONG (WINAPI *Release)( ICoreApplicationPrivate *iface );
    HRESULT (WINAPI *GetIids)( ICoreApplicationPrivate *iface, ULONG *iid_count, IID **iids );
    HRESULT (WINAPI *GetRuntimeClassName)( ICoreApplicationPrivate *iface, HSTRING *class_name );
    HRESULT (WINAPI *GetTrustLevel)( ICoreApplicationPrivate *iface, TrustLevel *trust_level );
    HRESULT (WINAPI *get_Context)( ICoreApplicationPrivate *iface, IPropertySet **value );
    HRESULT (WINAPI *get_PrivateProperties)( ICoreApplicationPrivate *iface, IPropertySet **value );
    HRESULT (WINAPI *GetWindowFromThreadId)( ICoreApplicationPrivate *iface, DWORD thread_id, IInspectable **value );
    HRESULT (WINAPI *GetViewFromThreadId)( ICoreApplicationPrivate *iface, DWORD thread_id, IInspectable **value );
    HRESULT (WINAPI *GetAppDisplayName)( ICoreApplicationPrivate *iface, HSTRING *value );
    HRESULT (WINAPI *add_FinalUnhandledErrorDetected)( ICoreApplicationPrivate *iface, IUnknown *handler,
                                                       EventRegistrationToken *token );
    HRESULT (WINAPI *remove_FinalUnhandledErrorDetected)( ICoreApplicationPrivate *iface,
                                                          EventRegistrationToken token );
    HRESULT (WINAPI *GetDispatcherFromHwnd)( ICoreApplicationPrivate *iface, HWND hwnd, IInspectable **value );
    HRESULT (WINAPI *IsMainWindowCreated)( ICoreApplicationPrivate *iface, boolean *value );
    HRESULT (WINAPI *GetComponentSiteFromSiteId)( ICoreApplicationPrivate *iface, GUID site_id,
                                                  IInspectable **value );

    END_INTERFACE
} ICoreApplicationPrivateVtbl;

struct ICoreApplicationPrivate
{
    CONST_VTBL ICoreApplicationPrivateVtbl *lpVtbl;
};

static const GUID IID_ICoreApplicationPrivate =
    {0x17b0e613, 0x942a, 0x422d, {0x90, 0x4c, 0xf9, 0x0d, 0xc7, 0x1a, 0x7d, 0xae}};

static const IID core_application_private_iids[] =
{
    {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}},
    {0x0aacf7a4, 0x5e1d, 0x49df, {0x80, 0x34, 0xfb, 0x6a, 0x68, 0xbc, 0x5e, 0xd1}},
    {0x998681fb, 0x1ab6, 0x4b7f, {0xbe, 0x4a, 0x9a, 0x06, 0x45, 0x22, 0x4c, 0x04}},
    {0xfeec0d39, 0x598b, 0x4507, {0x8a, 0x67, 0x77, 0x26, 0x32, 0x58, 0x0a, 0x57}},
    {0xcf86461d, 0x261e, 0x4b72, {0x9a, 0xcd, 0x44, 0xed, 0x2a, 0xce, 0x6a, 0x29}},
    {0x1ada0e3e, 0xe4a2, 0x4123, {0xb4, 0x51, 0xdc, 0x96, 0xbf, 0x80, 0x04, 0x19}},
    {0x828e1e36, 0xe9e3, 0x4cfc, {0x9b, 0x66, 0x48, 0xb7, 0x8e, 0xa9, 0xbb, 0x2c}},
    {0x34a05b2f, 0xee0d, 0x41e5, {0x83, 0x14, 0xcf, 0x10, 0xc9, 0x1b, 0xf0, 0xaf}},
    {0xf0e24ab0, 0xdd09, 0x42e1, {0xb0, 0xbc, 0xe0, 0xe1, 0x31, 0xf7, 0x8d, 0x7e}},
};

struct event_registration
{
    struct event_registration *next;
    IUnknown *handler;
    INT64 token;
};

struct factory
{
    IActivationFactory IActivationFactory_iface;
    ICoreApplication ICoreApplication_iface;
    ICoreApplicationPrivate ICoreApplicationPrivate_iface;
    IPropertySet *properties;
    SRWLOCK event_lock;
    struct event_registration *events;
    INT64 event_cookie;
    LONG ref;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static inline struct factory *impl_from_ICoreApplicationPrivate( ICoreApplicationPrivate *iface )
{
    return CONTAINING_RECORD( iface, struct factory, ICoreApplicationPrivate_iface );
}

static inline struct factory *impl_from_ICoreApplication( ICoreApplication *iface )
{
    return CONTAINING_RECORD( iface, struct factory, ICoreApplication_iface );
}

static HRESULT WINAPI activation_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_ICoreApplicationPrivate ))
        *out = &impl->ICoreApplicationPrivate_iface;
    else if (IsEqualGUID( iid, &IID_ICoreApplication ))
        *out = &impl->ICoreApplication_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }

    IActivationFactory_AddRef( &impl->IActivationFactory_iface );
    return S_OK;
}

static ULONG WINAPI activation_factory_AddRef( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI activation_factory_Release( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI activation_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( sizeof(core_application_private_iids) ))) return E_OUTOFMEMORY;
    memcpy( *iids, core_application_private_iids, sizeof(core_application_private_iids) );
    *iid_count = ARRAY_SIZE( core_application_private_iids );
    return S_OK;
}

static HRESULT WINAPI activation_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );

    if (!class_name) return E_POINTER;
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI activation_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );

    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI activation_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    if (instance) *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl activation_factory_vtbl =
{
    activation_factory_QueryInterface,
    activation_factory_AddRef,
    activation_factory_Release,
    /* IInspectable methods */
    activation_factory_GetIids,
    activation_factory_GetRuntimeClassName,
    activation_factory_GetTrustLevel,
    /* IActivationFactory methods */
    activation_factory_ActivateInstance,
};

static HRESULT factory_get_property_set( IPropertySet **storage, IPropertySet **value )
{
    HSTRING_HEADER header;
    HSTRING class_name;
    IPropertySet *property_set, *existing;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;

    if (!*storage)
    {
        WindowsCreateStringReference( RuntimeClass_Windows_Foundation_Collections_PropertySet,
                                      wcslen( RuntimeClass_Windows_Foundation_Collections_PropertySet ),
                                      &header, &class_name );
        if (FAILED(hr = RoActivateInstance( class_name, (IInspectable **)&property_set ))) return hr;

        if ((existing = InterlockedCompareExchangePointer( (void **)storage, property_set, NULL )))
            IPropertySet_Release( property_set );
    }

    *value = *storage;
    IPropertySet_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI core_application_QueryInterface( ICoreApplication *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_ICoreApplication( iface );
    return IActivationFactory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI core_application_AddRef( ICoreApplication *iface )
{
    struct factory *impl = impl_from_ICoreApplication( iface );
    return IActivationFactory_AddRef( &impl->IActivationFactory_iface );
}

static ULONG WINAPI core_application_Release( ICoreApplication *iface )
{
    struct factory *impl = impl_from_ICoreApplication( iface );
    return IActivationFactory_Release( &impl->IActivationFactory_iface );
}

static HRESULT WINAPI core_application_GetIids( ICoreApplication *iface, ULONG *iid_count, IID **iids )
{
    struct factory *impl = impl_from_ICoreApplication( iface );
    return IActivationFactory_GetIids( &impl->IActivationFactory_iface, iid_count, iids );
}

static HRESULT WINAPI core_application_GetRuntimeClassName( ICoreApplication *iface, HSTRING *class_name )
{
    struct factory *impl = impl_from_ICoreApplication( iface );
    return IActivationFactory_GetRuntimeClassName( &impl->IActivationFactory_iface, class_name );
}

static HRESULT WINAPI core_application_GetTrustLevel( ICoreApplication *iface, TrustLevel *trust_level )
{
    struct factory *impl = impl_from_ICoreApplication( iface );
    return IActivationFactory_GetTrustLevel( &impl->IActivationFactory_iface, trust_level );
}

static HRESULT WINAPI core_application_get_Id( ICoreApplication *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI core_application_add_event( ICoreApplication *iface,
                                                  __FIEventHandler_1_Windows__CApplicationModel__CSuspendingEventArgs *handler,
                                                  EventRegistrationToken *token )
{
    if (!token) return E_POINTER;
    token->value = 0;
    FIXME( "iface %p, handler %p, token %p stub!\n", iface, handler, token );
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_add_resuming( ICoreApplication *iface,
                                                     __FIEventHandler_1_IInspectable *handler,
                                                     EventRegistrationToken *token )
{
    if (!token) return E_POINTER;
    token->value = 0;
    FIXME( "iface %p, handler %p, token %p stub!\n", iface, handler, token );
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_remove_event( ICoreApplication *iface, EventRegistrationToken token )
{
    FIXME( "iface %p, token %s stub!\n", iface, wine_dbgstr_longlong( token.value ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_get_Properties( ICoreApplication *iface, IPropertySet **value )
{
    struct factory *impl = impl_from_ICoreApplication( iface );
    return factory_get_property_set( &impl->properties, value );
}

static HRESULT WINAPI core_application_GetCurrentView( ICoreApplication *iface, ICoreApplicationView **value )
{
    if (!value) return E_POINTER;
    *value = NULL;
    return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
}

static HRESULT WINAPI core_application_Run( ICoreApplication *iface, IFrameworkViewSource *view_source )
{
    FIXME( "iface %p, view_source %p stub!\n", iface, view_source );
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_RunWithActivationFactories( ICoreApplication *iface,
                                                                   IGetActivationFactory *callback )
{
    FIXME( "iface %p, callback %p stub!\n", iface, callback );
    return E_NOTIMPL;
}

static const ICoreApplicationVtbl core_application_vtbl =
{
    core_application_QueryInterface,
    core_application_AddRef,
    core_application_Release,
    core_application_GetIids,
    core_application_GetRuntimeClassName,
    core_application_GetTrustLevel,
    core_application_get_Id,
    core_application_add_event,
    core_application_remove_event,
    core_application_add_resuming,
    core_application_remove_event,
    core_application_get_Properties,
    core_application_GetCurrentView,
    core_application_Run,
    core_application_RunWithActivationFactories,
};

static HRESULT WINAPI core_application_private_QueryInterface( ICoreApplicationPrivate *iface, REFIID iid,
                                                                void **out )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    return IActivationFactory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI core_application_private_AddRef( ICoreApplicationPrivate *iface )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    return IActivationFactory_AddRef( &impl->IActivationFactory_iface );
}

static ULONG WINAPI core_application_private_Release( ICoreApplicationPrivate *iface )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    return IActivationFactory_Release( &impl->IActivationFactory_iface );
}

static HRESULT WINAPI core_application_private_GetIids( ICoreApplicationPrivate *iface, ULONG *iid_count,
                                                         IID **iids )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    return IActivationFactory_GetIids( &impl->IActivationFactory_iface, iid_count, iids );
}

static HRESULT WINAPI core_application_private_GetRuntimeClassName( ICoreApplicationPrivate *iface,
                                                                    HSTRING *class_name )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    return IActivationFactory_GetRuntimeClassName( &impl->IActivationFactory_iface, class_name );
}

static HRESULT WINAPI core_application_private_GetTrustLevel( ICoreApplicationPrivate *iface,
                                                               TrustLevel *trust_level )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    return IActivationFactory_GetTrustLevel( &impl->IActivationFactory_iface, trust_level );
}

static HRESULT WINAPI core_application_private_get_Context( ICoreApplicationPrivate *iface, IPropertySet **value )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return factory_get_property_set( &impl->properties, value );
}

static HRESULT WINAPI core_application_private_get_PrivateProperties( ICoreApplicationPrivate *iface,
                                                                      IPropertySet **value )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return factory_get_property_set( &impl->properties, value );
}

static HRESULT WINAPI core_application_private_GetWindowFromThreadId( ICoreApplicationPrivate *iface, DWORD thread_id,
                                                                      IInspectable **value )
{
    FIXME( "iface %p, thread_id %lu, value %p stub!\n", iface, thread_id, value );
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_private_GetViewFromThreadId( ICoreApplicationPrivate *iface, DWORD thread_id,
                                                                    IInspectable **value )
{
    FIXME( "iface %p, thread_id %lu, value %p stub!\n", iface, thread_id, value );
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_private_GetAppDisplayName( ICoreApplicationPrivate *iface, HSTRING *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_private_add_FinalUnhandledErrorDetected( ICoreApplicationPrivate *iface,
                                                                                IUnknown *handler,
                                                                                EventRegistrationToken *token )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    struct event_registration *registration;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!token) return E_POINTER;
    token->value = 0;
    if (!(registration = HeapAlloc( GetProcessHeap(), 0, sizeof(*registration) ))) return E_OUTOFMEMORY;
    if (handler) IUnknown_AddRef( handler );
    registration->handler = handler;

    AcquireSRWLockExclusive( &impl->event_lock );
    if (!(registration->token = ++impl->event_cookie)) registration->token = ++impl->event_cookie;
    registration->next = impl->events;
    impl->events = registration;
    ReleaseSRWLockExclusive( &impl->event_lock );

    token->value = registration->token;
    return S_OK;
}

static HRESULT WINAPI core_application_private_remove_FinalUnhandledErrorDetected( ICoreApplicationPrivate *iface,
                                                                                   EventRegistrationToken token )
{
    struct factory *impl = impl_from_ICoreApplicationPrivate( iface );
    struct event_registration **cursor, *registration = NULL;

    TRACE( "iface %p, token %s.\n", iface, wine_dbgstr_longlong( token.value ) );

    AcquireSRWLockExclusive( &impl->event_lock );
    for (cursor = &impl->events; *cursor; cursor = &(*cursor)->next)
    {
        if ((*cursor)->token != token.value) continue;
        registration = *cursor;
        *cursor = registration->next;
        break;
    }
    ReleaseSRWLockExclusive( &impl->event_lock );

    if (registration)
    {
        if (registration->handler) IUnknown_Release( registration->handler );
        HeapFree( GetProcessHeap(), 0, registration );
    }
    return S_OK;
}

static HRESULT WINAPI core_application_private_GetDispatcherFromHwnd( ICoreApplicationPrivate *iface, HWND hwnd,
                                                                      IInspectable **value )
{
    FIXME( "iface %p, hwnd %p, value %p stub!\n", iface, hwnd, value );
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_private_IsMainWindowCreated( ICoreApplicationPrivate *iface, boolean *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    if (!value) return E_POINTER;
    *value = FALSE;
    return E_NOTIMPL;
}

static HRESULT WINAPI core_application_private_GetComponentSiteFromSiteId( ICoreApplicationPrivate *iface,
                                                                           GUID site_id, IInspectable **value )
{
    FIXME( "iface %p, site_id %s, value %p stub!\n", iface, debugstr_guid( &site_id ), value );
    if (!value) return E_POINTER;
    *value = NULL;
    return E_NOTIMPL;
}

static const ICoreApplicationPrivateVtbl core_application_private_vtbl =
{
    core_application_private_QueryInterface,
    core_application_private_AddRef,
    core_application_private_Release,
    core_application_private_GetIids,
    core_application_private_GetRuntimeClassName,
    core_application_private_GetTrustLevel,
    core_application_private_get_Context,
    core_application_private_get_PrivateProperties,
    core_application_private_GetWindowFromThreadId,
    core_application_private_GetViewFromThreadId,
    core_application_private_GetAppDisplayName,
    core_application_private_add_FinalUnhandledErrorDetected,
    core_application_private_remove_FinalUnhandledErrorDetected,
    core_application_private_GetDispatcherFromHwnd,
    core_application_private_IsMainWindowCreated,
    core_application_private_GetComponentSiteFromSiteId,
};

static struct factory factory =
{
    .IActivationFactory_iface = {&activation_factory_vtbl},
    .ICoreApplication_iface = {&core_application_vtbl},
    .ICoreApplicationPrivate_iface = {&core_application_private_vtbl},
    .event_lock = SRWLOCK_INIT,
    .ref = 1,
};

IActivationFactory *core_application_factory = &factory.IActivationFactory_iface;
