/*
 * Private Windows.UI.Internal.Input interfaces
 *
 * Copyright 2026 Parm-1
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef __WINE_INPUTHOST_H
#define __WINE_INPUTHOST_H

#include "inspectable.h"

/* These interfaces are absent from the SDK metadata. The names describe
 * the observed Windows 11 ABI. Only the known methods are declared. */
DEFINE_GUID( IID_input_site_factory, 0x73f80911,0x7a51,0x5b0f,0x90,0x6b,0xf6,0x40,0x2e,0xa6,0xc3,0xcb );
DEFINE_GUID( IID_input_configuration_factory, 0x4c8421ca,0x3863,0x5236,0xb0,0x9a,0x75,0x7c,0xf6,0x8c,0x5f,0xa5 );
DEFINE_GUID( IID_input_site, 0xcfb32fa7,0x5399,0x5f3d,0x82,0xba,0x96,0x41,0xf1,0x06,0xff,0xcd );
DEFINE_GUID( IID_input_configuration, 0x773ebb88,0x99de,0x4a39,0xb9,0xfa,0x02,0xad,0xae,0xc2,0x5d,0x4d );
DEFINE_GUID( IID_input_host, 0x01dc794b,0x4ff5,0x4491,0x99,0x42,0xb9,0xe7,0xb8,0x89,0x3b,0xe4 );
DEFINE_GUID( IID_input_sink_provider, 0x92179cc0,0xae1f,0x48bc,0xa3,0x54,0x8f,0x7a,0x88,0x00,0xf2,0xfb );

struct input_statics_vtbl
{
    IInspectableVtbl base;
    HRESULT (WINAPI *GetForObject)( IInspectable *, IInspectable *, IInspectable ** );
};

struct input_host_vtbl
{
    IInspectableVtbl base;
    void *reserved[3];
    HRESULT (WINAPI *GetHostObject)( IInspectable *, IInspectable ** );
};

struct input_sink_provider_vtbl
{
    IInspectableVtbl base;
    void *reserved[3];
    HRESULT (WINAPI *GetSink)( IInspectable *, HANDLE * );
};

/* The settings are independent 32-bit values. Their semantics are unknown. */
struct input_configuration_vtbl
{
    IInspectableVtbl base;
    HRESULT (WINAPI *get_First)( IInspectable *, INT32 * );
    HRESULT (WINAPI *put_First)( IInspectable *, INT32 );
    HRESULT (WINAPI *get_Second)( IInspectable *, INT32 * );
    HRESULT (WINAPI *put_Second)( IInspectable *, INT32 );
};

#endif
