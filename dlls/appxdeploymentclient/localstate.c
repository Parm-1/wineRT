/* Wine package local state directories
 *
 * Copyright (C) 2026 the Wine project authors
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
#include <stdarg.h>
#include <wchar.h>

#include "localstate.h"

#include "ntstatus.h"
#include "winbase.h"
#include "winnls.h"
#include "winternl.h"
#include "winreg.h"
#include "wine/appmodel.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

static const WCHAR volatile_environment[] = L"Volatile Environment";
#define PROFILE_PATH_MAX_CHARS (USHRT_MAX / sizeof(WCHAR))

/* Read the actual stored value. RegGetValueW would repair a missing
 * terminator, hiding invalid profile data from the deployment caller. */
static LONG read_profile_string( HKEY user, const WCHAR *subkey, const WCHAR *name, WCHAR **out, DWORD *type )
{
    WCHAR *value = NULL;
    DWORD size = 0, capacity;
    LONG status;
    HKEY key;

    *out = NULL;
    if ((status = RegOpenKeyExW( user, subkey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key ))) return status;
    if ((status = RegQueryValueExW( key, name, NULL, type, NULL, &size ))) goto done;
    if (size < sizeof(WCHAR) || size % sizeof(WCHAR) || size > USHRT_MAX ||
        (*type != REG_SZ && *type != REG_EXPAND_SZ))
    {
        status = ERROR_INVALID_DATA;
        goto done;
    }
    capacity = size;
    if (!(value = malloc( capacity )))
    {
        status = ERROR_OUTOFMEMORY;
        goto done;
    }
    if ((status = RegQueryValueExW( key, name, NULL, type, (BYTE *)value, &size ))) goto done;
    if (size < sizeof(WCHAR) || size % sizeof(WCHAR) || size > capacity ||
        (*type != REG_SZ && *type != REG_EXPAND_SZ) || value[size / sizeof(WCHAR) - 1] ||
        wmemchr( value, 0, size / sizeof(WCHAR) - 1 ))
    {
        status = ERROR_INVALID_DATA;
        goto done;
    }
    *out = value;

done:
    if (status) free( value );
    RegCloseKey( key );
    return status;
}

static BOOL environment_name_is( const WCHAR *name, const WCHAR *expected )
{
    return CompareStringOrdinal( name, -1, expected, -1, TRUE ) == CSTR_EQUAL;
}

static LONG read_profile_variable( HKEY user, const WCHAR *name, WCHAR **out, DWORD *type )
{
    WCHAR directory[MAX_PATH];
    BOOL system_drive = environment_name_is( name, L"SystemDrive" );
    UINT length;
    LONG status;

    *out = NULL;
    /* System paths come from the process's Windows directory, never
     * from a mutable environment block or a predefined registry hive. */
    if (system_drive || environment_name_is( name, L"SystemRoot" ) || environment_name_is( name, L"windir" ))
    {
        if (!(length = GetWindowsDirectoryW( directory, ARRAY_SIZE(directory) ))) return GetLastError();
        if (length >= ARRAY_SIZE(directory)) return ERROR_FILENAME_EXCED_RANGE;
        if (system_drive)
        {
            if (length < 3 || directory[1] != ':' || directory[2] != '\\') return ERROR_INVALID_DATA;
            directory[2] = 0;
        }
        *type = REG_SZ;
        return (*out = wcsdup( directory )) ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;
    }
    status = read_profile_string( user, volatile_environment, name, out, type );
    if (environment_name_is( name, L"USERPROFILE" ))
    {
        /* Wineboot records this absolute path for the loaded SID hive. */
        if (!status && (*type != REG_SZ || !wine_package_valid_path( *out )))
        {
            free( *out );
            *out = NULL;
            status = ERROR_INVALID_DATA;
        }
        return status;
    }
    if (status == ERROR_FILE_NOT_FOUND) status = read_profile_string( user, L"Environment", name, out, type );
    return status == ERROR_FILE_NOT_FOUND ? ERROR_ENVVAR_NOT_FOUND : status;
}

struct profile_path
{
    WCHAR *text;
    size_t length, capacity;
};

