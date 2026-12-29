/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Activation caller for the managed Wine full-trust packaged-app route. */
#define WIN32_LEAN_AND_MEAN
#include <initguid.h>
#define COBJMACROS
#include <stdio.h>
#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>

static int check_loose(const WCHAR *app_id, const WCHAR *package)
{
    HRESULT (WINAPI *check)(const WCHAR *, const WCHAR *);
    HMODULE shell32;
    HRESULT hr;

    shell32 = LoadLibraryExW(L"shell32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!shell32) hr = HRESULT_FROM_WIN32(GetLastError());
    else
    {
        check = (void *)GetProcAddress(shell32, "__wine_check_loose_package_activation");
        hr = check ? check(app_id, package) : HRESULT_FROM_WIN32(GetLastError());
        FreeLibrary(shell32);
    }
    if (hr != S_OK)
    {
        fprintf(stderr, "Loose package activation check failed (0x%08lx).\n", (unsigned long)(DWORD)hr);
        return 1;
    }
    puts("Loose package activation receipt verified.");
    return 0;
}

int __cdecl wmain(int argc, WCHAR **argv)
{
    IApplicationActivationManager *manager = NULL;
    DWORD pid = 0;
    HRESULT hr;
    int status = 1;

    if (argc == 4 && !wcscmp(argv[1], L"--check-loose") && argv[2][0] && argv[3][0])
        return check_loose(argv[2], argv[3]);

    if (argc != 2 || !argv[1][0] || !wcscmp(argv[1], L"--check-loose"))
    {
        fputs("Usage: w4amactivate.exe APP_USER_MODEL_ID\n"
              "       w4amactivate.exe --check-loose APP_USER_MODEL_ID PACKAGE_FULL_NAME\n", stderr);
        return 2;
    }

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr))
    {
        fprintf(stderr, "COM initialization failed (0x%08lx).\n", (unsigned long)(DWORD)hr);
        return 1;
    }
    /* Wine registers the activation manager in shell32 as an in-process server. */
    hr = CoCreateInstance(&CLSID_ApplicationActivationManager, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IApplicationActivationManager, (void **)&manager);
    if (hr != S_OK || !manager)
    {
        fprintf(stderr, "Could not open the activation manager (0x%08lx).\n", (unsigned long)(DWORD)hr);
        goto done;
    }
    hr = IApplicationActivationManager_ActivateApplication(manager, argv[1], NULL, AO_NONE, &pid);
    if (hr != S_OK)
        fprintf(stderr, "Application activation failed (0x%08lx).\n", (unsigned long)(DWORD)hr);
    else if (!pid)
        fputs("Application activation returned without a process ID.\n", stderr);
    else
    {
        printf("Application activation returned process %lu.\n", (unsigned long)pid);
        status = 0;
    }

done:
    if (manager) IApplicationActivationManager_Release(manager);
    CoUninitialize();
    return status;
}
