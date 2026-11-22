/* WinRT Windows.ApplicationModel.AppInstance implementation
 *
 * Copyright 2026 Parminder Sandhal
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Lesser General Public License for more details.
 */

#include "private.h"

#include <stdlib.h>
#include <string.h>

#include "appmodel.h"
#include "roapi.h"

static const WCHAR app_instance_name[] = L"Windows.ApplicationModel.AppInstance";
static const IID IID_IAppInstance =
    {0x675f2b47, 0xf25f, 0x4532, {0x9f, 0xd6, 0x36, 0x33, 0xe0, 0x63, 0x4d, 0x01}};
static const IID IID_IAppInstanceStatics =
    {0x9d11e77f, 0x9ea6, 0x47af, {0xa6, 0xec, 0x46, 0x78, 0x4c, 0x5b, 0xa2, 0x54}};
static const IID IID_IVector_AppInstance =
    {0x7ff85c5e, 0x7752, 0x5ef0, {0xbf, 0x29, 0x02, 0x06, 0x48, 0xc1, 0x99, 0xe4}};

typedef struct IAppInstance IAppInstance;
typedef struct IAppInstanceStatics IAppInstanceStatics;
typedef struct IAppInstanceVector IAppInstanceVector;

struct IAppInstanceVtbl
{
    HRESULT (WINAPI *QueryInterface)( IAppInstance *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( IAppInstance * );
    ULONG (WINAPI *Release)( IAppInstance * );
    HRESULT (WINAPI *GetIids)( IAppInstance *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( IAppInstance *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( IAppInstance *, TrustLevel * );
    HRESULT (WINAPI *get_Key)( IAppInstance *, HSTRING * );
    HRESULT (WINAPI *get_IsCurrentInstance)( IAppInstance *, boolean * );
    HRESULT (WINAPI *RedirectActivationTo)( IAppInstance * );
};

struct IAppInstance
{
    const struct IAppInstanceVtbl *lpVtbl;
};

struct IAppInstanceStaticsVtbl
{
    HRESULT (WINAPI *QueryInterface)( IAppInstanceStatics *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( IAppInstanceStatics * );
    ULONG (WINAPI *Release)( IAppInstanceStatics * );
    HRESULT (WINAPI *GetIids)( IAppInstanceStatics *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( IAppInstanceStatics *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( IAppInstanceStatics *, TrustLevel * );
    HRESULT (WINAPI *get_RecommendedInstance)( IAppInstanceStatics *, IAppInstance ** );
    HRESULT (WINAPI *GetActivatedEventArgs)( IAppInstanceStatics *, IInspectable ** );
    HRESULT (WINAPI *FindOrRegisterInstanceForKey)( IAppInstanceStatics *, HSTRING, IAppInstance ** );
    HRESULT (WINAPI *Unregister)( IAppInstanceStatics * );
    HRESULT (WINAPI *GetInstances)( IAppInstanceStatics *, IAppInstanceVector ** );
};

struct IAppInstanceStatics
{
    const struct IAppInstanceStaticsVtbl *lpVtbl;
};

struct IAppInstanceVectorVtbl
{
    HRESULT (WINAPI *QueryInterface)( IAppInstanceVector *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( IAppInstanceVector * );
    ULONG (WINAPI *Release)( IAppInstanceVector * );
    HRESULT (WINAPI *GetIids)( IAppInstanceVector *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( IAppInstanceVector *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( IAppInstanceVector *, TrustLevel * );
    HRESULT (WINAPI *GetAt)( IAppInstanceVector *, UINT32, IAppInstance ** );
    HRESULT (WINAPI *get_Size)( IAppInstanceVector *, UINT32 * );
    HRESULT (WINAPI *GetView)( IAppInstanceVector *, void ** );
    HRESULT (WINAPI *IndexOf)( IAppInstanceVector *, IAppInstance *, UINT32 *, boolean * );
    HRESULT (WINAPI *SetAt)( IAppInstanceVector *, UINT32, IAppInstance * );
    HRESULT (WINAPI *InsertAt)( IAppInstanceVector *, UINT32, IAppInstance * );
    HRESULT (WINAPI *RemoveAt)( IAppInstanceVector *, UINT32 );
    HRESULT (WINAPI *Append)( IAppInstanceVector *, IAppInstance * );
    HRESULT (WINAPI *RemoveAtEnd)( IAppInstanceVector * );
    HRESULT (WINAPI *Clear)( IAppInstanceVector * );
    HRESULT (WINAPI *GetMany)( IAppInstanceVector *, UINT32, UINT32, IAppInstance **, UINT32 * );
    HRESULT (WINAPI *ReplaceAll)( IAppInstanceVector *, UINT32, IAppInstance ** );
};

struct IAppInstanceVector
{
    const struct IAppInstanceVectorVtbl *lpVtbl;
};

struct app_instance
{
    IAppInstance IAppInstance_iface;
    LONG ref;
    HSTRING key;
};

struct app_instance_vector
{
    IAppInstanceVector IAppInstanceVector_iface;
    LONG ref;
};

struct app_instance_statics
{
    IActivationFactory IActivationFactory_iface;
    IAppInstanceStatics IAppInstanceStatics_iface;
    LONG ref;
};

static HRESULT package_identity_status(void)
{
    UINT32 length = 0;
    LONG status = GetCurrentPackageFullName( &length, NULL );

    if (status == ERROR_INSUFFICIENT_BUFFER) return S_OK;
    return HRESULT_FROM_WIN32( status );
}

static HRESULT copy_iids( const IID *values, ULONG count, ULONG *iid_count, IID **iids )
{
    if (!iid_count || !iids) return E_INVALIDARG;
    *iid_count = 0;
    *iids = NULL;
    if (!(*iids = CoTaskMemAlloc( count * sizeof(**iids) ))) return E_OUTOFMEMORY;
    memcpy( *iids, values, count * sizeof(**iids) );
    *iid_count = count;
    return S_OK;
}

static HRESULT runtime_class_name( HSTRING *value )
{
    if (!value) return E_INVALIDARG;
    return WindowsCreateString( app_instance_name, ARRAY_SIZE(app_instance_name) - 1, value );
}

static struct app_instance *impl_from_IAppInstance( IAppInstance *iface )
{
    return CONTAINING_RECORD( iface, struct app_instance, IAppInstance_iface );
}

static HRESULT WINAPI instance_QueryInterface( IAppInstance *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppInstance ))
        *out = iface;
    if (!*out) return E_NOINTERFACE;
    iface->lpVtbl->AddRef( iface );
    return S_OK;
}

static ULONG WINAPI instance_AddRef( IAppInstance *iface )
{
    return InterlockedIncrement( &impl_from_IAppInstance(iface)->ref );
}

static ULONG WINAPI instance_Release( IAppInstance *iface )
{
    struct app_instance *impl = impl_from_IAppInstance( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->key );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI instance_GetIids( IAppInstance *iface, ULONG *count, IID **iids )
{
    static const IID values[] =
    {
        {0x675f2b47, 0xf25f, 0x4532, {0x9f, 0xd6, 0x36, 0x33, 0xe0, 0x63, 0x4d, 0x01}},
        {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}},
    };
    return copy_iids( values, ARRAY_SIZE(values), count, iids );
}

static HRESULT WINAPI instance_GetRuntimeClassName( IAppInstance *iface, HSTRING *value )
{
    return runtime_class_name( value );
}

static HRESULT WINAPI instance_GetTrustLevel( IAppInstance *iface, TrustLevel *value )
{
    if (!value) return E_INVALIDARG;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI instance_get_Key( IAppInstance *iface, HSTRING *value )
{
    if (!value) return E_INVALIDARG;
    return WindowsDuplicateString( impl_from_IAppInstance(iface)->key, value );
}

static HRESULT WINAPI instance_get_IsCurrentInstance( IAppInstance *iface, boolean *value )
{
    if (!value) return E_INVALIDARG;
    *value = TRUE;
    return S_OK;
}

static HRESULT WINAPI instance_RedirectActivationTo( IAppInstance *iface )
{
    return S_OK;
}

static const struct IAppInstanceVtbl instance_vtbl =
{
    instance_QueryInterface,
    instance_AddRef,
    instance_Release,
    instance_GetIids,
    instance_GetRuntimeClassName,
    instance_GetTrustLevel,
    instance_get_Key,
    instance_get_IsCurrentInstance,
    instance_RedirectActivationTo,
};

static HRESULT app_instance_create( HSTRING key, IAppInstance **out )
{
    struct app_instance *impl;
    HSTRING copy;
    HRESULT hr;

    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (!key) hr = WindowsCreateString( L"", 0, &copy );
    else hr = WindowsDuplicateString( key, &copy );
    if (FAILED(hr)) return hr;
    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        WindowsDeleteString( copy );
        return E_OUTOFMEMORY;
    }
    impl->IAppInstance_iface.lpVtbl = &instance_vtbl;
    impl->ref = 1;
    impl->key = copy;
    *out = &impl->IAppInstance_iface;
    return S_OK;
}

static struct app_instance_vector *impl_from_IAppInstanceVector( IAppInstanceVector *iface )
{
    return CONTAINING_RECORD( iface, struct app_instance_vector, IAppInstanceVector_iface );
}

static HRESULT WINAPI vector_QueryInterface( IAppInstanceVector *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVector_AppInstance ))
        *out = iface;
    if (!*out) return E_NOINTERFACE;
    iface->lpVtbl->AddRef( iface );
    return S_OK;
}

static ULONG WINAPI vector_AddRef( IAppInstanceVector *iface )
{
    return InterlockedIncrement( &impl_from_IAppInstanceVector(iface)->ref );
}

static ULONG WINAPI vector_Release( IAppInstanceVector *iface )
{
    struct app_instance_vector *impl = impl_from_IAppInstanceVector( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI vector_GetIids( IAppInstanceVector *iface, ULONG *count, IID **iids )
{
    return copy_iids( &IID_IVector_AppInstance, 1, count, iids );
}

static HRESULT WINAPI vector_GetRuntimeClassName( IAppInstanceVector *iface, HSTRING *value )
{
    if (!value) return E_INVALIDARG;
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI vector_GetTrustLevel( IAppInstanceVector *iface, TrustLevel *value )
{
    if (!value) return E_INVALIDARG;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI vector_GetAt( IAppInstanceVector *iface, UINT32 index, IAppInstance **value )
{
    if (!value) return E_INVALIDARG;
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI vector_get_Size( IAppInstanceVector *iface, UINT32 *value )
{
    if (!value) return E_INVALIDARG;
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI vector_GetView( IAppInstanceVector *iface, void **value )
{
    if (!value) return E_INVALIDARG;
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_IndexOf( IAppInstanceVector *iface, IAppInstance *value, UINT32 *index, boolean *found )
{
    if (!index || !found) return E_INVALIDARG;
    *index = 0;
    *found = FALSE;
    return S_OK;
}

static HRESULT WINAPI vector_SetAt( IAppInstanceVector *iface, UINT32 index, IAppInstance *value )
{
    return E_BOUNDS;
}

static HRESULT WINAPI vector_InsertAt( IAppInstanceVector *iface, UINT32 index, IAppInstance *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_RemoveAt( IAppInstanceVector *iface, UINT32 index )
{
    return E_BOUNDS;
}

static HRESULT WINAPI vector_Append( IAppInstanceVector *iface, IAppInstance *value )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_RemoveAtEnd( IAppInstanceVector *iface )
{
    return E_BOUNDS;
}

static HRESULT WINAPI vector_Clear( IAppInstanceVector *iface )
{
    return S_OK;
}

static HRESULT WINAPI vector_GetMany( IAppInstanceVector *iface, UINT32 start, UINT32 capacity,
                                      IAppInstance **values, UINT32 *count )
{
    if (!count || (capacity && !values)) return E_INVALIDARG;
    *count = 0;
    return start ? E_BOUNDS : S_OK;
}

static HRESULT WINAPI vector_ReplaceAll( IAppInstanceVector *iface, UINT32 count, IAppInstance **values )
{
    return count ? E_NOTIMPL : S_OK;
}

static const struct IAppInstanceVectorVtbl vector_vtbl =
{
    vector_QueryInterface,
    vector_AddRef,
    vector_Release,
    vector_GetIids,
    vector_GetRuntimeClassName,
    vector_GetTrustLevel,
    vector_GetAt,
    vector_get_Size,
    vector_GetView,
    vector_IndexOf,
    vector_SetAt,
    vector_InsertAt,
    vector_RemoveAt,
    vector_Append,
    vector_RemoveAtEnd,
    vector_Clear,
    vector_GetMany,
    vector_ReplaceAll,
};

static struct app_instance_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct app_instance_statics, IActivationFactory_iface );
}

static struct app_instance_statics *impl_from_IAppInstanceStatics( IAppInstanceStatics *iface )
{
    return CONTAINING_RECORD( iface, struct app_instance_statics, IAppInstanceStatics_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct app_instance_statics *impl = impl_from_IActivationFactory( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstanceStatics ))
        *out = &impl->IAppInstanceStatics_iface;
    if (!*out) return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory(iface)->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory(iface)->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    static const IID values[] =
    {
        {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}},
        {0x9d11e77f, 0x9ea6, 0x47af, {0xa6, 0xec, 0x46, 0x78, 0x4c, 0x5b, 0xa2, 0x54}},
    };
    return copy_iids( values, ARRAY_SIZE(values), count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *value )
{
    return runtime_class_name( value );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *value )
{
    if (!value) return E_INVALIDARG;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **value )
{
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = package_identity_status())) return hr;
    return app_instance_create( NULL, (IAppInstance **)value );
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

static HRESULT WINAPI statics_QueryInterface( IAppInstanceStatics *iface, REFIID iid, void **out )
{
    struct app_instance_statics *impl = impl_from_IAppInstanceStatics( iface );
    return factory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI statics_AddRef( IAppInstanceStatics *iface )
{
    return InterlockedIncrement( &impl_from_IAppInstanceStatics(iface)->ref );
}

static ULONG WINAPI statics_Release( IAppInstanceStatics *iface )
{
    return InterlockedDecrement( &impl_from_IAppInstanceStatics(iface)->ref );
}

static HRESULT WINAPI statics_GetIids( IAppInstanceStatics *iface, ULONG *count, IID **iids )
{
    return factory_GetIids( &impl_from_IAppInstanceStatics(iface)->IActivationFactory_iface, count, iids );
}

static HRESULT WINAPI statics_GetRuntimeClassName( IAppInstanceStatics *iface, HSTRING *value )
{
    return runtime_class_name( value );
}

static HRESULT WINAPI statics_GetTrustLevel( IAppInstanceStatics *iface, TrustLevel *value )
{
    if (!value) return E_INVALIDARG;
    *value = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI statics_get_RecommendedInstance( IAppInstanceStatics *iface, IAppInstance **value )
{
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = package_identity_status())) return hr;
    return app_instance_create( NULL, value );
}

static HRESULT WINAPI statics_GetActivatedEventArgs( IAppInstanceStatics *iface, IInspectable **value )
{
    if (!value) return E_INVALIDARG;
    *value = NULL;
    return package_identity_status();
}

static HRESULT WINAPI statics_FindOrRegisterInstanceForKey( IAppInstanceStatics *iface, HSTRING key,
                                                            IAppInstance **value )
{
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = package_identity_status())) return hr;
    return app_instance_create( key, value );
}

static HRESULT WINAPI statics_Unregister( IAppInstanceStatics *iface )
{
    return package_identity_status();
}

static HRESULT WINAPI statics_GetInstances( IAppInstanceStatics *iface, IAppInstanceVector **value )
{
    struct app_instance_vector *impl;
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = package_identity_status())) return hr;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppInstanceVector_iface.lpVtbl = &vector_vtbl;
    impl->ref = 1;
    *value = &impl->IAppInstanceVector_iface;
    return S_OK;
}

static const struct IAppInstanceStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_get_RecommendedInstance,
    statics_GetActivatedEventArgs,
    statics_FindOrRegisterInstanceForKey,
    statics_Unregister,
    statics_GetInstances,
};

static struct app_instance_statics app_instance_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *app_instance_factory = &app_instance_statics.IActivationFactory_iface;
