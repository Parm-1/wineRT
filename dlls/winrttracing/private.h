/*
 * Windows.Foundation.Diagnostics implementation
 *
 * Copyright 2026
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

#ifndef __WINE_WINRTTRACING_PRIVATE_H
#define __WINE_WINRTTRACING_PRIVATE_H

extern LONG winrttracing_object_count;
extern IActivationFactory *logging_channel_factory;
BOOL logging_channel_factory_can_unload(void);
HRESULT logging_channel_get_session_reference(ILoggingChannel *channel, GUID *id,
        IWeakReference **reference);
BOOL logging_channel_reference_is_alive(IWeakReference *reference);
extern IActivationFactory *logging_session_factory;
BOOL logging_session_factory_can_unload(void);

#endif
