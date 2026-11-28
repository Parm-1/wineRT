/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#define WIN32_NO_STATUS
#include "private.h"
#undef WIN32_NO_STATUS
#include "ntstatus.h"
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include "msopc.h"
#include "shlwapi.h"
#include "wincrypt.h"
#include "wine/appmodel.h"
#include "xmllite.h"
#include "archive_private.h"
#include "blockmap_private.h"
#include <zlib.h>

#define APPX_BLOCKMAP_NAME_LIMIT 260

static const WCHAR block_map_ns[] = L"http://schemas.microsoft.com/appx/2010/blockmap";
static const WCHAR file_hash_ns[] = L"http://schemas.microsoft.com/appx/2021/blockmap";

static HRESULT create_reader(const BYTE *data, UINT length, IXmlReader **out)
{
    IXmlReader *reader;
    IStream *stream;
    HRESULT hr;

    *out = NULL;
    if (!(stream = SHCreateMemStream(data, length))) return E_OUTOFMEMORY;
    if (SUCCEEDED(hr = CreateXmlReader(&IID_IXmlReader, (void **)&reader, NULL)))
    {
        if (SUCCEEDED(hr = IXmlReader_SetProperty(reader, XmlReaderProperty_DtdProcessing,
                                                  DtdProcessing_Prohibit)) &&
            SUCCEEDED(hr = IXmlReader_SetInput(reader, (IUnknown *)stream)))
            *out = reader;
        else
            IXmlReader_Release(reader);
    }
    IStream_Release(stream);
    return hr;
}

static HRESULT next_node(IXmlReader *reader, XmlNodeType *node, HRESULT invalid)
{
    HRESULT hr;

    while ((hr = IXmlReader_Read(reader, node)) == S_OK)
    {
        switch (*node)
        {
        case XmlNodeType_XmlDeclaration:
        case XmlNodeType_ProcessingInstruction:
        case XmlNodeType_Whitespace:
        case XmlNodeType_Comment:
            continue;
        default:
            return S_OK;
        }
    }
    return FAILED(hr) && hr != E_OUTOFMEMORY ? invalid : hr;
}

static BOOL element_is(IXmlReader *reader, const WCHAR *ns, const WCHAR *name)
{
    const WCHAR *found;

    return SUCCEEDED(IXmlReader_GetNamespaceUri(reader, &found, NULL)) && !wcscmp(found, ns) &&
           SUCCEEDED(IXmlReader_GetLocalName(reader, &found, NULL)) && !wcscmp(found, name);
}

static HRESULT close_leaf(IXmlReader *reader, HRESULT invalid)
{
    XmlNodeType node;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(reader)) return S_OK;
    hr = next_node(reader, &node, invalid);
    return FAILED(hr) ? hr : hr == S_OK && node == XmlNodeType_EndElement ? S_OK : invalid;
}

struct xml_attribute
{
    const WCHAR *name;
    WCHAR *value;
    BOOL optional;
};

static HRESULT read_attributes(IXmlReader *reader, struct xml_attribute *attrs, unsigned int count, HRESULT invalid)
{
    const WCHAR *ns, *name, *value;
    unsigned int i;
    HRESULT hr;

    for (hr = IXmlReader_MoveToFirstAttribute(reader); hr == S_OK; hr = IXmlReader_MoveToNextAttribute(reader))
    {
        if (FAILED(hr = IXmlReader_GetNamespaceUri(reader, &ns, NULL))) return hr;
        if (!wcscmp(ns, L"http://www.w3.org/2000/xmlns/")) continue;
        if (*ns) return invalid;
        if (FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))) return hr;
        for (i = 0; i < count; ++i)
            if (!wcscmp(name, attrs[i].name)) break;
        if (i == count || attrs[i].value) return invalid;
        if (FAILED(hr = IXmlReader_GetValue(reader, &value, NULL))) return hr;
        if (!*value) return invalid;
        if (!(attrs[i].value = wcsdup(value))) return E_OUTOFMEMORY;
    }
    if (FAILED(hr)) return hr;
    IXmlReader_MoveToElement(reader);
    for (i = 0; i < count; ++i)
        if (!attrs[i].value && !attrs[i].optional) return invalid;
    return S_OK;
}

static void free_attributes(struct xml_attribute *attrs, unsigned int count)
{
    while (count) free(attrs[--count].value);
}

static const WCHAR content_types_name[] = L"[Content_Types].xml";
static const WCHAR relationships_type[] = L"application/vnd.openxmlformats-package.relationships+xml";

struct opc_role
{
    const WCHAR *name, *type;
};

static const struct opc_role part_roles[] =
{
    [PART_CONTENT_TYPES] = {content_types_name, NULL},
    [PART_MANIFEST] = {L"AppxManifest.xml", L"application/vnd.ms-appx.manifest+xml"},
    [PART_BLOCK_MAP] = {L"AppxBlockMap.xml", L"application/vnd.ms-appx.blockmap+xml"},
    [PART_SIGNATURE] = {L"AppxSignature.p7x", L"application/vnd.ms-appx.signature"},
    [PART_CODE_INTEGRITY] = {L"AppxMetadata/CodeIntegrity.cat", L"application/vnd.ms-pkiseccat"},
};

static const struct opc_role *part_role(enum appx_part_role role, BOOL bundle)
{
    static const struct opc_role bundle_manifest_role =
        {L"AppxMetadata/AppxBundleManifest.xml", L"application/vnd.ms-appx.bundlemanifest+xml"};
    static const struct opc_role bundle_payload_role = {NULL, L"application/vnd.ms-appx"};

    if (bundle && role == PART_MANIFEST) return &bundle_manifest_role;
    if (bundle && role == PART_PAYLOAD) return &bundle_payload_role;
    return part_roles + role;
}

struct opc_type
{
    WCHAR *key, *type;
};

int appx_archive_compare_name(const WCHAR *a, const WCHAR *b)
{
    int order;

    while (!(order = archive_ascii_lower(*a) - archive_ascii_lower(*b)) && *a)
    {
        ++a;
        ++b;
    }
    return order;
}

static BOOL name_equal_n(const WCHAR *a, const WCHAR *b, size_t length)
{
    size_t i;

    for (i = 0; i < length; ++i)
        if (archive_ascii_lower(a[i]) != archive_ascii_lower(b[i])) return FALSE;
    return TRUE;
}

static BOOL part_char(WCHAR c)
{
    c = archive_ascii_lower(c);
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c && wcschr(L"-._~!$&'()+,;=@", c));
}

/* Support unescaped ASCII OPC names with Windows-compatible separators.
 * Every segment must be nonempty and no segment may end with a period. */
static BOOL valid_part_name(const WCHAR *name, size_t length)
{
    size_t i, start = 0;

    for (i = 0; i < length; ++i)
    {
        if (name[i] != '/')
        {
            if (!part_char(name[i])) return FALSE;
        }
        else
        {
            if (i == start || name[i - 1] == '.') return FALSE;
            start = i + 1;
        }
    }
    return length > start && name[length - 1] != '.';
}

static BOOL is_relationship(const WCHAR *name)
{
    const WCHAR *file = wcsrchr(name, '/'), *rel, *dot;

    if (!file) return FALSE;
    for (rel = file; rel != name && rel[-1] != '/'; --rel) {}
    dot = wcsrchr(file + 1, '.');
    return dot && !appx_archive_compare_name(dot, L".rels") &&
           file - rel == 5 && name_equal_n(rel, L"_rels", 5);
}

static BOOL is_interleaved(const WCHAR *name)
{
    const WCHAR *slash = wcsrchr(name, '/'), *number;

    if (!slash || slash[1] != '[') return FALSE;
    number = slash + 2;
    if (*number == '0') ++number;
    else if (*number >= '1' && *number <= '9')
        do { ++number; } while (*number >= '0' && *number <= '9');
    else return FALSE;
    return (!appx_archive_compare_name(number, L"].piece") || !appx_archive_compare_name(number, L"].last.piece")) &&
           (valid_part_name(name, slash - name) || (slash - name == ARRAY_SIZE(content_types_name) - 1 &&
            name_equal_n(name, content_types_name, slash - name)));
}

static int compare_part(const void *key, const void *entry)
{
    const struct appx_opc_member *part = entry;
    return appx_archive_compare_name(key, part->name);
}

static struct appx_opc_member *find_part(struct appx_opc_member *parts, size_t count, const WCHAR *name)
{
    /* The native catalogue enumerates names in the same ASCII-folded order. */
    return bsearch(name, parts, count, sizeof(*parts), compare_part);
}

enum opc_layout
{
    OPC_BUNDLE,
    OPC_CHILD_PACKAGE,
    OPC_STANDALONE_PACKAGE,
};

