/*
 * Pointer information for promoted mouse wheel input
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "wine/test.h"

static BOOL (WINAPI *pEnableMouseInPointer)( BOOL );
static BOOL (WINAPI *pGetPointerInfo)( UINT32, POINTER_INFO * );
static UINT expected_message, received;
static WPARAM received_wparam;
static POINTER_INFO received_info;
static BOOL received_info_valid;
static DWORD received_error;

static LRESULT CALLBACK window_proc( HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam )
{
    if (expected_message && message == expected_message)
    {
        received++;
        received_wparam = wparam;
        memset( &received_info, 0xcc, sizeof(received_info) );
        received_info_valid = pGetPointerInfo( GET_POINTERID_WPARAM(wparam), &received_info );
        received_error = GetLastError();
        return 0;
    }
    return DefWindowProcW( hwnd, message, wparam, lparam );
}

static void test_pointer_wheel( HWND hwnd )
{
    static const struct
    {
        DWORD flags;
        UINT message;
        int delta;
        POINTER_FLAGS buttons, wheel;
        POINTER_BUTTON_CHANGE_TYPE change;
    } cases[] =
    {
        { MOUSEEVENTF_WHEEL, WM_POINTERWHEEL, WHEEL_DELTA, 0, POINTER_FLAG_WHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_WHEEL, WM_POINTERWHEEL, -WHEEL_DELTA, 0, POINTER_FLAG_WHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_HWHEEL, WM_POINTERHWHEEL, WHEEL_DELTA, 0, POINTER_FLAG_HWHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_HWHEEL, WM_POINTERHWHEEL, -WHEEL_DELTA, 0, POINTER_FLAG_HWHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_WHEEL, WM_POINTERWHEEL, -1, 0, POINTER_FLAG_WHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_HWHEEL, WM_POINTERHWHEEL, 1, 0, POINTER_FLAG_HWHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_WHEEL, WM_POINTERWHEEL, WHEEL_DELTA / 4, 0, POINTER_FLAG_WHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_HWHEEL, WM_POINTERHWHEEL, -WHEEL_DELTA / 2, 0, POINTER_FLAG_HWHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_LEFTDOWN, WM_POINTERDOWN, 0, POINTER_FLAG_FIRSTBUTTON, 0, POINTER_CHANGE_FIRSTBUTTON_DOWN },
        { MOUSEEVENTF_WHEEL, WM_POINTERWHEEL, WHEEL_DELTA, POINTER_FLAG_FIRSTBUTTON, POINTER_FLAG_WHEEL, POINTER_CHANGE_NONE },
        { MOUSEEVENTF_LEFTUP, WM_POINTERUP, 0, 0, 0, POINTER_CHANGE_FIRSTBUTTON_UP },
        { MOUSEEVENTF_WHEEL, WM_POINTERWHEEL, -WHEEL_DELTA, 0, POINTER_FLAG_WHEEL, POINTER_CHANGE_NONE },
    };
    const POINTER_FLAGS button_mask = POINTER_FLAG_FIRSTBUTTON | POINTER_FLAG_SECONDBUTTON |
        POINTER_FLAG_THIRDBUTTON | POINTER_FLAG_FOURTHBUTTON | POINTER_FLAG_FIFTHBUTTON;
    INPUT input = {0};
    DWORD start, elapsed;
    unsigned int i;
    BOOL pressed = FALSE;
    UINT sent;
    MSG msg;

    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        winetest_push_context( "case %u", i );
        expected_message = 0;
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        received = 0;
        received_info_valid = FALSE;
        expected_message = cases[i].message;
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = cases[i].flags;
        input.mi.mouseData = cases[i].delta;
        input.mi.dwExtraInfo = 0x67890000 + i;
        sent = SendInput( 1, &input, sizeof(input) );
        ok( sent == 1, "SendInput returned %u, error %lu.\n", sent, GetLastError() );
        if (sent && input.mi.dwFlags == MOUSEEVENTF_LEFTDOWN) pressed = TRUE;
        if (sent && input.mi.dwFlags == MOUSEEVENTF_LEFTUP) pressed = FALSE;
        start = GetTickCount();
        for (;;)
        {
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
            if (received || (elapsed = GetTickCount() - start) >= 2000) break;
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 2000 - elapsed, QS_ALLINPUT );
        }
        ok( received == 1, "Got %u pointer messages.\n", received );
        if (received)
        {
            ok( received_info_valid, "GetPointerInfo failed, error %lu.\n", received_error );
            if (cases[i].wheel)
                ok( (short)HIWORD(received_wparam) == cases[i].delta,
                    "Got message delta %d, expected %d.\n", (short)HIWORD(received_wparam), cases[i].delta );
        }
        if (received && received_info_valid)
        {
            trace( "message %#x, InputData %d, flags %#x, change %u.\n", expected_message,
                   received_info.InputData, received_info.pointerFlags, received_info.ButtonChangeType );
            ok( received_info.pointerType == PT_MOUSE, "Got pointer type %lu.\n", received_info.pointerType );
            ok( received_info.pointerId == GET_POINTERID_WPARAM(received_wparam), "Pointer identifier does not match.\n" );
            ok( received_info.hwndTarget == hwnd, "Got target %p, expected %p.\n", received_info.hwndTarget, hwnd );
            ok( received_info.InputData == cases[i].delta, "Got InputData %d, expected %d.\n",
                received_info.InputData, cases[i].delta );
            ok( (received_info.pointerFlags & button_mask) == cases[i].buttons,
                "Got button flags %#x, expected %#x.\n", received_info.pointerFlags & button_mask, cases[i].buttons );
            ok( (received_info.pointerFlags & (POINTER_FLAG_WHEEL | POINTER_FLAG_HWHEEL)) == cases[i].wheel,
                "Got wheel flags %#x, expected %#x.\n",
                received_info.pointerFlags & (POINTER_FLAG_WHEEL | POINTER_FLAG_HWHEEL), cases[i].wheel );
            ok( received_info.ButtonChangeType == cases[i].change, "Got button change %u, expected %u.\n",
                received_info.ButtonChangeType, cases[i].change );
        }
        expected_message = 0;
        winetest_pop_context();
    }
    if (pressed)
    {
        input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        input.mi.mouseData = 0;
        sent = SendInput( 1, &input, sizeof(input) );
        ok( sent == 1, "Could not release the test button, error %lu.\n", GetLastError() );
    }
    while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
}

START_TEST(mouse_pointer_wheel)
{
    static const WCHAR class_name[] = L"pointer_wheel_test";
    WNDCLASSW cls = {0};
    HMODULE user32 = GetModuleHandleW( L"user32.dll" );
    HWND hwnd, foreground;
    BOOL ret, restore_cursor;
    POINT old_pos;
    ATOM atom;
    MSG msg;

    pEnableMouseInPointer = (void *)GetProcAddress( user32, "EnableMouseInPointer" );
    pGetPointerInfo = (void *)GetProcAddress( user32, "GetPointerInfo" );
    if (!pEnableMouseInPointer || !pGetPointerInfo)
    {
        win_skip( "Mouse pointer input is not available.\n" );
        return;
    }
    ret = pEnableMouseInPointer( TRUE );
    ok( ret, "EnableMouseInPointer failed, error %lu.\n", GetLastError() );
    if (!ret) return;
    foreground = GetForegroundWindow();
    restore_cursor = GetCursorPos( &old_pos );
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleW( NULL );
    cls.lpszClassName = class_name;
    atom = RegisterClassW( &cls );
    ok( !!atom, "RegisterClass failed, error %lu.\n", GetLastError() );
    if (!atom) return;
    hwnd = CreateWindowW( class_name, L"Pointer wheel", WS_POPUP | WS_VISIBLE,
                          160, 160, 320, 320, NULL, NULL, cls.hInstance, NULL );
    ok( !!hwnd, "CreateWindow failed, error %lu.\n", GetLastError() );
    if (hwnd)
    {
        SetForegroundWindow( hwnd );
        SetFocus( hwnd );
        ret = SetCursorPos( 240, 240 );
        ok( ret, "SetCursorPos failed, error %lu.\n", GetLastError() );
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        if (GetForegroundWindow() != hwnd) win_skip( "Cannot make the test window foreground.\n" );
        else test_pointer_wheel( hwnd );
        DestroyWindow( hwnd );
    }
    expected_message = 0;
    ReleaseCapture();
    UnregisterClassW( class_name, cls.hInstance );
    if (restore_cursor) SetCursorPos( old_pos.x, old_pos.y );
    if (foreground && IsWindow( foreground )) SetForegroundWindow( foreground );
}
