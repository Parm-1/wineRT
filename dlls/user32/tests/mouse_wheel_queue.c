/*
 * Mouse input during a mouse hook callback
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

static UINT hook_message, callback_count, callback_sent;
static INPUT callback_input;
static ULONG_PTR first_marker;

static LRESULT CALLBACK mouse_hook( int code, WPARAM message, LPARAM lparam )
{
    const MOUSEHOOKSTRUCTEX *info = (const MOUSEHOOKSTRUCTEX *)lparam;

    if (code == HC_ACTION && message == hook_message && info->dwExtraInfo == first_marker)
    {
        if (++callback_count == 1)
            callback_sent = SendInput( 1, &callback_input, sizeof(callback_input) );
    }
    return CallNextHookEx( NULL, code, message, lparam );
}

static LRESULT CALLBACK window_proc( HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam )
{
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) return 0;
    return DefWindowProcW( hwnd, message, wparam, lparam );
}

static void test_wheel_queue( HWND hwnd )
{
    static const struct
    {
        DWORD flags;
        UINT message;
        int first_delta, second_delta;
        BOOL callback;
    } cases[] =
    {
        { MOUSEEVENTF_WHEEL,  WM_MOUSEWHEEL,  WHEEL_DELTA,  WHEEL_DELTA / 2, FALSE },
        { MOUSEEVENTF_WHEEL,  WM_MOUSEWHEEL,  WHEEL_DELTA,  WHEEL_DELTA / 2, TRUE },
        { MOUSEEVENTF_HWHEEL, WM_MOUSEHWHEEL, WHEEL_DELTA, -WHEEL_DELTA / 2, TRUE },
    };
    INPUT input[2] = {{0}};
    unsigned int i, count, sent;
    int total, expected;
    DWORD start, elapsed;
    HHOOK hook;
    BOOL ret;
    MSG msg;

    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        winetest_push_context( "case %u", i );
        ret = SetCursorPos( 240, 240 );
        ok( ret, "SetCursorPos failed, error %lu.\n", GetLastError() );
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        SetCapture( hwnd );
        ok( GetCapture() == hwnd, "Capture was not acquired.\n" );

        hook_message = cases[i].message;
        first_marker = 0x56780000 + 2 * i;
        input[0].type = input[1].type = INPUT_MOUSE;
        input[0].mi.dwFlags = input[1].mi.dwFlags = cases[i].flags;
        input[0].mi.mouseData = cases[i].first_delta;
        input[1].mi.mouseData = cases[i].second_delta;
        input[0].mi.dwExtraInfo = first_marker;
        input[1].mi.dwExtraInfo = first_marker + 1;
        callback_input = input[1];
        callback_count = callback_sent = 0;
        hook = NULL;
        if (cases[i].callback)
        {
            hook = SetWindowsHookExW( WH_MOUSE, mouse_hook, NULL, GetCurrentThreadId() );
            ok( !!hook, "SetWindowsHookEx failed, error %lu.\n", GetLastError() );
            if (!hook) goto done;
        }

        count = cases[i].callback ? 1 : 2;
        sent = SendInput( count, input, sizeof(*input) );
        ok( sent == count, "SendInput returned %u, error %lu.\n", sent, GetLastError() );
        total = count = 0;
        expected = cases[i].first_delta + cases[i].second_delta;
        start = GetTickCount();
        for (;;)
        {
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
            {
                ULONG_PTR extra = GetMessageExtraInfo();

                if (msg.hwnd == hwnd && msg.message == hook_message &&
                    (extra == first_marker || extra == first_marker + 1))
                {
                    total += (short)HIWORD(msg.wParam);
                    count++;
                }
                DispatchMessageW( &msg );
            }
            if (total == expected || (elapsed = GetTickCount() - start) >= 2000) break;
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 2000 - elapsed, QS_ALLINPUT );
        }
        if (cases[i].callback)
        {
            ok( callback_count == 1, "Got %u callbacks for the first event.\n", callback_count );
            ok( callback_sent == 1, "Callback SendInput returned %u.\n", callback_sent );
        }
        trace( "%u messages, delta %d, expected %d, callbacks %u, callback SendInput %u.\n",
               count, total, expected, callback_count, callback_sent );
        ok( total == expected, "Got total delta %d, expected %d.\n", total, expected );

done:
        if (hook) UnhookWindowsHookEx( hook );
        ReleaseCapture();
        winetest_pop_context();
    }
}

static void test_mousemove_queue( HWND hwnd )
{
    INPUT input[2] = {{0}};
    unsigned int i, j, count, sent;
    DWORD start, elapsed;
    POINT last, cursor;
    BOOL seen_latest;
    HHOOK hook;
    MSG msg;

    for (i = 0; i < 2; ++i)
    {
        winetest_push_context( "mouse move, callback %u", i );
        ok( SetCursorPos( 180, 180 ), "SetCursorPos failed, error %lu.\n", GetLastError() );
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        SetCapture( hwnd );
        ok( GetCapture() == hwnd, "Capture was not acquired.\n" );

        first_marker = 0x56781000 + 2 * i;
        hook_message = WM_MOUSEMOVE;
        for (j = 0; j < 2; ++j)
        {
            int coordinate = j ? 220 : 200;

            input[j].type = INPUT_MOUSE;
            input[j].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
            input[j].mi.dx = (coordinate * 65536 + 32768) / GetSystemMetrics( SM_CXSCREEN );
            input[j].mi.dy = (coordinate * 65536 + 32768) / GetSystemMetrics( SM_CYSCREEN );
            input[j].mi.dwExtraInfo = first_marker + j;
        }
        callback_input = input[1];
        callback_count = callback_sent = 0;
        hook = i ? SetWindowsHookExW( WH_MOUSE, mouse_hook, NULL, GetCurrentThreadId() ) : NULL;
        if (i)
        {
            ok( !!hook, "SetWindowsHookEx failed, error %lu.\n", GetLastError() );
            if (!hook) goto done;
        }
        sent = SendInput( i ? 1 : 2, input, sizeof(*input) );
        ok( sent == (i ? 1 : 2), "SendInput returned %u, error %lu.\n", sent, GetLastError() );
        last.x = last.y = -1;
        count = 0;
        seen_latest = FALSE;
        start = GetTickCount();
        for (;;)
        {
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
            {
                ULONG_PTR extra = GetMessageExtraInfo();

                if (msg.hwnd == hwnd && msg.message == WM_MOUSEMOVE &&
                    (extra == first_marker || extra == first_marker + 1))
                {
                    last = msg.pt;
                    count++;
                    if (extra == first_marker + 1) seen_latest = TRUE;
                }
                DispatchMessageW( &msg );
            }
            if (seen_latest || (elapsed = GetTickCount() - start) >= 2000) break;
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 2000 - elapsed, QS_ALLINPUT );
        }
        if (i)
        {
            ok( callback_count == 1, "Got %u callbacks for the first event.\n", callback_count );
            ok( callback_sent == 1, "Callback SendInput returned %u.\n", callback_sent );
        }
        cursor.x = cursor.y = -1;
        ok( GetCursorPos( &cursor ), "GetCursorPos failed, error %lu.\n", GetLastError() );
        ok( cursor.x == 220 && cursor.y == 220, "Cursor at %ld,%ld.\n", cursor.x, cursor.y );
        trace( "%u messages, last %ld,%ld, latest seen %d.\n", count, last.x, last.y, seen_latest );
        ok( seen_latest && last.x == 220 && last.y == 220,
            "Latest motion lost: last %ld,%ld, latest seen %d.\n", last.x, last.y, seen_latest );

done:
        if (hook) UnhookWindowsHookEx( hook );
        ReleaseCapture();
        winetest_pop_context();
    }
}

START_TEST(mouse_wheel_queue)
{
    static const WCHAR class_name[] = L"wheel_queue_test";
    WNDCLASSW cls = {0};
    HWND hwnd, foreground;
    BOOL restore_cursor;
    POINT old_pos;
    ATOM atom;

    if (LOBYTE(LOWORD(GetVersion())) < 6)
    {
        win_skip( "Horizontal wheel messages require Windows Vista or later.\n" );
        return;
    }
    foreground = GetForegroundWindow();
    restore_cursor = GetCursorPos( &old_pos );
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleW( NULL );
    cls.lpszClassName = class_name;
    atom = RegisterClassW( &cls );
    ok( !!atom, "RegisterClass failed, error %lu.\n", GetLastError() );
    if (!atom) return;
    hwnd = CreateWindowW( class_name, L"Wheel queue", WS_POPUP | WS_VISIBLE,
                          160, 160, 320, 320, NULL, NULL, cls.hInstance, NULL );
    ok( !!hwnd, "CreateWindow failed, error %lu.\n", GetLastError() );
    if (hwnd)
    {
        SetForegroundWindow( hwnd );
        SetFocus( hwnd );
        if (GetForegroundWindow() != hwnd) win_skip( "Cannot make the test window foreground.\n" );
        else
        {
            test_wheel_queue( hwnd );
            test_mousemove_queue( hwnd );
        }
        DestroyWindow( hwnd );
    }
    UnregisterClassW( class_name, cls.hInstance );
    if (restore_cursor) SetCursorPos( old_pos.x, old_pos.y );
    if (foreground && IsWindow( foreground )) SetForegroundWindow( foreground );
}
