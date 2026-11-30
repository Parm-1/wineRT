/*
 * Wine-private process startup image binding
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

#ifndef __WINE_STARTUP_IMAGE_H
#define __WINE_STARTUP_IMAGE_H

/* NtCreateUserProcess input. ValuePtr is a borrowed file handle with read
 * access, kept live by the caller for the duration of the call. The child
 * still has to open the executable with its own access and share checks. */
#define PS_ATTRIBUTE_WINE_STARTUP_IMAGE (0x80000000 | PS_ATTRIBUTE_INPUT)
/* KernelBase's bridge carries the retained handle into NtCreateUserProcess. */
#define PROC_THREAD_ATTRIBUTE_WINE_STARTUP_IMAGE (0x80000000 | PROC_THREAD_ATTRIBUTE_INPUT | 30)

#endif
