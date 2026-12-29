/* WinRT Windows.Media.MediaControl Implementation
 *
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

#include "initguid.h"
#include "private.h"
#include "weakref.h"

#include "wine/debug.h"
#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediacontrol);

static EventRegistrationToken dummy_token = {.value = 0xdeadbeef};

struct media_control_statics
{
    IActivationFactory IActivationFactory_iface;
    ISystemMediaTransportControlsInterop ISystemMediaTransportControlsInterop_iface;
    LONG ref;
};

static inline struct media_control_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct media_control_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct media_control_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_ISystemMediaTransportControlsInterop ))
    {
        *out = &impl->ISystemMediaTransportControlsInterop_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct media_control_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct media_control_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

struct music_properties
{
    IMusicDisplayProperties IMusicDisplayProperties_iface;
    IMusicDisplayProperties2 IMusicDisplayProperties2_iface;
    IMusicDisplayProperties3 IMusicDisplayProperties3_iface;
    LONG ref;

    SRWLOCK lock;
    UINT32 track_number;
    UINT32 album_track_count;
    BOOL has_track_number;
    BOOL has_album_track_count;
    HSTRING album_artist;
    HSTRING album_title;
    HSTRING artist;
    HSTRING title;
};

static inline struct music_properties *impl_from_IMusicDisplayProperties( IMusicDisplayProperties *iface )
{
    return CONTAINING_RECORD( iface, struct music_properties, IMusicDisplayProperties_iface );
}

static HRESULT WINAPI music_properties_QueryInterface( IMusicDisplayProperties *iface, REFIID iid, void **out )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMusicDisplayProperties ))
        *out = &impl->IMusicDisplayProperties_iface;
    else if (IsEqualGUID( iid, &IID_IMusicDisplayProperties2 ))
        *out = &impl->IMusicDisplayProperties2_iface;
    else if (IsEqualGUID( iid, &IID_IMusicDisplayProperties3 ))
        *out = &impl->IMusicDisplayProperties3_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI music_properties_AddRef( IMusicDisplayProperties *iface )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static void music_properties_clear( struct music_properties *impl )
{
    WindowsDeleteString( impl->album_artist );
    WindowsDeleteString( impl->album_title );
    WindowsDeleteString( impl->artist );
    WindowsDeleteString( impl->title );
    impl->album_artist = impl->album_title = impl->artist = impl->title = NULL;
    impl->has_track_number = impl->has_album_track_count = FALSE;
}

static ULONG WINAPI music_properties_Release( IMusicDisplayProperties *iface )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        music_properties_clear( impl );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI music_properties_GetIids( IMusicDisplayProperties *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI music_properties_GetRuntimeClassName( IMusicDisplayProperties *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI music_properties_GetTrustLevel( IMusicDisplayProperties *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT get_string_property( SRWLOCK *lock, HSTRING *field, HSTRING *value )
{
    HRESULT hr;

    if (!value) return E_POINTER;
    AcquireSRWLockShared( lock );
    hr = WindowsDuplicateString( *field, value );
    ReleaseSRWLockShared( lock );
    return hr;
}

static HRESULT put_string_property( SRWLOCK *lock, HSTRING *field, HSTRING value )
{
    HSTRING replacement, previous;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &replacement ))) return hr;
    AcquireSRWLockExclusive( lock );
    previous = *field;
    *field = replacement;
    ReleaseSRWLockExclusive( lock );
    WindowsDeleteString( previous );
    return S_OK;
}

static HRESULT WINAPI music_properties_get_Title( IMusicDisplayProperties *iface, HSTRING *value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_string_property( &impl->lock, &impl->title, value );
}

static HRESULT WINAPI music_properties_put_Title( IMusicDisplayProperties *iface, HSTRING value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_string_property( &impl->lock, &impl->title, value );
}

static HRESULT WINAPI music_properties_get_AlbumArtist( IMusicDisplayProperties *iface, HSTRING *value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_string_property( &impl->lock, &impl->album_artist, value );
}

static HRESULT WINAPI music_properties_put_AlbumArtist( IMusicDisplayProperties *iface, HSTRING value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_string_property( &impl->lock, &impl->album_artist, value );
}

static HRESULT WINAPI music_properties_get_Artist( IMusicDisplayProperties *iface, HSTRING *value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_string_property( &impl->lock, &impl->artist, value );
}

static HRESULT WINAPI music_properties_put_Artist( IMusicDisplayProperties *iface, HSTRING value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_string_property( &impl->lock, &impl->artist, value );
}

static const IMusicDisplayPropertiesVtbl music_properties_vtbl =
{
    music_properties_QueryInterface,
    music_properties_AddRef,
    music_properties_Release,
    /* IInspectable methods */
    music_properties_GetIids,
    music_properties_GetRuntimeClassName,
    music_properties_GetTrustLevel,
    /* IMusicDisplayProperties methods */
    music_properties_get_Title,
    music_properties_put_Title,
    music_properties_get_AlbumArtist,
    music_properties_put_AlbumArtist,
    music_properties_get_Artist,
    music_properties_put_Artist,
};

