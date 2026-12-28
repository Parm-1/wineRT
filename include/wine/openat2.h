/*
 * Linux file lookup under a held directory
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

#ifndef __WINE_OPENAT2_H
#define __WINE_OPENAT2_H

#include <errno.h>
#ifdef HAVE_LINUX_OPENAT2_H
# include <linux/openat2.h>
#endif

static inline int open_confined_path( int root, const char *path, int flags )
{
#if defined(HAVE_LINUX_OPENAT2_H) && defined(SYS_openat2)
    struct open_how how = { .flags = flags, .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV };
    return syscall( SYS_openat2, root, path, &how, sizeof(how) );
#else
    errno = ENOSYS;
    return -1;
#endif
}

#endif
