/*
 * Wine package publisher identity
 *
 * Copyright 2026 Parminder Sandhal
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

#ifndef __WINE_PACKAGE_IDENTITY_H
#define __WINE_PACKAGE_IDENTITY_H

#include "bcrypt.h"

static inline HRESULT wine_package_publisher_id( const WCHAR *publisher, WCHAR *id )
{
    static const WCHAR alphabet[] = L"0123456789abcdefghjkmnpqrstvwxyz";
    BCRYPT_ALG_HANDLE algorithm;
    unsigned char hash[32];
    UINT64 bits = 0;
    NTSTATUS status;
    UINT i;

    if ((status = BCryptOpenAlgorithmProvider( &algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0 )))
        return HRESULT_FROM_NT( status );
    status = BCryptHash( algorithm, NULL, 0, (BYTE *)publisher, wcslen( publisher ) * sizeof(WCHAR), hash, sizeof(hash) );
    BCryptCloseAlgorithmProvider( algorithm, 0 );
    if (status) return HRESULT_FROM_NT( status );
    for (i = 0; i < 8; ++i) bits = (bits << 8) | hash[i];
    for (i = 0; i < 12; ++i) id[i] = alphabet[(bits >> (59 - 5 * i)) & 31];
    id[12] = alphabet[(bits & 15) << 1];
    id[13] = 0;
    return S_OK;
}

#endif
