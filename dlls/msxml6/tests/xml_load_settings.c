/* Windows.Data.Xml.Dom.XmlLoadSettings tests
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define COBJMACROS
#define WIDL_using_Windows_Data_Xml_Dom
#include "objbase.h"
#include "inspectable.h"
#include "initguid.h"
#include "windows.data.xml.dom.h"
#include "roapi.h"
#include "winstring.h"
#include "weakreference.h"
#include "wine/test.h"

static HRESULT activate_settings( HSTRING classid, IXmlLoadSettings **settings )
{
    IInspectable *object;
    HRESULT hr;

    if (FAILED(hr = RoActivateInstance( classid, &object ))) return hr;
    hr = IInspectable_QueryInterface( object, &IID_IXmlLoadSettings, (void **)settings );
    IInspectable_Release( object );
    return hr;
}

START_TEST(xml_load_settings)
{
    const WCHAR *name = RuntimeClass_Windows_Data_Xml_Dom_XmlLoadSettings;
    IActivationFactory *factory;
    IInspectable *instance;
    IAgileObject *agile;
    IID *iids;
    ULONG count;
    IXmlLoadSettings *first, *second;
    IWeakReferenceSource *weak_source;
    IWeakReference *weak;
    IInspectable *resolved = NULL;
    HSTRING_HEADER header;
    HSTRING classid, actual_name;
    UINT32 depth = ~0u;
    boolean value = 0xff;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = WindowsCreateStringReference( name, wcslen( name ), &header, &classid );
    ok( hr == S_OK, "WindowsCreateStringReference returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = activate_settings( classid, &first );
    ok( hr == S_OK, "Activation returned %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = RoGetActivationFactory( classid, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "RoGetActivationFactory returned %#lx.\n", hr );
    if (FAILED(hr)) goto release_first;
    hr = IActivationFactory_ActivateInstance( factory, &instance );
    IActivationFactory_Release( factory );
    ok( hr == S_OK, "ActivateInstance returned %#lx.\n", hr );
    if (FAILED(hr)) goto release_first;
    hr = IInspectable_QueryInterface( instance, &IID_IXmlLoadSettings, (void **)&second );
    IInspectable_Release( instance );
    ok( hr == S_OK, "Second activation returned %#lx.\n", hr );
    if (FAILED(hr)) goto release_first;

    ok( first != second, "Factory reused a settings instance.\n" );
    hr = IXmlLoadSettings_QueryInterface( first, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK, "Agile object query returned %#lx.\n", hr );
    if (SUCCEEDED(hr)) IUnknown_Release( (IUnknown *)agile );
    hr = IXmlLoadSettings_GetIids( first, &count, &iids );
    ok( hr == S_OK, "GetIids returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        ok( count == 1 && iids && IsEqualIID( iids, &IID_IXmlLoadSettings ), "Unexpected interfaces (%lu).\n", count );
        CoTaskMemFree( iids );
    }
    hr = IXmlLoadSettings_GetRuntimeClassName( first, &actual_name );
    ok( hr == S_OK, "GetRuntimeClassName returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        ok( !wcscmp( WindowsGetStringRawBuffer( actual_name, NULL ), name ), "Unexpected class name.\n" );
        WindowsDeleteString( actual_name );
    }
    hr = IXmlLoadSettings_get_MaxElementDepth( first, &depth );
    ok( hr == S_OK && depth == 256, "Depth returned %#lx, %u.\n", hr, depth );
    hr = IXmlLoadSettings_get_MaxElementDepth( first, NULL );
    ok( hr == E_POINTER, "Null depth returned %#lx.\n", hr );
    hr = IXmlLoadSettings_put_MaxElementDepth( first, 0 );
    ok( hr == S_OK, "Set depth returned %#lx.\n", hr );
    hr = IXmlLoadSettings_get_MaxElementDepth( first, &depth );
    ok( hr == S_OK && !depth, "Mutated depth returned %#lx, %u.\n", hr, depth );
    hr = IXmlLoadSettings_get_MaxElementDepth( second, &depth );
    ok( hr == S_OK && depth == 256, "Second depth returned %#lx, %u.\n", hr, depth );

#define CHECK_BOOL(property, def, set)                                                     \
    hr = IXmlLoadSettings_get_##property( first, &value );                                  \
    ok( hr == S_OK && value == (def), #property " default returned %#lx, %u.\n", hr, value ); \
    hr = IXmlLoadSettings_get_##property( first, NULL );                                    \
    ok( hr == E_POINTER, #property " null output returned %#lx.\n", hr );                     \
    hr = IXmlLoadSettings_put_##property( first, set );                                     \
    ok( hr == S_OK, #property " setter returned %#lx.\n", hr );                              \
    hr = IXmlLoadSettings_get_##property( first, &value );                                  \
    ok( hr == S_OK && value == (set), #property " set returned %#lx, %u.\n", hr, value );    \
    hr = IXmlLoadSettings_get_##property( second, &value );                                 \
    ok( hr == S_OK && value == (def), #property " separate returned %#lx, %u.\n", hr, value );

    CHECK_BOOL( ProhibitDtd, TRUE, FALSE )
    CHECK_BOOL( ResolveExternals, FALSE, TRUE )
    CHECK_BOOL( ValidateOnParse, FALSE, TRUE )
    CHECK_BOOL( ElementContentWhiteSpace, TRUE, FALSE )
#undef CHECK_BOOL
    IXmlLoadSettings_Release( second );

    hr = IXmlLoadSettings_QueryInterface( first, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK, "Weak source query returned %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak );
        IWeakReferenceSource_Release( weak_source );
        ok( hr == S_OK, "GetWeakReference returned %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IWeakReference_Resolve( weak, &IID_IXmlLoadSettings, &resolved );
            ok( hr == S_OK && resolved == (IInspectable *)first, "Live resolve returned %#lx, %p.\n", hr, resolved );
            if (SUCCEEDED(hr) && resolved) IInspectable_Release( resolved );
            IXmlLoadSettings_Release( first );
            resolved = (void *)0xdeadbeef;
            hr = IWeakReference_Resolve( weak, &IID_IXmlLoadSettings, &resolved );
            ok( hr == S_OK && !resolved, "Dead resolve returned %#lx, %p.\n", hr, resolved );
            if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
            IWeakReference_Release( weak );
            goto done;
        }
    }

release_first:
    IXmlLoadSettings_Release( first );
done:
    RoUninitialize();
}
