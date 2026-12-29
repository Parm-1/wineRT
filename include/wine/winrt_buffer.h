/* Agile byte buffers for WinRT streams
 *
 * Copyright (C) 2026 the Wine project authors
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

#ifndef __WINE_WINRT_BUFFER_H
#define __WINE_WINRT_BUFFER_H

#include <stdint.h>
#include <wchar.h>
#include "robuffer.h"

struct winrt_buffer
{
    IBuffer IBuffer_iface;
    IBufferByteAccess IBufferByteAccess_iface;
    LONG ref;
    const WCHAR *class_name;
    UINT32 capacity;
    LONG length;
    BYTE data[];
};

static inline struct winrt_buffer *winrt_buffer_from_IBuffer( IBuffer *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_buffer, IBuffer_iface );
}

static HRESULT WINAPI winrt_buffer_QueryInterface( IBuffer *iface, REFIID iid, void **out )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBuffer( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualIID( iid, &IID_IUnknown ) || IsEqualIID( iid, &IID_IInspectable ) ||
        IsEqualIID( iid, &IID_IAgileObject ) || IsEqualIID( iid, &IID_IBuffer ))
        *out = iface;
    else if (IsEqualIID( iid, &IID_IBufferByteAccess )) *out = &impl->IBufferByteAccess_iface;
    else return E_NOINTERFACE;

    IBuffer_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI winrt_buffer_AddRef( IBuffer *iface )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBuffer( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI winrt_buffer_Release( IBuffer *iface )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBuffer( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI winrt_buffer_GetIids( IBuffer *iface, ULONG *count, IID **iids )
{
    if (!count || !iids) return E_POINTER;
    *count = 0;
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    **iids = IID_IBuffer;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI winrt_buffer_GetRuntimeClassName( IBuffer *iface, HSTRING *out )
{
    const WCHAR *name = winrt_buffer_from_IBuffer( iface )->class_name;

    if (!out) return E_POINTER;
    return WindowsCreateString( name, wcslen(name), out );
}

static HRESULT WINAPI winrt_buffer_GetTrustLevel( IBuffer *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_buffer_get_Capacity( IBuffer *iface, UINT32 *out )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBuffer( iface );

    if (!out) return E_POINTER;
    *out = impl->capacity;
    return S_OK;
}

static HRESULT WINAPI winrt_buffer_get_Length( IBuffer *iface, UINT32 *out )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBuffer( iface );

    if (!out) return E_POINTER;
    *out = ReadAcquire( &impl->length );
    return S_OK;
}

static HRESULT WINAPI winrt_buffer_put_Length( IBuffer *iface, UINT32 length )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBuffer( iface );

    if (length > impl->capacity) return E_INVALIDARG;
    WriteRelease( &impl->length, length );
    return S_OK;
}

static const IBufferVtbl winrt_buffer_vtbl =
{
    winrt_buffer_QueryInterface,
    winrt_buffer_AddRef,
    winrt_buffer_Release,
    winrt_buffer_GetIids,
    winrt_buffer_GetRuntimeClassName,
    winrt_buffer_GetTrustLevel,
    winrt_buffer_get_Capacity,
    winrt_buffer_get_Length,
    winrt_buffer_put_Length,
};

static inline struct winrt_buffer *winrt_buffer_from_IBufferByteAccess( IBufferByteAccess *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_buffer, IBufferByteAccess_iface );
}

static HRESULT WINAPI winrt_buffer_access_QueryInterface( IBufferByteAccess *iface, REFIID iid, void **out )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBufferByteAccess( iface );
    return IBuffer_QueryInterface( &impl->IBuffer_iface, iid, out );
}

static ULONG WINAPI winrt_buffer_access_AddRef( IBufferByteAccess *iface )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBufferByteAccess( iface );
    return IBuffer_AddRef( &impl->IBuffer_iface );
}

static ULONG WINAPI winrt_buffer_access_Release( IBufferByteAccess *iface )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBufferByteAccess( iface );
    return IBuffer_Release( &impl->IBuffer_iface );
}

static HRESULT WINAPI winrt_buffer_access_Buffer( IBufferByteAccess *iface, BYTE **out )
{
    struct winrt_buffer *impl = winrt_buffer_from_IBufferByteAccess( iface );

    if (!out) return E_POINTER;
    *out = impl->data;
    return S_OK;
}

static const IBufferByteAccessVtbl winrt_buffer_access_vtbl =
{
    winrt_buffer_access_QueryInterface,
    winrt_buffer_access_AddRef,
    winrt_buffer_access_Release,
    winrt_buffer_access_Buffer,
};

/* The class name must have static storage duration. */
static inline HRESULT winrt_buffer_create( const WCHAR *class_name, UINT32 capacity, struct winrt_buffer **out )
{
    struct winrt_buffer *impl;

    if ((UINT64)sizeof(*impl) + capacity > SIZE_MAX) return E_OUTOFMEMORY;
    if (!(impl = calloc( 1, sizeof(*impl) + capacity ))) return E_OUTOFMEMORY;

    impl->IBuffer_iface.lpVtbl = &winrt_buffer_vtbl;
    impl->IBufferByteAccess_iface.lpVtbl = &winrt_buffer_access_vtbl;
    impl->ref = 1;
    impl->class_name = class_name;
    impl->capacity = capacity;
    *out = impl;
    return S_OK;
}

#endif
