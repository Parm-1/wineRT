/*
 * BCP 47 helpers used by the Modern Resource Technology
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

#include "windef.h"
#include "winbase.h"

#include "wine/debug.h"
#include "winerror.h"

WINE_DEFAULT_DEBUG_CHANNEL(bcp47);

struct subtag
{
    const WCHAR *str;
    int len;
};

static BOOL is_alpha(WCHAR c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static BOOL is_digit(WCHAR c) { return c >= '0' && c <= '9'; }

static BOOL alpha(const struct subtag *s, int min, int max)
{
    int i;
    if (s->len < min || s->len > max) return FALSE;
    for (i = 0; i < s->len; i++) if (!is_alpha(s->str[i])) return FALSE;
    return TRUE;
}

static BOOL digits(const struct subtag *s, int count)
{
    int i;
    if (s->len != count) return FALSE;
    for (i = 0; i < s->len; i++) if (!is_digit(s->str[i])) return FALSE;
    return TRUE;
}

static BOOL singleton(const struct subtag *s, WCHAR c)
{
    return s->len == 1 && (s->str[0] | 0x20) == c;
}

static BOOL variant(const struct subtag *s)
{
    return s->len >= 5 || (s->len == 4 && is_digit(s->str[0]));
}

/* Split into subtags; each must be 1-8 alphanumerics separated by single hyphens. */
static int split(const WCHAR *tag, struct subtag *out, int max)
{
    int count = 0;

    for (;;)
    {
        const WCHAR *start = tag;

        while (is_alpha(*tag) || is_digit(*tag)) tag++;
        if (tag == start || tag - start > 8 || count == max) return -1;
        out[count].str = start;
        out[count++].len = tag - start;
        if (!*tag) return count;
        if (*tag != '-') return -1;
        tag++;
    }
}

/* RFC 5646 section 2.1 langtag and privateuse productions. */
static BOOL is_well_formed(const WCHAR *tag)
{
    struct subtag s[64];
    int n, i = 0, j;

    if (!tag || (n = split(tag, s, ARRAY_SIZE(s))) <= 0) return FALSE;

    if (!singleton(&s[0], 'x'))
    {
        if (alpha(&s[0], 2, 3))
        {
            i = 1;
            for (j = 0; j < 3 && i < n && alpha(&s[i], 3, 3); j++) i++;
        }
        else if (alpha(&s[0], 5, 8)) i = 1;
        else return FALSE;

        if (i < n && alpha(&s[i], 4, 4)) i++;
        if (i < n && (alpha(&s[i], 2, 2) || digits(&s[i], 3))) i++;
        while (i < n && variant(&s[i])) i++;

        while (i < n && s[i].len == 1 && !singleton(&s[i], 'x'))
        {
            if (++i == n || s[i].len < 2) return FALSE;
            while (i < n && s[i].len >= 2) i++;
        }
        if (i == n) return TRUE;
    }

    if (!singleton(&s[i], 'x') || ++i == n) return FALSE;
    return TRUE;
}

/***********************************************************************
 *      IsWellFormedTag (bcp47mrm.@)
 */
BOOL WINAPI IsWellFormedTag(const WCHAR *tag)
{
    BOOL ret = is_well_formed(tag);

    TRACE("%s -> %d.\n", debugstr_w(tag), ret);
    return ret;
}

static unsigned int primary_len(const WCHAR *tag, unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++) if (tag[i] == '-' || tag[i] == '_') return i;
    return len;
}

static double language_distance(const WCHAR *a, unsigned int a_len, const WCHAR *b, unsigned int b_len)
{
    unsigned int pa, pb, n;

    if (!a_len || !b_len) return 0.0;
    if (a_len == b_len && !wcsnicmp(a, b, a_len)) return 1.0;

    /* One tag is a subtag-boundary prefix of the other, e.g. "en" and "en-US". */
    n = min(a_len, b_len);
    if (!wcsnicmp(a, b, n))
    {
        const WCHAR *longer = a_len > b_len ? a : b;
        if (longer[n] == '-' || longer[n] == '_') return 0.9;
    }

    pa = primary_len(a, a_len);
    pb = primary_len(b, b_len);
    if (pa == pb && !wcsnicmp(a, b, pa)) return 0.8;
    return 0.0;
}

/***********************************************************************
 *      GetDistanceOfClosestLanguageInList (bcp47mrm.@)
 */
HRESULT WINAPI GetDistanceOfClosestLanguageInList(const WCHAR *language, const WCHAR *list,
        WCHAR delimiter, double *distance)
{
    const WCHAR *entry, *end;
    unsigned int len;
    double best = 0.0, d;

    TRACE("language %s, list %s, delimiter %#x, distance %p.\n", debugstr_w(language), debugstr_w(list),
            delimiter, distance);

    if (!language || !list || !distance) return E_INVALIDARG;

    len = wcslen(language);
    for (entry = list; *entry; entry = *end ? end + 1 : end)
    {
        for (end = entry; *end && *end != delimiter; end++);
        d = language_distance(language, len, entry, end - entry);
        if (d > best) best = d;
        if (best == 1.0) break;
    }

    *distance = best;
    return S_OK;
}
