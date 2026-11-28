/*
 * Windows.Storage package file URI resolution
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

#include <limits.h>

#include "private.h"
#include "appmodel.h"
#include "winternl.h"

#undef FileAttributes /* WinRT enum collides with FILE_ATTRIBUTE_TAG_INFO. */

struct package_lookup
{
    IUnknown IUnknown_iface;
    LONG ref;
    WCHAR authority[PACKAGE_NAME_MAX_LENGTH + 1];
    WCHAR *path;
    WCHAR *languages;
};

static void package_lookup_destroy( struct package_lookup *lookup )
{
    free( lookup->path );
    free( lookup->languages );
    free( lookup );
}

DEFINE_ASYNC_PARAMS( package_lookup )

static int hex_value( WCHAR ch )
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    ch |= 0x20;
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

static BOOL valid_package_name_char( WCHAR ch )
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
           (ch >= '0' && ch <= '9') || ch == '.' || ch == '-';
}

static BOOL valid_path_component( const WCHAR *begin, const WCHAR *end )
{
    const WCHAR *ptr;

    if (begin == end || end - begin > 255 || end[-1] == '.' || end[-1] == ' ') return FALSE;
    for (ptr = begin; ptr < end; ++ptr)
    {
        if (*ptr < 0x20 || wcschr( L"\\/:*?\"<>|", *ptr )) return FALSE;
        if (*ptr >= 0xdc00 && *ptr <= 0xdfff) return FALSE;
        if (*ptr >= 0xd800 && *ptr <= 0xdbff && (++ptr == end || *ptr < 0xdc00 || *ptr > 0xdfff))
            return FALSE;
    }
    return TRUE;
}

/* Only raw slashes delimit components. Decode UTF-8 escapes once inside each component. */
static HRESULT decode_uri_path( const WCHAR *src, const WCHAR *end, WCHAR **out )
{
    WCHAR *path, *dst, *component, *limit;
    BYTE *bytes = NULL;
    HRESULT hr = E_INVALIDARG;

    if (src == end || end - src > (USHRT_MAX / sizeof(WCHAR))) return E_INVALIDARG;
    if (!(path = malloc( (end - src + 1) * sizeof(*path) ))) return E_OUTOFMEMORY;
    limit = path + (end - src);
    dst = component = path;
    while (src < end)
    {
        if (*src == '/')
        {
            if (!valid_path_component( component, dst )) goto failed;
            *dst++ = '\\';
            component = dst;
            ++src;
        }
        else if (*src == '%')
        {
            int count = 0, len;

            if (!bytes && !(bytes = malloc( (end - src) / 3 + 1 )))
            {
                hr = E_OUTOFMEMORY;
                goto failed;
            }
            while (src < end && *src == '%')
            {
                int hi, lo;

                if (end - src < 3 || (hi = hex_value( src[1] )) < 0 || (lo = hex_value( src[2] )) < 0)
                    goto failed;
                bytes[count++] = (hi << 4) | lo;
                src += 3;
            }
            if (!(len = MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, count,
                                            dst, limit - dst ))) goto failed;
            dst += len;
        }
        else *dst++ = *src++;
    }
    if (!valid_path_component( component, dst )) goto failed;
    *dst = 0;
    free( bytes );
    *out = path;
    return S_OK;

failed:
    free( bytes );
    free( path );
    return hr;
}

static HRESULT parse_application_uri( HSTRING raw, struct package_lookup *lookup )
{
    const WCHAR *uri, *authority, *path, *ptr, *end;
    UINT32 len;

    uri = WindowsGetStringRawBuffer( raw, &len );
    if (wcslen( uri ) != len) return E_INVALIDARG;
    if (!wcsnicmp( uri, L"ms-appdata:", 11 )) return E_NOTIMPL;
    if (wcsnicmp( uri, L"ms-appx://", 10 )) return E_INVALIDARG;

    authority = uri + 10;
    path = wcspbrk( authority, L"/?#" );
    if (!path || *path != '/' || path - authority > PACKAGE_NAME_MAX_LENGTH) return E_INVALIDARG;
    for (ptr = authority; ptr < path; ++ptr)
        if (!valid_package_name_char( *ptr )) return E_INVALIDARG;
    memcpy( lookup->authority, authority, (path - authority) * sizeof(WCHAR) );
    lookup->authority[path - authority] = 0;

    if (!(end = wcspbrk( ++path, L"?#" ))) end = uri + len;
    return decode_uri_path( path, end, &lookup->path );
}

