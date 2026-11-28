/*
 * Setupapi install routines
 *
 * Copyright 2002 Alexandre Julliard for CodeWeavers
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

#include <stdarg.h>
#include <stdbool.h>

#define COBJMACROS

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winternl.h"
#include "winerror.h"
#include "wingdi.h"
#include "winuser.h"
#include "winnls.h"
#include "winsvc.h"
#include "shlobj.h"
#include "shlwapi.h"
#include "objidl.h"
#include "objbase.h"
#include "setupapi.h"
#include "setupapi_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(setupapi);

/* info passed to callback functions dealing with files */
struct files_callback_info
{
    HSPFILEQ queue;
    PCWSTR   src_root;
    UINT     copy_flags;
    HINF     layout;
    BOOL     checked;
};

/* info passed to callback functions dealing with the registry */
struct registry_callback_info
{
    HKEY default_root;
    BOOL delete;
};

/* info passed to callback functions dealing with registering dlls */
struct register_dll_info
{
    PSP_FILE_CALLBACK_W callback;
    PVOID               callback_context;
    BOOL                unregister;
    int                 modules_size;
    int                 modules_count;
    HMODULE            *modules;
};

/* info passed to callback functions dealing with installing a section */
struct install_section_callback_info
{
    HWND                hwnd;
    PSP_FILE_CALLBACK_W callback;
    PVOID               callback_context;
};

typedef BOOL (*iterate_fields_func)( HINF hinf, PCWSTR field, void *arg );


/***********************************************************************
 *            get_field_string
 *
 * Retrieve the contents of a field, dynamically growing the buffer if necessary.
 */
static WCHAR *get_field_string( INFCONTEXT *context, DWORD index, WCHAR *buffer,
                                WCHAR *static_buffer, DWORD *size )
{
    DWORD required;

    if (SetupGetStringFieldW( context, index, buffer, *size, &required )) return buffer;
    if (GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        /* now grow the buffer */
        if (buffer != static_buffer) free( buffer );
        if (!(buffer = malloc( required * sizeof(WCHAR) ))) return NULL;
        *size = required;
        if (SetupGetStringFieldW( context, index, buffer, *size, &required )) return buffer;
    }
    if (buffer != static_buffer) free( buffer );
    return NULL;
}


/***********************************************************************
 *            dup_section_line_field
 *
 * Retrieve the contents of a field in a newly-allocated buffer.
 */
static WCHAR *dup_section_line_field( HINF hinf, const WCHAR *section, const WCHAR *line, DWORD index )
{
    INFCONTEXT context;
    DWORD size;
    WCHAR *buffer;

    if (!SetupFindFirstLineW( hinf, section, line, &context )) return NULL;
    if (!SetupGetStringFieldW( &context, index, NULL, 0, &size )) return NULL;
    if (!(buffer = malloc( size * sizeof(WCHAR) ))) return NULL;
    if (!SetupGetStringFieldW( &context, index, buffer, size, NULL )) buffer[0] = 0;
    return buffer;
}

static void get_inf_src_path( HINF hinf, WCHAR *path )
{
    const WCHAR *inf_path = PARSER_get_inf_filename( hinf );
    WCHAR pnf_path[MAX_PATH];
    FILE *pnf;

    wcscpy( pnf_path, inf_path );
    PathRemoveExtensionW( pnf_path );
    PathAddExtensionW( pnf_path, L".pnf" );
    if ((pnf = _wfopen( pnf_path, L"r" )))
    {
        if (fgetws( path, MAX_PATH, pnf ) && !wcscmp( path, PNF_HEADER ))
        {
            fgetws( path, MAX_PATH, pnf );
            TRACE("using original source path %s\n", debugstr_w(path));
            fclose( pnf );
            return;
        }
        fclose( pnf );
    }
    wcscpy( path, inf_path );
}

/***********************************************************************
 *            copy_files_callback
 *
 * Called once for each CopyFiles entry in a given section.
 */
static BOOL copy_files_callback( HINF hinf, PCWSTR field, void *arg )
{
    INFCONTEXT context;
    struct files_callback_info *info = arg;
    WCHAR src_root[MAX_PATH], *p;
    BOOL ret;

    if (!info->src_root)
    {
        const WCHAR *build_dir = _wgetenv( L"WINEBUILDDIR" );
        const WCHAR *data_dir = _wgetenv( L"WINEDATADIR" );

        if ((build_dir || data_dir) && SetupFindFirstLineW( hinf, L"WineSourceDirs", field, &context ))
        {
            lstrcpyW( src_root, build_dir ? build_dir : data_dir );
            src_root[1] = '\\';  /* change \??\ to \\?\ */
            p = src_root + lstrlenW(src_root);
            *p++ = '\\';
            if (!build_dir || !SetupGetStringFieldW( &context, 2, p, MAX_PATH - (p - src_root), NULL ))
            {
                if (!SetupGetStringFieldW( &context, 1, p, MAX_PATH - (p - src_root), NULL )) p[-1] = 0;
            }
        }
        else
        {
            get_inf_src_path( hinf, src_root );
            if ((p = wcsrchr( src_root, '\\' ))) *p = 0;
        }
    }

    if (field[0] == '@')  /* special case: copy single file */
        ret = SetupQueueDefaultCopyW( info->queue, info->layout ? info->layout : hinf,
                info->src_root ? info->src_root : src_root, field+1, field+1, info->copy_flags );
    else
        ret = SetupQueueCopySectionW( info->queue, info->src_root ? info->src_root : src_root,
                info->layout ? info->layout : hinf, hinf, field, info->copy_flags );
    return ret || !info->checked;
}


/***********************************************************************
 *            delete_files_callback
 *
 * Called once for each DelFiles entry in a given section.
 */
static BOOL delete_files_callback( HINF hinf, PCWSTR field, void *arg )
{
    struct files_callback_info *info = arg;
    return SetupQueueDeleteSectionW( info->queue, hinf, 0, field ) || !info->checked;
}


/***********************************************************************
 *            rename_files_callback
 *
 * Called once for each RenFiles entry in a given section.
 */
static BOOL rename_files_callback( HINF hinf, PCWSTR field, void *arg )
{
    struct files_callback_info *info = arg;
    return SetupQueueRenameSectionW( info->queue, hinf, 0, field ) || !info->checked;
}


/***********************************************************************
 *            get_root_key
 *
 * Retrieve the registry root key from its name.
 */
static HKEY get_root_key( const WCHAR *name, HKEY def_root )
{
    if (!wcsicmp( name, L"HKCR" )) return HKEY_CLASSES_ROOT;
    if (!wcsicmp( name, L"HKCU" )) return HKEY_CURRENT_USER;
    if (!wcsicmp( name, L"HKLM" )) return HKEY_LOCAL_MACHINE;
    if (!wcsicmp( name, L"HKU" )) return HKEY_USERS;
    if (!wcsicmp( name, L"HKR" )) return def_root;
    return 0;
}


/***********************************************************************
 *            append_multi_sz_value
 *
 * Append a multisz string to a multisz registry value.
 */
static bool append_multi_sz_value( HKEY hkey, const WCHAR *value, const WCHAR *strings,
                                   DWORD str_size )
{
    DWORD size, type, total;
    WCHAR *buffer, *p;
    LONG ret;

    if ((ret = RegQueryValueExW( hkey, value, NULL, &type, NULL, &size )))
    {
        if (ret != ERROR_FILE_NOT_FOUND)
        {
            ERR( "failed to query value %s, error %lu\n", debugstr_w(value), ret );
            SetLastError( ret );
            return false;
        }

        if ((ret = RegSetValueExW( hkey, value, 0, REG_MULTI_SZ, (BYTE *)strings, str_size * sizeof(WCHAR) )))
        {
            ERR( "failed to set value %s, error %lu\n", debugstr_w(value), ret );
            SetLastError( ret );
            return false;
        }

        return true;
    }

    if (type != REG_MULTI_SZ)
    {
        WARN( "value %s exists but has wrong type %#lx\n", debugstr_w(value), type );
        SetLastError( ERROR_INVALID_DATA );
        return false;
    }

    if (!(buffer = malloc( size + str_size * sizeof(WCHAR) ))) return false;
    if (RegQueryValueExW( hkey, value, NULL, NULL, (BYTE *)buffer, &size ))
    {
        free( buffer );
        return false;
    }

    /* compare each string against all the existing ones */
    total = size;
    while (*strings)
    {
        int len = lstrlenW(strings) + 1;

        for (p = buffer; *p; p += lstrlenW(p) + 1)
            if (!wcsicmp( p, strings )) break;

        if (!*p)  /* not found, need to append it */
        {
            memcpy( p, strings, len * sizeof(WCHAR) );
            p[len] = 0;
            total += len * sizeof(WCHAR);
        }
        strings += len;
    }
    if (total != size)
    {
        TRACE( "setting value %s to %s\n", debugstr_w(value), debugstr_w(buffer) );
        RegSetValueExW( hkey, value, 0, REG_MULTI_SZ, (BYTE *)buffer, total );
    }

    free( buffer );
    return true;
}


/***********************************************************************
 *            delete_multi_sz_value
 *
 * Remove a string from a multisz registry value.
 */
static void delete_multi_sz_value( HKEY hkey, const WCHAR *value, const WCHAR *string )
{
    DWORD size, type;
    WCHAR *buffer, *src, *dst;

    if (RegQueryValueExW( hkey, value, NULL, &type, NULL, &size )) return;
    if (type != REG_MULTI_SZ) return;
    /* allocate double the size, one for value before and one for after */
    if (!(buffer = malloc( size * 2 ))) return;
    if (RegQueryValueExW( hkey, value, NULL, NULL, (BYTE *)buffer, &size )) goto done;
    src = buffer;
    dst = buffer + size;
    while (*src)
    {
        int len = lstrlenW(src) + 1;
        if (wcsicmp( src, string ))
        {
            memcpy( dst, src, len * sizeof(WCHAR) );
            dst += len;
        }
        src += len;
    }
    *dst++ = 0;
    if (dst != buffer + 2*size)  /* did we remove something? */
    {
        TRACE( "setting value %s to %s\n", debugstr_w(value), debugstr_w(buffer + size) );
        RegSetValueExW( hkey, value, 0, REG_MULTI_SZ,
                        (BYTE *)(buffer + size), dst - (buffer + size) );
    }
 done:
    free( buffer );
}


/***********************************************************************
 *            do_reg_operation
 *
 * Perform an add/delete registry operation depending on the flags.
 */
