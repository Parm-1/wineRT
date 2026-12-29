/*
 * UxTheme animation storyboards and timing functions
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "vfwmsgs.h"
#include "uxtheme.h"
#include "vssym32.h"
#include "uxthemedll.h"
#include "msstyles.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(uxtheme);

/* Public Aero timing function IDs are sparse. Zero entries have type TTFT_UNDEFINED. */
static const TA_CUBIC_BEZIER timing_functions[] =
{
    [ 1] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 1.0f, 1.0f},
    [ 2] = {{TTFT_CUBIC_BEZIER}, 0.25f, 0.1f, 0.25f, 1.0f},
    [ 3] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 0.58f, 1.0f},
    [ 4] = {{TTFT_CUBIC_BEZIER}, 0.1f, 0.9f, 0.2f, 1.0f},
    [ 5] = {{TTFT_CUBIC_BEZIER}, 0.1f, 0.25f, 0.75f, 0.9f},
    [ 6] = {{TTFT_CUBIC_BEZIER}, 0.11f, 0.5f, 0.24f, 0.96f},
    [ 7] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 0.0f, 1.0f},
    [49] = {{TTFT_CUBIC_BEZIER}, 0.25f, 0.1f, 0.9f, 0.75f},
    [50] = {{TTFT_CUBIC_BEZIER}, 0.1f, 0.25f, 0.75f, 1.0f},
    [51] = {{TTFT_CUBIC_BEZIER}, 0.25f, 0.5f, 0.5f, 1.0f},
    [52] = {{TTFT_CUBIC_BEZIER}, 0.35f, 2.2f, 0.5f, 1.0f},
    [53] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 1.0f, 1.0f},
    [54] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.5f, 0.5f, 1.0f},
    [58] = {{TTFT_CUBIC_BEZIER}, 0.18f, 0.7f, 0.6f, 1.0f},
    [59] = {{TTFT_CUBIC_BEZIER}, 0.42f, 0.47f, 0.3f, 0.95f},
    [60] = {{TTFT_CUBIC_BEZIER}, 0.41f, 0.52f, 0.0f, 0.94f},
    [61] = {{TTFT_CUBIC_BEZIER}, 0.17f, 0.55f, 0.3f, 0.95f},
    [62] = {{TTFT_CUBIC_BEZIER}, 0.3f, 0.34f, 0.56f, 0.79f},
    [63] = {{TTFT_CUBIC_BEZIER}, 0.41f, 0.52f, 0.6f, 1.4f},
    [64] = {{TTFT_CUBIC_BEZIER}, 0.4f, 1.0f, 0.6f, 1.8f},
    [65] = {{TTFT_CUBIC_BEZIER}, 0.84f, 0.21f, 0.82f, 0.72f},
    [66] = {{TTFT_CUBIC_BEZIER}, 0.33f, 0.0f, 0.67f, 1.0f},
    [67] = {{TTFT_CUBIC_BEZIER}, 0.4f, 0.0f, 0.67f, 1.0f},
    [68] = {{TTFT_CUBIC_BEZIER}, 0.17f, 0.17f, 0.67f, 1.0f},
    [69] = {{TTFT_CUBIC_BEZIER}, 0.7f, 0.1f, 1.0f, 0.2f},
    [70] = {{TTFT_CUBIC_BEZIER}, 1.0f, 0.0f, 1.0f, 1.0f},
    [71] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 0.0f, 1.0f},
    [72] = {{TTFT_CUBIC_BEZIER}, 1.0f, 1.0f, 0.0f, 1.0f},
    [73] = {{TTFT_CUBIC_BEZIER}, 1.0f, 0.0f, 1.0f, 1.0f},
    [74] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 0.0f, 1.0f},
    [75] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 0.0f, 1.0f},
    [76] = {{TTFT_CUBIC_BEZIER}, 0.55f, 0.0f, 1.0f, 1.0f},
    [77] = {{TTFT_CUBIC_BEZIER}, 0.55f, 0.55f, 0.0f, 1.0f},
    [78] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 0.0f, 1.0f},
    [79] = {{TTFT_CUBIC_BEZIER}, 1.0f, 0.0f, 1.0f, 1.0f},
    [80] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.0f, 0.0f, 0.45f},
    [81] = {{TTFT_CUBIC_BEZIER}, 0.55f, 0.0f, 0.0f, 1.0f},
    [82] = {{TTFT_CUBIC_BEZIER}, 0.85f, 0.0f, 0.0f, 1.0f},
    [83] = {{TTFT_CUBIC_BEZIER}, 0.75f, 0.0f, 0.0f, 1.0f},
    [84] = {{TTFT_CUBIC_BEZIER}, 1.0f, 0.0f, 1.0f, 1.0f},
    [85] = {{TTFT_CUBIC_BEZIER}, 0.8f, 0.0f, 0.0f, 1.0f},
    [86] = {{TTFT_CUBIC_BEZIER}, 0.0f, 0.9f, 0.0f, 1.0f},
};

