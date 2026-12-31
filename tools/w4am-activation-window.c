/* Check a packaged window from a second process.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <windows.h>
#include <appmodel.h>
#include <stdio.h>
#include <stdlib.h>

static HWND wait_for_window( HANDLE process, DWORD pid )
{
    ULONGLONG start = GetTickCount64();
    DWORD owner;
    HWND window;

    do
    {
        window = GetAncestor( GetForegroundWindow(), GA_ROOT );
        if (window && GetWindowThreadProcessId( window, &owner ) && owner == pid &&
            IsWindowVisible( window ) && !IsIconic( window )) return window;
    } while (GetTickCount64() - start < 10000 && WaitForSingleObject( process, 20 ) == WAIT_TIMEOUT);
    return NULL;
}

static BOOL check_window( HANDLE process, DWORD pid )
{
    static const WCHAR package[] = L"WineTest.Metadata_1.2.3.4_neutral__1dd93kt3jvn14";
    const UINT flags = SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT | SMTO_BLOCK;
    WCHAR name[256], path[MAX_PATH];
    UINT32 size = ARRAYSIZE(name);
    DWORD length = ARRAYSIZE(path), code;
    DWORD_PTR result;
    HWND window;
    POINT point;
    RECT rect;

    if (!(window = wait_for_window( process, pid )))
    {
        fprintf( stderr, "No foreground window for activated process %lu.\n", pid );
        return FALSE;
    }
    if (GetPackageFullName( process, &size, name ) || wcscmp( name, package ) ||
        !QueryFullProcessImageNameW( process, 0, path, &length ) ||
        wcsicmp( path, L"C:\\probe\\application.exe" ))
    {
        fputs( "Unexpected package or image for the activated window.\n", stderr );
        return FALSE;
    }
    if (!SendMessageTimeoutW( window, WM_NULL, 0, 0, flags, 1000, &result ) ||
        !GetClientRect( window, &rect ) || IsRectEmpty( &rect ))
    {
        fputs( "No window response or empty client area.\n", stderr );
        return FALSE;
    }
    point.x = rect.right / 2;
    point.y = rect.bottom / 2;
    if (!ClientToScreen( window, &point ) ||
        !SendMessageTimeoutW( window, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y), flags, 1000, &result ) ||
        result != HTCLIENT)
    {
        fputs( "Window failed the client area hit test.\n", stderr );
        return FALSE;
    }
    if (!PostMessageW( window, WM_CLOSE, 0, 0 ) || WaitForSingleObject( process, 10000 ) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess( process, &code ) || code)
    {
        fputs( "Activated window did not close normally.\n", stderr );
        return FALSE;
    }
    return TRUE;
}

int main( int argc, char **argv )
{
    HANDLE process;
    BOOL success;
    DWORD pid;
    char *end;

    if (argc != 2 || !(pid = strtoul( argv[1], &end, 10 )) || *end) return 2;
    if (!(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid )))
    {
        fprintf( stderr, "Failed to open activated process %lu, error %lu.\n", pid, GetLastError() );
        return 1;
    }
    success = check_window( process, pid );
    CloseHandle( process );
    if (!success) return 1;
    printf( "Packaged window for process %lu responded and closed normally.\n", pid );
    return 0;
}