static BOOL do_reg_operation( HKEY hkey, const WCHAR *value, INFCONTEXT *context, INT flags )
{
    DWORD type, size;

    if (flags & (FLG_ADDREG_DELREG_BIT | FLG_ADDREG_DELVAL))  /* deletion */
    {
        if (*value && !(flags & FLG_DELREG_KEYONLY_COMMON))
        {
            if ((flags & FLG_DELREG_MULTI_SZ_DELSTRING) == FLG_DELREG_MULTI_SZ_DELSTRING)
            {
                WCHAR *str;

                if (!SetupGetStringFieldW( context, 5, NULL, 0, &size ) || !size) return TRUE;
                if (!(str = malloc( size * sizeof(WCHAR) ))) return FALSE;
                SetupGetStringFieldW( context, 5, str, size, NULL );
                delete_multi_sz_value( hkey, value, str );
                free( str );
            }
            else RegDeleteValueW( hkey, value );
        }
        else
        {
            RegDeleteTreeW( hkey, NULL );
            NtDeleteKey( hkey );
        }
        return TRUE;
    }

    if (flags & (FLG_ADDREG_KEYONLY|FLG_ADDREG_KEYONLY_COMMON)) return TRUE;

    if (flags & (FLG_ADDREG_NOCLOBBER|FLG_ADDREG_OVERWRITEONLY))
    {
        BOOL exists = !RegQueryValueExW( hkey, value, NULL, NULL, NULL, NULL );
        if (exists && (flags & FLG_ADDREG_NOCLOBBER)) return TRUE;
        if (!exists && (flags & FLG_ADDREG_OVERWRITEONLY)) return TRUE;
    }

    switch(flags & FLG_ADDREG_TYPE_MASK)
    {
    case FLG_ADDREG_TYPE_SZ:        type = REG_SZ; break;
    case FLG_ADDREG_TYPE_MULTI_SZ:  type = REG_MULTI_SZ; break;
    case FLG_ADDREG_TYPE_EXPAND_SZ: type = REG_EXPAND_SZ; break;
    case FLG_ADDREG_TYPE_BINARY:    type = REG_BINARY; break;
    case FLG_ADDREG_TYPE_DWORD:     type = REG_DWORD; break;
    case FLG_ADDREG_TYPE_NONE:      type = REG_NONE; break;
    default:                        type = flags >> 16; break;
    }

    if (!(flags & FLG_ADDREG_BINVALUETYPE) ||
        (type == REG_DWORD && SetupGetFieldCount(context) == 5))
    {
        WCHAR *str = NULL;

        if (type == REG_MULTI_SZ)
        {
            if (!SetupGetMultiSzFieldW( context, 5, NULL, 0, &size )) size = 0;
            if (size)
            {
                if (!(str = malloc( size * sizeof(WCHAR) ))) return FALSE;
                SetupGetMultiSzFieldW( context, 5, str, size, NULL );
            }
            if (flags & FLG_ADDREG_APPEND)
            {
                if (!str) return TRUE;
                if (!append_multi_sz_value( hkey, value, str, size ))
                {
                    free( str );
                    return FALSE;
                }
                free( str );
                return TRUE;
            }
            /* else fall through to normal string handling */
        }
        else
        {
            if (!SetupGetStringFieldW( context, 5, NULL, 0, &size )) size = 0;
            if (size)
            {
                if (!(str = malloc( size * sizeof(WCHAR) ))) return FALSE;
                SetupGetStringFieldW( context, 5, str, size, NULL );
                if (type == REG_LINK) size--;  /* no terminating null for symlinks */
            }
        }

        if (type == REG_DWORD)
        {
            DWORD dw = str ? wcstoul( str, NULL, 0 ) : 0;
            TRACE( "setting dword %s to %lx\n", debugstr_w(value), dw );
            RegSetValueExW( hkey, value, 0, type, (BYTE *)&dw, sizeof(dw) );
        }
        else
        {
            TRACE( "setting value %s to %s\n", debugstr_w(value), debugstr_w(str) );
            if (str) RegSetValueExW( hkey, value, 0, type, (BYTE *)str, size * sizeof(WCHAR) );
            else RegSetValueExW( hkey, value, 0, type, (const BYTE *)L"", sizeof(WCHAR) );
        }
        free( str );
        return TRUE;
    }
    else  /* get the binary data */
    {
        BYTE *data = NULL;

        if (!SetupGetBinaryField( context, 5, NULL, 0, &size )) size = 0;
        if (size)
        {
            if (!(data = malloc( size ))) return FALSE;
            TRACE( "setting binary data %s len %ld\n", debugstr_w(value), size );
            SetupGetBinaryField( context, 5, data, size, NULL );
        }
        RegSetValueExW( hkey, value, 0, type, data, size );
        free( data );
        return TRUE;
    }
}


/***********************************************************************
 *            registry_callback
 *
 * Called once for each AddReg and DelReg entry in a given section.
 */
static BOOL registry_callback( HINF hinf, PCWSTR field, void *arg )
{
    struct registry_callback_info *info = arg;
    INFCONTEXT context;
    HKEY root_key, hkey;

    BOOL ok = SetupFindFirstLineW( hinf, field, NULL, &context );

    for (; ok; ok = SetupFindNextLine( &context, &context ))
    {
        DWORD options = 0;
        WCHAR buffer[MAX_INF_STRING_LENGTH];
        INT flags;

        /* get root */
        if (!SetupGetStringFieldW( &context, 1, buffer, ARRAY_SIZE( buffer ), NULL ))
            continue;
        if (!(root_key = get_root_key( buffer, info->default_root )))
            continue;

        /* get key */
        if (!SetupGetStringFieldW( &context, 2, buffer, ARRAY_SIZE( buffer ), NULL ))
            *buffer = 0;

        /* get flags */
        if (!SetupGetIntField( &context, 4, &flags )) flags = 0;

        if (!info->delete)
        {
            if (flags & FLG_ADDREG_DELREG_BIT) continue;  /* ignore this entry */
        }
        else
        {
            if (!flags) flags = FLG_ADDREG_DELREG_BIT;
            else if (!(flags & FLG_ADDREG_DELREG_BIT)) continue;  /* ignore this entry */
        }
        /* Wine extension: magic support for symlinks */
        if (flags >> 16 == REG_LINK) options = REG_OPTION_OPEN_LINK | REG_OPTION_CREATE_LINK;

        if (info->delete || (flags & FLG_ADDREG_OVERWRITEONLY))
        {
            if (RegOpenKeyExW( root_key, buffer, options, MAXIMUM_ALLOWED, &hkey ))
                continue;  /* ignore if it doesn't exist */
        }
        else
        {
            DWORD res = RegCreateKeyExW( root_key, buffer, 0, NULL, options,
                                         MAXIMUM_ALLOWED, NULL, &hkey, NULL );
            if (res == ERROR_ALREADY_EXISTS && (options & REG_OPTION_CREATE_LINK))
                res = RegCreateKeyExW( root_key, buffer, 0, NULL, REG_OPTION_OPEN_LINK,
                                       MAXIMUM_ALLOWED, NULL, &hkey, NULL );
            if (res)
            {
                ERR( "could not create key %p %s\n", root_key, debugstr_w(buffer) );
                continue;
            }
        }
        TRACE( "key %p %s\n", root_key, debugstr_w(buffer) );

        /* get value name */
        if (!SetupGetStringFieldW( &context, 3, buffer, ARRAY_SIZE( buffer ), NULL ))
            *buffer = 0;

        /* and now do it */
        if (!do_reg_operation( hkey, buffer, &context, flags ))
        {
            RegCloseKey( hkey );
            return FALSE;
        }
        RegCloseKey( hkey );
    }
    return TRUE;
}


/***********************************************************************
 *            do_register_dll
 *
 * Register or unregister a dll.
 */
static BOOL do_register_dll( struct register_dll_info *info, const WCHAR *path,
                             INT flags, INT timeout, const WCHAR *args )
{
    HMODULE module;
    HRESULT res;
    SP_REGISTER_CONTROL_STATUSW status;
    IMAGE_NT_HEADERS *nt;

    status.cbSize = sizeof(status);
    status.FileName = path;
    status.FailureCode = SPREG_SUCCESS;
    status.Win32Error = ERROR_SUCCESS;

    if (info->callback)
    {
        switch(info->callback( info->callback_context, SPFILENOTIFY_STARTREGISTRATION,
                               (UINT_PTR)&status, !info->unregister ))
        {
        case FILEOP_ABORT:
            SetLastError( ERROR_OPERATION_ABORTED );
            return FALSE;
        case FILEOP_SKIP:
            return TRUE;
        case FILEOP_DOIT:
            break;
        }
    }

    if (!(module = LoadLibraryExW( path, 0, LOAD_WITH_ALTERED_SEARCH_PATH )))
    {
        WARN( "could not load %s\n", debugstr_w(path) );
        status.FailureCode = SPREG_LOADLIBRARY;
        status.Win32Error = GetLastError();
        goto done;
    }

    if ((nt = RtlImageNtHeader( module )) && !(nt->FileHeader.Characteristics & IMAGE_FILE_DLL))
    {
        /* file is an executable, not a dll */
        STARTUPINFOW startup;
        PROCESS_INFORMATION process_info;
        WCHAR *cmd_line;
        BOOL res;
        DWORD len;

        FreeLibrary( module );
        module = NULL;
        if (!args) args = L"/RegServer";
        len = lstrlenW(path) + lstrlenW(args) + 4;
        cmd_line = malloc( len * sizeof(WCHAR) );
        swprintf( cmd_line, len, L"\"%s\" %s", path, args );
        memset( &startup, 0, sizeof(startup) );
        startup.cb = sizeof(startup);
        TRACE( "executing %s\n", debugstr_w(cmd_line) );
        res = CreateProcessW( path, cmd_line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process_info );
        free( cmd_line );
        if (!res)
        {
            status.FailureCode = SPREG_LOADLIBRARY;
            status.Win32Error = GetLastError();
            goto done;
        }
        CloseHandle( process_info.hThread );

        if (WaitForSingleObject( process_info.hProcess, timeout*1000 ) == WAIT_TIMEOUT)
        {
            /* timed out, kill the process */
            TerminateProcess( process_info.hProcess, 1 );
            status.FailureCode = SPREG_TIMEOUT;
            status.Win32Error = ERROR_TIMEOUT;
        }
        CloseHandle( process_info.hProcess );
        goto done;
    }

    if (flags & FLG_REGSVR_DLLREGISTER)
    {
        const char *entry_point = info->unregister ? "DllUnregisterServer" : "DllRegisterServer";
        HRESULT (WINAPI *func)(void) = (void *)GetProcAddress( module, entry_point );

        if (!func)
        {
            status.FailureCode = SPREG_GETPROCADDR;
            status.Win32Error = GetLastError();
            goto done;
        }

        TRACE( "calling %s in %s\n", entry_point, debugstr_w(path) );
        res = func();

        if (FAILED(res))
        {
            WARN( "calling %s in %s returned error %lx\n", entry_point, debugstr_w(path), res );
            status.FailureCode = SPREG_REGSVR;
            status.Win32Error = res;
            goto done;
        }
    }

    if (flags & FLG_REGSVR_DLLINSTALL)
    {
        HRESULT (WINAPI *func)(BOOL,LPCWSTR) = (void *)GetProcAddress( module, "DllInstall" );

        if (!func)
        {
            status.FailureCode = SPREG_GETPROCADDR;
            status.Win32Error = GetLastError();
            goto done;
        }

        TRACE( "calling DllInstall(%d,%s) in %s\n",
               !info->unregister, debugstr_w(args), debugstr_w(path) );
        res = func( !info->unregister, args );

        if (FAILED(res))
        {
            WARN( "calling DllInstall in %s returned error %lx\n", debugstr_w(path), res );
            status.FailureCode = SPREG_REGSVR;
            status.Win32Error = res;
            goto done;
        }
    }

done:
    if (module)
    {
        if (info->modules_count >= info->modules_size)
        {
            int new_size = max( 32, info->modules_size * 2 );
            HMODULE *new = realloc( info->modules, new_size * sizeof(*new) );
            if (new)
            {
                info->modules_size = new_size;
                info->modules = new;
            }
        }
        if (info->modules_count < info->modules_size) info->modules[info->modules_count++] = module;
        else FreeLibrary( module );
    }
    if (info->callback) info->callback( info->callback_context, SPFILENOTIFY_ENDREGISTRATION,
                                        (UINT_PTR)&status, !info->unregister );
    return TRUE;
}


