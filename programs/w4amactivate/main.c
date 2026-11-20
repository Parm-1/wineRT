/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Activation caller for the managed Wine full-trust packaged-app route. */
#define WIN32_LEAN_AND_MEAN
#include <initguid.h>
#define COBJMACROS
#include <stdio.h>
#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>

int __cdecl wmain(int argc, WCHAR **argv)
{
    IApplicationActivationManager *manager = NULL;
    DWORD pid = 0;
    HRESULT hr;
    int status = 1;

    if (argc != 2 || !argv[1][0])
    {
        fputs("Usage: w4amactivate.exe APP_USER_MODEL_ID\n", stderr);
        return 2;
    }

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr))
    {
        fprintf(stderr, "COM initialization failed (0x%08lx).\n", (unsigned long)(DWORD)hr);
        return 1;
    }
    hr = CoCreateInstance(&CLSID_ApplicationActivationManager, NULL, CLSCTX_LOCAL_SERVER,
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
