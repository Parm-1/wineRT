/*
 *	Security functions
 *
 *	Copyright 1996-1998 Marcus Meissner
 * 	Copyright 2003 CodeWeavers Inc. (Ulrich Czekalla)
 *      Copyright 2026 Parminder Sandhal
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

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include <math.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "ntdll_misc.h"
#include "ddk/ntddk.h"
#include "symcrypt.h"
#include "wine/exception.h"
#include "wine/debug.h"
#include "wine/rbtree.h"

WINE_DEFAULT_DEBUG_CHANNEL(ntdll);

/* wrappers for symcrypt */
SYMCRYPT_CPU_FEATURES SYMCRYPT_CALL SymCryptCpuFeaturesNeverPresent(void) { return 0; }
void SYMCRYPT_CALL SymCryptFatal( UINT32 fatalCode ) { }
void SYMCRYPT_CALL SymCryptInjectError( PBYTE pbBuf, SIZE_T cbBuf ) { }
#if SYMCRYPT_CPU_X86 | SYMCRYPT_CPU_AMD64
SYMCRYPT_ERROR SYMCRYPT_CALL SymCryptSaveXmm( PSYMCRYPT_EXTENDED_SAVE_DATA pSaveArea ) { return SYMCRYPT_NO_ERROR; }
void SYMCRYPT_CALL SymCryptRestoreXmm( PSYMCRYPT_EXTENDED_SAVE_DATA pSaveArea ) { }
#endif
__ASM_GLOBAL_IMPORT(memcmp)
__ASM_GLOBAL_IMPORT(memcpy)
__ASM_GLOBAL_IMPORT(memset)

#define SELF_RELATIVE_FIELD(sd,field) ((BYTE *)(sd) + ((SECURITY_DESCRIPTOR_RELATIVE *)(sd))->field)

/* helper function to retrieve active length of an ACL */
static size_t acl_bytesInUse(PACL pAcl)
{
    int i;
    size_t bytesInUse = sizeof(ACL);
    PACE_HEADER ace = (PACE_HEADER) (pAcl + 1);
    for (i = 0; i < pAcl->AceCount; i++)
    {
	bytesInUse += ace->AceSize;
	ace = (PACE_HEADER)(((BYTE*)ace)+ace->AceSize);
    }
    return bytesInUse;
}

/* helper function to copy an ACL */
static BOOLEAN copy_acl(DWORD nDestinationAclLength, PACL pDestinationAcl, PACL pSourceAcl)
{
    DWORD size;

    if (!pSourceAcl || !RtlValidAcl(pSourceAcl))
        return FALSE;

    size = pSourceAcl->AclSize;
    if (nDestinationAclLength < size)
        return FALSE;

    memmove(pDestinationAcl, pSourceAcl, size);
    return TRUE;
}

/* generically adds an ACE to an ACL */
static NTSTATUS add_access_ace(PACL pAcl, DWORD dwAceRevision, DWORD dwAceFlags,
                               DWORD dwAccessMask, PSID pSid, DWORD dwAceType)
{
    ACE_HEADER *pAceHeader;
    DWORD dwLengthSid;
    DWORD dwAceSize;
    DWORD *pAccessMask;
    DWORD *pSidStart;

    if (!RtlValidSid(pSid))
        return STATUS_INVALID_SID;

    if (pAcl->AclRevision > MAX_ACL_REVISION || dwAceRevision > MAX_ACL_REVISION)
        return STATUS_REVISION_MISMATCH;

    if (!RtlValidAcl(pAcl))
        return STATUS_INVALID_ACL;

    if (!RtlFirstFreeAce(pAcl, &pAceHeader))
        return STATUS_INVALID_ACL;

    if (!pAceHeader)
        return STATUS_ALLOTTED_SPACE_EXCEEDED;

    /* calculate generic size of the ACE */
    dwLengthSid = RtlLengthSid(pSid);
    dwAceSize = sizeof(ACE_HEADER) + sizeof(DWORD) + dwLengthSid;
    if ((char *)pAceHeader + dwAceSize > (char *)pAcl + pAcl->AclSize)
        return STATUS_ALLOTTED_SPACE_EXCEEDED;

    /* fill the new ACE */
    pAceHeader->AceType = dwAceType;
    pAceHeader->AceFlags = dwAceFlags;
    pAceHeader->AceSize = dwAceSize;

    /* skip past the ACE_HEADER of the ACE */
    pAccessMask = (DWORD *)(pAceHeader + 1);
    *pAccessMask = dwAccessMask;

    /* skip past ACE->Mask */
    pSidStart = pAccessMask + 1;
    RtlCopySid(dwLengthSid, pSidStart, pSid);

    pAcl->AclRevision = max(pAcl->AclRevision, dwAceRevision);
    pAcl->AceCount++;

    return STATUS_SUCCESS;
}

/*
 *	SID FUNCTIONS
 */

/******************************************************************************
 *  RtlAllocateAndInitializeSid		[NTDLL.@]
 *
 */
NTSTATUS WINAPI RtlAllocateAndInitializeSid (
	PSID_IDENTIFIER_AUTHORITY pIdentifierAuthority,
	BYTE nSubAuthorityCount,
	DWORD nSubAuthority0, DWORD nSubAuthority1,
	DWORD nSubAuthority2, DWORD nSubAuthority3,
	DWORD nSubAuthority4, DWORD nSubAuthority5,
	DWORD nSubAuthority6, DWORD nSubAuthority7,
	PSID *pSid )
{
    SID *tmp_sid;

    TRACE("(%p, 0x%04x,0x%08lx,0x%08lx,0x%08lx,0x%08lx,0x%08lx,0x%08lx,0x%08lx,0x%08lx,%p)\n",
		pIdentifierAuthority,nSubAuthorityCount,
		nSubAuthority0, nSubAuthority1,	nSubAuthority2, nSubAuthority3,
		nSubAuthority4, nSubAuthority5,	nSubAuthority6, nSubAuthority7, pSid);

    if (nSubAuthorityCount > 8) return STATUS_INVALID_SID;

    if (!(tmp_sid= RtlAllocateHeap( GetProcessHeap(), 0,
                                    RtlLengthRequiredSid(nSubAuthorityCount))))
        return STATUS_NO_MEMORY;

    tmp_sid->Revision = SID_REVISION;

    if (pIdentifierAuthority)
        tmp_sid->IdentifierAuthority = *pIdentifierAuthority;
    tmp_sid->SubAuthorityCount = nSubAuthorityCount;

    switch( nSubAuthorityCount )
    {
        case 8: tmp_sid->SubAuthority[7]= nSubAuthority7;
            /* fall through */
        case 7: tmp_sid->SubAuthority[6]= nSubAuthority6;
            /* fall through */
        case 6: tmp_sid->SubAuthority[5]= nSubAuthority5;
            /* fall through */
        case 5: tmp_sid->SubAuthority[4]= nSubAuthority4;
            /* fall through */
        case 4: tmp_sid->SubAuthority[3]= nSubAuthority3;
            /* fall through */
        case 3: tmp_sid->SubAuthority[2]= nSubAuthority2;
            /* fall through */
        case 2: tmp_sid->SubAuthority[1]= nSubAuthority1;
            /* fall through */
        case 1: tmp_sid->SubAuthority[0]= nSubAuthority0;
        break;
    }
    *pSid = tmp_sid;
    return STATUS_SUCCESS;
}

/******************************************************************************
 *  RtlEqualSid		[NTDLL.@]
 *
 * Determine if two SIDs are equal.
 *
 * PARAMS
 *  pSid1 [I] Source SID
 *  pSid2 [I] SID to compare with
 *
 * RETURNS
 *  TRUE, if pSid1 is equal to pSid2,
 *  FALSE otherwise.
 */
BOOL WINAPI RtlEqualSid( PSID pSid1, PSID pSid2 )
{
    if (!RtlValidSid(pSid1) || !RtlValidSid(pSid2))
        return FALSE;

    if (*RtlSubAuthorityCountSid(pSid1) != *RtlSubAuthorityCountSid(pSid2))
        return FALSE;

    if (memcmp(pSid1, pSid2, RtlLengthSid(pSid1)) != 0)
        return FALSE;

    return TRUE;
}

/******************************************************************************
 * RtlEqualPrefixSid	[NTDLL.@]
 */
BOOL WINAPI RtlEqualPrefixSid (PSID pSid1, PSID pSid2)
{
    if (!RtlValidSid(pSid1) || !RtlValidSid(pSid2))
        return FALSE;

    if (*RtlSubAuthorityCountSid(pSid1) != *RtlSubAuthorityCountSid(pSid2))
        return FALSE;

    if (memcmp(pSid1, pSid2, RtlLengthRequiredSid(((SID*)pSid1)->SubAuthorityCount - 1)) != 0)
        return FALSE;

    return TRUE;
}


/******************************************************************************
 *  RtlFreeSid		[NTDLL.@]
 *
 * Free the resources used by a SID.
 *
 * PARAMS
 *  pSid [I] SID to Free.
 *
 * RETURNS
 *  STATUS_SUCCESS.
 */
DWORD WINAPI RtlFreeSid(PSID pSid)
{
	TRACE("(%p)\n", pSid);
	RtlFreeHeap( GetProcessHeap(), 0, pSid );
	return STATUS_SUCCESS;
}

/**************************************************************************
 * RtlLengthRequiredSid	[NTDLL.@]
 *
 * Determine the amount of memory a SID will use
 *
 * PARAMS
 *   nrofsubauths [I] Number of Sub Authorities in the SID.
 *
 * RETURNS
 *   The size, in bytes, of a SID with nrofsubauths Sub Authorities.
 */
DWORD WINAPI RtlLengthRequiredSid(DWORD nrofsubauths)
{
	return (nrofsubauths-1)*sizeof(DWORD) + sizeof(SID);
}

/**************************************************************************
 *                 RtlLengthSid				[NTDLL.@]
 *
 * Determine the amount of memory a SID is using
 *
 * PARAMS
 *  pSid [I] SID to get the size of.
 *
 * RETURNS
 *  The size, in bytes, of pSid.
 */
DWORD WINAPI RtlLengthSid(PSID pSid)
{
	return RtlLengthRequiredSid(*RtlSubAuthorityCountSid(pSid));
}

/**************************************************************************
 *                 RtlInitializeSid			[NTDLL.@]
 */
NTSTATUS WINAPI RtlInitializeSid(
	PSID pSid,
	PSID_IDENTIFIER_AUTHORITY pIdentifierAuthority,
	BYTE nSubAuthorityCount)
{
	int i;
	SID* pisid=pSid;

	if (nSubAuthorityCount > SID_MAX_SUB_AUTHORITIES)
	  return STATUS_INVALID_PARAMETER;

	pisid->Revision = SID_REVISION;
	pisid->SubAuthorityCount = nSubAuthorityCount;
	if (pIdentifierAuthority)
	  pisid->IdentifierAuthority = *pIdentifierAuthority;

	for (i = 0; i < nSubAuthorityCount; i++)
	  *RtlSubAuthoritySid(pSid, i) = 0;

	return STATUS_SUCCESS;
}

/**************************************************************************
 *                 RtlSubAuthoritySid			[NTDLL.@]
 *
 * Return the Sub Authority of a SID
 *
 * PARAMS
 *   pSid          [I] SID to get the Sub Authority from.
 *   nSubAuthority [I] Sub Authority number.
 *
 * RETURNS
 *   A pointer to The Sub Authority value of pSid.
 */
LPDWORD WINAPI RtlSubAuthoritySid( PSID pSid, DWORD nSubAuthority )
{
    return &(((SID*)pSid)->SubAuthority[nSubAuthority]);
}

/**************************************************************************
 * RtlIdentifierAuthoritySid	[NTDLL.@]
 *
 * Return the Identifier Authority of a SID.
 *
 * PARAMS
 *   pSid [I] SID to get the Identifier Authority from.
 *
 * RETURNS
 *   A pointer to the Identifier Authority value of pSid.
 */
PSID_IDENTIFIER_AUTHORITY WINAPI RtlIdentifierAuthoritySid( PSID pSid )
{
    return &(((SID*)pSid)->IdentifierAuthority);
}

/**************************************************************************
 *                 RtlSubAuthorityCountSid		[NTDLL.@]
 *
 * Get the number of Sub Authorities in a SID.
 *
 * PARAMS
 *   pSid [I] SID to get the count from.
 *
 * RETURNS
 *  A pointer to the Sub Authority count of pSid.
 */
LPBYTE WINAPI RtlSubAuthorityCountSid(PSID pSid)
{
    return &(((SID*)pSid)->SubAuthorityCount);
}

/**************************************************************************
 *                 RtlCopySid				[NTDLL.@]
 */
NTSTATUS WINAPI RtlCopySid( DWORD destlen, PSID dest, PSID source )
{
	DWORD len = RtlLengthSid(source);

	if (destlen < len) return STATUS_BUFFER_TOO_SMALL;
	memmove(dest, source, len);
	return STATUS_SUCCESS;
}

/******************************************************************************
 * RtlValidSid [NTDLL.@]
 *
 * Determine if a SID is valid.
 *
 * PARAMS
 *   pSid [I] SID to check
 *
 * RETURNS
 *   TRUE if pSid is valid,
 *   FALSE otherwise.
 */