static HRESULT classify_members(struct appx_opc_member *parts, SIZE_T count, enum opc_layout layout)
{
    BOOL present[ARRAY_SIZE(part_roles)] = {0}, bundle = layout == OPC_BUNDLE;
    SIZE_T i;
    WCHAR *slash;

    for (i = 0; i < count; ++i)
    {
        struct appx_opc_member *part = parts + i;
        enum appx_part_role role;

        if (i && appx_archive_compare_name(parts[i - 1].name, part->name) >= 0)
            return APPX_E_INVALID_PACKAGING_LAYOUT;
        if (is_interleaved(part->name)) return APPX_E_INTERLEAVING_NOT_ALLOWED;
        for (role = PART_CONTENT_TYPES; role < ARRAY_SIZE(part_roles); ++role)
            if (!appx_archive_compare_name(part->name, part_role(role, bundle)->name)) break;
        if (role == ARRAY_SIZE(part_roles)) role = PART_PAYLOAD;
        if (role != PART_CONTENT_TYPES && !valid_part_name(part->name, wcslen(part->name)))
            return APPX_E_INVALID_PACKAGING_LAYOUT;
        if (is_relationship(part->name)) return APPX_E_RELATIONSHIPS_NOT_ALLOWED;
        part->role = role;
        present[role] = TRUE;
        part->bound = bundle && role != PART_PAYLOAD;
    }

    if ((present[PART_SIGNATURE] || present[PART_CODE_INTEGRITY]) && layout == OPC_STANDALONE_PACKAGE &&
        find_part(parts, count, part_role(PART_MANIFEST, TRUE)->name)) return E_NOTIMPL;
    if (!present[PART_CONTENT_TYPES] && layout == OPC_STANDALONE_PACKAGE) return OPC_E_MISSING_CONTENT_TYPES;
    if (!present[PART_CONTENT_TYPES] || !present[PART_MANIFEST] || !present[PART_BLOCK_MAP] ||
        (present[PART_CODE_INTEGRITY] && !present[PART_SIGNATURE]))
        return APPX_E_MISSING_REQUIRED_FILE;

    for (i = 0; i < count; ++i)
    {
        for (slash = wcschr(parts[i].name, '/'); slash; slash = wcschr(slash + 1, '/'))
        {
            struct appx_opc_member *prefix;

            /* A prefix sorts before its descendant, so exclude the shortened key. */
            *slash = 0;
            prefix = find_part(parts, i, parts[i].name);
            *slash = '/';
            if (prefix) return APPX_E_INVALID_PACKAGING_LAYOUT;
        }
    }
    return S_OK;
}

static BOOL valid_extension(const WCHAR *extension)
{
    for (; *extension; ++extension)
        if (*extension == '.' || !part_char(*extension)) return FALSE;
    return TRUE;
}

static BOOL valid_media_type(const WCHAR *type)
{
    /* This inventory supports bare ASCII MIME types without parameters. */
    static const WCHAR token[] = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'*+-.^_`|~";
    size_t length = wcsspn(type, token);

    if (!length || type[length] != '/') return FALSE;
    type += length + 1;
    length = wcsspn(type, token);
    return length && !type[length];
}

static int compare_type(const void *left, const void *right)
{
    const struct opc_type *a = left, *b = right;
    return appx_archive_compare_name(a->key, b->key);
}

static int compare_extension(const void *name, const void *entry)
{
    const struct opc_type *type = entry;
    return appx_archive_compare_name(name, type->key);
}

static void free_types(struct opc_type *types, size_t count)
{
    size_t i;

    for (i = 0; i < count; ++i)
    {
        free(types[i].key);
        free(types[i].type);
    }
    free(types);
}

static HRESULT read_content_types(IXmlReader *reader, struct appx_opc_member *parts, size_t part_count,
                                  struct opc_type **out, size_t *out_count)
{
    static const HRESULT invalid = APPX_E_INVALID_PACKAGING_LAYOUT;
    static const WCHAR ns[] = L"http://schemas.openxmlformats.org/package/2006/content-types";
    size_t capacity = 0, count = 0, i;
    struct opc_type *types = NULL;
    XmlNodeType node;
    HRESULT hr;

    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, ns, L"Types") || IXmlReader_IsEmptyElement(reader))
        return invalid;
    if (FAILED(hr = read_attributes(reader, NULL, 0, invalid))) return hr;

    while ((hr = next_node(reader, &node, invalid)) == S_OK && node == XmlNodeType_Element)
    {
        BOOL override = element_is(reader, ns, L"Override");
        struct xml_attribute attrs[] = {{override ? L"PartName" : L"Extension"}, {L"ContentType"}};
        struct appx_opc_member *part;
        WCHAR *key;

        if (!override && !element_is(reader, ns, L"Default"))
        {
            hr = invalid;
            goto failed;
        }
        if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)) &&
            SUCCEEDED(hr = close_leaf(reader, invalid)))
        {
            key = attrs[0].value;
            if (!valid_media_type(attrs[1].value)) hr = invalid;
            else if (override)
            {
                if (*key != '/' || !(part = find_part(parts, part_count, key + 1)) ||
                    part->role == PART_CONTENT_TYPES || part->media_type) hr = invalid;
                else
                {
                    part->media_type = attrs[1].value;
                    attrs[1].value = NULL;
                }
            }
            else if (!valid_extension(key)) hr = invalid;
            else
            {
                if (count == capacity)
                {
                    struct opc_type *grown;

                    if (capacity > SIZE_MAX / sizeof(*types) / 2)
                        hr = E_OUTOFMEMORY;
                    else
                    {
                        capacity = capacity ? capacity * 2 : 8;
                        if (!(grown = realloc(types, capacity * sizeof(*types)))) hr = E_OUTOFMEMORY;
                        else types = grown;
                    }
                }
                if (SUCCEEDED(hr))
                {
                    types[count++] = (struct opc_type){key, attrs[1].value};
                    attrs[0].value = attrs[1].value = NULL;
                }
            }
        }
        free_attributes(attrs, ARRAY_SIZE(attrs));
        if (FAILED(hr)) goto failed;
    }
    if (FAILED(hr)) goto failed;
    if (hr != S_OK || node != XmlNodeType_EndElement || !element_is(reader, ns, L"Types"))
    {
        hr = invalid;
        goto failed;
    }
    if ((hr = next_node(reader, &node, invalid)) != S_FALSE)
    {
        if (SUCCEEDED(hr)) hr = invalid;
        goto failed;
    }
    if (count) qsort(types, count, sizeof(*types), compare_type);
    for (i = 1; i < count; ++i)
    {
        if (compare_type(types + i - 1, types + i)) continue;
        hr = invalid;
        goto failed;
    }
    *out = types;
    *out_count = count;
    return S_OK;

failed:
    free_types(types, count);
    return hr;
}

static const WCHAR *part_media_type(const struct appx_opc_member *part, const struct opc_type *types, size_t count)
{
    const struct opc_type *type;
    const WCHAR *base, *dot;

    if (part->media_type) return part->media_type;
    base = wcsrchr(part->name, '/');
    dot = wcsrchr(base ? base + 1 : part->name, '.');
    if (!dot || !count) return NULL;
    type = bsearch(dot + 1, types, count, sizeof(*type), compare_extension);
    return type ? type->type : NULL;
}

static HRESULT visit_child_parts(const struct appx_archive *parent, const WCHAR *name,
                                 const struct appx_archive_range *range, UINT limit,
                                 appx_child_parts_callback callback, void *context);

struct child_binding_context
{
    const struct bundle_manifest *manifest;
    const struct bundle_package *package;
    UINT limit;
};

static HRESULT bind_child_identity(const struct appx_archive *child,
                                   const struct child_binding_context *binding);
static HRESULT check_child_role(const struct appx_archive *child,
                                const struct appx_opc_member *parts, void *context);

static HRESULT bind_packages(const struct appx_archive *archive, struct appx_opc_member *parts,
                             const struct bundle_manifest *manifest, UINT limit, BOOL verify_children,
                             struct appx_bundle_view *view)
{
    ULONG i;
    HRESULT hr;

    for (i = 0; i < manifest->package_count; ++i)
    {
        const struct bundle_package *package = manifest->packages + i;
        struct appx_archive_range range = {package->offset, package->size};
        struct appx_opc_member *part = find_part(parts, archive->count, package->filename);

        if (!part) return APPX_E_MISSING_REQUIRED_FILE;
        if (part->bound) return APPX_E_INVALID_PACKAGING_LAYOUT;
        if (verify_children)
        {
            struct child_binding_context binding = {manifest, package, limit};

            hr = visit_child_parts(archive, part->name, &range, limit, check_child_role, &binding);
        }
        else
            hr = appx_archive_match_child(archive, part->name, &range);
        if (FAILED(hr)) return hr;
        if (view)
        {
            /* The STORE match proved this exact range in the outer snapshot. */
            view->payloads[i] = (struct appx_file_data)
            {
                package->filename, part->media_type, archive->data + range.offset, range.size, APPX_COMPRESSION_STORE,
            };
            part->media_type = NULL;
        }
        part->bound = TRUE;
    }
    return S_OK;
}

static void free_inventory(struct appx_opc_member *parts, size_t count)
{
    size_t i;

    for (i = 0; i < count; ++i)
    {
        free(parts[i].media_type);
        free(parts[i].name);
    }
    free(parts);
}

static HRESULT capture_inventory(const struct appx_archive *archive, enum opc_layout layout,
                                 struct appx_opc_member **out)
{
    struct appx_opc_member *parts;
    SIZE_T i;
    HRESULT hr;

    if (!archive->unixlib) return E_NOTIMPL;
    if (!archive->count) return APPX_E_INVALID_PACKAGING_LAYOUT;
    if (!(parts = calloc(archive->count, sizeof(*parts)))) return E_OUTOFMEMORY;
    for (i = 0; i < archive->count; ++i)
        if (FAILED(hr = appx_archive_get_member_name(archive, i, &parts[i].name))) break;
    if (i == archive->count)
        hr = classify_members(parts, archive->count, layout);
    if (FAILED(hr)) free_inventory(parts, archive->count);
    else *out = parts;
    return hr;
}

