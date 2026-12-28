/*
 * Wine V5 package extension records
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

#ifndef __WINE_APPMODEL_V5_H
#define __WINE_APPMODEL_V5_H

/* Included by wine/appmodel.h after the base record and string helpers. */

/* An extension payload is an ordered, preorder sequence. Each node has
 * its own type and schema-defined fields. Child counts describe immediate
 * children. All unused fields are zero and present string offsets refer to
 * distinct, packed strings in node and field order. */
enum wine_package_v5_type
{
    WINE_V5_COM_EXTENSION = WINE_PACKAGE_EXTENSION_COM_EXE_SERVER,
    WINE_V5_ALIAS_EXTENSION,
    WINE_V5_URI_HANDLER_EXTENSION,
    WINE_V5_ASSOCIATION_EXTENSION,
    WINE_V5_PROTOCOL_EXTENSION,
    WINE_V5_FULL_TRUST_EXTENSION,
    WINE_V5_FIREWALL_EXTENSION,
    WINE_V5_CACHE_EXTENSION,
    WINE_V5_PROXY_EXTENSION,
    WINE_V5_COM_SERVER,
    WINE_V5_EXE_SERVER,
    WINE_V5_CLASS,
    WINE_V5_EXECUTION_ALIASES,
    WINE_V5_ALIAS,
    WINE_V5_URI_HANDLER,
    WINE_V5_HOST,
    WINE_V5_ASSOCIATION,
    WINE_V5_DISPLAY_NAME,
    WINE_V5_LOGO,
    WINE_V5_EDIT_FLAGS,
    WINE_V5_FILE_TYPES,
    WINE_V5_FILE_TYPE,
    WINE_V5_VERBS,
    WINE_V5_VERB,
    WINE_V5_PROTOCOL,
    WINE_V5_FULL_TRUST,
    WINE_V5_FIREWALL,
    WINE_V5_RULE,
    WINE_V5_CACHE_FOLDERS,
    WINE_V5_FOLDER,
    WINE_V5_PROXY,
    WINE_V5_PROXY_PATH,
    WINE_V5_INTERFACE,
    WINE_V5_REGISTRY_WRITE_VIRTUALIZATION,
    WINE_V5_EXCLUDED_KEYS,
    WINE_V5_EXCLUDED_KEY,
};

#define WINE_V5_STRING_FIELDS 5
#define WINE_V5_MAX_CHILD_KINDS 5
#define WINE_V5_MAX_DEPTH 4

struct wine_package_v5_node
{
    UINT16 type, children;
    UINT32 strings[WINE_V5_STRING_FIELDS];
    GUID id;
};

C_ASSERT(sizeof(struct wine_package_v5_node) == 40);

enum wine_package_v5_namespace
{
    WINE_V5_NS_FOUNDATION,
    WINE_V5_NS_UAP,
    WINE_V5_NS_UAP2,
    WINE_V5_NS_UAP3,
    WINE_V5_NS_DESKTOP,
    WINE_V5_NS_DESKTOP2,
    WINE_V5_NS_COM,
    WINE_V5_NS_VIRTUALIZATION,
};

enum wine_package_v5_string_kind
{
    WINE_V5_TEXT,
    WINE_V5_TRIMMED,
    WINE_V5_EXECUTABLE,
    WINE_V5_ALIAS_NAME,
    WINE_V5_DLL,
    WINE_V5_IMAGE,
    WINE_V5_LEAF_NAME,
    WINE_V5_SCHEME,
    WINE_V5_FILE_SUFFIX,
    WINE_V5_VERB_ID,
    WINE_V5_BOOL,
    WINE_V5_MULTISELECT,
    WINE_V5_DIRECTION,
    WINE_V5_IP_PROTOCOL,
    WINE_V5_PROFILE,
    WINE_V5_DNS_HOST,
    WINE_V5_ASSOCIATION_NAME,
    WINE_V5_USER_REGISTRY_KEY,
};

struct wine_package_v5_field
{
    const char *attribute;
    UINT16 limit;
    BYTE kind;
    BOOL required;
};

