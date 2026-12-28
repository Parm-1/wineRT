/*
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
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
#include <stdint.h>

#include "windef.h"
#include "winbase.h"
#include "appmodel.h"
#include "winnls.h"
#include "winstring.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(bcp47langs);

HRESULT WINAPI GetFontFallbackLanguageList(const WCHAR *lang, size_t buffer_length, WCHAR *buffer,
                                           size_t *required_buffer_length)
{
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    size_t lang_length;

    FIXME("lang %s, buffer_length %Iu, buffer %p, required_buffer_length %p stub!\n",
          wine_dbgstr_w(lang), buffer_length, buffer, required_buffer_length);

    if (!buffer_length || !buffer)
        return E_INVALIDARG;

    if (!lang)
    {
        if (!GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH))
            return E_FAIL;

        lang = locale;
    }

    /* Return the original language as the fallback language list */
    lang_length = wcslen(lang) + 1;
    *required_buffer_length = lang_length;
    if (buffer_length < lang_length)
        return E_NOT_SUFFICIENT_BUFFER;

    memcpy(buffer, lang, lang_length * sizeof(WCHAR));
    return S_OK;
}

static HRESULT create_locale_language_list(HSTRING *langs)
{
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];

    if (!langs) return E_POINTER;
    *langs = NULL;
    if (!GetUserDefaultLocaleName(locale, ARRAY_SIZE(locale)))
        return HRESULT_FROM_WIN32(GetLastError());

    return WindowsCreateString(locale, wcslen(locale), langs);
}

HRESULT WINAPI GetApplicationLanguages(const WCHAR *package_name, WCHAR delim, HSTRING *langs)
{
    UINT32 length = 0;
    LONG ret;

    TRACE("package_name %s, delim %lc, langs %p\n", wine_dbgstr_w(package_name), delim, langs);
    if (!langs) return E_POINTER;
    *langs = NULL;

    if (!package_name)
    {
        ret = GetCurrentPackageFullName(&length, NULL);
        if (ret != ERROR_INSUFFICIENT_BUFFER)
            return HRESULT_FROM_WIN32(ret ? ret : ERROR_INVALID_DATA);
    }

    return create_locale_language_list(langs);
}

HRESULT WINAPI GetUserLanguages(WCHAR delim, HSTRING *langs)
{
    FIXME("%lc, %p\n", delim, langs);
    return S_OK;
}

static BOOL valid_language_tag(const WCHAR *tag, size_t length)
{
    size_t i;

    if (!length || tag[0] == '-' || tag[length - 1] == '-') return FALSE;
    for (i = 0; i < length; ++i)
    {
        WCHAR ch = tag[i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9')) continue;
        if (ch != '-' || (i && tag[i - 1] == '-')) return FALSE;
    }
    return TRUE;
}

static BOOL same_primary_language(const WCHAR *left, const WCHAR *right)
{
    while (*left && *left != '-' && *right && *right != '-')
    {
        WCHAR a = *left++, b = *right++;
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return FALSE;
    }
    return (!*left || *left == '-') && (!*right || *right == '-');
}

static WCHAR *get_preferred_languages(void)
{
    WCHAR *list;
    ULONG count = 0, size = 0;

    GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, NULL, &size);
    if (!size || size > UINT32_MAX / sizeof(*list)) return NULL;
    if (!(list = HeapAlloc(GetProcessHeap(), 0, size * sizeof(*list)))) return NULL;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, list, &size))
    {
        HeapFree(GetProcessHeap(), 0, list);
        return NULL;
    }
    return list;
}

static void canonicalize_mui_language(WCHAR *tag, WCHAR *preferred)
{
    WCHAR resolved[LOCALE_NAME_MAX_LENGTH];
    WCHAR *entry, *fallback = NULL;

    if (ResolveLocaleName(tag, resolved, ARRAY_SIZE(resolved)) && resolved[0])
        wcscpy(tag, resolved);
    if (!preferred) return;

    for (entry = preferred; *entry; entry += wcslen(entry) + 1)
    {
        if (!wcsicmp(entry, tag)) return;
        if (!fallback && same_primary_language(entry, tag)) fallback = entry;
    }
    if (fallback) wcscpy(tag, fallback);
}

static BOOL has_language(const WCHAR *buffer, size_t length, WCHAR separator, const WCHAR *tag)
{
    size_t begin = 0, end, tag_length = wcslen(tag);

    while (begin < length)
    {
        for (end = begin; end < length && buffer[end] != separator; ++end);
        if (end - begin == tag_length && !wcsncmp(buffer + begin, tag, tag_length)) return TRUE;
        begin = end + 1;
    }
    return FALSE;
}

HRESULT WINAPI LanguageListAsMuiForm(WCHAR input_separator, HSTRING input,
                                     WCHAR output_separator, HSTRING *output)
{
    const WCHAR *source;
    WCHAR *preferred = NULL, *buffer = NULL;
    WCHAR tag[256];
    UINT32 source_length;
    size_t position = 0, used = 0, capacity = 0, count = 0;
    HRESULT hr = E_INVALIDARG;

    TRACE("input_separator %#x, input %p, output_separator %#x, output %p\n",
          input_separator, input, output_separator, output);
    if (!output) return E_POINTER;
    *output = NULL;
    if (!input) return E_POINTER;

    source = WindowsGetStringRawBuffer(input, &source_length);
    preferred = get_preferred_languages();
    while (position < source_length)
    {
        size_t begin = position, length, needed, new_capacity;
        WCHAR *new_buffer;

        while (position < source_length && source[position] && source[position] != input_separator)
            ++position;
        length = position - begin;
        if (position < source_length) ++position;
        if (!length || length >= ARRAY_SIZE(tag) || !valid_language_tag(source + begin, length))
            continue;

        memcpy(tag, source + begin, length * sizeof(*tag));
        tag[length] = 0;
        canonicalize_mui_language(tag, preferred);
        if (has_language(buffer, used, output_separator, tag)) continue;
        length = wcslen(tag);
        if (length > SIZE_MAX - used - 2) { hr = E_OUTOFMEMORY; goto done; }
        needed = used + length + (count ? 1 : 0) + 2;
        if (needed > capacity)
        {
            new_capacity = capacity > SIZE_MAX / 2 ? needed : capacity * 2;
            if (new_capacity < needed) new_capacity = needed;
            if (new_capacity > SIZE_MAX / sizeof(*buffer)) { hr = E_OUTOFMEMORY; goto done; }
            new_buffer = buffer ? HeapReAlloc(GetProcessHeap(), 0, buffer,
                                              new_capacity * sizeof(*buffer))
                                : HeapAlloc(GetProcessHeap(), 0, new_capacity * sizeof(*buffer));
            if (!new_buffer) { hr = E_OUTOFMEMORY; goto done; }
            buffer = new_buffer;
            capacity = new_capacity;
        }
        if (count) buffer[used++] = output_separator;
        memcpy(buffer + used, tag, length * sizeof(*tag));
        used += length;
        ++count;
    }

    if (!count) goto done;
    if (!output_separator) buffer[used++] = 0;
    hr = WindowsCreateString(buffer, used, output);

done:
    HeapFree(GetProcessHeap(), 0, preferred);
    HeapFree(GetProcessHeap(), 0, buffer);
    return hr;
}
