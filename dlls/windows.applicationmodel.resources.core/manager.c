/*
 * Windows.ApplicationModel.Resources.Core resource manager and PRI reader
 *
 * Copyright 2026 w4am contributors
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

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(resources);

/* PRI reader: follows the mrm_pri2 layout (section TOC, [mrm_pridescex],
 * [mrm_hschema(ex)], [mrm_decn_info], [mrm_res_map2_] and [mrm_dataitem]). */

enum value_type { VALUE_STRING, VALUE_PATH, VALUE_EMBEDDED, VALUE_ASCII_STRING, VALUE_UTF8_STRING, VALUE_ASCII_PATH, VALUE_UTF8_PATH };

static const WCHAR *qualifier_names[] =
{
    L"Language", L"Contrast", L"Scale", L"HomeRegion", L"TargetSize", L"LayoutDirection",
    L"Theme", L"AlternateForm", L"DXFeatureLevel", L"Configuration", L"DeviceFamily", L"Custom",
};

struct pri_qualifier
{
    UINT16 type;
    UINT16 priority;
    UINT16 fallback;
    const WCHAR *value;  /* points into the file image */
    UINT32 value_len;
};

struct pri_candidate
{
    UINT32 first_qualifier;  /* index into qualifier_refs */
    UINT32 qualifier_count;
    UINT32 value_type;
    const BYTE *data;
    UINT32 size;
};

struct pri_item
{
    WCHAR *name;             /* lowercase, '/' separated, no leading slash */
    UINT32 first_candidate;
    UINT32 candidate_count;
};

struct pri_file
{
    BYTE *image;
    SIZE_T size;
    WCHAR *base_dir;
    WCHAR *map_name;
    struct pri_qualifier *qualifiers;
    UINT32 qualifier_count;
    UINT32 *qualifier_refs;
    UINT32 qualifier_ref_count;
    struct pri_candidate *candidates;
    UINT32 candidate_count;
    struct pri_item *items;  /* sorted by name */
    UINT32 item_count;
};

struct section
{
    const BYTE *data;
    UINT32 size;
    char ident[17];
};

static UINT16 rd16( const BYTE *p ) { return p[0] | (p[1] << 8); }
static UINT32 rd32( const BYTE *p ) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((UINT32)p[3] << 24); }

#define CHECK(expr) do { if (!(expr)) { WARN( "invalid PRI data: %s\n", #expr ); goto fail; } } while (0)

static WCHAR *dup_lower( const WCHAR *str, SIZE_T len )
{
    WCHAR *ret = malloc( (len + 1) * sizeof(WCHAR) );
    SIZE_T i;
    if (!ret) return NULL;
    for (i = 0; i < len; i++)
    {
        WCHAR c = str[i];
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        ret[i] = c;
    }
    ret[len] = 0;
    return ret;
}

static SIZE_T wcsnlen_bounded( const WCHAR *str, const BYTE *end )
{
    SIZE_T len = 0;
    while ((const BYTE *)(str + len + 1) <= end && str[len]) len++;
    return len;
}

static int __cdecl compare_items( const void *a, const void *b )
{
    return wcscmp( ((const struct pri_item *)a)->name, ((const struct pri_item *)b)->name );
}

struct schema_entry
{
    UINT16 parent;
    UINT16 index;
    BOOL scope;
    WCHAR *name;
};

static WCHAR *entry_full_name( struct schema_entry *entries, UINT32 count, UINT32 i )
{
    WCHAR *parent_name = NULL, *ret;
    UINT32 depth = 0, p = i;
    SIZE_T len;

    /* the root scope has itself as parent; build parent path iteratively */
    while (entries[p].parent != p && depth++ < 256) p = entries[p].parent;
    if (entries[i].parent != i && entries[i].parent < count)
    {
        UINT32 parent = entries[i].parent;
        if (entries[parent].parent != parent) parent_name = entry_full_name( entries, count, parent );
    }
    len = (parent_name ? wcslen( parent_name ) + 1 : 0) + wcslen( entries[i].name );
    if ((ret = malloc( (len + 1) * sizeof(WCHAR) )))
    {
        ret[0] = 0;
        if (parent_name)
        {
            wcscpy( ret, parent_name );
            wcscat( ret, L"/" );
        }
        wcscat( ret, entries[i].name );
    }
    free( parent_name );
    return ret;
}

static void pri_free( struct pri_file *pri )
{
    UINT32 i;
    if (!pri) return;
    for (i = 0; i < pri->item_count; i++) free( pri->items[i].name );
    free( pri->items );
    free( pri->candidates );
    free( pri->qualifier_refs );
    free( pri->qualifiers );
    free( pri->base_dir );
    free( pri->map_name );
    free( pri->image );
    free( pri );
}