/***********************************************************************
 *            register_dlls_callback
 *
 * Called once for each RegisterDlls entry in a given section.
 */
static BOOL register_dlls_callback( HINF hinf, PCWSTR field, void *arg )
{
    struct register_dll_info *info = arg;
    INFCONTEXT context;
    BOOL ret = TRUE;
    BOOL ok = SetupFindFirstLineW( hinf, field, NULL, &context );

    for (; ok; ok = SetupFindNextLine( &context, &context ))
    {
        WCHAR *path, *args, *p;
        WCHAR buffer[MAX_INF_STRING_LENGTH];
        INT flags, timeout;

        /* get directory */
        if (!(path = PARSER_get_dest_dir( &context ))) continue;

        /* get dll name */
        if (!SetupGetStringFieldW( &context, 3, buffer, ARRAY_SIZE( buffer ), NULL ))
            goto done;
        if (!(p = realloc( path, (lstrlenW(path) + lstrlenW(buffer) + 2) * sizeof(WCHAR) )))
            goto done;
        path = p;
        p += lstrlenW(p);
        if (p == path || p[-1] != '\\') *p++ = '\\';
        lstrcpyW( p, buffer );

        /* get flags */
        if (!SetupGetIntField( &context, 4, &flags )) flags = 0;

        /* get timeout */
        if (!SetupGetIntField( &context, 5, &timeout )) timeout = 60;

        /* get command line */
        args = NULL;
        if (SetupGetStringFieldW( &context, 6, buffer, ARRAY_SIZE( buffer ), NULL ))
            args = buffer;

        ret = do_register_dll( info, path, flags, timeout, args );

    done:
        free( path );
        if (!ret) break;
    }
    return ret;
}

/***********************************************************************
 *            fake_dlls_callback
 *
 * Called once for each WineFakeDlls entry in a given section.
 */
static BOOL fake_dlls_callback( HINF hinf, PCWSTR field, void *arg )
{
    INFCONTEXT context;
    BOOL ok = SetupFindFirstLineW( hinf, field, NULL, &context );

    for (; ok; ok = SetupFindNextLine( &context, &context ))
    {
        WCHAR *path, *p;
        WCHAR buffer[MAX_INF_STRING_LENGTH];

        /* get directory */
        if (!(path = PARSER_get_dest_dir( &context ))) continue;

        /* get dll name */
        if (!SetupGetStringFieldW( &context, 3, buffer, ARRAY_SIZE( buffer ), NULL ))
            goto done;
        if (!(p = realloc( path, (lstrlenW(path) + lstrlenW(buffer) + 2) * sizeof(WCHAR) )))
            goto done;
        path = p;
        p += lstrlenW(p);
        if (p == path || p[-1] != '\\') *p++ = '\\';
        lstrcpyW( p, buffer );

        /* get source dll */
        if (SetupGetStringFieldW( &context, 4, buffer, ARRAY_SIZE( buffer ), NULL ))
            p = buffer;  /* otherwise use target base name as default source */

        create_fake_dll( path, p );  /* ignore errors */

    done:
        free( path );
    }
    return TRUE;
}

/***********************************************************************
 *            include_callback
 *
 * Called once for each Include entry in a given section.
 */
static BOOL include_callback( HINF hinf, PCWSTR field, void *arg )
{
    SetupOpenAppendInfFileW( field, hinf, NULL );
    return TRUE;
}

/***********************************************************************
 *            install_section_callback
 *
 * Called once for each Needs entry in a given section.
 */
static BOOL install_section_callback( HINF hinf, PCWSTR field, void *arg )
{
    struct install_section_callback_info *info = arg;

    TRACE( "installing %s\n", debugstr_w(field) );
    SetupInstallFromInfSectionW( info->hwnd, hinf, field, SPINST_ALL, NULL, NULL, SP_COPY_NEWER,
                                 info->callback, info->callback_context, NULL, NULL );
    return TRUE;
}


/***********************************************************************
 *            update_ini_callback
 *
 * Called once for each UpdateInis entry in a given section.
 */
static BOOL update_ini_callback( HINF hinf, PCWSTR field, void *arg )
{
    INFCONTEXT context;

    BOOL ok = SetupFindFirstLineW( hinf, field, NULL, &context );

    for (; ok; ok = SetupFindNextLine( &context, &context ))
    {
        WCHAR buffer[MAX_INF_STRING_LENGTH];
        WCHAR  filename[MAX_INF_STRING_LENGTH];
        WCHAR  section[MAX_INF_STRING_LENGTH];
        WCHAR  entry[MAX_INF_STRING_LENGTH];
        WCHAR  string[MAX_INF_STRING_LENGTH];
        LPWSTR divider;

        if (!SetupGetStringFieldW( &context, 1, filename, ARRAY_SIZE( filename ), NULL ))
            continue;

        if (!SetupGetStringFieldW( &context, 2, section, ARRAY_SIZE( section ), NULL ))
            continue;

        if (!SetupGetStringFieldW( &context, 4, buffer, ARRAY_SIZE( buffer ), NULL ))
            continue;

        divider = wcschr(buffer,'=');
        if (divider)
        {
            *divider = 0;
            lstrcpyW(entry,buffer);
            divider++;
            lstrcpyW(string,divider);
        }
        else
        {
            lstrcpyW(entry,buffer);
            string[0]=0;
        }

        TRACE("Writing %s = %s in %s of file %s\n",debugstr_w(entry),
               debugstr_w(string),debugstr_w(section),debugstr_w(filename));
        WritePrivateProfileStringW(section,entry,string,filename);

    }
    return TRUE;
}

static BOOL update_ini_fields_callback( HINF hinf, PCWSTR field, void *arg )
{
    FIXME( "should update ini fields %s\n", debugstr_w(field) );
    return TRUE;
}

static BOOL ini2reg_callback( HINF hinf, PCWSTR field, void *arg )
{
    FIXME( "should do ini2reg %s\n", debugstr_w(field) );
    return TRUE;
}

static BOOL logconf_callback( HINF hinf, PCWSTR field, void *arg )
{
    FIXME( "should do logconf %s\n", debugstr_w(field) );
    return TRUE;
}

static BOOL bitreg_callback( HINF hinf, PCWSTR field, void *arg )
{
    FIXME( "should do bitreg %s\n", debugstr_w(field) );
    return TRUE;
}

static BOOL profile_items_callback( HINF hinf, PCWSTR field, void *arg )
{
    WCHAR lnkpath[MAX_PATH];
    LPWSTR cmdline=NULL, lnkpath_end;
    DWORD name_size;
    INFCONTEXT name_context, context;
    int attrs=0;

    TRACE( "(%s)\n", debugstr_w(field) );

    if (SetupFindFirstLineW( hinf, field, L"Name", &name_context ))
    {
        SetupGetIntField( &name_context, 2, &attrs );
        if (attrs & ~FLG_PROFITEM_GROUP) FIXME( "unhandled attributes: %x\n", attrs );
    }
    else return TRUE;

    /* calculate filename */
    SHGetFolderPathW( NULL, CSIDL_COMMON_PROGRAMS, NULL, SHGFP_TYPE_CURRENT, lnkpath );
    lnkpath_end = lnkpath + lstrlenW(lnkpath);
    if (lnkpath_end[-1] != '\\') *lnkpath_end++ = '\\';

    if (!(attrs & FLG_PROFITEM_GROUP) && SetupFindFirstLineW( hinf, field, L"SubDir", &context ))
    {
        DWORD subdir_size;

        if (!SetupGetStringFieldW( &context, 1, lnkpath_end, (lnkpath+MAX_PATH)-lnkpath_end, &subdir_size ))
            return TRUE;

        lnkpath_end += subdir_size - 1;
        if (lnkpath_end[-1] != '\\') *lnkpath_end++ = '\\';
    }

    if (!SetupGetStringFieldW( &name_context, 1, lnkpath_end, (lnkpath+MAX_PATH)-lnkpath_end, &name_size ))
        return TRUE;

    lnkpath_end += name_size - 1;

    if (attrs & FLG_PROFITEM_GROUP)
    {
        SHPathPrepareForWriteW( NULL, NULL, lnkpath, SHPPFW_DIRCREATE );
    }
    else
    {
        IShellLinkW* shelllink=NULL;
        IPersistFile* persistfile=NULL;
        HRESULT initresult=E_FAIL;

        if (lnkpath+MAX_PATH < lnkpath_end + 5) return TRUE;
        lstrcpyW( lnkpath_end, L".lnk" );

        TRACE( "link path: %s\n", debugstr_w(lnkpath) );

        /* calculate command line */
        if (SetupFindFirstLineW( hinf, field, L"CmdLine", &context ))
        {
            unsigned int dir_len=0;
            DWORD subdir_size=0, filename_size=0;
            int dirid=0;
            LPCWSTR dir;
            LPWSTR cmdline_end;

            SetupGetIntField( &context, 1, &dirid );
            dir = DIRID_get_string( dirid );

            if (dir) dir_len = lstrlenW(dir);

            SetupGetStringFieldW( &context, 2, NULL, 0, &subdir_size );
            SetupGetStringFieldW( &context, 3, NULL, 0, &filename_size );

            if (dir_len && filename_size)
            {
                cmdline = cmdline_end = malloc( sizeof(WCHAR) * (dir_len + subdir_size + filename_size + 1) );

                lstrcpyW( cmdline_end, dir );
                cmdline_end += dir_len;
                if (cmdline_end[-1] != '\\') *cmdline_end++ = '\\';

                if (subdir_size)
                {
                    SetupGetStringFieldW( &context, 2, cmdline_end, subdir_size, NULL );
                    cmdline_end += subdir_size-1;
                    if (cmdline_end[-1] != '\\') *cmdline_end++ = '\\';
                }
                SetupGetStringFieldW( &context, 3, cmdline_end, filename_size, NULL );
                TRACE( "cmdline: %s\n", debugstr_w(cmdline));
            }
        }

        if (!cmdline) return TRUE;

        initresult = CoInitialize(NULL);

        if (FAILED(CoCreateInstance( &CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                     &IID_IShellLinkW, (LPVOID*)&shelllink )))
            goto done;

        IShellLinkW_SetPath( shelllink, cmdline );
        SHPathPrepareForWriteW( NULL, NULL, lnkpath, SHPPFW_DIRCREATE|SHPPFW_IGNOREFILENAME );
        if (SUCCEEDED(IShellLinkW_QueryInterface( shelllink, &IID_IPersistFile, (LPVOID*)&persistfile)))
        {
            TRACE( "writing link: %s\n", debugstr_w(lnkpath) );
            IPersistFile_Save( persistfile, lnkpath, FALSE );
            IPersistFile_Release( persistfile );
        }
        IShellLinkW_Release( shelllink );

    done:
        if (SUCCEEDED(initresult)) CoUninitialize();
        free( cmdline );
    }

    return TRUE;
}

