/*
 * PE file resources
 *
 * Copyright 1995 Thomas Sandford
 * Copyright 1996 Martin von Loewis
 * Copyright 2003 Alexandre Julliard
 *
 * Based on the Win16 resource handling code in loader/resource.c
 * Copyright 1993 Robert J. Amstadt
 * Copyright 1995 Alexandre Julliard
 * Copyright 1997 Marcus Meissner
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
#include <sys/types.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winnt.h"
#include "winnls.h"
#include "winternl.h"
#include "ntdll_misc.h"
#include "wine/asm.h"
#include "wine/exception.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(resource);

#define IS_INTRESOURCE(x)       (((ULONG_PTR)(x) >> 16) == 0)

/**********************************************************************
 *  is_data_file_module
 *
 * Check if a module handle is for a LOAD_LIBRARY_AS_DATAFILE module.
 */
static inline BOOL is_data_file_module( HMODULE hmod )
{
    return (ULONG_PTR)hmod & 1;
}


/**********************************************************************
 *  find_first_entry
 *
 * Find the first suitable entry in a resource directory
 */
static const IMAGE_RESOURCE_DIRECTORY *find_first_entry( const IMAGE_RESOURCE_DIRECTORY *dir,
                                                         const void *root, int want_dir )
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *entry = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
    int pos;

    for (pos = 0; pos < dir->NumberOfNamedEntries + dir->NumberOfIdEntries; pos++)
    {
        if (!entry[pos].DataIsDirectory == !want_dir)
            return (const IMAGE_RESOURCE_DIRECTORY *)((const char *)root + entry[pos].OffsetToDirectory);
    }
    return NULL;
}


/**********************************************************************
 *  find_entry_by_id
 *
 * Find an entry by id in a resource directory
 */
static const IMAGE_RESOURCE_DIRECTORY *find_entry_by_id( const IMAGE_RESOURCE_DIRECTORY *dir,
                                                         WORD id, const void *root, int want_dir )
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *entry;
    int min, max, pos;

    entry = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
    min = dir->NumberOfNamedEntries;
    max = min + dir->NumberOfIdEntries - 1;
    while (min <= max)
    {
        pos = (min + max) / 2;
        if (entry[pos].Id == id)
        {
            if (!entry[pos].DataIsDirectory == !want_dir)
            {
                TRACE("root %p dir %p id %04x ret %p\n",
                      root, dir, id, (const char*)root + entry[pos].OffsetToDirectory);
                return (const IMAGE_RESOURCE_DIRECTORY *)((const char *)root + entry[pos].OffsetToDirectory);
            }
            break;
        }
        if (entry[pos].Id > id) max = pos - 1;
        else min = pos + 1;
    }
    TRACE("root %p dir %p id %04x not found\n", root, dir, id );
    return NULL;
}


/**********************************************************************
 *  find_entry_by_name
 *
 * Find an entry by name in a resource directory
 */
static const IMAGE_RESOURCE_DIRECTORY *find_entry_by_name( const IMAGE_RESOURCE_DIRECTORY *dir,
                                                           LPCWSTR name, const void *root,
                                                           int want_dir )
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *entry;
    const IMAGE_RESOURCE_DIR_STRING_U *str;
    int min, max, res, pos, namelen;

    if (IS_INTRESOURCE(name)) return find_entry_by_id( dir, LOWORD(name), root, want_dir );
    entry = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
    namelen = wcslen(name);
    min = 0;
    max = dir->NumberOfNamedEntries - 1;
    while (min <= max)
    {
        pos = (min + max) / 2;
        str = (const IMAGE_RESOURCE_DIR_STRING_U *)((const char *)root + entry[pos].NameOffset);
        res = wcsncmp( name, str->NameString, str->Length );
        if (!res && namelen == str->Length)
        {
            if (!entry[pos].DataIsDirectory == !want_dir)
            {
                TRACE("root %p dir %p name %s ret %p\n",
                      root, dir, debugstr_w(name), (const char*)root + entry[pos].OffsetToDirectory);
                return (const IMAGE_RESOURCE_DIRECTORY *)((const char *)root + entry[pos].OffsetToDirectory);
            }
            break;
        }
        if (res < 0) max = pos - 1;
        else min = pos + 1;
    }
    TRACE("root %p dir %p name %s not found\n", root, dir, debugstr_w(name) );
    return NULL;
}


