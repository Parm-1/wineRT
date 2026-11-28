/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "private.h"
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include "initguid.h"
#include "xmllite.h"
#include "wine/appmodel.h"
#include "wine/package_identity.h"

static const WCHAR bundle_namespace[] = L"http://schemas.microsoft.com/appx/2013/bundle";
static const WCHAR bundle_2018_namespace[] = L"http://schemas.microsoft.com/appx/2018/bundle";
static const WCHAR xmlns_namespace[] = L"http://www.w3.org/2000/xmlns/";

static HRESULT next_element(IXmlReader *reader, XmlNodeType *type)
{
    HRESULT hr;

    while ((hr = IXmlReader_Read(reader, type)) == S_OK)
    {
        switch (*type)
        {
            case XmlNodeType_Element:
            case XmlNodeType_EndElement:
                return S_OK;
            case XmlNodeType_XmlDeclaration:
            case XmlNodeType_ProcessingInstruction:
            case XmlNodeType_Whitespace:
            case XmlNodeType_Comment:
                break;
            default:
                return APPX_E_INVALID_MANIFEST;
        }
    }
    return FAILED(hr) && hr != E_OUTOFMEMORY ? APPX_E_INVALID_MANIFEST : hr;
}

static HRESULT element_name(IXmlReader *reader, const WCHAR **name)
{
    const WCHAR *ns;
    HRESULT hr;

    if (FAILED(hr = IXmlReader_GetNamespaceUri(reader, &ns, NULL))) return hr;
    if (wcscmp(ns, bundle_namespace)) return E_NOTIMPL;
    return IXmlReader_GetLocalName(reader, name, NULL);
}

static HRESULT read_attributes(IXmlReader *reader, const WCHAR *const *names, WCHAR **values, UINT count)
{
    const WCHAR *name, *ns, *value;
    HRESULT hr;
    UINT i;

    for (hr = IXmlReader_MoveToFirstAttribute(reader); hr == S_OK; hr = IXmlReader_MoveToNextAttribute(reader))
    {
        if (FAILED(hr = IXmlReader_GetNamespaceUri(reader, &ns, NULL))) return hr;
        if (!wcscmp(ns, xmlns_namespace)) continue;
        if (*ns) return E_NOTIMPL;
        if (FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))) return hr;
        for (i = 0; i < count; ++i)
            if (!wcscmp(name, names[i])) break;
        if (i == count) return E_NOTIMPL;
        if (values[i]) return APPX_E_INVALID_MANIFEST;
        if (FAILED(hr = IXmlReader_GetValue(reader, &value, NULL))) return hr;
        if (!(values[i] = wcsdup(value))) return E_OUTOFMEMORY;
    }
    if (FAILED(hr)) return hr;
    IXmlReader_MoveToElement(reader);
    return S_OK;
}

static void free_attributes(WCHAR **values, UINT count)
{
    while (count) free(values[--count]);
}

static HRESULT require_leaf(IXmlReader *reader)
{
    XmlNodeType type;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(reader)) return S_OK;
    if (FAILED(hr = next_element(reader, &type))) return hr;
    return hr == S_OK && type == XmlNodeType_EndElement ? S_OK : APPX_E_INVALID_MANIFEST;
}

/* XML integer fields use decimal syntax. Reject truncation and extent overflow. */
static BOOL read_decimal(const WCHAR **value, UINT64 max, UINT64 *result)
{
    const WCHAR *ptr = *value;
    UINT64 number = 0;

    if (!ptr || *ptr < '0' || *ptr > '9') return FALSE;
    do
    {
        unsigned int digit = *ptr++ - '0';

        if (number > max / 10 || (number == max / 10 && digit > max % 10)) return FALSE;
        number = number * 10 + digit;
    } while (*ptr >= '0' && *ptr <= '9');
    *value = ptr;
    *result = number;
    return TRUE;
}

static BOOL read_number(const WCHAR *value, UINT64 max, UINT64 *result)
{
    return read_decimal(&value, max, result) && !*value;
}

