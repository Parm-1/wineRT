/*
 * Copyright 2018 Andrey Gusev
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
#include <limits.h>

#include "windef.h"
#include "winbase.h"
#include "wine/debug.h"

#include "interactioncontext.h"

WINE_DEFAULT_DEBUG_CHANNEL(ninput);

struct interaction_context
{
    BOOL filter_pointers;
    BOOL ui_feedback;
    UINT32 measurement_units;
    INTERACTION_CONFIGURATION_FLAGS config_flags[INTERACTION_ID_CROSS_SLIDE];
    float mouse_wheel_parameters[MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y];
    INTERACTION_CONTEXT_OUTPUT_CALLBACK callback;
    void *callback_data;
    BOOL processing;
    BOOL pending;
    POINTER_INFO packet, press;
    enum { TAP_IDLE, TAP_TRACKING, TAP_CANCELLED } tap;
    UINT64 last_time;
};

static void reset_context(struct interaction_context *context)
{
    static const float default_mouse_wheel_parameters[] =
    {
        16.0f, 16.0f, 1.1f, 0.2617994f, 16.0f, 16.0f,
    };

    context->filter_pointers = TRUE;
    context->ui_feedback = TRUE;
    context->measurement_units = 1;
    memset(context->config_flags, 0, sizeof(context->config_flags));
    memcpy(context->mouse_wheel_parameters, default_mouse_wheel_parameters,
            sizeof(context->mouse_wheel_parameters));
    context->callback = NULL;
    context->callback_data = NULL;
    context->processing = FALSE;
    context->pending = FALSE;
    context->tap = TAP_IDLE;
}

static struct interaction_context *context_from_handle(HINTERACTIONCONTEXT handle)
{
    return (struct interaction_context *)handle;
}

HRESULT WINAPI BufferPointerPacketsInteractionContext(HINTERACTIONCONTEXT context,
        UINT32 entries_count, const POINTER_INFO *pointer_info)
{
    struct interaction_context *impl = context_from_handle(context);

    if (!context)
        return E_HANDLE;
    if (!entries_count)
        return E_INVALIDARG;
    if (!pointer_info)
        return E_POINTER;

    if (impl->processing)
        return INPUT_E_REENTRANCY;

    /* Only single-packet mouse contacts are supported. Do not combine
     * a packet from a batch with a previously observed press. */
    if (entries_count != 1 || impl->pending)
    {
        impl->pending = FALSE;
        impl->tap = TAP_IDLE;
        return S_OK;
    }

    impl->packet = *pointer_info;
    impl->pending = TRUE;
    return S_OK;
}

HRESULT WINAPI CreateInteractionContext(HINTERACTIONCONTEXT *handle)
{
    struct interaction_context *context;

    TRACE("handle %p.\n", handle);

    if (!handle)
        return E_POINTER;

    if (!(context = calloc(1, sizeof(*context))))
        return E_OUTOFMEMORY;

    reset_context(context);

    TRACE("Created context %p.\n", context);

    *handle = (HINTERACTIONCONTEXT)context;

    return S_OK;
}

HRESULT WINAPI DestroyInteractionContext(HINTERACTIONCONTEXT handle)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p.\n", context);

    if (!context)
        return E_HANDLE;
    /* Output callbacks run synchronously while the dispatcher owns the context. */
    if (context->processing)
        return INPUT_E_REENTRANCY;

    free(context);
    return S_OK;
}

HRESULT WINAPI GetPropertyInteractionContext(HINTERACTIONCONTEXT handle,
        INTERACTION_CONTEXT_PROPERTY property, UINT32 *value)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p, property %#x, value %p.\n", context, property, value);

    if (!context)
        return E_HANDLE;
    if (!value)
        return E_POINTER;

    switch (property)
    {
        case INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS:
            *value = context->measurement_units;
            return S_OK;

        case INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK:
            *value = context->ui_feedback;
            return S_OK;

        case INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS:
            *value = context->filter_pointers;
            return S_OK;

        default:
            WARN("Invalid property %#x.\n", property);
            return E_INVALIDARG;
    }
}

