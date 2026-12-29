/*
 * Copyright (C) 2023 Mohamad Al-Jaf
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
#define COBJMACROS
#include "initguid.h"
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Media
#define WIDL_using_Windows_Storage_Streams
#include "windows.media.h"
#include "systemmediatransportcontrolsinterop.h"

#include "wine/test.h"

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
}

static void check_interface_GetForWindow( void *media_control_interop_statics, HWND window, const IID *iid )
{
    ISystemMediaTransportControls *media_control_statics = NULL;
    HRESULT hr;

    hr = ISystemMediaTransportControlsInterop_GetForWindow( media_control_interop_statics, window, iid, (void **)&media_control_statics );
    ok( hr == S_OK || broken(hr == 0x80070578) /* Win8 */, "got hr %#lx.\n", hr );
    if (media_control_statics) ISystemMediaTransportControls_Release( media_control_statics );
}

static void test_timeline_properties( ISystemMediaTransportControls2 *controls )
{
    const WCHAR *name = RuntimeClass_Windows_Media_SystemMediaTransportControlsTimelineProperties;
    ISystemMediaTransportControlsTimelineProperties *properties;
    IInspectable *instance;
    HSTRING_HEADER header;
    HSTRING class_name;
    TimeSpan value;
    HRESULT hr;

    hr = WindowsCreateStringReference( name, wcslen(name), &header, &class_name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( class_name, &instance );
    WindowsDeleteString( class_name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IInspectable_QueryInterface( instance, &IID_ISystemMediaTransportControlsTimelineProperties,
            (void **)&properties );
    IInspectable_Release( instance );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    value.Duration = 5000000000LL;
    hr = ISystemMediaTransportControlsTimelineProperties_put_EndTime( properties, value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    value.Duration = 4700000000LL;
    hr = ISystemMediaTransportControlsTimelineProperties_put_MaxSeekTime( properties, value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    value.Duration = 1600000000;
    hr = ISystemMediaTransportControlsTimelineProperties_put_Position( properties, value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls2_UpdateTimelineProperties( controls, properties );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    value.Duration = 0;
    hr = ISystemMediaTransportControlsTimelineProperties_get_Position( properties, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value.Duration == 1600000000, "got position %I64d.\n", value.Duration );
    hr = ISystemMediaTransportControlsTimelineProperties_get_MaxSeekTime( properties, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value.Duration == 4700000000LL, "got maximum %I64d.\n", value.Duration );
    hr = ISystemMediaTransportControlsTimelineProperties_get_EndTime( properties, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value.Duration == 5000000000LL, "got end time %I64d.\n", value.Duration );
    ISystemMediaTransportControlsTimelineProperties_Release( properties );
}

static void test_music_properties( ISystemMediaTransportControlsDisplayUpdater *updater,
        IMusicDisplayProperties *music, IMusicDisplayProperties2 *music2 )
{
    IMusicDisplayProperties3 *music3 = NULL;
    IMusicDisplayProperties *other = NULL;
    MediaPlaybackType type;
    HSTRING_HEADER header;
    HSTRING artist, value;
    UINT32 number;
    HRESULT hr;
    INT32 res;

    hr = WindowsCreateStringReference( L"Various artists", wcslen( L"Various artists" ), &header, &artist );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties_put_AlbumArtist( music, artist );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    value = NULL;
    hr = IMusicDisplayProperties_get_AlbumArtist( music, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties_put_AlbumArtist( music, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCompareStringOrdinal( artist, value, &res );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !res, "got album artist %s.\n", debugstr_hstring( value ) );
    ok( artist != value, "got same HSTRINGs %p, %p.\n", artist, value );
    WindowsDeleteString( value );
    WindowsDeleteString( artist );

    hr = IMusicDisplayProperties2_get_TrackNumber( music2, &number );
    ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties2_put_TrackNumber( music2, 0 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    number = ~0u;
    hr = IMusicDisplayProperties2_get_TrackNumber( music2, &number );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !number, "got track %u.\n", number );
    hr = IMusicDisplayProperties2_put_TrackNumber( music2, 7 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IMusicDisplayProperties_QueryInterface( music, &IID_IMusicDisplayProperties3, (void **)&music3 );
    ok( hr == S_OK || broken(hr == E_NOINTERFACE) /* before Win10 1607 */, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IMusicDisplayProperties3_get_AlbumTrackCount( music3, &number );
        ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "got hr %#lx.\n", hr );
        hr = IMusicDisplayProperties3_put_AlbumTrackCount( music3, 19 );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IMusicDisplayProperties3_get_AlbumTrackCount( music3, &number );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( number == 19, "got count %u.\n", number );
    }

    hr = ISystemMediaTransportControlsDisplayUpdater_put_Type( updater, MediaPlaybackType_Video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControlsDisplayUpdater_get_MusicProperties( updater, &other );
    ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), "got hr %#lx.\n", hr );
    if (other) IMusicDisplayProperties_Release( other );
    hr = IMusicDisplayProperties2_get_TrackNumber( music2, &number );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( number == 7, "got track %u.\n", number );

    hr = ISystemMediaTransportControlsDisplayUpdater_put_Type( updater, MediaPlaybackType_Music );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCreateString( L"id", 2, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControlsDisplayUpdater_put_AppMediaId( updater, value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( value );
    hr = ISystemMediaTransportControlsDisplayUpdater_ClearAll( updater );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControlsDisplayUpdater_get_Type( updater, &type );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( type == MediaPlaybackType_Unknown, "got type %d.\n", type );
    value = NULL;
    hr = ISystemMediaTransportControlsDisplayUpdater_get_AppMediaId( updater, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !WindowsGetStringLen( value ), "got app media id %s.\n", debugstr_hstring( value ) );
    WindowsDeleteString( value );
    other = NULL;
    hr = ISystemMediaTransportControlsDisplayUpdater_get_MusicProperties( updater, &other );
    ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), "got hr %#lx.\n", hr );
    if (other) IMusicDisplayProperties_Release( other );
    hr = IMusicDisplayProperties2_get_TrackNumber( music2, &number );
    ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "got hr %#lx.\n", hr );
    if (music3)
    {
        hr = IMusicDisplayProperties3_get_AlbumTrackCount( music3, &number );
        ok( hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND), "got hr %#lx.\n", hr );
        IMusicDisplayProperties3_Release( music3 );
    }
    value = NULL;
    hr = IMusicDisplayProperties_get_Title( music, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !WindowsGetStringLen( value ), "got title %s.\n", debugstr_hstring( value ) );
    WindowsDeleteString( value );

    hr = ISystemMediaTransportControlsDisplayUpdater_put_Type( updater, MediaPlaybackType_Music );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    other = NULL;
    hr = ISystemMediaTransportControlsDisplayUpdater_get_MusicProperties( updater, &other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( other == music, "got music properties %p, expected %p.\n", other, music );
    if (other) IMusicDisplayProperties_Release( other );
}

static void test_MediaControlStatics(void)
{
    static const WCHAR *media_control_statics_name = L"Windows.Media.SystemMediaTransportControls";
    ISystemMediaTransportControlsInterop *media_control_interop_statics = NULL;
    ISystemMediaTransportControlsDisplayUpdater *display_updater = NULL;
    ISystemMediaTransportControls2 *media_control2 = NULL;
    ISystemMediaTransportControls *media_control_statics = NULL;
    IWeakReferenceSource *weak_reference_source = NULL;
    IWeakReference *weak_reference = NULL;
    IInspectable *resolved = NULL;
    IMusicDisplayProperties2 *music_properties2 = NULL;
    IMusicDisplayProperties *music_properties = NULL;
    IRandomAccessStreamReference *stream_ref;
    MediaPlaybackType playback_type;
    IActivationFactory *factory;
    HSTRING_HEADER header;
    HSTRING str, ret_str;
    HWND window = NULL;
    BOOLEAN value;
    HRESULT hr;
    INT32 res;
    LONG ref;

    hr = WindowsCreateString( media_control_statics_name, wcslen( media_control_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( media_control_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_ISystemMediaTransportControlsInterop, (void **)&media_control_interop_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = ISystemMediaTransportControlsInterop_GetForWindow( media_control_interop_statics, NULL, &IID_ISystemMediaTransportControls, (void **)&media_control_statics );
    ok( hr == E_POINTER || broken(hr == 0x80070578) /* Win8 */, "got hr %#lx.\n", hr );

    window = CreateWindowExA( 0, "static", 0, 0, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, NULL, NULL, GetModuleHandleA( NULL ), 0 );
    ok( window != NULL, "Failed to create a window\n" );
    hr = ISystemMediaTransportControlsInterop_GetForWindow( media_control_interop_statics, window, &IID_ISystemMediaTransportControlsInterop, (void **)&media_control_statics );
    ok( hr == E_NOINTERFACE || broken(hr == 0x80070578) /* Win8 */, "got hr %#lx.\n", hr );

    check_interface_GetForWindow( media_control_interop_statics, window, &IID_IUnknown );
    check_interface_GetForWindow( media_control_interop_statics, window, &IID_IInspectable );
    check_interface_GetForWindow( media_control_interop_statics, window, &IID_IAgileObject );

    hr = ISystemMediaTransportControlsInterop_GetForWindow( media_control_interop_statics, window, &IID_ISystemMediaTransportControls, (void **)&media_control_statics );
    ok( hr == S_OK || broken(hr == 0x80070578) /* Win8 */, "got hr %#lx.\n", hr );
    if (!media_control_statics) goto done;

    hr = ISystemMediaTransportControls_QueryInterface( media_control_statics, &IID_IWeakReferenceSource,
            (void **)&weak_reference_source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (weak_reference_source)
    {
        hr = IWeakReferenceSource_GetWeakReference( weak_reference_source, &weak_reference );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IWeakReferenceSource_Release( weak_reference_source );
    }
    if (weak_reference)
    {
        hr = IWeakReference_Resolve( weak_reference, &IID_ISystemMediaTransportControls, &resolved );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( resolved != NULL, "expected a live media control.\n" );
        if (resolved) IInspectable_Release( resolved );
    }

    hr = ISystemMediaTransportControls_QueryInterface( media_control_statics,
            &IID_ISystemMediaTransportControls2, (void **)&media_control2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (media_control2)
    {
        test_timeline_properties( media_control2 );
        ISystemMediaTransportControls2_Release( media_control2 );
    }

    hr = ISystemMediaTransportControls_put_PlaybackStatus( media_control_statics, -1 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls_put_PlaybackStatus( media_control_statics, 5 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls_put_PlaybackStatus( media_control_statics, MediaPlaybackStatus_Closed );
    ok( hr == S_OK || broken(hr == S_FALSE) /* Win10 1507,1607 */, "got hr %#lx.\n", hr );

    hr = ISystemMediaTransportControls_put_IsPlayEnabled( media_control_statics, FALSE );
    ok( hr == S_OK || broken(hr == S_FALSE) /* Win10 1507,1607 */, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls_put_IsStopEnabled( media_control_statics, FALSE );
    ok( hr == S_OK || broken(hr == S_FALSE) /* Win10 1507,1607 */, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls_put_IsPauseEnabled( media_control_statics, FALSE );
    ok( hr == S_OK || broken(hr == S_FALSE) /* Win10 1507,1607 */, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls_put_IsPreviousEnabled( media_control_statics, FALSE );
    ok( hr == S_OK || broken(hr == S_FALSE) /* Win10 1507,1607 */, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls_put_IsNextEnabled( media_control_statics, FALSE );
    ok( hr == S_OK || broken(hr == S_FALSE) /* Win10 1507,1607 */, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControls_put_IsEnabled( media_control_statics, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    value = TRUE;
    hr = ISystemMediaTransportControls_get_IsPlayEnabled( media_control_statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got value %d.\n", value );

    value = TRUE;
    hr = ISystemMediaTransportControls_get_IsStopEnabled( media_control_statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got value %d.\n", value );

    value = TRUE;
    hr = ISystemMediaTransportControls_get_IsPauseEnabled( media_control_statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got value %d.\n", value );

    value = TRUE;
    hr = ISystemMediaTransportControls_get_IsPreviousEnabled( media_control_statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got value %d.\n", value );

    value = TRUE;
    hr = ISystemMediaTransportControls_get_IsNextEnabled( media_control_statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got value %d.\n", value );

    value = TRUE;
    hr = ISystemMediaTransportControls_get_IsEnabled( media_control_statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got value %d.\n", value );

    hr = ISystemMediaTransportControls_get_DisplayUpdater( media_control_statics, &display_updater );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( display_updater, &IID_IUnknown );
    check_interface( display_updater, &IID_IInspectable );
    check_interface( display_updater, &IID_IAgileObject );

    hr = ISystemMediaTransportControlsDisplayUpdater_put_Type( display_updater, -1 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControlsDisplayUpdater_put_Type( display_updater, 4 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControlsDisplayUpdater_put_Type( display_updater, MediaPlaybackType_Music );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISystemMediaTransportControlsDisplayUpdater_put_Thumbnail( display_updater, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    playback_type = -1;
    hr = ISystemMediaTransportControlsDisplayUpdater_get_Type( display_updater, &playback_type );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( playback_type == MediaPlaybackType_Music, "got playback_type %d.\n", playback_type );

    hr = ISystemMediaTransportControlsDisplayUpdater_Update( display_updater );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = ISystemMediaTransportControlsDisplayUpdater_get_MusicProperties( display_updater, &music_properties );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    stream_ref = (void *)0xdeadbeef;
    hr = ISystemMediaTransportControlsDisplayUpdater_get_Thumbnail( display_updater, &stream_ref );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( stream_ref == NULL, "got stream_ref %p.\n", stream_ref );

    check_interface( music_properties, &IID_IUnknown );
    check_interface( music_properties, &IID_IInspectable );
    check_interface( music_properties, &IID_IAgileObject );

    hr = IMusicDisplayProperties_put_Title( music_properties, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCreateStringReference( L"Wine", wcslen( L"Wine" ), &header, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties_put_Title( music_properties, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties_get_Title( music_properties, &ret_str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCompareStringOrdinal( str, ret_str, &res );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !res, "got string %s.\n", debugstr_hstring( ret_str ) );
    ok( str != ret_str, "got same HSTRINGs %p, %p.\n", str, ret_str );
    WindowsDeleteString( str );
    WindowsDeleteString( ret_str );

    hr = IMusicDisplayProperties_put_Artist( music_properties, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCreateStringReference( L"The Wine Project", wcslen( L"The Wine Project" ), &header, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties_put_Artist( music_properties, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties_get_Artist( music_properties, &ret_str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCompareStringOrdinal( str, ret_str, &res );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !res, "got string %s.\n", debugstr_hstring( ret_str ) );
    ok( str != ret_str, "got same HSTRINGs %p, %p.\n", str, ret_str );
    WindowsDeleteString( str );
    WindowsDeleteString( ret_str );

    hr = IMusicDisplayProperties_QueryInterface( music_properties, &IID_IMusicDisplayProperties2, (void **)&music_properties2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IMusicDisplayProperties2_put_AlbumTitle( music_properties2, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCreateStringReference( L"Wine Hits", wcslen( L"Wine Hits" ), &header, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties2_put_AlbumTitle( music_properties2, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMusicDisplayProperties2_get_AlbumTitle( music_properties2, &ret_str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCompareStringOrdinal( str, ret_str, &res );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !res, "got string %s.\n", debugstr_hstring( ret_str ) );
    ok( str != ret_str, "got same HSTRINGs %p, %p.\n", str, ret_str );
    WindowsDeleteString( str );
    WindowsDeleteString( ret_str );

    test_music_properties( display_updater, music_properties, music_properties2 );

    IMusicDisplayProperties2_Release( music_properties2 );
    IMusicDisplayProperties_Release( music_properties );
    ISystemMediaTransportControlsDisplayUpdater_Release( display_updater );
    ISystemMediaTransportControls_Release( media_control_statics );
    media_control_statics = NULL;
    if (weak_reference)
    {
        resolved = NULL;
        hr = IWeakReference_Resolve( weak_reference, &IID_ISystemMediaTransportControls, &resolved );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( resolved != NULL, "expected the window-owned media control.\n" );
        if (resolved) IInspectable_Release( resolved );

        DestroyWindow( window );
        window = NULL;
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak_reference, &IID_ISystemMediaTransportControls, &resolved );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( resolved == NULL, "got resolved %p.\n", resolved );
        IWeakReference_Release( weak_reference );
    }
done:
    if (window) DestroyWindow( window );
    ref = ISystemMediaTransportControlsInterop_Release( media_control_interop_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

START_TEST(mediacontrol)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_MediaControlStatics();

    RoUninitialize();
}
