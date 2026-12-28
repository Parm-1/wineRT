/*
 * Wine package registration data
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

#ifndef __WINE_APPMODEL_H
#define __WINE_APPMODEL_H

#include <stdio.h>

#ifndef WINE_UNIX_LIB
#include "winreg.h"
#endif
#include <appmodel.h>

/* Each value is a complete, immutable snapshot. RegSetValueEx publishes it in
 * one operation, so readers never see an incomplete registration. Offsets are
 * bytes from the start of the record, not pointers or native Windows layouts. */
#define WINE_PACKAGE_REGISTRY_KEY L"Software\\Wine\\AppModel\\Packages"
/* The persisted package catalog is shared by sessions in one prefix. */
#define WINE_PACKAGE_DEPLOYMENT_MUTEX L"Global\\__WINE_APPX_DEPLOYMENT_MUTEX__"
#define WINE_PACKAGE_DATA_VERSION 1
#define WINE_PACKAGE_DATA_VERSION_2 2
#define WINE_PACKAGE_DATA_VERSION_3 3
#define WINE_PACKAGE_DATA_VERSION_4 4
#define WINE_PACKAGE_DATA_VERSION_5 5
#define WINE_PACKAGE_FLAG_FRAMEWORK 0x1
#define WINE_PACKAGE_FLAG_IMPLICIT  0x2

/* The Windows 10 foundation Applications schema allows 1 to 100 Application
 * elements. Apply its upper bound to the private V4 application table.
 * https://learn.microsoft.com/en-us/uwp/schemas/appxpackage/uapmanifestschema/element-f-applications
 */
#define WINE_PACKAGE_V4_MAX_APPLICATIONS 100

struct wine_package_application
{
    unsigned int id;
    unsigned int executable;
    unsigned int entry_point;
};

struct wine_package_dependency
{
    UINT32 name;
    UINT32 publisher;
    UINT32 minimum_version_low;
    UINT32 minimum_version_high;
};

#define WINE_PACKAGE_EXTENSION_COM_EXE_SERVER 1

struct wine_package_extension
{
    UINT32 type;
    UINT32 application_index;
    UINT32 application_id;
    GUID clsid;
    UINT32 executable;
    UINT32 arguments;
    UINT32 server_display_name;
    UINT32 class_display_name;
};

C_ASSERT(sizeof(struct wine_package_extension) == 44);

#define WINE_PACKAGE_V5_MAX_SIZE (1024 * 1024)
#define WINE_PACKAGE_V5_MAX_EXTENSIONS 1024
#define WINE_PACKAGE_V5_MAX_DEPENDENCIES 128
#define WINE_PACKAGE_EXTENSION_PACKAGE_SCOPE (~(UINT32)0)

struct wine_package_extension_entry
{
    UINT32 type;
    UINT32 owner_index;
    UINT32 payload_offset;
    UINT32 payload_size;
};

C_ASSERT(sizeof(struct wine_package_extension_entry) == 16);

struct wine_package_data
{
    unsigned int format;
    unsigned int size;
    unsigned int architecture;
    unsigned int application_count;
    ULONGLONG version;
    unsigned int name;
    unsigned int publisher;
    unsigned int publisher_id;
    unsigned int resource_id;
    unsigned int path;
    struct wine_package_application applications[1];
};

/* Optional loose-manifest metadata follows the last V1/V3 string. The
 * UTF-16 filename is followed by this footer, copied without alignment
 * assumptions. Old writers end the record with a UTF-16 NUL. */
#define WINE_PACKAGE_MANIFEST_TRAILER_VERSION 1
#define WINE_PACKAGE_MANIFEST_TRAILER_TAG 0x5453464d
#define WINE_PACKAGE_MANIFEST_TRAILER_END 0xa1f1d3e5

struct wine_package_manifest_trailer
{
    UINT32 offset;
    UINT32 version;
    UINT32 tag;
    UINT32 end;
};

C_ASSERT(sizeof(struct wine_package_manifest_trailer) == 16);

static inline BOOL wine_package_has_dependency_table( const struct wine_package_data *data )
{
    return data->format == WINE_PACKAGE_DATA_VERSION_3 || data->format == WINE_PACKAGE_DATA_VERSION_4 ||
           data->format == WINE_PACKAGE_DATA_VERSION_5;
}

static inline const struct wine_package_dependency *wine_package_dependencies( const struct wine_package_data *data,
                                                                               UINT32 *count )
{
    const BYTE *bytes = (const BYTE *)data;
    SIZE_T offset = offsetof(struct wine_package_data, applications);
    UINT32 entries;

    *count = 0;
    if (!wine_package_has_dependency_table( data ) || data->size < offset + sizeof(entries) ||
        !data->application_count || data->application_count > (data->size - offset - sizeof(entries)) /
        sizeof(data->applications[0])) return NULL;
    offset += data->application_count * sizeof(data->applications[0]);
    memcpy( &entries, bytes + offset, sizeof(entries) );
    offset += sizeof(entries);
    if ((!entries && data->format == WINE_PACKAGE_DATA_VERSION_3) ||
        entries > (data->size - offset) / sizeof(struct wine_package_dependency)) return NULL;
    *count = entries;
    return (const struct wine_package_dependency *)(bytes + offset);
}

