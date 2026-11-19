/* Package metadata objects
 *
 * Copyright (C) 2023 Mohamad Al-Jaf
 * Copyright 2026 Parminder Sandhal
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
#include "weakref.h"
#include "appmodel.h"
#include "winreg.h"
#include "sddl.h"
#include "wine/appmodel.h"
#include "wine/appx_recovery.h"
#include "wine/storage.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

struct storage_folder
{
    IStorageFolder IStorageFolder_iface;
    IStorageItem IStorageItem_iface;
    LONG ref;
    HSTRING path;
};

static inline struct storage_folder *impl_from_IStorageFolder( IStorageFolder *iface )
{
    return CONTAINING_RECORD( iface, struct storage_folder, IStorageFolder_iface );
}

static HRESULT WINAPI storage_folder_QueryInterface( IStorageFolder *iface, REFIID iid, void **out )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStorageFolder ))
    {
        *out = &impl->IStorageFolder_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IStorageItem ))
    {
        *out = &impl->IStorageItem_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI storage_folder_AddRef( IStorageFolder *iface )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI storage_folder_Release( IStorageFolder *iface )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        WindowsDeleteString( impl->path );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI storage_folder_GetIids( IStorageFolder *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetRuntimeClassName( IStorageFolder *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetTrustLevel( IStorageFolder *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFileAsyncOverloadDefaultOptions( IStorageFolder *iface, HSTRING name,
                                                                            IAsyncOperation_StorageFile **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFileAsync( IStorageFolder *iface, HSTRING name, CreationCollisionOption options,
                                                      IAsyncOperation_StorageFile **operation )
{
    FIXME( "iface %p, name %s, options %d, operation %p stub!\n", iface, debugstr_hstring(name), options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFolderAsyncOverloadDefaultOptions( IStorageFolder *iface, HSTRING name,
                                                                              IAsyncOperation_StorageFolder **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFolderAsync( IStorageFolder *iface, HSTRING name, CreationCollisionOption options,
                                                        IAsyncOperation_StorageFolder **operation )
{
    FIXME( "iface %p, name %s, options %d, operation %p stub!\n", iface, debugstr_hstring(name), options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFileAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_StorageFile **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFolderAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_StorageFolder **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetItemAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_IStorageItem **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFilesAsyncOverloadDefaultOptionsStartAndCount( IStorageFolder *iface,
                                                                                       IAsyncOperation_IVectorView_StorageFile **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFoldersAsyncOverloadDefaultOptionsStartAndCount( IStorageFolder *iface,
                                                                                         IAsyncOperation_IVectorView_StorageFolder **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetItemsAsyncOverloadDefaultStartAndCount( IStorageFolder *iface,
                                                                                IAsyncOperation_IVectorView_IStorageItem **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static const struct IStorageFolderVtbl storage_folder_vtbl =
{
    storage_folder_QueryInterface,
    storage_folder_AddRef,
    storage_folder_Release,
    /* IInspectable methods */
    storage_folder_GetIids,
    storage_folder_GetRuntimeClassName,
    storage_folder_GetTrustLevel,
    /* IStorageFolder methods */
    storage_folder_CreateFileAsyncOverloadDefaultOptions,
    storage_folder_CreateFileAsync,
    storage_folder_CreateFolderAsyncOverloadDefaultOptions,
    storage_folder_CreateFolderAsync,
    storage_folder_GetFileAsync,
    storage_folder_GetFolderAsync,
    storage_folder_GetItemAsync,
    storage_folder_GetFilesAsyncOverloadDefaultOptionsStartAndCount,
    storage_folder_GetFoldersAsyncOverloadDefaultOptionsStartAndCount,
    storage_folder_GetItemsAsyncOverloadDefaultStartAndCount,
};

DEFINE_IINSPECTABLE( storage_item, IStorageItem, struct storage_folder, IStorageFolder_iface )

