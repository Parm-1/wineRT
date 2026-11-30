/*
 * Typed file choices for the desktop FileSavePicker.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#include "../wintypes/private.h"
#include "picker_file_types.h"

HRESULT picker_file_types_create( __FIMap_2_HSTRING___FIVector_1_HSTRING **out )
{
    static const struct map_iids iids =
    {
        &IID___FIMap_2_HSTRING___FIVector_1_HSTRING,
        &IID___FIMapView_2_HSTRING___FIVector_1_HSTRING,
        &IID___FIIterable_1___FIKeyValuePair_2_HSTRING___FIVector_1_HSTRING,
        &IID___FIIterator_1___FIKeyValuePair_2_HSTRING___FIVector_1_HSTRING,
        &IID___FIKeyValuePair_2_HSTRING___FIVector_1_HSTRING,
    };
    IInspectable *map;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = single_threaded_map_create( &iids, NULL, &map ))) return hr;
    hr = IInspectable_QueryInterface( map, iids.map, (void **)out );
    IInspectable_Release( map );
    return hr;
}