/**********************************************************************
 *  find_entry
 *
 * Find a resource entry
 */
static NTSTATUS find_entry( HMODULE hmod, const LDR_RESOURCE_INFO *info,
                            ULONG level, const void **ret, int want_dir )
{
    ULONG size;
    const void *root;
    const IMAGE_RESOURCE_DIRECTORY *resdirptr;
    LANGID list[128];  /* list of languages to try */
    ULONG i, count;

    root = RtlImageDirectoryEntryToData( hmod, TRUE, IMAGE_DIRECTORY_ENTRY_RESOURCE, &size );
    if (!root) return STATUS_RESOURCE_DATA_NOT_FOUND;
    if (size < sizeof(*resdirptr)) return STATUS_RESOURCE_DATA_NOT_FOUND;
    resdirptr = root;

    if (!level--) goto done;
    if (!(*ret = find_entry_by_name( resdirptr, (LPCWSTR)info->Type, root, want_dir || level )))
        return STATUS_RESOURCE_TYPE_NOT_FOUND;
    if (!level--) return STATUS_SUCCESS;

    resdirptr = *ret;
    if (!(*ret = find_entry_by_name( resdirptr, (LPCWSTR)info->Name, root, want_dir || level )))
        return STATUS_RESOURCE_NAME_NOT_FOUND;
    if (!level--) return STATUS_SUCCESS;
    if (level) return STATUS_INVALID_PARAMETER;  /* level > 3 */

    resdirptr = *ret;
    count = get_resource_lcids( list, ARRAY_SIZE(list), info->Language );
    for (i = 0; i < count; i++)
        if ((*ret = find_entry_by_id( resdirptr, list[i], root, want_dir ))) return STATUS_SUCCESS;

    /* if no explicitly specified language, return the first entry */
    if (PRIMARYLANGID(info->Language) == LANG_NEUTRAL)
    {
        if ((*ret = find_first_entry( resdirptr, root, want_dir ))) return STATUS_SUCCESS;
    }
    return STATUS_RESOURCE_LANG_NOT_FOUND;

done:
    *ret = resdirptr;
    return STATUS_SUCCESS;
}

struct mui_mapping
{
    struct mui_mapping *next;
    HMODULE image;
    SIZE_T size;
    LANGID lang;
};

struct mui_config
{
    ULONG signature, size, version, path_type, file_type, attributes, fallback;
    BYTE service_checksum[16], checksum[16];
    ULONG unknown1[2], path_off, path_size, unknown2[2];
    ULONG ln_name_off, ln_name_size, ln_id_off, ln_id_size;
    ULONG mui_name_off, mui_name_size, mui_id_off, mui_id_size;
    ULONG lang_off, lang_size, fallback_off, fallback_size;
};

static BOOL resource_contains( const void *base, SIZE_T size, const void *ptr, SIZE_T length )
{
    ULONG_PTR offset = (ULONG_PTR)ptr - (ULONG_PTR)base;
    return (ULONG_PTR)ptr >= (ULONG_PTR)base && offset <= size && length <= size - offset;
}

static BOOL resource_range_readable( HMODULE module, const void *ptr, SIZE_T size )
{
    MEMORY_BASIC_INFORMATION info;
    ULONG_PTR addr = (ULONG_PTR)ptr;
    SIZE_T remaining;

    /* Validate the address even when the resource has no payload. */
    if (!size) size = 1;
    if (size - 1 > ~(ULONG_PTR)0 - addr) return FALSE;
    for (;;)
    {
        if (NtQueryVirtualMemory( NtCurrentProcess(), (const void *)addr, MemoryBasicInformation,
                                  &info, sizeof(info), NULL ) ||
            info.AllocationBase != module || info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD))
            return FALSE;
        switch (info.Protect & 0xff)
        {
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            break;
        default:
            return FALSE;
        }
        if (!resource_contains( info.BaseAddress, info.RegionSize, (const void *)addr, 1 )) return FALSE;
        remaining = info.RegionSize - (addr - (ULONG_PTR)info.BaseAddress);
        if (size <= remaining) return TRUE;
        addr += remaining;
        size -= remaining;
    }
}