static HRESULT resolve_part_types(struct appx_opc_member *parts, size_t count, BOOL bundle,
                                  const BYTE *types_xml, UINT types_length, BOOL keep_media_types)
{
    struct opc_type *types = NULL;
    size_t type_count = 0, i;
    IXmlReader *reader;
    HRESULT hr;

    if (FAILED(hr = create_reader(types_xml, types_length, &reader))) return hr;
    hr = read_content_types(reader, parts, count, &types, &type_count);
    IXmlReader_Release(reader);
    if (FAILED(hr)) return hr;

    for (i = 0; i < count; ++i)
    {
        const WCHAR *type, *expected;

        if (parts[i].role == PART_CONTENT_TYPES) continue;
        expected = part_role(parts[i].role, bundle)->type;
        type = part_media_type(parts + i, types, type_count);
        if (type && !appx_archive_compare_name(type, relationships_type))
        {
            hr = APPX_E_RELATIONSHIPS_NOT_ALLOWED;
            break;
        }
        if (!type || (expected && appx_archive_compare_name(type, expected)))
        {
            hr = APPX_E_INVALID_PACKAGING_LAYOUT;
            break;
        }
        if (keep_media_types && !parts[i].media_type && !(parts[i].media_type = wcsdup(type)))
        {
            hr = E_OUTOFMEMORY;
            break;
        }
    }
    free_types(types, type_count);
    return hr;
}

static HRESULT check_bundle_parts(const struct appx_archive *archive, struct appx_opc_member *parts,
                                  const struct bundle_manifest *manifest, const BYTE *types_xml, UINT types_length,
                                  UINT limit, BOOL verify_children, struct appx_bundle_view *view)
{
    size_t i;
    HRESULT hr;

    if (FAILED(hr = resolve_part_types(parts, archive->count, TRUE, types_xml, types_length, !!view))) return hr;
    if (view)
    {
        if (!(view->payloads = calloc(manifest->package_count, sizeof(*view->payloads)))) return E_OUTOFMEMORY;
        view->payload_count = manifest->package_count;
    }
    if (FAILED(hr = bind_packages(archive, parts, manifest, limit, verify_children, view))) return hr;
    for (i = 0; i < archive->count; ++i)
        if (!parts[i].bound) return APPX_E_INVALID_PACKAGING_LAYOUT;
    return S_OK;
}

HRESULT appx_archive_check_bundle_parts(const struct appx_archive *archive, const struct bundle_manifest *manifest,
                                        const BYTE *types_xml, UINT types_length)
{
    struct appx_opc_member *parts;
    HRESULT hr;

    if (FAILED(hr = capture_inventory(archive, OPC_BUNDLE, &parts))) return hr;
    hr = check_bundle_parts(archive, parts, manifest, types_xml, types_length, 0, FALSE, NULL);
    free_inventory(parts, archive->count);
    return hr;
}

static BOOL parse_uint64(const WCHAR *text, UINT64 *number)
{
    UINT64 value = 0;

    if (!*text) return FALSE;
    for (; *text; ++text)
    {
        if (*text < '0' || *text > '9' || value > (UINT64_MAX - (*text - '0')) / 10) return FALSE;
        value = value * 10 + (*text - '0');
    }
    *number = value;
    return TRUE;
}

static BOOL parse_uint(const WCHAR *text, UINT *number)
{
    UINT64 value;

    if (!parse_uint64(text, &value) || value > UINT_MAX) return FALSE;
    *number = value;
    return TRUE;
}

/* crypt32 does not yet implement CRYPT_STRING_STRICT. Check the lexical
 * form for a 32-byte hash before decoding, allowing XML whitespace. */
static BOOL decode_hash(const WCHAR *value, BYTE *hash)
{
    static const WCHAR base64_chars[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    WCHAR encoded[44];
    unsigned int i = 0;
    DWORD size = 32;

    for (; *value; ++value)
    {
        if (*value == ' ' || *value == '\t' || *value == '\r' || *value == '\n') continue;
        if (i == ARRAY_SIZE(encoded)) return FALSE;
        encoded[i++] = *value;
    }
    if (i != ARRAY_SIZE(encoded) || encoded[43] != '=' ||
        !wcschr(L"AEIMQUYcgkosw048", encoded[42])) return FALSE;
    for (i = 0; i < 42; ++i)
        if (!wcschr(base64_chars, encoded[i])) return FALSE;
    return CryptStringToBinaryW(encoded, ARRAY_SIZE(encoded), CRYPT_STRING_BASE64, hash, &size, NULL, NULL) &&
           size == 32;
}

HRESULT appx_block_crypto_failure(NTSTATUS status)
{
    return status == STATUS_NO_MEMORY ? E_OUTOFMEMORY : E_FAIL;
}

HRESULT appx_check_block_hash(BCRYPT_ALG_HANDLE alg, const BYTE *data, UINT size, const BYTE *expected)
{
    BYTE digest[32];
    NTSTATUS status;

    if ((status = BCryptHash(alg, NULL, 0, (BYTE *)data, size, digest, sizeof(digest))))
        return appx_block_crypto_failure(status);
    return memcmp(digest, expected, sizeof(digest)) ? APPX_E_BLOCK_HASH_INVALID : S_OK;
}

static const WCHAR sha256_uri[] = L"http://www.w3.org/2001/04/xmlenc#sha256";

static HRESULT check_file_hash_namespace(IXmlReader *reader, const WCHAR *prefix)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    const WCHAR *ns, *name, *value;
    BOOL declared = FALSE, matches = FALSE;
    HRESULT hr;

    if (!wcscmp(prefix, L"xmlns")) return invalid;
    for (hr = IXmlReader_MoveToFirstAttribute(reader); hr == S_OK; hr = IXmlReader_MoveToNextAttribute(reader))
    {
        if (FAILED(hr = IXmlReader_GetNamespaceUri(reader, &ns, NULL)) ||
            FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))) break;
        if (wcscmp(ns, L"http://www.w3.org/2000/xmlns/") || wcscmp(name, prefix)) continue;
        if (SUCCEEDED(hr = IXmlReader_GetValue(reader, &value, NULL)))
        {
            declared = !!*value;
            matches = declared && !wcscmp(value, file_hash_ns);
        }
        break;
    }
    if (FAILED(hr)) return hr;
    if (FAILED(hr = IXmlReader_MoveToElement(reader))) return hr;
    return matches ? S_OK : declared ? S_FALSE : invalid;
}

static HRESULT read_block_map_root(IXmlReader *reader, BOOL *file_hash, BOOL allow_foreign_ignorable)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct xml_attribute attrs[] = {{L"HashMethod"}, {.name = L"IgnorableNamespaces", .optional = TRUE}};
    XmlNodeType node;
    HRESULT hr;

    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, block_map_ns, L"BlockMap") || IXmlReader_IsEmptyElement(reader))
        return invalid;
    if (SUCCEEDED(hr = read_attributes(reader, attrs, file_hash ? ARRAY_SIZE(attrs) : 1, invalid)))
    {
        if (wcscmp(attrs[0].value, sha256_uri)) hr = invalid;
        else if (file_hash)
        {
            *file_hash = FALSE;
            if (attrs[1].value && (hr = check_file_hash_namespace(reader, attrs[1].value)) == S_OK)
                *file_hash = TRUE;
            /* Windows admits an unused foreign ignorable namespace on outer bundle maps. */
            else if (hr == S_FALSE) hr = allow_foreign_ignorable ? S_OK : invalid;
        }
    }
    free_attributes(attrs, ARRAY_SIZE(attrs));
    return hr;
}

static void *block_alloc(void *opaque, unsigned int items, unsigned int size)
{
    return calloc(items, size);
}

static void block_free(void *opaque, void *address)
{
    free(address);
}

struct block_stream
{
    struct appx_member_span span;
    z_stream inflater;
    struct outer_block_map *map;
    BYTE *output;
    BCRYPT_HASH_HANDLE file_hash;
    SIZE_T wire_offset, decoded_offset;
    UINT crc;
    BOOL ended;
};

static HRESULT inflate_range(struct block_stream *stream, BYTE *buffer, UINT wire_size, UINT decoded_size)
{
    z_stream *inflater = &stream->inflater;
    UINT in, out;
    int result;

    inflater->next_in = (Bytef *)stream->span.data + stream->wire_offset;
    inflater->avail_in = wire_size;
    inflater->next_out = buffer;
    inflater->avail_out = decoded_size + 1;
    do
    {
        in = inflater->avail_in;
        out = inflater->avail_out;
        result = inflate(inflater, Z_BLOCK);
        if (result == Z_MEM_ERROR) return E_OUTOFMEMORY;
        if (result == Z_STREAM_END)
        {
            if (inflater->avail_in || wire_size != stream->span.compressed - stream->wire_offset ||
                decoded_size != stream->span.size - stream->decoded_offset) return APPX_E_INVALID_BLOCKMAP;
            stream->ended = TRUE;
            break;
        }
        if (result != Z_OK || !inflater->avail_out || (in == inflater->avail_in && out == inflater->avail_out))
            return APPX_E_INVALID_BLOCKMAP;
    } while (inflater->avail_in);

    if (inflater->avail_out != 1) return APPX_E_INVALID_BLOCKMAP;
    if (stream->ended) return S_OK;

    /* Z_BLOCK marks end of a DEFLATE block with bit 7. An inline final block can
     * have padding bits; the explicit end check then consumes its final state. */
    if (!(inflater->data_type & 128)) return APPX_E_INVALID_BLOCKMAP;
    if ((inflater->data_type & 64) && wire_size == stream->span.compressed - stream->wire_offset &&
        decoded_size == stream->span.size - stream->decoded_offset) return S_OK;
    return inflater->data_type == 128 ? S_OK : APPX_E_INVALID_BLOCKMAP;
}