BOOLEAN WINAPI RtlValidSid( PSID pSid )
{
    BOOL ret;
    __TRY
    {
        ret = TRUE;
        if (!pSid || ((SID*)pSid)->Revision != SID_REVISION ||
            ((SID*)pSid)->SubAuthorityCount > SID_MAX_SUB_AUTHORITIES)
        {
            ret = FALSE;
        }
    }
    __EXCEPT_PAGE_FAULT
    {
        WARN("(%p): invalid pointer!\n", pSid);
        return FALSE;
    }
    __ENDTRY
    return ret;
}


/*
 *	security descriptor functions
 */

/**************************************************************************
 * RtlCreateSecurityDescriptor			[NTDLL.@]
 *
 * Initialise a SECURITY_DESCRIPTOR.
 *
 * PARAMS
 *  lpsd [O] Descriptor to initialise.
 *  rev  [I] Revision, must be set to SECURITY_DESCRIPTOR_REVISION.
 *
 * RETURNS
 *  Success: STATUS_SUCCESS.
 *  Failure: STATUS_UNKNOWN_REVISION if rev is incorrect.
 */
NTSTATUS WINAPI RtlCreateSecurityDescriptor(
	PSECURITY_DESCRIPTOR lpsd,
	DWORD rev)
{
	if (rev!=SECURITY_DESCRIPTOR_REVISION)
		return STATUS_UNKNOWN_REVISION;
	memset(lpsd,'\0',sizeof(SECURITY_DESCRIPTOR));
	((SECURITY_DESCRIPTOR*)lpsd)->Revision = SECURITY_DESCRIPTOR_REVISION;
	return STATUS_SUCCESS;
}

/**************************************************************************
 * RtlCopySecurityDescriptor            [NTDLL.@]
 *
 * Copies an absolute or self-relative SECURITY_DESCRIPTOR.
 *
 * PARAMS
 *  pSourceSD      [O] SD to copy from.
 *  pDestinationSD [I] Destination SD.
 *
 * RETURNS
 *  Success: STATUS_SUCCESS.
 *  Failure: STATUS_UNKNOWN_REVISION if rev is incorrect.
 */
NTSTATUS WINAPI RtlCopySecurityDescriptor(PSECURITY_DESCRIPTOR pSourceSD, PSECURITY_DESCRIPTOR pDestinationSD)
{
    PSID Owner, Group;
    PACL Dacl, Sacl;
    DWORD length;

    if (((SECURITY_DESCRIPTOR *)pSourceSD)->Control & SE_SELF_RELATIVE)
    {
        SECURITY_DESCRIPTOR_RELATIVE *src = pSourceSD;
        SECURITY_DESCRIPTOR_RELATIVE *dst = pDestinationSD;

        if (src->Revision != SECURITY_DESCRIPTOR_REVISION)
            return STATUS_UNKNOWN_REVISION;

        *dst = *src;
        if (src->Owner)
        {
            Owner = (PSID)SELF_RELATIVE_FIELD( src, Owner );
            length = RtlLengthSid( Owner );
            RtlCopySid(length, SELF_RELATIVE_FIELD( dst, Owner ), Owner);
        }
        if (src->Group)
        {
            Group = (PSID)SELF_RELATIVE_FIELD( src, Group );
            length = RtlLengthSid( Group );
            RtlCopySid(length, SELF_RELATIVE_FIELD( dst, Group ), Group);
        }
        if ((src->Control & SE_SACL_PRESENT) && src->Sacl)
        {
            Sacl = (PACL)SELF_RELATIVE_FIELD( src, Sacl );
            copy_acl(Sacl->AclSize, (PACL)SELF_RELATIVE_FIELD( dst, Sacl ), Sacl);
        }
        if ((src->Control & SE_DACL_PRESENT) && src->Dacl)
        {
            Dacl = (PACL)SELF_RELATIVE_FIELD( src, Dacl );
            copy_acl(Dacl->AclSize, (PACL)SELF_RELATIVE_FIELD( dst, Dacl ), Dacl);
        }
    }
    else
    {
        SECURITY_DESCRIPTOR *src = pSourceSD;
        SECURITY_DESCRIPTOR *dst = pDestinationSD;

        if (src->Revision != SECURITY_DESCRIPTOR_REVISION)
            return STATUS_UNKNOWN_REVISION;

        *dst = *src;
        if (src->Owner)
        {
            length = RtlLengthSid( src->Owner );
            dst->Owner = RtlAllocateHeap(GetProcessHeap(), 0, length);
            RtlCopySid(length, dst->Owner, src->Owner);
        }
        if (src->Group)
        {
            length = RtlLengthSid( src->Group );
            dst->Group = RtlAllocateHeap(GetProcessHeap(), 0, length);
            RtlCopySid(length, dst->Group, src->Group);
        }
        if (src->Control & SE_SACL_PRESENT)
        {
            length = src->Sacl->AclSize;
            dst->Sacl = RtlAllocateHeap(GetProcessHeap(), 0, length);
            copy_acl(length, dst->Sacl, src->Sacl);
        }
        if (src->Control & SE_DACL_PRESENT)
        {
            length = src->Dacl->AclSize;
            dst->Dacl = RtlAllocateHeap(GetProcessHeap(), 0, length);
            copy_acl(length, dst->Dacl, src->Dacl);
        }
    }

    return STATUS_SUCCESS;
}

/**************************************************************************
 * RtlValidSecurityDescriptor			[NTDLL.@]
 */
BOOLEAN WINAPI RtlValidSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor)
{
    SECURITY_DESCRIPTOR *sd = descriptor;
    return sd && sd->Revision == SECURITY_DESCRIPTOR_REVISION;
}

/**************************************************************************
 * RtlValidRelativeSecurityDescriptor		[NTDLL.@]
 */
BOOLEAN WINAPI RtlValidRelativeSecurityDescriptor(PSECURITY_DESCRIPTOR descriptor,
    ULONG length, SECURITY_INFORMATION info)
{
    FIXME("%p,%lu,%ld: semi-stub\n", descriptor, length, info);
    return RtlValidSecurityDescriptor(descriptor) == STATUS_SUCCESS;
}

/* Return active components in serialization order: SACL, DACL, owner, group.
 * The size query and copy must use the same DWORD-aligned storage lengths. */
static ULONG get_security_descriptor_parts( const SECURITY_DESCRIPTOR *sd, const void *parts[4], ULONG sizes[4] )
{
    ULONG size = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
    unsigned int i;

    if (sd->Control & SE_SELF_RELATIVE)
    {
        const SECURITY_DESCRIPTOR_RELATIVE *relative = (const SECURITY_DESCRIPTOR_RELATIVE *)sd;

        parts[0] = (sd->Control & SE_SACL_PRESENT) && relative->Sacl ? SELF_RELATIVE_FIELD( sd, Sacl ) : NULL;
        parts[1] = (sd->Control & SE_DACL_PRESENT) && relative->Dacl ? SELF_RELATIVE_FIELD( sd, Dacl ) : NULL;
        parts[2] = relative->Owner ? SELF_RELATIVE_FIELD( sd, Owner ) : NULL;
        parts[3] = relative->Group ? SELF_RELATIVE_FIELD( sd, Group ) : NULL;
    }
    else
    {
        parts[0] = sd->Control & SE_SACL_PRESENT ? sd->Sacl : NULL;
        parts[1] = sd->Control & SE_DACL_PRESENT ? sd->Dacl : NULL;
        parts[2] = sd->Owner;
        parts[3] = sd->Group;
    }
    for (i = 0; i < 4; i++)
    {
        sizes[i] = !parts[i] ? 0 : i < 2 ? ((const ACL *)parts[i])->AclSize : RtlLengthSid( (SID *)parts[i] );
        sizes[i] = (sizes[i] + sizeof(DWORD) - 1) & ~(sizeof(DWORD) - 1);
        size += sizes[i];
    }
    return size;
}

/**************************************************************************
 *  RtlLengthSecurityDescriptor			[NTDLL.@]
 */
ULONG WINAPI RtlLengthSecurityDescriptor( PSECURITY_DESCRIPTOR descriptor )
{
    const SECURITY_DESCRIPTOR *sd = descriptor;
    const void *parts[4];
    ULONG size, sizes[4];

    if (!sd) return 0;
    size = get_security_descriptor_parts( sd, parts, sizes );
    if (!(sd->Control & SE_SELF_RELATIVE)) size += sizeof(*sd) - sizeof(SECURITY_DESCRIPTOR_RELATIVE);
    return size;
}

/******************************************************************************
 *  RtlGetDaclSecurityDescriptor		[NTDLL.@]
 *
 */
NTSTATUS WINAPI RtlGetDaclSecurityDescriptor(
	IN PSECURITY_DESCRIPTOR pSecurityDescriptor,
	OUT PBOOLEAN lpbDaclPresent,
	OUT PACL *pDacl,
	OUT PBOOLEAN lpbDaclDefaulted)
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	TRACE("(%p,%p,%p,%p)\n",
	pSecurityDescriptor, lpbDaclPresent, pDacl, lpbDaclDefaulted);

	if (lpsd->Revision != SECURITY_DESCRIPTOR_REVISION)
	  return STATUS_UNKNOWN_REVISION ;

	if ( (*lpbDaclPresent = (SE_DACL_PRESENT & lpsd->Control) ? 1 : 0) )
	{
            if (lpsd->Control & SE_SELF_RELATIVE)
            {
                SECURITY_DESCRIPTOR_RELATIVE *sdr = pSecurityDescriptor;
                if (sdr->Dacl) *pDacl = (PACL)SELF_RELATIVE_FIELD( sdr, Dacl );
                else *pDacl = NULL;
            }
            else *pDacl = lpsd->Dacl;

            *lpbDaclDefaulted = (lpsd->Control & SE_DACL_DEFAULTED) != 0;
        }
        else
        {
            *pDacl = NULL;
            *lpbDaclDefaulted = 0;
        }

	return STATUS_SUCCESS;
}

/**************************************************************************
 *  RtlSetDaclSecurityDescriptor		[NTDLL.@]
 */
NTSTATUS WINAPI RtlSetDaclSecurityDescriptor (
	PSECURITY_DESCRIPTOR pSecurityDescriptor,
	BOOLEAN daclpresent,
	PACL dacl,
	BOOLEAN dacldefaulted )
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	if (lpsd->Revision!=SECURITY_DESCRIPTOR_REVISION)
		return STATUS_UNKNOWN_REVISION;
	if (lpsd->Control & SE_SELF_RELATIVE)
		return STATUS_INVALID_SECURITY_DESCR;

	if (!daclpresent)
	{
		lpsd->Control &= ~SE_DACL_PRESENT;
		return STATUS_SUCCESS;
	}

	lpsd->Control |= SE_DACL_PRESENT;
	lpsd->Dacl = dacl;

	if (dacldefaulted)
		lpsd->Control |= SE_DACL_DEFAULTED;
	else
		lpsd->Control &= ~SE_DACL_DEFAULTED;

	return STATUS_SUCCESS;
}

/******************************************************************************
 *  RtlGetSaclSecurityDescriptor		[NTDLL.@]
 *
 */
NTSTATUS WINAPI RtlGetSaclSecurityDescriptor(
	IN PSECURITY_DESCRIPTOR pSecurityDescriptor,
	OUT PBOOLEAN lpbSaclPresent,
	OUT PACL *pSacl,
	OUT PBOOLEAN lpbSaclDefaulted)
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	TRACE("(%p,%p,%p,%p)\n",
	pSecurityDescriptor, lpbSaclPresent, pSacl, lpbSaclDefaulted);

	if (lpsd->Revision != SECURITY_DESCRIPTOR_REVISION)
	  return STATUS_UNKNOWN_REVISION;

	if ( (*lpbSaclPresent = (SE_SACL_PRESENT & lpsd->Control) ? 1 : 0) )
	{
            if (lpsd->Control & SE_SELF_RELATIVE)
            {
                SECURITY_DESCRIPTOR_RELATIVE *sdr = pSecurityDescriptor;
                if (sdr->Sacl) *pSacl = (PACL)SELF_RELATIVE_FIELD( sdr, Sacl );
                else *pSacl = NULL;
            }
            else *pSacl = lpsd->Sacl;

            *lpbSaclDefaulted = (lpsd->Control & SE_SACL_DEFAULTED) != 0;
	}
	return STATUS_SUCCESS;
}

/**************************************************************************
 * RtlSetSaclSecurityDescriptor			[NTDLL.@]
 */
NTSTATUS WINAPI RtlSetSaclSecurityDescriptor (
	PSECURITY_DESCRIPTOR pSecurityDescriptor,
	BOOLEAN saclpresent,
	PACL sacl,
	BOOLEAN sacldefaulted)
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	if (lpsd->Revision!=SECURITY_DESCRIPTOR_REVISION)
		return STATUS_UNKNOWN_REVISION;
	if (lpsd->Control & SE_SELF_RELATIVE)
		return STATUS_INVALID_SECURITY_DESCR;
	if (!saclpresent) {
		lpsd->Control &= ~SE_SACL_PRESENT;
		return 0;
	}
	lpsd->Control |= SE_SACL_PRESENT;
	lpsd->Sacl = sacl;
	if (sacldefaulted)
		lpsd->Control |= SE_SACL_DEFAULTED;
	else
		lpsd->Control &= ~SE_SACL_DEFAULTED;
	return STATUS_SUCCESS;
}

/**************************************************************************
 * RtlGetOwnerSecurityDescriptor		[NTDLL.@]
 */
