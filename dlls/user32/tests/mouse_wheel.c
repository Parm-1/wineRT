/*
 * Mouse wheel message coordinates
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

static LRESULT hit_test = HTCLIENT;
static unsigned int hit_test_queries;
static BOOL recording;
static unsigned int received;
static UINT received_message;
static WPARAM received_wparam;
static LPARAM received_lparam;

static LRESULT CALLBACK wheel_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCHITTEST)
    {
        hit_test_queries++;
        return hit_test;
    }
    if (recording)
    {
        received++;
        received_message = message;
        received_wparam = wparam;
        received_lparam = lparam;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static BOOL receive_input(HWND hwnd, ULONG_PTR marker)
{
    DWORD start = GetTickCount(), elapsed;
    MSG msg;

    while ((elapsed = GetTickCount() - start) < 2000)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            recording = msg.hwnd == hwnd && (ULONG_PTR)GetMessageExtraInfo() == marker;
            DispatchMessageW(&msg);
            recording = FALSE;
            if (received) return TRUE;
        }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 2000 - elapsed, QS_ALLINPUT);
    }
    return FALSE;
}

START_TEST(mouse_wheel)
{
    static const struct
    {
        DWORD flags;
        UINT message;
        int delta;
        LRESULT hittest;
        BOOL capture;
    } cases[] =
    {
        {MOUSEEVENTF_WHEEL,  WM_MOUSEWHEEL,   WHEEL_DELTA, HTCLIENT,  FALSE},
        {MOUSEEVENTF_HWHEEL, WM_MOUSEHWHEEL,  WHEEL_DELTA, HTCLIENT,  FALSE},
        {MOUSEEVENTF_HWHEEL, WM_MOUSEHWHEEL, -WHEEL_DELTA, HTCLIENT,  FALSE},
        {MOUSEEVENTF_WHEEL,  WM_MOUSEWHEEL,   WHEEL_DELTA, HTCAPTION, FALSE},
        {MOUSEEVENTF_HWHEEL, WM_MOUSEHWHEEL,  WHEEL_DELTA, HTCAPTION, FALSE},
        {MOUSEEVENTF_HWHEEL, WM_MOUSEHWHEEL,  WHEEL_DELTA, HTCAPTION, TRUE},
        {MOUSEEVENTF_MOVE,   WM_MOUSEMOVE,             0, HTCLIENT,  FALSE},
    };
    static const WCHAR class_name[] = L"wheel_coordinates_test";
    WNDCLASSW cls = {0};
    POINT old_pos, point, expected;
    BOOL restore_cursor, ret;
    INPUT input = {0};
    HWND hwnd, foreground;
    unsigned int i;
    MSG msg;

    if (LOBYTE(LOWORD(GetVersion())) < 6)
    {
        win_skip("Horizontal wheel messages require Windows Vista or later.\n");
        return;
    }
    restore_cursor = GetCursorPos(&old_pos);
    foreground = GetForegroundWindow();
    cls.lpfnWndProc = wheel_proc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.lpszClassName = class_name;
    ret = RegisterClassW(&cls);
    ok(ret, "RegisterClass failed, error %lu.\n", GetLastError());
    if (!ret) return;
    hwnd = CreateWindowW(class_name, L"Wheel coordinates", WS_POPUP | WS_VISIBLE,
                         160, 160, 320, 320, NULL, NULL, cls.hInstance, NULL);
    ok(!!hwnd, "CreateWindow failed, error %lu.\n", GetLastError());
    if (!hwnd) goto done;
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    if (GetForegroundWindow() != hwnd)
    {
        win_skip("Cannot make the test window foreground.\n");
        goto done;
    }

    for (i = 0; i < ARRAY_SIZE(cases); i++)
    {
        winetest_push_context("case %u", i);
        hit_test = cases[i].hittest;
        ret = SetCursorPos(240, 240);
        ok(ret, "SetCursorPos failed, error %lu.\n", GetLastError());
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (cases[i].capture)
        {
            SetCapture(hwnd);
            ok(GetCapture() == hwnd, "Capture was not acquired.\n");
        }
        received = 0;
        hit_test_queries = 0;
        input.type = INPUT_MOUSE;
        input.mi.dx = cases[i].flags == MOUSEEVENTF_MOVE ? 7 : 0;
        input.mi.dy = cases[i].flags == MOUSEEVENTF_MOVE ? 5 : 0;
        input.mi.dwFlags = cases[i].flags;
        input.mi.mouseData = cases[i].delta;
        input.mi.dwExtraInfo = 0x12340000 + i;
        ret = SendInput(1, &input, sizeof(input));
        ok(ret == 1, "SendInput returned %u, error %lu.\n", ret, GetLastError());
        ret = receive_input(hwnd, input.mi.dwExtraInfo);
        ok(ret, "No tagged input message was dispatched.\n");
        ret = GetCursorPos(&point);
        ok(ret, "GetCursorPos failed, error %lu.\n", GetLastError());
        if (received && ret)
        {
            expected = point;
            if (cases[i].message == WM_MOUSEMOVE) ScreenToClient(hwnd, &expected);
            trace("message %#x, wparam %#Ix, coordinates %d,%d, screen %ld,%ld, "
                  "hit %Id, queries %u, capture %d.\n",
                  received_message, received_wparam, (short)LOWORD(received_lparam),
                  (short)HIWORD(received_lparam), point.x, point.y, hit_test,
                  hit_test_queries, GetCapture() == hwnd);
            ok(received == 1, "Got %u window procedure calls.\n", received);
            ok(received_message == cases[i].message, "Got message %#x, expected %#x.\n",
               received_message, cases[i].message);
            ok((short)LOWORD(received_lparam) == expected.x &&
               (short)HIWORD(received_lparam) == expected.y,
               "Got coordinates %d,%d, expected %ld,%ld.\n", (short)LOWORD(received_lparam),
               (short)HIWORD(received_lparam), expected.x, expected.y);
            if (cases[i].message != WM_MOUSEMOVE)
                ok((short)HIWORD(received_wparam) == cases[i].delta,
                   "Got delta %d, expected %d.\n", (short)HIWORD(received_wparam), cases[i].delta);
        }
        ReleaseCapture();
        winetest_pop_context();
    }

done:
    recording = FALSE;
    ReleaseCapture();
    if (hwnd) DestroyWindow(hwnd);
    UnregisterClassW(class_name, cls.hInstance);
    if (restore_cursor) SetCursorPos(old_pos.x, old_pos.y);
    if (foreground && IsWindow(foreground)) SetForegroundWindow(foreground);
}