static BOOL read_version(const WCHAR *text, PACKAGE_VERSION *version)
{
    UINT64 value, result = 0;
    unsigned int i;

    for (i = 0; i < 4; ++i)
    {
        if (!read_decimal(&text, 0xffff, &value)) return FALSE;
        result = (result << 16) | value;
        if (i < 3 && *text++ != '.') return FALSE;
    }
    version->Version = result;
    return !*text;
}

static HRESULT read_identity(IXmlReader *reader, struct bundle_manifest *bundle)
{
    static const WCHAR *const names[] = {L"Name", L"Publisher", L"Version"};
    WCHAR *values[ARRAY_SIZE(names)] = {0};
    HRESULT hr;

    if (SUCCEEDED(hr = read_attributes(reader, names, values, ARRAY_SIZE(names))))
    {
        if (!values[0] || !wine_package_valid_name(values[0], PACKAGE_NAME_MIN_LENGTH, PACKAGE_NAME_MAX_LENGTH) ||
            !values[1] || !*values[1] || wcslen(values[1]) > 8192 || !read_version(values[2], &bundle->identity.version))
            hr = APPX_E_INVALID_MANIFEST;
        else if (SUCCEEDED(hr = require_leaf(reader)) &&
                 SUCCEEDED(hr = wine_package_publisher_id(values[1], bundle->publisher_id)))
        {
            bundle->name = values[0];
            bundle->publisher = values[1];
            values[0] = values[1] = NULL;
            bundle->identity.architecture = APPX_PACKAGE_ARCHITECTURE_NEUTRAL;
        }
    }
    free_attributes(values, ARRAY_SIZE(values));
    return hr;
}

static void *reserve_entry(void *array, size_t *capacity, size_t count, size_t size)
{
    size_t new_capacity;
    void *grown;

    if (count < *capacity) return array;
    new_capacity = *capacity ? *capacity * 2 : 8;
    if (!(grown = realloc(array, new_capacity * size))) return NULL;
    *capacity = new_capacity;
    return grown;
}

static HRESULT read_resource(IXmlReader *reader, struct bundle_package *package)
{
    static const WCHAR *const names[] = {L"Language", L"Scale", L"DXFeatureLevel"};
    WCHAR *values[ARRAY_SIZE(names)] = {0};
    struct bundle_resource resource = {0}, *resources;
    UINT64 number;
    HRESULT hr;

    if (FAILED(hr = read_attributes(reader, names, values, ARRAY_SIZE(names)))) goto done;
    if (values[0] && !*values[0])
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    if (values[1])
    {
        /* The base schema lists three-character strings, not integer values. */
        if (wcslen(values[1]) != 3 || !read_number(values[1], 999, &number)) number = 0;
        switch (number)
        {
            case 100:
            case 120:
            case 140:
            case 150:
            case 160:
            case 180:
            case 225:
                resource.scale = number;
                break;
            default:
                hr = APPX_E_INVALID_MANIFEST;
                goto done;
        }
    }
    if (values[2])
    {
        if (!wcscmp(values[2], L"dx9")) resource.feature = DX_FEATURE_LEVEL_9;
        else if (!wcscmp(values[2], L"dx10")) resource.feature = DX_FEATURE_LEVEL_10;
        else if (!wcscmp(values[2], L"dx11")) resource.feature = DX_FEATURE_LEVEL_11;
        else
        {
            hr = APPX_E_INVALID_MANIFEST;
            goto done;
        }
    }
    if (FAILED(hr = require_leaf(reader))) goto done;
    if (!(resources = reserve_entry(package->resources, &package->resource_capacity,
                                    package->resource_count, sizeof(*resources))))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    resource.language = values[0];
    values[0] = NULL;
    package->resources = resources;
    package->resources[package->resource_count++] = resource;

done:
    free_attributes(values, ARRAY_SIZE(values));
    return hr;
}