/* A V4 package may contain zero dependencies. V1 and V2 have no table. */
static inline BOOL wine_package_has_dependencies( const struct wine_package_data *data )
{
    UINT32 count;

    wine_package_dependencies( data, &count );
    return count != 0;
}

static inline const struct wine_package_extension *wine_package_extension( const struct wine_package_data *data )
{
    const struct wine_package_dependency *dependencies;
    SIZE_T offset;
    UINT32 count;

    if (data->format != WINE_PACKAGE_DATA_VERSION_4 ||
        !(dependencies = wine_package_dependencies( data, &count ))) return NULL;
    offset = (const BYTE *)(dependencies + count) - (const BYTE *)data;
    if (sizeof(struct wine_package_extension) > data->size - offset) return NULL;
    return (const struct wine_package_extension *)((const BYTE *)data + offset);
}

static inline const struct wine_package_extension_entry *wine_package_extension_table(
        const struct wine_package_data *data, UINT32 *count )
{
    const struct wine_package_dependency *dependencies;
    const BYTE *bytes = (const BYTE *)data;
    SIZE_T offset;
    UINT32 entries;

    *count = 0;
    if (data->format != WINE_PACKAGE_DATA_VERSION_5 || data->size > WINE_PACKAGE_V5_MAX_SIZE ||
        data->application_count > WINE_PACKAGE_V4_MAX_APPLICATIONS ||
        !(dependencies = wine_package_dependencies( data, &entries )) ||
        entries > WINE_PACKAGE_V5_MAX_DEPENDENCIES) return NULL;
    offset = (const BYTE *)(dependencies + entries) - bytes;
    if (data->size - offset < sizeof(entries)) return NULL;
    memcpy( &entries, bytes + offset, sizeof(entries) );
    offset += sizeof(entries);
    if (!entries || entries > WINE_PACKAGE_V5_MAX_EXTENSIONS ||
        entries > (data->size - offset) / sizeof(struct wine_package_extension_entry)) return NULL;
    *count = entries;
    return (const struct wine_package_extension_entry *)(bytes + offset);
}

static inline SIZE_T wine_package_v5_strings_start( const struct wine_package_data *data )
{
    const struct wine_package_extension_entry *entries;
    SIZE_T offset;
    UINT32 count, i;

    if (!(entries = wine_package_extension_table( data, &count ))) return 0;
    offset = (const BYTE *)(entries + count) - (const BYTE *)data;
    for (i = 0; i < count; ++i)
    {
        if (entries[i].payload_offset != offset || !entries[i].payload_size ||
            entries[i].payload_size % sizeof(UINT32) || entries[i].payload_size > data->size - offset) return 0;
        offset += entries[i].payload_size;
    }
    return offset;
}

/* The V2 flags word follows the fixed data header. */
static inline UINT32 wine_package_framework_flags( const struct wine_package_data *data )
{
    UINT32 flags;
    memcpy( &flags, (const BYTE *)data + offsetof(struct wine_package_data, applications), sizeof(flags) );
    return flags;
}

/* V1 has an application table followed by strings. V2 stores only a flags word
 * before the strings. V3 keeps the v1 application table and appends a UINT32
 * dependency count and its four-byte-aligned entries before the strings.
 * V4 permits a zero dependency count and adds one typed extension before its
 * strings. V5 stores an extension directory and its typed payloads before
 * the strings. Zero represents an absent optional string in both formats. */
static inline SIZE_T wine_package_strings_start( const struct wine_package_data *data )
{
    const struct wine_package_dependency *dependencies;
    const struct wine_package_extension *extension;
    SIZE_T start = offsetof(struct wine_package_data, applications);
    UINT32 count;
    UINT32 flags;

    if (data->size < start) return 0;
    switch (data->format)
    {
    case WINE_PACKAGE_DATA_VERSION:
        if (data->application_count > (data->size - start) / sizeof(data->applications[0])) return 0;
        return start + data->application_count * sizeof(data->applications[0]);
    case WINE_PACKAGE_DATA_VERSION_2:
        if (data->application_count || data->size - start < sizeof(flags)) return 0;
        flags = wine_package_framework_flags( data );
        if (flags != WINE_PACKAGE_FLAG_FRAMEWORK &&
            flags != (WINE_PACKAGE_FLAG_FRAMEWORK | WINE_PACKAGE_FLAG_IMPLICIT)) return 0;
        return start + sizeof(flags);
    case WINE_PACKAGE_DATA_VERSION_3:
        if (!(dependencies = wine_package_dependencies( data, &count ))) return 0;
        return (const BYTE *)(dependencies + count) - (const BYTE *)data;
    case WINE_PACKAGE_DATA_VERSION_4:
        if (!(extension = wine_package_extension( data ))) return 0;
        return (const BYTE *)(extension + 1) - (const BYTE *)data;
    case WINE_PACKAGE_DATA_VERSION_5:
        return wine_package_v5_strings_start( data );
    default:
        return 0;
    }
}

