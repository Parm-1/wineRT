/*
 * Extended Linguistic Services public interface declarations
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

#ifndef __WINE_ELSCORE_H
#define __WINE_ELSCORE_H

#include <objbase.h>

#ifndef ELSCOREAPI
#define ELSCOREAPI DECLSPEC_IMPORT
#endif

#ifndef CALLBACK
#define CALLBACK WINAPI
#endif

#define ALL_SERVICE_TYPES       0
#define HIGHLEVEL_SERVICE_TYPES 1
#define LOWLEVEL_SERVICE_TYPES  2

#define ALL_SERVICES     0
#define ONLINE_SERVICES  1
#define OFFLINE_SERVICES 2

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _MAPPING_DATA_RANGE
{
    DWORD dwStartIndex;
    DWORD dwEndIndex;
    WCHAR *pszDescription;
    DWORD dwDescriptionLength;
    void *pData;
    DWORD dwDataSize;
    WCHAR *pszContentType;
    WCHAR **prgActionIds;
    DWORD dwActionsCount;
    WCHAR **prgActionDisplayNames;
} MAPPING_DATA_RANGE, *PMAPPING_DATA_RANGE;

typedef struct _MAPPING_ENUM_OPTIONS
{
    size_t Size;
    WCHAR *pszCategory;
    WCHAR *pszInputLanguage;
    WCHAR *pszOutputLanguage;
    WCHAR *pszInputScript;
    WCHAR *pszOutputScript;
    WCHAR *pszInputContentType;
    WCHAR *pszOutputContentType;
    GUID *pGuid;
    unsigned int OnlineService : 2;
    unsigned int ServiceType : 2;
} MAPPING_ENUM_OPTIONS, *PMAPPING_ENUM_OPTIONS;

typedef struct _MAPPING_PROPERTY_BAG
{
    size_t Size;
    MAPPING_DATA_RANGE *prgResultRanges;
    DWORD dwRangesCount;
    void *pServiceData;
    DWORD dwServiceDataSize;
    void *pCallerData;
    DWORD dwCallerDataSize;
    void *pContext;
} MAPPING_PROPERTY_BAG, *PMAPPING_PROPERTY_BAG;

typedef void (CALLBACK *PFN_MAPPINGCALLBACKPROC)(MAPPING_PROPERTY_BAG *, void *, DWORD, HRESULT);

typedef struct _MAPPING_OPTIONS
{
    size_t Size;
    WCHAR *pszInputLanguage;
    WCHAR *pszOutputLanguage;
    WCHAR *pszInputScript;
    WCHAR *pszOutputScript;
    WCHAR *pszInputContentType;
    WCHAR *pszOutputContentType;
    WCHAR *pszUILanguage;
    PFN_MAPPINGCALLBACKPROC pfnRecognizeCallback;
    void *pRecognizeCallerData;
    DWORD dwRecognizeCallerDataSize;
    PFN_MAPPINGCALLBACKPROC pfnActionCallback;
    void *pActionCallerData;
    DWORD dwActionCallerDataSize;
    DWORD dwServiceFlag;
    unsigned int GetActionDisplayName : 1;
} MAPPING_OPTIONS, *PMAPPING_OPTIONS;

typedef struct _MAPPING_SERVICE_INFO
{
    size_t Size;
    WCHAR *pszCopyright;
    WORD wMajorVersion;
    WORD wMinorVersion;
    WORD wBuildVersion;
    WORD wStepVersion;
    DWORD dwInputContentTypesCount;
    WCHAR **prgInputContentTypes;
    DWORD dwOutputContentTypesCount;
    WCHAR **prgOutputContentTypes;
    DWORD dwInputLanguagesCount;
    WCHAR **prgInputLanguages;
    DWORD dwOutputLanguagesCount;
    WCHAR **prgOutputLanguages;
    DWORD dwInputScriptsCount;
    WCHAR **prgInputScripts;
    DWORD dwOutputScriptsCount;
    WCHAR **prgOutputScripts;
    GUID guid;
    WCHAR *pszCategory;
    WCHAR *pszDescription;
    DWORD dwPrivateDataSize;
    void *pPrivateData;
    void *pContext;
    unsigned int IsOneToOneLanguageMapping : 1;
    unsigned int HasSubservices : 1;
    unsigned int OnlineOnly : 1;
    unsigned int ServiceType : 2;
} MAPPING_SERVICE_INFO, *PMAPPING_SERVICE_INFO;

ELSCOREAPI HRESULT WINAPI MappingRecognizeText(MAPPING_SERVICE_INFO *, const WCHAR *, DWORD, DWORD,
        MAPPING_OPTIONS *, MAPPING_PROPERTY_BAG *);
ELSCOREAPI HRESULT WINAPI MappingDoAction(MAPPING_PROPERTY_BAG *, DWORD, const WCHAR *);
ELSCOREAPI HRESULT WINAPI MappingFreePropertyBag(MAPPING_PROPERTY_BAG *);
ELSCOREAPI HRESULT WINAPI MappingFreeServices(MAPPING_SERVICE_INFO *);
ELSCOREAPI HRESULT WINAPI MappingGetServices(MAPPING_ENUM_OPTIONS *, MAPPING_SERVICE_INFO **, DWORD *);

#ifdef __cplusplus
}
#endif

#endif /* __WINE_ELSCORE_H */