struct wine_package_v5_child
{
    UINT16 type, min, max;
};

struct wine_package_v5_schema
{
    const char *element, *guid_attribute;
    enum wine_package_v5_namespace ns;
    BOOL unordered;
    struct wine_package_v5_field fields[WINE_V5_STRING_FIELDS];
    struct wine_package_v5_child children[WINE_V5_MAX_CHILD_KINDS];
};

/* A missing attribute name in a used field denotes the element's text. The
 * table covers the declaration forms that this record version preserves. */
static inline const struct wine_package_v5_schema *wine_package_v5_schema( UINT16 type )
{
    static const struct wine_package_v5_schema schemas[] =
    {
        [WINE_V5_COM_EXTENSION] = {"Extension", NULL, WINE_V5_NS_COM, FALSE, {{0}},
                {{WINE_V5_COM_SERVER, 1, 1}}},
        [WINE_V5_ALIAS_EXTENSION] = {"Extension", NULL, WINE_V5_NS_UAP3, FALSE,
                {{"Executable", 256, WINE_V5_EXECUTABLE}, {"EntryPoint", 256, WINE_V5_TRIMMED}},
                {{WINE_V5_EXECUTION_ALIASES, 1, 1}}},
        [WINE_V5_URI_HANDLER_EXTENSION] = {"Extension", NULL, WINE_V5_NS_UAP3, FALSE, {{0}},
                {{WINE_V5_URI_HANDLER, 1, 1}}},
        [WINE_V5_ASSOCIATION_EXTENSION] = {"Extension", NULL, WINE_V5_NS_UAP, FALSE, {{0}},
                {{WINE_V5_ASSOCIATION, 1, 1}}},
        [WINE_V5_PROTOCOL_EXTENSION] = {"Extension", NULL, WINE_V5_NS_UAP, FALSE, {{0}},
                {{WINE_V5_PROTOCOL, 1, 1}}},
        [WINE_V5_FULL_TRUST_EXTENSION] = {"Extension", NULL, WINE_V5_NS_DESKTOP, FALSE,
                {{"Executable", 256, WINE_V5_EXECUTABLE, TRUE}}, {{WINE_V5_FULL_TRUST, 1, 1}}},
        [WINE_V5_FIREWALL_EXTENSION] = {"Extension", NULL, WINE_V5_NS_DESKTOP2, FALSE, {{0}},
                {{WINE_V5_FIREWALL, 1, 1}}},
        [WINE_V5_CACHE_EXTENSION] = {"Extension", NULL, WINE_V5_NS_FOUNDATION, FALSE, {{0}},
                {{WINE_V5_CACHE_FOLDERS, 1, 1}}},
        [WINE_V5_PROXY_EXTENSION] = {"Extension", NULL, WINE_V5_NS_FOUNDATION, FALSE, {{0}},
                {{WINE_V5_PROXY, 1, 1}}},
        [WINE_V5_COM_SERVER] = {"ComServer", NULL, WINE_V5_NS_COM, FALSE, {{0}},
                {{WINE_V5_EXE_SERVER, 1, 1}}},
        [WINE_V5_EXE_SERVER] = {"ExeServer", NULL, WINE_V5_NS_COM, FALSE,
                {{"Executable", 256, WINE_V5_EXECUTABLE, TRUE}, {"Arguments", 32767, WINE_V5_TRIMMED},
                 {"DisplayName", 256, WINE_V5_TEXT}}, {{WINE_V5_CLASS, 1, 1}}},
        [WINE_V5_CLASS] = {"Class", "Id", WINE_V5_NS_COM, FALSE, {{"DisplayName", 256, WINE_V5_TEXT}}},
        [WINE_V5_EXECUTION_ALIASES] = {"AppExecutionAlias", NULL, WINE_V5_NS_UAP3, FALSE, {{0}},
                {{WINE_V5_ALIAS, 0, 100}}},
        [WINE_V5_ALIAS] = {"ExecutionAlias", NULL, WINE_V5_NS_DESKTOP, FALSE,
                {{"Alias", 255, WINE_V5_ALIAS_NAME, TRUE}}},
        [WINE_V5_URI_HANDLER] = {"AppUriHandler", NULL, WINE_V5_NS_UAP3, FALSE, {{0}},
                {{WINE_V5_HOST, 0, 1000}}},
        [WINE_V5_HOST] = {"Host", NULL, WINE_V5_NS_UAP3, FALSE, {{"Name", 253, WINE_V5_DNS_HOST, TRUE}}},
        [WINE_V5_ASSOCIATION] = {"FileTypeAssociation", NULL, WINE_V5_NS_UAP3, TRUE,
                {{"Name", 64, WINE_V5_ASSOCIATION_NAME, TRUE}, {"Parameters", 32767, WINE_V5_TRIMMED},
                 {"MultiSelectModel", 8, WINE_V5_MULTISELECT}},
                {{WINE_V5_DISPLAY_NAME, 0, 1}, {WINE_V5_LOGO, 0, 1}, {WINE_V5_EDIT_FLAGS, 0, 1},
                 {WINE_V5_FILE_TYPES, 1, 1}, {WINE_V5_VERBS, 0, 1}}},
        [WINE_V5_DISPLAY_NAME] = {"DisplayName", NULL, WINE_V5_NS_UAP, FALSE, {{NULL, 256, WINE_V5_TEXT, TRUE}}},
        [WINE_V5_LOGO] = {"Logo", NULL, WINE_V5_NS_UAP, FALSE, {{NULL, 256, WINE_V5_IMAGE, TRUE}}},
        [WINE_V5_EDIT_FLAGS] = {"EditFlags", NULL, WINE_V5_NS_UAP, FALSE, {{"OpenIsSafe", 5, WINE_V5_BOOL}}},
        [WINE_V5_FILE_TYPES] = {"SupportedFileTypes", NULL, WINE_V5_NS_UAP, FALSE, {{0}},
                {{WINE_V5_FILE_TYPE, 1, 1000}}},
        [WINE_V5_FILE_TYPE] = {"FileType", NULL, WINE_V5_NS_UAP, FALSE,
                {{"ContentType", 255, WINE_V5_TEXT}, {NULL, 64, WINE_V5_FILE_SUFFIX, TRUE}}},
        [WINE_V5_VERBS] = {"SupportedVerbs", NULL, WINE_V5_NS_UAP2, FALSE, {{0}}, {{WINE_V5_VERB, 0, 10000}}},
        [WINE_V5_VERB] = {"Verb", NULL, WINE_V5_NS_UAP3, FALSE,
                {{"Id", 64, WINE_V5_VERB_ID, TRUE}, {"Parameters", 32767, WINE_V5_TRIMMED},
                 {"MultiSelectModel", 8, WINE_V5_MULTISELECT}, {"Extended", 5, WINE_V5_BOOL},
                 {NULL, 256, WINE_V5_TEXT, TRUE}}},
        [WINE_V5_PROTOCOL] = {"Protocol", NULL, WINE_V5_NS_UAP3, FALSE,
                {{"Name", 2048, WINE_V5_SCHEME, TRUE}, {"Parameters", 32767, WINE_V5_TRIMMED}},
                {{WINE_V5_LOGO, 0, 1}}},
        [WINE_V5_FULL_TRUST] = {"FullTrustProcess", NULL, WINE_V5_NS_DESKTOP},
        [WINE_V5_FIREWALL] = {"FirewallRules", NULL, WINE_V5_NS_DESKTOP2, FALSE,
                {{"Executable", 256, WINE_V5_EXECUTABLE, TRUE}}, {{WINE_V5_RULE, 0, 1000}}},
        [WINE_V5_RULE] = {"Rule", NULL, WINE_V5_NS_DESKTOP2, FALSE,
                {{"Direction", 3, WINE_V5_DIRECTION, TRUE}, {"IPProtocol", 7, WINE_V5_IP_PROTOCOL, TRUE},
                 {"Profile", 16, WINE_V5_PROFILE, TRUE}}},
        [WINE_V5_CACHE_FOLDERS] = {"PublisherCacheFolders", NULL, WINE_V5_NS_FOUNDATION, FALSE, {{0}},
                {{WINE_V5_FOLDER, 1, 100}}},
        [WINE_V5_FOLDER] = {"Folder", NULL, WINE_V5_NS_FOUNDATION, FALSE,
                {{"Name", 256, WINE_V5_LEAF_NAME, TRUE}}},
        [WINE_V5_PROXY] = {"ProxyStub", "ClassId", WINE_V5_NS_FOUNDATION, FALSE, {{0}},
                {{WINE_V5_PROXY_PATH, 1, 1}, {WINE_V5_INTERFACE, 1, 65535}}},
        [WINE_V5_PROXY_PATH] = {"Path", NULL, WINE_V5_NS_FOUNDATION, FALSE, {{NULL, 256, WINE_V5_DLL, TRUE}}},
        [WINE_V5_INTERFACE] = {"Interface", "InterfaceId", WINE_V5_NS_FOUNDATION, FALSE,
                {{"Name", 256, WINE_V5_TEXT, TRUE}}},
        [WINE_V5_REGISTRY_WRITE_VIRTUALIZATION] = {"RegistryWriteVirtualization", NULL,
                WINE_V5_NS_VIRTUALIZATION, FALSE, {{0}}, {{WINE_V5_EXCLUDED_KEYS, 1, 1}}},
        [WINE_V5_EXCLUDED_KEYS] = {"ExcludedKeys", NULL, WINE_V5_NS_VIRTUALIZATION, FALSE, {{0}},
                {{WINE_V5_EXCLUDED_KEY, 0, 1000}}},
        [WINE_V5_EXCLUDED_KEY] = {"ExcludedKey", NULL, WINE_V5_NS_VIRTUALIZATION, FALSE,
                {{NULL, 32767, WINE_V5_USER_REGISTRY_KEY, TRUE}}},
    };

    return type && type < ARRAY_SIZE(schemas) ? &schemas[type] : NULL;
}