/* Call only for a validated snapshot, as with other snapshot field access. */
static inline BOOL wine_package_is_framework( const struct wine_package_data *data )
{
    return data->format == WINE_PACKAGE_DATA_VERSION_2;
}

static inline BOOL wine_package_is_implicit( const struct wine_package_data *data )
{
    return wine_package_is_framework( data ) && (wine_package_framework_flags( data ) & WINE_PACKAGE_FLAG_IMPLICIT);
}

static inline const WCHAR *wine_package_string_at( const struct wine_package_data *data, SIZE_T start,
                                                   unsigned int offset )
{
    const WCHAR *str, *end;

    if (!start || offset < start || offset >= data->size || offset % sizeof(WCHAR) ||
        data->size % sizeof(WCHAR)) return NULL;
    str = (const WCHAR *)((const BYTE *)data + offset);
    end = (const WCHAR *)((const BYTE *)data + data->size);
    while (str < end) if (!*str++) return (const WCHAR *)((const BYTE *)data + offset);
    return NULL;
}

static inline const WCHAR *wine_package_string( const struct wine_package_data *data, unsigned int offset )
{
    return wine_package_string_at( data, wine_package_strings_start( data ), offset );
}

static inline void wine_package_fill_id( const struct wine_package_data *data, PACKAGE_ID *id )
{
    id->reserved = 0;
    id->processorArchitecture = data->architecture;
    id->version.Version = data->version;
    id->name = (WCHAR *)wine_package_string( data, data->name );
    id->publisher = (WCHAR *)wine_package_string( data, data->publisher );
    id->resourceId = (WCHAR *)wine_package_string( data, data->resource_id );
    id->publisherId = (WCHAR *)wine_package_string( data, data->publisher_id );
}

/* UTF-16 helpers also used by the Unix server transport validator. */
static inline SIZE_T wine_package_strlen( const WCHAR *s )
{
    const WCHAR *end = s;
    while (*end) ++end;
    return end - s;
}

static inline int wine_package_ascii_compare( const WCHAR *s, const char *ascii, SIZE_T count )
{
    while (count--)
    {
        unsigned int a = *s++, b = (unsigned char)*ascii++;
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return a < b ? -1 : 1;
        if (!a) return 0;
    }
    return 0;
}

static inline BOOL wine_package_names_equal( const WCHAR *left, const WCHAR *right )
{
    unsigned int a, b;

    do
    {
        a = *left++;
        b = *right++;
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return FALSE;
    } while (a);
    return TRUE;
}

static inline BOOL wine_package_matches_dependency( const struct wine_package_data *package,
        const struct wine_package_dependency *dependency, const struct wine_package_data *framework )
{
    const WCHAR *publisher, *expected;
    ULONGLONG minimum = ((ULONGLONG)dependency->minimum_version_high << 32) | dependency->minimum_version_low;

    if (framework->version < minimum || !wine_package_names_equal( wine_package_string( framework, framework->name ),
        wine_package_string( package, dependency->name ) )) return FALSE;
    publisher = wine_package_string( framework, framework->publisher );
    expected = wine_package_string( package, dependency->publisher );
    while (*publisher && *publisher == *expected) { ++publisher; ++expected; }
    return *publisher == *expected;
}

enum wine_package_dependency_match
{
    WINE_PACKAGE_DEPENDENCY_NONE,
    WINE_PACKAGE_DEPENDENCY_CONCRETE,
    WINE_PACKAGE_DEPENDENCY_UNSUPPORTED,
};

static inline enum wine_package_dependency_match wine_package_dependency_match(
        const struct wine_package_data *package, const struct wine_package_dependency *dependency,
        const struct wine_package_data *framework )
{
    if (!wine_package_is_framework( framework ) ||
        (framework->architecture != package->architecture && framework->architecture != PROCESSOR_ARCHITECTURE_NEUTRAL) ||
        !wine_package_matches_dependency( package, dependency, framework )) return WINE_PACKAGE_DEPENDENCY_NONE;

    /* These candidates require selection rules beyond the concrete singleton. */
    if (framework->architecture == PROCESSOR_ARCHITECTURE_NEUTRAL ||
        *wine_package_string( framework, framework->resource_id )) return WINE_PACKAGE_DEPENDENCY_UNSUPPORTED;
    return WINE_PACKAGE_DEPENDENCY_CONCRETE;
}

static inline BOOL wine_package_valid_name( const WCHAR *str, UINT min, UINT max )
{
    UINT len = wine_package_strlen( str );

    if (len < min || len > max) return FALSE;
    for (; *str; ++str)
        if (!(*str >= 'a' && *str <= 'z') && !(*str >= 'A' && *str <= 'Z') &&
            !(*str >= '0' && *str <= '9') && *str != '.' && *str != '-') return FALSE;
    return TRUE;
}