static HRESULT read_resources(IXmlReader *reader, struct bundle_package *package)
{
    const WCHAR *name;
    XmlNodeType type;
    HRESULT hr;

    if (FAILED(hr = read_attributes(reader, NULL, NULL, 0))) return hr;
    if (IXmlReader_IsEmptyElement(reader)) return APPX_E_INVALID_MANIFEST;
    while ((hr = next_element(reader, &type)) == S_OK)
    {
        if (type == XmlNodeType_EndElement) return package->resource_count ? S_OK : APPX_E_INVALID_MANIFEST;
        if (FAILED(hr = element_name(reader, &name))) return hr;
        if (wcscmp(name, L"Resource") || package->resource_count == 200) return APPX_E_INVALID_MANIFEST;
        if (FAILED(hr = read_resource(reader, package))) return hr;
    }
    return FAILED(hr) ? hr : APPX_E_INVALID_MANIFEST;
}

static BOOL read_architecture(const WCHAR *text, APPX_PACKAGE_ARCHITECTURE *architecture)
{
    if (!text || !wcscmp(text, L"neutral")) *architecture = APPX_PACKAGE_ARCHITECTURE_NEUTRAL;
    else if (!wcscmp(text, L"x86")) *architecture = APPX_PACKAGE_ARCHITECTURE_X86;
    else if (!wcscmp(text, L"x64")) *architecture = APPX_PACKAGE_ARCHITECTURE_X64;
    else if (!wcscmp(text, L"arm")) *architecture = APPX_PACKAGE_ARCHITECTURE_ARM;
    else if (!wcscmp(text, L"arm64")) *architecture = APPX_PACKAGE_ARCHITECTURE_ARM64;
    else return FALSE;
    return TRUE;
}

static BOOL valid_ascii_identifier(const WCHAR *text)
{
    UINT length = 0;

    if (!text || !*text) return FALSE;
    for (; *text; ++text)
    {
        if (++length > 32767) return FALSE;
        if (!(*text == '-' || *text == '.' || (*text >= '0' && *text <= '9') ||
              (*text >= 'A' && *text <= 'Z') || (*text >= 'a' && *text <= 'z'))) return FALSE;
    }
    return TRUE;
}