union animation_transform
{
    TA_TRANSFORM_2D move;
    TA_TRANSFORM_OPACITY opacity;
};

struct animation
{
    int storyboard, target;
    DWORD flags, delay, delay_cap, zorder, count;
    union animation_transform transforms[3];
};

#define TRANSLATE(curve, start, duration, flags, ...) \
    { .move = {{TATT_TRANSLATE_2D, curve, start, duration, flags}, __VA_ARGS__} }
#define SCALE(curve, start, duration, flags, ...) \
    { .move = {{TATT_SCALE_2D, curve, start, duration, flags}, __VA_ARGS__} }
#define OPACITY(curve, start, duration, flags, opacity_value, initial) \
    { .opacity = {{TATT_OPACITY, curve, start, duration, flags}, opacity_value, initial} }

/* Keep each target's properties and ordered transforms together. Times are in ms. */
static const struct animation animations[] =
{
    { 1, 1, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 1, 1, {
        TRANSLATE(4, 0, 367, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 1, 2, TAPF_NONE, 0, 10000, 0, 1, {
        OPACITY(4, 200, 167, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    { 2, 1, TAPF_NONE, 0, 10000, 0, 1, {
        OPACITY(4, 0, 167, TATF_NONE, 0.0f, 0.0f),
    }},
    { 2, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 1, 1, {
        TRANSLATE(4, 167, 367, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 3, 1, TAPF_HASSTAGGER | TAPF_ALLOWCOLLECTION, 33, 250, 0, 1, {
        TRANSLATE(4, 0, 367, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 4, 1, TAPF_NONE, 0, 10000, 0, 1, {
        OPACITY(1, 0, 167, TATF_NONE, 1.0f, 0.0f),
    }},
    { 5, 1, TAPF_NONE, 0, 10000, 0, 1, {
        OPACITY(1, 0, 167, TATF_NONE, 0.0f, 0.0f),
    }},
    { 6, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 3, 2, {
        SCALE(4, 240, 120, TATF_HASINITIALVALUES | TATF_HASORIGINVALUES, 1.0f, 1.0f, 0.85f, 0.85f, 0.5f, 0.5f),
        OPACITY(1, 240, 120, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    { 6, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 2, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 7, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 2, 2, {
        SCALE(6, 0, 120, TATF_HASORIGINVALUES, 0.85f, 0.85f, 0.0f, 0.0f, 0.5f, 0.5f),
        OPACITY(1, 0, 120, TATF_NONE, 0.0f, 0.0f),
    }},
    { 7, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 3, 1, {
        TRANSLATE(4, 60, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 8, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 3, 2, {
        SCALE(4, 166, 333, TATF_HASINITIALVALUES | TATF_HASORIGINVALUES, 1.0f, 1.0f, 0.9f, 0.9f, 0.5f, 0.5f),
        OPACITY(1, 166, 333, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    { 8, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 2, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 8, 3, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 1, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 8, 4, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 9, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 2, {
        SCALE(6, 0, 100, TATF_HASORIGINVALUES, 0.9f, 0.9f, 0.0f, 0.0f, 0.5f, 0.5f),
        OPACITY(1, 0, 100, TATF_NONE, 0.0f, 0.0f),
    }},
    { 9, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 3, 1, {
        TRANSLATE(4, 0, 333, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 9, 3, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 2, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    { 9, 4, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 1, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {10, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 3, 1, {
        OPACITY(1, 240, 117, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    {10, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 2, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {10, 3, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 1, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {10, 4, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {11, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        OPACITY(1, 0, 93, TATF_NONE, 0.0f, 0.0f),
    }},
    {11, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 3, 1, {
        TRANSLATE(4, 60, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {11, 3, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 2, 1, {
        TRANSLATE(4, 60, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {11, 4, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 1, 1, {
        TRANSLATE(4, 60, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {12, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 3, 1, {
        OPACITY(1, 240, 117, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    {12, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 2, 1, {
        TRANSLATE(4, 0, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {13, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 2, 1, {
        OPACITY(1, 0, 93, TATF_NONE, 0.0f, 0.0f),
    }},
    {13, 2, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 3, 1, {
        TRANSLATE(4, 60, 400, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {14, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 367, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {15, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 550, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {16, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 367, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {17, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 550, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {18, 1, TAPF_ISRTLAWARE, 0, 10000, 0, 2, {
        OPACITY(1, 83, 83, TATF_HASINITIALVALUES, 1.0f, 0.0f),
        TRANSLATE(4, 0, 367, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {19, 1, TAPF_NONE, 0, 10000, 0, 1, {
        OPACITY(1, 0, 83, TATF_NONE, 0.0f, 0.0f),
    }},
    {20, 1, TAPF_HASPERSPECTIVE, 0, 10000, 0, 1, {
        SCALE(4, 0, 167, TATF_HASORIGINVALUES, 0.975f, 0.975f, 0.0f, 0.0f, 0.5f, 0.5f),
    }},
    {21, 1, TAPF_HASPERSPECTIVE, 0, 10000, 0, 1, {
        SCALE(4, 0, 167, TATF_HASORIGINVALUES, 1.0f, 1.0f, 0.0f, 0.0f, 0.5f, 0.5f),
    }},
    {22, 1, TAPF_NONE, 0, 10000, 1, 2, {
        SCALE(4, 0, 240, TATF_HASORIGINVALUES, 1.05f, 1.05f, 0.0f, 0.0f, 0.5f, 0.5f),
        OPACITY(4, 0, 240, TATF_NONE, 0.65f, 0.0f),
    }},
    {22, 2, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        SCALE(4, 0, 240, TATF_HASORIGINVALUES, 0.95f, 0.95f, 0.0f, 0.0f, 0.5f, 0.5f),
    }},
    {23, 1, TAPF_NONE, 0, 10000, 1, 3, {
        SCALE(4, 0, 500, TATF_HASORIGINVALUES, 1.0f, 1.0f, 0.0f, 0.0f, 0.5f, 0.5f),
        OPACITY(4, 0, 500, TATF_NONE, 1.0f, 0.0f),
        TRANSLATE(4, 0, 500, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {23, 2, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        SCALE(4, 0, 500, TATF_HASORIGINVALUES, 1.0f, 1.0f, 0.0f, 0.0f, 0.5f, 0.5f),
    }},
    {24, 1, TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 0, 10000, 1, 2, {
        TRANSLATE(4, 0, 500, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
        OPACITY(4, 50, 170, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    {24, 2, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        OPACITY(1, 0, 50, TATF_NONE, 0.0f, 0.0f),
    }},
    {25, 1, TAPF_NONE, 0, 10000, 0, 0},
    {25, 2, TAPF_ISRTLAWARE, 0, 10000, 1, 1, {
        TRANSLATE(4, 0, 250, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {25, 3, TAPF_NONE, 0, 10000, 2, 1, {
        OPACITY(1, 0, 50, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    {25, 4, TAPF_NONE, 0, 10000, 3, 1, {
        SCALE(4, 0, 200, TATF_HASORIGINVALUES, 1.05f, 1.05f, 0.0f, 0.0f, 0.5f, 0.5f),
    }},
    {26, 1, TAPF_NONE, 0, 10000, 0, 0},
    {26, 2, TAPF_ISRTLAWARE, 0, 10000, 1, 1, {
        TRANSLATE(4, 0, 250, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {26, 3, TAPF_NONE, 0, 10000, 2, 1, {
        OPACITY(1, 0, 50, TATF_NONE, 0.0f, 0.0f),
    }},
    {26, 4, TAPF_NONE, 0, 10000, 3, 1, {
        SCALE(4, 0, 100, TATF_HASINITIALVALUES | TATF_HASORIGINVALUES, 1.0f, 1.0f, 1.05f, 1.05f, 0.5f, 0.5f),
    }},
    {27, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 200, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {28, 1, TAPF_ALLOWCOLLECTION, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 200, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {29, 1, TAPF_ISRTLAWARE, 0, 10000, 0, 2, {
        TRANSLATE(4, 0, 300, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
        SCALE(4, 0, 300, TATF_HASORIGINVALUES, 1.0f, 1.0f, 0.0f, 0.0f, 0.5f, 0.5f),
    }},
    {29, 2, TAPF_ISRTLAWARE, 0, 10000, 1, 1, {
        OPACITY(4, 0, 300, TATF_NONE, 1.0f, 0.0f),
    }},
    {30, 1, TAPF_ISRTLAWARE, 0, 10000, 0, 2, {
        TRANSLATE(4, 0, 300, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
        SCALE(4, 0, 300, TATF_HASORIGINVALUES, 1.0f, 1.0f, 0.0f, 0.0f, 0.5f, 0.5f),
    }},
    {30, 2, TAPF_ISRTLAWARE, 0, 10000, 1, 1, {
        OPACITY(4, 0, 300, TATF_NONE, 0.0f, 0.0f),
    }},
    {31, 1, TAPF_ISRTLAWARE, 0, 10000, 0, 1, {
        TRANSLATE(4, 0, 300, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {32, 1, TAPF_HASSTAGGER | TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 35, 333, 0, 2, {
        TRANSLATE(4, 0, 667, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
        OPACITY(4, 0, 667, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    {33, 1, TAPF_HASSTAGGER | TAPF_ISRTLAWARE | TAPF_ALLOWCOLLECTION, 83, 333, 0, 2, {
        TRANSLATE(4, 83, 1000, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
        OPACITY(4, 83, 330, TATF_HASINITIALVALUES, 1.0f, 0.0f),
    }},
    {33, 2, TAPF_NONE, 0, 10000, 0, 1, {
        OPACITY(4, 0, 160, TATF_NONE, 0.0f, 0.0f),
    }},
    {34, 1, TAPF_NONE, 0, 10000, 0, 1, {
        OPACITY(1, 0, 167, TATF_NONE, 1.0f, 0.0f),
    }},
    {34, 2, TAPF_NONE, 0, 10000, 1, 1, {
        OPACITY(1, 0, 167, TATF_NONE, 0.0f, 0.0f),
    }},
    {35, 1, TAPF_ISRTLAWARE, 0, 10000, 1, 1, {
        TRANSLATE(4, 0, 2000, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {36, 1, TAPF_ISRTLAWARE, 0, 10000, 5, 2, {
        OPACITY(4, 0, 367, TATF_HASINITIALVALUES, 1.0f, 0.0f),
        TRANSLATE(4, 0, 1333, TATF_TARGETVALUES_USER, 0.0f, 0.0f),
    }},
    {36, 2, TAPF_NONE, 0, 10000, 4, 0},
};

#undef TRANSLATE
#undef SCALE
#undef OPACITY

static const struct animation *find_animation(int storyboard, int target)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(animations); i++)
        if (animations[i].storyboard == storyboard && animations[i].target == target)
            return &animations[i];
    return NULL;
}

static HRESULT copy_animation_data(void *buffer, DWORD size, DWORD *size_out, const void *data, DWORD length)
{
    *size_out = length;
    if (!buffer || size < length) return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    memcpy(buffer, data, length);
    return S_OK;
}

/***********************************************************************
 *      GetThemeAnimationProperty                       (UXTHEME.@)
 */
HRESULT WINAPI GetThemeAnimationProperty(HTHEME theme, int storyboard, int target,
        TA_PROPERTY property, void *value, DWORD size, DWORD *size_out)
{
    const struct animation *animation;
    const float factor = 1.0f;
    DWORD result;
    HRESULT hr;

    TRACE("theme %p, storyboard %d, target %d, property %d, value %p, size %lu, size_out %p.\n",
            theme, storyboard, target, property, value, size, size_out);

    if (!theme || !size_out) return E_INVALIDARG;
    if (FAILED(hr = MSSTYLES_ValidateThemeClass(theme, L"Animations")))
    {
        if (hr == E_PROP_ID_UNSUPPORTED) *size_out = sizeof(DWORD);
        return hr;
    }
    if (property < TAP_FLAGS || property > TAP_ZORDER)
    {
        *size_out = 0;
        return E_INVALIDARG;
    }

    *size_out = sizeof(DWORD);
    if (!(animation = find_animation(storyboard, target))) return E_PROP_ID_UNSUPPORTED;
    switch (property)
    {
    case TAP_FLAGS:              result = animation->flags; break;
    case TAP_TRANSFORMCOUNT:     result = animation->count; break;
    case TAP_STAGGERDELAY:       result = animation->delay; break;
    case TAP_STAGGERDELAYCAP:    result = animation->delay_cap; break;
    case TAP_STAGGERDELAYFACTOR: return copy_animation_data(value, size, size_out, &factor, sizeof(factor));
    case TAP_ZORDER:             result = animation->zorder; break;
    default:                     return E_INVALIDARG;
    }
    return copy_animation_data(value, size, size_out, &result, sizeof(result));
}

/***********************************************************************
 *      GetThemeAnimationTransform                      (UXTHEME.@)
 */
HRESULT WINAPI GetThemeAnimationTransform(HTHEME theme, int storyboard, int target, DWORD index,
        TA_TRANSFORM *transform, DWORD size, DWORD *size_out)
{
    const union animation_transform *entry;
    const struct animation *animation;
    HRESULT hr;

    TRACE("theme %p, storyboard %d, target %d, index %lu, transform %p, size %lu, size_out %p.\n",
            theme, storyboard, target, index, transform, size, size_out);

    if (!theme || !size_out || (!transform && size)) return E_INVALIDARG;
    if (FAILED(hr = MSSTYLES_ValidateThemeClass(theme, L"Animations"))) return hr;
    if (!(animation = find_animation(storyboard, target))) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (index >= animation->count) return E_INVALIDARG;

    entry = &animation->transforms[index];
    if (entry->move.header.eTransformType == TATT_OPACITY)
        return copy_animation_data(transform, size, size_out, &entry->opacity, sizeof(entry->opacity));
    return copy_animation_data(transform, size, size_out, &entry->move, sizeof(entry->move));
}

/***********************************************************************
 *      GetThemeTimingFunction                          (UXTHEME.@)
 */
HRESULT WINAPI GetThemeTimingFunction(HTHEME theme, int id, TA_TIMINGFUNCTION *function, DWORD size, DWORD *size_out)
{
    HRESULT hr;

    TRACE("theme %p, id %d, function %p, size %lu, size_out %p.\n", theme, id, function, size, size_out);

    if (!theme || !size_out || (!function && size)) return E_INVALIDARG;
    if (FAILED(hr = MSSTYLES_ValidateThemeClass(theme, L"TimingFunction"))) return hr;
    if (id < 0 || id >= ARRAY_SIZE(timing_functions) || !timing_functions[id].header.eTimingFunctionType)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    return copy_animation_data(function, size, size_out, &timing_functions[id], sizeof(timing_functions[id]));
}