static LONG append_profile_text( struct profile_path *path, const WCHAR *text, size_t length )
{
    size_t needed;
    WCHAR *buffer;

    if (length >= PROFILE_PATH_MAX_CHARS - path->length) return ERROR_FILENAME_EXCED_RANGE;
    needed = path->length + length + 1;
    if (needed > path->capacity)
    {
        size_t capacity = max( needed, min( PROFILE_PATH_MAX_CHARS, max( 64, path->capacity * 2 ) ) );
        if (!(buffer = realloc( path->text, capacity * sizeof(WCHAR) ))) return ERROR_OUTOFMEMORY;
        path->text = buffer;
        path->capacity = capacity;
    }
    memcpy( path->text + path->length, text, length * sizeof(WCHAR) );
    path->length += length;
    path->text[path->length] = 0;
    return ERROR_SUCCESS;
}

static LONG expand_profile_text( HKEY user, const WCHAR *text, struct profile_path *path, unsigned int *budget )
{
    const WCHAR *start, *close;
    WCHAR *name, *value;
    DWORD type;
    size_t length;
    LONG status;

    while ((start = wcschr( text, '%' )))
    {
        if ((status = append_profile_text( path, text, start - text ))) return status;
        if (!(close = wcschr( start + 1, '%' )) || close == start + 1) return ERROR_INVALID_DATA;
        if (!*budget) return ERROR_INVALID_DATA;
        --*budget;
        length = close - start - 1;
        if (!(name = malloc( (length + 1) * sizeof(WCHAR) ))) return ERROR_OUTOFMEMORY;
        memcpy( name, start + 1, length * sizeof(WCHAR) );
        name[length] = 0;
        status = read_profile_variable( user, name, &value, &type );
        free( name );
        if (status) return status;
        if (type == REG_EXPAND_SZ) status = expand_profile_text( user, value, path, budget );
        else status = append_profile_text( path, value, wcslen( value ) );
        free( value );
        if (status) return status;
        text = close + 1;
    }
    return append_profile_text( path, text, wcslen( text ) );
}

HRESULT package_local_state_get_profile( HKEY user, WCHAR **out )
{
    static const WCHAR shell_folders[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders";
    static const WCHAR default_path[] = L"%USERPROFILE%\\AppData\\Local";
    struct profile_path expanded = {0};
    unsigned int budget = 32;
    WCHAR *value, *path;
    DWORD type;
    LONG status;

    *out = NULL;
    status = read_profile_string( user, shell_folders, L"Local AppData", &value, &type );
    if (status && status != ERROR_FILE_NOT_FOUND) return HRESULT_FROM_WIN32( status );
    if (status == ERROR_FILE_NOT_FOUND || type == REG_EXPAND_SZ)
    {
        status = expand_profile_text( user, value ? value : default_path, &expanded, &budget );
        path = expanded.text;
        free( value );
    }
    else path = value;
    if (!status && !wine_package_valid_path( path )) status = ERROR_INVALID_DATA;
    if (status) free( path );
    else *out = path;
    return HRESULT_FROM_WIN32( status );
}

BOOL package_local_state_family( const PACKAGE_ID *id, WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1] )
{
    size_t length;

    if (!id->name || !id->publisherId ||
        !wine_package_valid_string( id->name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
        !wine_package_valid_publisher_id( id->publisherId ))
        return FALSE;
    length = wcslen( id->name );
    memcpy( family, id->name, length * sizeof(WCHAR) );
    family[length++] = '_';
    memcpy( family + length, id->publisherId, (PACKAGE_PUBLISHERID_MAX_LENGTH + 1) * sizeof(WCHAR) );
    return TRUE;
}

/* Wine exposes the resolved host name of the retained directory. Use that
 * to detect overlap even when the DOS paths use different drive mappings. */
static NTSTATUS get_directory_host_path( HANDLE directory, char **path )
{
    WINE_FILE_UNIX_NAME_INFORMATION name, *info;
    IO_STATUS_BLOCK io;
    ULONG size;
    NTSTATUS status;

    *path = NULL;
    status = NtQueryInformationFile( directory, &io, &name, sizeof(name), WineFileUnixNameInformation );
    if (status != STATUS_BUFFER_OVERFLOW) return status ? status : STATUS_DATA_ERROR;
    if (!name.Length || name.Length > USHRT_MAX) return STATUS_NAME_TOO_LONG;
    size = sizeof(*info) + name.Length;
    if (!(info = malloc( size + 1 ))) return STATUS_NO_MEMORY;
    status = NtQueryInformationFile( directory, &io, info, size, WineFileUnixNameInformation );
    if (!status)
    {
        if (io.Information != size || info->Length != name.Length || info->Name[0] != '/' ||
            memchr( info->Name, 0, info->Length ))
            status = STATUS_DATA_ERROR;
        else
        {
            memmove( info, info->Name, info->Length );
            ((char *)info)[name.Length] = 0;
            *path = (char *)info;
        }
    }
    if (status) free( info );
    return status;
}

static BOOL contains_path( const char *directory, const char *path )
{
    size_t length = strlen( directory );

    return !strncmp( directory, path, length ) && (length == 1 || !path[length] || path[length] == '/');
}

static NTSTATUS check_directory_overlap( HANDLE directory, const char *install, BOOL leaf )
{
    char *path;
    NTSTATUS status;

    if ((status = get_directory_host_path( directory, &path ))) return status;
    if (contains_path( install, path ) || (leaf && contains_path( path, install )))
        status = STATUS_INVALID_PARAMETER;
    free( path );
    return status;
}

static NTSTATUS check_directory_attributes( ULONG attributes )
{
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) return STATUS_REPARSE_POINT_ENCOUNTERED;
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) return STATUS_NOT_A_DIRECTORY;
    return STATUS_SUCCESS;
}

