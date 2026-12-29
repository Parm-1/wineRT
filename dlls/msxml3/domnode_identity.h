/* Private identity shared by MSXML and the WinRT wrapper.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef __WINE_MSXML_DOMNODE_IDENTITY_H
#define __WINE_MSXML_DOMNODE_IDENTITY_H

/* Multiple MSXML objects can represent the same underlying DOM node.
 * This private query returns a borrowed key, not a COM interface. The
 * caller must retain the backing node for as long as it uses the key. */
static const IID IID_domnode = {0x4f2f4ba2,0xb822,0x11df,{0x8b,0x8a,0x68,0x50,0xdf,0xd7,0x20,0x85}};

#endif