NTSTATUS WINAPI RtlGetOwnerSecurityDescriptor(
	PSECURITY_DESCRIPTOR pSecurityDescriptor,
	PSID *Owner,
	PBOOLEAN OwnerDefaulted)
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	if ( !lpsd  || !Owner || !OwnerDefaulted )
		return STATUS_INVALID_PARAMETER;

        if ( lpsd->Control & SE_OWNER_DEFAULTED )
            *OwnerDefaulted = TRUE;
        else
            *OwnerDefaulted = FALSE;

        if (lpsd->Control & SE_SELF_RELATIVE)
        {
            SECURITY_DESCRIPTOR_RELATIVE *sd = pSecurityDescriptor;
            if (sd->Owner) *Owner = (PSID)SELF_RELATIVE_FIELD( sd, Owner );
            else *Owner = NULL;
        }
        else
            *Owner = lpsd->Owner;

	return STATUS_SUCCESS;
}

/**************************************************************************
 *                 RtlSetOwnerSecurityDescriptor		[NTDLL.@]
 */
NTSTATUS WINAPI RtlSetOwnerSecurityDescriptor(
	PSECURITY_DESCRIPTOR pSecurityDescriptor,
	PSID owner,
	BOOLEAN ownerdefaulted)
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	if (lpsd->Revision!=SECURITY_DESCRIPTOR_REVISION)
		return STATUS_UNKNOWN_REVISION;
	if (lpsd->Control & SE_SELF_RELATIVE)
		return STATUS_INVALID_SECURITY_DESCR;

	lpsd->Owner = owner;
	if (ownerdefaulted)
		lpsd->Control |= SE_OWNER_DEFAULTED;
	else
		lpsd->Control &= ~SE_OWNER_DEFAULTED;
	return STATUS_SUCCESS;
}

/**************************************************************************
 *                 RtlSetGroupSecurityDescriptor		[NTDLL.@]
 */
NTSTATUS WINAPI RtlSetGroupSecurityDescriptor (
	PSECURITY_DESCRIPTOR pSecurityDescriptor,
	PSID group,
	BOOLEAN groupdefaulted)
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	if (lpsd->Revision!=SECURITY_DESCRIPTOR_REVISION)
		return STATUS_UNKNOWN_REVISION;
	if (lpsd->Control & SE_SELF_RELATIVE)
		return STATUS_INVALID_SECURITY_DESCR;

	lpsd->Group = group;
	if (groupdefaulted)
		lpsd->Control |= SE_GROUP_DEFAULTED;
	else
		lpsd->Control &= ~SE_GROUP_DEFAULTED;
	return STATUS_SUCCESS;
}

/**************************************************************************
 *                 RtlGetGroupSecurityDescriptor		[NTDLL.@]
 */
NTSTATUS WINAPI RtlGetGroupSecurityDescriptor(
	PSECURITY_DESCRIPTOR pSecurityDescriptor,
	PSID *Group,
	PBOOLEAN GroupDefaulted)
{
	SECURITY_DESCRIPTOR* lpsd=pSecurityDescriptor;

	if ( !lpsd || !Group || !GroupDefaulted )
		return STATUS_INVALID_PARAMETER;

        if ( lpsd->Control & SE_GROUP_DEFAULTED )
            *GroupDefaulted = TRUE;
        else
            *GroupDefaulted = FALSE;

        if (lpsd->Control & SE_SELF_RELATIVE)
        {
            SECURITY_DESCRIPTOR_RELATIVE *sd = pSecurityDescriptor;
            if (sd->Group) *Group = (PSID)SELF_RELATIVE_FIELD( sd, Group );
            else *Group = NULL;
        }
        else
            *Group = lpsd->Group;

	return STATUS_SUCCESS;
}

/**************************************************************************
 *                 RtlMakeSelfRelativeSD		[NTDLL.@]
 */
NTSTATUS WINAPI RtlMakeSelfRelativeSD(
	IN PSECURITY_DESCRIPTOR pAbsoluteSecurityDescriptor,
	IN PSECURITY_DESCRIPTOR pSelfRelativeSecurityDescriptor,
	IN OUT LPDWORD lpdwBufferLength)
{
    SECURITY_DESCRIPTOR *source = pAbsoluteSecurityDescriptor;
    SECURITY_DESCRIPTOR_RELATIVE *relative = pSelfRelativeSecurityDescriptor;
    const void *parts[4];
    ULONG size, sizes[4], offset = sizeof(*relative);
    ULONG *offsets[4];
    unsigned int i;

    TRACE(" %p %p %p(%ld)\n", source, relative, lpdwBufferLength,
        lpdwBufferLength ? *lpdwBufferLength: -1);

    if (!lpdwBufferLength || !source)
        return STATUS_INVALID_PARAMETER;

    size = get_security_descriptor_parts( source, parts, sizes );
    if (*lpdwBufferLength < size)
    {
        *lpdwBufferLength = size;
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (!relative)
        return STATUS_INVALID_PARAMETER;

    relative->Revision = source->Revision;
    relative->Sbz1 = source->Sbz1;
    relative->Control = source->Control | SE_SELF_RELATIVE;
    offsets[0] = &relative->Sacl;
    offsets[1] = &relative->Dacl;
    offsets[2] = &relative->Owner;
    offsets[3] = &relative->Group;
    for (i = 0; i < 4; i++)
    {
        *offsets[i] = sizes[i] ? offset : 0;
        if (!sizes[i]) continue;
        memcpy( (BYTE *)relative + offset, parts[i], sizes[i] );
        offset += sizes[i];
    }

    return STATUS_SUCCESS;
}


/**************************************************************************
 *                 RtlSelfRelativeToAbsoluteSD [NTDLL.@]
 */
NTSTATUS WINAPI RtlSelfRelativeToAbsoluteSD(
        IN PSECURITY_DESCRIPTOR pSelfRelativeSecurityDescriptor,
	OUT PSECURITY_DESCRIPTOR pAbsoluteSecurityDescriptor,
	OUT LPDWORD lpdwAbsoluteSecurityDescriptorSize,
	OUT PACL pDacl,
	OUT LPDWORD lpdwDaclSize,
	OUT PACL pSacl,
	OUT LPDWORD lpdwSaclSize,
	OUT PSID pOwner,
	OUT LPDWORD lpdwOwnerSize,
	OUT PSID pPrimaryGroup,
	OUT LPDWORD lpdwPrimaryGroupSize)
{
    NTSTATUS status = STATUS_SUCCESS;
    SECURITY_DESCRIPTOR* pAbs = pAbsoluteSecurityDescriptor;
    SECURITY_DESCRIPTOR_RELATIVE* pRel = pSelfRelativeSecurityDescriptor;

    if (!pRel ||
        !lpdwAbsoluteSecurityDescriptorSize ||
        !lpdwDaclSize ||
        !lpdwSaclSize ||
        !lpdwOwnerSize ||
        !lpdwPrimaryGroupSize ||
        ~pRel->Control & SE_SELF_RELATIVE)
        return STATUS_INVALID_PARAMETER;

    /* Confirm buffers are sufficiently large */
    if (*lpdwAbsoluteSecurityDescriptorSize < sizeof(SECURITY_DESCRIPTOR))
    {
        *lpdwAbsoluteSecurityDescriptorSize = sizeof(SECURITY_DESCRIPTOR);
        status = STATUS_BUFFER_TOO_SMALL;
    }

    if ((pRel->Control & SE_DACL_PRESENT) && pRel->Dacl &&
        *lpdwDaclSize  < ((PACL)SELF_RELATIVE_FIELD(pRel,Dacl))->AclSize)
    {
        *lpdwDaclSize = ((PACL)SELF_RELATIVE_FIELD(pRel,Dacl))->AclSize;
        status = STATUS_BUFFER_TOO_SMALL;
    }

    if ((pRel->Control & SE_SACL_PRESENT) && pRel->Sacl &&
        *lpdwSaclSize  < ((PACL)SELF_RELATIVE_FIELD(pRel,Sacl))->AclSize)
    {
        *lpdwSaclSize = ((PACL)SELF_RELATIVE_FIELD(pRel,Sacl))->AclSize;
        status = STATUS_BUFFER_TOO_SMALL;
    }

    if (pRel->Owner &&
        *lpdwOwnerSize < RtlLengthSid((PSID)SELF_RELATIVE_FIELD(pRel,Owner)))
    {
        *lpdwOwnerSize = RtlLengthSid((PSID)SELF_RELATIVE_FIELD(pRel,Owner));
        status = STATUS_BUFFER_TOO_SMALL;
    }

    if (pRel->Group &&
        *lpdwPrimaryGroupSize < RtlLengthSid((PSID)SELF_RELATIVE_FIELD(pRel,Group)))
    {
        *lpdwPrimaryGroupSize = RtlLengthSid((PSID)SELF_RELATIVE_FIELD(pRel,Group));
        status = STATUS_BUFFER_TOO_SMALL;
    }

    if (status != STATUS_SUCCESS)
        return status;

    /* Copy structures, and clear the ones we don't set */
    pAbs->Revision = pRel->Revision;
    pAbs->Control = pRel->Control & ~SE_SELF_RELATIVE;
    pAbs->Sacl = NULL;
    pAbs->Dacl = NULL;
    pAbs->Owner = NULL;
    pAbs->Group = NULL;

    if ((pRel->Control & SE_SACL_PRESENT) && pRel->Sacl)
    {
        PACL pAcl = (PACL)SELF_RELATIVE_FIELD( pRel, Sacl );

        memcpy(pSacl, pAcl, pAcl->AclSize);
        pAbs->Sacl = pSacl;
    }

    if ((pRel->Control & SE_DACL_PRESENT) && pRel->Dacl)
    {
        PACL pAcl = (PACL)SELF_RELATIVE_FIELD( pRel, Dacl );
        memcpy(pDacl, pAcl, pAcl->AclSize);
        pAbs->Dacl = pDacl;
    }

    if (pRel->Owner)
    {
        PSID psid = (PSID)SELF_RELATIVE_FIELD( pRel, Owner );
        memcpy(pOwner, psid, RtlLengthSid(psid));
        pAbs->Owner = pOwner;
    }

    if (pRel->Group)
    {
        PSID psid = (PSID)SELF_RELATIVE_FIELD( pRel, Group );
        memcpy(pPrimaryGroup, psid, RtlLengthSid(psid));
        pAbs->Group = pPrimaryGroup;
    }

    return status;
}

/******************************************************************************
 * RtlGetControlSecurityDescriptor (NTDLL.@)
 */
NTSTATUS WINAPI RtlGetControlSecurityDescriptor(
    PSECURITY_DESCRIPTOR pSecurityDescriptor,
    PSECURITY_DESCRIPTOR_CONTROL pControl,
    LPDWORD lpdwRevision)
{
    SECURITY_DESCRIPTOR *lpsd = pSecurityDescriptor;

    TRACE("(%p,%p,%p)\n",pSecurityDescriptor,pControl,lpdwRevision);

    *lpdwRevision = lpsd->Revision;

    if (*lpdwRevision != SECURITY_DESCRIPTOR_REVISION)
        return STATUS_UNKNOWN_REVISION;

    *pControl = lpsd->Control;

    return STATUS_SUCCESS;
}

/******************************************************************************
 * RtlSetControlSecurityDescriptor (NTDLL.@)
 */
NTSTATUS WINAPI RtlSetControlSecurityDescriptor(
    PSECURITY_DESCRIPTOR SecurityDescriptor,
    SECURITY_DESCRIPTOR_CONTROL ControlBitsOfInterest,
    SECURITY_DESCRIPTOR_CONTROL ControlBitsToSet)
{
    SECURITY_DESCRIPTOR_CONTROL const immutable
       = SE_OWNER_DEFAULTED  | SE_GROUP_DEFAULTED
       | SE_DACL_PRESENT     | SE_DACL_DEFAULTED
       | SE_SACL_PRESENT     | SE_SACL_DEFAULTED
       | SE_RM_CONTROL_VALID | SE_SELF_RELATIVE
       ;

    SECURITY_DESCRIPTOR *lpsd = SecurityDescriptor;

    TRACE("(%p 0x%04x 0x%04x)\n", SecurityDescriptor,
          ControlBitsOfInterest, ControlBitsToSet);

    if ((ControlBitsOfInterest | ControlBitsToSet) & immutable)
        return STATUS_INVALID_PARAMETER;

    lpsd->Control |=  (ControlBitsOfInterest &  ControlBitsToSet);
    lpsd->Control &= ~(ControlBitsOfInterest & ~ControlBitsToSet);

    return STATUS_SUCCESS;
}


/**************************************************************************
 *                 RtlAbsoluteToSelfRelativeSD [NTDLL.@]
 */
NTSTATUS WINAPI RtlAbsoluteToSelfRelativeSD(
    PSECURITY_DESCRIPTOR AbsoluteSecurityDescriptor,
    PSECURITY_DESCRIPTOR SelfRelativeSecurityDescriptor,
    PULONG BufferLength)
{
    SECURITY_DESCRIPTOR *abs = AbsoluteSecurityDescriptor;

    TRACE("%p %p %p\n", AbsoluteSecurityDescriptor,
          SelfRelativeSecurityDescriptor, BufferLength);

    if (abs->Control & SE_SELF_RELATIVE)
        return STATUS_BAD_DESCRIPTOR_FORMAT;

    return RtlMakeSelfRelativeSD(AbsoluteSecurityDescriptor, 
        SelfRelativeSecurityDescriptor, BufferLength);
}

/******************************************************************************
 *  RtlNewSecurityObject		[NTDLL.@]
 */
NTSTATUS WINAPI RtlNewSecurityObject(PSECURITY_DESCRIPTOR parent, PSECURITY_DESCRIPTOR creator,
    PSECURITY_DESCRIPTOR *descr, BOOLEAN is_container, HANDLE token, PGENERIC_MAPPING mapping)
{
    return RtlNewSecurityObjectEx(parent, creator, descr, NULL, is_container, 0, token, mapping);
}

/******************************************************************************
 *  RtlNewSecurityObjectWithMultipleInheritance        [NTDLL.@]
 */
NTSTATUS WINAPI RtlNewSecurityObjectWithMultipleInheritance(PSECURITY_DESCRIPTOR parent, PSECURITY_DESCRIPTOR creator,
    PSECURITY_DESCRIPTOR *descr, GUID **types, ULONG count, BOOLEAN is_container, ULONG flags,
    HANDLE token, PGENERIC_MAPPING mapping )
{
    FIXME("semi-stub\n");
    return RtlNewSecurityObjectEx(parent, creator, descr, NULL, is_container, flags, token, mapping);
}

/******************************************************************************
 *  RtlDeleteSecurityObject		[NTDLL.@]
 */
NTSTATUS WINAPI RtlDeleteSecurityObject( PSECURITY_DESCRIPTOR *descr )
{
    FIXME("%p stub.\n", descr);
    RtlFreeHeap( GetProcessHeap(), 0, *descr );
    return STATUS_SUCCESS;
}

/*
 *	access control list's
 */

/**************************************************************************
 *                 RtlCreateAcl				[NTDLL.@]
 *
 * NOTES
 *    This should return NTSTATUS
 */
NTSTATUS WINAPI RtlCreateAcl(PACL acl,DWORD size,DWORD rev)
{
	TRACE("%p 0x%08lx 0x%08lx\n", acl, size, rev);

	if (rev < MIN_ACL_REVISION || rev > MAX_ACL_REVISION)
		return STATUS_INVALID_PARAMETER;
	if (size<sizeof(ACL))
		return STATUS_BUFFER_TOO_SMALL;
	if (size>0xFFFF)
		return STATUS_INVALID_PARAMETER;

	memset(acl,'\0',sizeof(ACL));
	acl->AclRevision	= rev;
	acl->AclSize		= size;
	acl->AceCount		= 0;
	return STATUS_SUCCESS;
}

/**************************************************************************
 *                 RtlFirstFreeAce			[NTDLL.@]
 * looks for the AceCount+1 ACE, and if it is still within the alloced
 * ACL, return a pointer to it
 */
BOOLEAN WINAPI RtlFirstFreeAce(
	PACL acl,
	PACE_HEADER *x)
{
	PACE_HEADER	ace;
	int		i;

	*x = 0;
	ace = (PACE_HEADER)(acl+1);
	for (i=0;i<acl->AceCount;i++) {
		if ((BYTE *)ace >= (BYTE *)acl + acl->AclSize)
			return FALSE;
		ace = (PACE_HEADER)(((BYTE*)ace)+ace->AceSize);
	}
	if ((BYTE *)ace <= (BYTE *)acl + acl->AclSize)
		*x = ace;
	return TRUE;
}

/**************************************************************************
 *                 RtlAddAce				[NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAce(
	PACL acl,
	DWORD rev,
	DWORD xnrofaces,
	PACE_HEADER acestart,
	DWORD acelen)
{
	PACE_HEADER	ace,targetace;
	int		nrofaces;

	if (!RtlValidAcl(acl))
		return STATUS_INVALID_PARAMETER;
	if (!RtlFirstFreeAce(acl,&targetace))
		return STATUS_INVALID_PARAMETER;
	if (!targetace)
		return STATUS_ALLOTTED_SPACE_EXCEEDED;
	nrofaces=0;ace=acestart;
	while (((BYTE *)ace - (BYTE *)acestart) < acelen) {
		nrofaces++;
		ace = (PACE_HEADER)(((BYTE*)ace)+ace->AceSize);
	}
	if ((BYTE *)targetace + acelen > (BYTE *)acl + acl->AclSize) /* too much aces */
		return STATUS_INVALID_PARAMETER;
	memcpy(targetace,acestart,acelen);
	acl->AceCount+=nrofaces;
	if (rev > acl->AclRevision)
		acl->AclRevision = rev;
	return STATUS_SUCCESS;
}