static void *mui_resource_data( HMODULE module, const IMAGE_RESOURCE_DATA_ENTRY *entry )
{
    ULONG_PTR offset = entry->OffsetToData;
    void *data;

    if (offset > ~(ULONG_PTR)0 - (ULONG_PTR)module) return NULL;
    data = (void *)((ULONG_PTR)module + offset);
    return resource_range_readable( module, data, entry->Size ) ? data : NULL;
}

static const IMAGE_RESOURCE_DIRECTORY *mui_root( HMODULE module, SIZE_T size, ULONG *length )
{
    const void *root = RtlImageDirectoryEntryToData( module, TRUE, IMAGE_DIRECTORY_ENTRY_RESOURCE, length );
    if (!root || *length < sizeof(IMAGE_RESOURCE_DIRECTORY) ||
        !resource_contains( module, size, root, *length ) ||
        !resource_range_readable( module, root, *length ))
        return NULL;
    return root;
}

static const IMAGE_RESOURCE_DIRECTORY_ENTRY *resource_dir_entries( const void *root, ULONG length,
                                                                    const IMAGE_RESOURCE_DIRECTORY *dir,
                                                                    ULONG *count )
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *entries;

    if (!resource_contains( root, length, dir, sizeof(*dir) )) return NULL;
    *count = dir->NumberOfNamedEntries + dir->NumberOfIdEntries;
    entries = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(dir + 1);
    if (!resource_contains( root, length, entries, *count * sizeof(*entries) )) return NULL;
    return entries;
}

/* Satellite lookup returns a data entry at the type, name and language depth. */
static BOOL resource_entry_owned( const void *root, ULONG length, const IMAGE_RESOURCE_DIRECTORY *dir,
                                  const IMAGE_RESOURCE_DATA_ENTRY *entry, unsigned int level )
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *children;
    ULONG count, i;

    if (!(children = resource_dir_entries( root, length, dir, &count ))) return FALSE;
    for (i = 0; i < count; i++)
    {
        ULONG offset = children[i].OffsetToDirectory;
        const void *child;

        if (children[i].DataIsDirectory != (level > 1) || offset >= length) continue;
        child = (const char *)root + offset;
        if (level > 1)
        {
            if (resource_entry_owned( root, length, child, entry, level - 1 )) return TRUE;
        }
        else if (child == entry) return TRUE;
    }
    return FALSE;
}

/* Mapped sidecars have an independent resource tree and must not escape that tree. */
static const void *mui_child( const IMAGE_RESOURCE_DIRECTORY *root, ULONG length,
                              const IMAGE_RESOURCE_DIRECTORY *dir, ULONG_PTR name, BOOL directory, BOOL any )
{
    const IMAGE_RESOURCE_DIRECTORY_ENTRY *entries;
    ULONG count, i, size, offset;

    if (!(entries = resource_dir_entries( root, length, dir, &count ))) return NULL;
    size = directory ? sizeof(*dir) : sizeof(IMAGE_RESOURCE_DATA_ENTRY);
    for (i = 0; i < count; i++)
    {
        if (entries[i].DataIsDirectory != directory) continue;
        if (any)
        {
            if (entries[i].NameIsString) continue;
        }
        else if (IS_INTRESOURCE(name))
        {
            if (entries[i].NameIsString || entries[i].Id != name) continue;
        }
        else
        {
            const IMAGE_RESOURCE_DIR_STRING_U *str;
            if (!entries[i].NameIsString) continue;
            offset = entries[i].NameOffset;
            if (offset > length || offset % sizeof(WCHAR)) return NULL;
            str = (const IMAGE_RESOURCE_DIR_STRING_U *)((const char *)root + offset);
            if (!resource_contains( root, length, str, sizeof(str->Length) ) ||
                !resource_contains( root, length, str->NameString, str->Length * sizeof(WCHAR) ))
                return NULL;
            if (wcslen( (const WCHAR *)name ) != str->Length ||
                wcsncmp( (const WCHAR *)name, str->NameString, str->Length )) continue;
        }
        offset = entries[i].OffsetToDirectory;
        if (offset > length || size > length - offset || offset % sizeof(ULONG)) return NULL;
        return (const char *)root + offset;
    }
    return NULL;
}