static HRESULT parse_pri( struct pri_file *pri )
{
    const BYTE *b = pri->image, *end = pri->image + pri->size, *p, *q;
    struct section *sections = NULL;
    struct schema_entry *entries = NULL;
    UINT32 toc, start, count, i, j, k;
    UINT16 primary, schema_index, decision_index;
    UINT32 scope_count = 0, item_count = 0, entry_count = 0;
    /* decision info */
    UINT16 dq_count, q_count, qs_count, dec_count, idx_count;
    const BYTE *dec_info, *qs_info, *q_info, *dq_info, *index_table, *dec_data;
    /* resource map */
    UINT16 env_len, env_count, hs_ref_len, type_count, i2g_count, ig_count;
    UINT32 ii_count, cand_count, data_len, large_len;
    UINT32 *value_types = NULL, *i2g = NULL, *ig = NULL, *ii = NULL;
    UINT32 i2g_total, ig_total, ii_total;
    const BYTE *string_data;
    struct { UINT8 kind; UINT32 type, a, b, c; } *cands = NULL;
    UINT32 *qs_first = NULL, *qs_count_arr = NULL;

    CHECK( pri->size >= 32 && !memcmp( b, "mrm_pri", 7 ) );
    toc = rd32( b + 16 );
    start = rd32( b + 20 );
    count = rd16( b + 24 );
    CHECK( (UINT64)toc + count * 32 <= pri->size );
    if (!(sections = calloc( count, sizeof(*sections) ))) return E_OUTOFMEMORY;
    for (i = 0; i < count; i++)
    {
        UINT32 off = rd32( b + toc + i * 32 + 24 ), len;
        p = b + start + off;
        CHECK( p + 40 <= end && !memcmp( p, b + toc + i * 32, 16 ) );
        len = rd32( p + 24 );
        CHECK( len >= 40 && p + len <= end );
        memcpy( sections[i].ident, p, 16 );
        sections[i].data = p + 32;
        sections[i].size = len - 40;
    }

    /* descriptor: primary resource map section */
    for (i = 0; i < count; i++) if (!memcmp( sections[i].ident, "[mrm_pridescex]", 15 )) break;
    CHECK( i < count && sections[i].size >= 20 );
    primary = rd16( sections[i].data + 12 );
    CHECK( primary < count && !memcmp( sections[primary].ident, "[mrm_res_map", 12 ) );

    p = sections[primary].data;
    env_len = rd16( p ); env_count = rd16( p + 2 );
    schema_index = rd16( p + 4 ); hs_ref_len = rd16( p + 6 );
    decision_index = rd16( p + 8 ); type_count = rd16( p + 10 );
    i2g_count = rd16( p + 12 ); ig_count = rd16( p + 14 );
    ii_count = rd32( p + 16 ); cand_count = rd32( p + 20 );
    data_len = rd32( p + 24 ); large_len = rd32( p + 28 );
    CHECK( schema_index < count && decision_index < count );

    /* hierarchical schema */
    q = sections[schema_index].data;
    {
        const BYTE *s = q, *s_end = q + sections[schema_index].size, *names_u, *names_a;
        UINT16 unique_len = rd16( s + 2 ), name_len = rd16( s + 4 );
        BOOL extended = !memcmp( sections[schema_index].ident, "[mrm_hschemaex]", 15 ), ext_names = FALSE;
        UINT32 unicode_len, ascii_len = 0;

        s += 8;
        if (extended)
        {
            ext_names = !memcmp( s, "[def_hnamesx]", 13 );
            s += 16;
        }
        scope_count = rd32( s + 12 );
        item_count = rd32( s + 16 );
        s += 20;
        {
            const WCHAR *unique = (const WCHAR *)s;
            SIZE_T len = wcsnlen_bounded( unique, s_end );
            /* ms-appx://Package.Name/ -> map name */
            if (len > 10 && !wcsnicmp( unique, L"ms-appx://", 10 ))
            {
                SIZE_T n = len - 10;
                if (n && unique[10 + n - 1] == '/') n--;
                if ((pri->map_name = malloc( (n + 1) * sizeof(WCHAR) )))
                {
                    memcpy( pri->map_name, unique + 10, n * sizeof(WCHAR) );
                    pri->map_name[n] = 0;
                }
            }
        }
        s += unique_len * 2 + name_len * 2 + 2;
        s += 2 + 2 + 4 + 4 + 4;
        unicode_len = rd32( s ); s += 4;
        s += 4;
        if (ext_names) { ascii_len = rd32( s ); s += 4; }
        entry_count = scope_count + item_count;
        CHECK( s + entry_count * 12 + scope_count * 8 + item_count * 2 + unicode_len * 2 + ascii_len <= s_end );
        if (!(entries = calloc( entry_count, sizeof(*entries) ))) goto oom;
        names_u = s + entry_count * 12 + scope_count * 8 + item_count * 2;
        names_a = names_u + unicode_len * 2;
        for (i = 0; i < entry_count; i++)
        {
            const BYTE *e = s + i * 12;
            UINT16 full_len = rd16( e + 2 );
            BYTE flags = e[7];
            UINT32 name_off = rd16( e + 8 ) | ((flags & 0xf) << 16);

            entries[i].parent = rd16( e );
            entries[i].index = rd16( e + 10 );
            entries[i].scope = !!(flags & 0x10);
            if (!full_len)
                entries[i].name = calloc( 1, sizeof(WCHAR) );
            else if (flags & 0x20)
            {
                const char *a = (const char *)names_a + name_off;
                SIZE_T n = 0;
                CHECK( (const BYTE *)a < s_end );
                while ((const BYTE *)(a + n) < s_end && a[n]) n++;
                if ((entries[i].name = malloc( (n + 1) * sizeof(WCHAR) )))
                {
                    for (j = 0; j < n; j++) entries[i].name[j] = (BYTE)a[j];
                    entries[i].name[n] = 0;
                }
            }
            else
            {
                const WCHAR *w = (const WCHAR *)(names_u + name_off * 2);
                SIZE_T n;
                CHECK( (const BYTE *)w < s_end );
                n = wcsnlen_bounded( w, s_end );
                if ((entries[i].name = malloc( (n + 1) * sizeof(WCHAR) )))
                {
                    memcpy( entries[i].name, w, n * sizeof(WCHAR) );
                    entries[i].name[n] = 0;
                }
            }
            if (!entries[i].name) goto oom;
        }
    }

    /* decision info */
    p = sections[decision_index].data;
    dq_count = rd16( p ); q_count = rd16( p + 2 ); qs_count = rd16( p + 4 );
    dec_count = rd16( p + 6 ); idx_count = rd16( p + 8 );
    dec_info = p + 12;
    qs_info = dec_info + dec_count * 4;
    q_info = qs_info + qs_count * 4;
    dq_info = q_info + q_count * 8;
    index_table = dq_info + dq_count * 12;
    dec_data = index_table + idx_count * 2;
    CHECK( dec_data <= sections[decision_index].data + sections[decision_index].size );

    if (!(pri->qualifiers = calloc( max( q_count, 1 ), sizeof(*pri->qualifiers) ))) goto oom;
    pri->qualifier_count = q_count;
    for (i = 0; i < q_count; i++)
    {
        UINT16 dq = rd16( q_info + i * 8 );
        const WCHAR *value;
        CHECK( dq < dq_count );
        value = (const WCHAR *)(dec_data + rd32( dq_info + dq * 12 + 8 ) * 2);
        CHECK( (const BYTE *)value < sections[decision_index].data + sections[decision_index].size );
        pri->qualifiers[i].type = rd16( dq_info + dq * 12 + 2 );
        pri->qualifiers[i].priority = rd16( q_info + i * 8 + 2 );
        pri->qualifiers[i].fallback = rd16( q_info + i * 8 + 4 );
        pri->qualifiers[i].value = value;
        pri->qualifiers[i].value_len = wcsnlen_bounded( value, sections[decision_index].data + sections[decision_index].size );
    }
    if (!(qs_first = calloc( max( qs_count, 1 ), sizeof(*qs_first) ))) goto oom;
    if (!(qs_count_arr = calloc( max( qs_count, 1 ), sizeof(*qs_count_arr) ))) goto oom;
    for (i = 0; i < qs_count; i++)
    {
        qs_first[i] = rd16( qs_info + i * 4 );
        qs_count_arr[i] = rd16( qs_info + i * 4 + 2 );
        CHECK( qs_first[i] + qs_count_arr[i] <= idx_count );
    }

    /* resource map body */
    q = sections[primary].data + 32 + env_len + hs_ref_len;
    if (!(value_types = calloc( max( type_count, 1 ), sizeof(UINT32) ))) goto oom;
    for (i = 0; i < type_count; i++) value_types[i] = rd32( q + i * 8 + 4 );
    q += type_count * 8;

    i2g_total = i2g_count; ig_total = ig_count; ii_total = ii_count;
    {
        const BYTE *large = q + i2g_count * 4 + ig_count * 4 + ii_count * 4;
        if (large_len)
        {
            i2g_total += rd32( large );
            ig_total += rd32( large + 4 );
            ii_total += rd32( large + 8 );
        }
        if (!(i2g = calloc( max( i2g_total, 1 ) * 2, sizeof(UINT32) ))) goto oom;
        if (!(ig = calloc( max( ig_total, 1 ) * 2, sizeof(UINT32) ))) goto oom;
        if (!(ii = calloc( max( ii_total, 1 ) * 2, sizeof(UINT32) ))) goto oom;
        for (i = 0; i < i2g_count; i++) { i2g[i * 2] = rd16( q ); i2g[i * 2 + 1] = rd16( q + 2 ); q += 4; }
        for (i = 0; i < ig_count; i++) { ig[i * 2] = rd16( q ); ig[i * 2 + 1] = rd16( q + 2 ); q += 4; }
        for (i = 0; i < ii_count; i++) { ii[i * 2] = rd16( q ); ii[i * 2 + 1] = rd16( q + 2 ); q += 4; }
        if (large_len)
        {
            const BYTE *l = large + 12;
            for (i = i2g_count; i < i2g_total; i++) { i2g[i * 2] = rd32( l ); i2g[i * 2 + 1] = rd32( l + 4 ); l += 8; }
            for (i = ig_count; i < ig_total; i++) { ig[i * 2] = rd32( l ); ig[i * 2 + 1] = rd32( l + 4 ); l += 8; }
            for (i = ii_count; i < ii_total; i++) { ii[i * 2] = rd32( l ); ii[i * 2 + 1] = rd32( l + 4 ); l += 8; }
            CHECK( l == large + large_len );
        }
        q = large + large_len;
    }

    if (!(cands = calloc( max( cand_count, 1 ), sizeof(*cands) ))) goto oom;
    for (i = 0; i < cand_count; i++, q += 8)
    {
        CHECK( q + 8 <= end && q[1] < type_count );
        cands[i].kind = q[0];
        cands[i].type = value_types[q[1]];
        if (q[0] == 1) { cands[i].a = rd16( q + 2 ); cands[i].b = rd16( q + 4 ); cands[i].c = rd16( q + 6 ); }
        else { cands[i].a = rd16( q + 2 ); cands[i].b = rd32( q + 4 ); }
    }
    string_data = q;
    CHECK( string_data + data_len <= end );

    /* items and their candidates */
    if (!(pri->items = calloc( max( item_count, 1 ), sizeof(*pri->items) ))) goto oom;
    for (i = 0; i < entry_count; i++)
    {
        WCHAR *full;
        if (entries[i].scope) continue;
        CHECK( entries[i].index < item_count );
        if (!(full = entry_full_name( entries, entry_count, i ))) goto oom;
        pri->items[entries[i].index].name = dup_lower( full, wcslen( full ) );
        free( full );
        if (!pri->items[entries[i].index].name) goto oom;
    }
    pri->item_count = item_count;

    {
        UINT32 total = 0, refs = 0;
        for (i = 0; i < i2g_total; i++)
        {
            UINT32 size = i2g[i * 2 + 1] < ig_total ? ig[i2g[i * 2 + 1] * 2] : 1;
            UINT32 first = i2g[i * 2 + 1] < ig_total ? ig[i2g[i * 2 + 1] * 2 + 1] : i2g[i * 2 + 1] - ig_total;
            for (k = first; k < first + size; k++)
            {
                UINT32 dec;
                CHECK( k < ii_total );
                dec = ii[k * 2];
                CHECK( dec < dec_count );
                total += rd16( dec_info + dec * 4 + 2 );
            }
        }
        if (!(pri->candidates = calloc( max( total, 1 ), sizeof(*pri->candidates) ))) goto oom;
        for (i = 0; i < total; i++) refs += 0;
        /* upper bound for qualifier references */
        if (!(pri->qualifier_refs = calloc( max( total * 8, 1 ), sizeof(UINT32) ))) goto oom;
    }

    for (i = 0; i < i2g_total; i++)
    {
        UINT32 size = i2g[i * 2 + 1] < ig_total ? ig[i2g[i * 2 + 1] * 2] : 1;
        UINT32 first = i2g[i * 2 + 1] < ig_total ? ig[i2g[i * 2 + 1] * 2 + 1] : i2g[i * 2 + 1] - ig_total;

        for (k = first; k < first + size; k++)
        {
            UINT32 dec = ii[k * 2], first_cand = ii[k * 2 + 1], item = i2g[i * 2] + (k - first);
            UINT16 set_first = rd16( dec_info + dec * 4 ), set_count = rd16( dec_info + dec * 4 + 2 );

            CHECK( item < item_count );
            pri->items[item].first_candidate = pri->candidate_count;
            pri->items[item].candidate_count = set_count;
            for (j = 0; j < set_count; j++)
            {
                struct pri_candidate *cand = &pri->candidates[pri->candidate_count++];
                UINT16 qs;
                UINT32 n;

                CHECK( set_first + j < idx_count && first_cand + j < cand_count );
                qs = rd16( index_table + (set_first + j) * 2 );
                CHECK( qs < qs_count );
                cand->first_qualifier = pri->qualifier_ref_count;
                cand->qualifier_count = qs_count_arr[qs];
                for (n = 0; n < qs_count_arr[qs]; n++)
                {
                    UINT16 qi = rd16( index_table + (qs_first[qs] + n) * 2 );
                    CHECK( qi < q_count && pri->qualifier_ref_count < pri->candidate_count * 8 + 8 );
                    pri->qualifier_refs[pri->qualifier_ref_count++] = qi;
                }
                cand->value_type = cands[first_cand + j].type;
                if (cands[first_cand + j].kind == 1)
                {
                    UINT32 section = cands[first_cand + j].c, index = cands[first_cand + j].b;
                    const BYTE *d;
                    UINT16 strings, blobs;
                    CHECK( section < count && !memcmp( sections[section].ident, "[mrm_dataitem]", 14 ) );
                    d = sections[section].data;
                    strings = rd16( d + 4 ); blobs = rd16( d + 6 );
                    CHECK( index < (UINT32)strings + blobs );
                    if (index < strings)
                    {
                        cand->data = d + 12 + strings * 4 + blobs * 8 + rd16( d + 12 + index * 4 );
                        cand->size = rd16( d + 12 + index * 4 + 2 );
                    }
                    else
                    {
                        UINT32 bi = index - strings;
                        cand->data = d + 12 + strings * 4 + blobs * 8 + rd32( d + 12 + strings * 4 + bi * 8 );
                        cand->size = rd32( d + 12 + strings * 4 + bi * 8 + 4 );
                    }
                }
                else
                {
                    cand->data = string_data + cands[first_cand + j].b;
                    cand->size = cands[first_cand + j].a;
                }
                CHECK( cand->data >= b && cand->data + cand->size <= end );
            }
        }
    }

    /* drop items without candidates and sort for lookup */
    for (i = j = 0; i < pri->item_count; i++)
    {
        if (!pri->items[i].candidate_count) { free( pri->items[i].name ); continue; }
        pri->items[j++] = pri->items[i];
    }
    pri->item_count = j;
    qsort( pri->items, pri->item_count, sizeof(*pri->items), compare_items );

    TRACE( "map %s: %u items, %u candidates, %u qualifiers.\n", debugstr_w( pri->map_name ),
           pri->item_count, pri->candidate_count, pri->qualifier_count );

    for (i = 0; i < entry_count; i++) free( entries[i].name );
    free( entries ); free( sections ); free( value_types ); free( i2g ); free( ig ); free( ii );
    free( cands ); free( qs_first ); free( qs_count_arr );
    return S_OK;

oom:
    WARN( "out of memory\n" );
fail:
    if (entries) for (i = 0; i < entry_count; i++) free( entries[i].name );
    free( entries ); free( sections ); free( value_types ); free( i2g ); free( ig ); free( ii );
    free( cands ); free( qs_first ); free( qs_count_arr );
    return E_FAIL;
}