/**************************************************************************
 *                 RtlDeleteAce				[NTDLL.@]
 */
NTSTATUS  WINAPI RtlDeleteAce(PACL pAcl, DWORD dwAceIndex)
{
	NTSTATUS status;
	PACE_HEADER pAce;

	status = RtlGetAce(pAcl,dwAceIndex,(LPVOID*)&pAce);

	if (STATUS_SUCCESS == status)
	{
		PACE_HEADER pcAce;
		DWORD len = 0;

		/* skip over the ACE we are deleting */
		pcAce = (PACE_HEADER)(((BYTE*)pAce)+pAce->AceSize);
		dwAceIndex++;

		/* calculate the length of the rest */
		for (; dwAceIndex < pAcl->AceCount; dwAceIndex++)
		{
			len += pcAce->AceSize;
			pcAce = (PACE_HEADER)(((BYTE*)pcAce) + pcAce->AceSize);
		}

		/* slide them all backwards */
		memmove(pAce, ((BYTE*)pAce)+pAce->AceSize, len);
		pAcl->AceCount--;
	}

	TRACE("pAcl=%p dwAceIndex=%ld status=0x%08lx\n", pAcl, dwAceIndex, status);

	return status;
}

/******************************************************************************
 *  RtlAddAccessAllowedAce		[NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAccessAllowedAce(
	IN OUT PACL pAcl,
	IN DWORD dwAceRevision,
	IN DWORD AccessMask,
	IN PSID pSid)
{
	return RtlAddAccessAllowedAceEx( pAcl, dwAceRevision, 0, AccessMask, pSid);
}
 
/******************************************************************************
 *  RtlAddAccessAllowedAceEx		[NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAccessAllowedAceEx(
	IN OUT PACL pAcl,
	IN DWORD dwAceRevision,
	IN DWORD AceFlags,
	IN DWORD AccessMask,
	IN PSID pSid)
{
   TRACE("(%p,0x%08lx,0x%08lx,%p)\n", pAcl, dwAceRevision, AccessMask, pSid);

    return add_access_ace(pAcl, dwAceRevision, AceFlags,
                          AccessMask, pSid, ACCESS_ALLOWED_ACE_TYPE);
}

/******************************************************************************
 *  RtlAddAccessAllowedObjectAce		[NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAccessAllowedObjectAce(
    IN OUT PACL pAcl,
    IN DWORD dwAceRevision,
    IN DWORD dwAceFlags,
    IN DWORD dwAccessMask,
    IN GUID* pObjectTypeGuid,
    IN GUID* pInheritedObjectTypeGuid,
    IN PSID pSid)
{
    FIXME("%p %lx %lx %lx %p %p %p - stub\n", pAcl, dwAceRevision, dwAceFlags, dwAccessMask,
          pObjectTypeGuid, pInheritedObjectTypeGuid, pSid);
    return STATUS_NOT_IMPLEMENTED;
}

/******************************************************************************
 *  RtlAddAccessDeniedAce		[NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAccessDeniedAce(
	IN OUT PACL pAcl,
	IN DWORD dwAceRevision,
	IN DWORD AccessMask,
	IN PSID pSid)
{
	return RtlAddAccessDeniedAceEx( pAcl, dwAceRevision, 0, AccessMask, pSid);
}

/******************************************************************************
 *  RtlAddAccessDeniedAceEx		[NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAccessDeniedAceEx(
	IN OUT PACL pAcl,
	IN DWORD dwAceRevision,
	IN DWORD AceFlags,
	IN DWORD AccessMask,
	IN PSID pSid)
{
   TRACE("(%p,0x%08lx,0x%08lx,%p)\n", pAcl, dwAceRevision, AccessMask, pSid);

    return add_access_ace(pAcl, dwAceRevision, AceFlags,
                          AccessMask, pSid, ACCESS_DENIED_ACE_TYPE);
}

/******************************************************************************
 *  RtlAddAccessDeniedObjectAce [NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAccessDeniedObjectAce(
    IN OUT PACL pAcl,
    IN DWORD dwAceRevision,
    IN DWORD dwAceFlags,
    IN DWORD dwAccessMask,
    IN GUID* pObjectTypeGuid,
    IN GUID* pInheritedObjectTypeGuid,
    IN PSID pSid)
{
    FIXME("%p %lx %lx %lx %p %p %p - stub\n", pAcl, dwAceRevision, dwAceFlags, dwAccessMask,
          pObjectTypeGuid, pInheritedObjectTypeGuid, pSid);
    return STATUS_NOT_IMPLEMENTED;
}

/************************************************************************** 
 *  RtlAddAuditAccessAce     [NTDLL.@] 
 */ 
NTSTATUS WINAPI RtlAddAuditAccessAceEx(
    IN OUT PACL pAcl, 
    IN DWORD dwAceRevision, 
    IN DWORD dwAceFlags,
    IN DWORD dwAccessMask, 
    IN PSID pSid, 
    IN BOOL bAuditSuccess, 
    IN BOOL bAuditFailure) 
{ 
    TRACE("(%p,%ld,0x%08lx,0x%08lx,%p,%u,%u)\n",pAcl,dwAceRevision,dwAceFlags,dwAccessMask,
          pSid,bAuditSuccess,bAuditFailure);

    if (bAuditSuccess)
        dwAceFlags |= SUCCESSFUL_ACCESS_ACE_FLAG;

    if (bAuditFailure)
        dwAceFlags |= FAILED_ACCESS_ACE_FLAG;

    return add_access_ace(pAcl, dwAceRevision, dwAceFlags,
                          dwAccessMask, pSid, SYSTEM_AUDIT_ACE_TYPE);
} 

/**************************************************************************
 *  RtlAddAuditAccessAce     [NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAuditAccessAce(
    IN OUT PACL pAcl,
    IN DWORD dwAceRevision,
    IN DWORD dwAccessMask,
    IN PSID pSid,
    IN BOOL bAuditSuccess,
    IN BOOL bAuditFailure)
{
    return RtlAddAuditAccessAceEx(pAcl, dwAceRevision, 0, dwAccessMask, pSid, bAuditSuccess, bAuditFailure);
}

/******************************************************************************
 *  RtlAddAuditAccessObjectAce [NTDLL.@]
 */
NTSTATUS WINAPI RtlAddAuditAccessObjectAce(
    IN OUT PACL pAcl,
    IN DWORD dwAceRevision,
    IN DWORD dwAceFlags,
    IN DWORD dwAccessMask,
    IN GUID* pObjectTypeGuid,
    IN GUID* pInheritedObjectTypeGuid,
    IN PSID pSid,
    IN BOOL bAuditSuccess,
    IN BOOL bAuditFailure)
{
    FIXME("%p %lx %lx %lx %p %p %p %d %d - stub\n", pAcl, dwAceRevision, dwAceFlags, dwAccessMask,
          pObjectTypeGuid, pInheritedObjectTypeGuid, pSid, bAuditSuccess, bAuditFailure);
    return STATUS_NOT_IMPLEMENTED;
}

/**************************************************************************
 *  RtlAddMandatoryAce     [NTDLL.@]
 */