static inline BOOL wine_package_v5_scope_valid( UINT32 type, UINT32 owner, UINT32 applications )
{
    switch (type)
    {
    case WINE_V5_COM_EXTENSION:
    case WINE_V5_ALIAS_EXTENSION:
    case WINE_V5_URI_HANDLER_EXTENSION:
    case WINE_V5_ASSOCIATION_EXTENSION:
    case WINE_V5_PROTOCOL_EXTENSION:
    case WINE_V5_FULL_TRUST_EXTENSION:
        return owner < applications;
    case WINE_V5_FIREWALL_EXTENSION:
    case WINE_V5_CACHE_EXTENSION:
    case WINE_V5_PROXY_EXTENSION:
    case WINE_V5_REGISTRY_WRITE_VIRTUALIZATION:
        return owner == WINE_PACKAGE_EXTENSION_PACKAGE_SCOPE;
    default:
        return FALSE;
    }
}

/* Accept only the schema form with one unambiguous spelling for each member
 * path component. The transaction must still resolve and pin the member. */
static inline BOOL wine_package_v5_member_path( const WCHAR *str )
{
    const WCHAR *p = str, *start = str;
    WCHAR name[256], separator = 0;
    SIZE_T len;

    for (;; ++p)
    {
        if (*p && *p != '/' && *p != '\\') continue;
        len = p - start;
        if (!len || len >= ARRAY_SIZE(name)) return FALSE;
        memcpy( name, start, len * sizeof(WCHAR) );
        name[len] = 0;
        if (!wine_package_valid_manifest_filename( name )) return FALSE;
        if (!*p) return TRUE;
        if (separator && *p != separator) return FALSE;
        separator = *p;
        start = p + 1;
    }
}