HRESULT WINAPI GetMouseWheelParameterInteractionContext(HINTERACTIONCONTEXT handle,
        MOUSE_WHEEL_PARAMETER parameter, float *value)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p, parameter %#x, value %p.\n", context, parameter, value);

    if (!context)
        return E_HANDLE;
    if (!value)
        return E_POINTER;
    if (parameter < MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X ||
            parameter > MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y)
        return E_INVALIDARG;

    *value = context->mouse_wheel_parameters[parameter - 1];
    return S_OK;
}

HRESULT WINAPI GetStateInteractionContext(HINTERACTIONCONTEXT context,
        const POINTER_INFO *pointer_info, INTERACTION_STATE *state)
{
    TRACE("context %p, pointer_info %p, state %p.\n", context, pointer_info, state);

    if (!context)
        return E_HANDLE;
    if (!state)
        return E_POINTER;

    /* A drag remains in contact even after it stops qualifying as a tap. */
    *state = !pointer_info && context_from_handle(context)->tap != TAP_IDLE
            ? INTERACTION_STATE_IN_INTERACTION : INTERACTION_STATE_IDLE;
    return S_OK;
}

HRESULT WINAPI SetPropertyInteractionContext(HINTERACTIONCONTEXT handle,
        INTERACTION_CONTEXT_PROPERTY property, UINT32 value)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p, property %#x, value %#x.\n", context, property, value);

    if (!context)
        return E_HANDLE;

    switch (property)
    {
        case INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS:
            if (value > 1)
                return E_INVALIDARG;
            if (!value) context->tap = TAP_IDLE;
            context->measurement_units = value;
            return S_OK;

        case INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK:
            if (value != FALSE && value != TRUE)
                return E_INVALIDARG;
            context->ui_feedback = value;
            return S_OK;

        case INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS:
            if (value != FALSE && value != TRUE)
                return E_INVALIDARG;
            if (value) context->tap = TAP_IDLE;
            context->filter_pointers = value;
            return S_OK;

        default:
            WARN("Invalid property %#x.\n", property);
            return E_INVALIDARG;
    }
}

HRESULT WINAPI SetMouseWheelParameterInteractionContext(HINTERACTIONCONTEXT handle,
        MOUSE_WHEEL_PARAMETER parameter, float value)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p, parameter %#x, value %.8e.\n", context, parameter, value);

    if (!context)
        return E_HANDLE;
    if (parameter < MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X ||
            parameter > MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y)
        return E_INVALIDARG;
    if ((parameter == MOUSE_WHEEL_PARAMETER_DELTA_SCALE && value <= 1.0f) ||
            (parameter != MOUSE_WHEEL_PARAMETER_DELTA_SCALE && value <= 0.0f))
        return E_INVALIDARG;

    context->mouse_wheel_parameters[parameter - 1] = value;
    return S_OK;
}

HRESULT WINAPI SetInteractionConfigurationInteractionContext(HINTERACTIONCONTEXT handle,
        UINT32 count, const INTERACTION_CONTEXT_CONFIGURATION *configuration)
{
    struct interaction_context *context = context_from_handle(handle);

    FIXME("context %p, count %u, configuration %p: semi-stub!.\n", context, count, configuration);

    if (!context)
        return E_HANDLE;
    if (!count)
        return E_INVALIDARG;
    if (!configuration)
        return E_POINTER;

    for (unsigned int i = 0; i < count; i++)
    {
        if (configuration[i].interactionId == INTERACTION_ID_NONE ||
                configuration[i].interactionId > INTERACTION_ID_CROSS_SLIDE)
            return E_INVALIDARG;
    }

    for (unsigned int i = 0; i < count; i++)
    {
        unsigned int index = configuration[i].interactionId - 1;
        context->config_flags[index] = configuration[i].enable;
        if (configuration[i].interactionId == INTERACTION_ID_TAP &&
                !(configuration[i].enable & INTERACTION_CONFIGURATION_FLAG_TAP))
            context->tap = TAP_IDLE;
    }

    return S_OK;
}

