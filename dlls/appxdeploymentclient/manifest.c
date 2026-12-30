/*
 * Development package manifests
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

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "private.h"
#include "appmodel.h"
#include "wine/package_identity.h"
#include "shlwapi.h"
#undef FileAttributes /* WinRT enum collides with NT file information fields. */
#include "winternl.h"
#include "xmllite.h"
#include "wine/appmodel.h"
#include "wine/debug.h"
#include "wine/rbtree.h"
#include <limits.h>

WINE_DEFAULT_DEBUG_CHANNEL(appx);

static const WCHAR manifest_namespace[] = L"http://schemas.microsoft.com/appx/manifest/foundation/windows10";
static const WCHAR com_namespace[] = L"http://schemas.microsoft.com/appx/manifest/com/windows10";
static const WCHAR phone_namespace[] = L"http://schemas.microsoft.com/appx/2014/phone/manifest";
static const WCHAR desktop6_namespace[] = L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/6";
static const WCHAR virtualization_namespace[] = L"http://schemas.microsoft.com/appx/manifest/virtualization/windows10";

#define MAX_TARGET_DEVICE_FAMILIES 128
#define MAX_TARGET_DEVICE_FAMILY_NAME 32767
#define MAX_LOOSE_MANIFEST_BYTES (4 * 1024 * 1024)

struct manifest_application
{
    struct manifest_application *next;
    WCHAR *id, *executable, *entry_point;
    BOOL extra_attributes;
};

struct manifest_com_server
{
    UINT32 owner;
    GUID clsid;
    WCHAR *executable, *arguments, *server_display_name, *class_display_name;
};

struct manifest_dependency
{
    struct manifest_dependency *next;
    WCHAR *name, *publisher;
    PACKAGE_VERSION minimum_version;
};

struct manifest_extension_node
{
    struct manifest_extension_node *next;
    struct wine_package_v5_node value;
    WCHAR *strings[WINE_V5_STRING_FIELDS];
    UINT text_length;
};

struct manifest_extension
{
    struct manifest_extension *next;
    struct manifest_extension_node *nodes, **node_tail;
    UINT32 owner, type, node_count;
};

struct namespace_name
{
    const WCHAR *str;
    size_t len;
};

struct manifest_namespace
{
    struct rb_entry entry;
    struct namespace_name name;
    WCHAR text[];
};

enum package_manifest_fallback
{
    PACKAGE_MANIFEST_FALLBACK_NONE,
    PACKAGE_MANIFEST_FALLBACK_EXTENSIONS,
};

struct manifest
{
    WCHAR *name, *publisher, *resource_id, *architecture_name;
    UINT32 architecture;
    PACKAGE_VERSION version;
    struct manifest_application *applications;
    struct manifest_dependency *dependencies;
    struct manifest_extension *extensions, **extension_tail;
    struct manifest_com_server com_server;
    struct wine_package_target_family *families;
    struct rb_tree ignored_namespaces;
    UINT32 application_count, dependency_count, family_count;
    UINT32 extension_count, extension_bytes;
    size_t family_capacity;
    BOOL framework, applications_present, capabilities_present, dependencies_present, phone_identity_present;
    BOOL equivalent_application_ids, deployment_applicability;
    BOOL read_extension_metadata, package_extensions_present;
    BOOL properties_present, registry_write_virtualization_present;
    enum package_manifest_fallback *fallback;
};

static void free_application( struct manifest_application *app )
{
    free( app->id );
    free( app->executable );
    free( app->entry_point );
    free( app );
}

static void free_dependency( struct manifest_dependency *dependency )
{
    free( dependency->name );
    free( dependency->publisher );
    free( dependency );
}

static void free_manifest_namespace( struct rb_entry *entry, void *context )
{
    (void)context;
    free( RB_ENTRY_VALUE( entry, struct manifest_namespace, entry ) );
}

static void free_manifest( struct manifest *manifest )
{
    struct manifest_extension_node *node;
    struct manifest_extension *extension;
    struct manifest_dependency *dependency;
    struct manifest_application *app;
    UINT32 i;

    while ((app = manifest->applications))
    {
        manifest->applications = app->next;
        free_application( app );
    }
    while ((dependency = manifest->dependencies))
    {
        manifest->dependencies = dependency->next;
        free_dependency( dependency );
    }
    while ((extension = manifest->extensions))
    {
        manifest->extensions = extension->next;
        while ((node = extension->nodes))
        {
            extension->nodes = node->next;
            for (i = 0; i < ARRAY_SIZE(node->strings); ++i) free( node->strings[i] );
            free( node );
        }
        free( extension );
    }
    free( manifest->com_server.executable );
    free( manifest->com_server.arguments );
    free( manifest->com_server.server_display_name );
    free( manifest->com_server.class_display_name );
    rb_destroy( &manifest->ignored_namespaces, free_manifest_namespace, NULL );
    free( manifest->name );
    free( manifest->publisher );
    free( manifest->resource_id );
    free( manifest->architecture_name );
    for (i = 0; i < manifest->family_count; ++i) free( manifest->families[i].name );
    free( manifest->families );
}

void package_applicability_clear( struct wine_package_applicability *applicability )
{
    UINT32 i;

    for (i = 0; i < applicability->family_count; ++i) free( applicability->families[i].name );
    free( applicability->families );
    *applicability = (struct wine_package_applicability){0};
}

static BOOL xml_string_has_nul( const WCHAR *value, UINT len )
{
    while (len--) if (!*value++) return TRUE;
    return FALSE;
}

static HRESULT read_bounded_attribute( IXmlReader *reader, const WCHAR *name, BOOL required, UINT limit, WCHAR **out )
{
    const WCHAR *value;
    HRESULT hr, move_hr;
    UINT len;

    *out = NULL;
    hr = IXmlReader_MoveToAttributeByName( reader, name, NULL );
    if (hr == S_FALSE) return required ? APPX_E_INVALID_MANIFEST : S_OK;
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = IXmlReader_GetValue( reader, &value, &len )))
    {
        if (len > limit || xml_string_has_nul( value, len )) hr = APPX_E_INVALID_MANIFEST;
        else if (!(*out = calloc( (SIZE_T)len + 1, sizeof(WCHAR) ))) hr = E_OUTOFMEMORY;
        else memcpy( *out, value, len * sizeof(WCHAR) );
    }
    move_hr = IXmlReader_MoveToElement( reader );
    if (SUCCEEDED(hr) && FAILED(move_hr)) hr = move_hr;
    return hr;
}

static HRESULT read_attribute( IXmlReader *reader, const WCHAR *name, BOOL required, WCHAR **out )
{
    return read_bounded_attribute( reader, name, required, UINT_MAX, out );
}

static BOOL xml_string_equal( const WCHAR *value, UINT len, const WCHAR *expected )
{
    return len == wcslen( expected ) && !memcmp( value, expected, len * sizeof(WCHAR) );
}

static BOOL xml_space( WCHAR c )
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* The URI identifies a schema, not the domain hosting the identifier.
 * Preserve the Windows manifest namespaces published in the MSIX schemas
 * and the schema reference, even if this reader supports only part of them. */
static BOOL is_manifest_schema_namespace( const WCHAR *uri, UINT len )
{
    static const WCHAR *const namespaces[] =
    {
        manifest_namespace,
        phone_namespace,
        L"http://schemas.microsoft.com/appx/2013/bundle",
        L"http://schemas.microsoft.com/appx/2016/bundle",
        L"http://schemas.microsoft.com/appx/2017/bundle",
        L"http://schemas.microsoft.com/appx/2018/bundle",
        L"http://schemas.microsoft.com/appx/2019/bundle",
        L"http://schemas.microsoft.com/appx/manifest/cloudfiles/windows10",
        com_namespace,
        L"http://schemas.microsoft.com/appx/manifest/com/windows10/2",
        L"http://schemas.microsoft.com/appx/manifest/com/windows10/3",
        L"http://schemas.microsoft.com/appx/manifest/com/windows10/4",
        L"http://schemas.microsoft.com/appx/manifest/com/windows10/5",
        L"http://schemas.microsoft.com/appx/manifest/deployment/windows10",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/10",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/11",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/2",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/3",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/4",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/5",
        desktop6_namespace,
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/7",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/8",
        L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/9",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/2",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities/2",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities/3",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities/4",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities/5",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities/6",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/windowscapabilities",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/windowscapabilities/2",
        L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/windowscapabilities/3",
        L"http://schemas.microsoft.com/appx/manifest/heap/windows10",
        L"http://schemas.microsoft.com/appx/manifest/holographic/windows10",
        L"http://schemas.microsoft.com/appx/manifest/iot/windows10",
        L"http://schemas.microsoft.com/appx/manifest/iot/windows10/2",
        L"http://schemas.microsoft.com/appx/manifest/mobile/windows10",
        L"http://schemas.microsoft.com/appx/manifest/preview/windows10/msixappcompatsupport",
        L"http://schemas.microsoft.com/appx/manifest/preview/windows10/msixappcompatsupport/3",
        L"http://schemas.microsoft.com/appx/manifest/preview/windows10/security",
        L"http://schemas.microsoft.com/appx/manifest/preview/windows10/security/2",
        L"http://schemas.microsoft.com/appx/manifest/printsupport/windows10",
        L"http://schemas.microsoft.com/appx/manifest/serverpreview/windows10",
        L"http://schemas.microsoft.com/appx/manifest/types",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/10",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/11",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/12",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/13",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/15",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/16",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/17",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/2",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/3",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/4",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/5",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/6",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/7",
        L"http://schemas.microsoft.com/appx/manifest/uap/windows10/8",
        L"http://schemas.microsoft.com/appx/manifest/virtualization/windows10",
        L"http://schemas.microsoft.com/appx/manifest/xbox/thresholdpreview",
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(namespaces); ++i)
        if (xml_string_equal( uri, len, namespaces[i] )) return TRUE;
    return FALSE;
}

static int compare_namespace_names( const void *key, const struct rb_entry *entry )
{
    const struct namespace_name *a = key;
    const struct namespace_name *b = &RB_ENTRY_VALUE( entry, struct manifest_namespace, entry )->name;

    if (a->len != b->len) return a->len < b->len ? -1 : 1;
    return memcmp( a->str, b->str, a->len * sizeof(WCHAR) );
}

