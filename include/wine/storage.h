/* Wine internal storage helpers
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

#ifndef __WINE_STORAGE_H
#define __WINE_STORAGE_H

#include <hstring.h>
#include <winbase.h>

struct __x_ABI_CWindows_CStorage_CIStorageFolder;

/* Construct a folder over a captured path without inspecting the filesystem. */
typedef HRESULT (WINAPI wine_create_storage_folder)( HSTRING path, struct __x_ABI_CWindows_CStorage_CIStorageFolder **out );
wine_create_storage_folder __wine_create_storage_folder;

static inline wine_create_storage_folder *wine_get_storage_folder_constructor(void)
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

#endif
