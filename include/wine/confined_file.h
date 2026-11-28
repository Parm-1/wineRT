/*
 * Wine-private confined file opens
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
 */

#ifndef __WINE_CONFINED_FILE_H
#define __WINE_CONFINED_FILE_H

/* Private NtOpenFile option. Only existing, read-only opens relative to a
 * held directory are supported. Keep the ordinary file lookup unchanged. */
#define FILE_OPEN_WINE_CONFINED 0x80000000
/* Match the deployment locator's component limit without coupling opens to it. */
#define WINE_CONFINED_PATH_MAX_COMPONENTS 64

static inline BOOL valid_confined_file_open( unsigned int access, unsigned int disposition, unsigned int options )
{
    unsigned int kind = options & (FILE_DIRECTORY_FILE | FILE_NON_DIRECTORY_FILE);
    unsigned int allowed = FILE_GENERIC_READ | (kind == FILE_DIRECTORY_FILE ? FILE_TRAVERSE : 0);

    return disposition == FILE_OPEN && !(access & ~allowed) && (access & SYNCHRONIZE) &&
           (kind == FILE_DIRECTORY_FILE || kind == FILE_NON_DIRECTORY_FILE) &&
           options == (FILE_OPEN_WINE_CONFINED | FILE_SYNCHRONOUS_IO_NONALERT | kind);
}

#endif
