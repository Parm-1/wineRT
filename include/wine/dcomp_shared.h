/* Wine-private DirectComposition shared-resource transport. */
#ifndef __WINE_DCOMP_SHARED_H
#define __WINE_DCOMP_SHARED_H

#define WINE_DCOMP_SHARED_VERSION 1
#define WINE_DCOMP_SHARED_VISUAL 0
#define WINE_DCOMP_SHARED_TARGET 1

struct wine_dcomp_shared_attach
{
    UINT version, role;
    ULONGLONG handle, destroyed_event;
    ULONGLONG resource_id, retained_handle;
    UINT first_binding, reserved;
};

#define WINE_DCOMP_INPUT_VERSION 3
#define WINE_DCOMP_INPUT_RETAIN 0
#define WINE_DCOMP_INPUT_REGIONS 1
#define WINE_DCOMP_INPUT_MAX_REGIONS 4096

struct wine_dcomp_input_region
{
    ULONGLONG sink;
    int left, top, right, bottom;
    float scale[2], offset[2];
};

struct wine_dcomp_input_update
{
    UINT version, operation;
    ULONGLONG handle, hwnd;
    UINT count, topmost;
    /* count wine_dcomp_input_region entries follow this header. */
};

#endif