static HRESULT check_package_handle( HANDLE handle, BOOL directory )
{
    FILE_ATTRIBUTE_TAG_INFO info;

    if (GetFileType( handle ) != FILE_TYPE_DISK) return E_INVALIDARG;
    if (!GetFileInformationByHandleEx( handle, FileAttributeTagInfo, &info, sizeof(info) ))
        return HRESULT_FROM_WIN32( GetLastError() );
    if (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return HRESULT_FROM_WIN32( ERROR_CANT_ACCESS_FILE );
    if (!!(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory) return E_INVALIDARG;
    return S_OK;
}

HRESULT storage_file_open_package_path( HANDLE root, const WCHAR *path, DWORD access, HANDLE *out )
{
    HANDLE parent = root, handle = NULL;
    const WCHAR *end, *component;
    HRESULT hr;

    *out = NULL;
    for (component = path; ; component = end + 1)
    {
        OBJECT_ATTRIBUTES attrs;
        IO_STATUS_BLOCK io;
        UNICODE_STRING name;
        ULONG options = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT;
        SIZE_T length;
        NTSTATUS status;

        end = wcschr( component, '\\' );
        length = end ? end - component : wcslen( component );
        name.Buffer = (WCHAR *)component;
        name.Length = name.MaximumLength = length * sizeof(WCHAR);
        InitializeObjectAttributes( &attrs, &name, OBJ_CASE_INSENSITIVE, parent, NULL );
        options |= end ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE;
        status = NtOpenFile( &handle, SYNCHRONIZE | FILE_READ_ATTRIBUTES | (end ? FILE_TRAVERSE : access),
                             &attrs, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, options );

        if (parent != root) CloseHandle( parent );
        if (status)
        {
            DWORD error = RtlNtStatusToDosError( status );

            if (error == ERROR_PATH_NOT_FOUND) error = ERROR_FILE_NOT_FOUND;
            return HRESULT_FROM_WIN32( error );
        }
        if (FAILED(hr = check_package_handle( handle, !!end )))
        {
            CloseHandle( handle );
            return hr;
        }
        if (!end)
        {
            *out = handle;
            return S_OK;
        }
        parent = handle;
    }
}

static HRESULT get_package_path( const WCHAR *authority, WCHAR **out )
{
    UINT32 size = 0, count, i;
    PACKAGE_INFO *entries;
    LONG error;
    HRESULT hr;

    error = GetCurrentPackageInfo( PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT, &size, NULL, &count );
    if (error == APPMODEL_ERROR_NO_PACKAGE || !error) return E_INVALIDARG;
    if (error != ERROR_INSUFFICIENT_BUFFER) return HRESULT_FROM_WIN32( error );
    if (!(entries = malloc( size ))) return E_OUTOFMEMORY;
    error = GetCurrentPackageInfo( PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT, &size, (BYTE *)entries, &count );
    if (error) hr = HRESULT_FROM_WIN32( error );
    else
    {
        /* With both filters the running package is the first entry. */
        hr = HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND );
        for (i = 0; i < count; ++i)
            if (!*authority || CompareStringOrdinal( authority, -1, entries[i].packageId.name, -1, TRUE ) == CSTR_EQUAL)
            {
                hr = (*out = wcsdup( entries[i].path )) ? S_OK : E_OUTOFMEMORY;
                break;
            }
    }
    free( entries );
    return hr;
}

static HRESULT create_package_file( HANDLE root, const WCHAR *package_path, const WCHAR *relative_path,
                                    IStorageFile **out )
{
    SIZE_T package_length = wcslen( package_path ), relative_length = wcslen( relative_path );
    UINT32 offset;
    HSTRING_BUFFER buffer;
    WCHAR *path;
    HSTRING string;
    HRESULT hr;

    if (package_length + relative_length >= UINT_MAX - 1) return E_OUTOFMEMORY;
    offset = package_length + (package_length && package_path[package_length - 1] != '\\');
    if (FAILED(hr = WindowsPreallocateStringBuffer( offset + relative_length, &path, &buffer ))) return hr;
    memcpy( path, package_path, package_length * sizeof(WCHAR) );
    if (offset != package_length) path[package_length] = '\\';
    memcpy( path + offset, relative_path, relative_length * sizeof(WCHAR) );
    if (SUCCEEDED(hr = WindowsPromoteStringBuffer( buffer, &string )))
    {
        hr = storage_file_create_from_package( root, string, offset, out );
        WindowsDeleteString( string );
    }
    else WindowsDeleteStringBuffer( buffer );
    return hr;
}

static HRESULT try_language_qualified_file( HANDLE root, const WCHAR *package_path, const WCHAR *relative_path,
                                            const WCHAR *languages, IStorageFile **out )
{
    static const WCHAR suffix[] = L".language-";
    const WCHAR *name = wcsrchr( relative_path, '\\' ), *extension, *language;
    SIZE_T prefix_length, extension_length;
    HRESULT hr = HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND );
    WCHAR *qualified;

    if (!languages) return hr;
    name = name ? name + 1 : relative_path;
    if (!(extension = wcsrchr( name, '.' ))) extension = name + wcslen( name );
    prefix_length = extension - relative_path;
    extension_length = wcslen( extension );
    /* Full resource negotiation needs PRI and qualifier support. For now only try exactly
     * language-qualified filenames, in the caller's preferred UI-language order. */
    for (language = languages; *language; language += wcslen( language ) + 1)
    {
        SIZE_T len = wcslen( language );
        SIZE_T qualifier_offset = prefix_length + ARRAY_SIZE(suffix) - 1;
        SIZE_T total = qualifier_offset + len + extension_length;

        if (total - (name - relative_path) > 255) continue;
        if (!(qualified = malloc( (total + 1) * sizeof(*qualified) ))) return E_OUTOFMEMORY;
        memcpy( qualified, relative_path, prefix_length * sizeof(*qualified) );
        memcpy( qualified + prefix_length, suffix, sizeof(suffix) - sizeof(WCHAR) );
        memcpy( qualified + qualifier_offset, language, len * sizeof(*qualified) );
        memcpy( qualified + qualifier_offset + len, extension, (extension_length + 1) * sizeof(*qualified) );
        hr = create_package_file( root, package_path, qualified, out );
        free( qualified );
        if (hr != HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND )) break;
    }
    return hr;
}

