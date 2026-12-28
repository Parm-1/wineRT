/* Windows.Data.Xml.Dom.XmlLoadSettings
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#define WIDL_using_Windows_Data_Xml_Dom
#include "xml_private.h"
#include "weakref.h"

struct xml_load_settings
{
    IXmlLoadSettings IXmlLoadSettings_iface;
    struct weak_reference_source weak_source;
    LONG depth;
    LONG prohibit_dtd;
    LONG resolve_externals;
    LONG validate_on_parse;
    LONG whitespace;
};

static struct xml_load_settings *impl_from_IXmlLoadSettings( IXmlLoadSettings *iface )
{
    return CONTAINING_RECORD( iface, struct xml_load_settings, IXmlLoadSettings_iface );
}

static HRESULT WINAPI settings_QueryInterface( IXmlLoadSettings *iface, REFIID iid, void **out )
{
    struct xml_load_settings *impl = impl_from_IXmlLoadSettings( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IXmlLoadSettings ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;

    IXmlLoadSettings_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI settings_AddRef( IXmlLoadSettings *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IXmlLoadSettings( iface )->weak_source );
}

static ULONG WINAPI settings_Release( IXmlLoadSettings *iface )
{
    struct xml_load_settings *impl = impl_from_IXmlLoadSettings( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI settings_GetIids( IXmlLoadSettings *iface, ULONG *count, IID **iids )
{
    const IID *ids[] = {&IID_IXmlLoadSettings};
    return xml_copy_iids( ids, ARRAY_SIZE(ids), count, iids );
}

static HRESULT WINAPI settings_GetRuntimeClassName( IXmlLoadSettings *iface, HSTRING *name )
{
    return xml_class_name( RuntimeClass_Windows_Data_Xml_Dom_XmlLoadSettings, name );
}

static HRESULT WINAPI settings_GetTrustLevel( IXmlLoadSettings *iface, TrustLevel *trust )
{
    return xml_trust_level( trust );
}

#define DEFINE_PROPERTY(name, type, member)                                         \
    static HRESULT WINAPI settings_get_##name( IXmlLoadSettings *iface, type *out ) \
    {                                                                               \
        if (!out) return E_POINTER;                                                 \
        *out = ReadNoFence( &impl_from_IXmlLoadSettings( iface )->member );           \
        return S_OK;                                                                \
    }                                                                               \
    static HRESULT WINAPI settings_put_##name( IXmlLoadSettings *iface, type value ) \
    {                                                                               \
        InterlockedExchange( &impl_from_IXmlLoadSettings( iface )->member, value );  \
        return S_OK;                                                                \
    }

DEFINE_PROPERTY( MaxElementDepth, UINT32, depth )
DEFINE_PROPERTY( ProhibitDtd, boolean, prohibit_dtd )
DEFINE_PROPERTY( ResolveExternals, boolean, resolve_externals )
DEFINE_PROPERTY( ValidateOnParse, boolean, validate_on_parse )
DEFINE_PROPERTY( ElementContentWhiteSpace, boolean, whitespace )

#undef DEFINE_PROPERTY

static const IXmlLoadSettingsVtbl settings_vtbl =
{
    settings_QueryInterface,
    settings_AddRef,
    settings_Release,
    settings_GetIids,
    settings_GetRuntimeClassName,
    settings_GetTrustLevel,
    settings_get_MaxElementDepth,
    settings_put_MaxElementDepth,
    settings_get_ProhibitDtd,
    settings_put_ProhibitDtd,
    settings_get_ResolveExternals,
    settings_put_ResolveExternals,
    settings_get_ValidateOnParse,
    settings_put_ValidateOnParse,
    settings_get_ElementContentWhiteSpace,
    settings_put_ElementContentWhiteSpace,
};

HRESULT xml_settings_create( IInspectable **out )
{
    struct xml_load_settings *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IXmlLoadSettings_iface.lpVtbl = &settings_vtbl;
    impl->depth = XML_DEFAULT_DEPTH;
    impl->prohibit_dtd = TRUE;
    impl->whitespace = TRUE;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)&impl->IXmlLoadSettings_iface )))
    {
        free( impl );
        return hr;
    }
    *out = (IInspectable *)&impl->IXmlLoadSettings_iface;
    return S_OK;
}
