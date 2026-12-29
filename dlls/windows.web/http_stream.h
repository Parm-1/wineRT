/* SPDX-License-Identifier: LGPL-2.1-or-later */

#ifndef __WINE_WINDOWS_WEB_HTTP_STREAM_H
#define __WINE_WINDOWS_WEB_HTTP_STREAM_H

#include "http_private.h"

struct http_stream;

HRESULT http_wait_buffer( IAsyncOperationWithProgress_IBuffer_UINT64 *op, HANDLE cancel, DWORD timeout );
HRESULT http_stream_create( IInputStream *input, struct http_stream **out );
void http_stream_close( struct http_stream *stream );
void http_stream_destroy( struct http_stream *stream );
HRESULT http_stream_length( struct http_stream *stream, UINT64 *size, boolean *known );
HRESULT http_stream_input( struct http_stream *stream, IAsyncOperationWithProgress_IInputStream_UINT64 **out );
BOOL http_stream_get_buffer( struct http_stream *stream, const BYTE **data, UINT32 *size );
HRESULT http_stream_buffer( struct http_stream *stream, HANDLE cancel, const BYTE **data, UINT32 *size );
HRESULT http_stream_write( IHttpContent *content, struct http_stream *stream, IOutputStream *output,
                           IAsyncOperationWithProgress_UINT64_UINT64 **out );
HRESULT http_make_buffer( const BYTE *data, UINT32 length, IBuffer **out );

#endif