static HRESULT finish_block_stream(struct block_stream *stream, BYTE *buffer)
{
    z_stream *inflater = &stream->inflater;
    SIZE_T remainder = stream->span.compressed - stream->wire_offset;
    int result;

    if (remainder > UINT_MAX || stream->crc != stream->span.crc) return APPX_E_INVALID_BLOCKMAP;
    if (stream->span.method == APPX_COMPRESSION_STORE || stream->ended)
        return remainder ? APPX_E_INVALID_BLOCKMAP : S_OK;

    inflater->next_in = (Bytef *)stream->span.data + stream->wire_offset;
    inflater->avail_in = remainder;
    inflater->next_out = buffer;
    inflater->avail_out = 1;
    do
    {
        UINT in = inflater->avail_in;

        result = inflate(inflater, Z_NO_FLUSH);
        if (result == Z_MEM_ERROR) return E_OUTOFMEMORY;
        if (!inflater->avail_out) return APPX_E_INVALID_BLOCKMAP;
        if (result == Z_STREAM_END) return inflater->avail_in ? APPX_E_INVALID_BLOCKMAP : S_OK;
        if (result != Z_OK || in == inflater->avail_in) return APPX_E_INVALID_BLOCKMAP;
    } while (TRUE);
}

static HRESULT check_stream_block(IXmlReader *reader, BCRYPT_ALG_HANDLE alg, struct block_stream *stream,
                                  BYTE *buffer)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct xml_attribute attrs[] = {{L"Hash"}, {.name = L"Size", .optional = TRUE}};
    UINT decoded_size = min(APPX_BLOCK_SIZE, stream->span.size - stream->decoded_offset);
    UINT64 wire_size = decoded_size;
    BYTE expected[32];
    const BYTE *data;
    HRESULT hr;

    if (!decoded_size || stream->ended || !element_is(reader, block_map_ns, L"Block")) return invalid;
    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)))
    {
        if (!decode_hash(attrs[0].value, expected))
            hr = invalid;
        else if (stream->span.method == APPX_COMPRESSION_DEFLATE)
        {
            if (!attrs[1].value || !parse_uint64(attrs[1].value, &wire_size) || !wire_size) hr = invalid;
        }
        else if (attrs[1].value) hr = invalid;
    }
    free_attributes(attrs, ARRAY_SIZE(attrs));
    if (FAILED(hr) || FAILED(hr = close_leaf(reader, invalid))) return hr;
    if (wire_size > UINT_MAX || wire_size > stream->span.compressed - stream->wire_offset) return invalid;

    data = stream->span.data + stream->wire_offset;
    if (stream->span.method == APPX_COMPRESSION_DEFLATE)
    {
        if (FAILED(hr = inflate_range(stream, buffer, wire_size, decoded_size))) return hr;
        data = buffer;
    }
    if (FAILED(hr = appx_check_block_hash(alg, data, decoded_size, expected)))
    {
        /* Preserve the legacy manifest-only BCrypt error mapping. */
        return stream->output && !stream->map && hr == E_OUTOFMEMORY ? E_FAIL : hr;
    }
    if (stream->output) memcpy(stream->output + stream->decoded_offset, data, decoded_size);
    if (stream->map)
    {
        struct outer_map_block *block = &stream->map->blocks[stream->decoded_offset / APPX_BLOCK_SIZE];

        memcpy(block->digest, expected, sizeof(expected));
        block->length = decoded_size;
        block->compressed_length = wire_size;
    }
    if (stream->file_hash)
    {
        NTSTATUS status = BCryptHashData(stream->file_hash, (BYTE *)data, decoded_size, 0);
        if (status) return appx_block_crypto_failure(status);
    }
    stream->crc = crc32(stream->crc, data, decoded_size);
    stream->wire_offset += wire_size;
    stream->decoded_offset += decoded_size;
    return S_OK;
}

static HRESULT check_child_file_hash(IXmlReader *reader, BCRYPT_HASH_HANDLE hash)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct xml_attribute attrs[] = {{L"Hash"}};
    BYTE expected[32], digest[32];
    NTSTATUS status;
    HRESULT hr;

    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)) &&
        !decode_hash(attrs[0].value, expected)) hr = invalid;
    free_attributes(attrs, ARRAY_SIZE(attrs));
    if (FAILED(hr) || FAILED(hr = close_leaf(reader, invalid))) return hr;
    if ((status = BCryptFinishHash(hash, digest, sizeof(digest), 0))) return appx_block_crypto_failure(status);
    return memcmp(expected, digest, sizeof(expected)) ? APPX_E_BLOCK_HASH_INVALID : S_OK;
}

static HRESULT check_stream_blocks(IXmlReader *reader, BCRYPT_ALG_HANDLE alg, struct block_stream *stream,
                                   BYTE *buffer)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    XmlNodeType node;
    HRESULT hr = S_OK;

    if (!IXmlReader_IsEmptyElement(reader))
    {
        while ((hr = next_node(reader, &node, invalid)) == S_OK && node == XmlNodeType_Element)
        {
            if (stream->file_hash && element_is(reader, file_hash_ns, L"FileHash"))
            {
                if (stream->decoded_offset != stream->span.size) return invalid;
                if (FAILED(hr = check_child_file_hash(reader, stream->file_hash))) return hr;
                hr = next_node(reader, &node, invalid);
                break;
            }
            if (FAILED(hr = check_stream_block(reader, alg, stream, buffer))) return hr;
        }
        if (FAILED(hr)) return hr;
        if (hr != S_OK || node != XmlNodeType_EndElement || !element_is(reader, block_map_ns, L"File"))
            return invalid;
    }
    if (stream->decoded_offset != stream->span.size) return invalid;
    return finish_block_stream(stream, buffer);
}

static HRESULT check_file_blocks(IXmlReader *reader, BCRYPT_ALG_HANDLE alg, struct block_stream *stream,
                                 BYTE *buffer)
{
    HRESULT hr;
    int result;

    if (stream->span.method == APPX_COMPRESSION_DEFLATE)
    {
        stream->inflater.zalloc = block_alloc;
        stream->inflater.zfree = block_free;
        result = inflateInit2(&stream->inflater, -MAX_WBITS);
        if (result != Z_OK) return result == Z_MEM_ERROR ? E_OUTOFMEMORY : E_FAIL;
    }
    hr = check_stream_blocks(reader, alg, stream, buffer);
    if (stream->span.method == APPX_COMPRESSION_DEFLATE) inflateEnd(&stream->inflater);
    return hr;
}

static HRESULT check_manifest_file(IXmlReader *reader, BCRYPT_ALG_HANDLE alg,
                                   struct block_stream *stream)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct xml_attribute attrs[] = {{L"Name"}, {L"Size"}, {L"LfhSize"}};
    struct outer_block_map *map = stream->map;
    BYTE *buffer = NULL;
    UINT size, lfh_size;
    HRESULT hr;

    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)))
    {
        if (wcscmp(attrs[0].value, L"AppxMetadata\\AppxBundleManifest.xml") ||
            !parse_uint(attrs[1].value, &size) || size != stream->span.size ||
            !parse_uint(attrs[2].value, &lfh_size) || lfh_size < 30 || lfh_size > 65536 ||
            lfh_size != stream->span.header_size || IXmlReader_IsEmptyElement(reader))
            hr = invalid;
        else if (map)
        {
            map->name = attrs[0].value;
            attrs[0].value = NULL;
            map->lfh_size = lfh_size;
            map->size = size;
            map->block_count = size / APPX_BLOCK_SIZE + !!(size % APPX_BLOCK_SIZE);
            if (map->block_count && !(map->blocks = calloc(map->block_count, sizeof(*map->blocks))))
                hr = E_OUTOFMEMORY;
        }
    }
    free_attributes(attrs, ARRAY_SIZE(attrs));
    if (FAILED(hr)) return hr;

    if (stream->span.method == APPX_COMPRESSION_DEFLATE && !(buffer = malloc(APPX_BLOCK_SIZE + 1)))
        return E_OUTOFMEMORY;
    hr = check_file_blocks(reader, alg, stream, buffer);
    free(buffer);
    return hr;
}

static HRESULT check_block_map(IXmlReader *reader, struct block_stream *stream)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct outer_block_map *map = stream->map;
    BCRYPT_ALG_HANDLE alg;
    BOOL file_hash;
    XmlNodeType node;
    NTSTATUS status;
    HRESULT hr;

    if (FAILED(hr = read_block_map_root(reader, &file_hash, TRUE))) return hr;
    if (map) map->hash_method = sha256_uri;
    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, block_map_ns, L"File")) return invalid;

    if ((status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        return map ? appx_block_crypto_failure(status) : E_FAIL;
    hr = check_manifest_file(reader, alg, stream);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (FAILED(hr)) return hr;
    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_EndElement || !element_is(reader, block_map_ns, L"BlockMap")) return invalid;
    hr = next_node(reader, &node, invalid);
    return hr == S_FALSE ? S_OK : FAILED(hr) ? hr : invalid;
}

