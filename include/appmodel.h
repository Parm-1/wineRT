/*
 * Copyright (C) 2017 Alistair Leslie-Hughes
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
#ifndef _APPMODEL_H_
#define _APPMODEL_H_

/* Application User Model ID (space included for NULL terminator) */
#define APPLICATION_USER_MODEL_ID_MIN_LENGTH 21
#define APPLICATION_USER_MODEL_ID_MAX_LENGTH 130

/* Package architecture (no space for NULL terminator) */
#define PACKAGE_ARCHITECTURE_MIN_LENGTH 3
#define PACKAGE_ARCHITECTURE_MAX_LENGTH 7

/* Package family name (no space for NULL terminator) */
#define PACKAGE_FAMILY_NAME_MIN_LENGTH 17
#define PACKAGE_FAMILY_NAME_MAX_LENGTH 64

/* Package full name (no space for NULL terminator) */
#define PACKAGE_FULL_NAME_MIN_LENGTH 30
#define PACKAGE_FULL_NAME_MAX_LENGTH 127

/* Package name (no space for NULL terminator) */
#define PACKAGE_NAME_MIN_LENGTH 3
#define PACKAGE_NAME_MAX_LENGTH 50

/* Package publisher ID (no space for NULL terminator) */
#define PACKAGE_PUBLISHERID_MIN_LENGTH 13
#define PACKAGE_PUBLISHERID_MAX_LENGTH 13

/* Package publisher (no space for NULL terminator) */
#define PACKAGE_PUBLISHER_MIN_LENGTH 4
#define PACKAGE_PUBLISHER_MAX_LENGTH 8192

/* Package relative application ID (space included for NULL terminator) */
#define PACKAGE_RELATIVE_APPLICATION_ID_MIN_LENGTH 2
#define PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH 65

/* Package resource ID (no space for NULL terminator) */
#define PACKAGE_RESOURCEID_MIN_LENGTH 0
#define PACKAGE_RESOURCEID_MAX_LENGTH 30

/* Package version (no space for NULL terminator) */
#define PACKAGE_VERSION_MIN_LENGTH 7
#define PACKAGE_VERSION_MAX_LENGTH 23

#define PACKAGE_INFORMATION_BASIC 0x00000000
#define PACKAGE_INFORMATION_FULL  0x00000100

#define PACKAGE_PROPERTY_FRAMEWORK        0x00000001
#define PACKAGE_PROPERTY_RESOURCE         0x00000002
#define PACKAGE_PROPERTY_BUNDLE           0x00000004
#define PACKAGE_PROPERTY_OPTIONAL         0x00000008
#define PACKAGE_PROPERTY_DEVELOPMENT_MODE 0x00010000
#define PACKAGE_PROPERTY_STATIC           0x00080000
#define PACKAGE_PROPERTY_DYNAMIC          0x00100000

#define PACKAGE_FILTER_ALL_LOADED 0x00000000
#define PACKAGE_FILTER_HEAD       0x00000010
#define PACKAGE_FILTER_DIRECT     0x00000020
#define PACKAGE_FILTER_RESOURCE   0x00000040
#define PACKAGE_FILTER_BUNDLE     0x00000080
#define PACKAGE_FILTER_OPTIONAL   0x00020000
#define PACKAGE_FILTER_STATIC     PACKAGE_PROPERTY_STATIC
#define PACKAGE_FILTER_DYNAMIC    PACKAGE_PROPERTY_DYNAMIC