static HRESULT WINAPI storage_item_RenameAsyncOverloadDefaultOptions( IStorageItem *iface, HSTRING name, IAsyncAction **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_RenameAsync( IStorageItem *iface, HSTRING name, NameCollisionOption option, IAsyncAction **operation )
{
    FIXME( "iface %p, name %s, option %d, operation %p stub!\n", iface, debugstr_hstring(name), option, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_DeleteAsyncOverloadDefaultOptions( IStorageItem *iface, IAsyncAction **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_DeleteAsync( IStorageItem *iface, StorageDeleteOption option, IAsyncAction **operation )
{
    FIXME( "iface %p, option %d, operation %p stub!\n", iface, option, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_GetBasicPropertiesAsync( IStorageItem *iface, IAsyncOperation_BasicProperties **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_Name( IStorageItem *iface, HSTRING *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_Path( IStorageItem *iface, HSTRING *value )
{
    struct storage_folder *impl = impl_from_IStorageItem( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl->path, value );
}

static HRESULT WINAPI storage_item_get_Attributes( IStorageItem *iface, FileAttributes *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_DateCreated( IStorageItem *iface, DateTime *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_IsOfType( IStorageItem *iface, StorageItemTypes type, boolean *value )
{
    FIXME( "iface %p, type %d, value %p stub!\n", iface, type, value );
    return E_NOTIMPL;
}

static const struct IStorageItemVtbl storage_item_vtbl =
{
    storage_item_QueryInterface,
    storage_item_AddRef,
    storage_item_Release,
    /* IInspectable methods */
    storage_item_GetIids,
    storage_item_GetRuntimeClassName,
    storage_item_GetTrustLevel,
    /* IStorageItem methods */
    storage_item_RenameAsyncOverloadDefaultOptions,
    storage_item_RenameAsync,
    storage_item_DeleteAsyncOverloadDefaultOptions,
    storage_item_DeleteAsync,
    storage_item_GetBasicPropertiesAsync,
    storage_item_get_Name,
    storage_item_get_Path,
    storage_item_get_Attributes,
    storage_item_get_DateCreated,
    storage_item_IsOfType,
};


enum package_string { ID_NAME, ID_PUBLISHER, ID_RESOURCE, ID_PUBLISHER_ID, ID_FULL_NAME, ID_FAMILY_NAME, ID_STRING_COUNT };

struct package_id
{
    IPackageId IPackageId_iface;
    struct weak_reference_source weak_reference_source;
    HSTRING strings[ID_STRING_COUNT];
    PackageVersion version;
    ProcessorArchitecture architecture;
};

struct dependency_state
{
    LONG64 revision;
    LONG ref;
    UINT32 count;
};

struct package
{
    IPackage IPackage_iface;
    struct weak_reference_source weak_reference_source;
    struct package_id *id;
    struct wine_package_data *data;
    const struct wine_package_graph *graph; /* validated snapshot, owned by the process */
    struct wine_package_data **registered_dependencies; /* owned snapshots for a registered lookup */
    struct dependency_state *dependencies;
};

static void dependency_state_release( struct dependency_state *state )
{
    if (state && !InterlockedDecrement( &state->ref )) free( state );
}

static struct package_id *impl_from_IPackageId( IPackageId *iface )
{
    return CONTAINING_RECORD( iface, struct package_id, IPackageId_iface );
}

static HRESULT WINAPI package_id_QueryInterface( IPackageId *iface, REFIID iid, void **out )
{
    struct package_id *impl = impl_from_IPackageId( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IPackageId ))
        *out = &impl->IPackageId_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
        return E_NOINTERFACE;

    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI package_id_AddRef( IPackageId *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IPackageId( iface )->weak_reference_source );
}

static ULONG WINAPI package_id_Release( IPackageId *iface )
{
    struct package_id *impl = impl_from_IPackageId( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );
    unsigned int i;

    if (!ref)
    {
        for (i = 0; i < ARRAY_SIZE(impl->strings); ++i) WindowsDeleteString( impl->strings[i] );
        free( impl );
    }
    return ref;
}

static HRESULT get_iid( REFIID iid, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    **iids = *iid;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI package_id_GetIids( IPackageId *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IPackageId;
    (*iids)[1] = IID_IWeakReferenceSource;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI package_id_GetRuntimeClassName( IPackageId *iface, HSTRING *value )
{
    static const WCHAR name[] = L"Windows.ApplicationModel.PackageId";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, value );
}

static HRESULT WINAPI package_id_GetTrustLevel( IPackageId *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

#define DEFINE_ID_STRING( method, member ) \
static HRESULT WINAPI package_id_get_##method( IPackageId *iface, HSTRING *value ) \
{ \
    if (!value) return E_INVALIDARG; \
    return WindowsDuplicateString( impl_from_IPackageId( iface )->strings[member], value ); \
}

DEFINE_ID_STRING( Name, ID_NAME )
DEFINE_ID_STRING( Publisher, ID_PUBLISHER )
DEFINE_ID_STRING( ResourceId, ID_RESOURCE )
DEFINE_ID_STRING( PublisherId, ID_PUBLISHER_ID )
DEFINE_ID_STRING( FullName, ID_FULL_NAME )
DEFINE_ID_STRING( FamilyName, ID_FAMILY_NAME )
#undef DEFINE_ID_STRING

static HRESULT WINAPI package_id_get_Version( IPackageId *iface, PackageVersion *value )
{
    if (!value) return E_INVALIDARG;
    *value = impl_from_IPackageId( iface )->version;
    return S_OK;
}

static HRESULT WINAPI package_id_get_Architecture( IPackageId *iface, ProcessorArchitecture *value )
{
    if (!value) return E_INVALIDARG;
    *value = impl_from_IPackageId( iface )->architecture;
    return S_OK;
}

static const struct IPackageIdVtbl package_id_vtbl =
{
    package_id_QueryInterface,
    package_id_AddRef,
    package_id_Release,
    package_id_GetIids,
    package_id_GetRuntimeClassName,
    package_id_GetTrustLevel,
    package_id_get_Name,
    package_id_get_Version,
    package_id_get_Architecture,
    package_id_get_ResourceId,
    package_id_get_Publisher,
    package_id_get_PublisherId,
    package_id_get_FullName,
    package_id_get_FamilyName,
};

static struct package *impl_from_IPackage( IPackage *iface )
{
    return CONTAINING_RECORD( iface, struct package, IPackage_iface );
}

static HRESULT WINAPI package_QueryInterface( IPackage *iface, REFIID iid, void **out )
{
    struct package *impl = impl_from_IPackage( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IPackage ))
        *out = &impl->IPackage_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
        return E_NOINTERFACE;

    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI package_AddRef( IPackage *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IPackage( iface )->weak_reference_source );
}

static void package_destroy( struct package *impl )
{
    IPackageId_Release( &impl->id->IPackageId_iface );
    if (impl->registered_dependencies)
        wine_package_release_dependencies( impl->registered_dependencies, impl->dependencies->count );
    dependency_state_release( impl->dependencies );
    HeapFree( GetProcessHeap(), 0, impl->data );
    free( impl );
}

static ULONG WINAPI package_Release( IPackage *iface )
{
    struct package *impl = impl_from_IPackage( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref) package_destroy( impl );
    return ref;
}

static HRESULT WINAPI package_GetIids( IPackage *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IPackage;
    (*iids)[1] = IID_IWeakReferenceSource;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI package_GetRuntimeClassName( IPackage *iface, HSTRING *value )
{
    static const WCHAR name[] = L"Windows.ApplicationModel.Package";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, value );
}

static HRESULT WINAPI package_GetTrustLevel( IPackage *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI package_get_Id( IPackage *iface, IPackageId **out )
{
    struct package *impl = impl_from_IPackage( iface );

    if (!out) return E_INVALIDARG;
    IPackageId_AddRef( (*out = &impl->id->IPackageId_iface) );
    return S_OK;
}

static wine_create_storage_folder *get_storage_folder_constructor(void)
{
    static const WCHAR suffix[] = L"\\windows.storage.dll";
    static void *constructor;
    WCHAR path[MAX_PATH];
    HMODULE storage, owner;
    FARPROC proc;
    void *cached;
    UINT length;

    if ((cached = ReadPointerAcquire( &constructor ))) return (wine_create_storage_folder *)cached;

    length = GetSystemDirectoryW( path, ARRAY_SIZE(path) );
    if (!length || length > ARRAY_SIZE(path) - ARRAY_SIZE(suffix)) return NULL;
    memcpy( path + length, suffix, sizeof(suffix) );

    if (!(storage = LoadLibraryExW( path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 ))) return NULL;
    proc = GetProcAddress( storage, "__wine_create_storage_folder" );
    if (proc && GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const WCHAR *)proc, &owner )
        && owner == storage &&
        GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            (const WCHAR *)proc, &owner ))
    {
        /* Derived file and stream objects can outlive the package and folder. */
        if ((cached = InterlockedCompareExchangePointer( &constructor, proc, NULL ))) proc = cached;
    }
    else proc = NULL;
    FreeLibrary( storage );
    return (wine_create_storage_folder *)proc;
}

static HRESULT WINAPI package_get_InstalledLocation( IPackage *iface, IStorageFolder **out )
{
    struct package *impl = impl_from_IPackage( iface );
    const WCHAR *path = wine_package_string( impl->data, impl->data->path );
    wine_create_storage_folder *create_folder;
    struct storage_folder *folder;
    HSTRING_HEADER header;
    HSTRING string;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if ((create_folder = get_storage_folder_constructor()))
    {
        if (FAILED(hr = WindowsCreateStringReference( path, wcslen( path ), &header, &string ))) return hr;
        return create_folder( string, out );
    }

    if (!(folder = calloc( 1, sizeof(*folder) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = WindowsCreateString( path, wcslen( path ), &folder->path )))
    {
        free( folder );
        return hr;
    }
    folder->IStorageFolder_iface.lpVtbl = &storage_folder_vtbl;
    folder->IStorageItem_iface.lpVtbl = &storage_item_vtbl;
    folder->ref = 1;
    *out = &folder->IStorageFolder_iface;
    return S_OK;
}

static HRESULT packages_dependency_view( struct package *package, IVectorView_Package **out );

static HRESULT WINAPI package_get_IsFramework( IPackage *iface, boolean *value )
{
    if (!value) return E_INVALIDARG;
    *value = wine_package_is_framework( impl_from_IPackage( iface )->data );
    return S_OK;
}

static HRESULT WINAPI package_get_Dependencies( IPackage *iface, IVectorView_Package **value )
{
    return packages_dependency_view( impl_from_IPackage( iface ), value );
}

static const struct IPackageVtbl package_vtbl =
{
    package_QueryInterface,
    package_AddRef,
    package_Release,
    package_GetIids,
    package_GetRuntimeClassName,
    package_GetTrustLevel,
    package_get_Id,
    package_get_InstalledLocation,
    package_get_IsFramework,
    package_get_Dependencies,
};

/* The deployment mutex protects catalog throughout selection. A lookup of
 * this process's head uses the graph already chosen at activation. */
static HRESULT package_init_dependencies( struct package *impl, const struct wine_package_data *data,
                                          const struct wine_package_graph *graph, HKEY catalog )
{
    struct dependency_state *state;
    LONG status;

    if (graph ? graph->count == 1 : !wine_package_has_dependencies( data )) return S_OK;
    if (!(state = calloc( 1, sizeof(*state) ))) return E_OUTOFMEMORY;
    state->ref = 1;
    impl->dependencies = state;
    if (graph)
    {
        impl->graph = graph;
        state->count = graph->count - 1;
    }
    else if ((status = wine_package_resolve_dependencies( catalog, data, &impl->registered_dependencies,
                                                          &state->count )))
        return HRESULT_FROM_WIN32( status );
    return S_OK;
}

/* Transfers the registry snapshot on success. The Id object owns its strings
 * independently, so callers can retain it after releasing the Package. */
static HRESULT package_create( const WCHAR *full_name, struct wine_package_data *data,
                               const struct wine_package_graph *graph, HKEY catalog, IPackage **out )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    const WCHAR *strings[ID_STRING_COUNT];
    struct package_id *id;
    struct package *impl;
    unsigned int i;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!(id = calloc( 1, sizeof(*id) )))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    id->IPackageId_iface.lpVtbl = &package_id_vtbl;
    if (FAILED(hr = weak_reference_source_init( &id->weak_reference_source,
            (IUnknown *)&id->IPackageId_iface )))
    {
        free( id );
        free( impl );
        return hr;
    }
    impl->id = id;
    strings[ID_NAME] = wine_package_string( data, data->name );
    strings[ID_PUBLISHER] = wine_package_string( data, data->publisher );
    strings[ID_RESOURCE] = wine_package_string( data, data->resource_id );
    strings[ID_PUBLISHER_ID] = wine_package_string( data, data->publisher_id );
    strings[ID_FULL_NAME] = full_name;
    swprintf( family, ARRAY_SIZE(family), L"%s_%s", strings[ID_NAME], strings[ID_PUBLISHER_ID] );
    strings[ID_FAMILY_NAME] = family;
    for (i = 0; i < ARRAY_SIZE(strings); ++i)
        if (FAILED(hr = WindowsCreateString( strings[i], wcslen( strings[i] ), &id->strings[i] )))
            goto failed;
    id->version.Major = data->version >> 48;
    id->version.Minor = data->version >> 32;
    id->version.Build = data->version >> 16;
    id->version.Revision = data->version;
    id->architecture = data->architecture;
    impl->IPackage_iface.lpVtbl = &package_vtbl;
    if (FAILED(hr = package_init_dependencies( impl, data, graph, catalog ))) goto failed;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
            (IUnknown *)&impl->IPackage_iface ))) goto failed;
    impl->data = data;
    *out = &impl->IPackage_iface;
    return S_OK;

failed:
    package_destroy( impl );
    return hr;
}

static LONG package_record_full_name( const struct wine_package_data *data, WCHAR *name )
{
    UINT32 length = PACKAGE_FULL_NAME_MAX_LENGTH + 1;
    PACKAGE_ID id;

    wine_package_fill_id( data, &id );
    return PackageFullNameFromId( &id, &length, name );
}

static HRESULT package_from_graph_record( const struct wine_package_data *record,
                                          const struct wine_package_graph *graph, IPackage **out )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    struct wine_package_data *data;
    LONG status;
    HRESULT hr;

    if ((status = package_record_full_name( record, name ))) return HRESULT_FROM_WIN32( status );
    if (!(data = HeapAlloc( GetProcessHeap(), 0, record->size ))) return E_OUTOFMEMORY;
    memcpy( data, record, record->size );
    if (FAILED(hr = package_create( name, data, graph, NULL, out ))) HeapFree( GetProcessHeap(), 0, data );
    return hr;
}

HRESULT WINAPI __wine_get_current_package( IPackage **out )
{
    const struct wine_package_graph *graph = __wine_get_process_package_graph();

    if (!out) return E_POINTER;
    *out = NULL;
    if (!graph) return HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_PACKAGE );
    return package_from_graph_record( wine_package_graph_entry( graph, 0 ), graph, out );
}

struct package_catalog
{
    HANDLE mutex;
    HKEY key;
    const struct wine_package_graph *process_graph;
};

static const struct wine_package_graph *package_graph_for_record( const struct package_catalog *catalog,
                                                                  const struct wine_package_data *data )
{
    const struct wine_package_data *head;

    if (!catalog->process_graph) return NULL;
    head = wine_package_graph_entry( catalog->process_graph, 0 );
    /* Re-registration may keep the identity while changing the location or declarations. */
    if (head->size != data->size || memcmp( head, data, data->size )) return NULL;
    return catalog->process_graph;
}

static void close_package_catalog( struct package_catalog *catalog )
{
    if (catalog->key) RegCloseKey( catalog->key );
    wine_appx_unlock_catalog( catalog->mutex );
}

static HRESULT open_package_catalog( struct package_catalog *catalog )
{
    struct { TOKEN_USER user; BYTE sid[SECURITY_MAX_SID_SIZE]; } caller, process;
    const struct wine_package_graph *graph = __wine_get_process_package_graph();
    WCHAR *sid;
    HKEY user, key;
    DWORD size;
    LONG status;
    HRESULT hr;

    catalog->key = NULL;
    catalog->process_graph = NULL;
    /* Bind the registry path and process-graph comparison to the same caller. */
    if (!GetTokenInformation( GetCurrentThreadEffectiveToken(), TokenUser, &caller, sizeof(caller), &size ) ||
        !ConvertSidToStringSidW( caller.user.User.Sid, &sid )) return HRESULT_FROM_WIN32( GetLastError() );
    if (graph && GetTokenInformation( GetCurrentProcessToken(), TokenUser, &process, sizeof(process), &size ) &&
        EqualSid( caller.user.User.Sid, process.user.User.Sid ))
        catalog->process_graph = graph;

    status = RegOpenKeyExW( HKEY_USERS, sid, 0, KEY_READ, &user );
    LocalFree( sid );
    if (status) return HRESULT_FROM_WIN32( status );

    hr = HRESULT_FROM_WIN32( wine_appx_lock_catalog( &catalog->mutex ) );
    if (SUCCEEDED(hr))
    {
        status = wine_appx_open_catalog_key( user, &key );
        if (!status) catalog->key = key;
        else if (status != ERROR_FILE_NOT_FOUND)
        {
            wine_appx_unlock_catalog( catalog->mutex );
            hr = HRESULT_FROM_WIN32( status );
        }
    }
    RegCloseKey( user );
    return hr;
}

HRESULT package_lookup( HSTRING name, IPackage **out )
{
    const WCHAR *full_name = WindowsGetStringRawBuffer( name, NULL );
    struct wine_package_data *data;
    BOOL embedded;
    UINT32 size = 0;
    struct package_catalog catalog;
    LONG status;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!WindowsGetStringLen( name ) || WindowsGetStringLen( name ) > PACKAGE_FULL_NAME_MAX_LENGTH)
        return E_INVALIDARG;
    if (FAILED(hr = WindowsStringHasEmbeddedNull( name, &embedded ))) return hr;
    if (embedded || PackageIdFromFullName( full_name, 0, &size, NULL ) != ERROR_INSUFFICIENT_BUFFER) return E_INVALIDARG;
    if (FAILED(hr = open_package_catalog( &catalog ))) return hr;
    if (catalog.key)
    {
        status = wine_package_read( catalog.key, full_name, &data );
        if (!status)
        {
            hr = package_create( full_name, data, package_graph_for_record( &catalog, data ), catalog.key, out );
            if (FAILED(hr)) HeapFree( GetProcessHeap(), 0, data );
        }
        else if (status != ERROR_FILE_NOT_FOUND) hr = HRESULT_FROM_WIN32( status );
    }
    close_package_catalog( &catalog );
    return hr;
}

struct packages
{
    IIterable_Package IIterable_Package_iface;
    IVectorView_Package IVectorView_Package_iface;
    LONG ref;
    UINT32 count;
    IPackage **items;
    struct dependency_state *dependencies;
    LONG64 revision;
};

static HRESULT packages_check_revision( const struct packages *impl )
{
    if (impl->dependencies &&
        impl->revision != InterlockedCompareExchange64( &impl->dependencies->revision, 0, 0 ))
        return E_CHANGED_STATE;
    return S_OK;
}

struct package_iterator
{
    IIterator_Package IIterator_Package_iface;
    LONG ref;
    struct packages *packages;
    SRWLOCK lock;
    UINT32 index;
};

static struct packages *impl_from_IIterable_Package( IIterable_Package *iface )
{
    return CONTAINING_RECORD( iface, struct packages, IIterable_Package_iface );
}

static struct package_iterator *impl_from_IIterator_Package( IIterator_Package *iface )
{
    return CONTAINING_RECORD( iface, struct package_iterator, IIterator_Package_iface );
}

static HRESULT WINAPI packages_QueryInterface( IIterable_Package *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IVectorView_Package ) &&
        impl_from_IIterable_Package( iface )->IVectorView_Package_iface.lpVtbl)
        *out = &impl_from_IIterable_Package( iface )->IVectorView_Package_iface;
    else if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
             IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterable_Package )) *out = iface;
    else return E_NOINTERFACE;
    IIterable_Package_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI packages_AddRef( IIterable_Package *iface )
{
    return InterlockedIncrement( &impl_from_IIterable_Package( iface )->ref );
}