static BOOL xml_space(WCHAR ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

struct namespace_prefix
{
    const WCHAR *text;
    UINT length;
    BOOL resolved;
};

static int compare_prefix_text(const WCHAR *left, UINT left_length, const WCHAR *right, UINT right_length)
{
    UINT length = min(left_length, right_length);
    int result = wcsncmp(left, right, length);

    if (result) return result;
    return left_length < right_length ? -1 : left_length > right_length;
}

static int compare_prefixes(const void *left, const void *right)
{
    const struct namespace_prefix *a = left, *b = right;

    return compare_prefix_text(a->text, a->length, b->text, b->length);
}

static struct namespace_prefix *find_prefix(struct namespace_prefix *prefixes, UINT count,
                                            const WCHAR *text, UINT length)
{
    UINT low = 0, high = count;

    while (low < high)
    {
        UINT middle = low + (high - low) / 2;
        int result = compare_prefix_text(text, length, prefixes[middle].text, prefixes[middle].length);

        if (!result) return prefixes + middle;
        if (result < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}

static HRESULT resolve_namespace_prefixes(IXmlReader *reader, struct namespace_prefix *prefixes, UINT count)
{
    const WCHAR *ns, *name, *value;
    struct namespace_prefix *prefix;
    HRESULT hr, move_hr;
    UINT i;

    for (hr = IXmlReader_MoveToFirstAttribute(reader); hr == S_OK; hr = IXmlReader_MoveToNextAttribute(reader))
    {
        if (FAILED(hr = IXmlReader_GetNamespaceUri(reader, &ns, NULL)) ||
            FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))) break;
        if (wcscmp(ns, xmlns_namespace) ||
            !(prefix = find_prefix(prefixes, count, name, wcslen(name)))) continue;
        if (FAILED(hr = IXmlReader_GetValue(reader, &value, NULL))) break;
        if (!*value)
        {
            hr = APPX_E_INVALID_MANIFEST;
            break;
        }
        prefix->resolved = TRUE;
    }
    move_hr = IXmlReader_MoveToElement(reader);
    if (FAILED(hr)) return hr;
    if (FAILED(move_hr)) return move_hr;
    for (i = 0; i < count; ++i)
        if (!prefixes[i].resolved) return APPX_E_INVALID_MANIFEST;
    return S_OK;
}

static HRESULT check_ignorable_namespaces(IXmlReader *reader, const WCHAR *value)
{
    const WCHAR *start, *end;
    struct namespace_prefix *prefixes;
    size_t length;
    UINT capacity = 0, count = 0, i;
    HRESULT hr;

    if (!value) return S_OK;
    length = wcslen(value);
    if (!length || length > 32767 || xml_space(value[0]) || xml_space(value[length - 1]))
        return APPX_E_INVALID_MANIFEST;
    for (start = value; *start; start = end)
    {
        while (xml_space(*start)) ++start;
        if (!*start) break;
        for (end = start; *end && !xml_space(*end); ++end) {}
        ++capacity;
    }
    if (!capacity) return APPX_E_INVALID_MANIFEST;
    if (!(prefixes = calloc(capacity, sizeof(*prefixes)))) return E_OUTOFMEMORY;
    for (start = value; *start; start = end)
    {
        while (xml_space(*start)) ++start;
        if (!*start) break;
        for (end = start; *end && !xml_space(*end); ++end) {}
        prefixes[count++] = (struct namespace_prefix){start, end - start};
    }
    qsort(prefixes, count, sizeof(*prefixes), compare_prefixes);
    for (i = 0, count = 0; i < capacity; ++i)
    {
        if (prefixes[i].length == 5 && !wcsncmp(prefixes[i].text, L"xmlns", 5))
        {
            hr = APPX_E_INVALID_MANIFEST;
            goto done;
        }
        if (count && !compare_prefixes(prefixes + count - 1, prefixes + i)) continue;
        prefixes[count++] = prefixes[i];
    }
    hr = resolve_namespace_prefixes(reader, prefixes, count);

done:
    free(prefixes);
    return hr;
}

static BOOL read_version_quad(const WCHAR *text, PACKAGE_VERSION *version)
{
    UINT64 value, result = 0;
    unsigned int i;

    for (i = 0; i < 4; ++i)
    {
        if (!text || (*text == '0' && text[1] >= '0' && text[1] <= '9') ||
            !read_decimal(&text, 0xffff, &value)) return FALSE;
        result = (result << 16) | value;
        if (i < 3 && *text++ != '.') return FALSE;
    }
    version->Version = result;
    return !*text;
}

static HRESULT read_dependencies(IXmlReader *reader)
{
    static const WCHAR *const attributes[] = {L"Name", L"MinVersion", L"MaxVersionTested"};
    unsigned int count = 0;
    const WCHAR *ns, *name;
    XmlNodeType type;
    HRESULT hr;

    if (FAILED(hr = read_attributes(reader, NULL, NULL, 0))) return hr;
    if (IXmlReader_IsEmptyElement(reader)) return APPX_E_INVALID_MANIFEST;
    while ((hr = next_element(reader, &type)) == S_OK)
    {
        WCHAR *values[ARRAY_SIZE(attributes)] = {0};
        PACKAGE_VERSION min_version, max_version;

        if (type == XmlNodeType_EndElement)
        {
            hr = count ? S_OK : APPX_E_INVALID_MANIFEST;
            break;
        }
        if (count == 128)
        {
            hr = APPX_E_INVALID_MANIFEST;
            break;
        }
        if (FAILED(hr = IXmlReader_GetNamespaceUri(reader, &ns, NULL)) ||
            FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))) break;
        if (wcscmp(ns, bundle_2018_namespace) || wcscmp(name, L"TargetDeviceFamily"))
        {
            hr = E_NOTIMPL;
            break;
        }
        if (SUCCEEDED(hr = read_attributes(reader, attributes, values, ARRAY_SIZE(attributes))))
        {
            if (!valid_ascii_identifier(values[0]) || !read_version_quad(values[1], &min_version) ||
                !read_version_quad(values[2], &max_version)) hr = APPX_E_INVALID_MANIFEST;
            if (SUCCEEDED(hr)) hr = require_leaf(reader);
            if (SUCCEEDED(hr)) ++count;
        }
        free_attributes(values, ARRAY_SIZE(values));
        if (FAILED(hr)) break;
    }
    if (hr == S_FALSE) hr = APPX_E_INVALID_MANIFEST;
    return hr;
}

