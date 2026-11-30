/* WinRT Windows.Management.Deployment Implementation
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

#ifndef __WINE_WINDOWS_MANAGEMENT_DEPLOYMENT_PRIVATE_H
#define __WINE_WINDOWS_MANAGEMENT_DEPLOYMENT_PRIVATE_H

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "activation.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Management_Deployment
#define WIDL_using_Windows_ApplicationModel
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_System
#include "windows.management.deployment.h"

extern IActivationFactory *package_manager_factory;

struct _FILE_OBJECTID_BUFFER;
extern HRESULT query_package_file_id( HANDLE file, struct _FILE_OBJECTID_BUFFER *id );

struct wine_package_data;
struct wine_package_target_family
{
    WCHAR *name;
    UINT64 minimum_version;
    UINT64 maximum_tested;
};
struct wine_package_applicability
{
    struct wine_package_target_family *families;
    UINT32 family_count;
    BOOL framework;
};
extern void package_applicability_clear( struct wine_package_applicability *applicability );
extern HRESULT package_registration_acl( const struct wine_package_data *data, BOOL add, PACL original,
                                         PACL *replacement, BOOL *changed );
enum package_file_acl
{
    PACKAGE_FILE_ACL_OBSERVE,
    PACKAGE_FILE_ACL_RETAIN,
    PACKAGE_FILE_ACL_ADD,
    PACKAGE_FILE_ACL_REMOVE,
};

struct package_local_state;
extern HRESULT execute_package_file_plan( HKEY user, const struct wine_package_data *data, HANDLE directory,
                                          enum package_file_acl action, const void *catalog, UINT32 catalog_size,
                                          struct package_local_state *local_state, BOOL *submitted );
struct package_file_edit
{
    const struct wine_package_data *data;
    HANDLE directory;
    enum package_file_acl action;
    const void *catalog;
    UINT32 catalog_size;
};

/* The caller retains the inputs and supplies comparisons in strictly
 * increasing case-insensitive registry value-name order. */
extern HRESULT execute_package_file_batch( HKEY user, const struct package_file_edit *edits, unsigned int count );
extern HRESULT recover_package_files( HKEY user );
extern HRESULT register_loose_package_receipt( HKEY user, const struct wine_package_data *data, HANDLE directory );
extern HRESULT register_loose_package_receipt_locked( HKEY user, const struct wine_package_data *data, HANDLE directory );
extern HRESULT remove_loose_package_generation( HKEY user, const WCHAR *name, UINT64 generation );
extern HRESULT remove_loose_package_receipt( HKEY user, const void *receipt, UINT32 size,
                                             const struct wine_package_data *acl_data, HANDLE directory );

#define PACKAGE_INSTALL_ROOT L"C:\\Program Files\\WindowsApps"

struct package_install_plan;
struct wine_appx_registry_result;
extern HRESULT create_package_install_plan( const struct wine_package_data *data, HANDLE directory,
                                           struct package_install_plan **out );
extern void release_package_install_plan( struct package_install_plan *plan );
extern HRESULT submit_package_install( HKEY user, unsigned int operation, HANDLE target, HANDLE staging,
                                      const struct package_install_plan *plan, const void *catalog,
                                      UINT32 catalog_size, struct wine_appx_registry_result *result );
extern HRESULT submit_package_stage_move( HKEY user, unsigned int operation, HANDLE target, HANDLE staging,
                                          LONGLONG file_id, const BYTE *nonce, const void *catalog,
                                          UINT32 catalog_size, unsigned int *movement );
extern HRESULT submit_package_remove( HKEY user, unsigned int operation, HANDLE target, HANDLE staging,
                                      const BYTE *nonce, const void *catalog, UINT32 catalog_size,
                                      unsigned int *ownership );
/* The caller retains the stream. The path is the intended package directory. */
extern HRESULT package_manifest_read_stream( IStream *stream, const WCHAR *path, WCHAR **full_name,
                                             struct wine_package_data **data, HRESULT *extended_error );
extern HRESULT package_manifest_read_deployment_stream( IStream *stream, WCHAR **full_name,
        struct wine_package_data **data, struct wine_package_applicability *applicability,
        HRESULT *extended_error );
extern HRESULT package_manifest_read( const WCHAR *filename, WCHAR **full_name, struct wine_package_data **data,
                                      HRESULT *extended_error );
extern HRESULT package_manifest_read_loose_extensions( const WCHAR *filename, WCHAR **full_name,
                                                       struct wine_package_data **data, HRESULT *extended_error );
extern HRESULT package_manifest_read_registration( const WCHAR *filename, WCHAR **full_name,
        struct wine_package_data **data, HANDLE *directory, HANDLE *file, HRESULT *extended_error );
enum deployment_kind
{
    DEPLOYMENT_ADD,
    DEPLOYMENT_REGISTER,
    DEPLOYMENT_REMOVE,
};

extern HRESULT deployment_operation_create( const WCHAR *path, enum deployment_kind kind, unsigned int options,
        IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **out );
extern HRESULT package_lookup( HSTRING full_name, IPackage **out );
extern HRESULT packages_enumerate( HSTRING name, HSTRING publisher, HSTRING family, IIterable_Package **out );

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

#endif