static BOOL copy_inf_callback( HINF hinf, PCWSTR field, void *arg )
{
    FIXME( "should do copy inf %s\n", debugstr_w(field) );
    return TRUE;
}


/***********************************************************************
 *            iterate_section_fields
 *
 * Iterate over all fields of a certain key of a certain section
 */
static BOOL iterate_section_fields( HINF hinf, PCWSTR section, PCWSTR key,
                                    iterate_fields_func callback, void *arg )
{
    WCHAR static_buffer[200];
    WCHAR *buffer = static_buffer;
    DWORD size = ARRAY_SIZE( static_buffer );
    INFCONTEXT context;
    BOOL ret = FALSE;

    BOOL ok = SetupFindFirstLineW( hinf, section, key, &context );
    while (ok)
    {
        UINT i, count = SetupGetFieldCount( &context );
        for (i = 1; i <= count; i++)
        {
            if (!(buffer = get_field_string( &context, i, buffer, static_buffer, &size )))
                goto done;
            if (!callback( hinf, buffer, arg ))
            {
                WARN("callback failed for %s %s err %ld\n",
                     debugstr_w(section), debugstr_w(buffer), GetLastError() );
                goto done;
            }
        }
        ok = SetupFindNextMatchLineW( &context, key, &context );
    }
    ret = TRUE;
 done:
    if (buffer != static_buffer) free( buffer );
    return ret;
}


/***********************************************************************
 *            SetupInstallFilesFromInfSectionA   (SETUPAPI.@)
 */
BOOL WINAPI SetupInstallFilesFromInfSectionA( HINF hinf, HINF hlayout, HSPFILEQ queue,
                                              PCSTR section, PCSTR src_root, UINT flags )
{
    UNICODE_STRING sectionW;
    BOOL ret = FALSE;

    if (!RtlCreateUnicodeStringFromAsciiz( &sectionW, section ))
    {
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );
        return FALSE;
    }
    if (!src_root)
        ret = SetupInstallFilesFromInfSectionW( hinf, hlayout, queue, sectionW.Buffer,
                                                NULL, flags );
    else
    {
        UNICODE_STRING srcW;
        if (RtlCreateUnicodeStringFromAsciiz( &srcW, src_root ))
        {
            ret = SetupInstallFilesFromInfSectionW( hinf, hlayout, queue, sectionW.Buffer,
                                                    srcW.Buffer, flags );
            RtlFreeUnicodeString( &srcW );
        }
        else SetLastError( ERROR_NOT_ENOUGH_MEMORY );
    }
    RtlFreeUnicodeString( &sectionW );
    return ret;
}


/***********************************************************************
 *            SetupInstallFilesFromInfSectionW   (SETUPAPI.@)
 */
static BOOL queue_files_from_inf_section( HINF hinf, HINF hlayout, HSPFILEQ queue,
                                          PCWSTR section, PCWSTR src_root, UINT flags, BOOL checked )
{
    struct files_callback_info info = { queue, src_root, flags, hlayout, checked };

    return iterate_section_fields( hinf, section, L"CopyFiles", copy_files_callback, &info ) &&
           iterate_section_fields( hinf, section, L"DelFiles", delete_files_callback, &info ) &&
           iterate_section_fields( hinf, section, L"RenFiles", rename_files_callback, &info );
}

BOOL WINAPI SetupInstallFilesFromInfSectionW( HINF hinf, HINF hlayout, HSPFILEQ queue,
                                              PCWSTR section, PCWSTR src_root, UINT flags )
{
    return queue_files_from_inf_section( hinf, hlayout, queue, section, src_root, flags, FALSE );
}


/***********************************************************************
 *            SetupInstallFromInfSectionA   (SETUPAPI.@)
 */
BOOL WINAPI SetupInstallFromInfSectionA( HWND owner, HINF hinf, PCSTR section, UINT flags,
                                         HKEY key_root, PCSTR src_root, UINT copy_flags,
                                         PSP_FILE_CALLBACK_A callback, PVOID context,
                                         HDEVINFO devinfo, PSP_DEVINFO_DATA devinfo_data )
{
    UNICODE_STRING sectionW, src_rootW;
    struct callback_WtoA_context ctx;
    BOOL ret = FALSE;

    src_rootW.Buffer = NULL;
    if (src_root && !RtlCreateUnicodeStringFromAsciiz( &src_rootW, src_root ))
    {
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );
        return FALSE;
    }

    if (RtlCreateUnicodeStringFromAsciiz( &sectionW, section ))
    {
        ctx.orig_context = context;
        ctx.orig_handler = callback;
        ret = SetupInstallFromInfSectionW( owner, hinf, sectionW.Buffer, flags, key_root,
                                           src_rootW.Buffer, copy_flags, QUEUE_callback_WtoA,
                                           &ctx, devinfo, devinfo_data );
        RtlFreeUnicodeString( &sectionW );
    }
    else SetLastError( ERROR_NOT_ENOUGH_MEMORY );

    RtlFreeUnicodeString( &src_rootW );
    return ret;
}


/***********************************************************************
 *            SetupInstallFromInfSectionW   (SETUPAPI.@)
 */
BOOL WINAPI SetupInstallFromInfSectionW( HWND owner, HINF hinf, PCWSTR section, UINT flags,
                                         HKEY key_root, PCWSTR src_root, UINT copy_flags,
                                         PSP_FILE_CALLBACK_W callback, PVOID context,
                                         HDEVINFO devinfo, PSP_DEVINFO_DATA devinfo_data )
{
    BOOL ret;
    int i;

    if (flags & SPINST_REGSVR)
    {
        if (iterate_section_fields( hinf, section, L"WineFakeDlls", fake_dlls_callback, NULL ))
            cleanup_fake_dlls();
        else
            return FALSE;
    }
    if (flags & SPINST_FILES)
    {
        HSPFILEQ queue;

        if (!(queue = SetupOpenFileQueue())) return FALSE;
        ret = (SetupInstallFilesFromInfSectionW( hinf, NULL, queue, section, src_root, copy_flags ) &&
               SetupCommitFileQueueW( owner, queue, callback, context ));
        SetupCloseFileQueue( queue );
        if (!ret) return FALSE;
    }
    if (flags & SPINST_INIFILES)
    {
        if (!iterate_section_fields( hinf, section, L"UpdateInis", update_ini_callback, NULL ) ||
            !iterate_section_fields( hinf, section, L"UpdateIniFields",
                                     update_ini_fields_callback, NULL ))
            return FALSE;
    }
    if (flags & SPINST_INI2REG)
    {
        if (!iterate_section_fields( hinf, section, L"Ini2Reg", ini2reg_callback, NULL ))
            return FALSE;
    }
    if (flags & SPINST_LOGCONFIG)
    {
        if (!iterate_section_fields( hinf, section, L"LogConf", logconf_callback, NULL ))
            return FALSE;
    }
    if (flags & SPINST_REGSVR)
    {
        struct register_dll_info info = { .unregister = FALSE };
        HRESULT hr;

        if (flags & SPINST_REGISTERCALLBACKAWARE)
        {
            info.callback         = callback;
            info.callback_context = context;
        }

        hr = CoInitialize(NULL);

        ret = iterate_section_fields( hinf, section, L"RegisterDlls", register_dlls_callback, &info );
        for (i = 0; i < info.modules_count; i++) FreeLibrary( info.modules[i] );

        if (SUCCEEDED(hr))
            CoUninitialize();

        free( info.modules );
        if (!ret) return FALSE;
    }
    if (flags & SPINST_UNREGSVR)
    {
        struct register_dll_info info = { .unregister = TRUE };
        HRESULT hr;

        if (flags & SPINST_REGISTERCALLBACKAWARE)
        {
            info.callback         = callback;
            info.callback_context = context;
        }

        hr = CoInitialize(NULL);

        ret = iterate_section_fields( hinf, section, L"UnregisterDlls", register_dlls_callback, &info );
        for (i = 0; i < info.modules_count; i++) FreeLibrary( info.modules[i] );

        if (SUCCEEDED(hr))
            CoUninitialize();

        free( info.modules );
        if (!ret) return FALSE;
    }
    if (flags & SPINST_REGISTRY)
    {
        struct registry_callback_info info;

        info.default_root = key_root;
        info.delete = TRUE;
        if (!iterate_section_fields( hinf, section, L"DelReg", registry_callback, &info ))
            return FALSE;
        info.delete = FALSE;
        if (!iterate_section_fields( hinf, section, L"AddReg", registry_callback, &info ))
            return FALSE;
    }
    if (flags & SPINST_BITREG)
    {
        if (!iterate_section_fields( hinf, section, L"BitReg", bitreg_callback, NULL ))
            return FALSE;
    }
    if (flags & SPINST_PROFILEITEMS)
    {
        if (!iterate_section_fields( hinf, section, L"ProfileItems", profile_items_callback, NULL ))
            return FALSE;
    }
    if (flags & SPINST_COPYINF)
    {
        if (!iterate_section_fields( hinf, section, L"CopyINF", copy_inf_callback, NULL ))
            return FALSE;
    }

    SetLastError(ERROR_SUCCESS);
    return TRUE;
}


struct refresh_file_queue
{
    void *default_context;
    DWORD error;
    BOOL resolving_media;
};

static UINT CALLBACK refresh_file_callback( void *arg, UINT notification, UINT_PTR param1, UINT_PTR param2 )
{
    struct refresh_file_queue *info = arg;

    switch (notification)
    {
    case SPFILENOTIFY_NEEDMEDIA:
    {
        const SOURCE_MEDIA_W *media = (const SOURCE_MEDIA_W *)param1;

        TRACE( "Refresh media %s at %s, repeated %u\n", debugstr_w(media->SourceFile),
               debugstr_w(media->SourcePath), info->resolving_media );
        /* A repeated request means the queue did not resolve this media.
         * This private path has no interactive media or retries. */
        if (info->resolving_media)
        {
            info->error = ERROR_FILE_NOT_FOUND;
            return FILEOP_ABORT;
        }
        info->resolving_media = TRUE;
        return FILEOP_DOIT;
    }
    case SPFILENOTIFY_ENDCOPY:
        info->resolving_media = FALSE;
        break;
    case SPFILENOTIFY_COPYERROR:
    case SPFILENOTIFY_DELETEERROR:
    case SPFILENOTIFY_RENAMEERROR:
    {
        const FILEPATHS_W *paths = (const FILEPATHS_W *)param1;

        info->error = paths->Win32Error ? paths->Win32Error : ERROR_GEN_FAILURE;
        return FILEOP_ABORT;
    }
    }
    return SetupDefaultQueueCallbackW( info->default_context, notification, param1, param2 );
}