static HRESULT read_package(IXmlReader *reader, struct bundle_package *package)
{
    enum { TYPE, VERSION, ARCHITECTURE, RESOURCE_ID, FILENAME, OFFSET, SIZE };
    static const WCHAR *const names[] = {L"Type", L"Version", L"Architecture", L"ResourceId", L"FileName",
                                         L"Offset", L"Size"};
    WCHAR *values[ARRAY_SIZE(names)] = {0};
    const WCHAR *ns, *name;
    BOOL dependencies = FALSE;
    XmlNodeType type;
    HRESULT hr;

    if (FAILED(hr = read_attributes(reader, names, values, ARRAY_SIZE(names)))) goto done;
    if (!values[TYPE] || !wcscmp(values[TYPE], L"resource")) package->type = APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_RESOURCE;
    else if (!wcscmp(values[TYPE], L"application")) package->type = APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_APPLICATION;
    else
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    if (!read_version(values[VERSION], &package->version) ||
        !read_architecture(values[ARCHITECTURE], &package->architecture) ||
        (values[RESOURCE_ID] && !wine_package_valid_name(values[RESOURCE_ID], 1, PACKAGE_RESOURCEID_MAX_LENGTH)) ||
        !values[FILENAME] || !*values[FILENAME] || wcslen(values[FILENAME]) > 256 ||
        wcspbrk(values[FILENAME], L"<>:\"|?*") ||
        !read_number(values[OFFSET], UINT64_MAX, &package->offset) ||
        !read_number(values[SIZE], UINT64_MAX, &package->size))
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    package->resource_id = values[RESOURCE_ID];
    package->filename = values[FILENAME];
    values[RESOURCE_ID] = values[FILENAME] = NULL;
    if (IXmlReader_IsEmptyElement(reader))
    {
        hr = APPX_E_INVALID_MANIFEST;
        goto done;
    }
    while ((hr = next_element(reader, &type)) == S_OK)
    {
        if (type == XmlNodeType_EndElement)
        {
            hr = package->resource_count ? S_OK : APPX_E_INVALID_MANIFEST;
            goto done;
        }
        if (FAILED(hr = IXmlReader_GetNamespaceUri(reader, &ns, NULL)) ||
            FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL))) goto done;
        if (!wcscmp(ns, bundle_2018_namespace) && !wcscmp(name, L"Dependencies"))
        {
            if (dependencies)
            {
                hr = APPX_E_INVALID_MANIFEST;
                goto done;
            }
            if (FAILED(hr = read_dependencies(reader))) goto done;
            dependencies = TRUE;
            continue;
        }
        if (wcscmp(ns, bundle_namespace))
        {
            hr = E_NOTIMPL;
            goto done;
        }
        if (wcscmp(name, L"Resources") || package->resource_count)
        {
            hr = APPX_E_INVALID_MANIFEST;
            goto done;
        }
        if (FAILED(hr = read_resources(reader, package))) goto done;
    }
    if (hr == S_FALSE) hr = APPX_E_INVALID_MANIFEST;

done:
    free_attributes(values, ARRAY_SIZE(values));
    return hr;
}

