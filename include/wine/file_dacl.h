/*
 * Wine file DACL projection
 *
 * Copyright 2026 Parminder Sandhal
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

#ifndef __WINE_FILE_DACL_H
#define __WINE_FILE_DACL_H

#include <winternl.h>

/* For raw owner/group/DACL queries, convert the ACL as GetSecurityInfo would
 * using the raw parent. A NULL result means the ACL needs no conversion.
 * Use only the returned DACL and free its descriptor with RtlDeleteSecurityObject. */
extern BOOL WINAPI __wine_file_dacl_needs_query_conversion( PSECURITY_DESCRIPTOR current );
extern NTSTATUS WINAPI __wine_convert_file_dacl_for_query( PSECURITY_DESCRIPTOR parent, PSECURITY_DESCRIPTOR current,
                                                           BOOL directory, PSECURITY_DESCRIPTOR *result );

/* Derive a root assignment or a child's inherited DACL from caller-owned
 * descriptors without applying it. Free a successful result with
 * RtlDeleteSecurityObject. Use SE_DACL_AUTO_INHERIT_REQ when applying the
 * derived DACL, as SetSecurityInfo does. */
extern NTSTATUS WINAPI __wine_derive_file_dacl( PSECURITY_DESCRIPTOR parent, PSECURITY_DESCRIPTOR current,
                                              PACL dacl, BOOL directory, PSECURITY_DESCRIPTOR *result );
extern NTSTATUS WINAPI __wine_inherit_file_dacl( PSECURITY_DESCRIPTOR old_parent, PSECURITY_DESCRIPTOR new_parent,
                                               PSECURITY_DESCRIPTOR current, BOOL directory,
                                               PSECURITY_DESCRIPTOR *result );

#endif  /* __WINE_FILE_DACL_H */
