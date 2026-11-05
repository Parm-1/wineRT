/*
 * Extended Linguistic Services tests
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "elscore.h"
#include "elssrvc.h"
#include "wine/test.h"

#ifdef _WIN64
C_ASSERT(sizeof(MAPPING_ENUM_OPTIONS) == 80);
C_ASSERT(sizeof(MAPPING_SERVICE_INFO) == 184);
C_ASSERT(sizeof(MAPPING_PROPERTY_BAG) == 64);
C_ASSERT(sizeof(MAPPING_DATA_RANGE) == 72);
#else
C_ASSERT(sizeof(MAPPING_ENUM_OPTIONS) == 40);
C_ASSERT(sizeof(MAPPING_SERVICE_INFO) == 104);
C_ASSERT(sizeof(MAPPING_PROPERTY_BAG) == 32);
C_ASSERT(sizeof(MAPPING_DATA_RANGE) == 40);
#endif

static void check_service( const MAPPING_SERVICE_INFO *service )
{
    ok( service->Size == sizeof(*service), "Got size %Iu.\n", service->Size );
    ok( IsEqualGUID( &service->guid, &ELS_GUID_SCRIPT_DETECTION ), "Unexpected service GUID.\n" );
    ok( service->wMajorVersion == 1 && !service->wMinorVersion &&
            !service->wBuildVersion && !service->wStepVersion,
            "Got version %u.%u.%u.%u.\n", service->wMajorVersion, service->wMinorVersion,
            service->wBuildVersion, service->wStepVersion );
    ok( service->pszCategory && !lstrcmpW( service->pszCategory, L"Script Detection" ),
            "Got category %s.\n", wine_dbgstr_w(service->pszCategory) );
    ok( service->pszDescription && !lstrcmpW( service->pszDescription, L"Microsoft Script Detection" ),
            "Got description %s.\n", wine_dbgstr_w(service->pszDescription) );
    ok( service->ServiceType == LOWLEVEL_SERVICE_TYPES, "Got service type %u.\n", service->ServiceType );
    ok( !service->IsOneToOneLanguageMapping && !service->HasSubservices && !service->OnlineOnly,
            "Got flags %u, %u, %u.\n", service->IsOneToOneLanguageMapping,
            service->HasSubservices, service->OnlineOnly );
    ok( service->dwInputContentTypesCount == 1 && service->prgInputContentTypes,
            "Got %lu input content types at %p.\n", service->dwInputContentTypesCount,
            service->prgInputContentTypes );
    ok( service->dwOutputContentTypesCount == 1 && service->prgOutputContentTypes,
            "Got %lu output content types at %p.\n", service->dwOutputContentTypesCount,
            service->prgOutputContentTypes );
    if (service->dwInputContentTypesCount == 1 && service->prgInputContentTypes)
        ok( !lstrcmpW( service->prgInputContentTypes[0], L"text/plain" ),
                "Got input content type %s.\n", wine_dbgstr_w(service->prgInputContentTypes[0]) );
    if (service->dwOutputContentTypesCount == 1 && service->prgOutputContentTypes)
        ok( !lstrcmpW( service->prgOutputContentTypes[0], L"text/plain" ),
                "Got output content type %s.\n", wine_dbgstr_w(service->prgOutputContentTypes[0]) );
    ok( !service->dwInputLanguagesCount && !service->prgInputLanguages,
            "Got %lu input languages at %p.\n", service->dwInputLanguagesCount, service->prgInputLanguages );
    ok( !service->dwOutputLanguagesCount && !service->prgOutputLanguages,
            "Got %lu output languages at %p.\n", service->dwOutputLanguagesCount, service->prgOutputLanguages );
    ok( !service->dwInputScriptsCount && !service->prgInputScripts,
            "Got %lu input scripts at %p.\n", service->dwInputScriptsCount, service->prgInputScripts );
    ok( !service->dwOutputScriptsCount && !service->prgOutputScripts,
            "Got %lu output scripts at %p.\n", service->dwOutputScriptsCount, service->prgOutputScripts );
    ok( !service->dwPrivateDataSize && !service->pPrivateData,
            "Got %lu private bytes at %p.\n", service->dwPrivateDataSize, service->pPrivateData );
}

static void check_range( const MAPPING_DATA_RANGE *range, DWORD start, DWORD end,
        const WCHAR *script )
{
    ok( range->dwStartIndex == start && range->dwEndIndex == end,
            "Got range %lu..%lu, expected %lu..%lu.\n", range->dwStartIndex,
            range->dwEndIndex, start, end );
    ok( !range->pszDescription && !range->dwDescriptionLength,
            "Got description %s, length %lu.\n", wine_dbgstr_w(range->pszDescription),
            range->dwDescriptionLength );
    ok( range->pData && range->dwDataSize == 5 * sizeof(WCHAR) &&
            !lstrcmpW( range->pData, script ), "Got script %s, size %lu.\n",
            wine_dbgstr_w(range->pData), range->dwDataSize );
    ok( range->pszContentType && !lstrcmpW( range->pszContentType, L"text/plain" ),
            "Got content type %s.\n", wine_dbgstr_w(range->pszContentType) );
    ok( !range->prgActionIds && !range->dwActionsCount && !range->prgActionDisplayNames,
            "Got actions %p, %lu, %p.\n", range->prgActionIds, range->dwActionsCount,
            range->prgActionDisplayNames );
}

static void check_bag_reset( const MAPPING_PROPERTY_BAG *bag )
{
    ok( bag->Size == sizeof(*bag), "Got size %Iu.\n", bag->Size );
    ok( !bag->prgResultRanges && !bag->dwRangesCount &&
            !bag->pServiceData && !bag->dwServiceDataSize &&
            !bag->pCallerData && !bag->dwCallerDataSize && !bag->pContext,
            "Bag was not reset.\n" );
}

static void test_script_detection(void)
{
    static const WCHAR text[] = L"Hello \x043c\x0438\x0440 123";
    static WCHAR content_type[] = L"text/plain";
    static const GUID unknown_guid =
        {0xdeadbeef, 0x1234, 0x5678, {0x90, 0xab, 0xcd, 0xef, 1, 2, 3, 4}};
    MAPPING_PROPERTY_BAG bags[2] = {{sizeof(bags[0])}, {sizeof(bags[1])}};
    MAPPING_ENUM_OPTIONS options = {sizeof(options)};
    MAPPING_OPTIONS defaults = {sizeof(defaults)};
    MAPPING_OPTIONS unsupported = {sizeof(unsupported)};
    MAPPING_SERVICE_INFO *services = NULL;
    MAPPING_DATA_RANGE *ranges;
    void *context;
    DWORD count = 0xcccccccc, i;
    HRESULT hr;

    hr = MappingGetServices( NULL, NULL, &count );
    ok( hr == E_INVALIDARG, "Got hr %#lx.\n", hr );
    ok( count == 0xcccccccc, "Count changed to %lu.\n", count );

    services = (void *)0xdeadbeef;
    hr = MappingGetServices( NULL, &services, NULL );
    ok( hr == E_INVALIDARG, "Got hr %#lx.\n", hr );
    ok( services == (void *)0xdeadbeef, "Services changed to %p.\n", services );

    services = NULL;
    count = 0;
    hr = MappingGetServices( NULL, &services, &count );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    ok( count && services, "Got %lu services at %p.\n", count, services );
    for (i = 0; i < count; ++i)
        if (IsEqualGUID( &services[i].guid, &ELS_GUID_SCRIPT_DETECTION )) break;
    ok( i < count, "Script Detection was not enumerated.\n" );
    if (services) ok( MappingFreeServices( services ) == S_OK, "Failed to free all services.\n" );

    options.pGuid = (GUID *)&unknown_guid;
    services = (void *)0xdeadbeef;
    count = 0xcccccccc;
    hr = MappingGetServices( &options, &services, &count );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    ok( !services && !count, "Got %lu services at %p.\n", count, services );

    options.pGuid = (GUID *)&ELS_GUID_SCRIPT_DETECTION;
    hr = MappingGetServices( &options, &services, &count );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    ok( count == 1 && services, "Got %lu services at %p.\n", count, services );
    if (FAILED(hr) || count != 1 || !services) return;
    check_service( services );

    hr = MappingRecognizeText( services, text, ARRAY_SIZE(text) - 1, 0, NULL, &bags[0] );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    ok( bags[0].dwRangesCount == 2 && bags[0].prgResultRanges,
            "Got %lu ranges at %p.\n", bags[0].dwRangesCount, bags[0].prgResultRanges );
    if (bags[0].dwRangesCount == 2 && bags[0].prgResultRanges)
    {
        check_range( &bags[0].prgResultRanges[0], 0, 5, L"Latn" );
        check_range( &bags[0].prgResultRanges[1], 6, 12, L"Cyrl" );
    }

    hr = MappingRecognizeText( services, text, ARRAY_SIZE(text) - 1, 0, &defaults, &bags[1] );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    ok( bags[1].dwRangesCount == 2 && bags[1].prgResultRanges,
            "Got %lu ranges at %p.\n", bags[1].dwRangesCount, bags[1].prgResultRanges );
    ok( bags[0].pContext != bags[1].pContext, "Bags share context %p.\n", bags[0].pContext );

    ranges = bags[0].prgResultRanges;
    context = bags[0].pContext;
    hr = MappingRecognizeText( services, text, ARRAY_SIZE(text) - 1, 0, NULL, &bags[0] );
    ok( hr == E_INVALIDARG, "Nonempty bag got hr %#lx.\n", hr );
    ok( bags[0].prgResultRanges == ranges && bags[0].pContext == context,
            "Nonempty bag ownership changed.\n" );

    hr = MappingFreePropertyBag( &bags[1] );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    check_bag_reset( &bags[1] );
    hr = MappingFreePropertyBag( &bags[0] );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    check_bag_reset( &bags[0] );

    defaults.pszInputContentType = content_type;
    defaults.pszOutputContentType = content_type;
    hr = MappingRecognizeText( services, text, ARRAY_SIZE(text) - 1, 0, &defaults, &bags[0] );
    ok( hr == S_OK, "Explicit content types got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) ok( MappingFreePropertyBag( &bags[0] ) == S_OK, "Failed to free repeated bag.\n" );

    unsupported.dwServiceFlag = 1;
    hr = MappingRecognizeText( services, text, ARRAY_SIZE(text) - 1, 0, &unsupported, &bags[0] );
    ok( hr == E_NOTIMPL, "Unsupported options got hr %#lx.\n", hr );
    check_bag_reset( &bags[0] );

    ok( MappingRecognizeText( NULL, text, ARRAY_SIZE(text) - 1, 0, NULL, &bags[0] ) == E_INVALIDARG,
            "Unexpected null-service result.\n" );
    ok( MappingRecognizeText( services, NULL, ARRAY_SIZE(text) - 1, 0, NULL, &bags[0] ) == E_INVALIDARG,
            "Unexpected null-text result.\n" );
    ok( MappingRecognizeText( services, text, ARRAY_SIZE(text) - 1, 0, NULL, NULL ) == E_INVALIDARG,
            "Unexpected null-bag result.\n" );
    ok( MappingRecognizeText( services, text, ARRAY_SIZE(text) - 1,
            ARRAY_SIZE(text) - 1, NULL, &bags[0] ) == E_INVALIDARG,
            "Unexpected end-index result.\n" );
    ok( MappingFreePropertyBag( NULL ) == E_INVALIDARG, "Unexpected null-bag free result.\n" );
    ok( MappingDoAction( &bags[0], 0, NULL ) == E_NOTIMPL, "Unexpected action result.\n" );

    hr = MappingFreeServices( services );
    ok( hr == S_OK, "Got hr %#lx.\n", hr );
    ok( MappingFreeServices( NULL ) == E_INVALIDARG, "Unexpected null-service free result.\n" );
}

START_TEST(elscore)
{
    test_script_detection();
}