static inline BOOL wine_package_v5_exact_ascii( const WCHAR *str, const char *ascii )
{
    while (*ascii && *str == (unsigned char)*ascii) ++str, ++ascii;
    return !*str && !*ascii;
}

static inline BOOL wine_package_v5_one_of( const WCHAR *str, const char *const *choices, UINT count )
{
    UINT i;

    for (i = 0; i < count; ++i)
        if (wine_package_v5_exact_ascii( str, choices[i] )) return TRUE;
    return FALSE;
}

/* DNS host names in this subset have fully qualified ASCII labels.
 * Internationalized names can use their DNS A-label spelling. */
static inline BOOL wine_package_v5_dns_host( const WCHAR *str )
{
    unsigned int ch, length = 0;
    BOOL qualified = FALSE, nonnumeric = FALSE;
    const WCHAR *p;

    for (p = str; (ch = *p); ++p)
    {
        if (ch == '.')
        {
            if (!length || p[-1] == '-') return FALSE;
            qualified = TRUE;
            nonnumeric = FALSE;
            length = 0;
            continue;
        }
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        if ((ch >= 'a' && ch <= 'z') || (ch == '-' && length)) nonnumeric = TRUE;
        else if (ch < '0' || ch > '9') return FALSE;
        if (++length > 63) return FALSE;
    }
    return qualified && length && nonnumeric && p[-1] != '-';
}

