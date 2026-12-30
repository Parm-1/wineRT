/* Compare DirectWrite families in a private prefix with only packaged fonts.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <dwrite.h>
#include <stdio.h>

static IDWriteFontFace *get_face(IDWriteFontCollection *collection, const WCHAR *name)
{
    IDWriteFontFace *face = NULL;
    IDWriteFontFamily *family;
    IDWriteFont *font;
    UINT32 index;
    BOOL exists;
    HRESULT hr;

    hr = IDWriteFontCollection_FindFamilyName(collection, name, &index, &exists);
    if (FAILED(hr) || !exists) return NULL;
    if (FAILED(IDWriteFontCollection_GetFontFamily(collection, index, &family))) return NULL;
    hr = IDWriteFontFamily_GetFirstMatchingFont(family, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font);
    if (SUCCEEDED(hr))
    {
        IDWriteFont_CreateFontFace(font, &face);
        IDWriteFont_Release(font);
    }
    IDWriteFontFamily_Release(family);
    return face;
}

int wmain(int argc, WCHAR **argv)
{
    IDWriteFontFace *actual, *expected;
    IDWriteFontCollection *collection;
    IDWriteFactory *factory;
    HRESULT hr;
    int ret = 1;

    if (argc != 2) return 2;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, &IID_IDWriteFactory, (IUnknown **)&factory);
    if (FAILED(hr)) return 1;
    hr = IDWriteFactory_GetSystemFontCollection(factory, &collection, TRUE);
    if (SUCCEEDED(hr))
    {
        actual = get_face(collection, L"Segoe UI");
        expected = get_face(collection, argv[1]);
        if (expected && actual == expected) ret = 0;
        if (expected) IDWriteFontFace_Release(expected);
        if (actual) IDWriteFontFace_Release(actual);
        IDWriteFontCollection_Release(collection);
    }
    IDWriteFactory_Release(factory);
    wprintf(L"Segoe UI and %ls resolve to the same face: %ls\n", argv[1], ret ? L"no" : L"yes");
    return ret;
}
