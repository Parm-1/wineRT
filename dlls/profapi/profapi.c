/*
 * Profile APIs
 *
 * Copyright 2026 OpenAI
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
#include <stdlib.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winreg.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(profapi);

HRESULT WINAPI GetAppContainerRegistryHandleFromName(const WCHAR *name,
        const WCHAR *child_name, const WCHAR *relative_path, REGSAM access,
        HKEY *key)
{
    static const WCHAR prefix[] =
            L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Storage\\";
    static const WCHAR children[] = L"\\Children\\";
    SIZE_T name_len, child_len = 0, relative_len = 0, length;
    WCHAR *path, *next;
    HKEY current_user;
    LSTATUS status;

    TRACE("name %s, child_name %s, relative_path %s, access %#lx, key %p\n",
            debugstr_w(name), debugstr_w(child_name), debugstr_w(relative_path),
            access, key);

    if (!name || !key) return E_INVALIDARG;
    *key = NULL;

    name_len = lstrlenW(name);
    if (child_name) child_len = lstrlenW(child_name);
    if (relative_path) relative_len = lstrlenW(relative_path);
    length = ARRAY_SIZE(prefix) + name_len;
    if (child_name) length += ARRAY_SIZE(children) - 1 + child_len;
    if (relative_path) length += 1 + relative_len;
    if (length > ~(SIZE_T)0 / sizeof(*path)) return E_OUTOFMEMORY;

    if (!(path = malloc(length * sizeof(*path)))) return E_OUTOFMEMORY;
    memcpy(path, prefix, (ARRAY_SIZE(prefix) - 1) * sizeof(*path));
    next = path + ARRAY_SIZE(prefix) - 1;
    memcpy(next, name, name_len * sizeof(*path));
    next += name_len;
    if (child_name)
    {
        memcpy(next, children, (ARRAY_SIZE(children) - 1) * sizeof(*path));
        next += ARRAY_SIZE(children) - 1;
        memcpy(next, child_name, child_len * sizeof(*path));
        next += child_len;
    }
    if (relative_path)
    {
        *next++ = '\\';
        memcpy(next, relative_path, relative_len * sizeof(*path));
        next += relative_len;
    }
    *next = 0;

    status = RegOpenCurrentUser(KEY_READ, &current_user);
    if (!status)
    {
        status = RegOpenKeyExW(current_user, path, 0, access, key);
        RegCloseKey(current_user);
    }
    free(path);
    return HRESULT_FROM_WIN32(status);
}
