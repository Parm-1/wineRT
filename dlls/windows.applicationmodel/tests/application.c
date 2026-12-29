/*
 * Copyright (C) 2023 Rémi Bernon for CodeWeavers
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
#pragma makedep testdll
#endif

#define COBJMACROS
#include <stddef.h>
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "initguid.h"
#include "winstring.h"
#include "shlwapi.h"

#include "roapi.h"

#include "inspectable.h"
#include "weakreference.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_ApplicationModel
#define WIDL_using_Windows_Storage
#include "windows.applicationmodel.h"

#define WINE_WINRT_TEST
#include "winrt_test.h"

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
        IUnknown_Release( unk );
}

struct change_handler
{
    ITypedEventHandler_ApplicationData_IInspectable iface;
    LONG ref;
    HANDLE event;
    EventRegistrationToken token;
    HRESULT remove_hr;
};

static HRESULT WINAPI change_handler_QueryInterface( ITypedEventHandler_ApplicationData_IInspectable *iface,
                                                     REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IAgileObject ) &&
        !IsEqualGUID( iid, &IID_ITypedEventHandler_ApplicationData_IInspectable )) return E_NOINTERFACE;

    *out = iface;
    ITypedEventHandler_ApplicationData_IInspectable_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI change_handler_AddRef( ITypedEventHandler_ApplicationData_IInspectable *iface )
{
    struct change_handler *handler = CONTAINING_RECORD( iface, struct change_handler, iface );
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI change_handler_Release( ITypedEventHandler_ApplicationData_IInspectable *iface )
{
    struct change_handler *handler = CONTAINING_RECORD( iface, struct change_handler, iface );
    ULONG ref = InterlockedDecrement( &handler->ref );

    if (!ref)
    {
        CloseHandle( handler->event );
        free( handler );
    }
    return ref;
}

static HRESULT WINAPI change_handler_Invoke( ITypedEventHandler_ApplicationData_IInspectable *iface,
                                             IApplicationData *sender, IInspectable *args )
{
    struct change_handler *handler = CONTAINING_RECORD( iface, struct change_handler, iface );

    handler->remove_hr = sender ? IApplicationData_remove_DataChanged( sender, handler->token ) : E_POINTER;
    SetEvent( handler->event );
    return S_OK;
}

static ITypedEventHandler_ApplicationData_IInspectableVtbl change_handler_vtbl =
{
    change_handler_QueryInterface,
    change_handler_AddRef,
    change_handler_Release,
    change_handler_Invoke,
};

static void test_data_changed( IApplicationData *data )
{
    struct change_handler *handler;
    HRESULT hr;
    DWORD ret;

    handler = calloc( 1, sizeof(*handler) );
    handler->iface.lpVtbl = &change_handler_vtbl;
    handler->ref = 1;
    handler->event = CreateEventW( NULL, FALSE, FALSE, NULL );
    ok( !!handler->event, "got error %lu.\n", GetLastError() );

    hr = IApplicationData_add_DataChanged( data, &handler->iface, &handler->token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IApplicationData_SignalDataChanged( data );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ret = WaitForSingleObject( handler->event, 5000 );
        ok( ret == WAIT_OBJECT_0, "got wait result %lu.\n", ret );
        if (ret == WAIT_OBJECT_0)
        {
            ok( handler->remove_hr == S_OK, "got hr %#lx.\n", handler->remove_hr );
            hr = IApplicationData_SignalDataChanged( data );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            ret = WaitForSingleObject( handler->event, 200 );
            ok( ret == WAIT_TIMEOUT, "got wait result %lu.\n", ret );
        }
        else IApplicationData_remove_DataChanged( data, handler->token );
    }
    ITypedEventHandler_ApplicationData_IInspectable_Release( &handler->iface );
}

static void test_data_weak_reference( IApplicationData *data )
{
    IWeakReferenceSource *source;
    IWeakReference *weak;
    IInspectable *resolved;
    HRESULT hr;

    hr = IApplicationData_QueryInterface( data, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IWeakReferenceSource_Release( source );
    if (FAILED(hr)) return;

    hr = IWeakReference_Resolve( weak, &IID_IApplicationData, &resolved );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( resolved == (IInspectable *)data, "got %p, expected %p.\n", resolved, data );
    if (resolved) IInspectable_Release( resolved );
    IWeakReference_Release( weak );
}

static void test_local_cache_folder( IApplicationData *data )
{
    IApplicationData2 *data2;
    IStorageFolder *folder;
    IStorageItem *item;
    const WCHAR *path;
    HSTRING str;
    DWORD attr;
    HRESULT hr;

    hr = IApplicationData_QueryInterface( data, &IID_IApplicationData2, (void **)&data2 );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    check_interface( data2, &IID_IApplicationData );
    hr = IApplicationData2_get_LocalCacheFolder( data2, &folder );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    IApplicationData2_Release( data2 );
    if (FAILED(hr)) return;

    hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    IStorageFolder_Release( folder );
    if (FAILED(hr)) return;

    hr = IStorageItem_get_Path( item, &str );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    IStorageItem_Release( item );
    if (FAILED(hr)) return;

    path = WindowsGetStringRawBuffer( str, NULL );
    ok( !wcscmp( PathFindFileNameW( path ), L"LocalCache" ), "Got path %s.\n", debugstr_hstring(str) );
    attr = GetFileAttributesW( path );
    ok( attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY), "Got attributes %#lx.\n", attr );
    WindowsDeleteString( str );
}

static void test_settings_containers( IApplicationData *data )
{
    IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer *iterable;
    IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer *iter;
    IKeyValuePair_HSTRING_ApplicationDataContainer *pair, *items[2];
    IMapView_HSTRING_ApplicationDataContainer *view;
    IApplicationDataContainer *root, *parent, *child, *other;
    HSTRING name, key, result;
    UINT32 count = 0;
    boolean found = FALSE;
    HRESULT hr;

    hr = IApplicationData_get_LocalSettings( data, &root );
    ok( hr == S_OK, "LocalSettings returned %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = WindowsCreateString( L"WineTest.Containers", 19, &name );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = WindowsCreateString( L"Child", 5, &key );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    hr = IApplicationDataContainer_CreateContainer( root, name, ApplicationDataCreateDisposition_Always, &parent );
    ok( hr == S_OK, "CreateContainer returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    hr = IApplicationDataContainer_get_Containers( parent, &view );
    ok( hr == S_OK, "Containers returned %#lx.\n", hr );
    if (FAILED(hr)) goto cleanup;
    hr = IMapView_HSTRING_ApplicationDataContainer_HasKey( view, key, &found );
    ok( hr == S_OK && !found, "HasKey returned %#lx, found %u.\n", hr, found );
    hr = IMapView_HSTRING_ApplicationDataContainer_Lookup( view, key, &child );
    ok( hr == E_BOUNDS, "Lookup returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) IApplicationDataContainer_Release( child );
    IMapView_HSTRING_ApplicationDataContainer_Release( view );

    hr = IApplicationDataContainer_CreateContainer( parent, key, ApplicationDataCreateDisposition_Always, &child );
    ok( hr == S_OK, "CreateContainer returned %#lx.\n", hr );
    if (FAILED(hr)) goto cleanup;
    IApplicationDataContainer_Release( child );
    hr = IApplicationDataContainer_CreateContainer( parent, key, ApplicationDataCreateDisposition_Existing, &child );
    ok( hr == S_OK, "Opening existing child returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) IApplicationDataContainer_Release( child );

    hr = IApplicationDataContainer_get_Containers( parent, &view );
    ok( hr == S_OK, "Containers returned %#lx.\n", hr );
    if (FAILED(hr)) goto cleanup;
    hr = IMapView_HSTRING_ApplicationDataContainer_get_Size( view, &count );
    ok( hr == S_OK && count == 1, "Size returned %#lx, count %u.\n", hr, count );
    hr = IMapView_HSTRING_ApplicationDataContainer_Lookup( view, key, &child );
    ok( hr == S_OK, "Lookup returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) IApplicationDataContainer_Release( child );

    hr = IMapView_HSTRING_ApplicationDataContainer_QueryInterface( view,
            &IID_IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer, (void **)&iterable );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    IMapView_HSTRING_ApplicationDataContainer_Release( view );
    if (FAILED(hr)) goto cleanup;
    hr = IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer_First( iterable, &iter );
    ok( hr == S_OK, "First returned %#lx.\n", hr );
    IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer_Release( iterable );
    if (FAILED(hr)) goto cleanup;
    hr = IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer_get_HasCurrent( iter, &found );
    ok( hr == S_OK && found, "HasCurrent returned %#lx, found %u.\n", hr, found );
    hr = IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer_get_Current( iter, &pair );
    ok( hr == S_OK, "Current returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) IKeyValuePair_HSTRING_ApplicationDataContainer_Release( pair );
    hr = IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer_GetMany( iter, ARRAY_SIZE(items), items, &count );
    ok( hr == S_OK && count == 1, "GetMany returned %#lx, count %u.\n", hr, count );
    if (FAILED(hr)) count = 0;
    hr = IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer_get_HasCurrent( iter, &found );
    ok( hr == S_OK && !found, "HasCurrent returned %#lx, found %u.\n", hr, found );
    IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer_Release( iter );
    if (count)
    {
        hr = IKeyValuePair_HSTRING_ApplicationDataContainer_get_Key( items[0], &result );
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( result, NULL ), L"Child" ), "Key returned %#lx.\n", hr );
        if (SUCCEEDED(hr)) WindowsDeleteString( result );
        hr = IKeyValuePair_HSTRING_ApplicationDataContainer_get_Value( items[0], &other );
        ok( hr == S_OK, "Value returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IApplicationDataContainer_get_Name( other, &result );
            ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( result, NULL ), L"Child" ), "Name returned %#lx.\n", hr );
            if (SUCCEEDED(hr)) WindowsDeleteString( result );
            IApplicationDataContainer_Release( other );
        }
        while (count)
        {
            --count;
            IKeyValuePair_HSTRING_ApplicationDataContainer_Release( items[count] );
        }
    }
    hr = IApplicationDataContainer_DeleteContainer( parent, key );
    ok( hr == S_OK, "DeleteContainer returned %#lx.\n", hr );
    hr = IApplicationDataContainer_get_Containers( parent, &view );
    ok( hr == S_OK, "Containers returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IMapView_HSTRING_ApplicationDataContainer_get_Size( view, &count );
        ok( hr == S_OK && !count, "Size returned %#lx, count %u.\n", hr, count );
        IMapView_HSTRING_ApplicationDataContainer_Release( view );
    }

cleanup:
    IApplicationDataContainer_Release( parent );
    hr = IApplicationDataContainer_DeleteContainer( root, name );
    ok( hr == S_OK, "DeleteContainer returned %#lx.\n", hr );
done:
    WindowsDeleteString( key );
    WindowsDeleteString( name );
    IApplicationDataContainer_Release( root );
}

static void test_ApplicationDataStatics(void)
{
    static const WCHAR *application_data_statics_name = L"Windows.Storage.ApplicationData";
    IApplicationDataStatics *application_data_statics;
    IApplicationData *application_data;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( application_data_statics_name, wcslen( application_data_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( application_data_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IApplicationDataStatics, (void **)&application_data_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IApplicationDataStatics_get_Current( application_data_statics, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IApplicationDataStatics_get_Current( application_data_statics, &application_data );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( application_data != NULL, "got NULL application_data %p.\n", application_data );
    if (application_data)
    {
        test_data_weak_reference( application_data );
        test_data_changed( application_data );
        test_local_cache_folder( application_data );
        test_settings_containers( application_data );
    }

    ref = IApplicationData_Release( application_data );
    ok( ref == 1, "got ref %ld.\n", ref );
    ref = IApplicationDataStatics_Release( application_data_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_PackageStatics(void)
{
    static const WCHAR *package_statics_name = L"Windows.ApplicationModel.Package";
    IPackageStatics *package_statics;
    IStorageFolder *storage_folder;
    IActivationFactory *factory;
    IStorageItem *storage_item;
    WCHAR buffer[MAX_PATH];
    HSTRING str, wine_str;
    IPackage *package;
    HRESULT hr;
    INT32 res;
    LONG ref;

    hr = WindowsCreateString( package_statics_name, wcslen( package_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( package_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );

    hr = IActivationFactory_QueryInterface( factory, &IID_IPackageStatics, (void **)&package_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IPackageStatics_get_Current( package_statics, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IPackageStatics_get_Current( package_statics, &package );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( package != NULL, "got NULL package %p.\n", package );

    check_interface( package, &IID_IUnknown );
    check_interface( package, &IID_IInspectable );
    check_interface( package, &IID_IAgileObject );
    check_interface( package, &IID_IPackage );

    hr = IPackage_get_InstalledLocation( package, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IPackage_get_InstalledLocation( package, &storage_folder );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( storage_folder, &IID_IUnknown );
    check_interface( storage_folder, &IID_IInspectable );
    check_interface( storage_folder, &IID_IStorageFolder );

    hr = IStorageFolder_QueryInterface( storage_folder, &IID_IStorageItem, (void **)&storage_item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IStorageItem_get_Path( storage_item, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    GetModuleFileNameW( NULL, buffer, MAX_PATH );
    PathRemoveFileSpecW( buffer );
    hr = WindowsCreateString( buffer, wcslen(buffer), &wine_str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCompareStringOrdinal( str, wine_str, &res );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !res, "got string %s.\n", debugstr_hstring(str) );
    WindowsDeleteString( str );
    WindowsDeleteString( wine_str );

    ref = IStorageItem_Release( storage_item );
    ok( ref == 1, "got ref %ld.\n", ref );
    ref = IStorageFolder_Release( storage_folder );
    ok( !ref, "got ref %ld.\n", ref );
    ref = IPackage_Release( package );
    ok( !ref, "got ref %ld.\n", ref );
    ref = IPackageStatics_Release( package_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}


static HRESULT WINAPI test_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ) ||
        IsEqualGUID( iid, &IID_IInspectable ))
    {
        IActivationFactory_AddRef(( *out = iface ));
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI test_factory_AddRef( IActivationFactory *iface )
{
    return 2;
}

static ULONG WINAPI test_factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI test_factory_GetIids( IActivationFactory *iface, ULONG *count, GUID **iids )
{
    ok( 0, "unexpected call\n" );
    return E_NOTIMPL;
}

static HRESULT WINAPI test_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    static const WCHAR *nameW = L"Wine.Application.Class";
    return WindowsCreateString( nameW, wcslen( nameW ), name );
}

static HRESULT WINAPI test_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    return S_OK;
}

static HRESULT WINAPI test_factory_ActivateInstance( IActivationFactory *iface, IInspectable **out )
{
    ok( 0, "unexpected call\n" );
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl test_factory_vtbl =
{
    /* IUnknown */
    test_factory_QueryInterface,
    test_factory_AddRef,
    test_factory_Release,
    /* IInspectable */
    test_factory_GetIids,
    test_factory_GetRuntimeClassName,
    test_factory_GetTrustLevel,
    /* IActivationFactory */
    test_factory_ActivateInstance
};

static IActivationFactory test_factory = { &test_factory_vtbl };

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *buffer = WindowsGetStringRawBuffer( classid, NULL );

   *factory = NULL;

    if (!wcscmp( buffer, L"Wine.Application.Class" ))
        return IActivationFactory_QueryInterface( &test_factory, &IID_IActivationFactory, (void **)factory );

    return CLASS_E_CLASSNOTAVAILABLE;
}

static void test_registration( void )
{
    static const WCHAR *name = L"Wine.Application.Class";
    IActivationFactory *factory;
    const WCHAR *buf;
    HSTRING str;
    HRESULT hr;
    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IActivationFactory );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_GetRuntimeClassName( factory, &str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    buf = WindowsGetStringRawBuffer( str, NULL );
    ok( buf && !wcscmp( buf, name ), "got str %s\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );

    IActivationFactory_Release( factory );
}

int main( int argc, char const *argv[] )
{
    HRESULT hr;

    if (!winrt_test_init()) return -1;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_ApplicationDataStatics();
    test_PackageStatics();

    test_registration();

    RoUninitialize();

    winrt_test_exit();
    return 0;
}
