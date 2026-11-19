/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include "bcrypt.h"
#include "shlwapi.h"
#include "wincrypt.h"
#include "xmllite.h"
#include "archive_private.h"

#define APPX_BLOCK_SIZE 65536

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
        if (!attrs[i].value) return invalid;
    return S_OK;
}

static void free_attributes(struct xml_attribute *attrs, unsigned int count)
{
    while (count) free(attrs[--count].value);
}

static HRESULT content_types_valid(IXmlReader *reader)
{
    static const HRESULT invalid = APPX_E_INVALID_PACKAGING_LAYOUT;
    static const WCHAR ns[] = L"http://schemas.openxmlformats.org/package/2006/content-types";
    static const WCHAR *const expected_parts[] = {L"/AppxMetadata/AppxBundleManifest.xml", L"/AppxBlockMap.xml"};
    static const WCHAR *const expected_types[] =
    {
        L"application/vnd.ms-appx.bundlemanifest+xml", L"application/vnd.ms-appx.blockmap+xml"
    };
    BOOL found[ARRAY_SIZE(expected_parts)] = {0};
    BOOL matching[ARRAY_SIZE(expected_parts)] = {0};
    BOOL xml_default_seen = FALSE, xml_default[ARRAY_SIZE(expected_parts)] = {0};
    XmlNodeType node;
    HRESULT hr;
    unsigned int i;

    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, ns, L"Types") || IXmlReader_IsEmptyElement(reader))
        return invalid;
    if (FAILED(hr = read_attributes(reader, NULL, 0, invalid))) return hr;

    while ((hr = next_node(reader, &node, invalid)) == S_OK && node == XmlNodeType_Element)
    {
        BOOL override = element_is(reader, ns, L"Override");
        struct xml_attribute attrs[] = {{override ? L"PartName" : L"Extension"}, {L"ContentType"}};

        if (!override && !element_is(reader, ns, L"Default")) return invalid;
        if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)))
        {
            if (override)
            {
                for (i = 0; i < ARRAY_SIZE(expected_parts); ++i)
                {
                    if (wcscmp(attrs[0].value, expected_parts[i])) continue;
                    if (found[i]) hr = invalid;
                    found[i] = TRUE;
                    matching[i] = !wcsicmp(attrs[1].value, expected_types[i]);
                    break;
                }
            }
            else if (!wcsicmp(attrs[0].value, L"xml"))
            {
                if (xml_default_seen) hr = invalid;
                xml_default_seen = TRUE;
                for (i = 0; i < ARRAY_SIZE(expected_parts); ++i)
                    xml_default[i] = !wcsicmp(attrs[1].value, expected_types[i]);
            }
            if (SUCCEEDED(hr)) hr = close_leaf(reader, invalid);
        }
        free_attributes(attrs, ARRAY_SIZE(attrs));
        if (FAILED(hr)) return hr;
    }
    if (hr != S_OK || node != XmlNodeType_EndElement || !element_is(reader, ns, L"Types"))
        return FAILED(hr) ? hr : invalid;
    for (i = 0; i < ARRAY_SIZE(expected_parts); ++i)
        if (!(found[i] ? matching[i] : xml_default[i])) return invalid;
    hr = next_node(reader, &node, invalid);
    return hr == S_FALSE ? S_OK : FAILED(hr) ? hr : invalid;
}

static BOOL parse_uint(const WCHAR *text, UINT *number)
{
    UINT value = 0;

    if (!*text) return FALSE;
    for (; *text; ++text)
    {
        if (*text < '0' || *text > '9' || value > (UINT_MAX - (*text - '0')) / 10) return FALSE;
        value = value * 10 + (*text - '0');
    }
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

static HRESULT check_block(IXmlReader *reader, BCRYPT_ALG_HANDLE alg, const BYTE *data, UINT size)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct xml_attribute attrs[] = {{L"Hash"}};
    BYTE digest[32], expected[sizeof(digest)];
    HRESULT hr;

    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)))
    {
        if (!decode_hash(attrs[0].value, expected)) hr = invalid;
        else if (SUCCEEDED(hr = close_leaf(reader, invalid)))
        {
            if (BCryptHash(alg, NULL, 0, (BYTE *)data, size, digest, sizeof(digest)))
                hr = E_FAIL;
            else if (memcmp(digest, expected, sizeof(digest)))
                hr = APPX_E_BLOCK_HASH_INVALID;
        }
    }
    free_attributes(attrs, ARRAY_SIZE(attrs));
    return hr;
}