NTSTATUS WINAPI RtlAddMandatoryAce(
    IN OUT PACL pAcl,
    IN DWORD dwAceRevision,
    IN DWORD dwAceFlags,
    IN DWORD dwMandatoryFlags,
    IN DWORD dwAceType,
    IN PSID pSid)
{
    TRACE("(%p, %lu, 0x%08lx, 0x%08lx, %lu, %p)\n",
          pAcl, dwAceRevision, dwAceFlags, dwMandatoryFlags, dwAceType, pSid);

    if (dwAceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
        return STATUS_INVALID_PARAMETER;
    if (dwMandatoryFlags & ~SYSTEM_MANDATORY_LABEL_VALID_MASK)
        return STATUS_INVALID_PARAMETER;

    return add_access_ace(pAcl, dwAceRevision, dwAceFlags, dwMandatoryFlags, pSid, dwAceType);
}

/**************************************************************************
 *  RtlAddProcessTrustLabelAce		[NTDLL.@]
 */
NTSTATUS WINAPI RtlAddProcessTrustLabelAce( ACL *acl, DWORD revision, DWORD flags,
                                            PSID sid, DWORD type, DWORD mask )
{
    TRACE( "%p %lx %lx %p %lx %lx\n", acl, revision, flags, sid, type, mask );

    if (type != SYSTEM_PROCESS_TRUST_LABEL_ACE_TYPE) return STATUS_INVALID_PARAMETER;
    if (mask & ~SYSTEM_PROCESS_TRUST_LABEL_VALID_MASK) return STATUS_INVALID_PARAMETER;

    return add_access_ace( acl, revision, flags, mask, sid, type );
}

/******************************************************************************
 *  RtlValidAcl		[NTDLL.@]
 */
BOOLEAN WINAPI RtlValidAcl(PACL pAcl)
{
        BOOLEAN ret;
	TRACE("(%p)\n", pAcl);

	__TRY
	{
		PACE_HEADER	ace;
		int		i;

                if (pAcl->AclRevision < MIN_ACL_REVISION ||
                    pAcl->AclRevision > MAX_ACL_REVISION)
                    ret = FALSE;
                else
                {
                    ace = (PACE_HEADER)(pAcl+1);
                    ret = TRUE;
                    for (i=0;i<=pAcl->AceCount;i++)
                    {
                        if ((char *)ace > (char *)pAcl + pAcl->AclSize)
                        {
                            ret = FALSE;
                            break;
                        }
                        if (i != pAcl->AceCount)
                            ace = (PACE_HEADER)(((BYTE*)ace)+ace->AceSize);
                    }
                }
	}
	__EXCEPT_PAGE_FAULT
	{
		WARN("(%p): invalid pointer!\n", pAcl);
		return FALSE;
	}
	__ENDTRY
        return ret;
}

/******************************************************************************
 *  RtlGetAce		[NTDLL.@]
 */
NTSTATUS WINAPI RtlGetAce(PACL pAcl,DWORD dwAceIndex,LPVOID *pAce )
{
	PACE_HEADER ace;

	TRACE("(%p,%ld,%p)\n",pAcl,dwAceIndex,pAce);

	if (dwAceIndex >= pAcl->AceCount)
		return STATUS_INVALID_PARAMETER;

	ace = (PACE_HEADER)(pAcl + 1);
	for (;dwAceIndex;dwAceIndex--)
		ace = (PACE_HEADER)(((BYTE*)ace)+ace->AceSize);

	*pAce = ace;

	return STATUS_SUCCESS;
}

/*************************************************************************
 * RtlAreAllAccessesGranted   [NTDLL.@]
 */
BOOLEAN WINAPI RtlAreAllAccessesGranted( ACCESS_MASK granted, ACCESS_MASK desired )
{
    return (granted & desired) == desired;
}

/*************************************************************************
 * RtlAreAnyAccessesGranted   [NTDLL.@]
 */
BOOLEAN WINAPI RtlAreAnyAccessesGranted( ACCESS_MASK granted, ACCESS_MASK desired )
{
    return (granted & desired) != 0;
}

/*************************************************************************
 * RtlMapGenericMask   [NTDLL.@]
 */
void WINAPI RtlMapGenericMask( ACCESS_MASK *mask, const GENERIC_MAPPING *mapping )
{
    if (*mask & GENERIC_READ) *mask |= mapping->GenericRead;
    if (*mask & GENERIC_WRITE) *mask |= mapping->GenericWrite;
    if (*mask & GENERIC_EXECUTE) *mask |= mapping->GenericExecute;
    if (*mask & GENERIC_ALL) *mask |= mapping->GenericAll;
    *mask &= ~(GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL);
}

/*************************************************************************
 * RtlCopyLuid   [NTDLL.@]
 */
void WINAPI RtlCopyLuid( LUID *dest, const LUID *src )
{
    *dest = *src;
}

/*************************************************************************
 * RtlEqualLuid   [NTDLL.@]
 */
BOOLEAN WINAPI RtlEqualLuid( const LUID *luid1, const LUID *luid2 )
{
  return (luid1->LowPart == luid2->LowPart && luid1->HighPart == luid2->HighPart);
}

/*************************************************************************
 * RtlCopyLuidAndAttributesArray   [NTDLL.@]
 */
void WINAPI RtlCopyLuidAndAttributesArray( ULONG count, const LUID_AND_ATTRIBUTES *src, PLUID_AND_ATTRIBUTES dest )
{
    ULONG i;

    for (i = 0; i < count; i++) dest[i] = src[i];
}

/*
 *	misc
 */

/******************************************************************************
 *  RtlAdjustPrivilege		[NTDLL.@]
 *
 * Enables or disables a privilege from the calling thread or process.
 *
 * PARAMS
 *  Privilege     [I] Privilege index to change.
 *  Enable        [I] If TRUE, then enable the privilege otherwise disable.
 *  CurrentThread [I] If TRUE, then enable in calling thread, otherwise process.
 *  Enabled       [O] Whether privilege was previously enabled or disabled.
 *
 * RETURNS
 *  Success: STATUS_SUCCESS.
 *  Failure: NTSTATUS code.
 *
 * SEE ALSO
 *  NtAdjustPrivilegesToken, NtOpenThreadToken, NtOpenProcessToken.
 *
 */
NTSTATUS WINAPI
RtlAdjustPrivilege(ULONG Privilege,
                   BOOLEAN Enable,
                   BOOLEAN CurrentThread,
                   PBOOLEAN Enabled)
{
    TOKEN_PRIVILEGES NewState;
    TOKEN_PRIVILEGES OldState;
    ULONG ReturnLength;
    HANDLE TokenHandle;
    NTSTATUS Status;

    TRACE("(%ld, %s, %s, %p)\n", Privilege, Enable ? "TRUE" : "FALSE",
        CurrentThread ? "TRUE" : "FALSE", Enabled);

    if (CurrentThread)
    {
        Status = NtOpenThreadToken(GetCurrentThread(),
                                   TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY,
                                   FALSE,
                                   &TokenHandle);
    }
    else
    {
        Status = NtOpenProcessToken(GetCurrentProcess(),
                                    TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY,
                                    &TokenHandle);
    }

    if (Status)
    {
        WARN("Retrieving token handle failed (Status %lx)\n", Status);
        return Status;
    }

    OldState.PrivilegeCount = 1;

    NewState.PrivilegeCount = 1;
    NewState.Privileges[0].Luid.LowPart = Privilege;
    NewState.Privileges[0].Luid.HighPart = 0;
    NewState.Privileges[0].Attributes = (Enable) ? SE_PRIVILEGE_ENABLED : 0;

    Status = NtAdjustPrivilegesToken(TokenHandle,
                                     FALSE,
                                     &NewState,
                                     sizeof(TOKEN_PRIVILEGES),
                                     &OldState,
                                     &ReturnLength);
    NtClose (TokenHandle);
    if (Status == STATUS_NOT_ALL_ASSIGNED)
    {
        TRACE("Failed to assign all privileges\n");
        return STATUS_PRIVILEGE_NOT_HELD;
    }
    if (Status)
    {
        WARN("NtAdjustPrivilegesToken() failed (Status %lx)\n", Status);
        return Status;
    }

    if (OldState.PrivilegeCount == 0)
        *Enabled = Enable;
    else
        *Enabled = (OldState.Privileges[0].Attributes & SE_PRIVILEGE_ENABLED);

    return STATUS_SUCCESS;
}

/******************************************************************************
 *  RtlImpersonateSelf		[NTDLL.@]
 *
 * Makes an impersonation token that represents the process user and assigns
 * to the current thread.
 *
 * PARAMS
 *  ImpersonationLevel [I] Level at which to impersonate.
 *
 * RETURNS
 *  Success: STATUS_SUCCESS.
 *  Failure: NTSTATUS code.
 */
NTSTATUS WINAPI
RtlImpersonateSelf(SECURITY_IMPERSONATION_LEVEL ImpersonationLevel)
{
    SECURITY_QUALITY_OF_SERVICE qos;
    NTSTATUS Status;
    OBJECT_ATTRIBUTES attr;
    HANDLE ProcessToken;
    HANDLE ImpersonationToken;

    TRACE("(%08x)\n", ImpersonationLevel);

    Status = NtOpenProcessToken( NtCurrentProcess(), TOKEN_DUPLICATE,
                                 &ProcessToken);
    if (Status != STATUS_SUCCESS)
        return Status;

    qos.Length = sizeof(qos);
    qos.ImpersonationLevel = ImpersonationLevel;
    qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    qos.EffectiveOnly = FALSE;
    InitializeObjectAttributes( &attr, NULL, 0, NULL, NULL );
    attr.SecurityQualityOfService = &qos;

    Status = NtDuplicateToken( ProcessToken, TOKEN_IMPERSONATE, &attr, FALSE,
                               TokenImpersonation, &ImpersonationToken );
    if (Status != STATUS_SUCCESS)
    {
        NtClose( ProcessToken );
        return Status;
    }

    Status = NtSetInformationThread( GetCurrentThread(),
                                     ThreadImpersonationToken,
                                     &ImpersonationToken,
                                     sizeof(ImpersonationToken) );

    NtClose( ImpersonationToken );
    NtClose( ProcessToken );

    return Status;
}


/******************************************************************************
 * RtlConvertSidToUnicodeString (NTDLL.@)
 *
 * The returned SID is used to access the USER registry hive usually
 *
 * the native function returns something like
 * "S-1-5-21-0000000000-000000000-0000000000-500";
 */
NTSTATUS WINAPI RtlConvertSidToUnicodeString(
       PUNICODE_STRING String,
       PSID pSid,
       BOOLEAN AllocateString)
{
    WCHAR buffer[2 + 10 + 10 + 10 * SID_MAX_SUB_AUTHORITIES];
    WCHAR *p = buffer;
    const SID *sid = pSid;
    DWORD i, len;

    *p++ = 'S';
    p += swprintf( p, ARRAY_SIZE(buffer) - (p - buffer), L"-%u", sid->Revision );
    p += swprintf( p, ARRAY_SIZE(buffer) - (p - buffer), L"-%u",
                   MAKELONG( MAKEWORD( sid->IdentifierAuthority.Value[5],
                                       sid->IdentifierAuthority.Value[4] ),
                             MAKEWORD( sid->IdentifierAuthority.Value[3],
                                       sid->IdentifierAuthority.Value[2] )));
    for (i = 0; i < sid->SubAuthorityCount; i++)
        p += swprintf( p, ARRAY_SIZE(buffer) - (p - buffer), L"-%u", sid->SubAuthority[i] );

    len = (p + 1 - buffer) * sizeof(WCHAR);

    String->Length = len - sizeof(WCHAR);
    if (AllocateString)
    {
        String->MaximumLength = len;
        if (!(String->Buffer = RtlAllocateHeap( GetProcessHeap(), 0, len )))
            return STATUS_NO_MEMORY;
    }
    else if (len > String->MaximumLength) return STATUS_BUFFER_OVERFLOW;

    memcpy( String->Buffer, buffer, len );
    return STATUS_SUCCESS;
}

/******************************************************************************
 * RtlQueryInformationAcl (NTDLL.@)
 */
NTSTATUS WINAPI RtlQueryInformationAcl(
    PACL pAcl,
    LPVOID pAclInformation,
    DWORD nAclInformationLength,
    ACL_INFORMATION_CLASS dwAclInformationClass)
{
    NTSTATUS status = STATUS_SUCCESS;

    TRACE("pAcl=%p pAclInfo=%p len=%ld, class=%d\n",
        pAcl, pAclInformation, nAclInformationLength, dwAclInformationClass);

    switch (dwAclInformationClass)
    {
        case AclRevisionInformation:
        {
            PACL_REVISION_INFORMATION paclrev = pAclInformation;

            if (nAclInformationLength < sizeof(ACL_REVISION_INFORMATION))
                status = STATUS_INVALID_PARAMETER;
            else
                paclrev->AclRevision = pAcl->AclRevision;

            break;
        }

        case AclSizeInformation:
        {
            PACL_SIZE_INFORMATION paclsize = pAclInformation;

            if (nAclInformationLength < sizeof(ACL_SIZE_INFORMATION))
                status = STATUS_INVALID_PARAMETER;
            else
            {
                paclsize->AceCount = pAcl->AceCount;
                paclsize->AclBytesInUse = acl_bytesInUse(pAcl);
		if (pAcl->AclSize < paclsize->AclBytesInUse)
                {
                    WARN("Acl uses %d bytes, but only has %ld allocated!  Returning smaller of the two values.\n", pAcl->AclSize, paclsize->AclBytesInUse);
                    paclsize->AclBytesFree = 0;
                    paclsize->AclBytesInUse = pAcl->AclSize;
                }
                else
                    paclsize->AclBytesFree = pAcl->AclSize - paclsize->AclBytesInUse;
            }

            break;
        }

        default:
            WARN("Unknown AclInformationClass value: %d\n", dwAclInformationClass);
            status = STATUS_INVALID_PARAMETER;
    }

    return status;
}

struct security_ace
{
    ACE_HEADER header;
    ACCESS_MASK mask;
};

struct inherited_security_ace
{
    struct rb_entry entry, effective_entry;
    struct security_ace *ace;
};

struct security_acl_builder
{
    struct rb_tree tree, effective_tree;
    struct inherited_security_ace *entries;
    struct security_ace *scratch;
    ACL *acl;
    SIZE_T capacity, used;
    BOOL deduplicate;
};

static const struct security_ace *next_security_ace( const struct security_ace *ace )
{
    return (const struct security_ace *)((const BYTE *)ace + ace->header.AceSize);
}

static NTSTATUS validate_conversion_acl( const ACL *acl )
{
    const ACE_HEADER *ace;
    const SID *sid;
    SIZE_T remaining;
    unsigned int i;

    if (!acl) return STATUS_SUCCESS;
    if (acl->AclSize < sizeof(*acl) || acl->AclRevision < MIN_ACL_REVISION ||
        acl->AclRevision > MAX_ACL_REVISION) return STATUS_INVALID_ACL;
    remaining = acl->AclSize - sizeof(*acl);
    for (i = 0, ace = (const ACE_HEADER *)(acl + 1); i < acl->AceCount; i++)
    {
        if (remaining < sizeof(*ace) || ace->AceSize < sizeof(*ace) ||
            ace->AceSize > remaining || ace->AceSize % sizeof(DWORD)) return STATUS_INVALID_ACL;
        switch (ace->AceType)
        {
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_DENIED_ACE_TYPE:
        case SYSTEM_AUDIT_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
            if (ace->AceSize < sizeof(struct security_ace) + offsetof(SID, SubAuthority))
                return STATUS_INVALID_ACL;
            sid = (const SID *)((const struct security_ace *)ace + 1);
            if (sid->Revision != SID_REVISION || sid->SubAuthorityCount > SID_MAX_SUB_AUTHORITIES ||
                RtlLengthSid( (SID *)sid ) > ace->AceSize - sizeof(struct security_ace)) return STATUS_INVALID_ACL;
            break;
        }
        remaining -= ace->AceSize;
        ace = (const ACE_HEADER *)((const BYTE *)ace + ace->AceSize);
    }
    return STATUS_SUCCESS;
}

static int compare_inherited_security_ace( const void *key, const struct rb_entry *entry )
{
    const struct security_ace *a = key;
    const struct security_ace *b = RB_ENTRY_VALUE( entry, const struct inherited_security_ace, entry )->ace;

    if (a->header.AceSize != b->header.AceSize) return a->header.AceSize < b->header.AceSize ? -1 : 1;
    return memcmp( a, b, a->header.AceSize );
}

static int compare_effective_security_ace( const void *key, const struct rb_entry *entry )
{
    const struct security_ace *a = key;
    const struct security_ace *b = RB_ENTRY_VALUE( entry, const struct inherited_security_ace, effective_entry )->ace;
    unsigned int inheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE | INHERIT_ONLY_ACE;

    if (a->header.AceSize != b->header.AceSize) return a->header.AceSize < b->header.AceSize ? -1 : 1;
    if (a->header.AceType != b->header.AceType) return a->header.AceType < b->header.AceType ? -1 : 1;
    if ((a->header.AceFlags & ~inheritance) != (b->header.AceFlags & ~inheritance))
        return (a->header.AceFlags & ~inheritance) < (b->header.AceFlags & ~inheritance) ? -1 : 1;
    return memcmp( &a->mask, &b->mask, a->header.AceSize - offsetof(struct security_ace, mask) );
}

static NTSTATUS append_inherited_security_ace( struct security_acl_builder *builder,
                                              const struct security_ace *source, BYTE flags,
                                              ACCESS_MASK mask, const SID *sid )
{
    const SID *original = (const SID *)(source + 1);
    SIZE_T original_size = RtlLengthSid( (SID *)original ), sid_size = RtlLengthSid( (SID *)sid );
    SIZE_T tail_size = source->header.AceSize - sizeof(*source) - original_size;
    SIZE_T size = sizeof(*source) + sid_size + tail_size;
    struct inherited_security_ace *entry;
    struct rb_entry *found;
    struct security_ace *ace = builder->scratch;
    BOOL deduplicate = builder->deduplicate && source->header.AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE;
    BYTE inheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;

    if (size > MAXWORD) return STATUS_INVALID_ACL;
    *ace = *source;
    ace->header.AceSize = size;
    ace->header.AceFlags = flags;
    ace->mask = mask;
    memcpy( ace + 1, sid, sid_size );
    memcpy( (BYTE *)(ace + 1) + sid_size, (const BYTE *)(source + 1) + original_size, tail_size );
    if (deduplicate && rb_get( &builder->tree, ace )) return STATUS_SUCCESS;
    if (deduplicate && !(flags & INHERIT_ONLY_ACE) && (found = rb_get( &builder->effective_tree, ace )))
    {
        entry = RB_ENTRY_VALUE( found, struct inherited_security_ace, effective_entry );
        if ((entry->ace->header.AceFlags & flags & inheritance) == (flags & inheritance)) return STATUS_SUCCESS;
        ace->header.AceFlags |= INHERIT_ONLY_ACE;
    }
    if (deduplicate && rb_get( &builder->tree, ace )) return STATUS_SUCCESS;
    if (size > builder->capacity - builder->used) return STATUS_INVALID_ACL;
    memcpy( (BYTE *)builder->acl + builder->used, ace, size );
    if (deduplicate)
    {
        entry = &builder->entries[builder->acl->AceCount];
        entry->ace = (struct security_ace *)((BYTE *)builder->acl + builder->used);
        rb_put( &builder->tree, entry->ace, &entry->entry );
        if (!(ace->header.AceFlags & INHERIT_ONLY_ACE))
            rb_put( &builder->effective_tree, entry->ace, &entry->effective_entry );
    }
    builder->used += size;
    builder->acl->AceCount++;
    return STATUS_SUCCESS;
}

static BOOL select_security_ace( const struct security_ace *ace, BOOL is_dir, BOOL inherited,
                                 BOOL automatic, BOOL protect )
{
    BYTE flags = ace->header.AceFlags;

    if (inherited)
    {
        if (!(flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE))) return FALSE;
        if (!is_dir && !(flags & OBJECT_INHERIT_ACE)) return FALSE;
        if (is_dir && !(flags & CONTAINER_INHERIT_ACE) && (flags & NO_PROPAGATE_INHERIT_ACE)) return FALSE;
    }
    else if (automatic)
    {
        if (!protect && (flags & INHERITED_ACE)) return FALSE;
        if (!is_dir && (flags & INHERIT_ONLY_ACE)) return FALSE;
    }
    return TRUE;
}