static HRESULT package_lookup_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct package_lookup *lookup = package_lookup_from_IUnknown( param );
    WCHAR *package_path = NULL;
    IStorageFile *file;
    HANDLE root;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;
    if (FAILED(hr = get_package_path( lookup->authority, &package_path ))) return hr;
    root = CreateFileW( package_path, FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL );
    if (root == INVALID_HANDLE_VALUE)
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( package_path );
        return hr;
    }
    if (SUCCEEDED(hr = check_package_handle( root, TRUE )))
    {
        hr = create_package_file( root, package_path, lookup->path, &file );
        if (hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ))
            hr = try_language_qualified_file( root, package_path, lookup->path, lookup->languages, &file );
    }
    free( package_path );
    if (FAILED(hr))
    {
        CloseHandle( root );
        return hr;
    }
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)file;
    return S_OK;
}

HRESULT storage_file_get_from_application_uri( IUriRuntimeClass *uri, IAsyncOperation_StorageFile **out )
{
    struct package_lookup *lookup;
    ULONG count, size = 0;
    HSTRING raw = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!uri) return E_INVALIDARG;
    if (FAILED(hr = storage_check_thread_token())) return hr;
    if (!(lookup = package_lookup_alloc())) return E_OUTOFMEMORY;
    if (SUCCEEDED(hr = IUriRuntimeClass_get_RawUri( uri, &raw )))
        hr = parse_application_uri( raw, lookup );
    WindowsDeleteString( raw );
    if (SUCCEEDED(hr))
    {
        /* Capture the initiating thread's preferences before dispatch. */
        if (GetThreadPreferredUILanguages( MUI_LANGUAGE_NAME, &count, NULL, &size ) && size)
        {
            if (!(lookup->languages = malloc( size * sizeof(*lookup->languages) ))) hr = E_OUTOFMEMORY;
            else if (!GetThreadPreferredUILanguages( MUI_LANGUAGE_NAME, &count, lookup->languages, &size ))
            {
                free( lookup->languages );
                lookup->languages = NULL;
            }
        }
        /* The URI getter may have changed the caller's impersonation state. */
        if (SUCCEEDED(hr)) hr = storage_check_thread_token();
        if (SUCCEEDED(hr)) hr = async_operation_storage_file_create( NULL, &lookup->IUnknown_iface,
                                                                      package_lookup_callback, out );
    }
    IUnknown_Release( &lookup->IUnknown_iface );
    return hr;
}
