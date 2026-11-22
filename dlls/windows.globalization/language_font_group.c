/*
 * WinRT Windows.Globalization.Fonts implementation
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

#define WIDL_using_Windows_UI_Text
#include "windows.ui.text.h"
#define WIDL_using_Windows_Globalization_Fonts
#include "windows.globalization.fonts.h"

WINE_DEFAULT_DEBUG_CHANNEL(locale);

struct language_font_description
{
    const WCHAR *family;
    UINT16 weight;
};

static const struct language_font_description en_us_fonts[] =
{
    {L"Segoe UI", 350},
    {L"Segoe UI", 300},
    {L"Segoe UI", 300},
    {L"Segoe UI", 400},
    {L"Segoe UI", 600},
    {L"Cambria", 400},
    {L"Calibri", 400},
    {L"Cambria", 400},
    {L"Consolas", 400},
    {L"Verdana", 400},
    {L"Georgia", 400},
};

struct language_font
{
    ILanguageFont ILanguageFont_iface;
    LONG ref;
    const struct language_font_description *description;
};

static inline struct language_font *impl_from_ILanguageFont( ILanguageFont *iface )
{
    return CONTAINING_RECORD( iface, struct language_font, ILanguageFont_iface );
}

static HRESULT font_get_iids( REFIID iid, ULONG *count, IID **iids )
{
    IID *result;

    if (!count || !iids) return E_POINTER;
    *count = 0;
    *iids = NULL;
    if (!(result = CoTaskMemAlloc( sizeof(*result) ))) return E_OUTOFMEMORY;
    result[0] = *iid;
    *count = 1;
    *iids = result;
    return S_OK;
}

static HRESULT font_get_class_name( const WCHAR *name, HSTRING *class_name )
{
    if (!class_name) return E_POINTER;
    *class_name = NULL;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI language_font_QueryInterface( ILanguageFont *iface, REFIID iid, void **out )
{
    struct language_font *impl = impl_from_ILanguageFont( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ILanguageFont ))
    {
        *out = &impl->ILanguageFont_iface;
        ILanguageFont_AddRef( *out );
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI language_font_AddRef( ILanguageFont *iface )
{
    struct language_font *impl = impl_from_ILanguageFont( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI language_font_Release( ILanguageFont *iface )
{
    struct language_font *impl = impl_from_ILanguageFont( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI language_font_GetIids( ILanguageFont *iface, ULONG *count, IID **iids )
{
    TRACE( "iface %p, count %p, iids %p.\n", iface, count, iids );
    return font_get_iids( &IID_ILanguageFont, count, iids );
}

static HRESULT WINAPI language_font_GetRuntimeClassName( ILanguageFont *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Globalization.Fonts.LanguageFont";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return font_get_class_name( name, class_name );
}

static HRESULT WINAPI language_font_GetTrustLevel( ILanguageFont *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI language_font_get_FontFamily( ILanguageFont *iface, HSTRING *value )
{
    struct language_font *impl = impl_from_ILanguageFont( iface );
    if (!value) return E_POINTER;
    *value = NULL;
    return WindowsCreateString( impl->description->family, wcslen( impl->description->family ), value );
}

static HRESULT WINAPI language_font_get_FontWeight( ILanguageFont *iface, FontWeight *value )
{
    struct language_font *impl = impl_from_ILanguageFont( iface );
    if (!value) return E_POINTER;
    value->Weight = impl->description->weight;
    return S_OK;
}

static HRESULT WINAPI language_font_get_FontStretch( ILanguageFont *iface, FontStretch *value )
{
    if (!value) return E_POINTER;
    *value = (FontStretch)5;
    return S_OK;
}

static HRESULT WINAPI language_font_get_FontStyle( ILanguageFont *iface, FontStyle *value )
{
    if (!value) return E_POINTER;
    *value = (FontStyle)0;
    return S_OK;
}

static HRESULT WINAPI language_font_get_ScaleFactor( ILanguageFont *iface, DOUBLE *value )
{
    if (!value) return E_POINTER;
    *value = 100.0;
    return S_OK;
}

static const ILanguageFontVtbl language_font_vtbl =
{
    language_font_QueryInterface,
    language_font_AddRef,
    language_font_Release,
    language_font_GetIids,
    language_font_GetRuntimeClassName,
    language_font_GetTrustLevel,
    language_font_get_FontFamily,
    language_font_get_FontWeight,
    language_font_get_FontStretch,
    language_font_get_FontStyle,
    language_font_get_ScaleFactor,
};

struct language_font_group
{
    ILanguageFontGroup ILanguageFontGroup_iface;
    LONG ref;
    ILanguageFont *fonts[ARRAY_SIZE(en_us_fonts)];
};

static inline struct language_font_group *impl_from_ILanguageFontGroup( ILanguageFontGroup *iface )
{
    return CONTAINING_RECORD( iface, struct language_font_group, ILanguageFontGroup_iface );
}

static HRESULT WINAPI language_font_group_QueryInterface( ILanguageFontGroup *iface, REFIID iid, void **out )
{
    struct language_font_group *impl = impl_from_ILanguageFontGroup( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ILanguageFontGroup ))
    {
        *out = &impl->ILanguageFontGroup_iface;
        ILanguageFontGroup_AddRef( *out );
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI language_font_group_AddRef( ILanguageFontGroup *iface )
{
    struct language_font_group *impl = impl_from_ILanguageFontGroup( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI language_font_group_Release( ILanguageFontGroup *iface )
{
    struct language_font_group *impl = impl_from_ILanguageFontGroup( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    unsigned int i;

    if (!ref)
    {
        for (i = 0; i < ARRAY_SIZE(impl->fonts); ++i)
            if (impl->fonts[i]) ILanguageFont_Release( impl->fonts[i] );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI language_font_group_GetIids( ILanguageFontGroup *iface, ULONG *count, IID **iids )
{
    TRACE( "iface %p, count %p, iids %p.\n", iface, count, iids );
    return font_get_iids( &IID_ILanguageFontGroup, count, iids );
}

static HRESULT WINAPI language_font_group_GetRuntimeClassName( ILanguageFontGroup *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Globalization.Fonts.LanguageFontGroup";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return font_get_class_name( name, class_name );
}

static HRESULT WINAPI language_font_group_GetTrustLevel( ILanguageFontGroup *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT language_font_group_get_font( ILanguageFontGroup *iface, unsigned int index, ILanguageFont **value )
{
    struct language_font_group *impl = impl_from_ILanguageFontGroup( iface );

    if (!value) return E_POINTER;
    *value = NULL;
    if (index >= ARRAY_SIZE(impl->fonts)) return E_INVALIDARG;
    *value = impl->fonts[index];
    ILanguageFont_AddRef( *value );
    return S_OK;
}

#define DEFINE_LANGUAGE_FONT_GROUP_GETTER(name, index) \
    static HRESULT WINAPI language_font_group_get_##name( ILanguageFontGroup *iface, ILanguageFont **value ) \
    { \
        return language_font_group_get_font( iface, index, value ); \
    }

DEFINE_LANGUAGE_FONT_GROUP_GETTER( UITextFont, 0 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( UIHeadingFont, 1 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( UITitleFont, 2 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( UICaptionFont, 3 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( UINotificationHeadingFont, 4 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( TraditionalDocumentFont, 5 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( ModernDocumentFont, 6 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( DocumentHeadingFont, 7 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( FixedWidthTextFont, 8 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( DocumentAlternate1Font, 9 )
DEFINE_LANGUAGE_FONT_GROUP_GETTER( DocumentAlternate2Font, 10 )

static const ILanguageFontGroupVtbl language_font_group_vtbl =
{
    language_font_group_QueryInterface,
    language_font_group_AddRef,
    language_font_group_Release,
    language_font_group_GetIids,
    language_font_group_GetRuntimeClassName,
    language_font_group_GetTrustLevel,
    language_font_group_get_UITextFont,
    language_font_group_get_UIHeadingFont,
    language_font_group_get_UITitleFont,
    language_font_group_get_UICaptionFont,
    language_font_group_get_UINotificationHeadingFont,
    language_font_group_get_TraditionalDocumentFont,
    language_font_group_get_ModernDocumentFont,
    language_font_group_get_DocumentHeadingFont,
    language_font_group_get_FixedWidthTextFont,
    language_font_group_get_DocumentAlternate1Font,
    language_font_group_get_DocumentAlternate2Font,
};

struct language_font_factory
{
    IActivationFactory IActivationFactory_iface;
    ILanguageFontGroupFactory ILanguageFontGroupFactory_iface;
    LONG ref;
};

static struct language_font_factory language_font_factory;

static inline struct language_font_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct language_font_factory, IActivationFactory_iface );
}

static inline struct language_font_factory *impl_from_ILanguageFontGroupFactory( ILanguageFontGroupFactory *iface )
{
    return CONTAINING_RECORD( iface, struct language_font_factory, ILanguageFontGroupFactory_iface );
}

static ULONG language_font_factory_addref( struct language_font_factory *impl )
{
    return InterlockedIncrement( &impl->ref );
}

static ULONG language_font_factory_release( struct language_font_factory *impl )
{
    return InterlockedDecrement( &impl->ref );
}

static HRESULT language_font_factory_query_interface( struct language_font_factory *impl, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_ILanguageFontGroupFactory))
        *out = &impl->ILanguageFontGroupFactory_iface;
    else
        return E_NOINTERFACE;

    language_font_factory_addref( impl );
    return S_OK;
}

static HRESULT WINAPI language_font_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    return language_font_factory_query_interface( impl_from_IActivationFactory( iface ), iid, out );
}

static ULONG WINAPI language_font_factory_AddRef( IActivationFactory *iface )
{
    return language_font_factory_addref( impl_from_IActivationFactory( iface ) );
}

static ULONG WINAPI language_font_factory_Release( IActivationFactory *iface )
{
    return language_font_factory_release( impl_from_IActivationFactory( iface ) );
}

static HRESULT WINAPI language_font_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    TRACE( "iface %p, count %p, iids %p.\n", iface, count, iids );
    return font_get_iids( &IID_ILanguageFontGroupFactory, count, iids );
}

static HRESULT WINAPI language_font_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Globalization.Fonts.LanguageFontGroup";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return font_get_class_name( name, class_name );
}

static HRESULT WINAPI language_font_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI language_font_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    if (!instance) return E_POINTER;
    *instance = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl language_font_activation_factory_vtbl =
{
    language_font_factory_QueryInterface,
    language_font_factory_AddRef,
    language_font_factory_Release,
    language_font_factory_GetIids,
    language_font_factory_GetRuntimeClassName,
    language_font_factory_GetTrustLevel,
    language_font_factory_ActivateInstance,
};

static HRESULT WINAPI language_font_group_factory_QueryInterface( ILanguageFontGroupFactory *iface, REFIID iid, void **out )
{
    return language_font_factory_query_interface( impl_from_ILanguageFontGroupFactory( iface ), iid, out );
}

static ULONG WINAPI language_font_group_factory_AddRef( ILanguageFontGroupFactory *iface )
{
    return language_font_factory_addref( impl_from_ILanguageFontGroupFactory( iface ) );
}

static ULONG WINAPI language_font_group_factory_Release( ILanguageFontGroupFactory *iface )
{
    return language_font_factory_release( impl_from_ILanguageFontGroupFactory( iface ) );
}

static HRESULT WINAPI language_font_group_factory_GetIids( ILanguageFontGroupFactory *iface, ULONG *count, IID **iids )
{
    TRACE( "iface %p, count %p, iids %p.\n", iface, count, iids );
    return font_get_iids( &IID_ILanguageFontGroupFactory, count, iids );
}

static HRESULT WINAPI language_font_group_factory_GetRuntimeClassName( ILanguageFontGroupFactory *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Globalization.Fonts.LanguageFontGroup";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return font_get_class_name( name, class_name );
}

static HRESULT WINAPI language_font_group_factory_GetTrustLevel( ILanguageFontGroupFactory *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static BOOL language_tag_matches( HSTRING tag, const WCHAR *expected )
{
    UINT32 length;
    const WCHAR *value = WindowsGetStringRawBuffer( tag, &length );
    size_t expected_length = wcslen( expected );

    return value && length == expected_length && !memcmp( value, expected, length * sizeof(WCHAR) );
}

static const struct language_font_description *language_font_group_lookup( HSTRING tag )
{
    if (language_tag_matches( tag, L"en-US" ) || language_tag_matches( tag, L"en" ) ||
        language_tag_matches( tag, L"Latn" ) || language_tag_matches( tag, L"en-CA" ) ||
        language_tag_matches( tag, L"fr-CA" ) || language_tag_matches( tag, L"fr-FR" ))
        return en_us_fonts;
    return NULL;
}

static HRESULT WINAPI language_font_group_factory_CreateLanguageFontGroup(
        ILanguageFontGroupFactory *iface, HSTRING tag, ILanguageFontGroup **value )
{
    const struct language_font_description *descriptions;
    struct language_font_group *group;
    unsigned int i;

    TRACE( "iface %p, tag %s, value %p.\n", iface, debugstr_hstring( tag ), value );
    if (!value) return E_POINTER;
    *value = NULL;

    if (!(descriptions = language_font_group_lookup( tag )))
        return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
    if (!(group = calloc( 1, sizeof(*group) ))) return E_OUTOFMEMORY;

    group->ILanguageFontGroup_iface.lpVtbl = &language_font_group_vtbl;
    group->ref = 1;
    for (i = 0; i < ARRAY_SIZE(group->fonts); ++i)
    {
        struct language_font *font;

        if (!(font = calloc( 1, sizeof(*font) )))
        {
            ILanguageFontGroup_Release( &group->ILanguageFontGroup_iface );
            return E_OUTOFMEMORY;
        }
        font->ILanguageFont_iface.lpVtbl = &language_font_vtbl;
        font->ref = 1;
        font->description = &descriptions[i];
        group->fonts[i] = &font->ILanguageFont_iface;
    }

    *value = &group->ILanguageFontGroup_iface;
    return S_OK;
}

static const ILanguageFontGroupFactoryVtbl language_font_group_factory_vtbl =
{
    language_font_group_factory_QueryInterface,
    language_font_group_factory_AddRef,
    language_font_group_factory_Release,
    language_font_group_factory_GetIids,
    language_font_group_factory_GetRuntimeClassName,
    language_font_group_factory_GetTrustLevel,
    language_font_group_factory_CreateLanguageFontGroup,
};

static struct language_font_factory language_font_factory =
{
    {&language_font_activation_factory_vtbl},
    {&language_font_group_factory_vtbl},
    1,
};

IActivationFactory *language_font_group_factory = &language_font_factory.IActivationFactory_iface;
