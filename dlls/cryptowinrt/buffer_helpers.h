/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_CRYPTOWINRT_BUFFER_HELPERS_H
#define __WINE_CRYPTOWINRT_BUFFER_HELPERS_H

#include "robuffer.h"

HRESULT get_input_bytes( IBuffer *buffer, UINT32 *length, BYTE **bytes, IBufferByteAccess **access );
HRESULT create_output_buffer( UINT32 length, IBuffer **out, BYTE **bytes, IBufferByteAccess **access );

#endif