static NTSTATUS map_security_acl( const ACL *source, BOOL is_dir, BOOL inherited, BOOL automatic,
                                 BOOL protect, const SID *owner, const SID *group,
                                 GENERIC_MAPPING *mapping, ACL **result )
{
    static const SID_IDENTIFIER_AUTHORITY creator = { SECURITY_CREATOR_SID_AUTHORITY };
    struct security_acl_builder builder;
    const struct security_ace *ace;
    const SID *sid, *mapped_sid;
    SIZE_T entries_size, entry_count = 0, scratch_size = sizeof(*ace) + SECURITY_MAX_SID_SIZE;
    SIZE_T capacity = sizeof(ACL), size;
    ACCESS_MASK mask;
    NTSTATUS status = STATUS_SUCCESS;
    unsigned int i;
    BYTE flags;
    void *workspace;

    *result = NULL;
    if (!source) return STATUS_SUCCESS;
    for (i = 0, ace = (const struct security_ace *)(source + 1); i < source->AceCount; i++, ace = next_security_ace( ace ))
    {
        if (!select_security_ace( ace, is_dir, inherited, automatic, protect )) continue;
        if (ace->header.AceType > SYSTEM_AUDIT_ACE_TYPE &&
            ace->header.AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE) return STATUS_NOT_IMPLEMENTED;
        size = ace->header.AceSize - RtlLengthSid( (SID *)(ace + 1) ) + SECURITY_MAX_SID_SIZE;
        scratch_size = max( scratch_size, size );
        capacity += 2 * size;
        entry_count += 2;
    }
    if (!entry_count && inherited) return STATUS_SUCCESS;
    if (!inherited && !automatic)
    {
        struct security_ace *copy;

        size = acl_bytesInUse( (ACL *)source );
        if (!(*result = RtlAllocateHeap( GetProcessHeap(), 0, size ))) return STATUS_NO_MEMORY;
        memcpy( *result, source, size );
        (*result)->AclSize = size;
        for (i = 0, copy = (struct security_ace *)(*result + 1); i < (*result)->AceCount; i++,
             copy = (struct security_ace *)next_security_ace( copy ))
            if (!(copy->header.AceFlags & INHERIT_ONLY_ACE)) RtlMapGenericMask( &copy->mask, mapping );
        return STATUS_SUCCESS;
    }
    capacity = min( capacity, MAXWORD );
    scratch_size = (scratch_size + sizeof(DWORD) - 1) & ~(sizeof(DWORD) - 1);
    entries_size = inherited && automatic ? entry_count * sizeof(*builder.entries) : 0;
    if (!(workspace = RtlAllocateHeap( GetProcessHeap(), 0, entries_size + scratch_size + capacity )))
        return STATUS_NO_MEMORY;
    builder.entries = workspace;
    builder.scratch = (struct security_ace *)((BYTE *)workspace + entries_size);
    builder.acl = (ACL *)((BYTE *)builder.scratch + scratch_size);
    builder.capacity = capacity;
    builder.used = sizeof(ACL);
    builder.deduplicate = inherited && automatic;
    memset( builder.acl, 0, sizeof(*builder.acl) );
    builder.acl->AclRevision = source->AclRevision;
    rb_init( &builder.tree, compare_inherited_security_ace );
    rb_init( &builder.effective_tree, compare_effective_security_ace );

    for (i = 0, ace = (const struct security_ace *)(source + 1); i < source->AceCount; i++, ace = next_security_ace( ace ))
    {
        if (!select_security_ace( ace, is_dir, inherited, automatic, protect )) continue;
        flags = ace->header.AceFlags;
        sid = mapped_sid = (const SID *)(ace + 1);
        flags &= ~INHERITED_ACE;
        if (inherited && automatic) flags |= INHERITED_ACE;
        if ((inherited && is_dir && !(flags & CONTAINER_INHERIT_ACE)) ||
            (!inherited && (flags & INHERIT_ONLY_ACE)))
        {
            status = append_inherited_security_ace( &builder, ace, flags | INHERIT_ONLY_ACE, ace->mask, sid );
            if (status) break;
            continue;
        }
        flags &= ~INHERIT_ONLY_ACE;
        if (!is_dir || (flags & NO_PROPAGATE_INHERIT_ACE))
            flags &= ~(OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE);
        if (sid->SubAuthorityCount == 1 && !memcmp( &sid->IdentifierAuthority, &creator, sizeof(creator) ))
        {
            switch (sid->SubAuthority[0])
            {
            case SECURITY_CREATOR_OWNER_RID: mapped_sid = owner; break;
            case SECURITY_CREATOR_GROUP_RID: mapped_sid = group; break;
            case SECURITY_CREATOR_OWNER_SERVER_RID:
            case SECURITY_CREATOR_GROUP_SERVER_RID: status = STATUS_NOT_IMPLEMENTED; break;
            }
            if (status) break;
            if (!mapped_sid) { status = STATUS_INVALID_SID; break; }
        }
        mask = ace->mask;
        RtlMapGenericMask( &mask, mapping );
        if ((flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) && (mask != ace->mask || mapped_sid != sid))
        {
            status = append_inherited_security_ace( &builder, ace,
                    flags & ~(OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE), mask, mapped_sid );
            if (status) break;
            status = append_inherited_security_ace( &builder, ace, flags | INHERIT_ONLY_ACE, ace->mask, sid );
        }
        else status = append_inherited_security_ace( &builder, ace, flags, mask, mapped_sid );
        if (status) break;
    }
    if (!status)
    {
        builder.acl->AclSize = builder.used;
        if ((*result = RtlAllocateHeap( GetProcessHeap(), 0, builder.used ))) memcpy( *result, builder.acl, builder.used );
        else status = STATUS_NO_MEMORY;
    }
    RtlFreeHeap( GetProcessHeap(), 0, workspace );
    return status;
}

static NTSTATUS inherit_security_acl( const ACL *parent, BOOL is_dir, const SID *owner, const SID *group,
                                     GENERIC_MAPPING *mapping, ACL **result )
{
    return map_security_acl( parent, is_dir, TRUE, TRUE, FALSE, owner, group, mapping, result );
}

static NTSTATUS query_security_token( HANDLE token, TOKEN_INFORMATION_CLASS class, void **result )
{
    ULONG size = 0, needed;
    NTSTATUS status;
    void *buffer;

    *result = NULL;
    status = NtQueryInformationToken( token, class, NULL, 0, &size );
    if (status != STATUS_BUFFER_TOO_SMALL) return status;
    for (;;)
    {
        if (!(buffer = RtlAllocateHeap( GetProcessHeap(), 0, size ))) return STATUS_NO_MEMORY;
        status = NtQueryInformationToken( token, class, buffer, size, &needed );
        if (!status) { *result = buffer; return STATUS_SUCCESS; }
        RtlFreeHeap( GetProcessHeap(), 0, buffer );
        if (status != STATUS_BUFFER_TOO_SMALL || needed <= size) return status;
        size = needed;
    }
}

static NTSTATUS check_security_privilege( HANDLE token, ULONG privilege, BOOLEAN *enabled )
{
    PRIVILEGE_SET privileges = { 1, PRIVILEGE_SET_ALL_NECESSARY, {{ {privilege, 0}, 0 }} };

    return NtPrivilegeCheck( token, &privileges, enabled );
}

static NTSTATUS check_security_owner( HANDLE token, const SID *user, const SID *owner )
{
    TOKEN_GROUPS *groups;
    NTSTATUS status;
    BOOLEAN restore;
    unsigned int i;

    if (RtlEqualSid( (SID *)user, (SID *)owner )) return STATUS_SUCCESS;
    if ((status = check_security_privilege( token, SE_RESTORE_PRIVILEGE, &restore ))) return status;
    if (restore) return STATUS_SUCCESS;
    if ((status = query_security_token( token, TokenGroups, (void **)&groups ))) return status;
    status = STATUS_INVALID_OWNER;
    for (i = 0; i < groups->GroupCount; i++)
    {
        if ((groups->Groups[i].Attributes & (SE_GROUP_OWNER | SE_GROUP_USE_FOR_DENY_ONLY)) != SE_GROUP_OWNER)
            continue;
        if (RtlEqualSid( groups->Groups[i].Sid, (SID *)owner )) { status = STATUS_SUCCESS; break; }
    }
    RtlFreeHeap( GetProcessHeap(), 0, groups );
    return status;
}

