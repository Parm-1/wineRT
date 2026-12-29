/* WinRT Windows.Storage Implementation
 *
 * Copyright (C) 2025 Mohamad Al-Jaf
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

#ifndef __WINE_WINDOWS_STORAGE_PRIVATE_H
#define __WINE_WINDOWS_STORAGE_PRIVATE_H

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "activation.h"

#include "wine/debug.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Storage_FileProperties
#include "windows.storage.h"
#include "windows.storage.streams.h"
#include "robuffer.h"
#include "async_private.h"
#include "weakref.h"

HRESULT async_operation_buffer_uint32_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
        IAsyncOperationWithProgress_IBuffer_UINT32 **out );
HRESULT async_operation_uint32_uint32_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
        IAsyncOperationWithProgress_UINT32_UINT32 **out );

HRESULT async_operation_basic_properties_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
        IAsyncOperation_BasicProperties **out );
HRESULT async_operation_storage_folder_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
        IAsyncOperation_StorageFolder **out );
HRESULT async_operation_storage_file_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
        IAsyncOperation_StorageFile **out );
typedef HRESULT (*picker_commit_callback)( const PROPVARIANT *selection, PROPVARIANT *file );
HRESULT async_operation_picker_create( IUnknown *param, async_operation_callback callback, HANDLE cancel,
        picker_commit_callback commit, IAsyncOperation_StorageFile **out );
struct picker_dialog_request;
HRESULT picker_operation_create( const struct picker_dialog_request *request, IAsyncOperation_StorageFile **out );
HRESULT async_operation_input_stream_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
        IAsyncOperation_IInputStream **out );
HRESULT async_operation_file_read_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
        IAsyncOperationWithProgress_IBuffer_UINT32 **out );

HRESULT async_operation_buffer_create( IUnknown *invoker, async_operation_callback callback,
        TP_CALLBACK_ENVIRON *environment, HANDLE cancel_event, IAsyncOperation_IBuffer **out );
HRESULT async_operation_hstring_create( IUnknown *invoker, async_operation_callback callback,
        TP_CALLBACK_ENVIRON *environment, HANDLE cancel_event, IAsyncOperation_HSTRING **out );
HRESULT storage_utf8_to_hstring( const BYTE *data, UINT32 count, HSTRING *value );
HRESULT storage_utf16_to_hstring( const BYTE *data, UINT32 count, UnicodeEncoding encoding, HSTRING *value );

HRESULT storage_check_thread_token(void);
BOOL storage_is_absolute_path( const WCHAR *path, UINT32 len );
HRESULT storage_file_numbered_path( HSTRING path, UINT32 number, HSTRING *out );
HRESULT storage_file_create( HSTRING path, IStorageFile **out );
HRESULT storage_file_create_with_disposition( HSTRING path, DWORD disposition, IStorageFile **out );
HRESULT storage_file_open_for_write( IStorageFile *file, HANDLE *out );
HRESULT async_write_action_create( IUnknown *param, async_operation_callback callback, IAsyncAction **out );
HRESULT storage_file_create_from_package( HANDLE root, HSTRING path, UINT32 relative_offset, IStorageFile **out );
HRESULT storage_file_open_package_path( HANDLE root, const WCHAR *path, DWORD access, HANDLE *out );
HRESULT storage_file_get_from_application_uri( IUriRuntimeClass *uri, IAsyncOperation_StorageFile **out );
HRESULT file_input_stream_create( HANDLE file, IInputStream **out );
HRESULT storage_buffer_create( UINT32 capacity, IBuffer **out );
HRESULT storage_buffer_from_bytes( const BYTE *data, UINT32 length, IBuffer **out );

extern IActivationFactory *storage_folder_activation_factory;
extern IActivationFactory *storage_file_activation_factory;
extern IActivationFactory *file_save_picker_activation_factory;
extern IActivationFactory *file_io_activation_factory;
extern IActivationFactory *random_access_stream_reference_factory;
extern IActivationFactory *memory_stream_activation_factory;
extern IActivationFactory *data_reader_activation_factory;

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )             \
    static inline impl_type *impl_from( iface_type *iface )                                        \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                      \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_Release( (IInspectable *)(expr) );                                     \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );                    \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );             \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );                  \
    }
#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )
#define DEFINE_IINSPECTABLE_OUTER( pfx, iface_type, impl_type, outer_iface )                       \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, impl->outer_iface )

#define DEFINE_ASYNC_PARAMS( type )                                                                \
    static struct type *type##_from_IUnknown( IUnknown *iface )                                    \
    {                                                                                              \
        return CONTAINING_RECORD( iface, struct type, IUnknown_iface );                            \
    }                                                                                              \
    static HRESULT WINAPI type##_QueryInterface( IUnknown *iface, REFIID iid, void **out )         \
    {                                                                                              \
        if (IsEqualIID( iid, &IID_IUnknown ))                                                      \
        {                                                                                          \
            IUnknown_AddRef( iface );                                                              \
            *out = iface;                                                                          \
            return S_OK;                                                                           \
        }                                                                                          \
        *out = NULL;                                                                               \
        return E_NOINTERFACE;                                                                      \
    }                                                                                              \
    static ULONG WINAPI type##_AddRef( IUnknown *iface )                                           \
    {                                                                                              \
        struct type *object = type##_from_IUnknown( iface );                                       \
        return InterlockedIncrement( &object->ref );                                               \
    }                                                                                              \
    static ULONG WINAPI type##_Release( IUnknown *iface )                                          \
    {                                                                                              \
        struct type *object = type##_from_IUnknown( iface );                                       \
        ULONG ref = InterlockedDecrement( &object->ref );                                          \
        if (!ref) type##_##destroy( object );                                                      \
        return ref;                                                                                \
    }                                                                                              \
    static const IUnknownVtbl type##_vtbl =                                                        \
    {                                                                                              \
        type##_QueryInterface,                                                                     \
        type##_AddRef,                                                                             \
        type##_Release,                                                                            \
    };                                                                                             \
    static struct type *type##_alloc(void)                                                         \
    {                                                                                              \
        struct type *object;                                                                       \
        if (!(object = calloc( 1, sizeof(*object) ))) return NULL;                                 \
        object->IUnknown_iface.lpVtbl = &type##_vtbl;                                              \
        object->ref = 1;                                                                           \
        return object;                                                                             \
    }

#endif