static const IMAGE_RESOURCE_DATA_ENTRY *mui_entry( HMODULE module, SIZE_T size, ULONG_PTR type,
                                                   ULONG_PTR name, LANGID lang, BOOL any )
{
    const IMAGE_RESOURCE_DIRECTORY *root, *dir;
    const IMAGE_RESOURCE_DATA_ENTRY *data;
    ULONG length;

    if (!(root = mui_root( module, size, &length ))) return NULL;
    if (!(dir = mui_child( root, length, root, type, TRUE, FALSE ))) return NULL;
    if (!(dir = mui_child( root, length, dir, name, TRUE, FALSE ))) return NULL;
    if (!(data = mui_child( root, length, dir, lang, FALSE, any ))) return NULL;
    if (data->OffsetToData > size || data->Size > size - data->OffsetToData) return NULL;
    return mui_resource_data( module, data ) ? data : NULL;
}

static const struct mui_config *mui_read_config( HMODULE module, SIZE_T size )
{
    const IMAGE_RESOURCE_DATA_ENTRY *entry = mui_entry( module, size, (ULONG_PTR)L"MUI", 1, 0, TRUE );
    const struct mui_config *config;

    if (!entry || entry->Size < sizeof(*config) || entry->OffsetToData % sizeof(ULONG)) return NULL;
    config = (const struct mui_config *)((const char *)module + entry->OffsetToData);
    if (config->signature != 0xfecdfecd || config->size < sizeof(*config) || config->size > entry->Size)
        return NULL;
    return config;
}

static const void *mui_config_field( const struct mui_config *config, ULONG offset, ULONG size, ULONG unit )
{
    if (offset < sizeof(*config) || offset > config->size || size > config->size - offset ||
        offset % unit || size % unit) return NULL;
    return (const char *)config + offset;
}