/* Internal amd64 refresh stage. Only BaseInstall file operations are covered. */
HRESULT WINAPI __wine_setupapi_refresh_base_files( HINF inf )
{
    struct refresh_file_queue info = {0};
    INFCONTEXT context;
    HSPFILEQ queue;
    HRESULT hr;

    if (!SetupFindFirstLineW( inf, L"BaseInstall", L"CopyFiles", &context ) ||
        !SetupGetFieldCount( &context ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if ((queue = SetupOpenFileQueue()) == INVALID_HANDLE_VALUE) return E_OUTOFMEMORY;

    SetLastError( ERROR_SUCCESS );
    if (!queue_files_from_inf_section( inf, NULL, queue, L"BaseInstall", NULL, SP_COPY_NEWER, TRUE ))
    {
        DWORD error = GetLastError();

        hr = HRESULT_FROM_WIN32( error ? error : ERROR_GEN_FAILURE );
    }
    else if (!(info.default_context = SetupInitDefaultQueueCallback( NULL )))
        hr = E_OUTOFMEMORY;
    else
    {
        if (SetupCommitFileQueueW( NULL, queue, refresh_file_callback, &info ) && !info.error)
            hr = S_OK;
        else
        {
            DWORD error = info.error ? info.error : GetLastError();

            hr = HRESULT_FROM_WIN32( error ? error : ERROR_GEN_FAILURE );
        }
        SetupTermDefaultQueueCallback( info.default_context );
    }
    SetupCloseFileQueue( queue );
    return hr;
}


/* Only the pinned amd64 companion-file declarations are covered here. */
HRESULT WINAPI __wine_setupapi_refresh_preinstall_files( HINF inf )
{
    static const struct
    {
        INT dirid;
        const WCHAR *name;
    } files[] = {{DIRID_SYSTEM, L"winedevice.exe"}, {DIRID_DRIVERS, L"mountmgr.sys"}};
    WCHAR paths[ARRAY_SIZE(files)][MAX_PATH], field[MAX_INF_STRING_LENGTH], *dir;
    INFCONTEXT context;
    HRESULT hr;
    unsigned int i;
    INT dirid;
    DWORD attrs;

    if (!SetupFindFirstLineW( inf, L"PreInstall.ntamd64", L"WineFakeDlls", &context ) ||
        SetupGetFieldCount( &context ) != 1 ||
        !SetupGetStringFieldW( &context, 1, field, ARRAY_SIZE(field), NULL ) ||
        wcsicmp( field, L"FakeDllsPreInstall" ) ||
        SetupFindNextMatchLineW( &context, L"WineFakeDlls", &context ) ||
        SetupGetLineCountW( inf, L"FakeDllsPreInstall" ) != ARRAY_SIZE(files) ||
        !SetupFindFirstLineW( inf, L"FakeDllsPreInstall", NULL, &context ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );

    /* Resolve and validate both destinations before writing either file. */
    for (i = 0; i < ARRAY_SIZE(files); ++i)
    {
        if (SetupGetFieldCount( &context ) != 3 ||
            !SetupGetIntField( &context, 1, &dirid ) || dirid != files[i].dirid ||
            !SetupGetStringFieldW( &context, 2, field, ARRAY_SIZE(field), NULL ) || field[0] ||
            !SetupGetStringFieldW( &context, 3, field, ARRAY_SIZE(field), NULL ) ||
            wcsicmp( field, files[i].name ))
            return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        if (!(dir = PARSER_get_dest_dir( &context ))) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        attrs = GetFileAttributesW( dir );
        if (attrs == INVALID_FILE_ATTRIBUTES) hr = HRESULT_FROM_WIN32( GetLastError() );
        else if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
            hr = HRESULT_FROM_WIN32( ERROR_ACCESS_DENIED );
        else if (swprintf( paths[i], ARRAY_SIZE(paths[i]), L"%s%s%s", dir,
                           dir[wcslen(dir) - 1] == '\\' ? L"" : L"\\", files[i].name ) < 0)
            hr = HRESULT_FROM_WIN32( ERROR_FILENAME_EXCED_RANGE );
        else hr = S_OK;
        free( dir );
        if (FAILED(hr)) return hr;
        if (i + 1 < ARRAY_SIZE(files) && !SetupFindNextLine( &context, &context ))
            return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    }
    for (i = 0; i < ARRAY_SIZE(files); ++i)
    {
        if (FAILED(hr = refresh_fake_dll( paths[i], files[i].name )))
        {
            WARN( "Could not refresh %s, hr %#lx\n", debugstr_w(paths[i]), hr );
            break;
        }
    }
    cleanup_fake_dlls();
    return hr;
}


static const WCHAR refresh_machine[] = L"\\Registry\\Machine";
static const UNICODE_STRING refresh_link_value = RTL_CONSTANT_STRING( L"SymbolicLinkValue" );

struct refresh_registry_row
{
    WCHAR source[MAX_PATH];
    WCHAR target[MAX_PATH];
};

static BOOL valid_refresh_registry_path( const WCHAR *path )
{
    const WCHAR *p;

    if (!*path || *path == '\\') return FALSE;
    for (p = path; *p; ++p)
    {
        WCHAR ch = *p;

        if (ch == '\\')
        {
            if (!p[1] || p[1] == '\\') return FALSE;
        }
        else if ((ch < 'A' || ch > 'Z') && (ch < 'a' || ch > 'z') &&
                 (ch < '0' || ch > '9') && ch != ' ' && ch != '-' && ch != '_') return FALSE;
    }
    return TRUE;
}

static BOOL get_refresh_registry_rows( HINF inf, struct refresh_registry_row *rows, unsigned int count )
{
    static const struct
    {
        const WCHAR *source, *target;
    } special[] =
    {
        {L"Software\\Classes\\Wow6432Node\\AppId", L"\\Registry\\Machine\\Software\\Classes\\AppId"},
        {L"Software\\Classes\\Wow6432Node\\Protocols", L"\\Registry\\Machine\\Software\\Classes\\Protocols"},
        {L"Software\\Classes\\Wow6432Node\\TypeLib", L"\\Registry\\Machine\\Software\\Classes\\TypeLib"},
        {L"Software\\Wow6432Node\\Classes", L"\\Registry\\Machine\\Software\\Classes\\Wow6432Node"},
        {L"Software\\Wow6432Node\\Microsoft\\Software\\Microsoft\\Shared Tools\\MSInfo",
         L"\\Registry\\Machine\\Software\\Microsoft\\Shared Tools\\MSInfo"},
        {L"Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Time Zones",
         L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones"},
        {L"Software\\Classes\\Wow6432Node\\CLSID"},
        {L"Software\\Classes\\Wow6432Node\\DirectShow"},
        {L"Software\\Classes\\Wow6432Node\\Interface"},
        {L"Software\\Classes\\Wow6432Node\\Media Type"},
        {L"Software\\Classes\\Wow6432Node\\MediaFoundation"},
    };
    static const WCHAR shared[] = L"Software\\Wow6432Node\\";
    WCHAR field[32], expected[MAX_PATH], *relative, *suffix;
    unsigned int i, j, special_count = 0;
    INFCONTEXT context;
    INT flags;

    if (!SetupFindFirstLineW( inf, L"PreInstall.ntamd64", L"AddReg", &context ) ||
        SetupGetFieldCount( &context ) != 1 ||
        !SetupGetStringFieldW( &context, 1, field, ARRAY_SIZE(field), NULL ) ||
        wcsicmp( field, L"Wow64" ) ||
        SetupFindNextMatchLineW( &context, L"AddReg", &context ) ||
        SetupGetLineCountW( inf, L"Wow64" ) != count ||
        !SetupFindFirstLineW( inf, L"Wow64", NULL, &context ))
        return FALSE;

    for (i = 0; i < count; ++i)
    {
        wcscpy( rows[i].source, refresh_machine );
        relative = rows[i].source + ARRAY_SIZE(refresh_machine) - 1;
        *relative++ = '\\';
        if (!SetupGetStringFieldW( &context, 1, field, ARRAY_SIZE(field), NULL ) ||
            wcsicmp( field, L"HKLM" ) ||
            !SetupGetStringFieldW( &context, 2, relative, ARRAY_SIZE(rows[i].source) -
                                   (relative - rows[i].source), NULL ) ||
            !valid_refresh_registry_path( relative ) ||
            !SetupGetStringFieldW( &context, 3, field, ARRAY_SIZE(field), NULL ) ||
            !SetupGetIntField( &context, 4, &flags ))
            return FALSE;

        for (j = 0; j < i; ++j)
            if (!wcsicmp( rows[j].source, rows[i].source )) return FALSE;
        for (j = 0; j < ARRAY_SIZE(special); ++j)
            if (!wcsicmp( relative, special[j].source )) break;

        if (j < ARRAY_SIZE(special))
        {
            ++special_count;
            if (!special[j].target)
            {
                if (flags != FLG_ADDREG_KEYONLY || *field || SetupGetFieldCount( &context ) != 4)
                    return FALSE;
                rows[i].target[0] = 0;
                goto next;
            }
            wcscpy( expected, special[j].target );
        }
        else
        {
            if (wcsnicmp( relative, shared, ARRAY_SIZE(shared) - 1 )) return FALSE;
            suffix = relative + ARRAY_SIZE(shared) - 1;
            if (wcsnicmp( suffix, L"Microsoft\\", ARRAY_SIZE(L"Microsoft\\") - 1 ) &&
                wcsicmp( suffix, L"Clients" ) && wcsicmp( suffix, L"Policies" ) &&
                wcsicmp( suffix, L"Registered Applications" ))
                return FALSE;
            if (swprintf( expected, ARRAY_SIZE(expected), L"%s\\Software\\%s", refresh_machine, suffix ) < 0)
                return FALSE;
        }

        if (flags != (REG_LINK << 16) || wcsicmp( field, refresh_link_value.Buffer ) ||
            SetupGetFieldCount( &context ) != 5 ||
            !SetupGetStringFieldW( &context, 5, rows[i].target, ARRAY_SIZE(rows[i].target), NULL ) ||
            wcsicmp( rows[i].target, expected ))
            return FALSE;

    next:
        if (i + 1 < count && !SetupFindNextLine( &context, &context )) return FALSE;
    }

    /* One link target is itself a parent of the three Classes links. No target
     * may alias a source or pass through a source link. */
    for (i = 0; i < count; ++i)
    {
        if (!rows[i].target[0]) continue;
        for (j = 0; j < count; ++j)
        {
            size_t length = wcslen( rows[j].source );

            if (rows[j].target[0] && !wcsnicmp( rows[i].target, rows[j].source, length ) &&
                (!rows[i].target[length] || rows[i].target[length] == '\\')) return FALSE;
        }
    }
    return special_count == ARRAY_SIZE(special);
}

static HRESULT refresh_registry_status( NTSTATUS status )
{
    return status ? HRESULT_FROM_WIN32( RtlNtStatusToDosError( status )) : S_OK;
}

static HRESULT check_refresh_registry_name( HANDLE key, const WCHAR *path, unsigned int length )
{
    struct
    {
        ULONG name_length;
        WCHAR name[MAX_PATH];
    } info;
    DWORD size;
    NTSTATUS status;

    status = NtQueryKey( key, KeyNameInformation, &info, sizeof(info), &size );
    if (status) return refresh_registry_status( status );
    if (info.name_length != length * sizeof(WCHAR) || wcsnicmp( info.name, path, length ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    return S_OK;
}

static void refresh_registry_attributes( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *name, HANDLE parent,
                                         const WCHAR *component, unsigned int length, ULONG flags )
{
    name->Buffer = (WCHAR *)component;
    name->Length = name->MaximumLength = length * sizeof(WCHAR);
    InitializeObjectAttributes( attr, name, flags | OBJ_CASE_INSENSITIVE, parent, NULL );
}

static HRESULT check_refresh_plain_key( HANDLE key, const OBJECT_ATTRIBUTES *attr,
                                        const WCHAR *path, unsigned int length )
{
    struct
    {
        ULONG title_index, type, name_length;
        WCHAR name[ARRAY_SIZE(L"SymbolicLinkValue")];
    } info;
    OBJECT_ATTRIBUTES follow = *attr;
    HANDLE resolved;
    DWORD size;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = check_refresh_registry_name( key, path, length ))) return hr;

    /* Do not traverse an existing parent or key-only leaf with a reserved
     * link value. An empty link is also rejected by the following open. */
    status = NtQueryValueKey( key, &refresh_link_value, KeyValueBasicInformation, &info, sizeof(info), &size );
    if (status != STATUS_OBJECT_NAME_NOT_FOUND)
        return status ? refresh_registry_status( status ) : HRESULT_FROM_WIN32( ERROR_INVALID_DATA );

    follow.Attributes &= ~OBJ_OPENLINK;
    status = NtOpenKey( &resolved, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &follow );
    if (status == STATUS_OBJECT_NAME_NOT_FOUND) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    if (status) return refresh_registry_status( status );
    hr = check_refresh_registry_name( resolved, path, length );
    NtClose( resolved );
    return hr;
}

static NTSTATUS create_refresh_registry_key( HANDLE *key, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr,
                                             ULONG options )
{
    ULONG disposition;
    NTSTATUS status;

    status = NtCreateKey( key, access, attr, 0, NULL, options, &disposition );
    if (!status && disposition != REG_CREATED_NEW_KEY)
    {
        NtClose( *key );
        *key = NULL;
        return STATUS_OBJECT_NAME_COLLISION;
    }
    return status;
}

static HRESULT open_refresh_registry_parent( HANDLE machine, const WCHAR *path, BOOL create,
                                              HANDLE *parent, const WCHAR **leaf )
{
    ACCESS_MASK access = KEY_QUERY_VALUE | KEY_WOW64_64KEY;
    const WCHAR *component, *end;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    HANDLE child;
    NTSTATUS status;
    HRESULT hr = S_OK;

    *parent = NULL;
    component = path + ARRAY_SIZE(refresh_machine);
    if (create) access |= KEY_CREATE_SUB_KEY;

    while ((end = wcschr( component, '\\' )))
    {
        refresh_registry_attributes( &attr, &name, *parent ? *parent : machine, component,
                                     end - component, OBJ_OPENLINK );
        status = NtOpenKey( &child, access, &attr );
        if (status == STATUS_OBJECT_NAME_NOT_FOUND && create)
            status = create_refresh_registry_key( &child, access, &attr, REG_OPTION_NON_VOLATILE );
        if (status)
        {
            hr = refresh_registry_status( status );
            break;
        }

        hr = check_refresh_plain_key( child, &attr, path, end - path );
        if (*parent) NtClose( *parent );
        *parent = child;
        if (FAILED(hr)) break;
        component = end + 1;
    }

    if (FAILED(hr))
    {
        if (*parent) NtClose( *parent );
        *parent = NULL;
    }
    else *leaf = component;
    return hr;
}

static HRESULT check_refresh_registry_target( HANDLE machine, const WCHAR *target, BOOL *present )
{
    const ACCESS_MASK access = KEY_QUERY_VALUE | KEY_WOW64_64KEY;
    const WCHAR *leaf;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    HANDLE parent, key;
    NTSTATUS status;
    HRESULT hr;

    hr = open_refresh_registry_parent( machine, target, FALSE, &parent, &leaf );
    if (FAILED(hr) && hr != HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND )) return hr;

    /* In the missing-parent case, also get the direct open status for the
     * complete target. The walk has established that no existing prefix redirects. */
    if (FAILED(hr))
        refresh_registry_attributes( &attr, &name, NULL, target, wcslen(target), OBJ_OPENLINK );
    else
        refresh_registry_attributes( &attr, &name, parent ? parent : machine, leaf, wcslen(leaf), OBJ_OPENLINK );

    status = NtOpenKey( &key, access, &attr );
    *present = !status;
    if (!status)
    {
        hr = check_refresh_plain_key( key, &attr, target, wcslen(target) );
        NtClose( key );
    }
    else hr = status == STATUS_OBJECT_NAME_NOT_FOUND ? S_OK : refresh_registry_status( status );
    if (parent) NtClose( parent );
    return hr;
}

/* A NULL expected value means that the named value must be absent. */
static HRESULT check_refresh_registry_value( HANDLE key, const UNICODE_STRING *name, ULONG type,
                                              const void *expected, ULONG bytes )
{
    struct
    {
        ULONG title_index, type, data_length;
        WCHAR data[MAX_PATH];
    } value;
    ULONG size;
    NTSTATUS status;

    status = NtQueryValueKey( key, name, KeyValuePartialInformation, &value, sizeof(value), &size );
    if (!expected && status == STATUS_OBJECT_NAME_NOT_FOUND) return S_OK;
    if (status && status != STATUS_OBJECT_NAME_NOT_FOUND) return refresh_registry_status( status );
    if (!expected || status || value.type != type || value.data_length != bytes ||
        memcmp( value.data, expected, bytes ))
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    return S_OK;
}

static HRESULT refresh_registry_entry( HANDLE machine, const struct refresh_registry_row *row, BOOL create )
{
    const ACCESS_MASK access = KEY_QUERY_VALUE | KEY_WOW64_64KEY;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    HANDLE parent, key = NULL, resolved;
    BOOL target_present = FALSE;
    ULONG bytes;
    NTSTATUS status;
    const WCHAR *leaf;
    HRESULT hr;

    if (row->target[0] && FAILED(hr = check_refresh_registry_target( machine, row->target, &target_present )))
        return hr;
    if (FAILED(hr = open_refresh_registry_parent( machine, row->source, create, &parent, &leaf ))) return hr;

    refresh_registry_attributes( &attr, &name, parent ? parent : machine, leaf, wcslen(leaf), OBJ_OPENLINK );
    status = NtOpenKey( &key, access, &attr );
    bytes = wcslen( row->target ) * sizeof(WCHAR);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND && create)
    {
        status = create_refresh_registry_key( &key, access | (bytes ? KEY_SET_VALUE : 0), &attr,
                                              bytes ? REG_OPTION_CREATE_LINK : REG_OPTION_NON_VOLATILE );
        if (!status && bytes)
        {
            hr = check_refresh_registry_name( key, row->source, wcslen(row->source) );
            if (FAILED(hr)) goto done;
            status = NtSetValueKey( key, &refresh_link_value, 0, REG_LINK, row->target, bytes );
        }
    }
    hr = refresh_registry_status( status );
    if (FAILED(hr)) goto done;
    if (!bytes)
    {
        hr = check_refresh_plain_key( key, &attr, row->source, wcslen(row->source) );
        goto done;
    }

    if (FAILED(hr = check_refresh_registry_name( key, row->source, wcslen(row->source) ))) goto done;
    if (FAILED(hr = check_refresh_registry_value( key, &refresh_link_value, REG_LINK, row->target, bytes )))
        goto done;

    attr.Attributes &= ~OBJ_OPENLINK;
    status = NtOpenKey( &resolved, access, &attr );
    if (!status)
    {
        hr = target_present ? check_refresh_registry_name( resolved, row->target, wcslen(row->target) ) :
                              HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
        NtClose( resolved );
    }
    else if (status == STATUS_OBJECT_NAME_NOT_FOUND)
        hr = target_present ? HRESULT_FROM_WIN32( ERROR_INVALID_DATA ) : S_OK;
    else hr = refresh_registry_status( status );

done:
    if (key) NtClose( key );
    if (parent) NtClose( parent );
    return hr;
}

static HRESULT check_refresh_optional_registry_string( HANDLE key, const WCHAR *value_name )
{
    union
    {
        KEY_VALUE_BASIC_INFORMATION info;
        BYTE buffer[FIELD_OFFSET(KEY_VALUE_BASIC_INFORMATION, Name) + sizeof(L"Description")];
    } value;
    UNICODE_STRING name;
    ULONG size;
    NTSTATUS status;

    RtlInitUnicodeString( &name, value_name );
    status = NtQueryValueKey( key, &name, KeyValueBasicInformation, &value, sizeof(value), &size );
    if (status == STATUS_OBJECT_NAME_NOT_FOUND) return S_OK;
    if (status) return refresh_registry_status( status );
    if (value.info.Type != REG_SZ) return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    return S_OK;
}

/* The pinned old and new packages install the same SCM configuration.
 * Preserving that inherited configuration avoids starting SCM in the stage. */
static HRESULT check_refresh_mountmgr( HANDLE machine )
{
    static const struct refresh_registry_row control_set =
    {
        L"\\Registry\\Machine\\System\\CurrentControlSet",
        L"\\Registry\\Machine\\System\\ControlSet001",
    };
    static const WCHAR path[] = L"\\Registry\\Machine\\System\\ControlSet001\\Services\\MountMgr";
    static const DWORD type = SERVICE_KERNEL_DRIVER, start = SERVICE_BOOT_START;
    static const DWORD error_control = SERVICE_ERROR_NORMAL, preshutdown_timeout = 180000;
    static const WCHAR image[] = L"C:\\windows\\system32\\drivers\\mountmgr.sys";
    static const WCHAR group[] = L"System Bus Extender", account[] = L"LocalSystem";
    static const WCHAR *const optional_strings[] = {L"DisplayName", L"Description"};
    static const struct
    {
        const WCHAR *name;
        ULONG type;
        const void *value;
        ULONG size;
    } values[] =
    {
        {L"Type",                REG_DWORD,     &type,                sizeof(type)},
        {L"Start",               REG_DWORD,     &start,               sizeof(start)},
        {L"ErrorControl",        REG_DWORD,     &error_control,       sizeof(error_control)},
        {L"PreshutdownTimeout",  REG_DWORD,     &preshutdown_timeout, sizeof(preshutdown_timeout)},
        {L"ImagePath",           REG_EXPAND_SZ, image,                sizeof(image)},
        {L"Group",               REG_SZ,        group,                sizeof(group)},
        {L"ObjectName",          REG_SZ,        account,              sizeof(account)},
        {L"DependOnService"},
        {L"DependOnGroup"},
        {L"Tag"},
        {L"WOW64"},
        {L"DelayedAutoStart"},
    };
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    HANDLE parent, key;
    const WCHAR *leaf;
    unsigned int i;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = refresh_registry_entry( machine, &control_set, FALSE ))) return hr;
    if (FAILED(hr = open_refresh_registry_parent( machine, path, FALSE, &parent, &leaf ))) return hr;

    refresh_registry_attributes( &attr, &name, parent, leaf, wcslen(leaf), OBJ_OPENLINK );
    status = NtOpenKey( &key, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &attr );
    if (!status)
    {
        hr = check_refresh_plain_key( key, &attr, path, ARRAY_SIZE(path) - 1 );
        for (i = 0; SUCCEEDED(hr) && i < ARRAY_SIZE(values); ++i)
        {
            RtlInitUnicodeString( &name, values[i].name );
            hr = check_refresh_registry_value( key, &name, values[i].type, values[i].value, values[i].size );
            if (FAILED(hr)) WARN( "Unexpected MountMgr value %s, hr %#lx\n", debugstr_w(values[i].name), hr );
        }
        /* SCM accepts missing display metadata, but fails to load the
         * service if a present display value has a type other than REG_SZ. */
        for (i = 0; SUCCEEDED(hr) && i < ARRAY_SIZE(optional_strings); ++i)
        {
            hr = check_refresh_optional_registry_string( key, optional_strings[i] );
            if (FAILED(hr)) WARN( "Unexpected MountMgr value %s, hr %#lx\n", debugstr_w(optional_strings[i]), hr );
        }
        NtClose( key );
    }
    else hr = refresh_registry_status( status );
    NtClose( parent );
    return hr;
}