static inline BOOL wine_package_v5_user_registry_key( const WCHAR *str )
{
    const WCHAR *component, *p;

    if (!wine_package_ascii_compare( str, "HKCU\\", 5 )) str += 5;
    else if (!wine_package_ascii_compare( str, "HKEY_CURRENT_USER\\", 18 )) str += 18;
    else return FALSE;
    for (component = p = str; ; ++p)
    {
        if (*p && *p != '\\') continue;
        if (p == component) return FALSE;
        if (!*p) return TRUE;
        component = p + 1;
    }
}

static inline BOOL wine_package_v5_string_valid( const struct wine_package_v5_field *field, const WCHAR *str )
{
    static const char *const boolean[] = {"true", "false", "0", "1"};
    static const char *const multiselect[] = {"Player", "Document", "Single"};
    static const char *const direction[] = {"in", "out"};
    static const char *const protocols[] = {"ICMPv4", "ICMPv6", "TCP", "UDP", "GRE", "AH", "ESP", "EGP",
                                            "GGP", "HMP", "IGMP", "RVD", "OSPFIGP", "PUP", "RDP", "RSVP"};
    static const char *const profiles[] = {"domain", "private", "domainAndPrivate", "public", "all"};
    SIZE_T len = wine_package_strlen( str );
    unsigned int ch, i;

    if (!len || len > field->limit) return FALSE;
    for (i = 0; i < len; ++i)
    {
        ch = str[i];
        if (ch >= 0xd800 && ch <= 0xdbff)
        {
            if (++i == len || str[i] < 0xdc00 || str[i] > 0xdfff) return FALSE;
        }
        else if ((ch >= 0xdc00 && ch <= 0xdfff) || ch >= 0xfffe ||
                 (ch < 32 && ch != '\t' && ch != '\r' && ch != '\n')) return FALSE;
    }
    switch (field->kind)
    {
    case WINE_V5_TEXT:
        return TRUE;
    case WINE_V5_TRIMMED:
        return wine_package_valid_com_arguments( str );
    case WINE_V5_EXECUTABLE:
        return wine_package_valid_executable( str ) && wine_package_v5_member_path( str );
    case WINE_V5_ALIAS_NAME:
        return len > 4 && !wine_package_ascii_compare( str + len - 4, ".exe", 5 ) &&
               wine_package_valid_manifest_filename( str );
    case WINE_V5_DLL:
        return len > 4 && !wine_package_ascii_compare( str + len - 4, ".dll", 5 ) &&
               wine_package_v5_member_path( str );
    case WINE_V5_IMAGE:
        return wine_package_v5_member_path( str ) &&
               ((len > 4 && (!wine_package_ascii_compare( str + len - 4, ".png", 5 ) ||
                             !wine_package_ascii_compare( str + len - 4, ".jpg", 5 ))) ||
                (len > 5 && !wine_package_ascii_compare( str + len - 5, ".jpeg", 6 )));
    case WINE_V5_LEAF_NAME:
        return wine_package_valid_manifest_filename( str );
    case WINE_V5_SCHEME:
        if (len < 2 || (!(*str >= 'a' && *str <= 'z') && !(*str >= 'A' && *str <= 'Z'))) return FALSE;
        for (i = 0; i < len; ++i)
        {
            ch = str[i];
            if (!(ch >= '0' && ch <= '9') && !(ch >= 'a' && ch <= 'z') &&
                !(ch >= 'A' && ch <= 'Z') && ch != '-' && ch != '+' && ch != '.') return FALSE;
        }
        return TRUE;
    case WINE_V5_FILE_SUFFIX:
        return len >= 2 && *str == '.' && wine_package_valid_manifest_filename( str );
    case WINE_V5_VERB_ID:
        for (i = 0; i < len; ++i)
        {
            ch = str[i];
            if (!(ch >= '0' && ch <= '9') && !(ch >= 'a' && ch <= 'z') &&
                !(ch >= 'A' && ch <= 'Z') && ch != '-' && ch != '.' && ch != ' ') return FALSE;
        }
        return TRUE;
    case WINE_V5_BOOL:
        return wine_package_v5_one_of( str, boolean, ARRAY_SIZE(boolean) );
    case WINE_V5_MULTISELECT:
        return wine_package_v5_one_of( str, multiselect, ARRAY_SIZE(multiselect) );
    case WINE_V5_DIRECTION:
        return wine_package_v5_one_of( str, direction, ARRAY_SIZE(direction) );
    case WINE_V5_IP_PROTOCOL:
        return wine_package_v5_one_of( str, protocols, ARRAY_SIZE(protocols) );
    case WINE_V5_PROFILE:
        return wine_package_v5_one_of( str, profiles, ARRAY_SIZE(profiles) );
    case WINE_V5_DNS_HOST:
        return wine_package_v5_dns_host( str );
    case WINE_V5_ASSOCIATION_NAME:
        for (i = 0; i < len; ++i)
        {
            ch = str[i];
            if (!(ch >= 'a' && ch <= 'z') && !(ch >= '0' && ch <= '9') && ch != '.' && ch != '-' && ch != '_')
                return FALSE;
        }
        return TRUE;
    case WINE_V5_USER_REGISTRY_KEY:
        return wine_package_v5_user_registry_key( str );
    }
    return FALSE;
}