static HRESULT check_child_file(IXmlReader *reader, BCRYPT_ALG_HANDLE alg, const struct appx_archive *child,
                                struct appx_opc_member *parts, BOOL *seen, BYTE *buffer, BOOL file_hash)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct xml_attribute attrs[] = {{L"Name"}, {L"Size"}, {L"LfhSize"}};
    struct block_stream stream = {0};
    struct appx_opc_member *part = NULL;
    UINT64 size = 0;
    UINT lfh_size = 0;
    WCHAR *slash;
    SIZE_T index;
    HRESULT hr;

    if (!element_is(reader, block_map_ns, L"File")) return invalid;
    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)))
    {
        for (slash = attrs[0].value; *slash; ++slash)
            if (*slash == '\\') *slash = '/';
        if (slash - attrs[0].value <= APPX_BLOCKMAP_NAME_LIMIT &&
            valid_part_name(attrs[0].value, slash - attrs[0].value))
            part = find_part(parts, child->count, attrs[0].value);
        if (!part || (part->role != PART_MANIFEST && part->role != PART_PAYLOAD) || seen[part - parts] ||
            !parse_uint64(attrs[1].value, &size) || !parse_uint(attrs[2].value, &lfh_size) ||
            lfh_size < 30 || lfh_size > 65536) hr = invalid;
    }
    free_attributes(attrs, ARRAY_SIZE(attrs));
    if (FAILED(hr)) return hr;

    index = part - parts;
    if (FAILED(hr = appx_archive_get_member_span(child, index, &stream.span))) return hr;
    if (stream.span.size != size || stream.span.header_size != lfh_size) return invalid;
    if (file_hash)
    {
        NTSTATUS status = BCryptCreateHash(alg, &stream.file_hash, NULL, 0, NULL, 0, 0);
        if (status) hr = appx_block_crypto_failure(status);
    }
    if (SUCCEEDED(hr)) hr = check_file_blocks(reader, alg, &stream, buffer);
    if (stream.file_hash) BCryptDestroyHash(stream.file_hash);
    if (SUCCEEDED(hr)) seen[index] = TRUE;
    return hr;
}

static HRESULT check_child_block_map(IXmlReader *reader, const struct appx_archive *child,
                                     struct appx_opc_member *parts, BOOL allow_file_hash)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    BCRYPT_ALG_HANDLE alg;
    BYTE *buffer = NULL;
    BOOL *seen = NULL, file_hash = FALSE;
    XmlNodeType node;
    SIZE_T i;
    HRESULT hr;
    NTSTATUS status;

    if (FAILED(hr = read_block_map_root(reader, allow_file_hash ? &file_hash : NULL, FALSE))) return hr;
    if ((status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        return appx_block_crypto_failure(status);
    if (!(seen = calloc(child->count, sizeof(*seen))) || !(buffer = malloc(APPX_BLOCK_SIZE + 1)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }

    while ((hr = next_node(reader, &node, invalid)) == S_OK && node == XmlNodeType_Element)
        if (FAILED(hr = check_child_file(reader, alg, child, parts, seen, buffer, file_hash))) goto done;
    if (FAILED(hr)) goto done;
    if (hr != S_OK || node != XmlNodeType_EndElement || !element_is(reader, block_map_ns, L"BlockMap"))
    {
        hr = invalid;
        goto done;
    }
    for (i = 0; i < child->count; ++i)
    {
        if ((parts[i].role == PART_MANIFEST || parts[i].role == PART_PAYLOAD) && !seen[i])
        {
            hr = invalid;
            goto done;
        }
    }
    hr = next_node(reader, &node, invalid);
    if (SUCCEEDED(hr)) hr = hr == S_FALSE ? S_OK : invalid;

done:
    free(buffer);
    free(seen);
    BCryptCloseAlgorithmProvider(alg, 0);
    return hr;
}

static HRESULT validate_package_block_map(const struct appx_archive *child, struct appx_opc_member *parts,
                                          UINT limit, BOOL allow_file_hash)
{
    IXmlReader *reader;
    BYTE *map;
    SIZE_T length;
    HRESULT hr;

    if (FAILED(hr = appx_archive_read_package_part(child, PART_BLOCK_MAP, limit, &map, &length, NULL))) return hr;
    if (SUCCEEDED(hr = create_reader(map, length, &reader)))
    {
        hr = check_child_block_map(reader, child, parts, allow_file_hash);
        IXmlReader_Release(reader);
    }
    free(map);
    return hr;
}

static HRESULT check_package_parts(const struct appx_archive *archive, UINT limit, enum opc_layout layout,
                                   struct appx_opc_member **out)
{
    struct appx_opc_member *parts;
    BYTE *types = NULL;
    SIZE_T length;
    HRESULT hr;

    if (FAILED(hr = capture_inventory(archive, layout, &parts))) return hr;
    if (SUCCEEDED(hr = appx_archive_read_package_part(archive, PART_CONTENT_TYPES, limit, &types, &length, NULL)) &&
        SUCCEEDED(hr = resolve_part_types(parts, archive->count, FALSE, types, length, TRUE)))
        hr = validate_package_block_map(archive, parts, limit, layout == OPC_STANDALONE_PACKAGE ||
                                        find_part(parts, archive->count, part_role(PART_SIGNATURE, FALSE)->name));
    free(types);
    if (SUCCEEDED(hr)) *out = parts;
    else free_inventory(parts, archive->count);
    return hr;
}

enum package_identity_architecture
{
    PACKAGE_IDENTITY_X86,
    PACKAGE_IDENTITY_X64,
    PACKAGE_IDENTITY_ARM,
    PACKAGE_IDENTITY_ARM64,
    PACKAGE_IDENTITY_X86A64,
    PACKAGE_IDENTITY_NEUTRAL,
};

struct package_identity
{
    WCHAR *name, *publisher, *resource_id;
    PACKAGE_VERSION version;
    enum package_identity_architecture architecture;
    BOOL resource_package;
};

static void clear_package_identity(struct package_identity *identity)
{
    free(identity->name);
    free(identity->publisher);
    free(identity->resource_id);
    *identity = (struct package_identity){0};
}

static BOOL parse_package_version(const WCHAR *text, PACKAGE_VERSION *version)
{
    UINT64 result = 0;
    unsigned int i, value;

    for (i = 0; i < 4; ++i)
    {
        if (*text < '0' || *text > '9') return FALSE;
        if (*text == '0' && text[1] >= '0' && text[1] <= '9') return FALSE;
        value = 0;
        do
        {
            value = value * 10 + *text++ - '0';
            if (value > UINT16_MAX) return FALSE;
        } while (*text >= '0' && *text <= '9');
        result = (result << 16) | value;
        if (i != 3 && *text++ != '.') return FALSE;
    }
    if (*text) return FALSE;
    version->Version = result;
    return TRUE;
}

static HRESULT check_package_identity(IXmlReader *reader, struct package_identity *identity)
{
    static const WCHAR *const architectures[] = {L"x86", L"x64", L"arm", L"arm64", L"x86a64", L"neutral"};
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    struct xml_attribute attrs[] = {{L"Name"}, {L"Publisher"}, {L"Version"},
                                    {.name = L"ProcessorArchitecture", .optional = TRUE},
                                    {.name = L"ResourceId", .optional = TRUE}};
    PACKAGE_VERSION version;
    const WCHAR *architecture;
    DWORD publisher_size;
    unsigned int i;
    HRESULT hr;

    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)))
    {
        architecture = attrs[3].value ? attrs[3].value : L"neutral";
        for (i = 0; architecture && i < ARRAY_SIZE(architectures); ++i)
            if (!wcscmp(architecture, architectures[i])) break;

        if (!wine_package_valid_string(attrs[0].value, PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH) ||
            wcslen(attrs[1].value) > PACKAGE_PUBLISHER_MAX_LENGTH ||
            !parse_package_version(attrs[2].value, &version) ||
            i == ARRAY_SIZE(architectures) ||
            (attrs[4].value && !wine_package_valid_string(attrs[4].value, 1, PACKAGE_RESOURCEID_MAX_LENGTH)))
            hr = invalid;
        else if (!CertStrToNameW(X509_ASN_ENCODING, attrs[1].value, CERT_X500_NAME_STR, NULL, NULL,
                               &publisher_size, NULL))
            hr = GetLastError() == ERROR_OUTOFMEMORY ? E_OUTOFMEMORY : invalid;
    }
    if (SUCCEEDED(hr)) hr = close_leaf(reader, invalid);
    if (SUCCEEDED(hr) && identity)
    {
        identity->name = attrs[0].value;
        identity->publisher = attrs[1].value;
        identity->version = version;
        identity->architecture = i;
        identity->resource_id = attrs[4].value;
        attrs[0].value = attrs[1].value = attrs[4].value = NULL;
    }
    free_attributes(attrs, ARRAY_SIZE(attrs));
    return hr;
}

static const WCHAR package_manifest_ns[] = L"http://schemas.microsoft.com/appx/manifest/foundation/windows10";
static const WCHAR package_manifest_2010_ns[] = L"http://schemas.microsoft.com/appx/2010/manifest";
static const WCHAR package_manifest_2013_ns[] = L"http://schemas.microsoft.com/appx/2013/manifest";