#if defined(__cplusplus)
extern "C" {
#endif

typedef enum AppPolicyMediaFoundationCodecLoading
{
    AppPolicyMediaFoundationCodecLoading_All       = 0,
    AppPolicyMediaFoundationCodecLoading_InboxOnly = 1,
} AppPolicyMediaFoundationCodecLoading;

typedef enum AppPolicyProcessTerminationMethod
{
    AppPolicyProcessTerminationMethod_ExitProcess      = 0,
    AppPolicyProcessTerminationMethod_TerminateProcess = 1,
} AppPolicyProcessTerminationMethod;

typedef enum AppPolicyThreadInitializationType
{
    AppPolicyThreadInitializationType_None            = 0,
    AppPolicyThreadInitializationType_InitializeWinRT = 1,
} AppPolicyThreadInitializationType;

typedef enum AppPolicyShowDeveloperDiagnostic
{
    AppPolicyShowDeveloperDiagnostic_None   = 0,
    AppPolicyShowDeveloperDiagnostic_ShowUI = 1,
} AppPolicyShowDeveloperDiagnostic;

typedef enum AppPolicyWindowingModel
{
    AppPolicyWindowingModel_None           = 0,
    AppPolicyWindowingModel_Universal      = 1,
    AppPolicyWindowingModel_ClassicDesktop = 2,
    AppPolicyWindowingModel_ClassicPhone   = 3
} AppPolicyWindowingModel;

#include "pshpack4.h"
typedef struct PACKAGE_VERSION
{
    union
    {
        UINT64 Version;
        struct
        {
            USHORT Revision;
            USHORT Build;
            USHORT Minor;
            USHORT Major;
        }
        DUMMYSTRUCTNAME;
    }
    DUMMYUNIONNAME;
}
PACKAGE_VERSION;

typedef struct PACKAGE_ID
{
    UINT32 reserved;
    UINT32 processorArchitecture;
    PACKAGE_VERSION version;
    WCHAR *name;
    WCHAR *publisher;
    WCHAR *resourceId;
    WCHAR *publisherId;
}
PACKAGE_ID;

typedef struct PACKAGE_INFO
{
    UINT32 reserved;
    UINT32 flags;
    WCHAR *path;
    WCHAR *packageFullName;
    WCHAR *packageFamilyName;
    PACKAGE_ID packageId;
}
PACKAGE_INFO;
#include "poppack.h"

typedef struct _PACKAGE_INFO_REFERENCE
{
    void *reserved;
}
*PACKAGE_INFO_REFERENCE;

LONG WINAPI AppPolicyGetMediaFoundationCodecLoading(HANDLE token, AppPolicyMediaFoundationCodecLoading *policy);
LONG WINAPI AppPolicyGetProcessTerminationMethod(HANDLE token, AppPolicyProcessTerminationMethod *policy);
LONG WINAPI AppPolicyGetShowDeveloperDiagnostic(HANDLE token, AppPolicyShowDeveloperDiagnostic *policy);
LONG WINAPI AppPolicyGetThreadInitializationType(HANDLE token, AppPolicyThreadInitializationType *policy);
LONG WINAPI AppPolicyGetWindowingModel(HANDLE processToken, AppPolicyWindowingModel *policy);
LONG WINAPI ClosePackageInfo(PACKAGE_INFO_REFERENCE reference);
LONG WINAPI GetCurrentApplicationUserModelId(UINT32 *length, WCHAR *id);
LONG WINAPI GetCurrentPackageFamilyName(UINT32 *length, WCHAR *name);
LONG WINAPI GetCurrentPackageFullName(UINT32 *length, WCHAR *name);
LONG WINAPI GetCurrentPackageInfo(UINT32 flags, UINT32 *length, BYTE *buffer, UINT32 *count);
LONG WINAPI GetCurrentPackagePath(UINT32 *length, WCHAR *path);
LONG WINAPI GetPackageFamilyName(HANDLE process, UINT32 *length, WCHAR *name);
LONG WINAPI GetPackageFullName(HANDLE process, UINT32 *length, WCHAR *name);
LONG WINAPI GetPackageInfo(PACKAGE_INFO_REFERENCE reference, UINT32 flags, UINT32 *length, BYTE *buffer, UINT32 *count);
LONG WINAPI GetPackagePathByFullName(const WCHAR *name, UINT32 *length, WCHAR *path);
LONG WINAPI GetPackagesByPackageFamily(const WCHAR *family_name, UINT32 *count, WCHAR **full_names,
                                      UINT32 *buffer_length, WCHAR *buffer);
LONG WINAPI OpenPackageInfoByFullName(const WCHAR *full_name, UINT32 reserved, PACKAGE_INFO_REFERENCE *reference);
LONG WINAPI PackageFullNameFromId(const PACKAGE_ID *id, UINT32 *name_length, WCHAR *name);
LONG WINAPI PackageIdFromFullName(const WCHAR *full_name, UINT32 flags, UINT32 *buffer_length, BYTE *buffer);

#if defined(__cplusplus)
}
#endif

#endif /* _APPMODEL_H_ */