static NTSTATUS assign_security_acl( const ACL *parent, const ACL *creator, WORD creator_control,
                                    WORD present_bit, BOOL automatic, BOOL is_dir,
                                    const SID *owner, const SID *group, GENERIC_MAPPING *mapping,
                                    ACL **result, WORD *control )
{
    BOOL is_dacl = present_bit == SE_DACL_PRESENT, present = creator_control & present_bit;
    WORD protected_bit = is_dacl ? SE_DACL_PROTECTED : SE_SACL_PROTECTED;
    BOOL protect = creator_control & protected_bit, defaulted = creator_control & (present_bit << 1);
    ACL *inherited = NULL, *explicit = NULL, *combined;
    NTSTATUS status;
    SIZE_T size;

    *result = NULL;
    if (defaulted || (automatic ? !protect : !present))
    {
        status = map_security_acl( parent, is_dir, TRUE, automatic, FALSE, owner, group, mapping, &inherited );
        if (status) return status;
    }
    /* A default ACL is a fallback even if its descriptor also protects it. */
    if (defaulted && inherited)
    {
        *control &= ~protected_bit;
        *control |= present_bit;
        *result = inherited;
        return STATUS_SUCCESS;
    }
    if (automatic && is_dacl && present && !creator && !protect)
    {
        status = STATUS_INVALID_ACL;
        goto done;
    }
    if (present && creator)
    {
        status = map_security_acl( creator, is_dir, FALSE, automatic, protect, owner, group, mapping, &explicit );
        if (status) goto done;
        if (!is_dacl && automatic && !protect && creator->AceCount && !explicit->AceCount)
        {
            RtlFreeHeap( GetProcessHeap(), 0, explicit );
            explicit = NULL;
        }
    }
    else if (!is_dacl && automatic && protect)
    {
        if (!(explicit = RtlAllocateHeap( GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*explicit) )))
        {
            status = STATUS_NO_MEMORY;
            goto done;
        }
        explicit->AclRevision = ACL_REVISION;
        explicit->AclSize = sizeof(*explicit);
    }
    if (explicit && inherited)
    {
        size = explicit->AclSize + inherited->AclSize - sizeof(ACL);
        if (size > MAXWORD) { status = STATUS_INVALID_ACL; goto done; }
        if (!(combined = RtlAllocateHeap( GetProcessHeap(), 0, size ))) { status = STATUS_NO_MEMORY; goto done; }
        memcpy( combined, explicit, explicit->AclSize );
        memcpy( (BYTE *)combined + explicit->AclSize, inherited + 1, inherited->AclSize - sizeof(ACL) );
        combined->AclRevision = max( explicit->AclRevision, inherited->AclRevision );
        combined->AclSize = size;
        combined->AceCount += inherited->AceCount;
        *result = combined;
    }
    else if (explicit) { *result = explicit; explicit = NULL; }
    else { *result = inherited; inherited = NULL; }
    if (*result || (present && !creator && (is_dacl || protect))) *control |= present_bit;
    status = STATUS_SUCCESS;
done:
    RtlFreeHeap( GetProcessHeap(), 0, explicit );
    RtlFreeHeap( GetProcessHeap(), 0, inherited );
    return status;
}

/******************************************************************************
 *  RtlNewSecurityObjectEx              [NTDLL.@]
 */
NTSTATUS WINAPI RtlNewSecurityObjectEx( PSECURITY_DESCRIPTOR parent, PSECURITY_DESCRIPTOR creator,
        PSECURITY_DESCRIPTOR *result, GUID *type, BOOLEAN is_dir, ULONG flags,
        HANDLE token, PGENERIC_MAPPING mapping )
{
    struct { TOKEN_USER info; BYTE sid[SECURITY_MAX_SID_SIZE]; } token_user;
    struct { TOKEN_OWNER info; BYTE sid[SECURITY_MAX_SID_SIZE]; } token_owner;
    struct { TOKEN_PRIMARY_GROUP info; BYTE sid[SECURITY_MAX_SID_SIZE]; } token_group;
    SECURITY_DESCRIPTOR absolute, *input = creator;
    SECURITY_DESCRIPTOR_RELATIVE *relative = NULL;
    TOKEN_DEFAULT_DACL *default_dacl = NULL;
    ACL *parent_dacl = NULL, *parent_sacl = NULL, *creator_dacl = NULL, *creator_sacl = NULL;
    BOOLEAN present, defaulted, enabled;
    WORD creator_control = input ? input->Control : 0;
    BOOL owner_from_token = FALSE;
    ULONG size;
    NTSTATUS status;

    TRACE( "%p %p %p %p %u %#lx %p %p\n", parent, creator, result, type, is_dir, flags, token, mapping );
    if (!result) return STATUS_INVALID_PARAMETER;
    /* A supplied token is queried even when both security checks are bypassed.
     * Failure here leaves the caller's output unchanged. */
    if (token && (status = NtQueryInformationToken( token, TokenUser, &token_user, sizeof(token_user), &size )))
        return status;
    *result = NULL;
    if (!mapping) return STATUS_INVALID_PARAMETER;
    if ((input && input->Revision != SECURITY_DESCRIPTOR_REVISION) ||
        (parent && ((SECURITY_DESCRIPTOR *)parent)->Revision != SECURITY_DESCRIPTOR_REVISION))
        return STATUS_UNKNOWN_REVISION;
    if (flags & ~(SEF_DACL_AUTO_INHERIT | SEF_SACL_AUTO_INHERIT | SEF_DEFAULT_DESCRIPTOR_FOR_OBJECT |
                  SEF_AVOID_PRIVILEGE_CHECK | SEF_AVOID_OWNER_CHECK | SEF_DEFAULT_OWNER_FROM_PARENT |
                  SEF_DEFAULT_GROUP_FROM_PARENT | SEF_AVOID_OWNER_RESTRICTION))
    {
        FIXME( "unsupported security inheritance flags %#lx\n", flags );
        return STATUS_NOT_IMPLEMENTED;
    }
    RtlCreateSecurityDescriptor( &absolute, SECURITY_DESCRIPTOR_REVISION );
    absolute.Control = creator_control & (SE_DACL_PROTECTED | SE_SACL_PROTECTED | SE_RM_CONTROL_VALID);
    if (input && (creator_control & SE_RM_CONTROL_VALID)) absolute.Sbz1 = input->Sbz1;
    if (creator)
    {
        RtlGetOwnerSecurityDescriptor( creator, &absolute.Owner, &defaulted );
        RtlGetGroupSecurityDescriptor( creator, &absolute.Group, &defaulted );
        RtlGetDaclSecurityDescriptor( creator, &present, &creator_dacl, &defaulted );
        RtlGetSaclSecurityDescriptor( creator, &present, &creator_sacl, &defaulted );
    }
    if (!absolute.Owner)
    {
        if (flags & SEF_DEFAULT_OWNER_FROM_PARENT)
        {
            if (parent) RtlGetOwnerSecurityDescriptor( parent, &absolute.Owner, &defaulted );
            if (!absolute.Owner) return STATUS_INVALID_OWNER;
        }
        else
        {
            if (!token) return STATUS_NO_TOKEN;
            if ((status = NtQueryInformationToken( token, TokenOwner, &token_owner, sizeof(token_owner), &size )))
                return status;
            absolute.Owner = token_owner.info.Owner;
            owner_from_token = TRUE;
        }
    }
    if (!absolute.Group)
    {
        if (flags & SEF_DEFAULT_GROUP_FROM_PARENT)
        {
            if (parent) RtlGetGroupSecurityDescriptor( parent, &absolute.Group, &defaulted );
            if (!absolute.Group) return STATUS_INVALID_PRIMARY_GROUP;
        }
        else
        {
            if (!token) return STATUS_INVALID_PRIMARY_GROUP;
            if ((status = NtQueryInformationToken( token, TokenPrimaryGroup, &token_group, sizeof(token_group), &size )))
                return status;
            absolute.Group = token_group.info.PrimaryGroup;
        }
    }
    if (!RtlValidSid( absolute.Owner ) || !RtlValidSid( absolute.Group )) return STATUS_INVALID_SID;
    if (!(flags & SEF_AVOID_PRIVILEGE_CHECK) && (creator_control & (SE_SACL_PRESENT | SE_SACL_PROTECTED)))
    {
        if (!token) return STATUS_NO_TOKEN;
        if ((status = check_security_privilege( token, SE_SECURITY_PRIVILEGE, &enabled ))) return status;
        if (!enabled) return STATUS_PRIVILEGE_NOT_HELD;
    }
    if (!(flags & SEF_AVOID_OWNER_CHECK))
    {
        if (!token) return STATUS_NO_TOKEN;
        if (!owner_from_token && (status = check_security_owner( token, token_user.info.User.Sid, absolute.Owner )))
            return status;
    }
    if (parent)
    {
        RtlGetDaclSecurityDescriptor( parent, &present, &parent_dacl, &defaulted );
        RtlGetSaclSecurityDescriptor( parent, &present, &parent_sacl, &defaulted );
    }
    if ((status = validate_conversion_acl( creator_dacl )) || (status = validate_conversion_acl( creator_sacl )) ||
        (status = validate_conversion_acl( parent_dacl )) || (status = validate_conversion_acl( parent_sacl ))) return status;
    status = assign_security_acl( parent_dacl, creator_dacl, creator_control, SE_DACL_PRESENT,
            flags & SEF_DACL_AUTO_INHERIT, is_dir, absolute.Owner, absolute.Group, mapping, &absolute.Dacl, &absolute.Control );
    if (status) goto done;
    status = assign_security_acl( parent_sacl, creator_sacl, creator_control, SE_SACL_PRESENT,
            flags & SEF_SACL_AUTO_INHERIT, is_dir, absolute.Owner, absolute.Group, mapping, &absolute.Sacl, &absolute.Control );
    if (status) goto done;
    if (!(absolute.Control & SE_DACL_PRESENT) && token)
    {
        if ((status = query_security_token( token, TokenDefaultDacl, (void **)&default_dacl ))) goto done;
        if ((status = validate_conversion_acl( default_dacl->DefaultDacl ))) goto done;
        status = map_security_acl( default_dacl->DefaultDacl, is_dir, FALSE, FALSE, FALSE,
                absolute.Owner, absolute.Group, mapping, &absolute.Dacl );
        if (status) goto done;
        if (absolute.Dacl) absolute.Control |= SE_DACL_PRESENT;
    }
    if (flags & SEF_DACL_AUTO_INHERIT)
    {
        absolute.Control |= SE_DACL_AUTO_INHERITED;
        if (!(absolute.Control & SE_DACL_PRESENT)) absolute.Control |= SE_DACL_PROTECTED;
    }
    if (flags & SEF_SACL_AUTO_INHERIT) absolute.Control |= SE_SACL_AUTO_INHERITED;
    size = 0;
    if ((status = RtlMakeSelfRelativeSD( &absolute, NULL, &size )) != STATUS_BUFFER_TOO_SMALL) goto done;
    if (!(relative = RtlAllocateHeap( GetProcessHeap(), 0, size ))) { status = STATUS_NO_MEMORY; goto done; }
    if (!(status = RtlMakeSelfRelativeSD( &absolute, relative, &size )))
    {
        *result = relative;
        relative = NULL;
    }
done:
    RtlFreeHeap( GetProcessHeap(), 0, relative );
    RtlFreeHeap( GetProcessHeap(), 0, absolute.Dacl );
    RtlFreeHeap( GetProcessHeap(), 0, absolute.Sacl );
    RtlFreeHeap( GetProcessHeap(), 0, default_dacl );
    return status;
}

struct conversion_ace
{
    const struct security_ace *ace;
    ACCESS_MASK mask;
    unsigned int index, group;
};

struct conversion_group
{
    const struct security_ace *ace;
    ACCESS_MASK available, inherited;
    BOOL matched;
};

/* Masks are accumulated separately: one ACE can be equivalent to several
 * entries. The index never determines the order of the returned ACL. */
static int compare_conversion_key( const struct security_ace *a, const struct security_ace *b )
{
    BYTE a_flags = a->header.AceFlags & ~INHERITED_ACE, b_flags = b->header.AceFlags & ~INHERITED_ACE;

    if (a->header.AceType != b->header.AceType) return a->header.AceType < b->header.AceType ? -1 : 1;
    if (a_flags != b_flags) return a_flags < b_flags ? -1 : 1;
    if (a->header.AceSize != b->header.AceSize) return a->header.AceSize < b->header.AceSize ? -1 : 1;
    return memcmp( a + 1, b + 1, a->header.AceSize - sizeof(*a) );
}

static int __cdecl compare_conversion_ace( const void *a, const void *b )
{
    return compare_conversion_key( ((const struct conversion_ace *)a)->ace, ((const struct conversion_ace *)b)->ace );
}

static int __cdecl compare_conversion_group( const void *key, const void *entry )
{
    return compare_conversion_key( key, ((const struct conversion_group *)entry)->ace );
}

static int __cdecl compare_conversion_index( const void *a, const void *b )
{
    unsigned int left = ((const struct conversion_ace *)a)->index, right = ((const struct conversion_ace *)b)->index;
    return left < right ? -1 : left > right;
}