static HRESULT check_required_group(IXmlReader *reader, const WCHAR *const *required, unsigned int count)
{
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    unsigned int seen = 0, depth = 1, i;
    XmlNodeType node;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(reader)) return invalid;
    while ((hr = next_node(reader, &node, invalid)) == S_OK)
    {
        if (node == XmlNodeType_EndElement)
        {
            if (!--depth) return seen == (1u << count) - 1 ? S_OK : invalid;
            continue;
        }
        if (depth == 1)
        {
            if (node != XmlNodeType_Element) return invalid;
            for (i = 0; i < count; ++i)
                if (element_is(reader, package_manifest_ns, required[i])) seen |= 1u << i;
        }
        if (node == XmlNodeType_Element && !IXmlReader_IsEmptyElement(reader)) ++depth;
    }
    return FAILED(hr) ? hr : invalid;
}

static BOOL xml_space(WCHAR ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static HRESULT read_boolean_leaf(IXmlReader *reader, BOOL *value)
{
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    WCHAR text[6] = {0};
    BOOL trailing = FALSE;
    const WCHAR *part;
    UINT length, i, count = 0;
    XmlNodeType node;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(reader)) return invalid;
    while ((hr = IXmlReader_Read(reader, &node)) == S_OK)
    {
        if (node == XmlNodeType_EndElement)
        {
            if (!count) return invalid;
            if (!wcscmp(text, L"true") || !wcscmp(text, L"1")) *value = TRUE;
            else if (!wcscmp(text, L"false") || !wcscmp(text, L"0")) *value = FALSE;
            else return invalid;
            return S_OK;
        }
        if (node == XmlNodeType_Comment || node == XmlNodeType_ProcessingInstruction) continue;
        if (node != XmlNodeType_Text && node != XmlNodeType_CDATA && node != XmlNodeType_Whitespace)
            return invalid;
        if (FAILED(hr = IXmlReader_GetValue(reader, &part, &length))) return hr;
        for (i = 0; i < length; ++i)
        {
            if (xml_space(part[i]))
            {
                if (count) trailing = TRUE;
                continue;
            }
            if (trailing || count == ARRAY_SIZE(text) - 1) return invalid;
            text[count++] = part[i];
        }
    }
    return FAILED(hr) && hr != E_OUTOFMEMORY ? invalid : hr == S_FALSE ? invalid : hr;
}

static HRESULT read_child_properties_role(IXmlReader *reader, const WCHAR *role_ns,
                                          BOOL *resource_package)
{
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    unsigned int depth = 1;
    BOOL seen = FALSE, value = FALSE;
    XmlNodeType node;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(reader)) return S_OK;
    while ((hr = next_node(reader, &node, invalid)) == S_OK)
    {
        if (node == XmlNodeType_EndElement)
        {
            if (!--depth) return S_OK;
            continue;
        }
        if (depth == 1 && node == XmlNodeType_Element &&
            element_is(reader, role_ns, L"ResourcePackage"))
        {
            if (seen || FAILED(hr = read_attributes(reader, NULL, 0, invalid)) ||
                FAILED(hr = read_boolean_leaf(reader, &value))) return FAILED(hr) ? hr : invalid;
            seen = TRUE;
            *resource_package = value;
            continue;
        }
        if (node == XmlNodeType_Element && !IXmlReader_IsEmptyElement(reader)) ++depth;
    }
    return FAILED(hr) ? hr : invalid;
}

static HRESULT read_child_identity(IXmlReader *reader, struct package_identity *identity)
{
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    BOOL identity_seen = FALSE, properties_seen = FALSE;
    unsigned int depth = 1;
    XmlNodeType node;
    HRESULT hr;

    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, package_manifest_ns, L"Package") ||
        IXmlReader_IsEmptyElement(reader)) return invalid;
    while ((hr = next_node(reader, &node, invalid)) == S_OK)
    {
        if (node == XmlNodeType_EndElement)
        {
            if (!--depth) break;
            continue;
        }
        if (depth == 1 && node == XmlNodeType_Element)
        {
            if (element_is(reader, package_manifest_ns, L"Identity"))
            {
                if (identity_seen) return invalid;
                identity_seen = TRUE;
                if (FAILED(hr = check_package_identity(reader, identity))) return hr;
                continue;
            }
            if (element_is(reader, package_manifest_ns, L"Properties"))
            {
                if (properties_seen) return invalid;
                properties_seen = TRUE;
                if (FAILED(hr = read_child_properties_role(reader, package_manifest_ns,
                                                           &identity->resource_package))) return hr;
                continue;
            }
        }
        if (node == XmlNodeType_Element && !IXmlReader_IsEmptyElement(reader)) ++depth;
    }
    if (FAILED(hr)) return hr;
    if (hr != S_OK || !identity_seen || !element_is(reader, package_manifest_ns, L"Package")) return invalid;
    hr = next_node(reader, &node, invalid);
    if (FAILED(hr)) return hr;
    return hr == S_FALSE ? S_OK : invalid;
}

static HRESULT read_child_role(IXmlReader *reader, BOOL *resource_package)
{
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    const WCHAR *name, *ns, *package_ns, *role_ns;
    BOOL properties_seen = FALSE;
    unsigned int depth = 1;
    XmlNodeType node;
    HRESULT hr;

    if ((hr = next_node(reader, &node, invalid)) != S_OK) return hr == S_FALSE ? S_FALSE : hr;
    if (node != XmlNodeType_Element || IXmlReader_IsEmptyElement(reader) ||
        FAILED(IXmlReader_GetLocalName(reader, &name, NULL)) || wcscmp(name, L"Package") ||
        FAILED(IXmlReader_GetNamespaceUri(reader, &ns, NULL))) return S_FALSE;
    if (!wcscmp(ns, package_manifest_ns)) package_ns = role_ns = package_manifest_ns;
    else if (!wcscmp(ns, package_manifest_2010_ns))
    {
        package_ns = package_manifest_2010_ns;
        role_ns = package_manifest_2013_ns;
    }
    else return S_FALSE;

    while ((hr = next_node(reader, &node, invalid)) == S_OK)
    {
        if (node == XmlNodeType_EndElement)
        {
            if (!--depth) return S_OK;
            continue;
        }
        if (depth == 1 && node == XmlNodeType_Element && element_is(reader, package_ns, L"Properties"))
        {
            if (properties_seen) return invalid;
            properties_seen = TRUE;
            if (FAILED(hr = read_child_properties_role(reader, role_ns, resource_package))) return hr;
            continue;
        }
        if (node == XmlNodeType_Element && !IXmlReader_IsEmptyElement(reader)) ++depth;
    }
    return FAILED(hr) ? hr : invalid;
}

static HRESULT check_child_role(const struct appx_archive *child,
                                const struct appx_opc_member *parts, void *context)
{
    const struct child_binding_context *binding = context;
    APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE type;
    BOOL resource_package = FALSE;
    BYTE *xml = NULL;
    SIZE_T length;
    IXmlReader *reader;
    HRESULT hr;

    (void)parts;
    if (FAILED(hr = appx_archive_read_package_part(child, PART_MANIFEST, binding->limit,
                                                   &xml, &length, NULL))) goto done;
    if (FAILED(hr = create_reader(xml, length, &reader))) goto done;
    hr = read_child_role(reader, &resource_package);
    IXmlReader_Release(reader);
    if (hr == S_FALSE)
    {
        hr = S_OK;
        goto done;
    }
    if (FAILED(hr)) goto done;

    type = resource_package ? APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_RESOURCE
                            : APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_APPLICATION;
    if (type != binding->package->type) hr = APPX_E_INVALID_MANIFEST;

done:
    free(xml);
    return hr;
}

static BOOL valid_phone_identity_guid(const WCHAR *value)
{
    WCHAR braced[39] = {L'{'};
    GUID guid;

    if (wcslen(value) != 36) return FALSE;
    memcpy(braced + 1, value, 36 * sizeof(WCHAR));
    braced[37] = L'}';
    return SUCCEEDED(IIDFromString(braced, &guid));
}

static HRESULT check_phone_identity(IXmlReader *reader)
{
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    struct xml_attribute attrs[] = {{L"PhoneProductId"}, {L"PhonePublisherId"}};
    HRESULT hr;

    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)) &&
        (!valid_phone_identity_guid(attrs[0].value) || !valid_phone_identity_guid(attrs[1].value))) hr = invalid;
    free_attributes(attrs, ARRAY_SIZE(attrs));
    return FAILED(hr) ? hr : close_leaf(reader, invalid);
}