static HRESULT pri_load( const WCHAR *path, struct pri_file **out )
{
    struct pri_file *pri;
    LARGE_INTEGER size;
    DWORD read;
    HANDLE file;
    HRESULT hr;

    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32( GetLastError() );
    if (!GetFileSizeEx( file, &size ) || size.QuadPart > 0x10000000 || !(pri = calloc( 1, sizeof(*pri) )))
    {
        CloseHandle( file );
        return E_FAIL;
    }
    pri->size = size.QuadPart;
    if (!(pri->image = malloc( pri->size )) || !ReadFile( file, pri->image, pri->size, &read, NULL ) || read != pri->size)
    {
        CloseHandle( file );
        pri_free( pri );
        return E_FAIL;
    }
    CloseHandle( file );

    if (FAILED(hr = parse_pri( pri )))
    {
        pri_free( pri );
        return hr;
    }
    if ((pri->base_dir = wcsdup( path )))
    {
        WCHAR *slash = wcsrchr( pri->base_dir, '\\' );
        if (slash) *slash = 0;
    }
    *out = pri;
    return S_OK;
}

static const struct pri_item *pri_find( const struct pri_file *pri, const WCHAR *name )
{
    UINT32 lo = 0, hi = pri->item_count;
    while (lo < hi)
    {
        UINT32 mid = (lo + hi) / 2;
        int cmp = wcscmp( pri->items[mid].name, name );
        if (!cmp) return &pri->items[mid];
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

/* Context values used for candidate selection. */
struct match_context
{
    WCHAR values[ARRAY_SIZE(qualifier_names)][LOCALE_NAME_MAX_LENGTH * 4];
    WCHAR languages[16][LOCALE_NAME_MAX_LENGTH];
    UINT32 language_count;
};

static void fill_match_context( IResourceContext *context, struct match_context *ctx )
{
    IObservableMap_HSTRING_HSTRING *observable;
    IMap_HSTRING_HSTRING *map;
    IVectorView_HSTRING *languages;
    UINT32 i, n = 0;

    memset( ctx, 0, sizeof(*ctx) );
    if (SUCCEEDED(IResourceContext_get_QualifierValues( context, &observable )))
    {
        if (SUCCEEDED(IObservableMap_HSTRING_HSTRING_QueryInterface( observable, &IID_IMap_HSTRING_HSTRING, (void **)&map )))
        {
            for (i = 0; i < ARRAY_SIZE(qualifier_names); i++)
            {
                HSTRING key, value;
                if (FAILED(WindowsCreateString( qualifier_names[i], wcslen( qualifier_names[i] ), &key ))) continue;
                if (SUCCEEDED(IMap_HSTRING_HSTRING_Lookup( map, key, &value )))
                {
                    lstrcpynW( ctx->values[i], WindowsGetStringRawBuffer( value, NULL ), ARRAY_SIZE(ctx->values[i]) );
                    WindowsDeleteString( value );
                }
                WindowsDeleteString( key );
            }
            IMap_HSTRING_HSTRING_Release( map );
        }
        IObservableMap_HSTRING_HSTRING_Release( observable );
    }
    if (SUCCEEDED(IResourceContext_get_Languages( context, &languages )))
    {
        IVectorView_HSTRING_get_Size( languages, &n );
        for (i = 0; i < n && ctx->language_count < ARRAY_SIZE(ctx->languages); i++)
        {
            HSTRING value;
            if (FAILED(IVectorView_HSTRING_GetAt( languages, i, &value ))) continue;
            lstrcpynW( ctx->languages[ctx->language_count++], WindowsGetStringRawBuffer( value, NULL ), LOCALE_NAME_MAX_LENGTH );
            WindowsDeleteString( value );
        }
        IVectorView_HSTRING_Release( languages );
    }
    if (!ctx->language_count && ctx->values[0][0])
        lstrcpynW( ctx->languages[ctx->language_count++], ctx->values[0], LOCALE_NAME_MAX_LENGTH );
}

/* Score how well a qualifier value matches the context; 0 means no match. */
static double match_qualifier( const struct pri_qualifier *qual, const struct match_context *ctx )
{
    const WCHAR *ctx_value;
    WCHAR value[256];
    UINT32 i, len = min( qual->value_len, ARRAY_SIZE(value) - 1 );

    memcpy( value, qual->value, len * sizeof(WCHAR) );
    value[len] = 0;

    if (qual->type == 0)
    {
        /* candidate may list several languages separated by ';' */
        double best = 0;
        WCHAR *tok, *next = value;
        while ((tok = next))
        {
            if ((next = wcschr( tok, ';' ))) *next++ = 0;
            for (i = 0; i < ctx->language_count; i++)
            {
                const WCHAR *lang = ctx->languages[i];
                size_t primary = wcscspn( lang, L"-" );
                double weight = 1.0 - i * 0.01, score = 0;
                if (!wcsicmp( tok, lang )) score = 1.0 * weight;
                else if (!wcsnicmp( tok, lang, primary ) && (!tok[primary] || tok[primary] == '-')) score = 0.5 * weight;
                if (score > best) best = score;
            }
        }
        return best;
    }
    if (qual->type >= ARRAY_SIZE(qualifier_names)) return 0;
    ctx_value = ctx->values[qual->type];
    if (qual->type == 2 || qual->type == 4)
    {
        /* numeric: prefer the closest value not below the requested one */
        int want = _wtoi( ctx_value ), have = _wtoi( value );
        if (!want || !have) return 0.1;
        if (have >= want) return 1.0 / (1.0 + (have - want) / 100.0);
        return 0.5 / (1.0 + (want - have) / 100.0);
    }
    return !wcsicmp( value, ctx_value ) ? 1.0 : 0;
}

static const struct pri_candidate *pri_select( const struct pri_file *pri, const struct pri_item *item,
                                               const struct match_context *ctx, BOOL *is_default )
{
    const struct pri_candidate *best = NULL, *fallback = NULL;
    double best_score = -1, fallback_score = -1;
    UINT32 i, j;

    for (i = 0; i < item->candidate_count; i++)
    {
        const struct pri_candidate *cand = &pri->candidates[item->first_candidate + i];
        double score = 0, defaults = 0;
        BOOL match = TRUE, all_default = TRUE;

        for (j = 0; j < cand->qualifier_count; j++)
        {
            const struct pri_qualifier *qual = &pri->qualifiers[pri->qualifier_refs[cand->first_qualifier + j]];
            double s = match_qualifier( qual, ctx );
            if (s <= 0) match = FALSE;
            score += s * (qual->priority + 1);
            if (qual->fallback) defaults += qual->fallback;
            else all_default = FALSE;
        }
        if (match && score > best_score) { best = cand; best_score = score; }
        if (all_default && defaults + score > fallback_score) { fallback = cand; fallback_score = defaults + score; }
    }
    if (is_default) *is_default = !best;
    if (best) return best;
    if (fallback) return fallback;
    return item->candidate_count ? &pri->candidates[item->first_candidate] : NULL;
}

static HRESULT candidate_value_string( const struct pri_file *pri, const struct pri_candidate *cand, HSTRING *out )
{
    WCHAR *buffer;
    SIZE_T len;
    HRESULT hr;

    switch (cand->value_type)
    {
    case VALUE_STRING:
    case VALUE_PATH:
        len = cand->size / sizeof(WCHAR);
        while (len && !((const WCHAR *)cand->data)[len - 1]) len--;
        if (cand->value_type == VALUE_STRING) return WindowsCreateString( (const WCHAR *)cand->data, len, out );
        if (!(buffer = malloc( (wcslen( pri->base_dir ) + len + 2) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        wcscpy( buffer, pri->base_dir );
        wcscat( buffer, L"\\" );
        memcpy( buffer + wcslen( buffer ), cand->data, len * sizeof(WCHAR) );
        buffer[wcslen( pri->base_dir ) + 1 + len] = 0;
        hr = WindowsCreateString( buffer, wcslen( buffer ), out );
        free( buffer );
        return hr;
    case VALUE_ASCII_STRING:
    case VALUE_UTF8_STRING:
    case VALUE_ASCII_PATH:
    case VALUE_UTF8_PATH:
    {
        int n;
        len = cand->size;
        while (len && !cand->data[len - 1]) len--;
        n = MultiByteToWideChar( cand->value_type == VALUE_ASCII_STRING || cand->value_type == VALUE_ASCII_PATH ? CP_ACP : CP_UTF8,
                                 0, (const char *)cand->data, len, NULL, 0 );
        if (!(buffer = malloc( (n + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        MultiByteToWideChar( cand->value_type == VALUE_ASCII_STRING || cand->value_type == VALUE_ASCII_PATH ? CP_ACP : CP_UTF8,
                             0, (const char *)cand->data, len, buffer, n );
        hr = WindowsCreateString( buffer, n, out );
        free( buffer );
        return hr;
    }
    default:
        FIXME( "embedded data candidate as string\n" );
        *out = NULL;
        return E_FAIL;
    }
}

/* Normalise a resource reference into "scope/.../name" relative to the map root. */
static WCHAR *normalise_reference( const WCHAR *prefix, const WCHAR *reference, const WCHAR *map_name )
{
    const WCHAR *r = reference;
    WCHAR *ret, *tmp;
    SIZE_T len;

    if (!wcsnicmp( r, L"ms-resource:", 12 ))
    {
        r += 12;
        if (r[0] == '/' && r[1] == '/')
        {
            r += 2;
            if (map_name && !wcsnicmp( r, map_name, wcslen( map_name ) ) && (!r[wcslen( map_name )] || r[wcslen( map_name )] == '/'))
                r += wcslen( map_name );
            else if (*r != '/')
                while (*r && *r != '/') r++;
        }
        prefix = NULL;
    }
    /* A leading slash addresses the map root, so the subtree prefix must not apply. */
    if (*r == '/' || *r == '\\') prefix = NULL;
    while (*r == '/' || *r == '\\') r++;
    len = (prefix && *prefix ? wcslen( prefix ) + 1 : 0) + wcslen( r );
    if (!(tmp = malloc( (len + 1) * sizeof(WCHAR) ))) return NULL;
    tmp[0] = 0;
    if (prefix && *prefix)
    {
        wcscpy( tmp, prefix );
        wcscat( tmp, L"/" );
    }
    wcscat( tmp, r );
    ret = dup_lower( tmp, wcslen( tmp ) );
    free( tmp );
    return ret;
}

/* Resolve a name; a bare "Foo" or "Scope/Foo" falls back to the Resources scope like MRT. */
static const struct pri_item *pri_lookup( const struct pri_file *pri, const WCHAR *normalised )
{
    const struct pri_item *item;
    WCHAR *alt;

    if ((item = pri_find( pri, normalised ))) return item;
    if (!(alt = malloc( (wcslen( normalised ) + 11) * sizeof(WCHAR) ))) return NULL;
    wcscpy( alt, L"resources/" );
    wcscat( alt, normalised );
    item = pri_find( pri, alt );
    free( alt );
    return item;
}

static struct pri_file *main_pri;
static INIT_ONCE main_pri_once = INIT_ONCE_STATIC_INIT;

static BOOL WINAPI load_main_pri( INIT_ONCE *once, void *param, void **context )
{
    WCHAR path[MAX_PATH + 32];
    UINT32 len = MAX_PATH;
    HRESULT hr;

    if (GetCurrentPackagePath( &len, path ))
    {
        GetModuleFileNameW( NULL, path, MAX_PATH );
        if (wcsrchr( path, '\\' )) *wcsrchr( path, '\\' ) = 0;
    }
    wcscat( path, L"\\resources.pri" );
    if (FAILED(hr = pri_load( path, &main_pri ))) WARN( "failed to load %s, hr %#lx.\n", debugstr_w( path ), hr );
    else TRACE( "loaded %s.\n", debugstr_w( path ) );
    return TRUE;
}

static struct pri_file *get_main_pri( void )
{
    InitOnceExecuteOnce( &main_pri_once, load_main_pri, NULL, NULL );
    return main_pri;
}

/* ResourceCandidate */

struct resource_candidate
{
    IResourceCandidate IResourceCandidate_iface;
    LONG ref;
    const struct pri_file *pri;
    const struct pri_candidate *cand;
    BOOL is_default;
};

static inline struct resource_candidate *impl_from_IResourceCandidate( IResourceCandidate *iface )
{
    return CONTAINING_RECORD( iface, struct resource_candidate, IResourceCandidate_iface );
}

static HRESULT WINAPI candidate_QueryInterface( IResourceCandidate *iface, REFIID iid, void **out )
{
    struct resource_candidate *impl = impl_from_IResourceCandidate( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IResourceCandidate ))
    {
        IResourceCandidate_AddRef( (*out = &impl->IResourceCandidate_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI candidate_AddRef( IResourceCandidate *iface )
{
    return InterlockedIncrement( &impl_from_IResourceCandidate( iface )->ref );
}

static ULONG WINAPI candidate_Release( IResourceCandidate *iface )
{
    struct resource_candidate *impl = impl_from_IResourceCandidate( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI candidate_GetIids( IResourceCandidate *iface, ULONG *iid_count, IID **iids ) { return E_NOTIMPL; }

static HRESULT WINAPI candidate_GetRuntimeClassName( IResourceCandidate *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceCandidate,
                                wcslen( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceCandidate ), class_name );
}

static HRESULT WINAPI candidate_GetTrustLevel( IResourceCandidate *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI candidate_get_Qualifiers( IResourceCandidate *iface, IVectorView_ResourceQualifier **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI candidate_get_IsMatch( IResourceCandidate *iface, boolean *value )
{
    *value = TRUE;
    return S_OK;
}

static HRESULT WINAPI candidate_get_IsMatchAsDefault( IResourceCandidate *iface, boolean *value )
{
    *value = impl_from_IResourceCandidate( iface )->is_default;
    return S_OK;
}

static HRESULT WINAPI candidate_get_IsDefault( IResourceCandidate *iface, boolean *value )
{
    *value = impl_from_IResourceCandidate( iface )->is_default;
    return S_OK;
}

static HRESULT WINAPI candidate_get_ValueAsString( IResourceCandidate *iface, HSTRING *result )
{
    struct resource_candidate *impl = impl_from_IResourceCandidate( iface );
    HRESULT hr = candidate_value_string( impl->pri, impl->cand, result );
    TRACE( "iface %p -> %s, hr %#lx.\n", iface, SUCCEEDED(hr) ? debugstr_hstring( *result ) : "", hr );
    return hr;
}

static HRESULT WINAPI candidate_GetValueAsFileAsync( IResourceCandidate *iface, IAsyncOperation_StorageFile **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    *operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI candidate_GetQualifierValue( IResourceCandidate *iface, HSTRING name, HSTRING *value )
{
    struct resource_candidate *impl = impl_from_IResourceCandidate( iface );
    const WCHAR *str = WindowsGetStringRawBuffer( name, NULL );
    UINT32 i;

    TRACE( "iface %p, name %s.\n", iface, debugstr_hstring( name ) );

    *value = NULL;
    for (i = 0; i < impl->cand->qualifier_count; i++)
    {
        const struct pri_qualifier *qual = &impl->pri->qualifiers[impl->pri->qualifier_refs[impl->cand->first_qualifier + i]];
        if (qual->type < ARRAY_SIZE(qualifier_names) && !wcsicmp( qualifier_names[qual->type], str ))
            return WindowsCreateString( qual->value, qual->value_len, value );
    }
    return E_INVALIDARG;
}

static const struct IResourceCandidateVtbl candidate_vtbl =
{
    candidate_QueryInterface,
    candidate_AddRef,
    candidate_Release,
    candidate_GetIids,
    candidate_GetRuntimeClassName,
    candidate_GetTrustLevel,
    candidate_get_Qualifiers,
    candidate_get_IsMatch,
    candidate_get_IsMatchAsDefault,
    candidate_get_IsDefault,
    candidate_get_ValueAsString,
    candidate_GetValueAsFileAsync,
    candidate_GetQualifierValue,
};

static HRESULT resolve_item( const struct pri_file *pri, const struct pri_item *item, IResourceContext *context,
                             IResourceCandidate **out )
{
    struct resource_candidate *impl;
    struct match_context *ctx;
    IResourceContext *owned = NULL;
    HRESULT hr;

    *out = NULL;
    if (!context)
    {
        if (FAILED(hr = resources_create_context( &owned ))) return hr;
        context = owned;
    }
    if (!(ctx = malloc( sizeof(*ctx) )) || !(impl = calloc( 1, sizeof(*impl) )))
    {
        free( ctx );
        if (owned) IResourceContext_Release( owned );
        return E_OUTOFMEMORY;
    }
    fill_match_context( context, ctx );
    impl->IResourceCandidate_iface.lpVtbl = &candidate_vtbl;
    impl->ref = 1;
    impl->pri = pri;
    impl->cand = pri_select( pri, item, ctx, &impl->is_default );
    free( ctx );
    if (owned) IResourceContext_Release( owned );
    if (!impl->cand)
    {
        free( impl );
        return E_FAIL;
    }
    *out = &impl->IResourceCandidate_iface;
    return S_OK;
}

/* NamedResource */

struct named_resource
{
    INamedResource INamedResource_iface;
    LONG ref;
    const struct pri_file *pri;
    const struct pri_item *item;
};

static inline struct named_resource *impl_from_INamedResource( INamedResource *iface )
{
    return CONTAINING_RECORD( iface, struct named_resource, INamedResource_iface );
}

static HRESULT WINAPI named_QueryInterface( INamedResource *iface, REFIID iid, void **out )
{
    struct named_resource *impl = impl_from_INamedResource( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_INamedResource ))
    {
        INamedResource_AddRef( (*out = &impl->INamedResource_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI named_AddRef( INamedResource *iface )
{
    return InterlockedIncrement( &impl_from_INamedResource( iface )->ref );
}

static ULONG WINAPI named_Release( INamedResource *iface )
{
    struct named_resource *impl = impl_from_INamedResource( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI named_GetIids( INamedResource *iface, ULONG *iid_count, IID **iids ) { return E_NOTIMPL; }

static HRESULT WINAPI named_GetRuntimeClassName( INamedResource *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Resources_Core_NamedResource,
                                wcslen( RuntimeClass_Windows_ApplicationModel_Resources_Core_NamedResource ), class_name );
}

static HRESULT WINAPI named_GetTrustLevel( INamedResource *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI named_get_Uri( INamedResource *iface, IUriRuntimeClass **uri )
{
    FIXME( "iface %p, uri %p stub!\n", iface, uri );
    *uri = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI named_get_Candidates( INamedResource *iface, IVectorView_ResourceCandidate **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI named_Resolve( INamedResource *iface, IResourceCandidate **result )
{
    struct named_resource *impl = impl_from_INamedResource( iface );
    TRACE( "iface %p, result %p.\n", iface, result );
    return resolve_item( impl->pri, impl->item, NULL, result );
}

static HRESULT WINAPI named_ResolveForContext( INamedResource *iface, IResourceContext *context, IResourceCandidate **result )
{
    struct named_resource *impl = impl_from_INamedResource( iface );
    TRACE( "iface %p, context %p, result %p.\n", iface, context, result );
    return resolve_item( impl->pri, impl->item, context, result );
}

static HRESULT WINAPI named_ResolveAll( INamedResource *iface, IVectorView_ResourceCandidate **result )
{
    FIXME( "iface %p, result %p stub!\n", iface, result );
    *result = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI named_ResolveAllForContext( INamedResource *iface, IResourceContext *context,
                                                  IVectorView_ResourceCandidate **result )
{
    FIXME( "iface %p, context %p, result %p stub!\n", iface, context, result );
    *result = NULL;
    return E_NOTIMPL;
}

static const struct INamedResourceVtbl named_vtbl =
{
    named_QueryInterface,
    named_AddRef,
    named_Release,
    named_GetIids,
    named_GetRuntimeClassName,
    named_GetTrustLevel,
    named_get_Uri,
    named_get_Candidates,
    named_Resolve,
    named_ResolveForContext,
    named_ResolveAll,
    named_ResolveAllForContext,
};

/* ResourceMap */

struct resource_map
{
    IResourceMap IResourceMap_iface;
    IMapView_HSTRING_NamedResource IMapView_HSTRING_NamedResource_iface;
    LONG ref;
    const struct pri_file *pri;
    WCHAR *prefix;  /* normalised subtree prefix, empty for the main map */
};

static HRESULT create_resource_map( const struct pri_file *pri, const WCHAR *prefix, IResourceMap **out );

static inline struct resource_map *impl_from_IResourceMap( IResourceMap *iface )
{
    return CONTAINING_RECORD( iface, struct resource_map, IResourceMap_iface );
}

static inline struct resource_map *impl_from_IMapView_HSTRING_NamedResource( IMapView_HSTRING_NamedResource *iface )
{
    return CONTAINING_RECORD( iface, struct resource_map, IMapView_HSTRING_NamedResource_iface );
}

static HRESULT WINAPI map_QueryInterface( IResourceMap *iface, REFIID iid, void **out )
{
    struct resource_map *impl = impl_from_IResourceMap( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IResourceMap ))
    {
        IResourceMap_AddRef( (*out = &impl->IResourceMap_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IMapView_HSTRING_NamedResource ))
    {
        IMapView_HSTRING_NamedResource_AddRef( (*out = &impl->IMapView_HSTRING_NamedResource_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI map_AddRef( IResourceMap *iface )
{
    return InterlockedIncrement( &impl_from_IResourceMap( iface )->ref );
}

static ULONG WINAPI map_Release( IResourceMap *iface )
{
    struct resource_map *impl = impl_from_IResourceMap( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        free( impl->prefix );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI map_GetIids( IResourceMap *iface, ULONG *iid_count, IID **iids ) { return E_NOTIMPL; }

static HRESULT WINAPI map_GetRuntimeClassName( IResourceMap *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceMap,
                                wcslen( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceMap ), class_name );
}

static HRESULT WINAPI map_GetTrustLevel( IResourceMap *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI map_get_Uri( IResourceMap *iface, IUriRuntimeClass **uri )
{
    FIXME( "iface %p, uri %p stub!\n", iface, uri );
    *uri = NULL;
    return E_NOTIMPL;
}

static const struct pri_item *map_find( struct resource_map *impl, HSTRING resource )
{
    const struct pri_item *item = NULL;
    WCHAR *name;

    if (!(name = normalise_reference( impl->prefix, WindowsGetStringRawBuffer( resource, NULL ), impl->pri->map_name ))) return NULL;
    item = pri_lookup( impl->pri, name );
    TRACE( "%s -> %s found %d.\n", debugstr_hstring( resource ), debugstr_w( name ), !!item );
    free( name );
    return item;
}

static HRESULT WINAPI map_GetValueForContext( IResourceMap *iface, HSTRING resource, IResourceContext *context,
                                              IResourceCandidate **value )
{
    struct resource_map *impl = impl_from_IResourceMap( iface );
    const struct pri_item *item;

    TRACE( "iface %p, resource %s, context %p, value %p.\n", iface, debugstr_hstring( resource ), context, value );

    *value = NULL;
    if (!(item = map_find( impl, resource ))) return HRESULT_FROM_WIN32( ERROR_MRM_NAMED_RESOURCE_NOT_FOUND );
    return resolve_item( impl->pri, item, context, value );
}

static HRESULT WINAPI map_GetValue( IResourceMap *iface, HSTRING resource, IResourceCandidate **value )
{
    return map_GetValueForContext( iface, resource, NULL, value );
}

static HRESULT WINAPI map_GetSubtree( IResourceMap *iface, HSTRING reference, IResourceMap **map )
{
    struct resource_map *impl = impl_from_IResourceMap( iface );
    WCHAR *name;
    SIZE_T len;
    HRESULT hr;

    TRACE( "iface %p, reference %s, map %p.\n", iface, debugstr_hstring( reference ), map );

    *map = NULL;
    if (!(name = normalise_reference( impl->prefix, WindowsGetStringRawBuffer( reference, NULL ), impl->pri->map_name )))
        return E_OUTOFMEMORY;
    len = wcslen( name );
    while (len && name[len - 1] == '/') name[--len] = 0;
    hr = create_resource_map( impl->pri, name, map );
    free( name );
    return hr;
}

static const struct IResourceMapVtbl map_vtbl =
{
    map_QueryInterface,
    map_AddRef,
    map_Release,
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    map_get_Uri,
    map_GetValue,
    map_GetValueForContext,
    map_GetSubtree,
};

static HRESULT WINAPI view_QueryInterface( IMapView_HSTRING_NamedResource *iface, REFIID iid, void **out )
{
    return map_QueryInterface( &impl_from_IMapView_HSTRING_NamedResource( iface )->IResourceMap_iface, iid, out );
}

static ULONG WINAPI view_AddRef( IMapView_HSTRING_NamedResource *iface )
{
    return map_AddRef( &impl_from_IMapView_HSTRING_NamedResource( iface )->IResourceMap_iface );
}

static ULONG WINAPI view_Release( IMapView_HSTRING_NamedResource *iface )
{
    return map_Release( &impl_from_IMapView_HSTRING_NamedResource( iface )->IResourceMap_iface );
}

static HRESULT WINAPI view_GetIids( IMapView_HSTRING_NamedResource *iface, ULONG *iid_count, IID **iids ) { return E_NOTIMPL; }

static HRESULT WINAPI view_GetRuntimeClassName( IMapView_HSTRING_NamedResource *iface, HSTRING *class_name )
{
    return map_GetRuntimeClassName( &impl_from_IMapView_HSTRING_NamedResource( iface )->IResourceMap_iface, class_name );
}

static HRESULT WINAPI view_GetTrustLevel( IMapView_HSTRING_NamedResource *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view_Lookup( IMapView_HSTRING_NamedResource *iface, HSTRING key, INamedResource **value )
{
    struct resource_map *impl = impl_from_IMapView_HSTRING_NamedResource( iface );
    struct named_resource *named;
    const struct pri_item *item;

    TRACE( "iface %p, key %s, value %p.\n", iface, debugstr_hstring( key ), value );

    *value = NULL;
    if (!(item = map_find( impl, key ))) return E_BOUNDS;
    if (!(named = calloc( 1, sizeof(*named) ))) return E_OUTOFMEMORY;
    named->INamedResource_iface.lpVtbl = &named_vtbl;
    named->ref = 1;
    named->pri = impl->pri;
    named->item = item;
    *value = &named->INamedResource_iface;
    return S_OK;
}

static HRESULT WINAPI view_get_Size( IMapView_HSTRING_NamedResource *iface, UINT32 *size )
{
    struct resource_map *impl = impl_from_IMapView_HSTRING_NamedResource( iface );
    SIZE_T len = wcslen( impl->prefix );
    UINT32 i, n = 0;

    for (i = 0; i < impl->pri->item_count; i++)
        if (!len || (!wcsncmp( impl->pri->items[i].name, impl->prefix, len ) && impl->pri->items[i].name[len] == '/')) n++;
    *size = n;
    return S_OK;
}

static HRESULT WINAPI view_HasKey( IMapView_HSTRING_NamedResource *iface, HSTRING key, boolean *found )
{
    *found = !!map_find( impl_from_IMapView_HSTRING_NamedResource( iface ), key );
    return S_OK;
}

static HRESULT WINAPI view_Split( IMapView_HSTRING_NamedResource *iface, IMapView_HSTRING_NamedResource **first,
                                  IMapView_HSTRING_NamedResource **second )
{
    FIXME( "iface %p stub!\n", iface );
    *first = *second = NULL;
    return E_NOTIMPL;
}

static const struct IMapView_HSTRING_NamedResourceVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    view_Lookup,
    view_get_Size,
    view_HasKey,
    view_Split,
};

static HRESULT create_resource_map( const struct pri_file *pri, const WCHAR *prefix, IResourceMap **out )
{
    struct resource_map *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IResourceMap_iface.lpVtbl = &map_vtbl;
    impl->IMapView_HSTRING_NamedResource_iface.lpVtbl = &view_vtbl;
    impl->ref = 1;
    impl->pri = pri;
    if (!(impl->prefix = wcsdup( prefix ? prefix : L"" )))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    *out = &impl->IResourceMap_iface;
    return S_OK;
}

struct resource_map_pair
{
    IKeyValuePair_HSTRING_ResourceMap IKeyValuePair_HSTRING_ResourceMap_iface;
    LONG ref;
    HSTRING name;
    IResourceMap *map;
};

typedef IKeyValuePair_HSTRING_ResourceMap map_pair;
typedef IIterator_IKeyValuePair_HSTRING_ResourceMap map_iterator;
typedef IIterable_IKeyValuePair_HSTRING_ResourceMap map_iterable;

struct resource_map_iterator
{
    map_iterator iface;
    LONG ref;
    map_pair *current;
};

struct resource_map_view
{
    IMapView_HSTRING_ResourceMap view;
    map_iterable iterable;
    LONG ref;
    struct resource_map_pair *pair;
};

static BOOL is_collection_iid( REFIID iid, REFIID type )
{
    return IsEqualGUID( iid, type ) || IsEqualGUID( iid, &IID_IUnknown ) ||
           IsEqualGUID( iid, &IID_IInspectable );
}

static HRESULT collection_get_iids( const IID *first, const IID *second, ULONG *count, IID **iids )
{
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( (second ? 2 : 1) * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = *first;
    if (second) (*iids)[1] = *second;
    *count = second ? 2 : 1;
    return S_OK;
}

#define COLLECTION_INSPECTABLE( prefix, type, iid, extra ) \
static HRESULT WINAPI prefix##_GetIids( type *iface, ULONG *count, IID **iids ) \
{ return collection_get_iids( &(iid), (extra), count, iids ); } \
static HRESULT WINAPI prefix##_GetRuntimeClassName( type *iface, HSTRING *name ) \
{ *name = NULL; return S_OK; } \
static HRESULT WINAPI prefix##_GetTrustLevel( type *iface, TrustLevel *level ) \
{ *level = BaseTrust; return S_OK; }

static struct resource_map_pair *impl_from_map_pair( map_pair *iface )
{
    return CONTAINING_RECORD( iface, struct resource_map_pair, IKeyValuePair_HSTRING_ResourceMap_iface );
}

static ULONG WINAPI map_pair_AddRef( map_pair *iface )
{
    return InterlockedIncrement( &impl_from_map_pair( iface )->ref );
}

static ULONG WINAPI map_pair_Release( map_pair *iface )
{
    struct resource_map_pair *pair = impl_from_map_pair( iface );
    ULONG ref = InterlockedDecrement( &pair->ref );

    if (!ref)
    {
        IResourceMap_Release( pair->map );
        WindowsDeleteString( pair->name );
        free( pair );
    }
    return ref;
}

static HRESULT WINAPI map_pair_QueryInterface( map_pair *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!is_collection_iid( iid, &IID_IKeyValuePair_HSTRING_ResourceMap )) return E_NOINTERFACE;
    map_pair_AddRef( (*out = iface) );
    return S_OK;
}

COLLECTION_INSPECTABLE( map_pair, map_pair, IID_IKeyValuePair_HSTRING_ResourceMap, NULL )

static HRESULT WINAPI map_pair_get_Key( map_pair *iface, HSTRING *key )
{
    return WindowsDuplicateString( impl_from_map_pair( iface )->name, key );
}

static HRESULT WINAPI map_pair_get_Value( map_pair *iface, IResourceMap **map )
{
    IResourceMap_AddRef( (*map = impl_from_map_pair( iface )->map) );
    return S_OK;
}

static const IKeyValuePair_HSTRING_ResourceMapVtbl map_pair_vtbl =
{
    map_pair_QueryInterface, map_pair_AddRef, map_pair_Release, map_pair_GetIids,
    map_pair_GetRuntimeClassName, map_pair_GetTrustLevel, map_pair_get_Key, map_pair_get_Value,
};

static struct resource_map_iterator *impl_from_map_iterator( map_iterator *iface )
{
    return CONTAINING_RECORD( iface, struct resource_map_iterator, iface );
}

static ULONG WINAPI map_iterator_AddRef( map_iterator *iface )
{
    return InterlockedIncrement( &impl_from_map_iterator( iface )->ref );
}

static ULONG WINAPI map_iterator_Release( map_iterator *iface )
{
    struct resource_map_iterator *iter = impl_from_map_iterator( iface );
    ULONG ref = InterlockedDecrement( &iter->ref );

    if (!ref)
    {
        if (iter->current) map_pair_Release( iter->current );
        free( iter );
    }
    return ref;
}

static HRESULT WINAPI map_iterator_QueryInterface( map_iterator *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!is_collection_iid( iid, &IID_IIterator_IKeyValuePair_HSTRING_ResourceMap )) return E_NOINTERFACE;
    map_iterator_AddRef( (*out = iface) );
    return S_OK;
}

COLLECTION_INSPECTABLE( map_iterator, map_iterator, IID_IIterator_IKeyValuePair_HSTRING_ResourceMap, NULL )

static HRESULT WINAPI map_iterator_get_Current( map_iterator *iface, map_pair **out )
{
    if (!(*out = impl_from_map_iterator( iface )->current)) return E_BOUNDS;
    map_pair_AddRef( *out );
    return S_OK;
}

static HRESULT WINAPI map_iterator_get_HasCurrent( map_iterator *iface, boolean *current )
{
    *current = !!impl_from_map_iterator( iface )->current;
    return S_OK;
}

static HRESULT WINAPI map_iterator_MoveNext( map_iterator *iface, boolean *current )
{
    struct resource_map_iterator *iter = impl_from_map_iterator( iface );

    if (iter->current) map_pair_Release( iter->current );
    iter->current = NULL;
    *current = FALSE;
    return S_OK;
}

static HRESULT WINAPI map_iterator_GetMany( map_iterator *iface, UINT32 capacity, map_pair **items, UINT32 *actual )
{
    struct resource_map_iterator *iter = impl_from_map_iterator( iface );

    *actual = 0;
    if (capacity && iter->current)
    {
        items[0] = iter->current;
        iter->current = NULL;
        *actual = 1;
    }
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_ResourceMapVtbl map_iterator_vtbl =
{
    map_iterator_QueryInterface, map_iterator_AddRef, map_iterator_Release, map_iterator_GetIids,
    map_iterator_GetRuntimeClassName, map_iterator_GetTrustLevel, map_iterator_get_Current,
    map_iterator_get_HasCurrent, map_iterator_MoveNext, map_iterator_GetMany,
};

static struct resource_map_view *impl_from_maps_view( IMapView_HSTRING_ResourceMap *iface )
{
    return CONTAINING_RECORD( iface, struct resource_map_view, view );
}

static ULONG WINAPI maps_view_AddRef( IMapView_HSTRING_ResourceMap *iface )
{
    return InterlockedIncrement( &impl_from_maps_view( iface )->ref );
}

static ULONG WINAPI maps_view_Release( IMapView_HSTRING_ResourceMap *iface )
{
    struct resource_map_view *view = impl_from_maps_view( iface );
    ULONG ref = InterlockedDecrement( &view->ref );

    if (!ref)
    {
        if (view->pair) map_pair_Release( &view->pair->IKeyValuePair_HSTRING_ResourceMap_iface );
        free( view );
    }
    return ref;
}

static HRESULT WINAPI maps_view_QueryInterface( IMapView_HSTRING_ResourceMap *iface, REFIID iid, void **out )
{
    struct resource_map_view *view = impl_from_maps_view( iface );

    *out = NULL;
    if (is_collection_iid( iid, &IID_IMapView_HSTRING_ResourceMap )) *out = iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_ResourceMap )) *out = &view->iterable;
    else return E_NOINTERFACE;
    maps_view_AddRef( iface );
    return S_OK;
}

COLLECTION_INSPECTABLE( maps_view, IMapView_HSTRING_ResourceMap, IID_IMapView_HSTRING_ResourceMap,
                        &IID_IIterable_IKeyValuePair_HSTRING_ResourceMap )

static HRESULT WINAPI maps_view_HasKey( IMapView_HSTRING_ResourceMap *iface, HSTRING key, boolean *found )
{
    struct resource_map_pair *pair = impl_from_maps_view( iface )->pair;
    INT32 order;
    HRESULT hr;

    *found = FALSE;
    if (!pair) return S_OK;
    if (SUCCEEDED(hr = WindowsCompareStringOrdinal( pair->name, key, &order ))) *found = !order;
    return hr;
}

static HRESULT WINAPI maps_view_Lookup( IMapView_HSTRING_ResourceMap *iface, HSTRING key, IResourceMap **map )
{
    boolean found;
    HRESULT hr;

    *map = NULL;
    if (FAILED(hr = maps_view_HasKey( iface, key, &found ))) return hr;
    if (!found) return E_BOUNDS;
    return map_pair_get_Value( &impl_from_maps_view( iface )->pair->IKeyValuePair_HSTRING_ResourceMap_iface, map );
}

static HRESULT WINAPI maps_view_get_Size( IMapView_HSTRING_ResourceMap *iface, UINT32 *size )
{
    *size = !!impl_from_maps_view( iface )->pair;
    return S_OK;
}

static HRESULT WINAPI maps_view_Split( IMapView_HSTRING_ResourceMap *iface, IMapView_HSTRING_ResourceMap **first,
                                       IMapView_HSTRING_ResourceMap **second )
{
    *first = *second = NULL;
    return S_OK;
}

static const IMapView_HSTRING_ResourceMapVtbl maps_view_vtbl =
{
    maps_view_QueryInterface, maps_view_AddRef, maps_view_Release, maps_view_GetIids,
    maps_view_GetRuntimeClassName, maps_view_GetTrustLevel, maps_view_Lookup, maps_view_get_Size,
    maps_view_HasKey, maps_view_Split,
};

static struct resource_map_view *impl_from_maps_iterable( map_iterable *iface )
{
    return CONTAINING_RECORD( iface, struct resource_map_view, iterable );
}

static HRESULT WINAPI maps_iterable_QueryInterface( map_iterable *iface, REFIID iid, void **out )
{
    return maps_view_QueryInterface( &impl_from_maps_iterable( iface )->view, iid, out );
}

static ULONG WINAPI maps_iterable_AddRef( map_iterable *iface )
{
    return maps_view_AddRef( &impl_from_maps_iterable( iface )->view );
}

static ULONG WINAPI maps_iterable_Release( map_iterable *iface )
{
    return maps_view_Release( &impl_from_maps_iterable( iface )->view );
}

COLLECTION_INSPECTABLE( maps_iterable, map_iterable, IID_IMapView_HSTRING_ResourceMap,
                        &IID_IIterable_IKeyValuePair_HSTRING_ResourceMap )

static HRESULT WINAPI maps_iterable_First( map_iterable *iface, map_iterator **out )
{
    struct resource_map_pair *pair = impl_from_maps_iterable( iface )->pair;
    struct resource_map_iterator *iter;

    *out = NULL;
    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->iface.lpVtbl = &map_iterator_vtbl;
    iter->ref = 1;
    if (pair) map_pair_AddRef( (iter->current = &pair->IKeyValuePair_HSTRING_ResourceMap_iface) );
    *out = &iter->iface;
    return S_OK;
}

static const IIterable_IKeyValuePair_HSTRING_ResourceMapVtbl maps_iterable_vtbl =
{
    maps_iterable_QueryInterface, maps_iterable_AddRef, maps_iterable_Release, maps_iterable_GetIids,
    maps_iterable_GetRuntimeClassName, maps_iterable_GetTrustLevel, maps_iterable_First,
};

/* ResourceManager */

struct resource_manager
{
    IResourceManager IResourceManager_iface;
    IResourceManagerStatics IResourceManagerStatics_iface;
    IActivationFactory IActivationFactory_iface;
};

static inline struct resource_manager *impl_from_IResourceManager( IResourceManager *iface )
{
    return CONTAINING_RECORD( iface, struct resource_manager, IResourceManager_iface );
}

static HRESULT WINAPI manager_QueryInterface( IResourceManager *iface, REFIID iid, void **out )
{
    struct resource_manager *impl = impl_from_IResourceManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IResourceManager ))
    {
        *out = &impl->IResourceManager_iface;
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

/* The manager is a process-wide singleton. */
static ULONG WINAPI manager_AddRef( IResourceManager *iface ) { return 2; }
static ULONG WINAPI manager_Release( IResourceManager *iface ) { return 1; }
static HRESULT WINAPI manager_GetIids( IResourceManager *iface, ULONG *iid_count, IID **iids ) { return E_NOTIMPL; }

static HRESULT WINAPI manager_GetRuntimeClassName( IResourceManager *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceManager,
                                wcslen( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceManager ), class_name );
}

static HRESULT WINAPI manager_GetTrustLevel( IResourceManager *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI manager_get_MainResourceMap( IResourceManager *iface, IResourceMap **value )
{
    struct pri_file *pri = get_main_pri();

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!pri) return HRESULT_FROM_WIN32( ERROR_MRM_MAP_NOT_FOUND );
    return create_resource_map( pri, NULL, value );
}

static HRESULT WINAPI manager_get_AllResourceMaps( IResourceManager *iface, IMapView_HSTRING_ResourceMap **maps )
{
    const struct pri_file *pri = get_main_pri();
    struct resource_map_view *view;
    struct resource_map_pair *pair;
    HRESULT hr = E_OUTOFMEMORY;

    TRACE( "iface %p, maps %p.\n", iface, maps );

    *maps = NULL;
    if (!(view = calloc( 1, sizeof(*view) ))) return E_OUTOFMEMORY;
    view->view.lpVtbl = &maps_view_vtbl;
    view->iterable.lpVtbl = &maps_iterable_vtbl;
    view->ref = 1;
    /* Only the already-loaded main PRI is available without package-graph discovery. */
    if (pri && pri->map_name)
    {
        if (!(pair = calloc( 1, sizeof(*pair) ))) goto failed;
        pair->IKeyValuePair_HSTRING_ResourceMap_iface.lpVtbl = &map_pair_vtbl;
        pair->ref = 1;
        if (FAILED(hr = WindowsCreateString( pri->map_name, wcslen( pri->map_name ), &pair->name )) ||
            FAILED(hr = create_resource_map( pri, NULL, &pair->map )))
        {
            WindowsDeleteString( pair->name );
            free( pair );
            goto failed;
        }
        view->pair = pair;
    }
    *maps = &view->view;
    return S_OK;

failed:
    free( view );
    return hr;
}

static HRESULT WINAPI manager_get_DefaultContext( IResourceManager *iface, IResourceContext **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return resources_create_context( value );
}

static HRESULT WINAPI manager_LoadPriFiles( IResourceManager *iface, IIterable_IStorageFile *files )
{
    FIXME( "iface %p, files %p stub!\n", iface, files );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_UnloadPriFiles( IResourceManager *iface, IIterable_IStorageFile *files )
{
    FIXME( "iface %p, files %p stub!\n", iface, files );
    return E_NOTIMPL;
}

static const struct IResourceManagerVtbl manager_vtbl =
{
    manager_QueryInterface,
    manager_AddRef,
    manager_Release,
    manager_GetIids,
    manager_GetRuntimeClassName,
    manager_GetTrustLevel,
    manager_get_MainResourceMap,
    manager_get_AllResourceMaps,
    manager_get_DefaultContext,
    manager_LoadPriFiles,
    manager_UnloadPriFiles,
};

static inline struct resource_manager *impl_from_IResourceManagerStatics( IResourceManagerStatics *iface )
{
    return CONTAINING_RECORD( iface, struct resource_manager, IResourceManagerStatics_iface );
}

static inline struct resource_manager *manager_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct resource_manager, IActivationFactory_iface );
}

static HRESULT WINAPI mfactory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct resource_manager *impl = manager_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IResourceManagerStatics ))
        *out = &impl->IResourceManagerStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

static ULONG WINAPI mfactory_AddRef( IActivationFactory *iface ) { return 2; }
static ULONG WINAPI mfactory_Release( IActivationFactory *iface ) { return 1; }
static HRESULT WINAPI mfactory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI mfactory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name ) { return E_NOTIMPL; }

static HRESULT WINAPI mfactory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI mfactory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p: ResourceManager is not activatable.\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl mfactory_vtbl =
{
    mfactory_QueryInterface,
    mfactory_AddRef,
    mfactory_Release,
    mfactory_GetIids,
    mfactory_GetRuntimeClassName,
    mfactory_GetTrustLevel,
    mfactory_ActivateInstance,
};

static HRESULT WINAPI mstatics_QueryInterface( IResourceManagerStatics *iface, REFIID iid, void **out )
{
    return mfactory_QueryInterface( &impl_from_IResourceManagerStatics( iface )->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI mstatics_AddRef( IResourceManagerStatics *iface ) { return 2; }
static ULONG WINAPI mstatics_Release( IResourceManagerStatics *iface ) { return 1; }
static HRESULT WINAPI mstatics_GetIids( IResourceManagerStatics *iface, ULONG *iid_count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI mstatics_GetRuntimeClassName( IResourceManagerStatics *iface, HSTRING *class_name ) { return E_NOTIMPL; }

static HRESULT WINAPI mstatics_GetTrustLevel( IResourceManagerStatics *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI mstatics_get_Current( IResourceManagerStatics *iface, IResourceManager **value )
{
    struct resource_manager *impl = impl_from_IResourceManagerStatics( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = &impl->IResourceManager_iface;
    return S_OK;
}

static HRESULT WINAPI mstatics_IsResourceReference( IResourceManagerStatics *iface, HSTRING reference, boolean *is_reference )
{
    TRACE( "iface %p, reference %s.\n", iface, debugstr_hstring( reference ) );
    *is_reference = !wcsnicmp( WindowsGetStringRawBuffer( reference, NULL ), L"ms-resource:", 12 );
    return S_OK;
}

static const struct IResourceManagerStaticsVtbl mstatics_vtbl =
{
    mstatics_QueryInterface,
    mstatics_AddRef,
    mstatics_Release,
    mstatics_GetIids,
    mstatics_GetRuntimeClassName,
    mstatics_GetTrustLevel,
    mstatics_get_Current,
    mstatics_IsResourceReference,
};

static struct resource_manager resource_manager =
{
    {&manager_vtbl},
    {&mstatics_vtbl},
    {&mfactory_vtbl},
};

IActivationFactory *resource_manager_factory = &resource_manager.IActivationFactory_iface;