DEFINE_IINSPECTABLE( music_properties2, IMusicDisplayProperties2, struct music_properties, IMusicDisplayProperties_iface )

static HRESULT STDMETHODCALLTYPE music_properties2_get_AlbumTitle( IMusicDisplayProperties2 *iface, HSTRING *value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_string_property( &impl->lock, &impl->album_title, value );
}

static HRESULT STDMETHODCALLTYPE music_properties2_put_AlbumTitle( IMusicDisplayProperties2 *iface, HSTRING value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_string_property( &impl->lock, &impl->album_title, value );
}

static HRESULT WINAPI music_properties2_get_TrackNumber( IMusicDisplayProperties2 *iface, UINT32 *value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = impl->has_track_number ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (SUCCEEDED(hr)) *value = impl->track_number;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI music_properties2_put_TrackNumber( IMusicDisplayProperties2 *iface, UINT32 value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties2( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    AcquireSRWLockExclusive( &impl->lock );
    impl->track_number = value;
    impl->has_track_number = TRUE;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE music_properties2_get_Genres( IMusicDisplayProperties2 *iface, IVector_HSTRING **value )
{
    FIXME( "iface %p, value %p stub\n", iface, value );
    return E_NOTIMPL;
}

static const struct IMusicDisplayProperties2Vtbl music_properties2_vtbl =
{
    music_properties2_QueryInterface,
    music_properties2_AddRef,
    music_properties2_Release,
    /* IInspectable methods */
    music_properties2_GetIids,
    music_properties2_GetRuntimeClassName,
    music_properties2_GetTrustLevel,
    /* IMusicDisplayProperties2 methods */
    music_properties2_get_AlbumTitle,
    music_properties2_put_AlbumTitle,
    music_properties2_get_TrackNumber,
    music_properties2_put_TrackNumber,
    music_properties2_get_Genres,
};

DEFINE_IINSPECTABLE( music_properties3, IMusicDisplayProperties3, struct music_properties, IMusicDisplayProperties_iface )

static HRESULT WINAPI music_properties3_get_AlbumTrackCount( IMusicDisplayProperties3 *iface, UINT32 *value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties3( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = impl->has_album_track_count ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (SUCCEEDED(hr)) *value = impl->album_track_count;
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI music_properties3_put_AlbumTrackCount( IMusicDisplayProperties3 *iface, UINT32 value )
{
    struct music_properties *impl = impl_from_IMusicDisplayProperties3( iface );

    TRACE( "iface %p, value %u.\n", iface, value );
    AcquireSRWLockExclusive( &impl->lock );
    impl->album_track_count = value;
    impl->has_album_track_count = TRUE;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static const IMusicDisplayProperties3Vtbl music_properties3_vtbl =
{
    music_properties3_QueryInterface,
    music_properties3_AddRef,
    music_properties3_Release,
    music_properties3_GetIids,
    music_properties3_GetRuntimeClassName,
    music_properties3_GetTrustLevel,
    music_properties3_get_AlbumTrackCount,
    music_properties3_put_AlbumTrackCount,
};

struct display_updater
{
    ISystemMediaTransportControlsDisplayUpdater ISystemMediaTransportControlsDisplayUpdater_iface;
    LONG ref;

    MediaPlaybackType playback_type;
    SRWLOCK property_lock;
    HSTRING app_media_id;
    struct music_properties *music;
};

static inline struct display_updater *impl_from_ISystemMediaTransportControlsDisplayUpdater( ISystemMediaTransportControlsDisplayUpdater *iface )
{
    return CONTAINING_RECORD( iface, struct display_updater, ISystemMediaTransportControlsDisplayUpdater_iface );
}

static HRESULT WINAPI display_updater_QueryInterface( ISystemMediaTransportControlsDisplayUpdater *iface, REFIID iid, void **out )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ISystemMediaTransportControlsDisplayUpdater ))
    {
        *out = &impl->ISystemMediaTransportControlsDisplayUpdater_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI display_updater_AddRef( ISystemMediaTransportControlsDisplayUpdater *iface )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI display_updater_Release( ISystemMediaTransportControlsDisplayUpdater *iface )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->music) IMusicDisplayProperties_Release( &impl->music->IMusicDisplayProperties_iface );
        WindowsDeleteString( impl->app_media_id );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI display_updater_GetIids( ISystemMediaTransportControlsDisplayUpdater *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_updater_GetRuntimeClassName( ISystemMediaTransportControlsDisplayUpdater *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_updater_GetTrustLevel( ISystemMediaTransportControlsDisplayUpdater *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_updater_get_Type( ISystemMediaTransportControlsDisplayUpdater *iface, MediaPlaybackType *value )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    AcquireSRWLockShared( &impl->property_lock );
    *value = impl->playback_type;
    ReleaseSRWLockShared( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI display_updater_put_Type( ISystemMediaTransportControlsDisplayUpdater *iface, MediaPlaybackType value )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    if (value < MediaPlaybackType_Unknown || value > MediaPlaybackType_Image) return E_INVALIDARG;
    AcquireSRWLockExclusive( &impl->property_lock );
    impl->playback_type = value;
    ReleaseSRWLockExclusive( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI display_updater_get_AppMediaId( ISystemMediaTransportControlsDisplayUpdater *iface, HSTRING *value )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return get_string_property( &impl->property_lock, &impl->app_media_id, value );
}

static HRESULT WINAPI display_updater_put_AppMediaId( ISystemMediaTransportControlsDisplayUpdater *iface, HSTRING value )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return put_string_property( &impl->property_lock, &impl->app_media_id, value );
}

static HRESULT WINAPI display_updater_get_Thumbnail( ISystemMediaTransportControlsDisplayUpdater *iface, IRandomAccessStreamReference **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );

    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI display_updater_put_Thumbnail( ISystemMediaTransportControlsDisplayUpdater *iface, IRandomAccessStreamReference *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return S_OK;
}

static HRESULT WINAPI display_updater_get_MusicProperties( ISystemMediaTransportControlsDisplayUpdater *iface, IMusicDisplayProperties **value )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );
    struct music_properties *music;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;

    *value = NULL;
    AcquireSRWLockExclusive( &impl->property_lock );
    if (impl->playback_type != MediaPlaybackType_Music)
    {
        hr = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        goto done;
    }

    if (!(music = impl->music))
    {
        if (!(music = calloc( 1, sizeof(*music) )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        music->IMusicDisplayProperties_iface.lpVtbl = &music_properties_vtbl;
        music->IMusicDisplayProperties2_iface.lpVtbl = &music_properties2_vtbl;
        music->IMusicDisplayProperties3_iface.lpVtbl = &music_properties3_vtbl;
        InitializeSRWLock( &music->lock );
        music->ref = 1;
        impl->music = music;
    }
    *value = &music->IMusicDisplayProperties_iface;
    IMusicDisplayProperties_AddRef( *value );

done:
    ReleaseSRWLockExclusive( &impl->property_lock );
    return hr;
}

static HRESULT WINAPI display_updater_get_VideoProperties( ISystemMediaTransportControlsDisplayUpdater *iface, __x_ABI_CWindows_CMedia_CIVideoDisplayProperties **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_updater_get_ImageProperties( ISystemMediaTransportControlsDisplayUpdater *iface, __x_ABI_CWindows_CMedia_CIImageDisplayProperties **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_updater_CopyFromFileAsync( ISystemMediaTransportControlsDisplayUpdater *iface, MediaPlaybackType type, IStorageFile *source,
    IAsyncOperation_boolean **operation )
{
    FIXME( "iface %p, type %d, source %p, operation %p stub!\n", iface, type, source, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI display_updater_ClearAll( ISystemMediaTransportControlsDisplayUpdater *iface )
{
    struct display_updater *impl = impl_from_ISystemMediaTransportControlsDisplayUpdater( iface );

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->property_lock );
    impl->playback_type = MediaPlaybackType_Unknown;
    WindowsDeleteString( impl->app_media_id );
    impl->app_media_id = NULL;
    /* Callers can still hold the original properties object. */
    if (impl->music)
    {
        AcquireSRWLockExclusive( &impl->music->lock );
        music_properties_clear( impl->music );
        ReleaseSRWLockExclusive( &impl->music->lock );
    }
    ReleaseSRWLockExclusive( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI display_updater_Update( ISystemMediaTransportControlsDisplayUpdater *iface )
{
    FIXME( "iface %p stub!\n", iface );
    return S_OK;
}

static const struct ISystemMediaTransportControlsDisplayUpdaterVtbl display_updater_vtbl =
{
    display_updater_QueryInterface,
    display_updater_AddRef,
    display_updater_Release,
    /* IInspectable methods */
    display_updater_GetIids,
    display_updater_GetRuntimeClassName,
    display_updater_GetTrustLevel,
    /* ISystemMediaTransportControlsDisplayUpdater methods */
    display_updater_get_Type,
    display_updater_put_Type,
    display_updater_get_AppMediaId,
    display_updater_put_AppMediaId,
    display_updater_get_Thumbnail,
    display_updater_put_Thumbnail,
    display_updater_get_MusicProperties,
    display_updater_get_VideoProperties,
    display_updater_get_ImageProperties,
    display_updater_CopyFromFileAsync,
    display_updater_ClearAll,
    display_updater_Update,
};

struct media_control
{
    ISystemMediaTransportControls ISystemMediaTransportControls_iface;
    ISystemMediaTransportControls2 ISystemMediaTransportControls2_iface;
    struct weak_reference_source weak_reference_source;
    struct list entry;
    HHOOK window_hook;

    HWND window;
    MediaPlaybackStatus media_playback_status;
    boolean is_play_enabled;
    boolean is_stop_enabled;
    boolean is_pause_enabled;
    boolean is_previous_enabled;
    boolean is_next_enabled;
    boolean is_enabled;
    SRWLOCK property_lock;
    DOUBLE playback_rate;
    MediaPlaybackAutoRepeatMode repeat_mode;
    boolean shuffle_enabled;
    TimeSpan timeline[5];
    ISystemMediaTransportControlsDisplayUpdater *display_updater;
};

static SRWLOCK media_control_lock = SRWLOCK_INIT;
static struct list media_controls = LIST_INIT(media_controls);

static inline struct media_control *impl_from_ISystemMediaTransportControls( ISystemMediaTransportControls *iface )
{
    return CONTAINING_RECORD( iface, struct media_control, ISystemMediaTransportControls_iface );
}

static HRESULT WINAPI media_control_QueryInterface( ISystemMediaTransportControls *iface, REFIID iid, void **out )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ISystemMediaTransportControls ))
    {
        *out = &impl->ISystemMediaTransportControls_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        IWeakReferenceSource_AddRef( &impl->weak_reference_source.IWeakReferenceSource_iface );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_ISystemMediaTransportControls2 ))
    {
        *out = &impl->ISystemMediaTransportControls2_iface;
        ISystemMediaTransportControls2_AddRef( &impl->ISystemMediaTransportControls2_iface );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI media_control_AddRef( ISystemMediaTransportControls *iface )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI media_control_Release( ISystemMediaTransportControls *iface )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->display_updater) ISystemMediaTransportControlsDisplayUpdater_Release( impl->display_updater );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI media_control_GetIids( ISystemMediaTransportControls *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_GetRuntimeClassName( ISystemMediaTransportControls *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_GetTrustLevel( ISystemMediaTransportControls *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_get_PlaybackStatus( ISystemMediaTransportControls *iface, MediaPlaybackStatus *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->media_playback_status;
    return S_OK;
}

static HRESULT WINAPI media_control_put_PlaybackStatus( ISystemMediaTransportControls *iface, MediaPlaybackStatus value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    if (value < MediaPlaybackStatus_Closed || value > MediaPlaybackStatus_Paused) return E_INVALIDARG;
    impl->media_playback_status = value;
    return S_OK;
}

static HRESULT WINAPI media_control_get_DisplayUpdater( ISystemMediaTransportControls *iface, ISystemMediaTransportControlsDisplayUpdater **value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );
    struct display_updater *updater;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = NULL;
    AcquireSRWLockExclusive( &impl->property_lock );
    if (!impl->display_updater)
    {
        if (!(updater = calloc( 1, sizeof(*updater) )))
        {
            ReleaseSRWLockExclusive( &impl->property_lock );
            return E_OUTOFMEMORY;
        }
        updater->ISystemMediaTransportControlsDisplayUpdater_iface.lpVtbl = &display_updater_vtbl;
        updater->ref = 1;
        InitializeSRWLock( &updater->property_lock );
        impl->display_updater = &updater->ISystemMediaTransportControlsDisplayUpdater_iface;
    }

    *value = impl->display_updater;
    ISystemMediaTransportControlsDisplayUpdater_AddRef( *value );
    ReleaseSRWLockExclusive( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI media_control_get_SoundLevel( ISystemMediaTransportControls *iface, SoundLevel *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_get_IsEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->is_enabled;
    return S_OK;
}

static HRESULT WINAPI media_control_put_IsEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    impl->is_enabled = value;
    return S_OK;
}

static HRESULT WINAPI media_control_get_IsPlayEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->is_play_enabled;
    return S_OK;
}

static HRESULT WINAPI media_control_put_IsPlayEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    impl->is_play_enabled = value;
    return S_OK;
}

static HRESULT WINAPI media_control_get_IsStopEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->is_stop_enabled;
    return S_OK;
}

static HRESULT WINAPI media_control_put_IsStopEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    impl->is_stop_enabled = value;
    return S_OK;
}

static HRESULT WINAPI media_control_get_IsPauseEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->is_pause_enabled;
    return S_OK;
}

static HRESULT WINAPI media_control_put_IsPauseEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    impl->is_pause_enabled = value;
    return S_OK;
}

static HRESULT WINAPI media_control_get_IsRecordEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_put_IsRecordEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    FIXME( "iface %p, value %d stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_get_IsFastForwardEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_put_IsFastForwardEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    FIXME( "iface %p, value %d stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_get_IsRewindEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_put_IsRewindEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    FIXME( "iface %p, value %d stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_get_IsPreviousEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->is_previous_enabled;
    return S_OK;
}

static HRESULT WINAPI media_control_put_IsPreviousEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    impl->is_previous_enabled = value;
    return S_OK;
}

static HRESULT WINAPI media_control_get_IsNextEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->is_next_enabled;
    return S_OK;
}

static HRESULT WINAPI media_control_put_IsNextEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls( iface );

    TRACE( "iface %p, value %d\n", iface, value );

    impl->is_next_enabled = value;
    return S_OK;
}

static HRESULT WINAPI media_control_get_IsChannelUpEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_put_IsChannelUpEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    FIXME( "iface %p, value %d stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_get_IsChannelDownEnabled( ISystemMediaTransportControls *iface, boolean *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_put_IsChannelDownEnabled( ISystemMediaTransportControls *iface, boolean value )
{
    FIXME( "iface %p, value %d stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_add_ButtonPressed( ISystemMediaTransportControls *iface,
    ITypedEventHandler_SystemMediaTransportControls_SystemMediaTransportControlsButtonPressedEventArgs *handler, EventRegistrationToken *token )
{
    FIXME( "iface %p, handler %p, token %p stub!\n", iface, handler, token );
    *token = dummy_token;
    return S_OK;
}

static HRESULT WINAPI media_control_remove_ButtonPressed( ISystemMediaTransportControls *iface, EventRegistrationToken token )
{
    FIXME( "iface %p, token %#I64x stub!\n", iface, token.value );
    return S_OK;
}

static HRESULT WINAPI media_control_add_PropertyChanged( ISystemMediaTransportControls *iface,
    ITypedEventHandler_SystemMediaTransportControls_SystemMediaTransportControlsPropertyChangedEventArgs *handler, EventRegistrationToken *token )
{
    FIXME( "iface %p, handler %p, token %p stub!\n", iface, handler, token );
    return E_NOTIMPL;
}

static HRESULT WINAPI media_control_remove_PropertyChanged( ISystemMediaTransportControls *iface, EventRegistrationToken token )
{
    FIXME( "iface %p, token %#I64x stub!\n", iface, token.value );
    return E_NOTIMPL;
}

static const struct ISystemMediaTransportControlsVtbl media_control_vtbl =
{
    media_control_QueryInterface,
    media_control_AddRef,
    media_control_Release,
    /* IInspectable methods */
    media_control_GetIids,
    media_control_GetRuntimeClassName,
    media_control_GetTrustLevel,
    /* ISystemMediaTransportControls methods */
    media_control_get_PlaybackStatus,
    media_control_put_PlaybackStatus,
    media_control_get_DisplayUpdater,
    media_control_get_SoundLevel,
    media_control_get_IsEnabled,
    media_control_put_IsEnabled,
    media_control_get_IsPlayEnabled,
    media_control_put_IsPlayEnabled,
    media_control_get_IsStopEnabled,
    media_control_put_IsStopEnabled,
    media_control_get_IsPauseEnabled,
    media_control_put_IsPauseEnabled,
    media_control_get_IsRecordEnabled,
    media_control_put_IsRecordEnabled,
    media_control_get_IsFastForwardEnabled,
    media_control_put_IsFastForwardEnabled,
    media_control_get_IsRewindEnabled,
    media_control_put_IsRewindEnabled,
    media_control_get_IsPreviousEnabled,
    media_control_put_IsPreviousEnabled,
    media_control_get_IsNextEnabled,
    media_control_put_IsNextEnabled,
    media_control_get_IsChannelUpEnabled,
    media_control_put_IsChannelUpEnabled,
    media_control_get_IsChannelDownEnabled,
    media_control_put_IsChannelDownEnabled,
    media_control_add_ButtonPressed,
    media_control_remove_ButtonPressed,
    media_control_add_PropertyChanged,
    media_control_remove_PropertyChanged,
};

DEFINE_IINSPECTABLE( media_control2, ISystemMediaTransportControls2, struct media_control, ISystemMediaTransportControls_iface )

static HRESULT WINAPI media_control2_get_AutoRepeatMode( ISystemMediaTransportControls2 *iface,
        MediaPlaybackAutoRepeatMode *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->property_lock );
    *value = impl->repeat_mode;
    ReleaseSRWLockShared( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI media_control2_put_AutoRepeatMode( ISystemMediaTransportControls2 *iface,
        MediaPlaybackAutoRepeatMode value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if (value != MediaPlaybackAutoRepeatMode_Track && value != MediaPlaybackAutoRepeatMode_List)
        value = MediaPlaybackAutoRepeatMode_None;
    AcquireSRWLockExclusive( &impl->property_lock );
    impl->repeat_mode = value;
    ReleaseSRWLockExclusive( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI media_control2_get_ShuffleEnabled( ISystemMediaTransportControls2 *iface, boolean *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->property_lock );
    *value = impl->shuffle_enabled;
    ReleaseSRWLockShared( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI media_control2_put_ShuffleEnabled( ISystemMediaTransportControls2 *iface, boolean value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    AcquireSRWLockExclusive( &impl->property_lock );
    impl->shuffle_enabled = !!value;
    ReleaseSRWLockExclusive( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI media_control2_get_PlaybackRate( ISystemMediaTransportControls2 *iface, DOUBLE *value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->property_lock );
    *value = impl->playback_rate;
    ReleaseSRWLockShared( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI media_control2_put_PlaybackRate( ISystemMediaTransportControls2 *iface, DOUBLE value )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls2( iface );
    TRACE( "iface %p, value %.17g.\n", iface, value );
    AcquireSRWLockExclusive( &impl->property_lock );
    impl->playback_rate = value;
    ReleaseSRWLockExclusive( &impl->property_lock );
    return S_OK;
}

static HRESULT WINAPI media_control2_UpdateTimelineProperties( ISystemMediaTransportControls2 *iface,
        ISystemMediaTransportControlsTimelineProperties *properties )
{
    struct media_control *impl = impl_from_ISystemMediaTransportControls2( iface );
    TimeSpan values[5] = {{0}};
    HRESULT results[5];
    unsigned int i;

    TRACE( "iface %p, properties %p.\n", iface, properties );
    /* Do not hold our state lock while invoking caller-owned getters. */
    results[0] = ISystemMediaTransportControlsTimelineProperties_get_StartTime( properties, &values[0] );
    results[1] = ISystemMediaTransportControlsTimelineProperties_get_EndTime( properties, &values[1] );
    results[2] = ISystemMediaTransportControlsTimelineProperties_get_MinSeekTime( properties, &values[2] );
    results[3] = ISystemMediaTransportControlsTimelineProperties_get_MaxSeekTime( properties, &values[3] );
    results[4] = ISystemMediaTransportControlsTimelineProperties_get_Position( properties, &values[4] );

    AcquireSRWLockExclusive( &impl->property_lock );
    for (i = 0; i < ARRAY_SIZE(values); ++i)
        if (SUCCEEDED(results[i])) impl->timeline[i] = values[i];
    TRACE( "timeline snapshot %I64d/%I64d/%I64d/%I64d/%I64d.\n",
            impl->timeline[0].Duration, impl->timeline[1].Duration, impl->timeline[2].Duration,
            impl->timeline[3].Duration, impl->timeline[4].Duration );
    ReleaseSRWLockExclusive( &impl->property_lock );
    return S_OK;
}

#define DEFINE_CONTROL2_EVENT(name, args) \
static HRESULT WINAPI media_control2_add_##name( ISystemMediaTransportControls2 *iface, \
        ITypedEventHandler_SystemMediaTransportControls_##args *handler, EventRegistrationToken *token ) \
{ \
    FIXME( "iface %p, handler %p, token %p stub!\n", iface, handler, token ); \
    return E_NOTIMPL; \
} \
static HRESULT WINAPI media_control2_remove_##name( ISystemMediaTransportControls2 *iface, EventRegistrationToken token ) \
{ \
    FIXME( "iface %p, token %#I64x stub!\n", iface, token.value ); \
    return E_NOTIMPL; \
}

DEFINE_CONTROL2_EVENT( PlaybackPositionChangeRequested, PlaybackPositionChangeRequestedEventArgs )
DEFINE_CONTROL2_EVENT( PlaybackRateChangeRequested, PlaybackRateChangeRequestedEventArgs )
DEFINE_CONTROL2_EVENT( ShuffleEnabledChangeRequested, ShuffleEnabledChangeRequestedEventArgs )
DEFINE_CONTROL2_EVENT( AutoRepeatModeChangeRequested, AutoRepeatModeChangeRequestedEventArgs )
#undef DEFINE_CONTROL2_EVENT

static const struct ISystemMediaTransportControls2Vtbl media_control2_vtbl =
{
    media_control2_QueryInterface,
    media_control2_AddRef,
    media_control2_Release,
    media_control2_GetIids,
    media_control2_GetRuntimeClassName,
    media_control2_GetTrustLevel,
    media_control2_get_AutoRepeatMode,
    media_control2_put_AutoRepeatMode,
    media_control2_get_ShuffleEnabled,
    media_control2_put_ShuffleEnabled,
    media_control2_get_PlaybackRate,
    media_control2_put_PlaybackRate,
    media_control2_UpdateTimelineProperties,
    media_control2_add_PlaybackPositionChangeRequested,
    media_control2_remove_PlaybackPositionChangeRequested,
    media_control2_add_PlaybackRateChangeRequested,
    media_control2_remove_PlaybackRateChangeRequested,
    media_control2_add_ShuffleEnabledChangeRequested,
    media_control2_remove_ShuffleEnabledChangeRequested,
    media_control2_add_AutoRepeatModeChangeRequested,
    media_control2_remove_AutoRepeatModeChangeRequested,
};

DEFINE_IINSPECTABLE( media_control_statics, ISystemMediaTransportControlsInterop, struct media_control_statics, IActivationFactory_iface )

static LRESULT CALLBACK media_control_window_hook( int code, WPARAM wparam, LPARAM lparam )
{
    const CWPRETSTRUCT *message = (const CWPRETSTRUCT *)lparam;
    struct media_control *impl, *retired = NULL;
    LRESULT result;

    if (code == HC_ACTION && message->message == WM_NCDESTROY)
    {
        AcquireSRWLockExclusive( &media_control_lock );
        LIST_FOR_EACH_ENTRY( impl, &media_controls, struct media_control, entry )
        {
            if (impl->window != message->hwnd) continue;
            list_remove( &impl->entry );
            impl->window = NULL;
            retired = impl;
            break;
        }
        ReleaseSRWLockExclusive( &media_control_lock );
    }

    result = CallNextHookEx( NULL, code, wparam, lparam );
    if (retired)
    {
        UnhookWindowsHookEx( retired->window_hook );
        retired->window_hook = NULL;
        ISystemMediaTransportControls_Release( &retired->ISystemMediaTransportControls_iface );
    }
    return result;
}

struct window_lookup
{
    HWND window;
    BOOL found;
};

static BOOL CALLBACK media_control_find_window( HWND window, LPARAM lparam )
{
    struct window_lookup *lookup = (struct window_lookup *)lparam;
    if (window != lookup->window) return TRUE;
    lookup->found = TRUE;
    return FALSE;
}

static HRESULT WINAPI media_control_statics_GetForWindow( ISystemMediaTransportControlsInterop *iface, HWND window, REFIID riid, void **control )
{
    struct media_control *impl;
    struct window_lookup lookup = {window, FALSE};
    DWORD thread, process;
    HRESULT hr;

    TRACE( "iface %p, window %p, riid %s, control %p\n", iface, window, debugstr_guid( riid ), control );

    *control = NULL;
    if (!window) return E_POINTER;
    thread = GetWindowThreadProcessId( window, &process );
    if (!thread || process != GetCurrentProcessId()) return E_INVALIDARG;
    EnumThreadWindows( thread, media_control_find_window, (LPARAM)&lookup );
    if (!lookup.found) return E_INVALIDARG;

    AcquireSRWLockExclusive( &media_control_lock );
    if (!IsWindow( window ))
    {
        hr = E_INVALIDARG;
        goto done;
    }
    LIST_FOR_EACH_ENTRY( impl, &media_controls, struct media_control, entry )
    {
        if (impl->window != window) continue;
        hr = ISystemMediaTransportControls_QueryInterface( &impl->ISystemMediaTransportControls_iface, riid, control );
        goto done;
    }
    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    impl->ISystemMediaTransportControls_iface.lpVtbl = &media_control_vtbl;
    impl->ISystemMediaTransportControls2_iface.lpVtbl = &media_control2_vtbl;
    InitializeSRWLock( &impl->property_lock );
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
            (IUnknown *)&impl->ISystemMediaTransportControls_iface )))
    {
        free( impl );
        goto done;
    }
    impl->window = window;
    /* The window owns the initial strong reference until its final message. */
    impl->window_hook = SetWindowsHookExW( WH_CALLWNDPROCRET, media_control_window_hook, NULL, thread );
    if (!impl->window_hook)
    {
        DWORD error = GetLastError();
        hr = error ? HRESULT_FROM_WIN32(error) : E_FAIL;
        ISystemMediaTransportControls_Release( &impl->ISystemMediaTransportControls_iface );
        goto done;
    }
    if (!IsWindow( window ))
    {
        UnhookWindowsHookEx( impl->window_hook );
        ISystemMediaTransportControls_Release( &impl->ISystemMediaTransportControls_iface );
        hr = E_INVALIDARG;
        goto done;
    }
    list_add_tail( &media_controls, &impl->entry );
    TRACE( "created ISystemMediaTransportControls %p for window %p.\n",
            &impl->ISystemMediaTransportControls_iface, window );
    hr = ISystemMediaTransportControls_QueryInterface( &impl->ISystemMediaTransportControls_iface, riid, control );
done:
    ReleaseSRWLockExclusive( &media_control_lock );
    return hr;
}

static const struct ISystemMediaTransportControlsInteropVtbl media_control_statics_vtbl =
{
    media_control_statics_QueryInterface,
    media_control_statics_AddRef,
    media_control_statics_Release,
    /* IInspectable methods */
    media_control_statics_GetIids,
    media_control_statics_GetRuntimeClassName,
    media_control_statics_GetTrustLevel,
    /* ISystemMediaTransportControlsInterop methods */
    media_control_statics_GetForWindow,
};

static struct media_control_statics media_control_statics =
{
    {&factory_vtbl},
    {&media_control_statics_vtbl},
    1,
};

static IActivationFactory *media_control_factory = &media_control_statics.IActivationFactory_iface;

struct timeline_properties
{
    ISystemMediaTransportControlsTimelineProperties ISystemMediaTransportControlsTimelineProperties_iface;
    struct weak_reference_source weak_reference_source;
    SRWLOCK lock;
    TimeSpan values[5];
};

static struct timeline_properties *impl_from_timeline( ISystemMediaTransportControlsTimelineProperties *iface )
{
    return CONTAINING_RECORD( iface, struct timeline_properties, ISystemMediaTransportControlsTimelineProperties_iface );
}

static HRESULT WINAPI timeline_QueryInterface( ISystemMediaTransportControlsTimelineProperties *iface, REFIID iid, void **out )
{
    struct timeline_properties *impl = impl_from_timeline( iface );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ISystemMediaTransportControlsTimelineProperties ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI timeline_AddRef( ISystemMediaTransportControlsTimelineProperties *iface )
{
    return weak_reference_strong_add_ref( &impl_from_timeline( iface )->weak_reference_source );
}

static ULONG WINAPI timeline_Release( ISystemMediaTransportControlsTimelineProperties *iface )
{
    struct timeline_properties *impl = impl_from_timeline( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI timeline_GetIids( ISystemMediaTransportControlsTimelineProperties *iface, ULONG *count, IID **ids )
{
    *count = 0;
    *ids = CoTaskMemAlloc( 2 * sizeof(**ids) );
    if (!*ids) return E_OUTOFMEMORY;
    (*ids)[0] = IID_ISystemMediaTransportControlsTimelineProperties;
    (*ids)[1] = IID_IWeakReferenceSource;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI timeline_GetRuntimeClassName( ISystemMediaTransportControlsTimelineProperties *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Media.SystemMediaTransportControlsTimelineProperties";
    *name = NULL;
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI timeline_GetTrustLevel( ISystemMediaTransportControlsTimelineProperties *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

#define TIMELINE_PROPERTY(name, index) \
static HRESULT WINAPI timeline_get_##name( ISystemMediaTransportControlsTimelineProperties *iface, TimeSpan *value ) \
{ \
    struct timeline_properties *impl = impl_from_timeline( iface ); \
    AcquireSRWLockShared( &impl->lock ); \
    *value = impl->values[index]; \
    ReleaseSRWLockShared( &impl->lock ); \
    return S_OK; \
} \
static HRESULT WINAPI timeline_put_##name( ISystemMediaTransportControlsTimelineProperties *iface, TimeSpan value ) \
{ \
    struct timeline_properties *impl = impl_from_timeline( iface ); \
    AcquireSRWLockExclusive( &impl->lock ); \
    impl->values[index] = value; \
    ReleaseSRWLockExclusive( &impl->lock ); \
    return S_OK; \
}

TIMELINE_PROPERTY(StartTime, 0)
TIMELINE_PROPERTY(EndTime, 1)
TIMELINE_PROPERTY(MinSeekTime, 2)
TIMELINE_PROPERTY(MaxSeekTime, 3)
TIMELINE_PROPERTY(Position, 4)
#undef TIMELINE_PROPERTY

static const ISystemMediaTransportControlsTimelinePropertiesVtbl timeline_vtbl =
{
    timeline_QueryInterface,
    timeline_AddRef,
    timeline_Release,
    timeline_GetIids,
    timeline_GetRuntimeClassName,
    timeline_GetTrustLevel,
    timeline_get_StartTime, timeline_put_StartTime,
    timeline_get_EndTime, timeline_put_EndTime,
    timeline_get_MinSeekTime, timeline_put_MinSeekTime,
    timeline_get_MaxSeekTime, timeline_put_MaxSeekTime,
    timeline_get_Position, timeline_put_Position,
};

static LONG timeline_factory_ref = 1;

static HRESULT WINAPI timeline_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IActivationFactory )) return E_NOINTERFACE;
    *out = iface;
    IActivationFactory_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI timeline_factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &timeline_factory_ref );
}

static ULONG WINAPI timeline_factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &timeline_factory_ref );
}

static HRESULT WINAPI timeline_factory_GetIids( IActivationFactory *iface, ULONG *count, IID **ids )
{
    if (!count || !ids) return E_POINTER;
    *count = 0;
    *ids = CoTaskMemAlloc( sizeof(**ids) );
    if (!*ids) return E_OUTOFMEMORY;
    **ids = IID_IActivationFactory;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI timeline_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    *name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT WINAPI timeline_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI timeline_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct timeline_properties *impl;
    HRESULT hr;

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ISystemMediaTransportControlsTimelineProperties_iface.lpVtbl = &timeline_vtbl;
    InitializeSRWLock( &impl->lock );
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
            (IUnknown *)&impl->ISystemMediaTransportControlsTimelineProperties_iface )))
    {
        free( impl );
        return hr;
    }
    *instance = (IInspectable *)&impl->ISystemMediaTransportControlsTimelineProperties_iface;
    return S_OK;
}

static const IActivationFactoryVtbl timeline_factory_vtbl =
{
    timeline_factory_QueryInterface,
    timeline_factory_AddRef,
    timeline_factory_Release,
    timeline_factory_GetIids,
    timeline_factory_GetRuntimeClassName,
    timeline_factory_GetTrustLevel,
    timeline_factory_ActivateInstance,
};

static IActivationFactory timeline_factory = {&timeline_factory_vtbl};

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *buffer = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;

    if (!wcscmp( buffer, RuntimeClass_Windows_Media_SystemMediaTransportControls ))
        IActivationFactory_QueryInterface( media_control_factory, &IID_IActivationFactory, (void **)factory );

    if (!wcscmp( buffer, L"Windows.Media.SystemMediaTransportControlsTimelineProperties" ))
        IActivationFactory_QueryInterface( &timeline_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}