static HRESULT check_package_manifest(IXmlReader *reader)
{
    enum {IDENTITY, PROPERTIES, DEPENDENCIES, PHONE_IDENTITY};
    static const WCHAR phone_ns[] = L"http://schemas.microsoft.com/appx/2014/phone/manifest";
    static const WCHAR *const sections[] =
    {
        [IDENTITY] = L"Identity",
        [PROPERTIES] = L"Properties",
        [DEPENDENCIES] = L"Dependencies",
        [PHONE_IDENTITY] = L"PhoneIdentity",
        L"Resources", L"Applications", L"Capabilities", L"Extensions",
    };
    static const WCHAR *const required_properties[] = {L"DisplayName", L"PublisherDisplayName", L"Logo"};
    static const WCHAR *const required_dependencies[] = {L"TargetDeviceFamily"};
    static const unsigned int required = (1u << IDENTITY) | (1u << PROPERTIES) | (1u << DEPENDENCIES);
    static const HRESULT invalid = APPX_E_INVALID_MANIFEST;
    unsigned int section, seen = 0, depth = 1;
    XmlNodeType node;
    HRESULT hr;

    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, package_manifest_ns, L"Package") ||
        IXmlReader_IsEmptyElement(reader)) return invalid;

    /* Count completed XML element events. The XML reader can still be on
     * the closing element before removing it from its own depth count. */
    while ((hr = next_node(reader, &node, invalid)) == S_OK)
    {
        if (node == XmlNodeType_EndElement)
        {
            if (!--depth) break;
            continue;
        }
        if (depth == 1)
        {
            if (node != XmlNodeType_Element) return invalid;
            for (section = 0; section < ARRAY_SIZE(sections); ++section)
                if (element_is(reader, section == PHONE_IDENTITY ? phone_ns : package_manifest_ns, sections[section])) break;
            if (section == ARRAY_SIZE(sections)) return E_NOTIMPL;
            if (seen & (1u << section)) return invalid;
            seen |= 1u << section;
            switch (section)
            {
            case IDENTITY:
                if (FAILED(hr = check_package_identity(reader, NULL))) return hr;
                continue;
            case PHONE_IDENTITY:
                if (FAILED(hr = check_phone_identity(reader))) return hr;
                continue;
            case PROPERTIES:
                if (FAILED(hr = check_required_group(reader, required_properties, ARRAY_SIZE(required_properties))))
                    return hr;
                continue;
            case DEPENDENCIES:
                if (FAILED(hr = check_required_group(reader, required_dependencies, ARRAY_SIZE(required_dependencies))))
                    return hr;
                continue;
            }

        }
        if (node == XmlNodeType_Element && !IXmlReader_IsEmptyElement(reader)) ++depth;
    }
    if (FAILED(hr)) return hr;
    if (hr != S_OK || (seen & required) != required || !element_is(reader, package_manifest_ns, L"Package")) return invalid;
    hr = next_node(reader, &node, invalid);
    if (FAILED(hr)) return hr;
    return hr == S_FALSE ? S_OK : invalid;
}

static HRESULT read_package_footprint(const struct appx_archive *archive, struct appx_opc_member *parts,
                                      struct appx_opc_member *part, UINT limit, struct appx_file_data *out)
{
    struct appx_member_span span;
    BYTE *data;
    SIZE_T size;
    HRESULT hr;

    if (FAILED(hr = appx_archive_get_member_span(archive, part - parts, &span)) ||
        FAILED(hr = appx_archive_read_package_part(archive, part->role, limit, &data, &size, NULL))) return hr;
    *out = (struct appx_file_data){part_role(part->role, FALSE)->name, part->media_type, data, size, span.method};
    part->media_type = NULL;
    return S_OK;
}

static HRESULT signature_decode_error(HRESULT fallback)
{
    HRESULT hr = HRESULT_FROM_WIN32(GetLastError());

    return FAILED(hr) ? hr : fallback;
}

static HRESULT check_signature_format(const struct appx_file_data *signature)
{
    static const BYTE p7x_header[] = {'P', 'K', 'C', 'X'};
    const HRESULT bad_format = HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    DWORD type, type_size = sizeof(type);
    HCRYPTMSG message;
    HRESULT hr;

    if (signature->size <= sizeof(p7x_header) || memcmp(signature->data, p7x_header, sizeof(p7x_header)))
        return bad_format;
    /* The first detached update decodes the CMS envelope. A second update
     * would finalize the message and set up the signers' digest providers. */
    SetLastError(ERROR_SUCCESS);
    if (!(message = CryptMsgOpenToDecode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, CMSG_DETACHED_FLAG,
                                         0, 0, NULL, NULL))) return signature_decode_error(E_OUTOFMEMORY);

    SetLastError(ERROR_SUCCESS);
    if (!CryptMsgUpdate(message, signature->data + sizeof(p7x_header), signature->size - sizeof(p7x_header), TRUE))
        hr = signature_decode_error(E_OUTOFMEMORY);
    else
    {
        SetLastError(ERROR_SUCCESS);
        if (!CryptMsgGetParam(message, CMSG_TYPE_PARAM, 0, &type, &type_size))
            hr = signature_decode_error(E_FAIL);
        else
            hr = type == CMSG_SIGNED ? S_OK : bad_format;
    }
    CryptMsgClose(message);
    return hr;
}

static HRESULT read_signature_footprint(const struct appx_archive *archive, struct appx_opc_member *parts,
                                        UINT limit, struct appx_file_data *signature)
{
    struct appx_opc_member *part = find_part(parts, archive->count, part_role(PART_SIGNATURE, FALSE)->name);
    HRESULT hr;

    if (!part) return S_OK;
    if (FAILED(hr = read_package_footprint(archive, parts, part, limit, signature))) return hr;
    return check_signature_format(signature);
}

static HRESULT check_child_signature(const struct appx_archive *archive, struct appx_opc_member *parts,
                                     UINT limit)
{
    struct appx_file_data signature = {0};
    BYTE *data;
    SIZE_T size;
    HRESULT hr;

    if (!find_part(parts, archive->count, part_role(PART_SIGNATURE, FALSE)->name)) return S_OK;
    if (FAILED(hr = appx_archive_read_package_part(archive, PART_SIGNATURE, limit, &data, &size, NULL))) return hr;
    signature.data = data;
    signature.size = size;
    hr = check_signature_format(&signature);
    free(data);
    return hr;
}

static HRESULT check_code_integrity_footprint(const struct appx_archive *archive,
                                              struct appx_opc_member *parts, UINT limit)
{
    BYTE *data;
    SIZE_T size;
    HRESULT hr;

    if (!find_part(parts, archive->count, part_role(PART_CODE_INTEGRITY, FALSE)->name)) return S_OK;
    if (FAILED(hr = appx_archive_read_package_part(archive, PART_CODE_INTEGRITY, limit, &data, &size, NULL))) return hr;
    free(data);
    return S_OK;
}

void appx_package_view_clear(struct appx_package_view *view)
{
    free(view->manifest.media_type);
    free((void *)view->manifest.data);
    free(view->signature.media_type);
    free((void *)view->signature.data);
    free_inventory(view->parts, view->part_count);
}

HRESULT appx_archive_get_package_footprints(const struct appx_archive *archive, UINT limit,
                                            struct appx_package_view *out)
{
    struct appx_opc_member *parts, *part;
    struct appx_package_view view = {0};
    IXmlReader *reader;
    BYTE *code_integrity;
    SIZE_T size;
    HRESULT hr;

    if (FAILED(hr = check_package_parts(archive, limit, OPC_STANDALONE_PACKAGE, &parts))) return hr;
    part = find_part(parts, archive->count, part_role(PART_MANIFEST, FALSE)->name);
    if (SUCCEEDED(hr = read_package_footprint(archive, parts, part, limit, &view.manifest)) &&
        SUCCEEDED(hr = create_reader(view.manifest.data, view.manifest.size, &reader)))
    {
        hr = check_package_manifest(reader);
        IXmlReader_Release(reader);
    }
    if (SUCCEEDED(hr)) hr = read_signature_footprint(archive, parts, limit, &view.signature);
    if (SUCCEEDED(hr) && find_part(parts, archive->count, part_role(PART_CODE_INTEGRITY, FALSE)->name))
    {
        if (SUCCEEDED(hr = appx_archive_read_package_part(archive, PART_CODE_INTEGRITY, limit,
                                                         &code_integrity, &size, NULL)))
        {
            view.has_code_integrity = TRUE;
            free(code_integrity);
        }
    }
    if (FAILED(hr))
    {
        free_inventory(parts, archive->count);
        appx_package_view_clear(&view);
    }
    else
    {
        view.parts = parts;
        view.part_count = archive->count;
        *out = view;
    }
    return hr;
}

static BOOL package_architecture_matches(enum package_identity_architecture child,
                                         APPX_PACKAGE_ARCHITECTURE outer)
{
    switch (child)
    {
    case PACKAGE_IDENTITY_X86: return outer == APPX_PACKAGE_ARCHITECTURE_X86;
    case PACKAGE_IDENTITY_X64: return outer == APPX_PACKAGE_ARCHITECTURE_X64;
    case PACKAGE_IDENTITY_ARM: return outer == APPX_PACKAGE_ARCHITECTURE_ARM;
    case PACKAGE_IDENTITY_ARM64: return outer == APPX_PACKAGE_ARCHITECTURE_ARM64;
    case PACKAGE_IDENTITY_NEUTRAL: return outer == APPX_PACKAGE_ARCHITECTURE_NEUTRAL;
    case PACKAGE_IDENTITY_X86A64: return FALSE;
    }
    return FALSE;
}