/* Documented Package String rules for new manifest Name/ResourceId and public
 * identity input. Keep wine_package_valid_name() for v1 snapshots so records
 * produced before strict manifest validation remain readable and removable.
 * https://learn.microsoft.com/windows/apps/desktop/modernize/package-identity-overview
 */
static inline BOOL wine_package_valid_string( const WCHAR *str, UINT min, UINT max )
{
    static const char *reserved[] = {"con", "prn", "aux", "nul"};
    const WCHAR *p;
    UINT i, len = wine_package_strlen( str );

    if (!wine_package_valid_name( str, min, max )) return FALSE;
    if (!len) return TRUE;
    if (str[len - 1] == '.' || !wine_package_ascii_compare( str, "xn--", 4 )) return FALSE;
    for (p = str; *p; ++p)
        if (*p == '.' && !wine_package_ascii_compare( p, ".xn--", 5 )) return FALSE;
    for (i = 0; i < ARRAY_SIZE(reserved); ++i)
        if (!wine_package_ascii_compare( str, reserved[i], 3 ) && (!str[3] || str[3] == '.')) return FALSE;
    if (len >= 4 && (!wine_package_ascii_compare( str, "com", 3 ) || !wine_package_ascii_compare( str, "lpt", 3 )) &&
        str[3] >= '1' && str[3] <= '9' && (!str[4] || str[4] == '.')) return FALSE;
    return TRUE;
}

static inline BOOL wine_package_valid_executable( const WCHAR *path )
{
    const WCHAR *start, *end;
    UINT len = wine_package_strlen( path );

    if (len < 5 || len > 256 || wine_package_ascii_compare( path + len - 4, ".exe", 5 ) ||
        path[0] == '/' || path[0] == '\\') return FALSE;
    for (start = path; *start; ++start)
        if (*start < 128 && strchr( "<>:\"|?*", *start )) return FALSE;
    for (start = path; *start; start = *end ? end + 1 : end)
    {
        for (end = start; *end && *end != '/' && *end != '\\'; ++end) {}
        if (end == start || (end - start == 1 && *start == '.') ||
            (end - start == 2 && start[0] == '.' && start[1] == '.')) return FALSE;
    }
    return TRUE;
}

static inline BOOL wine_package_valid_manifest_filename( const WCHAR *filename )
{
    static const char *const devices[] = {"aux", "con", "nul", "prn", "conin$", "conout$"};
    SIZE_T base, len;
    const WCHAR *p;
    unsigned int i;

    for (p = filename; *p; ++p)
        if (*p < 32 || (*p < 128 && strchr( "/\\<>:\"|?*", *p ))) return FALSE;
    len = p - filename;
    if (!len || len > 255 || p[-1] == '.' || p[-1] == ' ') return FALSE;

    /* DOS treats the component before the first dot, without trailing
     * spaces, as the potential device name. */
    for (p = filename; *p && *p != '.'; ++p) {}
    while (p > filename && p[-1] == ' ') --p;
    base = p - filename;
    for (i = 0; i < ARRAY_SIZE(devices); ++i)
        if (base == strlen( devices[i] ) && !wine_package_ascii_compare( filename, devices[i], base )) return FALSE;
    if (base == 4 &&
        (!wine_package_ascii_compare( filename, "com", 3 ) || !wine_package_ascii_compare( filename, "lpt", 3 )) &&
        ((filename[3] >= '1' && filename[3] <= '9') ||
         filename[3] == 0xb9 || filename[3] == 0xb2 || filename[3] == 0xb3)) return FALSE;
    return TRUE;
}

static inline BOOL wine_package_valid_publisher_id( const WCHAR *id )
{
    static const char alphabet[] = "0123456789abcdefghjkmnpqrstvwxyz";
    UINT i;

    if (wine_package_strlen( id ) != PACKAGE_PUBLISHERID_MAX_LENGTH) return FALSE;
    for (i = 0; i < PACKAGE_PUBLISHERID_MAX_LENGTH; ++i)
        if ((id[i] >= 128 || !strchr( alphabet, id[i] ))) return FALSE;
    return TRUE;
}