HRESULT WINAPI GetInteractionConfigurationInteractionContext(HINTERACTIONCONTEXT handle,
        UINT32 count, INTERACTION_CONTEXT_CONFIGURATION *configuration)
{
    struct interaction_context *context = context_from_handle(handle);

    FIXME("context %p, count %u, configuration %p: semi-stub!\n", context, count, configuration);

    if (!context)
        return E_HANDLE;
    if (!count)
        return S_OK;
    if (!configuration)
        return E_POINTER;

    for (unsigned int i = 0; i < count; i++)
    {
        if (configuration[i].interactionId == INTERACTION_ID_NONE ||
                configuration[i].interactionId > INTERACTION_ID_CROSS_SLIDE)
            return E_INVALIDARG;
    }

    for (unsigned int i = 0; i < count; i++)
    {
        unsigned int index = configuration[i].interactionId - 1;
        configuration[i].enable = context->config_flags[index];
    }

    return S_OK;
}

HRESULT WINAPI RegisterOutputCallbackInteractionContext(HINTERACTIONCONTEXT handle,
        INTERACTION_CONTEXT_OUTPUT_CALLBACK callback, void *data)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p, callback %p, data %p.\n", context, callback, data);

    if (!context)
        return E_HANDLE;
    if (!callback)
        return E_POINTER;
    if (context->processing)
        return INPUT_E_REENTRANCY;

    context->callback = callback;
    context->callback_data = data;
    return S_OK;
}

HRESULT WINAPI ResetInteractionContext(HINTERACTIONCONTEXT handle)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p.\n", context);

    if (!context)
        return E_HANDLE;
    if (context->processing)
        return INPUT_E_REENTRANCY;

    reset_context(context);
    return S_OK;
}

/* Match the pixel to HIMETRIC conversion used for mouse packets by win32u. */
static BOOL mouse_position_matches(const POINTER_INFO *info, UINT dpi)
{
    return (LONGLONG)info->ptPixelLocation.x * 2540 / dpi == info->ptHimetricLocationRaw.x &&
           (LONGLONG)info->ptPixelLocation.y * 2540 / dpi == info->ptHimetricLocationRaw.y;
}

static BOOL within_tap_bounds(const POINTER_INFO *press, const POINTER_INFO *info, BOOL release)
{
    LONGLONG dx = (LONGLONG)info->ptPixelLocation.x - press->ptPixelLocation.x;
    LONGLONG dy = (LONGLONG)info->ptPixelLocation.y - press->ptPixelLocation.y;
    int width, height;
    UINT dpi;

    if (!dx && !dy)
        return info->ptHimetricLocationRaw.x == press->ptHimetricLocationRaw.x &&
               info->ptHimetricLocationRaw.y == press->ptHimetricLocationRaw.y;

    /* Tolerate jitter inside the DragDetect rectangle during contact,
     * but require a release at the original location. */
    if (release) return FALSE;
    width = GetSystemMetrics(SM_CXDRAG);
    height = GetSystemMetrics(SM_CYDRAG);
    if (width <= 0 || height <= 0 || dx < -width || dx >= width || dy < -height || dy >= height)
        return FALSE;
    dpi = GetDpiForSystem();
    return dpi && mouse_position_matches(press, dpi) && mouse_position_matches(info, dpi);
}

static BOOL continues_tap(const struct interaction_context *context, const POINTER_INFO *info, BOOL release)
{
    const POINTER_INFO *press = &context->press;
    LARGE_INTEGER frequency;

    if (info->pointerId != press->pointerId || info->sourceDevice != press->sourceDevice ||
            info->hwndTarget != press->hwndTarget || info->PerformanceCount <= context->last_time)
        return FALSE;

    /* Measure the 250 ms tap interval from the first packet, even after updates. */
    return QueryPerformanceFrequency(&frequency) &&
            info->PerformanceCount - press->PerformanceCount <= frequency.QuadPart / 4 &&
            within_tap_bounds(press, info, release);
}