static NTSTATUS convert_security_acl( const ACL *parent, const ACL *current, BOOL is_dir,
                                     const SID *owner, const SID *group, GENERIC_MAPPING *mapping,
                                     ACL **result, BOOL *protect )
{
    struct conversion_ace *entries = NULL;
    struct conversion_group *groups = NULL, *matched;
    const struct security_ace *ace;
    struct security_ace *out;
    ACL *inherited = NULL, *converted;
    unsigned int i, group_count = 0, types_after = 0;
    SIZE_T size;
    ACCESS_MASK residual;
    BOOL found;
    NTSTATUS status = STATUS_SUCCESS;

    *result = NULL;
    *protect = FALSE;
    if (!current || !current->AceCount || !parent || !parent->AceCount) goto protected;
    for (i = 0, ace = (const struct security_ace *)(current + 1); i < current->AceCount; i++, ace = next_security_ace( ace ))
    {
        if (ace->header.AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE) goto protected;
        if (ace->header.AceType > SYSTEM_AUDIT_ACE_TYPE) return STATUS_NOT_IMPLEMENTED;
    }
    for (i = 0, ace = (const struct security_ace *)(parent + 1); i < parent->AceCount; i++, ace = next_security_ace( ace ))
        if ((ace->header.AceFlags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) &&
            ace->header.AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE) goto protected;
    if ((status = inherit_security_acl( parent, is_dir, owner, group, mapping, &inherited ))) goto done;
    if (!inherited || !inherited->AceCount) goto protected;
    if (!(entries = RtlAllocateHeap( GetProcessHeap(), 0, current->AceCount * sizeof(*entries) )) ||
        !(groups = RtlAllocateHeap( GetProcessHeap(), HEAP_ZERO_MEMORY, current->AceCount * sizeof(*groups) )))
    {
        status = STATUS_NO_MEMORY;
        goto done;
    }
    for (i = 0, ace = (const struct security_ace *)(current + 1); i < current->AceCount; i++, ace = next_security_ace( ace ))
    {
        entries[i].ace = ace;
        entries[i].mask = ace->mask;
        entries[i].index = i;
        if (!(ace->header.AceFlags & INHERIT_ONLY_ACE)) RtlMapGenericMask( &entries[i].mask, mapping );
    }
    qsort( entries, current->AceCount, sizeof(*entries), compare_conversion_ace );
    for (i = 0; i < current->AceCount; i++)
    {
        if (!group_count || compare_conversion_key( groups[group_count - 1].ace, entries[i].ace ))
            groups[group_count++].ace = entries[i].ace;
        entries[i].group = group_count - 1;
        groups[group_count - 1].available |= entries[i].mask;
    }
    for (i = 0, ace = (const struct security_ace *)(inherited + 1); i < inherited->AceCount; i++, ace = next_security_ace( ace ))
    {
        matched = bsearch( ace, groups, group_count, sizeof(*groups), compare_conversion_group );
        if (!ace->mask || !matched || (ace->mask & ~matched->available)) goto protected;
        matched->inherited |= ace->mask;
        matched->matched = TRUE;
    }
    qsort( entries, current->AceCount, sizeof(*entries), compare_conversion_index );
    /* Inherited entries follow the parent order. Extracting them must not move
     * an allow past an explicit deny, or vice versa. */
    for (i = current->AceCount; i; i--)
    {
        const struct conversion_ace *entry = &entries[i - 1];
        unsigned int type = entry->ace->header.AceType;

        matched = &groups[entry->group];
        found = matched->matched && (!entry->mask || (entry->mask & matched->inherited));
        if (found && (types_after & ~(1u << type))) goto protected;
        if (!found || (entry->mask & ~matched->inherited)) types_after |= 1u << type;
    }
    size = inherited->AclSize;
    for (i = 0; i < current->AceCount; i++)
    {
        matched = &groups[entries[i].group];
        if ((entries[i].mask & ~matched->inherited) || (!entries[i].mask && !matched->matched))
            size += entries[i].ace->header.AceSize;
    }
    if (size > MAXWORD) { status = STATUS_INVALID_ACL; goto done; }
    if (!(converted = RtlAllocateHeap( GetProcessHeap(), 0, size ))) { status = STATUS_NO_MEMORY; goto done; }
    memset( converted, 0, sizeof(*converted) );
    converted->AclRevision = max( current->AclRevision, inherited->AclRevision );
    converted->AclSize = size;
    out = (struct security_ace *)(converted + 1);
    for (i = 0; i < current->AceCount; i++)
    {
        matched = &groups[entries[i].group];
        residual = entries[i].mask & ~matched->inherited;
        if (!residual && (entries[i].mask || matched->matched)) continue;
        memcpy( out, entries[i].ace, entries[i].ace->header.AceSize );
        out->header.AceFlags &= ~INHERITED_ACE;
        out->mask = residual;
        out = (struct security_ace *)next_security_ace( out );
        converted->AceCount++;
    }
    memcpy( out, inherited + 1, inherited->AclSize - sizeof(*inherited) );
    converted->AceCount += inherited->AceCount;
    *result = converted;
    goto done;
protected:
    *protect = TRUE;
done:
    RtlFreeHeap( GetProcessHeap(), 0, groups );
    RtlFreeHeap( GetProcessHeap(), 0, entries );
    RtlFreeHeap( GetProcessHeap(), 0, inherited );
    return status;
}

NTSTATUS WINAPI RtlConvertToAutoInheritSecurityObject( PSECURITY_DESCRIPTOR parent,
        PSECURITY_DESCRIPTOR current, PSECURITY_DESCRIPTOR *result, GUID *type,
        BOOL is_dir, PGENERIC_MAPPING mapping )
{
    SECURITY_DESCRIPTOR absolute;
    ACL *parent_dacl = NULL, *parent_sacl = NULL, *dacl = NULL, *sacl = NULL;
    SECURITY_DESCRIPTOR *input = current;
    SECURITY_DESCRIPTOR_RELATIVE *relative = NULL;
    BOOLEAN present, defaulted;
    BOOL protect;
    ULONG size = 0;
    NTSTATUS status;

    TRACE( "%p %p %p %p %d %p\n", parent, current, result, type, is_dir, mapping );
    if (!result) return STATUS_INVALID_PARAMETER;
    *result = NULL;
    if (!current || !mapping) return STATUS_INVALID_PARAMETER;
    if (input->Revision != SECURITY_DESCRIPTOR_REVISION ||
        (parent && ((SECURITY_DESCRIPTOR *)parent)->Revision != SECURITY_DESCRIPTOR_REVISION))
        return STATUS_UNKNOWN_REVISION;
    RtlCreateSecurityDescriptor( &absolute, SECURITY_DESCRIPTOR_REVISION );
    absolute.Sbz1 = input->Sbz1;
    absolute.Control = input->Control & ~(SE_SELF_RELATIVE | SE_DACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERIT_REQ |
                                         SE_DACL_DEFAULTED | SE_SACL_DEFAULTED);
    RtlGetOwnerSecurityDescriptor( current, &absolute.Owner, &defaulted );
    RtlGetGroupSecurityDescriptor( current, &absolute.Group, &defaulted );
    if (!absolute.Owner) return STATUS_INVALID_SECURITY_DESCR;
    if ((absolute.Owner && !RtlValidSid( absolute.Owner )) || (absolute.Group && !RtlValidSid( absolute.Group )))
        return STATUS_INVALID_SID;
    RtlGetDaclSecurityDescriptor( current, &present, &absolute.Dacl, &defaulted );
    RtlGetSaclSecurityDescriptor( current, &present, &absolute.Sacl, &defaulted );
    if (parent)
    {
        RtlGetDaclSecurityDescriptor( parent, &present, &parent_dacl, &defaulted );
        RtlGetSaclSecurityDescriptor( parent, &present, &parent_sacl, &defaulted );
    }
    if ((status = validate_conversion_acl( absolute.Dacl )) || (status = validate_conversion_acl( absolute.Sacl )) ||
        (status = validate_conversion_acl( parent_dacl )) || (status = validate_conversion_acl( parent_sacl ))) return status;
    if (parent && !(absolute.Control & (SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED)))
    {
        status = convert_security_acl( parent_dacl, absolute.Dacl, is_dir, absolute.Owner, absolute.Group, mapping, &dacl, &protect );
        if (status) goto done;
        if (protect) absolute.Control |= SE_DACL_PROTECTED;
        if (dacl) absolute.Dacl = dacl;
    }
    if (parent && (parent_sacl || absolute.Sacl) &&
        !(absolute.Control & (SE_SACL_AUTO_INHERITED | SE_SACL_PROTECTED)))
    {
        status = convert_security_acl( parent_sacl, absolute.Sacl, is_dir, absolute.Owner, absolute.Group, mapping, &sacl, &protect );
        if (status) goto done;
        if (protect) absolute.Control |= SE_SACL_PROTECTED;
        if (sacl) absolute.Sacl = sacl;
    }
    absolute.Control |= SE_DACL_AUTO_INHERITED | SE_SACL_AUTO_INHERITED;
    if ((status = RtlMakeSelfRelativeSD( &absolute, NULL, &size )) != STATUS_BUFFER_TOO_SMALL) goto done;
    if (!(relative = RtlAllocateHeap( GetProcessHeap(), 0, size ))) { status = STATUS_NO_MEMORY; goto done; }
    if (!(status = RtlMakeSelfRelativeSD( &absolute, relative, &size )))
    {
        *result = relative;
        relative = NULL;
    }
done:
    RtlFreeHeap( GetProcessHeap(), 0, relative );
    RtlFreeHeap( GetProcessHeap(), 0, dacl );
    RtlFreeHeap( GetProcessHeap(), 0, sacl );
    return status;
}

/******************************************************************************
 * RtlDefaultNpAcl (NTDLL.@)
 */
NTSTATUS WINAPI RtlDefaultNpAcl(PACL *pAcl)
{
    FIXME("%p - stub\n", pAcl);

    *pAcl = NULL;
    return STATUS_SUCCESS;
}

/******************************************************************************
 * RtlCreateServiceSid [NTDLL.@]
 */
NTSTATUS WINAPI RtlCreateServiceSid( PUNICODE_STRING name, PSID pSid, LPDWORD len )
{
    static const SID_IDENTIFIER_AUTHORITY nt_authority = { SECURITY_NT_AUTHORITY };
    DWORD sid_length;
    NTSTATUS status;
    UNICODE_STRING name_upper;
    SID *sid = (SID *)pSid;
    ULONG count = 1 + SYMCRYPT_SHA1_RESULT_SIZE / sizeof(sid->SubAuthority[0]);

    if (name == NULL || len == NULL) return STATUS_INVALID_PARAMETER;

    sid_length = RtlLengthRequiredSid( count );
    if (*len < sid_length)
    {
        *len = sid_length;
        return STATUS_BUFFER_TOO_SMALL;
    }

    sid->Revision = SID_REVISION;
    sid->IdentifierAuthority = nt_authority;
    sid->SubAuthorityCount = count;
    sid->SubAuthority[0] = SECURITY_SERVICE_ID_BASE_RID;
    *len = sid_length;

    if ((status = RtlUpcaseUnicodeString( &name_upper, name, TRUE ))) return status;

    SymCryptSha1( (BYTE *)name_upper.Buffer, name_upper.Length, (BYTE *)(sid->SubAuthority + 1) );
    RtlFreeUnicodeString( &name_upper );
    return STATUS_SUCCESS;
}

/******************************************************************************
 * RtlDeriveCapabilitySidsFromName (NTDLL.@)
 */
NTSTATUS WINAPI RtlDeriveCapabilitySidsFromName( UNICODE_STRING *cap_name, PSID cap_group_sid, PSID cap_sid )
{
    static const SID_IDENTIFIER_AUTHORITY app_authority = { SECURITY_APP_PACKAGE_AUTHORITY };
    static const SID_IDENTIFIER_AUTHORITY nt_authority = { SECURITY_NT_AUTHORITY };
    UNICODE_STRING cap_upcase;
    NTSTATUS status;
    ULONG hash[8];
    SID *sid;

    TRACE( "cap_name %s, cap_group_sid %p, cap_sid %p.\n", debugstr_us(cap_name), cap_group_sid, cap_sid );

    if ((status = RtlUpcaseUnicodeString( &cap_upcase, cap_name, TRUE ))) return status;
    SymCryptSha256( (BYTE *)cap_upcase.Buffer, cap_upcase.Length, (BYTE *)hash );
    RtlFreeUnicodeString( &cap_upcase );

    sid = cap_sid;
    sid->Revision = SID_REVISION;
    sid->IdentifierAuthority = app_authority;
    sid->SubAuthorityCount = 2 + ARRAY_SIZE(hash);
    sid->SubAuthority[0] = SECURITY_BATCH_RID;
    sid->SubAuthority[1] = SECURITY_CAPABILITY_APP_RID;
    memcpy( sid->SubAuthority + 2, hash, sizeof(hash) );

    sid = cap_group_sid;
    sid->Revision = SID_REVISION;
    sid->IdentifierAuthority = nt_authority;
    sid->SubAuthorityCount = 1 + ARRAY_SIZE(hash);
    sid->SubAuthority[0] = SECURITY_BUILTIN_DOMAIN_RID;
    memcpy( sid->SubAuthority + 1, hash, sizeof(hash) );

    return STATUS_SUCCESS;
}