static inline BOOL wine_package_valid_path( const WCHAR *path )
{
    UINT len = wine_package_strlen( path );

    if (len >= 3 && ((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z')) &&
        path[1] == ':' && (path[2] == '/' || path[2] == '\\')) return TRUE;
    return len >= 2 && (path[0] == '/' || path[0] == '\\') && (path[1] == '/' || path[1] == '\\');
}

static inline BOOL wine_package_entry_point( const WCHAR *str )
{
    const char *expected = "Windows.FullTrustApplication";
    while (*str && *str == *expected) { ++str; ++expected; }
    return !*str && !*expected;
}

static inline BOOL wine_package_valid_com_display_name( const WCHAR *str )
{
    SIZE_T len = wine_package_strlen( str );

    return len >= 1 && len <= 256;
}

static inline BOOL wine_package_valid_com_arguments( const WCHAR *str )
{
    SIZE_T len = wine_package_strlen( str );

    return len >= 1 && len <= 32767 && !(str[0] < 128 && strchr( " \t\r\n", str[0] )) &&
           !(str[len - 1] < 128 && strchr( " \t\r\n", str[len - 1] ));
}

static inline BOOL wine_package_validate_extension( const struct wine_package_data *data )
{
    const struct wine_package_extension *extension = wine_package_extension( data );
    const WCHAR *str;

    if (!extension || extension->type != WINE_PACKAGE_EXTENSION_COM_EXE_SERVER ||
        data->architecture != PROCESSOR_ARCHITECTURE_AMD64 ||
        extension->application_index >= data->application_count ||
        extension->application_id != data->applications[extension->application_index].id ||
        !(str = wine_package_string( data, extension->executable )) || !wine_package_valid_executable( str ))
        return FALSE;
    if (extension->arguments &&
        (!(str = wine_package_string( data, extension->arguments )) || !wine_package_valid_com_arguments( str )))
        return FALSE;
    if (extension->server_display_name &&
        (!(str = wine_package_string( data, extension->server_display_name )) || !wine_package_valid_com_display_name( str )))
        return FALSE;
    if (extension->class_display_name &&
        (!(str = wine_package_string( data, extension->class_display_name )) || !wine_package_valid_com_display_name( str )))
        return FALSE;
    return TRUE;
}

static inline BOOL wine_package_read_manifest_trailer( const struct wine_package_data *data,
                                                      struct wine_package_manifest_trailer *trailer )
{
    if ((data->format != WINE_PACKAGE_DATA_VERSION && data->format != WINE_PACKAGE_DATA_VERSION_3 &&
         data->format != WINE_PACKAGE_DATA_VERSION_4 && data->format != WINE_PACKAGE_DATA_VERSION_5) ||
        data->size < offsetof(struct wine_package_data, applications) + sizeof(*trailer)) return FALSE;
    memcpy( trailer, (const BYTE *)data + data->size - sizeof(*trailer), sizeof(*trailer) );
    return trailer->tag == WINE_PACKAGE_MANIFEST_TRAILER_TAG && trailer->end == WINE_PACKAGE_MANIFEST_TRAILER_END;
}

/* Call only for a validated record. */
static inline const WCHAR *wine_package_manifest_filename( const struct wine_package_data *data )
{
    struct wine_package_manifest_trailer trailer;

    if (!wine_package_read_manifest_trailer( data, &trailer )) return NULL;
    return (const WCHAR *)((const BYTE *)data + trailer.offset);
}

static inline BOOL wine_package_read_packed_string( const struct wine_package_data *data, UINT32 field,
                                                   SIZE_T limit, SIZE_T *offset )
{
    const BYTE *bytes = (const BYTE *)data;
    const WCHAR *p, *end = (const WCHAR *)(bytes + limit);

    if (field != *offset || field >= limit) return FALSE;
    for (p = (const WCHAR *)(bytes + field); p < end; ++p)
    {
        if (*p) continue;
        *offset = (const BYTE *)(p + 1) - bytes;
        return TRUE;
    }
    return FALSE;
}

#include "wine/appmodel_v5.h"

static inline BOOL wine_package_validate_manifest_trailer( const struct wine_package_data *data,
                                                          const struct wine_package_dependency *dependencies,
                                                          UINT32 dependency_count, SIZE_T strings_start )
{
    const struct wine_package_extension *extension;
    struct wine_package_manifest_trailer trailer;
    BOOL has_trailer;
    SIZE_T offset, limit, end;
    UINT32 i;

    has_trailer = wine_package_read_manifest_trailer( data, &trailer );
    if (!has_trailer && data->format != WINE_PACKAGE_DATA_VERSION_4 && data->format != WINE_PACKAGE_DATA_VERSION_5)
        return TRUE;
    offset = strings_start;
    limit = has_trailer ? trailer.offset : data->size;
    end = has_trailer ? data->size - sizeof(trailer) : data->size;
    if (!offset || limit % sizeof(WCHAR) || end % sizeof(WCHAR) || limit <= offset ||
        (has_trailer && (trailer.version != WINE_PACKAGE_MANIFEST_TRAILER_VERSION || limit >= end)) ||
        !wine_package_read_packed_string( data, data->name, limit, &offset ) ||
        !wine_package_read_packed_string( data, data->publisher, limit, &offset ) ||
        !wine_package_read_packed_string( data, data->publisher_id, limit, &offset ) ||
        !wine_package_read_packed_string( data, data->resource_id, limit, &offset ) ||
        !wine_package_read_packed_string( data, data->path, limit, &offset )) return FALSE;
    for (i = 0; i < data->application_count; ++i)
        if (!wine_package_read_packed_string( data, data->applications[i].id, limit, &offset ) ||
            !wine_package_read_packed_string( data, data->applications[i].executable, limit, &offset ) ||
            !wine_package_read_packed_string( data, data->applications[i].entry_point, limit, &offset )) return FALSE;
    for (i = 0; i < dependency_count; ++i)
        if (!wine_package_read_packed_string( data, dependencies[i].name, limit, &offset ) ||
            !wine_package_read_packed_string( data, dependencies[i].publisher, limit, &offset )) return FALSE;
    if (data->format == WINE_PACKAGE_DATA_VERSION_4)
    {
        if (!(extension = wine_package_extension( data )) ||
            !wine_package_read_packed_string( data, extension->executable, limit, &offset ) ||
            (extension->arguments &&
             !wine_package_read_packed_string( data, extension->arguments, limit, &offset )) ||
            (extension->server_display_name &&
             !wine_package_read_packed_string( data, extension->server_display_name, limit, &offset )) ||
            (extension->class_display_name &&
             !wine_package_read_packed_string( data, extension->class_display_name, limit, &offset ))) return FALSE;
    }
    if (data->format == WINE_PACKAGE_DATA_VERSION_5 &&
        !wine_package_v5_validate_extensions( data, limit, &offset )) return FALSE;
    if (!has_trailer) return offset == limit;
    return wine_package_read_packed_string( data, trailer.offset, end, &offset ) && offset == end &&
           wine_package_valid_manifest_filename( (const WCHAR *)((const BYTE *)data + limit) );
}

/* This validates record structure only, including metadata formats that no
 * deployment or activation path admits. */
static inline BOOL wine_package_validate_record( const struct wine_package_data *data, SIZE_T size )
{
    const struct wine_package_dependency *dependencies;
    const WCHAR *application_ids[WINE_PACKAGE_V4_MAX_APPLICATIONS];
    const WCHAR *name, *publisher, *publisher_id, *resource_id, *path;
    const WCHAR *id, *executable, *entry_point;
    UINT32 dependency_count, i, j;
    SIZE_T strings_start;

    if (size < offsetof(struct wine_package_data, applications) || data->size != size) return FALSE;
    if (data->format == WINE_PACKAGE_DATA_VERSION_4 && data->application_count > WINE_PACKAGE_V4_MAX_APPLICATIONS)
        return FALSE;
    strings_start = wine_package_strings_start( data );
    if (!(name = wine_package_string_at( data, strings_start, data->name )) ||
        !(publisher = wine_package_string_at( data, strings_start, data->publisher )) ||
        !(publisher_id = wine_package_string_at( data, strings_start, data->publisher_id )) ||
        !(resource_id = wine_package_string_at( data, strings_start, data->resource_id )) ||
        !(path = wine_package_string_at( data, strings_start, data->path ))) return FALSE;
    /* Preserve the historical permissive v1 name validation. */
    if ((data->format == WINE_PACKAGE_DATA_VERSION && !data->application_count) ||
        (data->format != WINE_PACKAGE_DATA_VERSION &&
         (!wine_package_valid_string( name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
          !wine_package_valid_string( resource_id, PACKAGE_RESOURCEID_MIN_LENGTH, PACKAGE_RESOURCEID_MAX_LENGTH ))) ||
        !wine_package_valid_name( name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
        wine_package_strlen( publisher ) < PACKAGE_PUBLISHER_MIN_LENGTH || wine_package_strlen( publisher ) > PACKAGE_PUBLISHER_MAX_LENGTH ||
        !wine_package_valid_publisher_id( publisher_id ) ||
        !wine_package_valid_name( resource_id, PACKAGE_RESOURCEID_MIN_LENGTH, PACKAGE_RESOURCEID_MAX_LENGTH ) ||
        !wine_package_valid_path( path )) return FALSE;
    switch (data->architecture)
    {
    case PROCESSOR_ARCHITECTURE_INTEL:
    case PROCESSOR_ARCHITECTURE_AMD64:
    case PROCESSOR_ARCHITECTURE_ARM:
    case PROCESSOR_ARCHITECTURE_ARM64:
    case PROCESSOR_ARCHITECTURE_NEUTRAL:
        break;
    default:
        return FALSE;
    }
    for (i = 0; i < data->application_count; ++i)
    {
        id = wine_package_string_at( data, strings_start, data->applications[i].id );
        executable = wine_package_string_at( data, strings_start, data->applications[i].executable );
        entry_point = wine_package_string_at( data, strings_start, data->applications[i].entry_point );
        if (!id || !executable || !entry_point ||
            !wine_package_valid_name( id, 1, PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH - 1 ) ||
            !wine_package_valid_executable( executable ) ||
            !wine_package_entry_point( entry_point )) return FALSE;
        if (data->format == WINE_PACKAGE_DATA_VERSION_4 || data->format == WINE_PACKAGE_DATA_VERSION_5)
        {
            for (j = 0; j < i; ++j)
                if (wine_package_names_equal( id, application_ids[j] )) return FALSE;
            application_ids[i] = id;
        }
    }
    if (data->format == WINE_PACKAGE_DATA_VERSION_4 && !wine_package_validate_extension( data )) return FALSE;
    dependencies = wine_package_dependencies( data, &dependency_count );
    for (i = 0; i < dependency_count; ++i)
    {
        name = wine_package_string_at( data, strings_start, dependencies[i].name );
        publisher = wine_package_string_at( data, strings_start, dependencies[i].publisher );
        if (!name || !wine_package_valid_string( name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
            !publisher || wine_package_strlen( publisher ) < PACKAGE_PUBLISHER_MIN_LENGTH ||
            wine_package_strlen( publisher ) > PACKAGE_PUBLISHER_MAX_LENGTH) return FALSE;
        for (j = 0; j < i; ++j)
            if (wine_package_names_equal( name, wine_package_string_at( data, strings_start, dependencies[j].name ) ))
                return FALSE;
    }
    return wine_package_validate_manifest_trailer( data, dependencies, dependency_count, strings_start );
}

static inline BOOL wine_package_validate( const struct wine_package_data *data, SIZE_T size )
{
    /* V5 inspection cannot introduce a package into a live catalog or graph. */
    return size >= offsetof(struct wine_package_data, applications) &&
           data->format != WINE_PACKAGE_DATA_VERSION_5 && wine_package_validate_record( data, size );
}

/* Bind a catalog value to the identity serialized by the manifest producer.
 * Call only after structural validation. Do not use the stricter public
 * full-name parser here: v1 snapshots may have been produced before strict
 * package-string validation was introduced. */
static inline BOOL wine_package_value_identity( const WCHAR *name, const struct wine_package_data *data )
{
    char version[64];
    const char *architecture;
    const WCHAR *fields[3];
    unsigned int i;

    switch (data->architecture)
    {
    case PROCESSOR_ARCHITECTURE_INTEL: architecture = "x86"; break;
    case PROCESSOR_ARCHITECTURE_AMD64: architecture = "x64"; break;
    case PROCESSOR_ARCHITECTURE_ARM: architecture = "arm"; break;
    case PROCESSOR_ARCHITECTURE_ARM64: architecture = "arm64"; break;
    case PROCESSOR_ARCHITECTURE_NEUTRAL: architecture = "neutral"; break;
    default: return FALSE;
    }
    snprintf( version, sizeof(version), "_%u.%u.%u.%u_%s_", (UINT)(data->version >> 48),
              (UINT)((data->version >> 32) & 0xffff), (UINT)((data->version >> 16) & 0xffff),
              (UINT)(data->version & 0xffff), architecture );
    fields[0] = wine_package_string( data, data->name );
    fields[1] = wine_package_string( data, data->resource_id );
    fields[2] = wine_package_string( data, data->publisher_id );
    for (i = 0; i < ARRAY_SIZE(fields); ++i)
    {
        const WCHAR *field = fields[i];
        while (*field)
        {
            unsigned int a = *name++, b = *field++;
            if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
            if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
            if (a != b) return FALSE;
        }
        if (!i)
        {
            SIZE_T len = strlen( version );
            if (wine_package_ascii_compare( name, version, len )) return FALSE;
            name += len;
        }
        else if (i == 1 && *name++ != '_') return FALSE;
    }
    return !*name;
}

#ifndef WINE_UNIX_LIB

/* Returns a caller-owned process-heap allocation. The registry read copies one
 * complete value; retries only accommodate a replacement with a larger value. */
static inline LONG wine_package_read( HKEY key, const WCHAR *name, struct wine_package_data **out )
{
    struct wine_package_data *data = NULL, *buffer;
    DWORD size = 0;
    LONG status;

    *out = NULL;
    for (;;)
    {
        status = RegGetValueW( key, NULL, name, RRF_RT_REG_BINARY, NULL, data, &size );
        if (status != ERROR_MORE_DATA && (status || data)) break;
        buffer = data ? HeapReAlloc( GetProcessHeap(), 0, data, size ? size : 1 ) :
                        HeapAlloc( GetProcessHeap(), 0, size ? size : 1 );
        if (!buffer)
        {
            status = ERROR_OUTOFMEMORY;
            break;
        }
        data = buffer;
    }
    if (!status && (!wine_package_validate( data, size ) || !wine_package_value_identity( name, data )))
        status = ERROR_INVALID_DATA;
    if (status) HeapFree( GetProcessHeap(), 0, data );
    else *out = data;
    return status;
}

static inline void wine_package_release_dependencies( struct wine_package_data **packages, UINT32 count )
{
    HANDLE heap = GetProcessHeap();
    UINT32 i;

    for (i = 0; i < count; ++i)
        if (packages[i]) HeapFree( heap, 0, packages[i] );
    HeapFree( heap, 0, packages );
}


#endif /* WINE_UNIX_LIB */

/* A graph is a private, pointer-free copy of the selected catalog records.
 * The main package comes first, followed by the selected frameworks. */
struct wine_package_graph
{
    UINT32 version;
    UINT32 count;
    UINT32 offsets[1];
};

#define WINE_PACKAGE_GRAPH_VERSION 1
#define WINE_PACKAGE_GRAPH_MAX_COUNT 129

static inline SIZE_T wine_package_graph_align( SIZE_T offset )
{
    return (offset + 7) & ~(SIZE_T)7;
}

static inline const struct wine_package_data *wine_package_graph_entry( const struct wine_package_graph *graph,
                                                                        UINT32 index )
{
    return (const struct wine_package_data *)((const BYTE *)graph + graph->offsets[index]);
}

static inline BOOL wine_package_graph_validate( const struct wine_package_graph *graph, SIZE_T size, BOOL server_snapshot )
{
    const struct wine_package_dependency *dependencies = NULL;
    const struct wine_package_data *data, *head = NULL;
    SIZE_T offset;
    UINT32 i, count;

    if (size < sizeof(*graph) || graph->version != WINE_PACKAGE_GRAPH_VERSION ||
        !graph->count || graph->count > WINE_PACKAGE_GRAPH_MAX_COUNT) return FALSE;
    offset = wine_package_graph_align( offsetof(struct wine_package_graph, offsets) + graph->count * sizeof(UINT32) );
    for (i = 0; i < graph->count; ++i)
    {
        if (offset > size || size - offset < offsetof(struct wine_package_data, applications) ||
            graph->offsets[i] != offset) return FALSE;
        data = wine_package_graph_entry( graph, i );
        if (data->size > size - offset ||
            !(server_snapshot && !i ? wine_package_validate_record( data, data->size ) :
                                       wine_package_validate( data, data->size )) ||
            wine_package_is_framework( data ) != !!i) return FALSE;
        if (!i)
        {
            head = data;
            dependencies = wine_package_dependencies( head, &count );
            if (count != graph->count - 1) return FALSE;
        }
        else if (wine_package_dependency_match( head, &dependencies[i - 1], data ) !=
                 WINE_PACKAGE_DEPENDENCY_CONCRETE) return FALSE;
        offset = wine_package_graph_align( offset + data->size );
    }
    return offset == size;
}

static inline BOOL wine_package_graph_valid( const struct wine_package_graph *graph, SIZE_T size )
{
    return wine_package_graph_validate( graph, size, FALSE );
}

/* Reserved for an immutable graph obtained from get_process_package_graph. */
static inline BOOL wine_package_graph_valid_server_snapshot( const struct wine_package_graph *graph, SIZE_T size )
{
    return wine_package_graph_validate( graph, size, TRUE );
}

#ifndef WINE_UNIX_LIB
const struct wine_package_graph *WINAPI __wine_get_process_package_graph(void);
struct __x_ABI_CWindows_CApplicationModel_CIPackage;
HRESULT WINAPI __wine_get_current_package( struct __x_ABI_CWindows_CApplicationModel_CIPackage **out );

/* The caller holds the deployment mutex and owns the catalog key. The result
 * owns one snapshot per declaration, in manifest order. */
static inline LONG wine_package_resolve_dependencies( HKEY key, const struct wine_package_data *package,
                                                      struct wine_package_data ***out, UINT32 *count )
{
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    const struct wine_package_dependency *dependencies;
    enum wine_package_dependency_match match;
    struct wine_package_data *framework, **packages;
    UINT32 i, entries, resolved = 0;
    DWORD index, length;
    BOOL unsupported = FALSE;
    LONG status;
    HANDLE heap = GetProcessHeap();

    *out = NULL;
    *count = 0;
    if (!(dependencies = wine_package_dependencies( package, &entries )))
        return wine_package_has_dependency_table( package ) ? ERROR_INVALID_DATA : ERROR_SUCCESS;
    if (!entries) return ERROR_SUCCESS;
    if (package->architecture == PROCESSOR_ARCHITECTURE_NEUTRAL) return ERROR_NOT_SUPPORTED;
    if (!(packages = HeapAlloc( heap, HEAP_ZERO_MEMORY, entries * sizeof(*packages) )))
        return ERROR_OUTOFMEMORY;

    for (index = 0;; ++index)
    {
        length = ARRAY_SIZE(full_name);
        status = RegEnumValueW( key, index, full_name, &length, NULL, NULL, NULL, NULL );
        if (status == ERROR_NO_MORE_ITEMS)
        {
            if (unsupported) status = ERROR_NOT_SUPPORTED;
            else status = resolved == entries ? ERROR_SUCCESS : ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED;
            break;
        }
        if (status) break;
        status = wine_package_read( key, full_name, &framework );
        if (status) break;
        if (!wine_package_is_framework( framework ))
        {
            HeapFree( heap, 0, framework );
            continue;
        }
        for (i = 0; i < entries; ++i)
        {
            match = wine_package_dependency_match( package, &dependencies[i], framework );
            if (match == WINE_PACKAGE_DEPENDENCY_NONE) continue;
            if (packages[i] || match == WINE_PACKAGE_DEPENDENCY_UNSUPPORTED ||
                (package->format == WINE_PACKAGE_DATA_VERSION_5 && wine_package_is_implicit( framework )))
                unsupported = TRUE;
            else
            {
                packages[i] = framework;
                framework = NULL;
                ++resolved;
            }
            break;
        }
        if (framework) HeapFree( heap, 0, framework );
    }
    if (status) wine_package_release_dependencies( packages, entries );
    else
    {
        *out = packages;
        *count = entries;
    }
    return status;
}

#endif /* WINE_UNIX_LIB */

#endif