/* This writer runs only in a disposable, exclusively owned AMD64 stage.
 * A failed row prevents use of the entire stage. */
HRESULT WINAPI __wine_setupapi_refresh_preinstall_registry( HINF inf )
{
    enum { row_count = 57 };
    struct refresh_registry_row *rows;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name;
    unsigned int i;
    HANDLE machine;
    NTSTATUS status;
    HRESULT hr;

    if (!(rows = calloc( row_count, sizeof(*rows) ))) return E_OUTOFMEMORY;
    if (!get_refresh_registry_rows( inf, rows, row_count ))
    {
        free( rows );
        return HRESULT_FROM_WIN32( ERROR_INVALID_DATA );
    }

    refresh_registry_attributes( &attr, &name, NULL, refresh_machine, ARRAY_SIZE(refresh_machine) - 1,
                                 OBJ_OPENLINK );
    status = NtOpenKey( &machine, KEY_QUERY_VALUE | KEY_CREATE_SUB_KEY | KEY_WOW64_64KEY, &attr );
    hr = refresh_registry_status( status );
    if (!status)
    {
        hr = check_refresh_plain_key( machine, &attr, refresh_machine, ARRAY_SIZE(refresh_machine) - 1 );
        if (SUCCEEDED(hr) && FAILED(hr = check_refresh_mountmgr( machine )))
            WARN( "Cannot preserve MountMgr configuration, hr %#lx\n", hr );
        for (i = 0; SUCCEEDED(hr) && i < row_count; ++i)
        {
            hr = refresh_registry_entry( machine, &rows[i], TRUE );
            if (FAILED(hr)) WARN( "Cannot refresh %s, hr %#lx\n", debugstr_w(rows[i].source), hr );
        }
        NtClose( machine );
    }
    free( rows );
    return hr;
}


