/*
 * Conditional ACE evaluation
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

#ifndef __WINE_SERVER_CONDITION_H
#define __WINE_SERVER_CONDITION_H

#include <stddef.h>
#include "windef.h"

enum condition_result
{
    CONDITION_UNKNOWN = -1,
    CONDITION_FALSE,
    CONDITION_TRUE
};

enum condition_status
{
    CONDITION_SUCCESS,
    CONDITION_INVALID,
    CONDITION_NO_MEMORY,
    CONDITION_UNSUPPORTED
};

enum condition_type
{
    CONDITION_INTEGER,
    CONDITION_BOOLEAN,
    CONDITION_STRING,
    CONDITION_OCTETS,
    CONDITION_SID
};

enum condition_scope
{
    CONDITION_LOCAL = 0xf8,
    CONDITION_USER,
    CONDITION_RESOURCE,
    CONDITION_DEVICE
};

struct condition_value
{
    enum condition_type type;
    union
    {
        struct { ULONGLONG magnitude; int negative; } integer;
        struct { const void *data; size_t size; } bytes;
    } u;
};

struct condition_attribute
{
    const struct condition_value *values;
    size_t count;
    int case_sensitive;
};

struct condition_context
{
    void *data;
    /* Values are borrowed and must remain valid until evaluation returns.
     * Return 1 for a present attribute, 0 for a missing one, -1 on error,
     * or -2 when this context does not implement the requested namespace.
     * Names and string values contain WCHARs, without a trailing NUL. */
    int (*lookup)( void *data, enum condition_scope scope, const WCHAR *name,
                   size_t length, struct condition_attribute *attribute );
    /* Return CONDITION_TRUE/FALSE/UNKNOWN. Device and user SID sets are distinct. */
    enum condition_result (*member)( void *data, int device, const void *sid, size_t size );
    /* Compare length WCHARs with the server's Unicode case mapping. */
    int (*compare)( void *data, const WCHAR *left, const WCHAR *right, size_t length );
};

extern enum condition_status evaluate_condition( const void *data, size_t size,
                                                 const struct condition_context *context,
                                                 enum condition_result *result );

#endif