static BOOL locale_component( const WCHAR *name )
{
    if (!*name) return FALSE;
    for (; *name; name++)
        if (!((*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z') ||
              (*name >= '0' && *name <= '9') || *name == '-')) return FALSE;
    return TRUE;
}

static BOOL mui_localizes( const struct mui_config *config, ULONG_PTR type )
{
    if (IS_INTRESOURCE(type))
    {
        const ULONG *ids = mui_config_field( config, config->mui_id_off, config->mui_id_size, sizeof(*ids) );
        ULONG i;
        if (!ids) return FALSE;
        for (i = 0; i < config->mui_id_size / sizeof(*ids); i++) if (ids[i] == type) return TRUE;
    }
    else
    {
        const WCHAR *name = mui_config_field( config, config->mui_name_off, config->mui_name_size, sizeof(*name) );
        SIZE_T end, i = 0, len;
        if (!name) return FALSE;
        end = config->mui_name_size / sizeof(*name);
        while (i < end && name[i])
        {
            for (len = 0; i + len < end && name[i + len]; len++) {}
            if (i + len == end) break;
            if (wcslen( (const WCHAR *)type ) == len && !wcsncmp( (const WCHAR *)type, name + i, len ))
                return TRUE;
            i += len + 1;
        }
    }
    return FALSE;
}

static BOOL map_mui_image( const UNICODE_STRING *base_path, const UNICODE_STRING *lang, HMODULE *image, SIZE_T *size )
{
    const WCHAR *tail = wcsrchr( base_path->Buffer, '\\' );
    HANDLE file, section;
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    WCHAR *dos_path, *pos;
    SIZE_T prefix, name_len, length;
    void *base = NULL;

    if (!tail) return FALSE;
    prefix = tail + 1 - base_path->Buffer;
    name_len = base_path->Length / sizeof(WCHAR) - prefix;
    length = prefix + lang->Length / sizeof(WCHAR) + 1 + name_len + ARRAY_SIZE(L".mui");
    if (length > 0x7fff || !(dos_path = RtlAllocateHeap( GetProcessHeap(), 0, length * sizeof(WCHAR) )))
        return FALSE;
    memcpy( dos_path, base_path->Buffer, prefix * sizeof(WCHAR) );
    pos = dos_path + prefix;
    memcpy( pos, lang->Buffer, lang->Length );
    pos += lang->Length / sizeof(WCHAR);
    *pos++ = '\\';
    memcpy( pos, tail + 1, name_len * sizeof(WCHAR) );
    memcpy( pos + name_len, L".mui", sizeof(L".mui") );
    status = RtlDosPathNameToNtPathName_U_WithStatus( dos_path, &path, NULL, NULL );
    RtlFreeHeap( GetProcessHeap(), 0, dos_path );
    if (status) return FALSE;

    InitializeObjectAttributes( &attr, &path, OBJ_CASE_INSENSITIVE, NULL, NULL );
    status = NtOpenFile( &file, GENERIC_READ | SYNCHRONIZE, &attr, &io,
                         FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT );
    RtlFreeUnicodeString( &path );
    if (status) return FALSE;
    status = NtCreateSection( &section, SECTION_MAP_READ, NULL, NULL, PAGE_READONLY, SEC_IMAGE, file );
    NtClose( file );
    if (status) return FALSE;
    *size = 0;
    status = NtMapViewOfSection( section, NtCurrentProcess(), &base, 0, 0, NULL, size, ViewUnmap, 0, PAGE_READONLY );
    NtClose( section );
    if (!NT_SUCCESS(status)) return FALSE;
    *image = base;
    return TRUE;
}

static BOOL mui_matches( HMODULE module, SIZE_T size, const struct mui_config *base, const UNICODE_STRING *language )
{
    const struct mui_config *config = mui_read_config( module, size );
    const WCHAR *name;
    UNICODE_STRING actual;

    if (!config || (config->file_type & 3) != 2 ||
        memcmp( config->checksum, base->checksum, sizeof(base->checksum) ) ||
        memcmp( config->service_checksum, base->service_checksum, sizeof(base->service_checksum) ) ||
        config->lang_size != language->Length + sizeof(WCHAR)) return FALSE;
    name = mui_config_field( config, config->lang_off, config->lang_size, sizeof(*name) );
    if (!name || name[language->Length / sizeof(WCHAR)]) return FALSE;
    actual.Length = language->Length;
    actual.MaximumLength = config->lang_size;
    actual.Buffer = (WCHAR *)name;
    return RtlEqualUnicodeString( &actual, language, TRUE );
}

static void WINAPI unmap_pending_mui_view( BOOL normal, void *context )
{
    HMODULE *satellite = context;
    if (*satellite) NtUnmapViewOfSection( NtCurrentProcess(), *satellite );
}

static struct mui_mapping *load_mui_mapping( const UNICODE_STRING *path, const UNICODE_STRING *language,
                                             const struct mui_config *config, LANGID lang, NTSTATUS *status )
{
    struct mui_mapping *mapping = NULL;
    HMODULE satellite = NULL;
    SIZE_T size;

    *status = STATUS_SUCCESS;

    /* The loader does not own the mapped view while its metadata is probed. */
    __TRY
    {
        if (map_mui_image( path, language, &satellite, &size ) &&
            mui_matches( satellite, size, config, language ))
        {
            if ((mapping = RtlAllocateHeap( GetProcessHeap(), 0, sizeof(*mapping) )))
            {
                mapping->image = satellite;
                mapping->size = size;
                mapping->lang = lang;
                satellite = NULL;
            }
            else *status = STATUS_NO_MEMORY;
        }
    }
    __FINALLY_CTX( unmap_pending_mui_view, &satellite )
    return mapping;
}

NTSTATUS find_mui_resource( HMODULE module, SIZE_T image_size, const UNICODE_STRING *path,
                            struct mui_mapping **mappings, const LDR_RESOURCE_INFO *info,
                            const void **entry, NTSTATUS fallback )
{
    const struct mui_config *config = mui_read_config( module, image_size );
    const IMAGE_RESOURCE_DATA_ENTRY *data;
    LANGID langs[128];
    ULONG count, i;
    BOOL found_mapping = FALSE;

    if (!config || (config->file_type & 3) != 1 || !mui_localizes( config, info->Type )) return fallback;
    count = get_resource_lcids( langs, ARRAY_SIZE(langs), info->Language );
    for (i = 0; i < count; i++)
    {
        struct mui_mapping *mapping;
        NTSTATUS status;
        WCHAR name[LOCALE_NAME_MAX_LENGTH];
        UNICODE_STRING language = { 0, sizeof(name), name };

        if (!langs[i]) continue;
        for (mapping = *mappings; mapping; mapping = mapping->next)
            if (mapping->lang == langs[i]) break;
        if (!mapping)
        {
            if (RtlLcidToLocaleName( langs[i], &language, 0, FALSE ) || !locale_component( name )) continue;
            if (!(mapping = load_mui_mapping( path, &language, config, langs[i], &status )))
            {
                if (status) return status;
                continue;
            }
            mapping->next = *mappings;
            *mappings = mapping;
        }
        found_mapping = TRUE;
        if ((data = mui_entry( mapping->image, mapping->size, info->Type, info->Name, langs[i], FALSE )))
        {
            *entry = data;
            return STATUS_SUCCESS;
        }
    }
    return found_mapping ? fallback : STATUS_MUI_FILE_NOT_LOADED;
}

NTSTATUS access_mui_resource( struct mui_mapping *mapping, const IMAGE_RESOURCE_DATA_ENTRY *entry,
                              void **ptr, ULONG *size )
{
    ULONG length;
    const void *root;

    for (; mapping; mapping = mapping->next)
    {
        void *data;

        if (!resource_contains( mapping->image, mapping->size, entry, sizeof(*entry) )) continue;
        root = mui_root( mapping->image, mapping->size, &length );
        if (!root || !resource_contains( root, length, entry, sizeof(*entry) ) ||
            !resource_entry_owned( root, length, root, entry, 3 ) ||
            entry->OffsetToData > mapping->size || entry->Size > mapping->size - entry->OffsetToData ||
            !(data = mui_resource_data( mapping->image, entry )))
            break;
        if (ptr) *ptr = data;
        if (size) *size = entry->Size;
        return STATUS_SUCCESS;
    }
    return STATUS_RESOURCE_DATA_NOT_FOUND;
}

void free_mui_mappings( struct mui_mapping *mapping )
{
    while (mapping)
    {
        struct mui_mapping *next = mapping->next;
        NtUnmapViewOfSection( NtCurrentProcess(), mapping->image );
        RtlFreeHeap( GetProcessHeap(), 0, mapping );
        mapping = next;
    }
}

/**********************************************************************
 *	LdrFindResourceDirectory_U  (NTDLL.@)
 */
NTSTATUS WINAPI DECLSPEC_HOTPATCH LdrFindResourceDirectory_U( HMODULE hmod, const LDR_RESOURCE_INFO *info,
                                            ULONG level, const IMAGE_RESOURCE_DIRECTORY **dir )
{
    const void *res;
    NTSTATUS status;

    __TRY
    {
	if (info) TRACE( "module %p type %s name %s lang %04lx level %ld\n",
                     hmod, debugstr_w((LPCWSTR)info->Type),
                     level > 1 ? debugstr_w((LPCWSTR)info->Name) : "",
                     level > 2 ? info->Language : 0, level );

        status = find_entry( hmod, info, level, &res, TRUE );
        if (status == STATUS_SUCCESS) *dir = res;
    }
    __EXCEPT_PAGE_FAULT
    {
        return GetExceptionCode();
    }
    __ENDTRY;
    return status;
}


/**********************************************************************
 *	LdrFindResource_U  (NTDLL.@)
 */
NTSTATUS WINAPI DECLSPEC_HOTPATCH LdrFindResource_U( HMODULE hmod, const LDR_RESOURCE_INFO *info,
                                   ULONG level, const IMAGE_RESOURCE_DATA_ENTRY **entry )
{
    const void *res;
    NTSTATUS status;

    __TRY
    {
	if (info) TRACE( "module %p type %s name %s lang %04lx level %ld\n",
                     hmod, debugstr_w((LPCWSTR)info->Type),
                     level > 1 ? debugstr_w((LPCWSTR)info->Name) : "",
                     level > 2 ? info->Language : 0, level );

        status = find_entry( hmod, info, level, &res, FALSE );
        if (level == 3 && hmod && !((ULONG_PTR)hmod & 3) &&
            (status == STATUS_RESOURCE_TYPE_NOT_FOUND || status == STATUS_RESOURCE_NAME_NOT_FOUND ||
             status == STATUS_RESOURCE_LANG_NOT_FOUND))
            status = find_module_mui_resource( hmod, info, &res, status );
        if (status == STATUS_SUCCESS) *entry = res;
    }
    __EXCEPT_PAGE_FAULT
    {
        return GetExceptionCode();
    }
    __ENDTRY;
    return status;
}


/* don't penalize other platforms with stuff needed on i386 for compatibility */
#ifdef __i386__
NTSTATUS WINAPI access_resource( HMODULE hmod, const IMAGE_RESOURCE_DATA_ENTRY *entry,
                                 void **ptr, ULONG *size )
#else
static inline NTSTATUS access_resource( HMODULE hmod, const IMAGE_RESOURCE_DATA_ENTRY *entry,
                                        void **ptr, ULONG *size )
#endif
{
    NTSTATUS status;

    __TRY
    {
        ULONG dirsize;
        const void *root = RtlImageDirectoryEntryToData( hmod, TRUE, IMAGE_DIRECTORY_ENTRY_RESOURCE, &dirsize );

        if (!root)
            status = STATUS_RESOURCE_DATA_NOT_FOUND;
        else if (!((ULONG_PTR)hmod & 3) && !resource_contains( root, dirsize, entry, sizeof(*entry) ))
            status = access_module_mui_resource( hmod, entry, ptr, size );
        else
        {
            if (ptr)
            {
                BOOL is_data_file = is_data_file_module(hmod);
                hmod = (HMODULE)((ULONG_PTR)hmod & ~3);
                if (is_data_file)
                    *ptr = RtlImageRvaToVa( RtlImageNtHeader(hmod), hmod, entry->OffsetToData, NULL );
                else
                    *ptr = (char *)hmod + entry->OffsetToData;
            }
            if (size) *size = entry->Size;
            status = STATUS_SUCCESS;
        }
    }
    __EXCEPT_PAGE_FAULT
    {
        return GetExceptionCode();
    }
    __ENDTRY;
    return status;
}

/**********************************************************************
 *	LdrAccessResource  (NTDLL.@)
 *
 * NOTE
 * On x86, Shrinker, an executable compressor, depends on the
 * "call access_resource" instruction being there.
 */
#ifdef __i386__
__ASM_STDCALL_FUNC( LdrAccessResource, 16,
    "pushl %ebp\n\t"
    "movl %esp, %ebp\n\t"
    "subl $4,%esp\n\t"
    "pushl 24(%ebp)\n\t"
    "pushl 20(%ebp)\n\t"
    "pushl 16(%ebp)\n\t"
    "pushl 12(%ebp)\n\t"
    "pushl 8(%ebp)\n\t"
    "call " __ASM_STDCALL("access_resource",16) "\n\t"
    "leave\n\t"
    "ret $16"
)
#else
NTSTATUS WINAPI LdrAccessResource( HMODULE hmod, const IMAGE_RESOURCE_DATA_ENTRY *entry,
                                   void **ptr, ULONG *size )
{
    return access_resource( hmod, entry, ptr, size );
}
#endif

/**********************************************************************
 *	RtlFindMessage  (NTDLL.@)
 */
NTSTATUS WINAPI RtlFindMessage( HMODULE hmod, ULONG type, ULONG lang,
                                ULONG msg_id, const MESSAGE_RESOURCE_ENTRY **ret )
{
    const MESSAGE_RESOURCE_DATA *data;
    const MESSAGE_RESOURCE_BLOCK *block;
    const IMAGE_RESOURCE_DATA_ENTRY *rsrc;
    LDR_RESOURCE_INFO info;
    NTSTATUS status;
    void *ptr;
    unsigned int i;

    info.Type     = type;
    info.Name     = 1;
    info.Language = lang;

    if ((status = LdrFindResource_U( hmod, &info, 3, &rsrc )) != STATUS_SUCCESS)
        return status;
    if ((status = LdrAccessResource( hmod, rsrc, &ptr, NULL )) != STATUS_SUCCESS)
        return status;

    data = ptr;
    block = data->Blocks;
    for (i = 0; i < data->NumberOfBlocks; i++, block++)
    {
        if (msg_id >= block->LowId && msg_id <= block->HighId)
        {
            const MESSAGE_RESOURCE_ENTRY *entry;

            entry = (const MESSAGE_RESOURCE_ENTRY *)((const char *)data + block->OffsetToEntries);
            for (i = msg_id - block->LowId; i > 0; i--)
                entry = (const MESSAGE_RESOURCE_ENTRY *)((const char *)entry + entry->Length);
            *ret = entry;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_MESSAGE_NOT_FOUND;
}