static HRESULT bind_child_identity(const struct appx_archive *child,
                                   const struct child_binding_context *binding)
{
    const struct bundle_manifest *manifest = binding->manifest;
    const struct bundle_package *package = binding->package;
    const WCHAR *child_resource, *outer_resource;
    struct package_identity identity = {0};
    APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE type;
    BYTE *xml = NULL;
    SIZE_T length;
    IXmlReader *reader;
    HRESULT hr;

    if (FAILED(hr = appx_archive_read_package_part(child, PART_MANIFEST, binding->limit,
                                                   &xml, &length, NULL))) goto done;
    if (FAILED(hr = create_reader(xml, length, &reader))) goto done;
    hr = read_child_identity(reader, &identity);
    IXmlReader_Release(reader);
    if (FAILED(hr)) goto done;

    child_resource = identity.resource_id ? identity.resource_id : L"";
    outer_resource = package->resource_id ? package->resource_id : L"";
    type = identity.resource_package ? APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_RESOURCE
                                     : APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_APPLICATION;
    if (wcscmp(identity.name, manifest->name) || wcscmp(identity.publisher, manifest->publisher) ||
        identity.version.Version != package->version.Version ||
        !package_architecture_matches(identity.architecture, package->architecture) ||
        wcscmp(child_resource, outer_resource) || type != package->type)
        hr = APPX_E_INVALID_PACKAGING_LAYOUT;

done:
    clear_package_identity(&identity);
    free(xml);
    return hr;
}

HRESULT appx_archive_bind_bundle_identities(const struct appx_archive *archive,
                                            IAppxBundleManifestReader *reader, UINT limit)
{
    const struct bundle_manifest *manifest;
    ULONG i;

    if (!archive || !reader) return E_INVALIDARG;
    manifest = CONTAINING_RECORD(reader, struct bundle_manifest, IAppxBundleManifestReader_iface);
    for (i = 0; i < manifest->package_count; ++i)
    {
        const struct bundle_package *package = manifest->packages + i;
        struct child_binding_context context = {manifest, package, limit};
        struct appx_archive_range range = {package->offset, package->size};
        struct appx_archive child;
        HRESULT hr;

        if (FAILED(hr = appx_archive_open_child(archive, package->filename, &range, &child))) return hr;
        hr = bind_child_identity(&child, &context);
        appx_archive_close(&child);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

static HRESULT visit_child_parts(const struct appx_archive *parent, const WCHAR *name,
                                 const struct appx_archive_range *range, UINT limit,
                                 appx_child_parts_callback callback, void *context)
{
    struct appx_opc_member *parts;
    struct appx_archive child;
    HRESULT hr;

    if (FAILED(hr = appx_archive_open_child(parent, name, range, &child))) return hr;
    if (SUCCEEDED(hr = check_package_parts(&child, limit, OPC_CHILD_PACKAGE, &parts)))
    {
        if (SUCCEEDED(hr = check_child_signature(&child, parts, limit)) &&
            SUCCEEDED(hr = check_code_integrity_footprint(&child, parts, limit)) && callback)
            hr = callback(&child, parts, context);
        free_inventory(parts, child.count);
    }
    appx_archive_close(&child);
    return hr;
}

HRESULT appx_archive_visit_child_parts(const struct appx_archive *parent, const WCHAR *name,
                                       const struct appx_archive_range *range, UINT limit,
                                       appx_child_parts_callback callback, void *context)
{
    if (!callback) return E_INVALIDARG;
    return visit_child_parts(parent, name, range, limit, callback, context);
}

static HRESULT describe_footprints(const struct appx_archive *archive, struct appx_opc_member *parts,
                                   const struct bundle_manifest *manifest, const struct outer_block_map *map,
                                   enum appx_compression manifest_method, struct appx_bundle_view *view)
{
    struct appx_opc_member *manifest_part, *map_part;
    struct appx_member_span span;
    HRESULT hr;

    manifest_part = find_part(parts, archive->count, part_role(PART_MANIFEST, TRUE)->name);
    map_part = find_part(parts, archive->count, part_role(PART_BLOCK_MAP, TRUE)->name);
    if (FAILED(hr = appx_archive_get_member_span(archive, map_part - parts, &span))) return hr;
    view->manifest_file = (struct appx_file_data)
    {
        map->name, manifest_part->media_type, manifest->xml, manifest->xml_size, manifest_method,
    };
    view->block_map_file = (struct appx_file_data)
    {
        part_role(PART_BLOCK_MAP, TRUE)->name, map_part->media_type, map->xml, map->xml_size, span.method,
    };
    manifest_part->media_type = map_part->media_type = NULL;
    return S_OK;
}

void appx_bundle_view_clear(struct appx_bundle_view *view)
{
    ULONG i;

    for (i = 0; i < view->payload_count; ++i) free(view->payloads[i].media_type);
    free(view->payloads);
    free(view->manifest_file.media_type);
    free(view->block_map_file.media_type);
    free(view->signature_file.media_type);
    free((void *)view->signature_file.data);
    if (view->manifest) IAppxBundleManifestReader_Release(view->manifest);
    if (view->block_map) IAppxBlockMapReader_Release(view->block_map);
}

static HRESULT validate_bundle(const struct appx_archive *archive, UINT limit,
                               IAppxBundleManifestReader **manifest, IAppxBlockMapReader **block_map,
                               struct appx_bundle_view *public_view)
{
    struct outer_block_map verified = {0};
    struct block_stream blocks = {.map = block_map ? &verified : NULL};
    struct appx_bundle_view view = {0};
    BYTE *types = NULL, *map = NULL, *xml = NULL;
    SIZE_T types_length, map_length;
    IAppxBundleManifestReader *snapshot;
    struct appx_opc_member *parts, *manifest_part;
    struct bundle_manifest *bundle;
    IXmlReader *reader;
    IStream *stream;
    HRESULT hr;

    *manifest = NULL;
    if (block_map) *block_map = NULL;
    if (FAILED(hr = capture_inventory(archive, OPC_BUNDLE, &parts))) return hr;
    if (FAILED(hr = appx_archive_read_bundle_part(archive, APPX_BUNDLE_CONTENT_TYPES, limit, &types, &types_length)) ||
        FAILED(hr = appx_archive_read_bundle_part(archive, APPX_BUNDLE_BLOCK_MAP, limit, &map, &map_length)))
        goto done;

    manifest_part = find_part(parts, archive->count, part_role(PART_MANIFEST, TRUE)->name);
    if (FAILED(hr = appx_archive_get_member_span(archive, manifest_part - parts, &blocks.span))) goto done;
    if (!blocks.span.size || blocks.span.size > limit)
    {
        hr = APPX_E_INVALID_PACKAGING_LAYOUT;
        goto done;
    }

    /* Preserve the archive error and its precedence over block map errors for STORE. */
    if (blocks.span.method == APPX_COMPRESSION_STORE &&
        crc32(0, blocks.span.data, blocks.span.size) != blocks.span.crc)
    {
        hr = APPX_E_INVALID_PACKAGING_LAYOUT;
        goto done;
    }

    if (!(xml = malloc(blocks.span.size)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    blocks.output = xml;
    if (FAILED(hr = create_reader(map, map_length, &reader))) goto done;
    hr = check_block_map(reader, &blocks);
    IXmlReader_Release(reader);
    if (FAILED(hr)) goto done;

    if (!(stream = SHCreateMemStream(xml, blocks.span.size)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    hr = bundle_manifest_create(stream, &snapshot);
    IStream_Release(stream);
    if (FAILED(hr)) goto done;

    bundle = CONTAINING_RECORD(snapshot, struct bundle_manifest, IAppxBundleManifestReader_iface);
    hr = check_bundle_parts(archive, parts, bundle, types, types_length, limit, TRUE, public_view ? &view : NULL);
    if (SUCCEEDED(hr) && public_view &&
        SUCCEEDED(hr = read_signature_footprint(archive, parts, limit, &view.signature_file)))
        hr = check_code_integrity_footprint(archive, parts, limit);
    if (SUCCEEDED(hr) && block_map)
    {
        verified.xml = map;
        verified.xml_size = map_length;
        if (public_view) hr = describe_footprints(archive, parts, bundle, &verified, blocks.span.method, &view);
        if (SUCCEEDED(hr))
        {
            hr = appx_outer_block_map_create(&verified, block_map);
            if (SUCCEEDED(hr)) map = NULL;
        }
    }
    if (FAILED(hr)) IAppxBundleManifestReader_Release(snapshot);
    else
    {
        *manifest = snapshot;
        if (public_view)
        {
            view.manifest = snapshot;
            view.block_map = *block_map;
            *public_view = view;
            view = (struct appx_bundle_view){0};
        }
    }

done:
    appx_bundle_view_clear(&view);
    free(verified.blocks);
    free(verified.name);
    free_inventory(parts, archive->count);
    free(xml);
    free(map);
    free(types);
    return hr;
}

HRESULT appx_archive_validate_public_bundle(const struct appx_archive *archive, UINT limit,
                                            struct appx_bundle_view *view)
{
    IAppxBundleManifestReader *manifest;
    IAppxBlockMapReader *block_map;

    *view = (struct appx_bundle_view){0};
    return validate_bundle(archive, limit, &manifest, &block_map, view);
}

HRESULT appx_archive_validate_bundle_with_map(const struct appx_archive *archive, UINT limit,
                                              IAppxBundleManifestReader **manifest,
                                              IAppxBlockMapReader **block_map)
{
    return validate_bundle(archive, limit, manifest, block_map, NULL);
}

HRESULT appx_archive_validate_bundle(const struct appx_archive *archive, UINT limit,
                                     IAppxBundleManifestReader **manifest)
{
    return appx_archive_validate_bundle_with_map(archive, limit, manifest, NULL);
}