/***********************************************************************
 *		InstallHinfSectionW  (SETUPAPI.@)
 *
 * NOTE: 'cmdline' is <section> <mode> <path> from
 *   RUNDLL32.EXE SETUPAPI.DLL,InstallHinfSection <section> <mode> <path>
 */
void WINAPI InstallHinfSectionW( HWND hwnd, HINSTANCE handle, LPCWSTR cmdline, INT show )
{
    struct install_section_callback_info info = { .hwnd = hwnd, .callback = SetupDefaultQueueCallbackW };
    WCHAR *s, *path, section[MAX_PATH + ARRAY_SIZE( L".Services" )];
    UINT mode;
    HINF hinf;

    TRACE("hwnd %p, handle %p, cmdline %s\n", hwnd, handle, debugstr_w(cmdline));

    lstrcpynW( section, cmdline, MAX_PATH );

    if (!(s = wcschr( section, ' ' ))) return;
    *s++ = 0;
    while (*s == ' ') s++;
    mode = wcstol( s, NULL, 10 );

    /* quoted paths are not allowed on native, the rest of the command line is taken as the path */
    if (!(s = wcschr( s, ' ' ))) return;
    while (*s == ' ') s++;
    path = s;

    hinf = SetupOpenInfFileW( path, NULL, INF_STYLE_WIN4, NULL );
    if (hinf == INVALID_HANDLE_VALUE) return;

    SetupDiGetActualSectionToInstallW( hinf, section, section, ARRAY_SIZE(section), NULL, NULL );
    TRACE( "using section %s\n", debugstr_w(section) );

    iterate_section_fields( hinf, section, L"Include", include_callback, NULL );

    info.callback_context = SetupInitDefaultQueueCallback( hwnd );
    install_section_callback( hinf, section, &info );
    iterate_section_fields( hinf, section, L"Needs", install_section_callback, &info );
    SetupTermDefaultQueueCallback( info.callback_context );
    lstrcatW( section, L".Services" );
    SetupInstallServicesFromInfSectionW( hinf, section, 0 );
    SetupCloseInfFile( hinf );

    /* FIXME: should check the mode and maybe reboot */
    /* there isn't much point in doing that since we */
    /* don't yet handle deferred file copies anyway. */
    if (mode & 7) TRACE( "should consider reboot, mode %u\n", mode );
}


/***********************************************************************
 *		InstallHinfSectionA  (SETUPAPI.@)
 */
void WINAPI InstallHinfSectionA( HWND hwnd, HINSTANCE handle, LPCSTR cmdline, INT show )
{
    UNICODE_STRING cmdlineW;

    if (RtlCreateUnicodeStringFromAsciiz( &cmdlineW, cmdline ))
    {
        InstallHinfSectionW( hwnd, handle, cmdlineW.Buffer, show );
        RtlFreeUnicodeString( &cmdlineW );
    }
}


/***********************************************************************
 *            add_service
 *
 * Create a new service. Helper for SetupInstallServicesFromInfSectionW.
 */