static NTSTATUS open_directory( const WCHAR *path, const WCHAR *component, HANDLE parent, ULONG disposition,
                                HANDLE *directory, BOOL *created )
{
    const ACCESS_MASK access = FILE_READ_ATTRIBUTES | FILE_TRAVERSE;
    const ULONG sharing = FILE_SHARE_READ | FILE_SHARE_WRITE;
    const ULONG options = FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT;
    FILE_ATTRIBUTE_TAG_INFORMATION tag;
    FILE_BASIC_INFORMATION basic;
    UNICODE_STRING absolute, relative;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    /* The pathname query is also needed for stable host symlinks, which
     * Wine can follow even on a FILE_OPEN_REPARSE_POINT handle open. */
    if (!RtlDosPathNameToNtPathName_U( path, &absolute, NULL, NULL )) return STATUS_OBJECT_PATH_INVALID;
    InitializeObjectAttributes( &attr, &absolute, OBJ_CASE_INSENSITIVE, NULL, NULL );
    status = NtQueryAttributesFile( &attr, &basic );
    if (!status) status = check_directory_attributes( basic.FileAttributes );
    if (parent)
    {
        RtlInitUnicodeString( &relative, component );
        InitializeObjectAttributes( &attr, &relative, OBJ_CASE_INSENSITIVE, parent, NULL );
    }
    if (!status)
        status = NtOpenFile( directory, access, &attr, &io, sharing, options );
    else if (disposition != FILE_OPEN && parent &&
             (status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_NO_SUCH_FILE))
    {
        /* Only deployment creates exclusively and needs DELETE for rollback.
         * Concurrent callers may open the same cache directory. */
        status = NtCreateFile( directory, access | (disposition == FILE_CREATE ? DELETE : 0),
                               &attr, &io, NULL, 0, sharing, disposition, options, NULL, 0 );
        *created = !status && disposition == FILE_CREATE;
    }
    RtlFreeUnicodeString( &absolute );
    if (!status)
    {
        status = NtQueryInformationFile( *directory, &io, &tag, sizeof(tag), FileAttributeTagInformation );
        if (!status) status = check_directory_attributes( tag.FileAttributes );
        if (status && !*created)
        {
            NtClose( *directory );
            *directory = NULL;
        }
    }
    return status;
}

void package_local_state_close( struct package_local_state *state, BOOL rollback )
{
    FILE_DISPOSITION_INFORMATION disposition = {TRUE};
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    unsigned int i = ARRAY_SIZE(state->directories);

    while (i--)
    {
        if (!state->directories[i]) continue;
        if (rollback && (state->created & (1u << i)))
        {
            status = NtSetInformationFile( state->directories[i], &io, &disposition, sizeof(disposition),
                                           FileDispositionInformation );
            if (status) WARN( "Could not roll back package state directory, status %#lx.\n", status );
        }
        NtClose( state->directories[i] );
    }
    free( state->path );
}