HRESULT WINAPI ProcessBufferedPacketsInteractionContext(HINTERACTIONCONTEXT handle)
{
    struct interaction_context *context = context_from_handle(handle);
    INTERACTION_CONTEXT_OUTPUT output = {0};
    const POINTER_INFO *info;
    BOOL release;

    if (!context)
        return E_HANDLE;
    if (context->processing)
        return INPUT_E_REENTRANCY;
    if (!context->pending)
        return S_OK;
    context->pending = FALSE;
    info = &context->packet;
    release = info->pointerFlags == POINTER_FLAG_INRANGE;
    if ((!release && info->pointerFlags != (POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT)) ||
            info->pointerType != PT_MOUSE || info->ButtonChangeType != POINTER_CHANGE_NONE ||
            context->filter_pointers || !context->callback || !context->measurement_units ||
            !(context->config_flags[INTERACTION_ID_TAP - 1] & INTERACTION_CONFIGURATION_FLAG_TAP))
    {
        context->tap = TAP_IDLE;
        return S_OK;
    }

    if (context->tap == TAP_IDLE)
    {
        if (release) return S_OK;
        context->press = *info;
        context->last_time = info->PerformanceCount;
        context->tap = info->PerformanceCount ? TAP_TRACKING : TAP_CANCELLED;
        return S_OK;
    }

    if (context->tap == TAP_TRACKING && !continues_tap(context, info, release))
        context->tap = TAP_CANCELLED;
    context->last_time = info->PerformanceCount;
    if (!release) return S_OK;

    if (context->tap == TAP_CANCELLED)
    {
        context->tap = TAP_IDLE;
        return S_OK;
    }

    context->tap = TAP_IDLE;
    output.interactionId = INTERACTION_ID_TAP;
    output.interactionFlags = INTERACTION_FLAG_BEGIN | INTERACTION_FLAG_END;
    output.inputType = PT_MOUSE;
    output.x = info->ptPixelLocation.x;
    output.y = info->ptPixelLocation.y;
    output.arguments.tap.count = 1;
    context->processing = TRUE;
    context->callback(context->callback_data, &output);
    context->processing = FALSE;
    return S_OK;
}