static BOOL add_service( SC_HANDLE scm, HINF hinf, const WCHAR *name, const WCHAR *section, DWORD flags )
{
    struct registry_callback_info info;
    SC_HANDLE service;
    INFCONTEXT context;
    SERVICE_DESCRIPTIONW descr;
    WCHAR *display_name, *start_name, *load_order, *binary_path;
    INT service_type = 0, start_type = 0, error_control = 0;
    DWORD size;
    HKEY hkey;

    /* first the mandatory fields */

    if (!SetupFindFirstLineW( hinf, section, L"ServiceType", &context ) ||
        !SetupGetIntField( &context, 1, &service_type ))
    {
        SetLastError( ERROR_BAD_SERVICE_INSTALLSECT );
        return FALSE;
    }
    if (!SetupFindFirstLineW( hinf, section, L"StartType", &context ) ||
        !SetupGetIntField( &context, 1, &start_type ))
    {
        SetLastError( ERROR_BAD_SERVICE_INSTALLSECT );
        return FALSE;
    }
    if (!SetupFindFirstLineW( hinf, section, L"ErrorControl", &context ) ||
        !SetupGetIntField( &context, 1, &error_control ))
    {
        SetLastError( ERROR_BAD_SERVICE_INSTALLSECT );
        return FALSE;
    }
    if (!(binary_path = dup_section_line_field( hinf, section, L"ServiceBinary", 1 )))
    {
        SetLastError( ERROR_BAD_SERVICE_INSTALLSECT );
        return FALSE;
    }

    /* now the optional fields */

    display_name = dup_section_line_field( hinf, section, L"DisplayName", 1 );
    start_name = dup_section_line_field( hinf, section, L"StartName", 1 );
    load_order = dup_section_line_field( hinf, section, L"LoadOrderGroup", 1 );
    descr.lpDescription = dup_section_line_field( hinf, section, L"Description", 1 );

    /* FIXME: Dependencies field */
    /* FIXME: Security field */

    TRACE( "service %s display %s type %x start %x error %x binary %s order %s startname %s flags %lx\n",
           debugstr_w(name), debugstr_w(display_name), service_type, start_type, error_control,
           debugstr_w(binary_path), debugstr_w(load_order), debugstr_w(start_name), flags );

    service = CreateServiceW( scm, name, display_name, SERVICE_ALL_ACCESS,
                              service_type, start_type, error_control, binary_path,
                              load_order, NULL, NULL, start_name, NULL );
    if (service)
    {
        if (descr.lpDescription) ChangeServiceConfig2W( service, SERVICE_CONFIG_DESCRIPTION, &descr );
    }
    else
    {
        if (GetLastError() != ERROR_SERVICE_EXISTS) goto done;
        service = OpenServiceW( scm, name, SERVICE_QUERY_CONFIG|SERVICE_CHANGE_CONFIG|SERVICE_START );
        if (!service) goto done;

        if (flags & (SPSVCINST_NOCLOBBER_DISPLAYNAME | SPSVCINST_NOCLOBBER_STARTTYPE |
                     SPSVCINST_NOCLOBBER_ERRORCONTROL | SPSVCINST_NOCLOBBER_LOADORDERGROUP))
        {
            QUERY_SERVICE_CONFIGW *config = NULL;

            if (!QueryServiceConfigW( service, NULL, 0, &size ) &&
                GetLastError() == ERROR_INSUFFICIENT_BUFFER)
                config = malloc( size );
            if (config && QueryServiceConfigW( service, config, size, &size ))
            {
                if (flags & SPSVCINST_NOCLOBBER_STARTTYPE) start_type = config->dwStartType;
                if (flags & SPSVCINST_NOCLOBBER_ERRORCONTROL) error_control = config->dwErrorControl;
                if (flags & SPSVCINST_NOCLOBBER_DISPLAYNAME)
                {
                    free( display_name );
                    display_name = wcsdup( config->lpDisplayName );
                }
                if (flags & SPSVCINST_NOCLOBBER_LOADORDERGROUP)
                {
                    free( load_order );
                    load_order = wcsdup( config->lpLoadOrderGroup );
                }
            }
            free( config );
        }
        TRACE( "changing %s display %s type %x start %x error %x binary %s loadorder %s startname %s\n",
               debugstr_w(name), debugstr_w(display_name), service_type, start_type, error_control,
               debugstr_w(binary_path), debugstr_w(load_order), debugstr_w(start_name) );

        ChangeServiceConfigW( service, service_type, start_type, error_control, binary_path,
                              load_order, NULL, NULL, start_name, NULL, display_name );

        if (!(flags & SPSVCINST_NOCLOBBER_DESCRIPTION))
            ChangeServiceConfig2W( service, SERVICE_CONFIG_DESCRIPTION, &descr );
    }

    /* execute the AddReg, DelReg and BitReg entries */

    info.default_root = 0;
    if (!RegOpenKeyW( HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Services", &hkey ))
    {
        RegOpenKeyW( hkey, name, &info.default_root );
        RegCloseKey( hkey );
    }
    if (info.default_root)
    {
        info.delete = TRUE;
        iterate_section_fields( hinf, section, L"DelReg", registry_callback, &info );
        info.delete = FALSE;
        iterate_section_fields( hinf, section, L"AddReg", registry_callback, &info );
        RegCloseKey( info.default_root );
    }
    iterate_section_fields( hinf, section, L"BitReg", bitreg_callback, NULL );

    if (flags & SPSVCINST_STARTSERVICE) StartServiceW( service, 0, NULL );
    CloseServiceHandle( service );

done:
    if (!service) WARN( "failed err %lu\n", GetLastError() );
    free( binary_path );
    free( display_name );
    free( start_name );
    free( load_order );
    free( descr.lpDescription );
    return service != 0;
}


/***********************************************************************
 *            del_service
 *
 * Delete service. Helper for SetupInstallServicesFromInfSectionW.
 */
static BOOL del_service( SC_HANDLE scm, HINF hinf, const WCHAR *name, DWORD flags )
{
    BOOL ret;
    SC_HANDLE service;
    SERVICE_STATUS status;

    if (!(service = OpenServiceW( scm, name, SERVICE_STOP | DELETE )))
    {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) return TRUE;
        WARN( "cannot open %s err %lu\n", debugstr_w(name), GetLastError() );
        return FALSE;
    }
    if (flags & SPSVCINST_STOPSERVICE) ControlService( service, SERVICE_CONTROL_STOP, &status );
    TRACE( "deleting %s\n", debugstr_w(name) );
    ret = DeleteService( service );
    CloseServiceHandle( service );
    return ret;
}


/***********************************************************************
 *              SetupInstallServicesFromInfSectionW  (SETUPAPI.@)
 */
BOOL WINAPI SetupInstallServicesFromInfSectionW( HINF hinf, PCWSTR section, DWORD flags )
{
    WCHAR service_name[MAX_INF_STRING_LENGTH];
    WCHAR service_section[MAX_INF_STRING_LENGTH];
    SC_HANDLE scm;
    INFCONTEXT context;
    INT section_flags;
    BOOL ret = TRUE;

    if (!SetupFindFirstLineW( hinf, section, NULL, &context ))
    {
        SetLastError( ERROR_SECTION_NOT_FOUND );
        return FALSE;
    }
    if (!(scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_ALL_ACCESS ))) return FALSE;

    if (SetupFindFirstLineW( hinf, section, L"AddService", &context ))
    {
        do
        {
            if (!SetupGetStringFieldW( &context, 1, service_name, MAX_INF_STRING_LENGTH, NULL ))
                continue;
            if (!SetupGetIntField( &context, 2, &section_flags )) section_flags = 0;
            if (!SetupGetStringFieldW( &context, 3, service_section, MAX_INF_STRING_LENGTH, NULL ))
                continue;
            if (!(ret = add_service( scm, hinf, service_name, service_section, section_flags | flags )))
                goto done;
        } while (SetupFindNextMatchLineW( &context, L"AddService", &context ));
    }

    if (SetupFindFirstLineW( hinf, section, L"DelService", &context ))
    {
        do
        {
            if (!SetupGetStringFieldW( &context, 1, service_name, MAX_INF_STRING_LENGTH, NULL ))
                continue;
            if (!SetupGetIntField( &context, 2, &section_flags )) section_flags = 0;
            if (!(ret = del_service( scm, hinf, service_name, section_flags | flags ))) goto done;
        } while (SetupFindNextMatchLineW( &context, L"DelService", &context ));
    }
    if (ret) SetLastError( ERROR_SUCCESS );
 done:
    CloseServiceHandle( scm );
    return ret;
}


/***********************************************************************
 *              SetupInstallServicesFromInfSectionA  (SETUPAPI.@)
 */
BOOL WINAPI SetupInstallServicesFromInfSectionA( HINF Inf, PCSTR SectionName, DWORD Flags)
{
    UNICODE_STRING SectionNameW;
    BOOL ret = FALSE;

    if (RtlCreateUnicodeStringFromAsciiz( &SectionNameW, SectionName ))
    {
        ret = SetupInstallServicesFromInfSectionW( Inf, SectionNameW.Buffer, Flags );
        RtlFreeUnicodeString( &SectionNameW );
    }
    else
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );

    return ret;
}


/***********************************************************************
 *              SetupGetInfFileListA  (SETUPAPI.@)
 */
BOOL WINAPI SetupGetInfFileListA(PCSTR dir, DWORD style, PSTR buffer,
                                 DWORD insize, PDWORD outsize)
{
    UNICODE_STRING dirW;
    PWSTR bufferW = NULL;
    BOOL ret = FALSE;
    DWORD outsizeA, outsizeW;

    if ( dir )
        RtlCreateUnicodeStringFromAsciiz( &dirW, dir );
    else
        dirW.Buffer = NULL;

    if ( buffer )
        bufferW = malloc( insize * sizeof( WCHAR ));

    ret = SetupGetInfFileListW( dirW.Buffer, style, bufferW, insize, &outsizeW);

    if ( ret )
    {
        outsizeA = WideCharToMultiByte( CP_ACP, 0, bufferW, outsizeW,
                                        buffer, insize, NULL, NULL);
        if ( outsize ) *outsize = outsizeA;
    }

    free( bufferW );
    RtlFreeUnicodeString( &dirW );
    return ret;
}


/***********************************************************************
 *              SetupGetInfFileListW  (SETUPAPI.@)
 */
BOOL WINAPI SetupGetInfFileListW(PCWSTR dir, DWORD style, PWSTR buffer,
                                 DWORD insize, PDWORD outsize)
{
    WCHAR *filter, *fullname = NULL, *ptr = buffer;
    DWORD dir_len, name_len = 20, size ;
    WIN32_FIND_DATAW finddata;
    HANDLE hdl;
    if (style & ~( INF_STYLE_OLDNT | INF_STYLE_WIN4 |
                   INF_STYLE_CACHE_ENABLE | INF_STYLE_CACHE_DISABLE ))
    {
        FIXME( "unknown inf_style(s) 0x%lx\n",
               style & ~( INF_STYLE_OLDNT | INF_STYLE_WIN4 |
                         INF_STYLE_CACHE_ENABLE | INF_STYLE_CACHE_DISABLE ));
        if( outsize ) *outsize = 1;
        return TRUE;
    }
    if ((style & ( INF_STYLE_OLDNT | INF_STYLE_WIN4 )) == INF_STYLE_NONE)
    {
        FIXME( "inf_style INF_STYLE_NONE not handled\n" );
        if( outsize ) *outsize = 1;
        return TRUE;
    }
    if (style & ( INF_STYLE_CACHE_ENABLE | INF_STYLE_CACHE_DISABLE ))
        FIXME("ignored inf_style(s) %s %s\n",
              ( style & INF_STYLE_CACHE_ENABLE  ) ? "INF_STYLE_CACHE_ENABLE"  : "",
              ( style & INF_STYLE_CACHE_DISABLE ) ? "INF_STYLE_CACHE_DISABLE" : "");
    if( dir )
    {
        DWORD att;
        DWORD msize;
        dir_len = lstrlenW( dir );
        if ( !dir_len ) return FALSE;
        msize = ( 7 + dir_len )  * sizeof( WCHAR ); /* \\*.inf\0 */
        filter = malloc( msize );
        if( !filter )
        {
            SetLastError( ERROR_NOT_ENOUGH_MEMORY );
            return FALSE;
        }
        lstrcpyW( filter, dir );
        if ( '\\' == filter[dir_len - 1] )
            filter[--dir_len] = 0;

        att = GetFileAttributesW( filter );
        if (att != INVALID_FILE_ATTRIBUTES && !(att & FILE_ATTRIBUTE_DIRECTORY))
        {
            free( filter );
            SetLastError( ERROR_DIRECTORY );
            return FALSE;
        }
    }
    else
    {
        DWORD msize;
        dir_len = GetWindowsDirectoryW( NULL, 0 );
        msize = ( 7 + 4 + dir_len ) * sizeof( WCHAR );
        filter = malloc( msize );
        if( !filter )
        {
            SetLastError( ERROR_NOT_ENOUGH_MEMORY );
            return FALSE;
        }
        GetWindowsDirectoryW( filter, msize );
        lstrcatW( filter, L"\\inf" );
    }
    lstrcatW( filter, L"\\*.inf" );

    hdl = FindFirstFileW( filter , &finddata );
    if ( hdl == INVALID_HANDLE_VALUE )
    {
        if( outsize ) *outsize = 1;
        free( filter );
        return TRUE;
    }
    size = 1;
    do
    {
        WCHAR signature[ MAX_PATH ];
        BOOL valid = FALSE;
        DWORD len = lstrlenW( finddata.cFileName );
        if (!fullname || ( name_len < len ))
        {
            name_len = ( name_len < len ) ? len : name_len;
            free( fullname );
            fullname = malloc( (2 + dir_len + name_len) * sizeof( WCHAR ) );
            if( !fullname )
            {
                FindClose( hdl );
                free( filter );
                SetLastError( ERROR_NOT_ENOUGH_MEMORY );
                return FALSE;
            }
            lstrcpyW( fullname, filter );
        }
        fullname[ dir_len + 1] = 0; /* keep '\\' */
        lstrcatW( fullname, finddata.cFileName );
        if (!GetPrivateProfileStringW( L"Version", L"Signature", NULL, signature, MAX_PATH, fullname ))
            signature[0] = 0;
        if( INF_STYLE_OLDNT & style )
            valid = wcsicmp( L"$Chicago$", signature ) && wcsicmp( L"$WINDOWS NT$", signature );
        if( INF_STYLE_WIN4 & style )
            valid = valid || !wcsicmp( L"$Chicago$", signature ) ||
                    !wcsicmp( L"$WINDOWS NT$", signature );
        if( valid )
        {
            size += 1 + lstrlenW( finddata.cFileName );
            if( ptr && insize >= size )
            {
                lstrcpyW( ptr, finddata.cFileName );
                ptr += 1 + lstrlenW( finddata.cFileName );
                *ptr = 0;
            }
        }
    }
    while( FindNextFileW( hdl, &finddata ));
    FindClose( hdl );

    free( fullname );
    free( filter );
    if( outsize ) *outsize = size;
    return TRUE;
}