static ULONG WINAPI packages_Release( IIterable_Package *iface )
{
    struct packages *impl = impl_from_IIterable_Package( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; ++i) IPackage_Release( impl->items[i] );
        dependency_state_release( impl->dependencies );
        free( impl->items );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI packages_GetIids( IIterable_Package *iface, ULONG *count, IID **iids )
{
    UINT size = impl_from_IIterable_Package( iface )->IVectorView_Package_iface.lpVtbl ? 2 : 1;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( size * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IIterable_Package;
    if (size == 2) (*iids)[1] = IID_IVectorView_Package;
    *count = size;
    return S_OK;
}

static HRESULT WINAPI packages_GetRuntimeClassName( IIterable_Package *iface, HSTRING *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI packages_GetTrustLevel( IIterable_Package *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_Package *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IAgileObject ) && !IsEqualGUID( iid, &IID_IIterator_Package )) return E_NOINTERFACE;
    IIterator_Package_AddRef( (*out = iface) );
    return S_OK;
}

static ULONG WINAPI iterator_AddRef( IIterator_Package *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_Package( iface )->ref );
}

static ULONG WINAPI iterator_Release( IIterator_Package *iface )
{
    struct package_iterator *impl = impl_from_IIterator_Package( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IIterable_Package_Release( &impl->packages->IIterable_Package_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_Package *iface, ULONG *count, IID **iids )
{
    return get_iid( &IID_IIterator_Package, count, iids );
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_Package *iface, HSTRING *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_Package *iface, TrustLevel *value )
{
    if (!value) return E_POINTER;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_Package *iface, IPackage **value )
{
    struct package_iterator *impl = impl_from_IIterator_Package( iface );
    HRESULT hr = S_OK;

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = packages_check_revision( impl->packages ))) return hr;
    AcquireSRWLockShared( &impl->lock );
    if (impl->index == impl->packages->count) hr = E_BOUNDS;
    else IPackage_AddRef( (*value = impl->packages->items[impl->index]) );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_Package *iface, boolean *value )
{
    struct package_iterator *impl = impl_from_IIterator_Package( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = packages_check_revision( impl->packages ))) return hr;
    AcquireSRWLockShared( &impl->lock );
    *value = impl->index < impl->packages->count;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_Package *iface, boolean *value )
{
    struct package_iterator *impl = impl_from_IIterator_Package( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = packages_check_revision( impl->packages ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    if (impl->index < impl->packages->count) ++impl->index;
    *value = impl->index < impl->packages->count;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_Package *iface, UINT32 capacity, IPackage **items, UINT32 *count )
{
    struct package_iterator *impl = impl_from_IIterator_Package( iface );
    UINT32 i;
    HRESULT hr;

    if (!count || (capacity && !items)) return E_POINTER;
    if (FAILED(hr = packages_check_revision( impl->packages ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    *count = min( capacity, impl->packages->count - impl->index );
    for (i = 0; i < *count; ++i)
        IPackage_AddRef( (items[i] = impl->packages->items[impl->index++]) );
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static const struct IIterator_PackageVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static HRESULT WINAPI packages_First( IIterable_Package *iface, IIterator_Package **out )
{
    struct package_iterator *iterator;
    struct packages *impl = impl_from_IIterable_Package( iface );
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = packages_check_revision( impl ))) return hr;
    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_Package_iface.lpVtbl = &iterator_vtbl;
    iterator->ref = 1;
    iterator->packages = impl;
    InitializeSRWLock( &iterator->lock );
    IIterable_Package_AddRef( iface );
    *out = &iterator->IIterator_Package_iface;
    return S_OK;
}

static const struct IIterable_PackageVtbl packages_vtbl =
{
    packages_QueryInterface,
    packages_AddRef,
    packages_Release,
    packages_GetIids,
    packages_GetRuntimeClassName,
    packages_GetTrustLevel,
    packages_First,
};

static struct packages *impl_from_IVectorView_Package( IVectorView_Package *iface )
{
    return CONTAINING_RECORD( iface, struct packages, IVectorView_Package_iface );
}

static HRESULT WINAPI view_QueryInterface( IVectorView_Package *iface, REFIID iid, void **out )
{
    return packages_QueryInterface( &impl_from_IVectorView_Package( iface )->IIterable_Package_iface, iid, out );
}

static ULONG WINAPI view_AddRef( IVectorView_Package *iface )
{
    return packages_AddRef( &impl_from_IVectorView_Package( iface )->IIterable_Package_iface );
}

static ULONG WINAPI view_Release( IVectorView_Package *iface )
{
    return packages_Release( &impl_from_IVectorView_Package( iface )->IIterable_Package_iface );
}

static HRESULT WINAPI view_GetIids( IVectorView_Package *iface, ULONG *count, IID **iids )
{
    return packages_GetIids( &impl_from_IVectorView_Package( iface )->IIterable_Package_iface, count, iids );
}

static HRESULT WINAPI view_GetRuntimeClassName( IVectorView_Package *iface, HSTRING *value )
{
    return packages_GetRuntimeClassName( &impl_from_IVectorView_Package( iface )->IIterable_Package_iface, value );
}

static HRESULT WINAPI view_GetTrustLevel( IVectorView_Package *iface, TrustLevel *value )
{
    return packages_GetTrustLevel( &impl_from_IVectorView_Package( iface )->IIterable_Package_iface, value );
}

static HRESULT WINAPI view_GetAt( IVectorView_Package *iface, UINT32 index, IPackage **value )
{
    struct packages *impl = impl_from_IVectorView_Package( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = packages_check_revision( impl ))) return hr;
    if (index >= impl->count) return E_BOUNDS;
    IPackage_AddRef( (*value = impl->items[index]) );
    return S_OK;
}

static HRESULT WINAPI view_get_Size( IVectorView_Package *iface, UINT32 *value )
{
    struct packages *impl = impl_from_IVectorView_Package( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    if (FAILED(hr = packages_check_revision( impl ))) return hr;
    *value = impl->count;
    return S_OK;
}

static HRESULT WINAPI view_IndexOf( IVectorView_Package *iface, IPackage *value, UINT32 *index, boolean *found )
{
    struct packages *impl = impl_from_IVectorView_Package( iface );
    UINT32 i;
    HRESULT hr;

    if (!index || !found) return E_POINTER;
    if (FAILED(hr = packages_check_revision( impl ))) return hr;
    *index = 0;
    *found = FALSE;
    for (i = 0; i < impl->count; ++i)
        if (impl->items[i] == value)
        {
            *index = i;
            *found = TRUE;
            break;
        }
    return S_OK;
}

static HRESULT WINAPI view_GetMany( IVectorView_Package *iface, UINT32 start, UINT32 capacity,
                                    IPackage **items, UINT32 *count )
{
    struct packages *impl = impl_from_IVectorView_Package( iface );
    UINT32 i;
    HRESULT hr;

    if (!count || (capacity && !items)) return E_POINTER;
    if (FAILED(hr = packages_check_revision( impl ))) return hr;
    /* Match Wine's existing generic vector boundary, including leaving the
     * count/items untouched for an out-of-range starting index. Native Package
     * dependency-view ABI parity is not established by this local choice. */
    if (start >= impl->count) return E_BOUNDS;
    *count = min( capacity, impl->count - start );
    for (i = 0; i < *count; ++i) IPackage_AddRef( (items[i] = impl->items[start + i]) );
    return S_OK;
}

static const struct IVectorView_PackageVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    view_GetAt,
    view_get_Size,
    view_IndexOf,
    view_GetMany,
};

static HRESULT packages_dependency_view( struct package *package, IVectorView_Package **out )
{
    const struct wine_package_graph *graph = package->graph;
    UINT32 count = package->dependencies ? package->dependencies->count : 0;
    struct packages *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IIterable_Package_iface.lpVtbl = &packages_vtbl;
    impl->IVectorView_Package_iface.lpVtbl = &view_vtbl;
    impl->ref = 1;
    if (count && !(impl->items = calloc( count, sizeof(*impl->items) )))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    while (impl->count < count)
    {
        const struct wine_package_data *record = graph ? wine_package_graph_entry( graph, impl->count + 1 )
                                                       : package->registered_dependencies[impl->count];

        if (FAILED(hr = package_from_graph_record( record, NULL, &impl->items[impl->count] )))
        {
            IVectorView_Package_Release( &impl->IVectorView_Package_iface );
            return hr;
        }
        ++impl->count;
    }
    /* Publish only after successful construction. Older views share the
     * revision counter, while returned items keep their own references. */
    if ((impl->dependencies = package->dependencies))
    {
        InterlockedIncrement( &impl->dependencies->ref );
        impl->revision = InterlockedIncrement64( &impl->dependencies->revision );
    }
    *out = &impl->IVectorView_Package_iface;
    return S_OK;
}

HRESULT packages_enumerate( HSTRING name, HSTRING publisher, HSTRING family, IIterable_Package **out )
{
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    WCHAR family_name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    struct wine_package_data *data = NULL;
    SIZE_T capacity = 0, next_capacity;
    struct packages *impl;
    IPackage *package, **items;
    DWORD index, length;
    BOOL embedded;
    struct package_catalog catalog;
    LONG status;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = WindowsStringHasEmbeddedNull( name, &embedded ))) return hr;
    if (embedded) return E_INVALIDARG;
    if (FAILED(hr = WindowsStringHasEmbeddedNull( publisher, &embedded ))) return hr;
    if (embedded) return E_INVALIDARG;
    if (FAILED(hr = WindowsStringHasEmbeddedNull( family, &embedded ))) return hr;
    if (embedded) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IIterable_Package_iface.lpVtbl = &packages_vtbl;
    impl->ref = 1;
    if (FAILED(hr = open_package_catalog( &catalog ))) goto failed;
    for (index = 0; catalog.key; ++index)
    {
        length = ARRAY_SIZE(full_name);
        status = RegEnumValueW( catalog.key, index, full_name, &length, NULL, NULL, NULL, NULL );
        if (status == ERROR_NO_MORE_ITEMS) break;
        if (status)
        {
            hr = HRESULT_FROM_WIN32( status );
            break;
        }
        status = wine_package_read( catalog.key, full_name, &data );
        if (status == ERROR_FILE_NOT_FOUND) continue;
        if (status)
        {
            hr = HRESULT_FROM_WIN32( status );
            break;
        }
        swprintf( family_name, ARRAY_SIZE(family_name), L"%s_%s",
                  wine_package_string( data, data->name ), wine_package_string( data, data->publisher_id ) );
        if ((name && wcscmp( WindowsGetStringRawBuffer( name, NULL ), wine_package_string( data, data->name ) )) ||
            (publisher && wcscmp( WindowsGetStringRawBuffer( publisher, NULL ), wine_package_string( data, data->publisher ) )) ||
            (family && wcscmp( WindowsGetStringRawBuffer( family, NULL ), family_name )))
        {
            HeapFree( GetProcessHeap(), 0, data );
            data = NULL;
            continue;
        }
        if (impl->count == capacity)
        {
            next_capacity = capacity ? capacity * 2 : 8;
            if (next_capacity <= capacity || next_capacity > MAXDWORD ||
                next_capacity > ~(SIZE_T)0 / sizeof(*items) ||
                !(items = realloc( impl->items, next_capacity * sizeof(*items) )))
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            capacity = next_capacity;
            impl->items = items;
        }
        if (FAILED(hr = package_create( full_name, data, package_graph_for_record( &catalog, data ), catalog.key, &package ))) break;
        data = NULL;
        impl->items[impl->count++] = package;
    }
    close_package_catalog( &catalog );
    HeapFree( GetProcessHeap(), 0, data );
    if (FAILED(hr)) goto failed;

    *out = &impl->IIterable_Package_iface;
    return S_OK;
failed:
    IIterable_Package_Release( &impl->IIterable_Package_iface );
    return hr;
}