static inline BOOL wine_package_v5_take_child( const struct wine_package_v5_schema *schema, UINT child,
        UINT16 counts[WINE_V5_MAX_CHILD_KINDS], UINT *last )
{
    UINT i;

    for (i = 0; i < ARRAY_SIZE(schema->children) && schema->children[i].type; ++i)
    {
        if (schema->children[i].type != child) continue;
        if ((!schema->unordered && i < *last) || counts[i] == schema->children[i].max) return FALSE;
        ++counts[i];
        *last = i;
        return TRUE;
    }
    return FALSE;
}

static inline BOOL wine_package_v5_children_complete( const struct wine_package_v5_schema *schema,
                                                      const UINT16 counts[WINE_V5_MAX_CHILD_KINDS] )
{
    UINT i;

    for (i = 0; i < ARRAY_SIZE(schema->children); ++i)
        if (counts[i] < schema->children[i].min) return FALSE;
    return TRUE;
}

static inline BOOL wine_package_v5_validate_node( const struct wine_package_data *data,
        const struct wine_package_v5_node **cursor, const struct wine_package_v5_node *end,
        SIZE_T limit, SIZE_T *offset, UINT depth )
{
    static const GUID zero;
    UINT16 counts[WINE_V5_MAX_CHILD_KINDS] = {0};
    const struct wine_package_v5_schema *schema;
    const struct wine_package_v5_node *node;
    const struct wine_package_v5_field *field;
    UINT i, last = 0;

    if (*cursor == end || depth >= WINE_V5_MAX_DEPTH) return FALSE;
    node = (*cursor)++;
    if (!(schema = wine_package_v5_schema( node->type )) ||
        (!schema->guid_attribute && memcmp( &node->id, &zero, sizeof(zero) ))) return FALSE;
    for (i = 0; i < ARRAY_SIZE(node->strings); ++i)
    {
        field = &schema->fields[i];
        if (!node->strings[i])
        {
            if (field->required) return FALSE;
        }
        else if (!field->limit || !wine_package_read_packed_string( data, node->strings[i], limit, offset ) ||
                 !wine_package_v5_string_valid( field, (const WCHAR *)((const BYTE *)data + node->strings[i]) ))
            return FALSE;
    }
    for (i = 0; i < node->children; ++i)
    {
        if (*cursor == end || !wine_package_v5_take_child( schema, (*cursor)->type, counts, &last ) ||
            !wine_package_v5_validate_node( data, cursor, end, limit, offset, depth + 1 )) return FALSE;
    }
    return wine_package_v5_children_complete( schema, counts );
}

