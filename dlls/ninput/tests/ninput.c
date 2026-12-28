/*
 * Copyright 2018 Józef Kucia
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

#include "interactioncontext.h"
#include "wine/test.h"

static void test_context(void)
{
    HINTERACTIONCONTEXT context;
    HRESULT hr;

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);
    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);

    hr = CreateInteractionContext(NULL);
    ok(hr == E_POINTER, "Got hr %#lx.\n", hr);
    hr = DestroyInteractionContext(NULL);
    ok(hr == E_HANDLE, "Got hr %#lx.\n", hr);
}

static void test_properties(void)
{
    HINTERACTIONCONTEXT context;
    UINT32 value;
    HRESULT hr;

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    /* Test INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS */
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == 1, "Got unexpected value %#x.\n", value);
    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, 0);
    ok(hr == S_OK, "Failed to set property, hr %#lx.\n", hr);
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == 0, "Got unexpected value %#x.\n", value);
    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, 2);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    /* Test INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS */
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == TRUE, "Got unexpected value %#x.\n", value);

    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, TRUE);
    ok(hr == S_OK, "Failed to set property, hr %#lx.\n", hr);
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == TRUE, "Got unexpected value %#x.\n", value);

    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, FALSE);
    ok(hr == S_OK, "Failed to set property, hr %#lx.\n", hr);
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == FALSE, "Got unexpected value %#x.\n", value);

    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, 2);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, 3);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    hr = SetPropertyInteractionContext(context, 0xdeadbeef, 0);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = GetPropertyInteractionContext(context, 0xdeadbeef, &value);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, NULL);
    ok(hr == E_POINTER, "Got hr %#lx.\n", hr);

    hr = SetPropertyInteractionContext(NULL, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, FALSE);
    ok(hr == E_HANDLE, "Got hr %#lx.\n", hr);
    hr = GetPropertyInteractionContext(NULL, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, &value);
    ok(hr == E_HANDLE, "Got hr %#lx.\n", hr);

    /* Test INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK */
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == TRUE, "Got unexpected value %#x.\n", value);

    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK, FALSE);
    ok(hr == S_OK, "Failed to set property, hr %#lx.\n", hr);
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == FALSE, "Got unexpected value %#x.\n", value);

    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK, TRUE);
    ok(hr == S_OK, "Failed to set property, hr %#lx.\n", hr);
    hr = GetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK, &value);
    ok(hr == S_OK, "Failed to get property, hr %#lx.\n", hr);
    ok(value == TRUE, "Got unexpected value %#x.\n", value);

    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK, 2);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_mouse_wheel_parameters(void)
{
    static const float defaults[] = {16.0f, 16.0f, 1.1f, 0.2617994f, 16.0f, 16.0f};
    static const float values[] = {1.25f, 2.5f, 3.75f, 4.0f, 5.5f, 6.25f};
    HINTERACTIONCONTEXT context;
    float value;
    HRESULT hr;

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    hr = SetMouseWheelParameterInteractionContext(NULL,
            MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X, 1.0f);
    ok(hr == E_HANDLE, "Got hr %#lx.\n", hr);
    hr = GetMouseWheelParameterInteractionContext(NULL,
            MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X, &value);
    ok(hr == E_HANDLE, "Got hr %#lx.\n", hr);
    hr = GetMouseWheelParameterInteractionContext(context,
            MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X, NULL);
    ok(hr == E_POINTER, "Got hr %#lx.\n", hr);

    hr = SetMouseWheelParameterInteractionContext(context, 0, 1.0f);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = SetMouseWheelParameterInteractionContext(context, MOUSE_WHEEL_PARAMETER_MAX, 1.0f);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = SetMouseWheelParameterInteractionContext(context,
            MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X, 0.0f);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = SetMouseWheelParameterInteractionContext(context,
            MOUSE_WHEEL_PARAMETER_DELTA_SCALE, 1.0f);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = GetMouseWheelParameterInteractionContext(context, 0, &value);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = GetMouseWheelParameterInteractionContext(context, MOUSE_WHEEL_PARAMETER_MAX, &value);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    for (MOUSE_WHEEL_PARAMETER parameter = MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X;
            parameter <= MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y; parameter++)
    {
        winetest_push_context("parameter %u", parameter);

        value = 123.0f;
        hr = GetMouseWheelParameterInteractionContext(context, parameter, &value);
        ok(hr == S_OK, "Got hr %#lx.\n", hr);
        ok(value == defaults[parameter - 1], "Got unexpected default value %.8e.\n", value);

        hr = SetMouseWheelParameterInteractionContext(context, parameter, values[parameter - 1]);
        ok(hr == S_OK, "Got hr %#lx.\n", hr);
        hr = GetMouseWheelParameterInteractionContext(context, parameter, &value);
        ok(hr == S_OK, "Got hr %#lx.\n", hr);
        ok(value == values[parameter - 1], "Got value %.8e, expected %.8e.\n",
                value, values[parameter - 1]);

        winetest_pop_context();
    }

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_configuration(void)
{
    HINTERACTIONCONTEXT context;
    HRESULT hr;

    static const INTERACTION_CONTEXT_CONFIGURATION test_config[] =
    {
        {
            INTERACTION_ID_MANIPULATION,
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_INERTIA |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING_INERTIA
        },
        {
            INTERACTION_ID_TAP,
            INTERACTION_CONFIGURATION_FLAG_TAP
        },
    };
    INTERACTION_CONTEXT_CONFIGURATION input_config, output_config[ARRAY_SIZE(test_config)] = {0};

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    /* Check GetInteractionConfigurationInteractionContext() parameters */
    hr = GetInteractionConfigurationInteractionContext(NULL, 1, output_config);
    ok(hr == E_HANDLE, "Got hr %#lx.\n", hr);

    hr = GetInteractionConfigurationInteractionContext(context, 0, output_config);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    hr = GetInteractionConfigurationInteractionContext(context, 1, NULL);
    ok(hr == E_POINTER, "Got hr %#lx.\n", hr);

    hr = GetInteractionConfigurationInteractionContext(context, 1, output_config);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    output_config->interactionId = INTERACTION_ID_NONE;
    hr = GetInteractionConfigurationInteractionContext(context, 1, output_config);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    output_config->interactionId = INTERACTION_ID_CROSS_SLIDE + 1;
    hr = GetInteractionConfigurationInteractionContext(context, 1, output_config);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    /* Check GetInteractionConfigurationInteractionContext() default config */
    for (INTERACTION_ID id = INTERACTION_ID_MANIPULATION; id <= INTERACTION_ID_CROSS_SLIDE; id++)
    {
        winetest_push_context("id %d", id);

        output_config[0].interactionId = id;
        hr = GetInteractionConfigurationInteractionContext(context, 1, output_config);
        ok(hr == S_OK, "Got hr %#lx.\n", hr);
        ok(output_config[0].enable == INTERACTION_CONFIGURATION_FLAG_NONE,
                "Got unexpected flags %#x.\n", output_config[0].enable);

        winetest_pop_context();
    }

    /* Check SetInteractionConfigurationInteractionContext() parameters */
    hr = SetInteractionConfigurationInteractionContext(NULL, 0, NULL);
    ok(hr == E_HANDLE, "Got hr %#lx.\n", hr);
    hr = SetInteractionConfigurationInteractionContext(context, 0, NULL);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = SetInteractionConfigurationInteractionContext(context, 1, NULL);
    ok(hr == E_POINTER, "Got hr %#lx.\n", hr);

    input_config.interactionId = INTERACTION_ID_NONE;
    input_config.enable = INTERACTION_CONFIGURATION_FLAG_NONE;
    hr = SetInteractionConfigurationInteractionContext(context, 1, &input_config);
    ok(hr == E_INVALIDARG, "Failed to set configuration, hr %#lx.\n", hr);

    input_config.interactionId = INTERACTION_ID_CROSS_SLIDE + 1;
    input_config.enable = INTERACTION_CONFIGURATION_FLAG_NONE;
    hr = SetInteractionConfigurationInteractionContext(context, 1, &input_config);
    ok(hr == E_INVALIDARG, "Failed to set configuration, hr %#lx.\n", hr);

    input_config.interactionId = INTERACTION_ID_MANIPULATION;
    input_config.enable = INTERACTION_CONFIGURATION_FLAG_MAX;
    hr = SetInteractionConfigurationInteractionContext(context, 1, &input_config);
    ok(hr == S_OK, "Failed to set configuration, hr %#lx.\n", hr);

    output_config[0].interactionId = INTERACTION_ID_MANIPULATION;
    hr = GetInteractionConfigurationInteractionContext(context, 1, output_config);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(output_config[0].enable == INTERACTION_CONFIGURATION_FLAG_MAX,
            "Got unexpected flags %#x.\n", output_config[0].enable);

    /* Check normal SetInteractionConfigurationInteractionContext() calls */
    hr = SetInteractionConfigurationInteractionContext(context, ARRAY_SIZE(test_config), test_config);
    ok(hr == S_OK, "Failed to set configuration, hr %#lx.\n", hr);

    /* Check normal GetInteractionConfigurationInteractionContext() calls */
    output_config[0].interactionId = INTERACTION_ID_MANIPULATION;
    hr = GetInteractionConfigurationInteractionContext(context, 1, output_config);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(output_config[0].enable == test_config[0].enable,
            "Got unexpected flags %#x.\n", output_config[0].enable);

    output_config[0].interactionId = INTERACTION_ID_TAP;
    output_config[1].interactionId = INTERACTION_ID_MANIPULATION;
    hr = GetInteractionConfigurationInteractionContext(context, 2, output_config);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(output_config[0].enable == test_config[1].enable,
            "Got unexpected flags %#x.\n", output_config[0].enable);
    ok(output_config[1].enable == test_config[0].enable,
            "Got unexpected flags %#x.\n", output_config[1].enable);

    output_config[0].interactionId = INTERACTION_ID_DRAG;
    hr = GetInteractionConfigurationInteractionContext(context, 1, output_config);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(output_config[0].enable == INTERACTION_CONFIGURATION_FLAG_NONE,
            "Got unexpected flags %#x.\n", output_config[0].enable);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_BufferPointerPacketsInteractionContext(void)
{
    POINTER_INFO pointer_info = {0};
    HINTERACTIONCONTEXT context;
    HRESULT hr;

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    hr = BufferPointerPacketsInteractionContext(NULL, 1, &pointer_info);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);

    hr = BufferPointerPacketsInteractionContext(context, 0, &pointer_info);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = BufferPointerPacketsInteractionContext(context, 1, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = BufferPointerPacketsInteractionContext(context, 1, &pointer_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_GetStateInteractionContext(void)
{
    POINTER_INFO pointer_info = {0};
    HINTERACTIONCONTEXT context;
    INTERACTION_STATE state;
    HRESULT hr;

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    hr = GetStateInteractionContext(NULL, &pointer_info, &state);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);

    state = INTERACTION_STATE_MAX;
    hr = GetStateInteractionContext(context, 0, &state);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(state == INTERACTION_STATE_IDLE, "Got unexpected state %d.\n", state);

    hr = GetStateInteractionContext(context, &pointer_info, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    state = INTERACTION_STATE_MAX;
    hr = GetStateInteractionContext(context, &pointer_info, &state);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(state == INTERACTION_STATE_IDLE, "Got unexpected state %d.\n", state);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_ProcessBufferedPacketsInteractionContext(void)
{
    HINTERACTIONCONTEXT context;
    HRESULT hr;

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    hr = ProcessBufferedPacketsInteractionContext(NULL);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);

    hr = ProcessBufferedPacketsInteractionContext(context);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static unsigned int callback_count;

static void CALLBACK tap_callback(void *data, const INTERACTION_CONTEXT_OUTPUT *output)
{
    HINTERACTIONCONTEXT context = data;
    HRESULT hr;

    ++callback_count;
    ok(output->interactionId == INTERACTION_ID_TAP, "Got id %u.\n", output->interactionId);
    ok(output->interactionFlags == (INTERACTION_FLAG_BEGIN | INTERACTION_FLAG_END),
            "Got flags %#x.\n", output->interactionFlags);
    ok(output->inputType == PT_MOUSE, "Got type %lu.\n", output->inputType);
    ok(output->arguments.tap.count == 1, "Got count %u.\n", output->arguments.tap.count);
    ok(output->x == 100 && output->y == 200, "Got position %f,%f.\n", output->x, output->y);
    hr = ProcessBufferedPacketsInteractionContext(context);
    ok(hr == INPUT_E_REENTRANCY, "Got hr %#lx.\n", hr);
    hr = ResetInteractionContext(context);
    ok(hr == INPUT_E_REENTRANCY, "Got hr %#lx.\n", hr);
}

static void send_packet(HINTERACTIONCONTEXT context, const POINTER_INFO *info, INTERACTION_STATE expected)
{
    INTERACTION_STATE state;
    HRESULT hr;

    hr = BufferPointerPacketsInteractionContext(context, 1, info);
    ok(hr == S_OK, "Buffer failed, hr %#lx.\n", hr);
    hr = ProcessBufferedPacketsInteractionContext(context);
    ok(hr == S_OK, "Process failed, hr %#lx.\n", hr);
    hr = GetStateInteractionContext(context, NULL, &state);
    ok(hr == S_OK && state == expected, "Got hr %#lx, state %u, expected %u.\n", hr, state, expected);
}

static void test_buffered_tap(void)
{
    INTERACTION_CONTEXT_CONFIGURATION config = {INTERACTION_ID_TAP, INTERACTION_CONFIGURATION_FLAG_TAP};
    POINTER_INFO press = {0}, update, release, wheel;
    HINTERACTIONCONTEXT context;
    LARGE_INTEGER frequency;
    UINT dpi = GetDpiForSystem();
    int width = GetSystemMetrics(SM_CXDRAG);
    HRESULT hr;

    if (!dpi || width < 2 || !QueryPerformanceFrequency(&frequency)) return;
    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = RegisterOutputCallbackInteractionContext(context, tap_callback, context);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = SetInteractionConfigurationInteractionContext(context, 1, &config);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    callback_count = 0;
    press.pointerId = 1;
    press.pointerType = PT_MOUSE;
    press.pointerFlags = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
    press.ptPixelLocation.x = 100;
    press.ptPixelLocation.y = 200;
    press.ptHimetricLocationRaw.x = 100 * 2540 / dpi;
    press.ptHimetricLocationRaw.y = 200 * 2540 / dpi;
    press.PerformanceCount = frequency.QuadPart;
    release = press;
    release.pointerFlags = POINTER_FLAG_INRANGE;
    release.PerformanceCount += frequency.QuadPart / 10;

    send_packet(context, &press, INTERACTION_STATE_IDLE);
    send_packet(context, &release, INTERACTION_STATE_IDLE);
    ok(!callback_count, "Got %u filtered callbacks.\n", callback_count);
    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, FALSE);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    /* Motion inside the drag rectangle is tolerated if the mouse returns. */
    update = press;
    update.PerformanceCount += frequency.QuadPart / 20;
    update.ptPixelLocation.x++;
    update.ptHimetricLocationRaw.x = update.ptPixelLocation.x * 2540 / dpi;
    send_packet(context, &press, INTERACTION_STATE_IN_INTERACTION);
    send_packet(context, &update, INTERACTION_STATE_IN_INTERACTION);
    send_packet(context, &release, INTERACTION_STATE_IDLE);
    send_packet(context, &release, INTERACTION_STATE_IDLE);
    ok(callback_count == 1, "Got %u callbacks.\n", callback_count);

    callback_count = 0;
    update.ptPixelLocation.x = press.ptPixelLocation.x + width;
    update.ptHimetricLocationRaw.x = update.ptPixelLocation.x * 2540 / dpi;
    send_packet(context, &press, INTERACTION_STATE_IN_INTERACTION);
    send_packet(context, &update, INTERACTION_STATE_IN_INTERACTION);
    send_packet(context, &release, INTERACTION_STATE_IDLE);

    update = press;
    update.PerformanceCount = release.PerformanceCount;
    send_packet(context, &press, INTERACTION_STATE_IN_INTERACTION);
    send_packet(context, &update, INTERACTION_STATE_IN_INTERACTION);
    send_packet(context, &release, INTERACTION_STATE_IDLE);
    send_packet(context, &press, INTERACTION_STATE_IN_INTERACTION);
    release.pointerId++;
    send_packet(context, &release, INTERACTION_STATE_IDLE);
    release.pointerId--;

    wheel = press;
    wheel.pointerFlags = POINTER_FLAG_WHEEL;
    wheel.InputData = WHEEL_DELTA;
    send_packet(context, &press, INTERACTION_STATE_IN_INTERACTION);
    hr = ProcessPointerFramesInteractionContext(context, 1, 1, &wheel);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    send_packet(context, &release, INTERACTION_STATE_IDLE);

    release.PerformanceCount += frequency.QuadPart;
    send_packet(context, &press, INTERACTION_STATE_IN_INTERACTION);
    send_packet(context, &release, INTERACTION_STATE_IDLE);
    ok(!callback_count, "Got %u unexpected callbacks.\n", callback_count);
    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
}

static INTERACTION_CONTEXT_OUTPUT callback_outputs[3];
static void *callback_data;
static HINTERACTIONCONTEXT callback_context;
static HRESULT (WINAPI *pOrdinal2505)(HINTERACTIONCONTEXT, UINT64, UINT64, UINT64, UINT64,
        MANIPULATION_TRANSFORM *);
static HRESULT callback_transform_hr;
static MANIPULATION_TRANSFORM callback_transform;

static void CALLBACK test_output_callback(void *data, const INTERACTION_CONTEXT_OUTPUT *output)
{
    callback_data = data;
    if (callback_count < ARRAY_SIZE(callback_outputs))
        callback_outputs[callback_count] = *output;
    if (!callback_count && pOrdinal2505)
    {
        memset(&callback_transform, 0xcc, sizeof(callback_transform));
        callback_transform_hr = pOrdinal2505(callback_context, 1000, 10, 20, 20,
                &callback_transform);
    }
    callback_count++;
}

static void test_ProcessPointerFramesInteractionContext(void)
{
    INTERACTION_CONTEXT_CONFIGURATION configuration =
    {
        INTERACTION_ID_MANIPULATION,
        INTERACTION_CONFIGURATION_FLAG_MANIPULATION |
        INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X |
        INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y,
    };
    POINTER_INFO pointer_info = {0};
    HINTERACTIONCONTEXT context;
    float translation;
    UINT scroll_amount;
    HRESULT hr;

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);
    callback_context = context;
    pOrdinal2505 = (void *)GetProcAddress(GetModuleHandleA("ninput"), (LPCSTR)2505);
    ok(!!pOrdinal2505, "Failed to retrieve the function at ordinal 2505.\n");

    hr = ProcessPointerFramesInteractionContext(NULL, 1, 1, &pointer_info);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);

    hr = ProcessPointerFramesInteractionContext(context, 0, 1, &pointer_info);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = ProcessPointerFramesInteractionContext(context, 1, 0, &pointer_info);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = ProcessPointerFramesInteractionContext(context, 1, 1, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = ProcessPointerFramesInteractionContext(context, 1, 1, &pointer_info);
    ok(hr == E_NOTIMPL, "Got unexpected hr %#lx.\n", hr);

    pointer_info.pointerType = PT_MOUSE;
    pointer_info.pointerFlags = POINTER_FLAG_WHEEL;
    pointer_info.InputData = -WHEEL_DELTA;
    pointer_info.ptPixelLocation.x = 100;
    pointer_info.ptPixelLocation.y = 200;
    pointer_info.ptHimetricLocation.x = 1000;
    pointer_info.ptHimetricLocation.y = 2000;

    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, 0);
    ok(hr == S_OK, "Failed to set property, hr %#lx.\n", hr);
    hr = SetPropertyInteractionContext(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, FALSE);
    ok(hr == S_OK, "Failed to set property, hr %#lx.\n", hr);
    hr = SetInteractionConfigurationInteractionContext(context, 1, &configuration);
    ok(hr == S_OK, "Failed to set configuration, hr %#lx.\n", hr);
    hr = RegisterOutputCallbackInteractionContext(context, NULL, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);
    hr = RegisterOutputCallbackInteractionContext(context, test_output_callback, (void *)0x1234);
    ok(hr == S_OK, "Failed to register callback, hr %#lx.\n", hr);
    hr = SetMouseWheelParameterInteractionContext(context,
            MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y, 100.0f);
    ok(hr == S_OK, "Failed to set mouse wheel parameter, hr %#lx.\n", hr);
    ok(SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &scroll_amount, 0),
            "Failed to get wheel scroll lines, error %lu.\n", GetLastError());

    callback_count = 0;
    callback_data = NULL;
    memset(callback_outputs, 0, sizeof(callback_outputs));
    hr = ProcessPointerFramesInteractionContext(context, 1, 1, &pointer_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(callback_count == 3, "Got %u callbacks.\n", callback_count);
    ok(callback_data == (void *)0x1234, "Got callback data %p.\n", callback_data);
    ok(callback_transform_hr == S_OK, "Got callback transform hr %#lx.\n", callback_transform_hr);
    ok(callback_transform.translationX == 0.0f && callback_transform.translationY == 0.0f &&
            callback_transform.scale == 1.0f && callback_transform.expansion == 0.0f &&
            callback_transform.rotation == 0.0f, "Got callback transform %.8e, %.8e, %.8e, %.8e, %.8e.\n",
            callback_transform.translationX, callback_transform.translationY, callback_transform.scale,
            callback_transform.expansion, callback_transform.rotation);

    translation = (float)pointer_info.InputData * (float)scroll_amount * 100.0f / WHEEL_DELTA;
    ok(translation < 0.0f, "Got unsigned translation %.8e.\n", translation);
    ok(callback_outputs[0].interactionId == INTERACTION_ID_MANIPULATION,
            "Got interaction id %u.\n", callback_outputs[0].interactionId);
    ok(callback_outputs[0].interactionFlags == INTERACTION_FLAG_BEGIN,
            "Got interaction flags %#x.\n", callback_outputs[0].interactionFlags);
    ok(callback_outputs[0].inputType == PT_MOUSE, "Got input type %u.\n",
            (unsigned int)callback_outputs[0].inputType);
    ok(callback_outputs[0].x == 1000.0f && callback_outputs[0].y == 2000.0f,
            "Got position %.8e, %.8e.\n", callback_outputs[0].x, callback_outputs[0].y);
    ok(callback_outputs[0].arguments.manipulation.veolcity.velocityY == translation / 125.0f,
            "Got velocity %.8e.\n", callback_outputs[0].arguments.manipulation.veolcity.velocityY);

    ok(callback_outputs[1].interactionFlags == INTERACTION_FLAG_NONE,
            "Got interaction flags %#x.\n", callback_outputs[1].interactionFlags);
    ok(callback_outputs[1].y == 2000.0f + translation, "Got position %.8e.\n", callback_outputs[1].y);
    ok(callback_outputs[1].arguments.manipulation.delta.translationY == translation,
            "Got delta %.8e.\n", callback_outputs[1].arguments.manipulation.delta.translationY);
    ok(callback_outputs[1].arguments.manipulation.cumulative.translationY == translation,
            "Got cumulative %.8e.\n", callback_outputs[1].arguments.manipulation.cumulative.translationY);

    ok(callback_outputs[2].interactionFlags == INTERACTION_FLAG_END,
            "Got interaction flags %#x.\n", callback_outputs[2].interactionFlags);
    ok(callback_outputs[2].arguments.manipulation.delta.translationY == 0.0f,
            "Got delta %.8e.\n", callback_outputs[2].arguments.manipulation.delta.translationY);
    ok(callback_outputs[2].arguments.manipulation.cumulative.translationY == translation,
            "Got cumulative %.8e.\n", callback_outputs[2].arguments.manipulation.cumulative.translationY);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_ResetInteractionContext(void)
{
    INTERACTION_CONTEXT_CONFIGURATION configuration =
    {
        INTERACTION_ID_MANIPULATION,
        INTERACTION_CONFIGURATION_FLAG_MANIPULATION |
        INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y,
    };
    HINTERACTIONCONTEXT context;
    float value;
    HRESULT hr;

    hr = ResetInteractionContext(NULL);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    hr = SetInteractionConfigurationInteractionContext(context, 1, &configuration);
    ok(hr == S_OK, "Failed to set configuration, hr %#lx.\n", hr);
    hr = SetMouseWheelParameterInteractionContext(context,
            MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y, 42.0f);
    ok(hr == S_OK, "Failed to set mouse wheel parameter, hr %#lx.\n", hr);

    hr = ResetInteractionContext(context);
    ok(hr == S_OK, "Failed to reset context, hr %#lx.\n", hr);

    configuration.enable = INTERACTION_CONFIGURATION_FLAG_MAX;
    hr = GetInteractionConfigurationInteractionContext(context, 1, &configuration);
    ok(hr == S_OK, "Failed to get configuration, hr %#lx.\n", hr);
    ok(configuration.enable == INTERACTION_CONFIGURATION_FLAG_NONE,
            "Got unexpected flags %#x.\n", configuration.enable);

    value = 42.0f;
    hr = GetMouseWheelParameterInteractionContext(context,
            MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y, &value);
    ok(hr == S_OK, "Failed to get mouse wheel parameter, hr %#lx.\n", hr);
    ok(value == 16.0f, "Got unexpected value %.8e.\n", value);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_ordinal_2502(void)
{
    static HRESULT (WINAPI *pOrdinal2502)(void *, void *, void *);
    HINTERACTIONCONTEXT context;
    HMODULE module;
    HRESULT hr;

    module = GetModuleHandleA("ninput");
    pOrdinal2502 = (void *)GetProcAddress(module, (LPCSTR)2502);
    ok(!!pOrdinal2502, "Failed to retrieve the function at ordinal 2502.\n");

    hr = pOrdinal2502(NULL, NULL, NULL);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);

    hr = pOrdinal2502(context, NULL, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

static void test_ordinal_2505(void)
{
    MANIPULATION_TRANSFORM transform;
    HINTERACTIONCONTEXT context;
    HRESULT hr;

    pOrdinal2505 = (void *)GetProcAddress(GetModuleHandleA("ninput"), (LPCSTR)2505);
    ok(!!pOrdinal2505, "Failed to retrieve the function at ordinal 2505.\n");

    hr = CreateInteractionContext(&context);
    ok(hr == S_OK, "Failed to create context, hr %#lx.\n", hr);
    hr = pOrdinal2505(NULL, 1000, 10, 20, 20, &transform);
    ok(hr == E_HANDLE, "Got unexpected hr %#lx.\n", hr);
    hr = pOrdinal2505(context, 1000, 10, 20, 20, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);
    hr = pOrdinal2505(context, 0, 10, 20, 20, &transform);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = pOrdinal2505(context, 1000, 10, 20, 19, &transform);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    hr = pOrdinal2505(context, 1000, 10, 20, 20, &transform);
    ok(hr == 0x8000000e, "Got unexpected hr %#lx.\n", hr);
    hr = DestroyInteractionContext(context);
    ok(hr == S_OK, "Failed to destroy context, hr %#lx.\n", hr);
}

START_TEST(ninput)
{
    test_context();
    test_properties();
    test_mouse_wheel_parameters();
    test_configuration();
    test_BufferPointerPacketsInteractionContext();
    test_GetStateInteractionContext();
    test_ProcessBufferedPacketsInteractionContext();
    test_buffered_tap();
    test_ProcessPointerFramesInteractionContext();
    test_ResetInteractionContext();
    test_ordinal_2502();
    test_ordinal_2505();
}