static HRESULT add_namespace_name( struct rb_tree *tree, const struct namespace_name *name )
{
    struct manifest_namespace *ns;

    if (rb_get( tree, name )) return S_OK;
    if (name->len > (SIZE_MAX - sizeof(*ns)) / sizeof(WCHAR)) return E_OUTOFMEMORY;
    if (!(ns = malloc( sizeof(*ns) + name->len * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( ns->text, name->str, name->len * sizeof(WCHAR) );
    ns->name.str = ns->text;
    ns->name.len = name->len;
    rb_put( tree, &ns->name, &ns->entry );
    return S_OK;
}

static HRESULT resolve_ignorable_namespaces( IXmlReader *reader, struct manifest *manifest,
                                             struct rb_tree *prefixes )
{
    static const WCHAR declaration[] = L"xmlns:";
    struct namespace_name key;
    const WCHAR *value;
    struct rb_entry *entry;
    HRESULT hr, move_hr;
    UINT len;

    for (hr = IXmlReader_MoveToFirstAttribute( reader ); hr == S_OK;
         hr = IXmlReader_MoveToNextAttribute( reader ))
    {
        if (FAILED(hr = IXmlReader_GetQualifiedName( reader, &value, &len ))) break;
        /* The default xmlns declaration defines no prefix. */
        if (len < ARRAY_SIZE(declaration) || memcmp( value, declaration, sizeof(declaration) - sizeof(WCHAR) ))
            continue;
        key.str = value + ARRAY_SIZE(declaration) - 1;
        key.len = len - ARRAY_SIZE(declaration) + 1;
        if (!(entry = rb_get( prefixes, &key ))) continue;

        if (FAILED(hr = IXmlReader_GetValue( reader, &value, &len ))) break;
        if (!len || xml_string_has_nul( value, len ))
        {
            hr = APPX_E_INVALID_MANIFEST;
            break;
        }
        if (!is_manifest_schema_namespace( value, len ))
        {
            key.str = value;
            key.len = len;
            if (FAILED(hr = add_namespace_name( &manifest->ignored_namespaces, &key ))) break;
        }
        rb_remove( prefixes, entry );
        free_manifest_namespace( entry, NULL );
        if (!prefixes->root) break;
    }
    move_hr = IXmlReader_MoveToElement( reader );
    if (FAILED(hr)) return hr;
    if (FAILED(move_hr)) return move_hr;
    return prefixes->root ? APPX_E_INVALID_MANIFEST : S_OK;
}

static HRESULT read_ignorable_prefixes( IXmlReader *reader, struct rb_tree *prefixes )
{
    const WCHAR *value, *start, *end, *limit;
    struct namespace_name key;
    HRESULT hr, move_hr;
    UINT len;

    for (hr = IXmlReader_MoveToFirstAttribute( reader ); hr == S_OK;
         hr = IXmlReader_MoveToNextAttribute( reader ))
    {
        if (FAILED(hr = IXmlReader_GetQualifiedName( reader, &value, &len ))) break;
        if (!xml_string_equal( value, len, L"IgnorableNamespaces" )) continue;
        if (FAILED(hr = IXmlReader_GetValue( reader, &value, &len ))) break;
        if (xml_string_has_nul( value, len ))
        {
            hr = APPX_E_INVALID_MANIFEST;
            break;
        }
        limit = value + len;
        for (start = value; start < limit; start = end)
        {
            while (start < limit && xml_space( *start )) ++start;
            if (start == limit) break;
            for (end = start; end < limit && !xml_space( *end ); ++end) {}
            key.str = start;
            key.len = end - start;
            /* xmlns is reserved for declaring namespaces, never an ignorable prefix. */
            if (xml_string_equal( start, key.len, L"xmlns" ))
            {
                hr = APPX_E_INVALID_MANIFEST;
                break;
            }
            if (FAILED(hr = add_namespace_name( prefixes, &key ))) break;
        }
        break;
    }
    move_hr = IXmlReader_MoveToElement( reader );
    if (FAILED(hr)) return hr;
    return FAILED(move_hr) ? move_hr : S_OK;
}

static HRESULT read_ignorable_namespaces( IXmlReader *reader, struct manifest *manifest )
{
    struct rb_tree prefixes;
    HRESULT hr;

    rb_init( &manifest->ignored_namespaces, compare_namespace_names );
    rb_init( &prefixes, compare_namespace_names );
    hr = read_ignorable_prefixes( reader, &prefixes );
    if (SUCCEEDED(hr) && prefixes.root) hr = resolve_ignorable_namespaces( reader, manifest, &prefixes );
    rb_destroy( &prefixes, free_manifest_namespace, NULL );
    return hr;
}

static HRESULT is_ignored_namespace( IXmlReader *reader, const struct manifest *manifest, BOOL *ignored )
{
    struct namespace_name key;
    HRESULT hr;
    UINT len;

    *ignored = FALSE;
    if (!manifest->ignored_namespaces.root) return S_OK;
    if (FAILED(hr = IXmlReader_GetNamespaceUri( reader, &key.str, &len ))) return hr;
    key.len = len;
    *ignored = !!rb_get( &manifest->ignored_namespaces, &key );
    return S_OK;
}

static BOOL valid_phone_guid( const WCHAR *value, UINT length )
{
    UINT i;

    if (length != 36) return FALSE;
    for (i = 0; i < length; ++i)
    {
        if (i == 8 || i == 13 || i == 18 || i == 23)
        {
            if (value[i] != '-') return FALSE;
        }
        else if (!((value[i] >= '0' && value[i] <= '9') ||
                   (value[i] >= 'a' && value[i] <= 'f') ||
                   (value[i] >= 'A' && value[i] <= 'F'))) return FALSE;
    }
    return TRUE;
}

static HRESULT read_phone_identity( IXmlReader *reader )
{
    static const WCHAR xmlns_namespace[] = L"http://www.w3.org/2000/xmlns/";
    const WCHAR *name, *ns, *value;
    UINT name_len, ns_len, value_len, attributes = 0;
    HRESULT hr, move_hr;

    for (hr = IXmlReader_MoveToFirstAttribute( reader ); hr == S_OK;
         hr = IXmlReader_MoveToNextAttribute( reader ))
    {
        if (FAILED(hr = IXmlReader_GetLocalName( reader, &name, &name_len )) ||
            FAILED(hr = IXmlReader_GetNamespaceUri( reader, &ns, &ns_len ))) break;
        if (xml_string_equal( ns, ns_len, xmlns_namespace )) continue;
        if (ns_len)
        {
            hr = xml_string_equal( ns, ns_len, phone_namespace ) ? APPX_E_INVALID_MANIFEST : E_NOTIMPL;
            break;
        }
        if (xml_string_equal( name, name_len, L"PhoneProductId" )) attributes |= 1;
        else if (xml_string_equal( name, name_len, L"PhonePublisherId" )) attributes |= 2;
        else { hr = APPX_E_INVALID_MANIFEST; break; }
        if (FAILED(hr = IXmlReader_GetValue( reader, &value, &value_len ))) break;
        if (!valid_phone_guid( value, value_len )) { hr = APPX_E_INVALID_MANIFEST; break; }
    }
    move_hr = IXmlReader_MoveToElement( reader );
    if (FAILED(hr)) return hr;
    if (FAILED(move_hr)) return move_hr;
    return attributes == 3 ? S_OK : APPX_E_INVALID_MANIFEST;
}

static BOOL parse_version( const WCHAR *str, PACKAGE_VERSION *version )
{
    UINT digit, i, value;
    UINT64 result = 0;

    for (i = 0; i < 4; ++i)
    {
        if (*str < '0' || *str > '9') return FALSE;
        value = 0;
        do
        {
            digit = *str++ - '0';
            if (value > (65535 - digit) / 10) return FALSE;
            value = value * 10 + digit;
        } while (*str >= '0' && *str <= '9');
        result = (result << 16) | value;
        if (i < 3 && *str++ != '.') return FALSE;
    }
    if (*str) return FALSE;
    version->Version = result;
    return TRUE;
}

static BOOL parse_target_family_version( const WCHAR *str, PACKAGE_VERSION *version )
{
    const WCHAR *p = str;
    UINT i;

    for (i = 0; i < 4; ++i)
    {
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') return FALSE;
        while (*p >= '0' && *p <= '9') ++p;
        if (i < 3)
        {
            if (*p++ != '.') return FALSE;
        }
        else if (*p) return FALSE;
    }
    return parse_version( str, version );
}

static HRESULT read_identity( IXmlReader *reader, struct manifest *manifest )
{
    static const struct { const WCHAR *name; UINT32 code; } architectures[] =
    {
        {L"x86", PROCESSOR_ARCHITECTURE_INTEL},
        {L"x64", PROCESSOR_ARCHITECTURE_AMD64},
        {L"arm", PROCESSOR_ARCHITECTURE_ARM},
        {L"arm64", PROCESSOR_ARCHITECTURE_ARM64},
        {L"neutral", PROCESSOR_ARCHITECTURE_NEUTRAL},
    };
    WCHAR *version = NULL;
    HRESULT hr;
    UINT i;

    if (manifest->name) return APPX_E_INVALID_MANIFEST;
    if (FAILED(hr = read_attribute( reader, L"Name", TRUE, &manifest->name )) ||
        FAILED(hr = read_attribute( reader, L"Publisher", TRUE, &manifest->publisher )) ||
        FAILED(hr = read_attribute( reader, L"ResourceId", FALSE, &manifest->resource_id )) ||
        FAILED(hr = read_attribute( reader, L"ProcessorArchitecture", FALSE, &manifest->architecture_name )) ||
        FAILED(hr = read_attribute( reader, L"Version", TRUE, &version )))
    {
        free( version );
        return hr;
    }
    if (!parse_version( version, &manifest->version )) hr = APPX_E_INVALID_MANIFEST;
    free( version );
    if (FAILED(hr)) return hr;

    if (!manifest->resource_id && !(manifest->resource_id = wcsdup( L"" ))) return E_OUTOFMEMORY;
    if (!manifest->architecture_name && !(manifest->architecture_name = wcsdup( L"neutral" ))) return E_OUTOFMEMORY;
    if (!wine_package_valid_string( manifest->name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
        !wine_package_valid_string( manifest->resource_id, PACKAGE_RESOURCEID_MIN_LENGTH, PACKAGE_RESOURCEID_MAX_LENGTH ) ||
        wcslen( manifest->publisher ) < PACKAGE_PUBLISHER_MIN_LENGTH ||
        wcslen( manifest->publisher ) > PACKAGE_PUBLISHER_MAX_LENGTH) return APPX_E_INVALID_MANIFEST;
    for (i = 0; i < ARRAY_SIZE(architectures); ++i)
        if (!wcscmp( manifest->architecture_name, architectures[i].name ))
        {
            manifest->architecture = architectures[i].code;
            return S_OK;
        }
    return APPX_E_INVALID_MANIFEST;
}

/* Attributes in the admitted shape are unqualified. Namespace declarations
 * can appear on any element and do not contribute declaration fields. */
static HRESULT check_attributes( IXmlReader *reader, const WCHAR *const *allowed, unsigned int count )
{
    const WCHAR *name, *ns;
    UINT name_len, ns_len, i;
    HRESULT hr, move_hr;

    for (hr = IXmlReader_MoveToFirstAttribute( reader ); hr == S_OK; hr = IXmlReader_MoveToNextAttribute( reader ))
    {
        if (FAILED(hr = IXmlReader_GetLocalName( reader, &name, &name_len )) ||
            FAILED(hr = IXmlReader_GetNamespaceUri( reader, &ns, &ns_len ))) break;
        if (xml_string_equal( ns, ns_len, L"http://www.w3.org/2000/xmlns/" )) continue;
        for (i = 0; i < count; ++i)
            if (xml_string_equal( name, name_len, allowed[i] )) break;
        if (i == count) hr = E_NOTIMPL;
        else if (ns_len) hr = APPX_E_INVALID_MANIFEST;
        if (FAILED(hr)) break;
    }
    move_hr = IXmlReader_MoveToElement( reader );
    return FAILED(hr) ? hr : FAILED(move_hr) ? move_hr : S_OK;
}

static HRESULT read_application( IXmlReader *reader, struct manifest *manifest, struct manifest_application **owner )
{
    static const WCHAR *const attributes[] = {L"Id", L"Executable", L"EntryPoint"};
    struct manifest_application *app, **tail;
    HRESULT hr;

    if (!(app = calloc( 1, sizeof(*app) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = read_attribute( reader, L"Id", TRUE, &app->id )) ||
        FAILED(hr = read_attribute( reader, L"Executable", TRUE, &app->executable )) ||
        FAILED(hr = read_attribute( reader, L"EntryPoint", TRUE, &app->entry_point ))) goto failed;
    if (!wine_package_valid_name( app->id, 1, PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH - 1 ) ||
        !wine_package_valid_executable( app->executable ))
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto failed;
    }
    /* Keep the existing catalog spelling for both supported manifest values. */
    if (!wcscmp( app->entry_point, L"windows.fullTrustApplication" ))
        wcscpy( app->entry_point, L"Windows.FullTrustApplication" );
    else if (!wine_package_entry_point( app->entry_point ))
    {
        FIXME( "Entry point %s is not supported.\n", debugstr_w(app->entry_point) );
        hr = E_NOTIMPL;
        goto failed;
    }
    for (tail = &manifest->applications; *tail; tail = &(*tail)->next)
    {
        if (!wcscmp( (*tail)->id, app->id ))
        {
            hr = APPX_E_INVALID_MANIFEST;
            goto failed;
        }
        if (manifest->application_count < WINE_PACKAGE_V4_MAX_APPLICATIONS && !manifest->equivalent_application_ids &&
            wine_package_names_equal( (*tail)->id, app->id ))
            manifest->equivalent_application_ids = TRUE;
    }
    /* An extension owner with additional launch attributes is outside this
     * slice. Keep ordinary application attribute handling as before. */
    app->extra_attributes = FAILED(check_attributes( reader, attributes, ARRAY_SIZE(attributes) ));
    *tail = app;
    ++manifest->application_count;
    *owner = IXmlReader_IsEmptyElement( reader ) ? NULL : app;
    return S_OK;

failed:
    free_application( app );
    return hr;
}

static HRESULT validate_dependency_attributes( IXmlReader *reader )
{
    HRESULT hr, move_hr;
    const WCHAR *name, *ns;
    UINT name_len, ns_len;

    for (hr = IXmlReader_MoveToFirstAttribute( reader ); hr == S_OK;
         hr = IXmlReader_MoveToNextAttribute( reader ))
    {
        if (FAILED(hr = IXmlReader_GetLocalName( reader, &name, &name_len )) ||
            FAILED(hr = IXmlReader_GetNamespaceUri( reader, &ns, &ns_len ))) break;
        if (xml_string_equal( ns, ns_len, L"http://www.w3.org/2000/xmlns/" )) continue;
        if (ns_len || (!xml_string_equal( name, name_len, L"Name" ) &&
            !xml_string_equal( name, name_len, L"Publisher" ) &&
            !xml_string_equal( name, name_len, L"MinVersion" )))
        {
            FIXME( "Package dependency attribute %s is not supported.\n", debugstr_wn(name, name_len) );
            hr = E_NOTIMPL;
            break;
        }
    }
    move_hr = IXmlReader_MoveToElement( reader );
    return FAILED(hr) ? hr : move_hr;
}

static HRESULT read_dependency( IXmlReader *reader, struct manifest *manifest )
{
    struct manifest_dependency *dependency, **tail;
    WCHAR *version = NULL;
    HRESULT hr;

    if (FAILED(hr = validate_dependency_attributes( reader ))) return hr;
    if (!(dependency = calloc( 1, sizeof(*dependency) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = read_attribute( reader, L"Name", TRUE, &dependency->name )) ||
        FAILED(hr = read_attribute( reader, L"Publisher", FALSE, &dependency->publisher )) ||
        FAILED(hr = read_attribute( reader, L"MinVersion", TRUE, &version ))) goto done;
    if (!wine_package_valid_string( dependency->name, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH ) ||
        !parse_version( version, &dependency->minimum_version ))
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    if (!dependency->publisher)
    {
        FIXME( "Package dependencies without a publisher are not supported.\n" );
        hr = E_NOTIMPL;
        goto done;
    }
    if (wcslen( dependency->publisher ) < PACKAGE_PUBLISHER_MIN_LENGTH ||
        wcslen( dependency->publisher ) > PACKAGE_PUBLISHER_MAX_LENGTH)
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    for (tail = &manifest->dependencies; *tail; tail = &(*tail)->next)
        if (!wcsicmp( (*tail)->name, dependency->name ))
        {
            hr = APPX_E_INVALID_MANIFEST;
            goto done;
        }
    *tail = dependency;
    ++manifest->dependency_count;
    dependency = NULL;

done:
    free( version );
    if (dependency) free_dependency( dependency );
    return hr;
}

static HRESULT read_target_family( IXmlReader *reader, struct manifest *manifest )
{
    static const WCHAR *const attributes[] = {L"Name", L"MinVersion", L"MaxVersionTested"};
    struct wine_package_target_family family = {0}, *families;
    PACKAGE_VERSION minimum_version, maximum_tested;
    WCHAR *minimum = NULL, *maximum = NULL;
    size_t capacity;
    UINT32 i;
    HRESULT hr;

    if (FAILED(hr = check_attributes( reader, attributes, ARRAY_SIZE(attributes) )) ||
        FAILED(hr = read_attribute( reader, L"Name", TRUE, &family.name )) ||
        FAILED(hr = read_attribute( reader, L"MinVersion", TRUE, &minimum )) ||
        FAILED(hr = read_attribute( reader, L"MaxVersionTested", TRUE, &maximum ))) goto done;
    if (!wine_package_valid_name( family.name, 1, MAX_TARGET_DEVICE_FAMILY_NAME ) ||
        !parse_target_family_version( minimum, &minimum_version ) ||
        !parse_target_family_version( maximum, &maximum_tested ) ||
        minimum_version.Version > maximum_tested.Version)
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    family.minimum_version = minimum_version.Version;
    family.maximum_tested = maximum_tested.Version;
    if (manifest->family_count == MAX_TARGET_DEVICE_FAMILIES)
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    for (i = 0; i < manifest->family_count; ++i)
        if (!wcsicmp( manifest->families[i].name, family.name ))
        {
            hr = APPX_E_INVALID_MANIFEST;
            goto done;
        }
    if (manifest->family_count == manifest->family_capacity)
    {
        if (manifest->family_capacity > ~(UINT32)0 / 2)
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        capacity = manifest->family_capacity ? manifest->family_capacity * 2 : 2;
        if (capacity > ~(UINT32)0 || capacity > ~(size_t)0 / sizeof(*families) ||
            !(families = realloc( manifest->families, capacity * sizeof(*families) )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        manifest->families = families;
        manifest->family_capacity = capacity;
    }
    manifest->families[manifest->family_count++] = family;
    family.name = NULL;
    hr = S_OK;

done:
    free( family.name );
    free( minimum );
    free( maximum );
    return hr;
}

static HRESULT read_com_server( IXmlReader *reader, struct manifest_com_server *server )
{
    static const WCHAR *const attributes[] = {L"Executable", L"Arguments", L"DisplayName"};
    HRESULT hr;

    if (FAILED(hr = read_attribute( reader, L"Executable", TRUE, &server->executable )) ||
        FAILED(hr = read_attribute( reader, L"Arguments", FALSE, &server->arguments )) ||
        FAILED(hr = read_attribute( reader, L"DisplayName", FALSE, &server->server_display_name ))) return hr;
    if (!wine_package_valid_executable( server->executable ) ||
        (server->arguments && !wine_package_valid_com_arguments( server->arguments )) ||
        (server->server_display_name && !wine_package_valid_com_display_name( server->server_display_name )))
        return APPX_E_INVALID_MANIFEST;
    return check_attributes( reader, attributes, ARRAY_SIZE(attributes) );
}

static HRESULT read_com_class( IXmlReader *reader, struct manifest_com_server *server )
{
    static const WCHAR *const attributes[] = {L"Id", L"DisplayName"};
    UNICODE_STRING guid;
    WCHAR bracketed[39], *id;
    HRESULT hr;

    hr = read_attribute( reader, L"Id", TRUE, &id );
    if (SUCCEEDED(hr))
    {
        if (wcslen( id ) != 36) hr = APPX_E_INVALID_MANIFEST;
        else
        {
            bracketed[0] = L'{';
            memcpy( bracketed + 1, id, 36 * sizeof(WCHAR) );
            bracketed[37] = L'}';
            bracketed[38] = 0;
            RtlInitUnicodeString( &guid, bracketed );
            if (RtlGUIDFromString( &guid, &server->clsid )) hr = APPX_E_INVALID_MANIFEST;
        }
    }
    free( id );
    if (FAILED(hr)) return hr;
    if (FAILED(hr = read_attribute( reader, L"DisplayName", FALSE, &server->class_display_name ))) return hr;
    if (server->class_display_name && !wine_package_valid_com_display_name( server->class_display_name ))
        return APPX_E_INVALID_MANIFEST;
    return check_attributes( reader, attributes, ARRAY_SIZE(attributes) );
}

enum application_extension_depth
{
    APPLICATION_DEPTH = 2,
    EXTENSIONS_DEPTH,
    EXTENSION_DEPTH,
    COM_SERVER_DEPTH,
    EXE_SERVER_DEPTH,
    COM_CLASS_DEPTH,
};

struct application_extensions
{
    struct manifest_application *owner;
    UINT last_depth;
    BOOL open;
};

static UINT extension_category( const WCHAR *category )
{
    static const WCHAR *const categories[] =
    {
        [WINE_V5_COM_EXTENSION] = L"windows.comServer",
        [WINE_V5_ALIAS_EXTENSION] = L"windows.appExecutionAlias",
        [WINE_V5_URI_HANDLER_EXTENSION] = L"windows.appUriHandler",
        [WINE_V5_ASSOCIATION_EXTENSION] = L"windows.fileTypeAssociation",
        [WINE_V5_PROTOCOL_EXTENSION] = L"windows.protocol",
        [WINE_V5_FULL_TRUST_EXTENSION] = L"windows.fullTrustProcess",
        [WINE_V5_FIREWALL_EXTENSION] = L"windows.firewallRules",
        [WINE_V5_CACHE_EXTENSION] = L"windows.publisherCacheFolders",
        [WINE_V5_PROXY_EXTENSION] = L"windows.activatableClass.proxyStub",
    };
    UINT i;

    for (i = 1; i < ARRAY_SIZE(categories); ++i)
        if (!wcscmp( category, categories[i] )) return i;
    return 0;
}

static HRESULT read_application_extensions( IXmlReader *reader, XmlNodeType type, struct manifest *manifest,
                                            struct application_extensions *extensions )
{
    static const WCHAR *const names[] = {L"Extension", L"ComServer", L"ExeServer", L"Class"};
    static const WCHAR *const category_attr[] = {L"Category"};
    const WCHAR *name, *ns, *text;
    UINT name_len, ns_len, depth, len, i;
    WCHAR *category;
    HRESULT hr;

    if (type != XmlNodeType_Element && type != XmlNodeType_EndElement)
    {
        if (!extensions->open) return S_FALSE;
        if (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace)
        {
            if (FAILED(hr = IXmlReader_GetValue( reader, &text, &len ))) return hr;
            for (i = 0; i < len; ++i) if (!xml_space( text[i] )) return APPX_E_INVALID_MANIFEST;
        }
        return S_OK;
    }
    if (FAILED(hr = IXmlReader_GetDepth( reader, &depth ))) return hr;
    if (type == XmlNodeType_EndElement)
    {
        /* XmlLite counts the closing element until the next read. */
        if (!depth) return APPX_E_INVALID_MANIFEST;
        --depth;
        if (depth == APPLICATION_DEPTH) extensions->owner = NULL;
        if (!extensions->open) return S_FALSE;
        /* Every node except Class must have reached its required child. */
        if (depth < COM_CLASS_DEPTH && extensions->last_depth <= depth) return APPX_E_INVALID_MANIFEST;
        if (depth == EXTENSIONS_DEPTH) extensions->open = FALSE;
        return S_OK;
    }
    if (FAILED(hr = IXmlReader_GetLocalName( reader, &name, &name_len )) ||
        FAILED(hr = IXmlReader_GetNamespaceUri( reader, &ns, &ns_len ))) return hr;
    if (!extensions->open)
    {
        if (depth <= APPLICATION_DEPTH) return S_FALSE;
        if (!xml_string_equal( name, name_len, L"Extensions" ))
            return xml_string_equal( ns, ns_len, com_namespace ) ? APPX_E_INVALID_MANIFEST : S_FALSE;
        if (depth != EXTENSIONS_DEPTH || !extensions->owner || extensions->last_depth ||
            !xml_string_equal( ns, ns_len, manifest_namespace ) || IXmlReader_IsEmptyElement( reader ))
            return APPX_E_INVALID_MANIFEST;
        if (FAILED(hr = check_attributes( reader, NULL, 0 ))) return hr;
        extensions->open = TRUE;
        extensions->last_depth = depth;
        return S_OK;
    }

    if (!xml_string_equal( ns, ns_len, com_namespace ))
    {
        if (depth == EXTENSION_DEPTH && xml_string_equal( name, name_len, L"Extension" ) &&
            is_manifest_schema_namespace( ns, ns_len ))
        {
            if (manifest->fallback)
            {
                if (SUCCEEDED(hr = read_bounded_attribute( reader, L"Category", TRUE, 64, &category )) &&
                    extension_category( category ))
                    *manifest->fallback = PACKAGE_MANIFEST_FALLBACK_EXTENSIONS;
                free( category );
                if (hr == E_OUTOFMEMORY) return hr;
            }
            return E_NOTIMPL;
        }
        if (depth == EXE_SERVER_DEPTH &&
            xml_string_equal( ns, ns_len, L"http://schemas.microsoft.com/appx/manifest/com/windows10/3" ))
            return E_NOTIMPL;
        return APPX_E_INVALID_MANIFEST;
    }
    if (depth == EXE_SERVER_DEPTH &&
        (xml_string_equal( name, name_len, L"SurrogateServer" ) || xml_string_equal( name, name_len, L"TreatAsClass" ) ||
         xml_string_equal( name, name_len, L"ProgId" ))) return E_NOTIMPL;
    if (depth == COM_CLASS_DEPTH + 1 &&
        (xml_string_equal( name, name_len, L"ImplementedCategories" ) || xml_string_equal( name, name_len, L"Conversion" ) ||
         xml_string_equal( name, name_len, L"DataFormats" ) || xml_string_equal( name, name_len, L"MiscStatus" ) ||
         xml_string_equal( name, name_len, L"Verbs" ) || xml_string_equal( name, name_len, L"DefaultIcon" ) ||
         xml_string_equal( name, name_len, L"ToolboxBitmap32" ))) return E_NOTIMPL;
    if (depth < EXTENSION_DEPTH || depth > COM_CLASS_DEPTH ||
        !xml_string_equal( name, name_len, names[depth - EXTENSION_DEPTH] )) return APPX_E_INVALID_MANIFEST;
    if (depth <= extensions->last_depth) return depth == COM_SERVER_DEPTH ? APPX_E_INVALID_MANIFEST : E_NOTIMPL;
    if (depth != extensions->last_depth + 1 || (depth < COM_CLASS_DEPTH && IXmlReader_IsEmptyElement( reader )))
        return APPX_E_INVALID_MANIFEST;
    extensions->last_depth = depth;
    switch (depth)
    {
    case EXTENSION_DEPTH:
        hr = read_attribute( reader, L"Category", TRUE, &category );
        if (SUCCEEDED(hr) && wcscmp( category, L"windows.comServer" ))
            hr = !wcscmp( category, L"windows.comInterface" ) ? E_NOTIMPL : APPX_E_INVALID_MANIFEST;
        free( category );
        if (FAILED(hr)) return hr;
        if (extensions->owner->extra_attributes || manifest->com_server.executable) return E_NOTIMPL;
        manifest->com_server.owner = manifest->application_count - 1;
        return check_attributes( reader, category_attr, ARRAY_SIZE(category_attr) );
    case COM_SERVER_DEPTH:
        return check_attributes( reader, NULL, 0 );
    case EXE_SERVER_DEPTH:
        return read_com_server( reader, &manifest->com_server );
    case COM_CLASS_DEPTH:
        return read_com_class( reader, &manifest->com_server );
    }
    return APPX_E_INVALID_MANIFEST;
}

enum manifest_section { SECTION_NONE, SECTION_APPLICATIONS, SECTION_DEPENDENCIES, SECTION_PROPERTIES };

static BOOL xml_ascii_equal( const WCHAR *value, UINT len, const char *ascii )
{
    UINT i;

    if (len != strlen( ascii )) return FALSE;
    for (i = 0; i < len; ++i) if (value[i] != (unsigned char)ascii[i]) return FALSE;
    return TRUE;
}

static HRESULT read_extension_element_name( IXmlReader *reader,
        const WCHAR **name, UINT *name_len, const WCHAR **ns, UINT *ns_len )
{
    HRESULT hr;

    if (FAILED(hr = IXmlReader_GetLocalName( reader, name, name_len ))) return hr;
    return IXmlReader_GetNamespaceUri( reader, ns, ns_len );
}

static BOOL extension_element_matches( const struct wine_package_v5_schema *schema,
        const WCHAR *name, UINT name_len, const WCHAR *ns, UINT ns_len )
{
    static const WCHAR *const namespaces[] =
    {
        [WINE_V5_NS_FOUNDATION] = manifest_namespace,
        [WINE_V5_NS_UAP] = L"http://schemas.microsoft.com/appx/manifest/uap/windows10",
        [WINE_V5_NS_UAP2] = L"http://schemas.microsoft.com/appx/manifest/uap/windows10/2",
        [WINE_V5_NS_UAP3] = L"http://schemas.microsoft.com/appx/manifest/uap/windows10/3",
        [WINE_V5_NS_DESKTOP] = L"http://schemas.microsoft.com/appx/manifest/desktop/windows10",
        [WINE_V5_NS_DESKTOP2] = L"http://schemas.microsoft.com/appx/manifest/desktop/windows10/2",
        [WINE_V5_NS_COM] = com_namespace,
        [WINE_V5_NS_VIRTUALIZATION] = virtualization_namespace,
    };

    return xml_ascii_equal( name, name_len, schema->element ) &&
           xml_string_equal( ns, ns_len, namespaces[schema->ns] );
}

static BOOL reserve_extension_bytes( struct manifest *manifest, UINT32 bytes )
{
    if (bytes > WINE_PACKAGE_V5_MAX_SIZE - manifest->extension_bytes) return FALSE;
    manifest->extension_bytes += bytes;
    return TRUE;
}

static HRESULT store_extension_string( struct manifest *manifest, const struct wine_package_v5_field *field,
                                       const WCHAR *value, UINT len, WCHAR **out )
{
    if (*out || !len || len > field->limit || xml_string_has_nul( value, len ) ||
        !reserve_extension_bytes( manifest, (len + 1) * sizeof(WCHAR) )) return APPX_E_INVALID_MANIFEST;
    if (!(*out = calloc( len + 1, sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( *out, value, len * sizeof(WCHAR) );
    return wine_package_v5_string_valid( field, *out ) ? S_OK : APPX_E_INVALID_MANIFEST;
}

static HRESULT read_extension_guid( const WCHAR *value, UINT len, GUID *id )
{
    UNICODE_STRING guid;
    WCHAR bracketed[39];

    if (!valid_phone_guid( value, len )) return APPX_E_INVALID_MANIFEST;
    bracketed[0] = L'{';
    memcpy( bracketed + 1, value, len * sizeof(WCHAR) );
    bracketed[37] = L'}';
    bracketed[38] = 0;
    RtlInitUnicodeString( &guid, bracketed );
    return RtlGUIDFromString( &guid, id ) ? APPX_E_INVALID_MANIFEST : S_OK;
}

static HRESULT read_extension_node_attributes( IXmlReader *reader, struct manifest *manifest,
        const struct wine_package_v5_schema *schema, BOOL root, struct manifest_extension_node *node )
{
    const WCHAR *name, *ns, *value;
    UINT name_len, ns_len, len, i;
    BOOL guid_seen = FALSE;
    HRESULT hr, move_hr;

    for (hr = IXmlReader_MoveToFirstAttribute( reader ); hr == S_OK;
         hr = IXmlReader_MoveToNextAttribute( reader ))
    {
        if (FAILED(hr = read_extension_element_name( reader, &name, &name_len, &ns, &ns_len ))) break;
        if (xml_string_equal( ns, ns_len, L"http://www.w3.org/2000/xmlns/" )) continue;
        if (root && !ns_len && xml_string_equal( name, name_len, L"Category" )) continue;
        if (FAILED(hr = IXmlReader_GetValue( reader, &value, &len ))) break;
        if (schema->guid_attribute && xml_ascii_equal( name, name_len, schema->guid_attribute ))
        {
            if (ns_len || guid_seen) hr = APPX_E_INVALID_MANIFEST;
            else if (SUCCEEDED(hr = read_extension_guid( value, len, &node->value.id ))) guid_seen = TRUE;
        }
        else
        {
            for (i = 0; i < ARRAY_SIZE(schema->fields); ++i)
                if (schema->fields[i].attribute && xml_ascii_equal( name, name_len, schema->fields[i].attribute ))
                    break;
            if (i == ARRAY_SIZE(schema->fields)) hr = E_NOTIMPL;
            else if (ns_len) hr = APPX_E_INVALID_MANIFEST;
            else hr = store_extension_string( manifest, &schema->fields[i], value, len, &node->strings[i] );
        }
        if (FAILED(hr)) break;
    }
    move_hr = IXmlReader_MoveToElement( reader );
    if (FAILED(hr)) return hr;
    if (FAILED(move_hr)) return move_hr;
    if (schema->guid_attribute && !guid_seen) return APPX_E_INVALID_MANIFEST;
    for (i = 0; i < ARRAY_SIZE(schema->fields); ++i)
        if (schema->fields[i].attribute && schema->fields[i].required && !node->strings[i])
            return APPX_E_INVALID_MANIFEST;
    return S_OK;
}

static HRESULT read_extension_node_text( IXmlReader *reader, struct manifest *manifest,
        const struct wine_package_v5_schema *schema, struct manifest_extension_node *node )
{
    const WCHAR *value;
    UINT len, i;
    WCHAR *text;
    HRESULT hr;

    if (FAILED(hr = IXmlReader_GetValue( reader, &value, &len ))) return hr;
    if (!len) return S_OK;
    for (i = 0; i < ARRAY_SIZE(schema->fields); ++i)
    {
        const struct wine_package_v5_field *field = &schema->fields[i];

        if (!field->limit || field->attribute) continue;
        if (len > field->limit - node->text_length || xml_string_has_nul( value, len ) ||
            !reserve_extension_bytes( manifest, (len + !node->strings[i]) * sizeof(WCHAR) ))
            return APPX_E_INVALID_MANIFEST;
        if (!(text = realloc( node->strings[i], (node->text_length + len + 1) * sizeof(WCHAR) )))
            return E_OUTOFMEMORY;
        memcpy( text + node->text_length, value, len * sizeof(WCHAR) );
        node->text_length += len;
        text[node->text_length] = 0;
        node->strings[i] = text;
        return S_OK;
    }
    for (i = 0; i < len; ++i) if (!xml_space( value[i] )) return APPX_E_INVALID_MANIFEST;
    return S_OK;
}

static HRESULT read_extension_node( IXmlReader *reader, struct manifest *manifest, struct manifest_extension *extension,
                                    UINT16 kind, UINT depth, HRESULT *xml_error )
{
    const struct wine_package_v5_schema *schema = wine_package_v5_schema( kind );
    UINT16 counts[WINE_V5_MAX_CHILD_KINDS] = {0};
    struct manifest_extension_node *node;
    const WCHAR *name, *ns;
    UINT name_len, ns_len, i, last = 0;
    HRESULT hr;
    XmlNodeType type;

    if (depth >= WINE_V5_MAX_DEPTH || !reserve_extension_bytes( manifest, sizeof(node->value) ))
        return APPX_E_INVALID_MANIFEST;
    if (!(node = calloc( 1, sizeof(*node) ))) return E_OUTOFMEMORY;
    *extension->node_tail = node;
    extension->node_tail = &node->next;
    ++extension->node_count;
    node->value.type = kind;
    if (FAILED(hr = read_extension_node_attributes( reader, manifest, schema,
                                                     !depth && kind != WINE_V5_REGISTRY_WRITE_VIRTUALIZATION,
                                                     node ))) return hr;
    if (!IXmlReader_IsEmptyElement( reader ))
    {
        while ((hr = IXmlReader_Read( reader, &type )) == S_OK)
        {
            if (type == XmlNodeType_EndElement) break;
            if (type == XmlNodeType_Element)
            {
                if (FAILED(hr = read_extension_element_name( reader, &name, &name_len, &ns, &ns_len ))) return hr;
                for (i = 0; i < ARRAY_SIZE(schema->children) && schema->children[i].type; ++i)
                {
                    kind = schema->children[i].type;
                    if (extension_element_matches( wine_package_v5_schema( kind ), name, name_len, ns, ns_len )) break;
                }
                if (i == ARRAY_SIZE(schema->children) || !schema->children[i].type)
                    return is_manifest_schema_namespace( ns, ns_len ) ? E_NOTIMPL : APPX_E_INVALID_MANIFEST;
                if (!wine_package_v5_take_child( schema, kind, counts, &last )) return APPX_E_INVALID_MANIFEST;
                ++node->value.children;
                if (FAILED(hr = read_extension_node( reader, manifest, extension, kind, depth + 1, xml_error )))
                    return hr;
            }
            else if (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace)
            {
                if (FAILED(hr = read_extension_node_text( reader, manifest, schema, node ))) return hr;
            }
        }
        if (FAILED(hr)) *xml_error = hr;
        if (hr != S_OK) return APPX_E_INVALID_MANIFEST;
    }
    for (i = 0; i < ARRAY_SIZE(schema->fields); ++i)
    {
        const struct wine_package_v5_field *field = &schema->fields[i];

        if (!field->limit || field->attribute) continue;
        if (node->strings[i] ? !wine_package_v5_string_valid( field, node->strings[i] ) : field->required)
            return APPX_E_INVALID_MANIFEST;
    }
    return wine_package_v5_children_complete( schema, counts ) ? S_OK : APPX_E_INVALID_MANIFEST;
}

static HRESULT read_v5_row( IXmlReader *reader, struct manifest *manifest, UINT32 owner,
                            UINT16 kind, HRESULT *xml_error )
{
    struct manifest_extension *extension;

    if (manifest->extension_count == WINE_PACKAGE_V5_MAX_EXTENSIONS ||
        !reserve_extension_bytes( manifest, sizeof(struct wine_package_extension_entry) ))
        return APPX_E_INVALID_MANIFEST;
    if (!(extension = calloc( 1, sizeof(*extension) ))) return E_OUTOFMEMORY;
    *manifest->extension_tail = extension;
    manifest->extension_tail = &extension->next;
    extension->owner = owner;
    extension->type = kind;
    extension->node_tail = &extension->nodes;
    ++manifest->extension_count;
    return read_extension_node( reader, manifest, extension, kind, 0, xml_error );
}

static HRESULT read_v5_extension( IXmlReader *reader, struct manifest *manifest, UINT32 owner, HRESULT *xml_error )
{
    const WCHAR *name, *ns;
    UINT name_len, ns_len, kind;
    WCHAR *category;
    HRESULT hr;

    if (FAILED(hr = read_extension_element_name( reader, &name, &name_len, &ns, &ns_len ))) return hr;
    if (!xml_string_equal( name, name_len, L"Extension" ) || !is_manifest_schema_namespace( ns, ns_len ))
        return APPX_E_INVALID_MANIFEST;
    if (FAILED(hr = read_bounded_attribute( reader, L"Category", TRUE, 64, &category )))
    {
        free( category );
        return hr;
    }
    kind = extension_category( category );
    free( category );
    if (!kind) return E_NOTIMPL;
    /* Moving to an attribute invalidates the previous node's string pointers. */
    if (FAILED(hr = read_extension_element_name( reader, &name, &name_len, &ns, &ns_len ))) return hr;
    if (!wine_package_v5_scope_valid( kind, owner, manifest->application_count )) return APPX_E_INVALID_MANIFEST;
    if (!extension_element_matches( wine_package_v5_schema( kind ), name, name_len, ns, ns_len ))
        return E_NOTIMPL;
    return read_v5_row( reader, manifest, owner, kind, xml_error );
}

/* The recursive schema reader consumes legal rows. These names must never
 * disappear when they occur outside their supported container or scope. */
static BOOL v5_metadata_element( const WCHAR *name, UINT name_len, const WCHAR *ns, UINT ns_len )
{
    return (xml_string_equal( name, name_len, L"Extension" ) ||
            xml_string_equal( name, name_len, L"Extensions" ) ||
            xml_string_equal( name, name_len, L"RegistryWriteVirtualization" ) ||
            xml_string_equal( name, name_len, L"ExcludedKeys" ) ||
            xml_string_equal( name, name_len, L"ExcludedKey" )) && is_manifest_schema_namespace( ns, ns_len );
}

static HRESULT check_ignored_v5_element( IXmlReader *reader )
{
    const WCHAR *name, *ns;
    UINT name_len, ns_len;
    HRESULT hr;

    if (FAILED(hr = read_extension_element_name( reader, &name, &name_len, &ns, &ns_len ))) return hr;
    return v5_metadata_element( name, name_len, ns, ns_len ) ? APPX_E_INVALID_MANIFEST : S_OK;
}

static HRESULT read_v5_metadata( IXmlReader *reader, XmlNodeType type, struct manifest *manifest,
        enum manifest_section *section, struct application_extensions *application, HRESULT *xml_error )
{
    const WCHAR *name, *ns, *value;
    UINT depth, name_len, ns_len, len, i, count = 0;
    UINT32 owner;
    HRESULT hr;

    if (type != XmlNodeType_Element && type != XmlNodeType_EndElement) return S_FALSE;
    if (FAILED(hr = IXmlReader_GetDepth( reader, &depth ))) return hr;
    if (type == XmlNodeType_EndElement)
    {
        if (*section == SECTION_APPLICATIONS && depth == APPLICATION_DEPTH + 1) application->owner = NULL;
        return S_FALSE;
    }
    if (FAILED(hr = read_extension_element_name( reader, &name, &name_len, &ns, &ns_len ))) return hr;
    if (xml_string_equal( name, name_len, L"RegistryWriteVirtualization" ) &&
        (xml_string_equal( ns, ns_len, virtualization_namespace ) || xml_string_equal( ns, ns_len, desktop6_namespace )))
    {
        if (*section != SECTION_PROPERTIES || depth != 2) return APPX_E_INVALID_MANIFEST;
        if (xml_string_equal( ns, ns_len, desktop6_namespace )) return E_NOTIMPL;
        if (manifest->registry_write_virtualization_present) return APPX_E_INVALID_MANIFEST;
        manifest->registry_write_virtualization_present = TRUE;
        return read_v5_row( reader, manifest, WINE_PACKAGE_EXTENSION_PACKAGE_SCOPE,
                            WINE_V5_REGISTRY_WRITE_VIRTUALIZATION, xml_error );
    }
    if (!xml_string_equal( name, name_len, L"Extensions" ))
        return v5_metadata_element( name, name_len, ns, ns_len ) ? APPX_E_INVALID_MANIFEST : S_FALSE;
    if (!xml_string_equal( ns, ns_len, manifest_namespace )) return APPX_E_INVALID_MANIFEST;
    if (depth == 1)
    {
        if (manifest->package_extensions_present) return APPX_E_INVALID_MANIFEST;
        manifest->package_extensions_present = TRUE;
        *section = SECTION_NONE;
        owner = WINE_PACKAGE_EXTENSION_PACKAGE_SCOPE;
    }
    else
    {
        if (*section != SECTION_APPLICATIONS || depth != EXTENSIONS_DEPTH || !application->owner ||
            application->last_depth) return APPX_E_INVALID_MANIFEST;
        application->last_depth = depth;
        if (application->owner->extra_attributes) return E_NOTIMPL;
        owner = manifest->application_count - 1;
    }
    if (IXmlReader_IsEmptyElement( reader )) return APPX_E_INVALID_MANIFEST;
    if (FAILED(hr = check_attributes( reader, NULL, 0 ))) return hr;
    while ((hr = IXmlReader_Read( reader, &type )) == S_OK)
    {
        if (type == XmlNodeType_EndElement) return count ? S_OK : APPX_E_INVALID_MANIFEST;
        if (type == XmlNodeType_Element)
        {
            if (FAILED(hr = read_v5_extension( reader, manifest, owner, xml_error ))) return hr;
            ++count;
        }
        else if (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace)
        {
            if (FAILED(hr = IXmlReader_GetValue( reader, &value, &len ))) return hr;
            for (i = 0; i < len; ++i) if (!xml_space( value[i] )) return APPX_E_INVALID_MANIFEST;
        }
    }
    if (FAILED(hr)) *xml_error = hr;
    return APPX_E_INVALID_MANIFEST;
}

static HRESULT read_element( IXmlReader *reader, struct manifest *manifest,
                             BOOL *root, enum manifest_section *section, BOOL *dependency_open,
                             BOOL *phone_open, struct application_extensions *extensions )
{
    const WCHAR *name, *ns;
    UINT name_len, ns_len;
    HRESULT hr;
    UINT depth;

    if (FAILED(hr = IXmlReader_GetDepth( reader, &depth )) ||
        FAILED(hr = IXmlReader_GetLocalName( reader, &name, &name_len )) ||
        FAILED(hr = IXmlReader_GetNamespaceUri( reader, &ns, &ns_len ))) return hr;
    if (!depth)
    {
        if (*root || !xml_string_equal( name, name_len, L"Package" ) ||
            !xml_string_equal( ns, ns_len, manifest_namespace )) return APPX_E_INVALID_MANIFEST;
        *root = TRUE;
        return read_ignorable_namespaces( reader, manifest );
    }
    else if (xml_string_equal( ns, ns_len, phone_namespace ))
    {
        if (depth != 1 || !xml_string_equal( name, name_len, L"PhoneIdentity" ) ||
            manifest->phone_identity_present) return APPX_E_INVALID_MANIFEST;
        *section = SECTION_NONE;
        if (FAILED(hr = read_phone_identity( reader ))) return hr;
        manifest->phone_identity_present = TRUE;
        *phone_open = !IXmlReader_IsEmptyElement( reader );
    }
    else if (depth == 1)
    {
        *section = SECTION_NONE;
        if (!xml_string_equal( ns, ns_len, manifest_namespace )) return E_NOTIMPL;
        if (xml_string_equal( name, name_len, L"Identity" )) return read_identity( reader, manifest );
        else if (xml_string_equal( name, name_len, L"Applications" ))
        {
            if (manifest->read_extension_metadata && manifest->applications_present) return APPX_E_INVALID_MANIFEST;
            manifest->applications_present = TRUE;
            *section = SECTION_APPLICATIONS;
        }
        else if (xml_string_equal( name, name_len, L"Capabilities" )) manifest->capabilities_present = TRUE;
        else if (xml_string_equal( name, name_len, L"Dependencies" ))
        {
            if (manifest->deployment_applicability && manifest->dependencies_present)
                return APPX_E_INVALID_MANIFEST;
            manifest->dependencies_present = TRUE;
            *section = SECTION_DEPENDENCIES;
        }
        else if (xml_string_equal( name, name_len, L"Properties" ))
        {
            if (manifest->read_extension_metadata && manifest->properties_present) return APPX_E_INVALID_MANIFEST;
            manifest->properties_present = TRUE;
            *section = SECTION_PROPERTIES;
        }
        else if (xml_string_equal( name, name_len, L"Extensions" ))
        {
            if (manifest->fallback) *manifest->fallback = PACKAGE_MANIFEST_FALLBACK_EXTENSIONS;
            FIXME( "Package extensions are not supported.\n" );
            return E_NOTIMPL;
        }
        else if (!xml_string_equal( name, name_len, L"Properties" ) &&
                 !xml_string_equal( name, name_len, L"Resources" ) &&
                 !xml_string_equal( name, name_len, L"Capabilities" ))
            return E_NOTIMPL;
    }
    else if (xml_string_equal( ns, ns_len, com_namespace ) ||
             (xml_string_equal( ns, ns_len, manifest_namespace ) && xml_string_equal( name, name_len, L"Extensions" )))
        return APPX_E_INVALID_MANIFEST;
    else if (depth == 2 && *section == SECTION_APPLICATIONS)
    {
        if (!xml_string_equal( ns, ns_len, manifest_namespace ) ||
            !xml_string_equal( name, name_len, L"Application" )) return APPX_E_INVALID_MANIFEST;
        if (manifest->read_extension_metadata && manifest->application_count == WINE_PACKAGE_V4_MAX_APPLICATIONS)
            return APPX_E_INVALID_MANIFEST;
        extensions->last_depth = 0;
        return read_application( reader, manifest, &extensions->owner );
    }
    else if (depth == 2 && *section == SECTION_DEPENDENCIES)
    {
        if (xml_string_equal( ns, ns_len, manifest_namespace ) &&
            xml_string_equal( name, name_len, L"PackageDependency" ))
        {
            if (manifest->read_extension_metadata && manifest->dependency_count == WINE_PACKAGE_V5_MAX_DEPENDENCIES)
                return APPX_E_INVALID_MANIFEST;
            *dependency_open = !IXmlReader_IsEmptyElement( reader );
            return read_dependency( reader, manifest );
        }
        if (xml_string_equal( ns, ns_len, manifest_namespace ) &&
            xml_string_equal( name, name_len, L"TargetDeviceFamily" ))
        {
            /* Loose registration retains its established permissive handling;
             * deployment must retain and validate applicability before staging. */
            if (!manifest->deployment_applicability) return S_OK;
            *dependency_open = !IXmlReader_IsEmptyElement( reader );
            return read_target_family( reader, manifest );
        }
        else
        {
            FIXME( "Dependency %s is not supported.\n", debugstr_wn(name, name_len) );
            return E_NOTIMPL;
        }
    }
    return S_OK;
}

/* XML boolean tokens may span text/CDATA nodes. Keep parsing to EOF after
 * validation failures so malformed XML retains precedence over schema errors. */
struct framework_value
{
    WCHAR text[5];
    UINT length;
    BOOL active, trailing_space, seen;
};

static HRESULT read_framework( IXmlReader *reader, XmlNodeType type, enum manifest_section section,
                               struct framework_value *value, struct manifest *manifest )
{
    const WCHAR *text, *name, *ns;
    UINT len, name_len, ns_len, depth, i;
    HRESULT hr;

    if (FAILED(hr = IXmlReader_GetDepth( reader, &depth ))) return hr;
    if (value->active)
    {
        if (type == XmlNodeType_Element) return APPX_E_INVALID_MANIFEST;
        /* Nested starts are rejected above. The reader verifies matching end
         * tags before reporting this node, so it closes Framework. */
        if (type == XmlNodeType_EndElement)
        {
            value->active = FALSE;
            if (xml_string_equal( value->text, value->length, L"true" ) ||
                xml_string_equal( value->text, value->length, L"1" )) manifest->framework = TRUE;
            else if (!xml_string_equal( value->text, value->length, L"false" ) &&
                     !xml_string_equal( value->text, value->length, L"0" )) return APPX_E_INVALID_MANIFEST;
            return S_OK;
        }
        if (type != XmlNodeType_Text && type != XmlNodeType_CDATA && type != XmlNodeType_Whitespace)
            return S_OK;
        if (FAILED(hr = IXmlReader_GetValue( reader, &text, &len ))) return hr;
        for (i = 0; i < len; ++i)
        {
            if (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')
            {
                if (value->length) value->trailing_space = TRUE;
            }
            else
            {
                if (value->trailing_space || value->length == ARRAY_SIZE(value->text)) return APPX_E_INVALID_MANIFEST;
                value->text[value->length++] = text[i];
            }
        }
    }
    else if (type == XmlNodeType_Element && depth == 2 && section == SECTION_PROPERTIES)
    {
        if (FAILED(hr = IXmlReader_GetLocalName( reader, &name, &name_len )) ||
            FAILED(hr = IXmlReader_GetNamespaceUri( reader, &ns, &ns_len ))) return hr;
        if (xml_string_equal( name, name_len, L"Framework" ) &&
            xml_string_equal( ns, ns_len, manifest_namespace ))
        {
            if (value->seen || IXmlReader_IsEmptyElement( reader )) return APPX_E_INVALID_MANIFEST;
            value->seen = value->active = TRUE;
        }
    }
    return S_OK;
}

static HRESULT read_manifest( IXmlReader *reader, struct manifest *manifest, HRESULT *extended_error )
{
    enum manifest_section section = SECTION_NONE;
    struct framework_value framework = {0};
    struct application_extensions extensions = {0};
    HRESULT hr, validation = S_OK, extension_xml_error = S_OK;
    BOOL root = FALSE, dependency_open = FALSE, phone_open = FALSE, ignored;
    UINT depth, ignored_elements = 0;
    XmlNodeType type;

    while ((hr = IXmlReader_Read( reader, &type )) == S_OK)
    {
        if (FAILED(validation)) continue;
        if (ignored_elements)
        {
            if (manifest->read_extension_metadata && type == XmlNodeType_Element &&
                FAILED(validation = check_ignored_v5_element( reader ))) continue;
            if (type == XmlNodeType_Element && !IXmlReader_IsEmptyElement( reader )) ++ignored_elements;
            else if (type == XmlNodeType_EndElement) --ignored_elements;
            continue;
        }
        if (type == XmlNodeType_Element && root && !extensions.open)
        {
            validation = is_ignored_namespace( reader, manifest, &ignored );
            if (FAILED(validation)) continue;
            if (ignored)
            {
                validation = IXmlReader_GetDepth( reader, &depth );
                if (SUCCEEDED(validation))
                {
                    if (depth == 1) section = SECTION_NONE;
                    if (!IXmlReader_IsEmptyElement( reader )) ignored_elements = 1;
                }
                continue;
            }
        }
        if (manifest->read_extension_metadata && root)
        {
            hr = read_v5_metadata( reader, type, manifest, &section, &extensions, &extension_xml_error );
            if (FAILED(extension_xml_error))
            {
                hr = extension_xml_error;
                break;
            }
            if (hr != S_FALSE)
            {
                if (hr == E_OUTOFMEMORY) return hr;
                validation = hr;
                continue;
            }
        }
        else if (section == SECTION_APPLICATIONS)
        {
            hr = read_application_extensions( reader, type, manifest, &extensions );
            if (hr != S_FALSE)
            {
                if (hr == E_OUTOFMEMORY) return hr;
                validation = hr;
                continue;
            }
        }
        if (phone_open)
        {
            if (type == XmlNodeType_EndElement) phone_open = FALSE;
            else if (type != XmlNodeType_Comment && type != XmlNodeType_ProcessingInstruction)
                validation = APPX_E_INVALID_MANIFEST;
            continue;
        }
        if (dependency_open)
        {
            if (type == XmlNodeType_EndElement) dependency_open = FALSE;
            else if (type != XmlNodeType_Whitespace && type != XmlNodeType_Comment &&
                     type != XmlNodeType_ProcessingInstruction) validation = APPX_E_INVALID_MANIFEST;
            continue;
        }
        validation = read_framework( reader, type, section, &framework, manifest );
        if (SUCCEEDED(validation) && type == XmlNodeType_Element)
            validation = read_element( reader, manifest, &root, &section, &dependency_open, &phone_open, &extensions );
        if (validation == E_OUTOFMEMORY) return validation;
    }
    /* Report a malformed XML document before a schema error in an earlier node.
     * The deployment result retains the parser error separately from the
     * operation's APPX_E_INVALID_MANIFEST. */
    if (FAILED(hr))
    {
        *extended_error = hr;
        return hr == E_OUTOFMEMORY ? hr : APPX_E_INVALID_MANIFEST;
    }
    if (FAILED(validation)) return validation;
    if (!root || !manifest->name || (manifest->deployment_applicability && !manifest->family_count))
        return APPX_E_INVALID_MANIFEST;
    if (manifest->framework)
    {
        if (manifest->applications_present || manifest->capabilities_present) return APPX_E_INVALID_MANIFEST;
        if (manifest->dependency_count)
        {
            FIXME( "Dependencies of framework packages are not supported.\n" );
            return E_NOTIMPL;
        }
    }
    else if (!manifest->application_count) return APPX_E_INVALID_MANIFEST;
    if (manifest->read_extension_metadata)
    {
        if (!manifest->extension_count) return E_NOTIMPL;
        if (manifest->framework || manifest->equivalent_application_ids) return APPX_E_INVALID_MANIFEST;
    }
    if (manifest->com_server.executable)
    {
        if (manifest->architecture != PROCESSOR_ARCHITECTURE_AMD64) return E_NOTIMPL;
        /* The application table in V4 assigns each case-insensitive ID a single owner. */
        if (manifest->application_count > WINE_PACKAGE_V4_MAX_APPLICATIONS || manifest->equivalent_application_ids)
            return APPX_E_INVALID_MANIFEST;
    }
    return S_OK;
}

static UINT32 append_string( struct wine_package_data *data, UINT32 *offset, const WCHAR *str )
{
    UINT32 result = *offset, size = (wcslen( str ) + 1) * sizeof(WCHAR);

    memcpy( (BYTE *)data + result, str, size );
    *offset += size;
    return result;
}

static HRESULT read_package_manifest_stream( IStream *stream, const WCHAR *path, const WCHAR *filename,
                                             WCHAR **full_name, struct wine_package_data **out,
                                             struct wine_package_applicability *applicability,
                                             BOOL read_extension_metadata,
                                             enum package_manifest_fallback *fallback,
                                             HRESULT *extended_error )
{
    WCHAR id[PACKAGE_PUBLISHERID_MAX_LENGTH + 1], fullname[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    WCHAR install_path[ARRAY_SIZE(PACKAGE_INSTALL_ROOT) + PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    struct manifest manifest = {0};
    struct wine_package_extension_entry *extension_table = NULL;
    struct manifest_extension *v5_extension;
    struct manifest_extension_node *node;
    struct wine_package_dependency *dependencies = NULL;
    struct manifest_dependency *dependency;
    struct wine_package_extension *extension = NULL;
    const struct manifest_com_server *server = &manifest.com_server;
    struct wine_package_data *data;
    struct manifest_application *app;
    IXmlReader *reader = NULL;
    UINT32 offset, payload_offset = 0, i, j;
    UINT64 size;
    HRESULT hr;

    *full_name = NULL;
    *out = NULL;
    manifest.deployment_applicability = !!applicability;
    manifest.read_extension_metadata = read_extension_metadata;
    manifest.fallback = fallback;
    if (fallback) *fallback = PACKAGE_MANIFEST_FALLBACK_NONE;
    manifest.extension_tail = &manifest.extensions;
    if (applicability) *applicability = (struct wine_package_applicability){0};
    *extended_error = S_OK;
    if (SUCCEEDED(hr = CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL )) &&
        SUCCEEDED(hr = IXmlReader_SetProperty( reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit )) &&
        SUCCEEDED(hr = IXmlReader_SetInput( reader, (IUnknown *)stream )))
        hr = read_manifest( reader, &manifest, extended_error );
    if (reader) IXmlReader_Release( reader );
    if (FAILED(hr) || FAILED(hr = wine_package_publisher_id( manifest.publisher, id ))) goto done;

    if (manifest.framework) filename = NULL;
    if (swprintf( fullname, ARRAY_SIZE(fullname), L"%s_%u.%u.%u.%u_%s_%s_%s", manifest.name,
                  manifest.version.Major, manifest.version.Minor, manifest.version.Build, manifest.version.Revision,
                  manifest.architecture_name, manifest.resource_id, id ) < 0)
    {
        hr = HRESULT_FROM_WIN32( ERROR_INVALID_NAME );
        goto done;
    }
    if (applicability)
    {
        swprintf( install_path, ARRAY_SIZE(install_path), PACKAGE_INSTALL_ROOT L"\\%s", fullname );
        path = install_path;
    }
    size = offsetof(struct wine_package_data, applications) +
           (manifest.framework ? sizeof(UINT32) : (UINT64)manifest.application_count * sizeof(data->applications[0]));
    if (manifest.dependency_count || server->executable || manifest.extension_count)
        size += sizeof(UINT32) + (UINT64)manifest.dependency_count * sizeof(*dependencies);
    if (manifest.extension_count) size += sizeof(manifest.extension_count) + manifest.extension_bytes;
    if (server->executable)
    {
        size += sizeof(*extension) + (wcslen( server->executable ) + 1) * sizeof(WCHAR);
        if (server->arguments) size += (wcslen( server->arguments ) + 1) * sizeof(WCHAR);
        if (server->server_display_name) size += (wcslen( server->server_display_name ) + 1) * sizeof(WCHAR);
        if (server->class_display_name) size += (wcslen( server->class_display_name ) + 1) * sizeof(WCHAR);
    }
    size += (wcslen( manifest.name ) + wcslen( manifest.publisher ) + wcslen( id ) +
             wcslen( manifest.resource_id ) + wcslen( path ) + 5) * sizeof(WCHAR);
    for (app = manifest.applications; app; app = app->next)
        size += (wcslen( app->id ) + wcslen( app->executable ) + wcslen( app->entry_point ) + 3) * sizeof(WCHAR);
    for (dependency = manifest.dependencies; dependency; dependency = dependency->next)
        size += (wcslen( dependency->name ) + wcslen( dependency->publisher ) + 2) * sizeof(WCHAR);
    if (filename) size += (wcslen( filename ) + 1) * sizeof(WCHAR) + sizeof(struct wine_package_manifest_trailer);
    if (manifest.extension_count && size > WINE_PACKAGE_V5_MAX_SIZE)
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    if (size > MAXDWORD || !(data = calloc( 1, size )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (!(*full_name = wcsdup( fullname )))
    {
        free( data );
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (manifest.framework) data->format = WINE_PACKAGE_DATA_VERSION_2;
    else if (manifest.extension_count) data->format = WINE_PACKAGE_DATA_VERSION_5;
    else if (server->executable) data->format = WINE_PACKAGE_DATA_VERSION_4;
    else if (manifest.dependency_count) data->format = WINE_PACKAGE_DATA_VERSION_3;
    else data->format = WINE_PACKAGE_DATA_VERSION;
    data->size = size;
    data->architecture = manifest.architecture;
    data->version = manifest.version.Version;
    data->application_count = manifest.application_count;
    offset = offsetof(struct wine_package_data, applications);
    if (manifest.framework)
    {
        UINT32 flags = WINE_PACKAGE_FLAG_FRAMEWORK;
        memcpy( (BYTE *)data + offset, &flags, sizeof(flags) );
        offset += sizeof(flags);
    }
    else offset += manifest.application_count * sizeof(data->applications[0]);
    if (wine_package_has_dependency_table( data ))
    {
        memcpy( (BYTE *)data + offset, &manifest.dependency_count, sizeof(manifest.dependency_count) );
        offset += sizeof(manifest.dependency_count);
        dependencies = (struct wine_package_dependency *)((BYTE *)data + offset);
        offset += manifest.dependency_count * sizeof(*dependencies);
    }
    if (server->executable)
    {
        extension = (struct wine_package_extension *)((BYTE *)data + offset);
        offset += sizeof(*extension);
    }
    if (manifest.extension_count)
    {
        memcpy( (BYTE *)data + offset, &manifest.extension_count, sizeof(manifest.extension_count) );
        offset += sizeof(manifest.extension_count);
        extension_table = (struct wine_package_extension_entry *)((BYTE *)data + offset);
        offset += manifest.extension_count * sizeof(*extension_table);
        payload_offset = offset;
        for (v5_extension = manifest.extensions, i = 0; v5_extension; v5_extension = v5_extension->next, ++i)
        {
            extension_table[i].type = v5_extension->type;
            extension_table[i].owner_index = v5_extension->owner;
            extension_table[i].payload_offset = offset;
            extension_table[i].payload_size = v5_extension->node_count * sizeof(struct wine_package_v5_node);
            offset += extension_table[i].payload_size;
        }
    }
    data->name = append_string( data, &offset, manifest.name );
    data->publisher = append_string( data, &offset, manifest.publisher );
    data->publisher_id = append_string( data, &offset, id );
    data->resource_id = append_string( data, &offset, manifest.resource_id );
    data->path = append_string( data, &offset, path );
    for (app = manifest.applications, i = 0; app; app = app->next, ++i)
    {
        data->applications[i].id = append_string( data, &offset, app->id );
        data->applications[i].executable = append_string( data, &offset, app->executable );
        data->applications[i].entry_point = append_string( data, &offset, app->entry_point );
    }
    for (dependency = manifest.dependencies, i = 0; dependency; dependency = dependency->next, ++i)
    {
        dependencies[i].name = append_string( data, &offset, dependency->name );
        dependencies[i].publisher = append_string( data, &offset, dependency->publisher );
        dependencies[i].minimum_version_low = dependency->minimum_version.Version;
        dependencies[i].minimum_version_high = dependency->minimum_version.Version >> 32;
    }
    if (extension)
    {
        extension->type = WINE_PACKAGE_EXTENSION_COM_EXE_SERVER;
        extension->application_index = server->owner;
        extension->application_id = data->applications[server->owner].id;
        extension->clsid = server->clsid;
        extension->executable = append_string( data, &offset, server->executable );
        if (server->arguments) extension->arguments = append_string( data, &offset, server->arguments );
        if (server->server_display_name)
            extension->server_display_name = append_string( data, &offset, server->server_display_name );
        if (server->class_display_name)
            extension->class_display_name = append_string( data, &offset, server->class_display_name );
    }
    for (v5_extension = manifest.extensions; v5_extension; v5_extension = v5_extension->next)
    {
        for (node = v5_extension->nodes; node; node = node->next)
        {
            for (j = 0; j < ARRAY_SIZE(node->strings); ++j)
                if (node->strings[j]) node->value.strings[j] = append_string( data, &offset, node->strings[j] );
            memcpy( (BYTE *)data + payload_offset, &node->value, sizeof(node->value) );
            payload_offset += sizeof(node->value);
        }
    }
    if (filename)
    {
        struct wine_package_manifest_trailer trailer;

        trailer.offset = append_string( data, &offset, filename );
        trailer.version = WINE_PACKAGE_MANIFEST_TRAILER_VERSION;
        trailer.tag = WINE_PACKAGE_MANIFEST_TRAILER_TAG;
        trailer.end = WINE_PACKAGE_MANIFEST_TRAILER_END;
        memcpy( (BYTE *)data + offset, &trailer, sizeof(trailer) );
        offset += sizeof(trailer);
    }
    if (manifest.extension_count && (offset != size || !wine_package_validate_record( data, size )))
    {
        free( *full_name );
        *full_name = NULL;
        free( data );
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    *out = data;
    if (applicability)
    {
        applicability->families = manifest.families;
        applicability->family_count = manifest.family_count;
        applicability->framework = manifest.framework;
        manifest.families = NULL;
        manifest.family_count = manifest.family_capacity = 0;
    }
    hr = S_OK;
done:
    if (FAILED(hr) && SUCCEEDED(*extended_error)) *extended_error = hr;
    free_manifest( &manifest );
    return hr;
}

HRESULT package_manifest_read_stream( IStream *stream, const WCHAR *path, WCHAR **full_name,
                                      struct wine_package_data **out, HRESULT *extended_error )
{
    return read_package_manifest_stream( stream, path, NULL, full_name, out, NULL, FALSE, NULL, extended_error );
}

HRESULT package_manifest_read_deployment_stream( IStream *stream, WCHAR **full_name,
        struct wine_package_data **out, struct wine_package_applicability *applicability,
        HRESULT *extended_error )
{
    return read_package_manifest_stream( stream, NULL, NULL, full_name, out, applicability, FALSE, NULL, extended_error );
}

static HRESULT read_package_manifest_file( const WCHAR *filename, BOOL read_extension_metadata,
        WCHAR **full_name, struct wine_package_data **out, enum package_manifest_fallback *fallback,
        HRESULT *extended_error )
{
    const WCHAR *basename;
    WCHAR *path, *end;
    IStream *stream;
    HRESULT hr;

    *full_name = NULL;
    *out = NULL;
    *extended_error = S_OK;
    if (fallback) *fallback = PACKAGE_MANIFEST_FALLBACK_NONE;
    if (!(path = wcsdup( filename ))) return E_OUTOFMEMORY;
    if (!(end = wcsrchr( path, '\\' )))
    {
        free( path );
        return E_INVALIDARG;
    }
    basename = filename + (end - path) + 1;
    if (!wine_package_valid_manifest_filename( basename )) basename = NULL;
    if (end == path + 2 && path[1] == ':') end[1] = 0;
    else *end = 0;
    if (SUCCEEDED(hr = SHCreateStreamOnFileEx( filename, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, NULL, &stream )))
    {
        hr = read_package_manifest_stream( stream, path, basename, full_name, out, NULL, read_extension_metadata,
                                           fallback, extended_error );
        IStream_Release( stream );
    }
    else *extended_error = hr;
    free( path );
    return hr;
}

HRESULT package_manifest_read( const WCHAR *filename, WCHAR **full_name, struct wine_package_data **out,
                               HRESULT *extended_error )
{
    return read_package_manifest_file( filename, FALSE, full_name, out, NULL, extended_error );
}

/* Parse a loose manifest into a V5 snapshot for metadata inspection. The
 * result carries declarations only and cannot be published by deployment. */
HRESULT package_manifest_read_loose_extensions( const WCHAR *filename, WCHAR **full_name,
                                                struct wine_package_data **out, HRESULT *extended_error )
{
    return read_package_manifest_file( filename, TRUE, full_name, out, NULL, extended_error );
}

static HRESULT read_package_manifest_loose_handle( HANDLE file, const WCHAR *path, const WCHAR *basename,
        WCHAR **full_name, struct wine_package_data **out, HRESULT *extended_error )
{
    LARGE_INTEGER size;
    IStream *stream;
    BYTE *bytes;
    DWORD read;
    HRESULT hr;

    if (GetFileType( file ) != FILE_TYPE_DISK ) return APPX_E_INVALID_MANIFEST;
    if (!GetFileSizeEx( file, &size )) return HRESULT_FROM_WIN32( GetLastError() );
    if (size.QuadPart <= 0 || size.QuadPart > MAX_LOOSE_MANIFEST_BYTES) return APPX_E_INVALID_MANIFEST;
    if (!(bytes = malloc( size.LowPart ))) return E_OUTOFMEMORY;
    if (!ReadFile( file, bytes, size.LowPart, &read, NULL )) hr = HRESULT_FROM_WIN32( GetLastError() );
    else if (read != size.LowPart) hr = APPX_E_INVALID_MANIFEST;
    else if (!(stream = SHCreateMemStream( bytes, read ))) hr = E_OUTOFMEMORY;
    else
    {
        hr = read_package_manifest_stream( stream, path, basename, full_name, out, NULL, TRUE, NULL, extended_error );
        IStream_Release( stream );
    }
    free( bytes );
    return hr;
}

HRESULT package_manifest_read_registration( const WCHAR *filename, WCHAR **full_name,
        struct wine_package_data **data, HANDLE *directory, HANDLE *file, HRESULT *extended_error )
{
    FILE_ATTRIBUTE_TAG_INFORMATION tag;
    enum package_manifest_fallback fallback;
    UNICODE_STRING nt_name, relative;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    const WCHAR *basename;
    WCHAR *path, *end;
    NTSTATUS status;
    HRESULT hr;

    *directory = *file = NULL;
    hr = read_package_manifest_file( filename, FALSE, full_name, data, &fallback, extended_error );
    /* A COM-only declaration fits the older metadata format, but activation
     * needs the same checked executable receipt as mixed extensions. Reparse
     * the held manifest so that the published record uses the V5 selectors. */
    if (SUCCEEDED(hr) && (*data)->format == WINE_PACKAGE_DATA_VERSION_4)
    {
        free( *full_name );
        free( *data );
        *full_name = NULL;
        *data = NULL;
    }
    else if (hr != E_NOTIMPL || fallback != PACKAGE_MANIFEST_FALLBACK_EXTENSIONS) return hr;

    basename = wcsrchr( filename, '\\' ) + 1;
    if (!wine_package_valid_manifest_filename( basename ))
    {
        *extended_error = APPX_E_INVALID_MANIFEST;
        return APPX_E_INVALID_MANIFEST;
    }
    if (!(path = wcsdup( filename ))) return E_OUTOFMEMORY;
    end = path + (basename - filename) - 1;
    if (end == path + 2 && path[1] == ':') end[1] = 0;
    else *end = 0;
    *extended_error = S_OK;

    if (!RtlDosPathNameToNtPathName_U( path, &nt_name, NULL, NULL ))
    {
        hr = HRESULT_FROM_WIN32( ERROR_PATH_NOT_FOUND );
        goto done;
    }
    InitializeObjectAttributes( &attr, &nt_name, OBJ_CASE_INSENSITIVE, NULL, NULL );
    status = NtOpenFile( directory, READ_CONTROL | FILE_TRAVERSE | FILE_READ_ATTRIBUTES, &attr, &io,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT );
    RtlFreeUnicodeString( &nt_name );
    if (!status) status = NtQueryInformationFile( *directory, &io, &tag, sizeof(tag), FileAttributeTagInformation );
    if (!status && (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) status = STATUS_REPARSE_POINT_ENCOUNTERED;
    if (status)
    {
        hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
        goto done;
    }

    RtlInitUnicodeString( &relative, basename );
    InitializeObjectAttributes( &attr, &relative, OBJ_CASE_INSENSITIVE, *directory, NULL );
    status = NtOpenFile( file, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, &io, FILE_SHARE_READ,
                         FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT );
    if (!status) status = NtQueryInformationFile( *file, &io, &tag, sizeof(tag), FileAttributeTagInformation );
    if (!status && (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) status = STATUS_REPARSE_POINT_ENCOUNTERED;
    if (status) hr = HRESULT_FROM_WIN32( RtlNtStatusToDosError( status ) );
    else hr = read_package_manifest_loose_handle( *file, path, basename, full_name, data, extended_error );

done:
    if (FAILED(hr))
    {
        if (SUCCEEDED(*extended_error)) *extended_error = hr;
        if (*file) NtClose( *file );
        if (*directory) NtClose( *directory );
        *directory = *file = NULL;
    }
    free( path );
    return hr;
}