static inline BOOL wine_package_v5_validate_extensions( const struct wine_package_data *data, SIZE_T limit,
                                                         SIZE_T *offset )
{
    const struct wine_package_extension_entry *entries;
    const struct wine_package_v5_node *cursor, *end;
    UINT32 count, i;
    BOOL com = FALSE, registry_write_virtualization = FALSE;

    /* The shared record validator has already checked all payload extents
     * and positioned the string cursor after the directory and payloads. */
    if (!(entries = wine_package_extension_table( data, &count ))) return FALSE;
    for (i = 0; i < count; ++i)
    {
        if (!wine_package_v5_scope_valid( entries[i].type, entries[i].owner_index, data->application_count ) ||
            !entries[i].payload_size || entries[i].payload_size % sizeof(*cursor)) return FALSE;
        if (entries[i].type == WINE_V5_COM_EXTENSION)
        {
            if (com || data->architecture != PROCESSOR_ARCHITECTURE_AMD64) return FALSE;
            com = TRUE;
        }
        if (entries[i].type == WINE_V5_REGISTRY_WRITE_VIRTUALIZATION)
        {
            if (registry_write_virtualization) return FALSE;
            registry_write_virtualization = TRUE;
        }
        cursor = (const struct wine_package_v5_node *)((const BYTE *)data + entries[i].payload_offset);
        end = cursor + entries[i].payload_size / sizeof(*cursor);
        if (cursor->type != entries[i].type ||
            !wine_package_v5_validate_node( data, &cursor, end, limit, offset, 0 ) || cursor != end) return FALSE;
    }
    return TRUE;
}

/* Return the single COM declaration from a validated V4 or V5 snapshot. */
static inline BOOL wine_package_get_com_extension( const struct wine_package_data *data,
                                                    struct wine_package_extension *out )
{
    const struct wine_package_extension_entry *entries;
    const struct wine_package_extension *extension;
    const struct wine_package_v5_node *node;
    UINT32 count, i, owner;

    if ((extension = wine_package_extension( data )))
    {
        *out = *extension;
        return TRUE;
    }
    if (!(entries = wine_package_extension_table( data, &count ))) return FALSE;
    for (i = 0; i < count; ++i)
    {
        if (entries[i].type != WINE_V5_COM_EXTENSION) continue;
        owner = entries[i].owner_index;
        node = (const struct wine_package_v5_node *)((const BYTE *)data + entries[i].payload_offset);
        /* Extension / ComServer / ExeServer / Class. */
        *out = (struct wine_package_extension){WINE_PACKAGE_EXTENSION_COM_EXE_SERVER,
                owner, data->applications[owner].id, node[3].id, node[2].strings[0], node[2].strings[1],
                node[2].strings[2], node[3].strings[0]};
        return TRUE;
    }
    return FALSE;
}

#endif /* __WINE_APPMODEL_V5_H */
