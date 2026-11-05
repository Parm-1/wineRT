/*
 * Extended Linguistic Services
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

#define COBJMACROS
#define ELSCOREAPI

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "initguid.h"
#include "dwrite_1.h"
#include "elscore.h"
#include "elssrvc.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(elscore);

static const WCHAR script_categoryW[] = L"Script Detection";
static const WCHAR script_descriptionW[] = L"Microsoft Script Detection";
static const WCHAR text_plainW[] = L"text/plain";

#define SERVICE_CONTEXT_MAGIC 0x534c4545
#define BAG_CONTEXT_MAGIC     0x47414245

struct service_context
{
    DWORD magic;
    MAPPING_SERVICE_INFO info;
    WCHAR *input_content_types[1];
    WCHAR *output_content_types[1];
    WCHAR category[ARRAY_SIZE(script_categoryW)];
    WCHAR description[ARRAY_SIZE(script_descriptionW)];
    WCHAR content_type[ARRAY_SIZE(text_plainW)];
};

struct bag_context
{
    DWORD magic;
    MAPPING_PROPERTY_BAG *owner;
    DWORD count;
};

struct script_run
{
    UINT32 position;
    UINT32 length;
    DWRITE_SCRIPT_ANALYSIS analysis;
};

struct script_analysis
{
    IDWriteTextAnalysisSource IDWriteTextAnalysisSource_iface;
    IDWriteTextAnalysisSink IDWriteTextAnalysisSink_iface;
    const WCHAR *text;
    UINT32 length;
    struct script_run *runs;
    UINT32 run_count;
    SIZE_T run_capacity;
};

static inline struct script_analysis *impl_from_IDWriteTextAnalysisSource(
        IDWriteTextAnalysisSource *iface )
{
    return CONTAINING_RECORD( iface, struct script_analysis, IDWriteTextAnalysisSource_iface );
}

static inline struct script_analysis *impl_from_IDWriteTextAnalysisSink(
        IDWriteTextAnalysisSink *iface )
{
    return CONTAINING_RECORD( iface, struct script_analysis, IDWriteTextAnalysisSink_iface );
}

static HRESULT WINAPI analysis_source_QueryInterface( IDWriteTextAnalysisSource *iface,
        REFIID iid, void **out )
{
    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IDWriteTextAnalysisSource ))
        return E_NOINTERFACE;

    *out = iface;
    IDWriteTextAnalysisSource_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI analysis_source_AddRef( IDWriteTextAnalysisSource *iface )
{
    return 2;
}

static ULONG WINAPI analysis_source_Release( IDWriteTextAnalysisSource *iface )
{
    return 1;
}

static HRESULT WINAPI analysis_source_GetTextAtPosition( IDWriteTextAnalysisSource *iface,
        UINT32 position, const WCHAR **text, UINT32 *length )
{
    struct script_analysis *analysis = impl_from_IDWriteTextAnalysisSource( iface );

    if (!text || !length) return E_INVALIDARG;
    if (position >= analysis->length)
    {
        *text = NULL;
        *length = 0;
    }
    else
    {
        *text = analysis->text + position;
        *length = analysis->length - position;
    }
    return S_OK;
}

static HRESULT WINAPI analysis_source_GetTextBeforePosition( IDWriteTextAnalysisSource *iface,
        UINT32 position, const WCHAR **text, UINT32 *length )
{
    struct script_analysis *analysis = impl_from_IDWriteTextAnalysisSource( iface );

    if (!text || !length || position > analysis->length) return E_INVALIDARG;
    if (!position)
    {
        *text = NULL;
        *length = 0;
    }
    else
    {
        *text = analysis->text;
        *length = position;
    }
    return S_OK;
}

static DWRITE_READING_DIRECTION WINAPI analysis_source_GetParagraphReadingDirection(
        IDWriteTextAnalysisSource *iface )
{
    return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
}

static HRESULT WINAPI analysis_source_GetLocaleName( IDWriteTextAnalysisSource *iface,
        UINT32 position, UINT32 *length, const WCHAR **locale )
{
    static const WCHAR localeW[] = L"en-US";
    struct script_analysis *analysis = impl_from_IDWriteTextAnalysisSource( iface );

    if (!length || !locale || position > analysis->length) return E_INVALIDARG;
    *length = analysis->length - position;
    *locale = localeW;
    return S_OK;
}

static HRESULT WINAPI analysis_source_GetNumberSubstitution( IDWriteTextAnalysisSource *iface,
        UINT32 position, UINT32 *length, IDWriteNumberSubstitution **substitution )
{
    struct script_analysis *analysis = impl_from_IDWriteTextAnalysisSource( iface );

    if (!length || !substitution || position > analysis->length) return E_INVALIDARG;
    *length = analysis->length - position;
    *substitution = NULL;
    return S_OK;
}

static const IDWriteTextAnalysisSourceVtbl analysis_source_vtbl =
{
    analysis_source_QueryInterface,
    analysis_source_AddRef,
    analysis_source_Release,
    analysis_source_GetTextAtPosition,
    analysis_source_GetTextBeforePosition,
    analysis_source_GetParagraphReadingDirection,
    analysis_source_GetLocaleName,
    analysis_source_GetNumberSubstitution,
};

static HRESULT WINAPI analysis_sink_QueryInterface( IDWriteTextAnalysisSink *iface,
        REFIID iid, void **out )
{
    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (!IsEqualIID( iid, &IID_IUnknown ) && !IsEqualIID( iid, &IID_IDWriteTextAnalysisSink ))
        return E_NOINTERFACE;

    *out = iface;
    IDWriteTextAnalysisSink_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI analysis_sink_AddRef( IDWriteTextAnalysisSink *iface )
{
    return 2;
}

static ULONG WINAPI analysis_sink_Release( IDWriteTextAnalysisSink *iface )
{
    return 1;
}

static HRESULT WINAPI analysis_sink_SetScriptAnalysis( IDWriteTextAnalysisSink *iface,
        UINT32 position, UINT32 length, const DWRITE_SCRIPT_ANALYSIS *script )
{
    struct script_analysis *analysis = impl_from_IDWriteTextAnalysisSink( iface );
    struct script_run *runs;
    SIZE_T capacity;

    if (!script || !length || position > analysis->length || length > analysis->length - position)
        return E_INVALIDARG;

    if (analysis->run_count == analysis->run_capacity)
    {
        capacity = analysis->run_capacity ? analysis->run_capacity * 2 : 4;
        if (capacity < analysis->run_capacity || capacity > ~(SIZE_T)0 / sizeof(*runs))
            return E_OUTOFMEMORY;
        if (!(runs = realloc( analysis->runs, capacity * sizeof(*runs) ))) return E_OUTOFMEMORY;
        analysis->runs = runs;
        analysis->run_capacity = capacity;
    }

    analysis->runs[analysis->run_count].position = position;
    analysis->runs[analysis->run_count].length = length;
    analysis->runs[analysis->run_count].analysis = *script;
    ++analysis->run_count;
    return S_OK;
}

static HRESULT WINAPI analysis_sink_SetLineBreakpoints( IDWriteTextAnalysisSink *iface,
        UINT32 position, UINT32 length, const DWRITE_LINE_BREAKPOINT *breakpoints )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI analysis_sink_SetBidiLevel( IDWriteTextAnalysisSink *iface,
        UINT32 position, UINT32 length, UINT8 explicit_level, UINT8 resolved_level )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI analysis_sink_SetNumberSubstitution( IDWriteTextAnalysisSink *iface,
        UINT32 position, UINT32 length, IDWriteNumberSubstitution *substitution )
{
    return E_NOTIMPL;
}

static const IDWriteTextAnalysisSinkVtbl analysis_sink_vtbl =
{
    analysis_sink_QueryInterface,
    analysis_sink_AddRef,
    analysis_sink_Release,
    analysis_sink_SetScriptAnalysis,
    analysis_sink_SetLineBreakpoints,
    analysis_sink_SetBidiLevel,
    analysis_sink_SetNumberSubstitution,
};

static BOOL service_matches( const MAPPING_ENUM_OPTIONS *options )
{
    if (!options) return TRUE;
    if (options->pGuid && !IsEqualGUID( options->pGuid, &ELS_GUID_SCRIPT_DETECTION )) return FALSE;
    if (options->pszCategory && lstrcmpiW( options->pszCategory, script_categoryW )) return FALSE;
    if (options->pszInputContentType && lstrcmpiW( options->pszInputContentType, text_plainW )) return FALSE;
    if (options->pszOutputContentType && lstrcmpiW( options->pszOutputContentType, text_plainW )) return FALSE;
    if (options->pszInputLanguage || options->pszOutputLanguage ||
        options->pszInputScript || options->pszOutputScript) return FALSE;
    if (options->OnlineService == ONLINE_SERVICES || options->OnlineService > OFFLINE_SERVICES) return FALSE;
    if (options->ServiceType && options->ServiceType != LOWLEVEL_SERVICE_TYPES) return FALSE;
    return TRUE;
}

static void initialize_service( struct service_context *context )
{
    MAPPING_SERVICE_INFO *info = &context->info;

    memcpy( context->category, script_categoryW, sizeof(script_categoryW) );
    memcpy( context->description, script_descriptionW, sizeof(script_descriptionW) );
    memcpy( context->content_type, text_plainW, sizeof(text_plainW) );
    context->input_content_types[0] = context->content_type;
    context->output_content_types[0] = context->content_type;

    context->magic = SERVICE_CONTEXT_MAGIC;
    info->Size = sizeof(*info);
    info->wMajorVersion = 1;
    info->dwInputContentTypesCount = ARRAY_SIZE(context->input_content_types);
    info->prgInputContentTypes = context->input_content_types;
    info->dwOutputContentTypesCount = ARRAY_SIZE(context->output_content_types);
    info->prgOutputContentTypes = context->output_content_types;
    info->guid = ELS_GUID_SCRIPT_DETECTION;
    info->pszCategory = context->category;
    info->pszDescription = context->description;
    info->pContext = context;
    info->ServiceType = LOWLEVEL_SERVICE_TYPES;
}

static struct service_context *get_service_context( MAPPING_SERVICE_INFO *info )
{
    struct service_context *context;

    if (!info || info->Size != sizeof(*info)) return NULL;
    context = CONTAINING_RECORD( info, struct service_context, info );
    if (info->pContext != context || context->magic != SERVICE_CONTEXT_MAGIC) return NULL;
    return context;
}

HRESULT WINAPI MappingGetServices( MAPPING_ENUM_OPTIONS *options,
        MAPPING_SERVICE_INFO **services, DWORD *count )
{
    struct service_context *context;

    TRACE( "options %p, services %p, count %p.\n", options, services, count );

    if (!services || !count) return E_INVALIDARG;
    *services = NULL;
    *count = 0;
    if (options && options->Size != sizeof(*options)) return E_INVALIDARG;
    if (!service_matches( options )) return S_OK;
    if (!(context = calloc( 1, sizeof(*context) ))) return E_OUTOFMEMORY;

    initialize_service( context );
    *services = &context->info;
    *count = 1;
    return S_OK;
}

HRESULT WINAPI MappingFreeServices( MAPPING_SERVICE_INFO *services )
{
    struct service_context *context;

    TRACE( "services %p.\n", services );

    if (!(context = get_service_context( services ))) return E_INVALIDARG;
    context->magic = 0;
    free( context );
    return S_OK;
}

static BOOL mapping_options_supported( const MAPPING_OPTIONS *options )
{
    return !options->pszInputLanguage && !options->pszOutputLanguage &&
           !options->pszInputScript && !options->pszOutputScript &&
           (!options->pszInputContentType ||
            !lstrcmpiW( options->pszInputContentType, text_plainW )) &&
           (!options->pszOutputContentType ||
            !lstrcmpiW( options->pszOutputContentType, text_plainW )) &&
           !options->pszUILanguage && !options->pfnRecognizeCallback &&
           !options->pRecognizeCallerData && !options->dwRecognizeCallerDataSize &&
           !options->pfnActionCallback && !options->pActionCallerData &&
           !options->dwActionCallerDataSize && !options->dwServiceFlag &&
           !options->GetActionDisplayName;
}

static BOOL property_bag_is_empty( const MAPPING_PROPERTY_BAG *bag )
{
    return !bag->prgResultRanges && !bag->dwRangesCount &&
           !bag->pServiceData && !bag->dwServiceDataSize &&
           !bag->pCallerData && !bag->dwCallerDataSize && !bag->pContext;
}

static MAPPING_DATA_RANGE *bag_context_ranges( struct bag_context *context )
{
    return (MAPPING_DATA_RANGE *)(context + 1);
}

static WCHAR *bag_context_tags( struct bag_context *context )
{
    return (WCHAR *)(bag_context_ranges( context ) + context->count);
}

static WCHAR *bag_context_content_types( struct bag_context *context )
{
    return bag_context_tags( context ) + (SIZE_T)context->count * 5;
}

static HRESULT create_ranges( IDWriteTextAnalyzer1 *analyzer,
        const struct script_analysis *analysis, DWORD index, MAPPING_PROPERTY_BAG *bag )
{
    SIZE_T result_size = sizeof(MAPPING_DATA_RANGE) + 5 * sizeof(WCHAR) + sizeof(text_plainW);
    struct bag_context *context;
    MAPPING_DATA_RANGE *ranges;
    WCHAR *content_types, *tags;
    SIZE_T size;
    UINT32 i;

    if (!analysis->run_count) return S_OK;
    if (analysis->run_count > (~(SIZE_T)0 - sizeof(*context)) / result_size) return E_OUTOFMEMORY;
    size = sizeof(*context) + analysis->run_count * result_size;
    if (!(context = calloc( 1, size ))) return E_OUTOFMEMORY;

    context->count = analysis->run_count;
    ranges = bag_context_ranges( context );
    tags = bag_context_tags( context );
    content_types = bag_context_content_types( context );

    for (i = 0; i < analysis->run_count; ++i)
    {
        DWRITE_SCRIPT_PROPERTIES properties;
        WCHAR *content_type = content_types + i * ARRAY_SIZE(text_plainW);
        WCHAR *tag = tags + i * 5;
        HRESULT hr;

        if (FAILED(hr = IDWriteTextAnalyzer1_GetScriptProperties( analyzer,
                analysis->runs[i].analysis, &properties )))
        {
            free( context );
            return hr;
        }

        tag[0] = properties.isoScriptCode & 0xff;
        tag[1] = (properties.isoScriptCode >> 8) & 0xff;
        tag[2] = (properties.isoScriptCode >> 16) & 0xff;
        tag[3] = (properties.isoScriptCode >> 24) & 0xff;
        memcpy( content_type, text_plainW, sizeof(text_plainW) );

        ranges[i].dwStartIndex = index + analysis->runs[i].position;
        ranges[i].dwEndIndex = ranges[i].dwStartIndex + analysis->runs[i].length - 1;
        ranges[i].pData = tag;
        ranges[i].dwDataSize = 5 * sizeof(*tag);
        ranges[i].pszContentType = content_type;
    }

    context->magic = BAG_CONTEXT_MAGIC;
    context->owner = bag;
    bag->prgResultRanges = ranges;
    bag->dwRangesCount = context->count;
    bag->pContext = context;
    return S_OK;
}

HRESULT WINAPI MappingRecognizeText( MAPPING_SERVICE_INFO *service, const WCHAR *text,
        DWORD length, DWORD index, MAPPING_OPTIONS *options, MAPPING_PROPERTY_BAG *bag )
{
    IDWriteTextAnalyzer1 *analyzer1 = NULL;
    IDWriteTextAnalyzer *analyzer = NULL;
    IDWriteFactory *factory = NULL;
    struct script_analysis analysis;
    HRESULT hr;

    TRACE( "service %p, text %s, length %lu, index %lu, options %p, bag %p.\n",
            service, debugstr_wn(text, length), length, index, options, bag );

    if (!get_service_context( service ) || !text || !bag || !length || index >= length)
        return E_INVALIDARG;
    if (bag->Size != sizeof(*bag) || !property_bag_is_empty( bag )) return E_INVALIDARG;
    if (options && options->Size != sizeof(*options)) return E_INVALIDARG;
    if (options && !mapping_options_supported( options )) return E_NOTIMPL;

    memset( &analysis, 0, sizeof(analysis) );
    analysis.IDWriteTextAnalysisSource_iface.lpVtbl = &analysis_source_vtbl;
    analysis.IDWriteTextAnalysisSink_iface.lpVtbl = &analysis_sink_vtbl;
    analysis.text = text + index;
    analysis.length = length - index;

    hr = DWriteCreateFactory( DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory );
    if (SUCCEEDED(hr)) hr = IDWriteFactory_CreateTextAnalyzer( factory, &analyzer );
    if (SUCCEEDED(hr)) hr = IDWriteTextAnalyzer_QueryInterface( analyzer,
            &IID_IDWriteTextAnalyzer1, (void **)&analyzer1 );
    if (SUCCEEDED(hr)) hr = IDWriteTextAnalyzer_AnalyzeScript( analyzer,
            &analysis.IDWriteTextAnalysisSource_iface, 0, analysis.length,
            &analysis.IDWriteTextAnalysisSink_iface );
    if (SUCCEEDED(hr)) hr = create_ranges( analyzer1, &analysis, index, bag );

    if (analyzer1) IDWriteTextAnalyzer1_Release( analyzer1 );
    if (analyzer) IDWriteTextAnalyzer_Release( analyzer );
    if (factory) IDWriteFactory_Release( factory );
    free( analysis.runs );
    return hr;
}

HRESULT WINAPI MappingFreePropertyBag( MAPPING_PROPERTY_BAG *bag )
{
    struct bag_context *context;

    TRACE( "bag %p.\n", bag );

    if (!bag || bag->Size != sizeof(*bag)) return E_INVALIDARG;
    if (!bag->pContext)
    {
        if (!property_bag_is_empty( bag )) return E_INVALIDARG;
        return S_OK;
    }

    context = bag->pContext;
    if (context->magic != BAG_CONTEXT_MAGIC || context->owner != bag) return E_INVALIDARG;
    context->magic = 0;
    free( context );
    memset( (BYTE *)bag + sizeof(bag->Size), 0, sizeof(*bag) - sizeof(bag->Size) );
    return S_OK;
}

HRESULT WINAPI MappingDoAction( MAPPING_PROPERTY_BAG *bag, DWORD range, const WCHAR *action )
{
    FIXME( "bag %p, range %lu, action %s stub!\n", bag, range, debugstr_w(action) );
    return E_NOTIMPL;
}