static HRESULT read_packages(IXmlReader *reader, struct bundle_manifest *bundle)
{
    struct bundle_package *packages, *package;
    const WCHAR *name;
    XmlNodeType type;
    HRESULT hr;

    if (FAILED(hr = read_attributes(reader, NULL, NULL, 0))) return hr;
    if (IXmlReader_IsEmptyElement(reader)) return APPX_E_INVALID_MANIFEST;
    while ((hr = next_element(reader, &type)) == S_OK)
    {
        if (type == XmlNodeType_EndElement) return bundle->package_count ? S_OK : APPX_E_INVALID_MANIFEST;
        if (FAILED(hr = element_name(reader, &name))) return hr;
        if (wcscmp(name, L"Package")) return APPX_E_INVALID_MANIFEST;
        if (!(packages = reserve_entry(bundle->packages, &bundle->package_capacity,
                                       bundle->package_count, sizeof(*packages))))
            return E_OUTOFMEMORY;
        bundle->packages = packages;
        package = &bundle->packages[bundle->package_count++];
        memset(package, 0, sizeof(*package));
        if (FAILED(hr = read_package(reader, package))) return hr;
    }
    return FAILED(hr) ? hr : APPX_E_INVALID_MANIFEST;
}

static HRESULT read_bundle(IXmlReader *reader, struct bundle_manifest *bundle)
{
    static const WCHAR *const names[] = {L"SchemaVersion", L"IgnorableNamespaces"};
    WCHAR *values[ARRAY_SIZE(names)] = {0};
    BOOL closed = FALSE;
    const WCHAR *name;
    XmlNodeType type;
    HRESULT hr;

    if ((hr = next_element(reader, &type)) != S_OK) return FAILED(hr) ? hr : APPX_E_INVALID_MANIFEST;
    if (type != XmlNodeType_Element || IXmlReader_IsEmptyElement(reader)) return APPX_E_INVALID_MANIFEST;
    if (FAILED(hr = element_name(reader, &name))) return hr;
    if (wcscmp(name, L"Bundle")) return APPX_E_INVALID_MANIFEST;
    if (SUCCEEDED(hr = read_attributes(reader, names, values, ARRAY_SIZE(names))))
    {
        if (!values[0]) hr = APPX_E_INVALID_MANIFEST;
        else if (wcscmp(values[0], L"1.0") && wcscmp(values[0], L"2.0") &&
                 wcscmp(values[0], L"5.0")) hr = E_NOTIMPL;
        else hr = check_ignorable_namespaces(reader, values[1]);
    }
    free_attributes(values, ARRAY_SIZE(values));
    if (FAILED(hr)) return hr;
    while ((hr = next_element(reader, &type)) == S_OK)
    {
        if (type == XmlNodeType_EndElement)
        {
            closed = TRUE;
            break;
        }
        if (FAILED(hr = element_name(reader, &name))) return hr;
        if (!wcscmp(name, L"Identity") && !bundle->name) hr = read_identity(reader, bundle);
        else if (!wcscmp(name, L"Packages") && !bundle->package_count) hr = read_packages(reader, bundle);
        else if (!wcscmp(name, L"OptionalBundle")) return E_NOTIMPL;
        else return APPX_E_INVALID_MANIFEST;
        if (FAILED(hr)) return hr;
    }
    if (FAILED(hr)) return hr;
    if (!closed || !bundle->name || !bundle->package_count) return APPX_E_INVALID_MANIFEST;
    hr = next_element(reader, &type);
    return FAILED(hr) ? hr : hr == S_FALSE ? S_OK : APPX_E_INVALID_MANIFEST;
}

HRESULT bundle_manifest_read(struct bundle_manifest *bundle, IStream *stream)
{
    IXmlReader *reader;
    HRESULT hr;

    if (FAILED(hr = CreateXmlReader(&IID_IXmlReader, (void **)&reader, NULL))) return hr;
    if (SUCCEEDED(hr = IXmlReader_SetProperty(reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) &&
        SUCCEEDED(hr = IXmlReader_SetInput(reader, (IUnknown *)stream)))
        hr = read_bundle(reader, bundle);
    IXmlReader_Release(reader);
    return hr;
}