static HRESULT check_manifest_file(IXmlReader *reader, BCRYPT_ALG_HANDLE alg, const WCHAR *ns,
                                   const BYTE *data, UINT length)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    struct xml_attribute attrs[] = {{L"Name"}, {L"Size"}, {L"LfhSize"}};
    XmlNodeType node;
    UINT size, lfh_size, pos = 0;
    HRESULT hr;

    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)))
    {
        if (wcscmp(attrs[0].value, L"AppxMetadata\\AppxBundleManifest.xml") ||
            !parse_uint(attrs[1].value, &size) || size != length ||
            !parse_uint(attrs[2].value, &lfh_size) || lfh_size < 30 || lfh_size > 65536 ||
            IXmlReader_IsEmptyElement(reader))
            hr = invalid;
    }
    free_attributes(attrs, ARRAY_SIZE(attrs));
    if (FAILED(hr)) return hr;

    /* The current ZIP backend proves the payload range, but does not expose
     * the local header start. LfhSize is checked as a declaration only. */
    while ((hr = next_node(reader, &node, invalid)) == S_OK && node == XmlNodeType_Element)
    {
        UINT block_size = min(length - pos, APPX_BLOCK_SIZE);

        if (!block_size || !element_is(reader, ns, L"Block")) return invalid;
        if (FAILED(hr = check_block(reader, alg, data + pos, block_size))) return hr;
        pos += block_size;
    }
    if (FAILED(hr)) return hr;
    return hr == S_OK && node == XmlNodeType_EndElement && element_is(reader, ns, L"File") &&
           pos == length ? S_OK : invalid;
}

static HRESULT check_block_map(IXmlReader *reader, const BYTE *data, UINT length)
{
    static const HRESULT invalid = APPX_E_INVALID_BLOCKMAP;
    static const WCHAR ns[] = L"http://schemas.microsoft.com/appx/2010/blockmap";
    struct xml_attribute attrs[] = {{L"HashMethod"}};
    BCRYPT_ALG_HANDLE alg;
    XmlNodeType node;
    HRESULT hr;

    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, ns, L"BlockMap") || IXmlReader_IsEmptyElement(reader))
        return invalid;
    if (SUCCEEDED(hr = read_attributes(reader, attrs, ARRAY_SIZE(attrs), invalid)) &&
        wcscmp(attrs[0].value, L"http://www.w3.org/2001/04/xmlenc#sha256")) hr = invalid;
    free_attributes(attrs, ARRAY_SIZE(attrs));
    if (FAILED(hr)) return hr;
    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_Element || !element_is(reader, ns, L"File")) return invalid;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)) return E_FAIL;
    hr = check_manifest_file(reader, alg, ns, data, length);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (FAILED(hr)) return hr;
    if ((hr = next_node(reader, &node, invalid)) != S_OK) return FAILED(hr) ? hr : invalid;
    if (node != XmlNodeType_EndElement || !element_is(reader, ns, L"BlockMap")) return invalid;
    hr = next_node(reader, &node, invalid);
    return hr == S_FALSE ? S_OK : FAILED(hr) ? hr : invalid;
}

HRESULT appx_archive_validate_bundle_footprint(const struct appx_archive *archive, UINT limit,
                                               BYTE **manifest, SIZE_T *length)
{
    BYTE *types = NULL, *map = NULL, *xml = NULL;
    SIZE_T types_length, map_length, xml_length;
    IXmlReader *reader;
    HRESULT hr;

    *manifest = NULL;
    *length = 0;
    if (FAILED(hr = appx_archive_read_bundle_part(archive, APPX_BUNDLE_CONTENT_TYPES, limit, &types, &types_length)) ||
        FAILED(hr = appx_archive_read_bundle_part(archive, APPX_BUNDLE_BLOCK_MAP, limit, &map, &map_length)) ||
        FAILED(hr = appx_archive_read_bundle_part(archive, APPX_BUNDLE_MANIFEST, limit, &xml, &xml_length)))
        goto done;

    if (FAILED(hr = create_reader(types, types_length, &reader))) goto done;
    hr = content_types_valid(reader);
    IXmlReader_Release(reader);
    if (FAILED(hr)) goto done;

    if (FAILED(hr = create_reader(map, map_length, &reader))) goto done;
    hr = check_block_map(reader, xml, xml_length);
    IXmlReader_Release(reader);
    if (FAILED(hr)) goto done;

    *manifest = xml;
    *length = xml_length;
    xml = NULL;

done:
    free(xml);
    free(map);
    free(types);
    return hr;
}