HRESULT package_local_state_create_folders( struct package_local_state *state, HANDLE install )
{
    static const WCHAR *const folders[] = {L"LocalState", L"RoamingState"};
    WCHAR *leaf = wcsrchr( state->path, '\\' ) + 1;
    char *install_path;
    unsigned int i;
    NTSTATUS status;

    if ((status = get_directory_host_path( install, &install_path )))
        return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );

    /* An existing LocalState has already been opened and checked. */
    for (i = !state->leaf_pending; i < ARRAY_SIZE(folders); ++i)
    {
        BOOL created = FALSE;

        wcscpy( leaf, folders[i] );
        status = open_directory( state->path, folders[i], state->directories[2], FILE_CREATE,
                                 &state->directories[3 + i], &created );
        if (created) state->created |= 1u << (3 + i);
        if (status || (status = check_directory_overlap( state->directories[3 + i], install_path, TRUE ))) break;
    }
    wcscpy( leaf, L"LocalState" );
    free( install_path );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

static HRESULT open_package_folder( const WCHAR *profile, const WCHAR *family, HANDLE install,
                                    BOOL cache, struct package_local_state *state )
{
    const WCHAR *components[] = {L"Packages", family, cache ? L"LocalCache" : L"LocalState"};
    size_t length, count;
    char *install_path = NULL;
    BOOL created = FALSE;
    unsigned int i;
    NTSTATUS status;

    if (!profile || !wine_package_valid_path( profile )) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    length = wcslen( profile );
    while (length > 3 && profile[length - 1] == '\\') --length;
    /* Registration also needs room for the longer RoamingState sibling. */
    count = length + wcslen( family ) + ARRAY_SIZE(L"\\Packages\\\\") +
            wcslen( install ? L"RoamingState" : components[2] ) - (profile[length - 1] == '\\');
    /* The count includes the NUL. DOS-to-NT conversion may reserve another
     * four characters each for the NT and UNC prefixes in a USHORT capacity. */
    if (count > PROFILE_PATH_MAX_CHARS - 8) return HRESULT_FROM_WIN32( ERROR_FILENAME_EXCED_RANGE );
    if (!(state->path = malloc( count * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( state->path, profile, length * sizeof(WCHAR) );
    state->path[length] = 0;

    if (install && (status = get_directory_host_path( install, &install_path ))) goto done;
    if ((status = open_directory( state->path, NULL, NULL, FILE_OPEN, &state->directories[0], &created ))) goto done;
    for (i = 0; i < ARRAY_SIZE(components); ++i)
    {
        ULONG disposition = FILE_OPEN;

        /* Do not add the next component under the loose installation. */
        if (install_path && (status = check_directory_overlap( state->directories[i], install_path, FALSE )))
            goto done;
        if (state->path[length - 1] != '\\') state->path[length++] = '\\';
        wcscpy( state->path + length, components[i] );
        length += wcslen( components[i] );
        created = FALSE;
        if (install && i < ARRAY_SIZE(components) - 1) disposition = FILE_CREATE;
        if (cache && i == ARRAY_SIZE(components) - 1) disposition = FILE_OPEN_IF;
        status = open_directory( state->path, components[i], state->directories[i], disposition,
                                 &state->directories[i + 1], &created );
        if (created) state->created |= 1u << (i + 1);
        if (install && i == ARRAY_SIZE(components) - 1 &&
            (status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_NO_SUCH_FILE))
        {
            state->leaf_pending = TRUE;
            status = STATUS_SUCCESS;
            goto done;
        }
        if (status) goto done;
    }
    if (install_path) status = check_directory_overlap( state->directories[i], install_path, TRUE );

done:
    free( install_path );
    return HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
}

HRESULT package_local_state_open( const WCHAR *profile, const WCHAR *family, HANDLE install,
                                  struct package_local_state *state )
{
    return open_package_folder( profile, family, install, FALSE, state );
}

HRESULT package_local_cache_open( const WCHAR *profile, const WCHAR *family, struct package_local_state *state )
{
    return open_package_folder( profile, family, NULL, TRUE, state );
}