HRESULT WINAPI ProcessPointerFramesInteractionContext(HINTERACTIONCONTEXT context,
        UINT32 entries_count, UINT32 pointer_count, const POINTER_INFO *pointer_info)
{
    struct interaction_context *impl = context_from_handle(context);
    INTERACTION_CONFIGURATION_FLAGS config;
    INTERACTION_CONTEXT_OUTPUT output = {0};
    UINT scroll_amount;
    float translation;
    BOOL horizontal;

    TRACE("context %p, entries_count %u, pointer_count %u, pointer_info %p.\n",
            context, entries_count, pointer_count, pointer_info);

    if (!impl)
        return E_HANDLE;
    if (!entries_count || !pointer_count)
        return E_INVALIDARG;
    if (!pointer_info)
        return E_POINTER;
    if (impl->processing)
        return INPUT_E_REENTRANCY;
    if (entries_count != 1 || pointer_count != 1 || pointer_info->pointerType != PT_MOUSE ||
            !(pointer_info->pointerFlags & (POINTER_FLAG_WHEEL | POINTER_FLAG_HWHEEL)))
        return E_NOTIMPL;
    if (impl->filter_pointers)
        return S_OK;

    impl->pending = FALSE;
    impl->tap = TAP_IDLE;
    horizontal = !!(pointer_info->pointerFlags & POINTER_FLAG_HWHEEL);
    config = impl->config_flags[INTERACTION_ID_MANIPULATION - 1];
    if (!(config & INTERACTION_CONFIGURATION_FLAG_MANIPULATION) ||
            !(config & (horizontal ? INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X :
                    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y)) || !impl->callback)
        return S_OK;

    if (!SystemParametersInfoW(horizontal ? SPI_GETWHEELSCROLLCHARS : SPI_GETWHEELSCROLLLINES,
            0, &scroll_amount, 0))
        return HRESULT_FROM_WIN32(GetLastError());
    if (scroll_amount == WHEEL_PAGESCROLL)
        return E_NOTIMPL;

    translation = (float)pointer_info->InputData * (float)scroll_amount *
            impl->mouse_wheel_parameters[(horizontal ? MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X :
                    MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y) - 1] / WHEEL_DELTA;
    if (horizontal)
        translation = -translation;

    output.interactionId = INTERACTION_ID_MANIPULATION;
    output.inputType = pointer_info->pointerType;
    if (impl->measurement_units)
    {
        output.x = pointer_info->ptPixelLocation.x;
        output.y = pointer_info->ptPixelLocation.y;
    }
    else
    {
        output.x = pointer_info->ptHimetricLocation.x;
        output.y = pointer_info->ptHimetricLocation.y;
    }
    output.arguments.manipulation.delta.scale = 1.0f;
    output.arguments.manipulation.cumulative.scale = 1.0f;
    output.arguments.manipulation.railsState = MANIPULATION_RAILS_STATE_FREE;

    impl->processing = TRUE;
    output.interactionFlags = INTERACTION_FLAG_BEGIN;
    if (horizontal)
        output.arguments.manipulation.veolcity.velocityX = translation / 125.0f;
    else
        output.arguments.manipulation.veolcity.velocityY = translation / 125.0f;
    impl->callback(impl->callback_data, &output);

    memset(&output.arguments.manipulation.veolcity, 0,
            sizeof(output.arguments.manipulation.veolcity));
    output.interactionFlags = INTERACTION_FLAG_NONE;
    if (horizontal)
    {
        output.x += translation;
        output.arguments.manipulation.delta.translationX = translation;
        output.arguments.manipulation.cumulative.translationX = translation;
    }
    else
    {
        output.y += translation;
        output.arguments.manipulation.delta.translationY = translation;
        output.arguments.manipulation.cumulative.translationY = translation;
    }
    if (translation != 0.0f)
        impl->callback(impl->callback_data, &output);

    output.interactionFlags = INTERACTION_FLAG_END;
    output.arguments.manipulation.delta.translationX = 0.0f;
    output.arguments.manipulation.delta.translationY = 0.0f;
    impl->callback(impl->callback_data, &output);
    impl->processing = FALSE;

    return S_OK;
}

HRESULT WINAPI ProcessInertiaInteractionContext(HINTERACTIONCONTEXT context)
{
    FIXME("context %p: stub!\n", context);
    return E_NOTIMPL;
}

/* Undocumented function at ordinal 2502 */
HRESULT WINAPI NINPUT_2502(HINTERACTIONCONTEXT *context, void *p1, void *p2)
{
    FIXME("context %p p1 %p p2 %p: stub!\n", context, p1, p2);

    if (!context)
        return E_HANDLE;

    return S_OK;
}

/* Undocumented manipulation transform helper at ordinal 2505. */
HRESULT WINAPI NINPUT_2505(HINTERACTIONCONTEXT handle, UINT64 frequency, UINT64 first,
        UINT64 second, UINT64 current, MANIPULATION_TRANSFORM *transform)
{
    struct interaction_context *context = context_from_handle(handle);

    TRACE("context %p, frequency %s, first %s, second %s, current %s, transform %p.\n",
            context, wine_dbgstr_longlong(frequency), wine_dbgstr_longlong(first),
            wine_dbgstr_longlong(second), wine_dbgstr_longlong(current), transform);

    if (!context)
        return E_HANDLE;
    if (!transform)
        return E_POINTER;
    if (!frequency || current < max(first, second))
        return E_INVALIDARG;
    if (!context->processing)
        return E_ILLEGAL_METHOD_CALL;

    memset(transform, 0, sizeof(*transform));
    transform->scale = 1.0f;
    return S_OK;
}
