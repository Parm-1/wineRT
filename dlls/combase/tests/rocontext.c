/*
 * WinRT error-context consumer tests
 * Copyright 2026 Parminder Sandhal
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
#define COBJMACROS
#include <wchar.h>
#include "ntstatus.h"
#include "windows.h"
#include "roapi.h"
#include "roerrorapi.h"
#include "wine/test.h"
#include "wine/exception.h"

enum scenario { OBSERVER, WITHOUT_CONTEXT, CAPTURED, TRANSFORMED, HANDED_OFF, EXTERNAL_ARRAY };

/* Independent decoder of Microsoft's documented stowed-exception V2 ABI. */
struct stowed_info
{
    DWORD size, signature;
    HRESULT result;
    DWORD thread_and_form;
    union
    {
        struct { void *address; DWORD word_size, words; void *frames; } binary;
        WCHAR *text;
    } data;
    DWORD nested_type;
    void *nested;
};

C_ASSERT(sizeof(struct stowed_info) == (sizeof(void *) == 8 ? 56 : 40));

static struct child_state
{
    DWORD magic, scenario, report_thread, capture_thread;
    HRESULT capture_status;
    LONG handler_hits;
    void *capture_caller, *external_array;
} child_state;
static IRestrictedErrorInfo *transferred_error;
static void (WINAPI *pRoFailFastWithErrorContextInternal2)(HRESULT, ULONG, void *);

static LONG WINAPI count_handler(EXCEPTION_POINTERS *exception)
{
    InterlockedIncrement(&child_state.handler_hits);
    return EXCEPTION_CONTINUE_SEARCH;
}

static HRESULT DECLSPEC_NOINLINE capture_site(void)
{
    /* This independently records the caller's return address before invoking
     * capture. The reporting call occurs later, at a different call site. */
    if (RtlCaptureStackBackTrace(1, 1, &child_state.capture_caller, NULL) != 1) return E_FAIL;
    child_state.capture_thread = GetCurrentThreadId();
    return RoCaptureErrorContext(E_FAIL);
}

static DWORD WINAPI capture_thread(void *arg)
{
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(hr)) return 1;
    if (!RoOriginateErrorW(E_FAIL, 0, L"worker context")) return 2;
    child_state.capture_status = capture_site();
    hr = GetRestrictedErrorInfo(&transferred_error);
    RoUninitialize();
    return FAILED(child_state.capture_status) || hr != S_OK || !transferred_error;
}

static void run_child(enum scenario scenario)
{
    static WCHAR external_one[] = L"external one", external_two[] = L"external two";
    struct stowed_info supplied[2] = {{0}}, *array[] = {&supplied[0], &supplied[1]};
    HANDLE thread;
    DWORD code;
    HRESULT hr;
    unsigned int i;

    child_state.magic = 0x524f4358;
    child_state.scenario = scenario;
    child_state.report_thread = GetCurrentThreadId();
    child_state.capture_status = S_FALSE;
    if (scenario == OBSERVER)
    {
        DebugBreak();
        ExitProcess(42);
    }
    if (scenario != WITHOUT_CONTEXT && scenario != EXTERNAL_ARRAY)
    {
        hr = RoInitialize(RO_INIT_MULTITHREADED);
        if (FAILED(hr)) ExitProcess(80);
        hr = RoSetErrorReportingFlags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);
        if (FAILED(hr)) ExitProcess(81);
        if (scenario == HANDED_OFF)
        {
            thread = CreateThread(NULL, 0, capture_thread, NULL, 0, NULL);
            if (!thread) ExitProcess(82);
            if (WaitForSingleObject(thread, 15000) != WAIT_OBJECT_0) ExitProcess(83);
            if (!GetExitCodeThread(thread, &code) || code) ExitProcess(84);
            CloseHandle(thread);
            hr = SetRestrictedErrorInfo(transferred_error);
            IRestrictedErrorInfo_Release(transferred_error);
            if (FAILED(hr)) ExitProcess(85);
        }
        else
        {
            if (!RoOriginateErrorW(E_FAIL, 0, L"original context")) ExitProcess(86);
            child_state.capture_status = capture_site();
            if (FAILED(child_state.capture_status)) ExitProcess(87);
            if (scenario == TRANSFORMED && !RoTransformErrorW(E_FAIL, E_INVALIDARG, 0, L"transformed")) ExitProcess(88);
        }
    }
    if (scenario == EXTERNAL_ARRAY)
    {
        for (i = 0; i < ARRAY_SIZE(supplied); ++i)
        {
            supplied[i].size = sizeof(supplied[i]);
            supplied[i].signature = 0x53453032;
            supplied[i].result = i ? E_INVALIDARG : E_FAIL;
            supplied[i].thread_and_form = (GetCurrentThreadId() & ~3u) | 2;
            supplied[i].data.text = i ? external_two : external_one;
        }
        child_state.external_array = array;
    }
    if (!AddVectoredExceptionHandler(1, count_handler)) ExitProcess(89);
    SetUnhandledExceptionFilter(count_handler);
    __TRY
    {
        if (scenario == EXTERNAL_ARRAY)
            pRoFailFastWithErrorContextInternal2(E_FAIL, ARRAY_SIZE(array), array);
        else
            RoFailFastWithErrorContext(scenario == WITHOUT_CONTEXT ? S_OK : scenario == TRANSFORMED ? E_INVALIDARG : E_FAIL);
    }
    __EXCEPT_ALL
    {
        InterlockedIncrement(&child_state.handler_hits);
    }
    __ENDTRY;
    ExitProcess(90); /* Fail-fast must neither return nor enter the handlers. */
}

static BOOL read_remote(HANDLE process, const void *address, void *buffer, SIZE_T size)
{
    SIZE_T received = 0;
    BOOL ret = ReadProcessMemory(process, address, buffer, size, &received);
    ok(ret && received == size, "ReadProcessMemory(%p, %Iu) returned %d, size %Iu, error %lu.\n",
       address, size, ret, received, GetLastError());
    return ret && received == size;
}

static void check_context(HANDLE process, const EXCEPTION_RECORD *record, DWORD report_thread,
                         enum scenario scenario, const struct child_state *state)
{
    struct stowed_info info;
    void *pointers[2], *frames[128];
    WCHAR text[32];
    unsigned int i, j;
    BOOL found;
    HRESULT expected = scenario == WITHOUT_CONTEXT ? S_OK : scenario == TRANSFORMED ? E_INVALIDARG : E_FAIL;

    ok(record->ExceptionCode == STATUS_STOWED_EXCEPTION, "Got exception %#lx.\n", record->ExceptionCode);
    ok(record->ExceptionFlags & EXCEPTION_NONCONTINUABLE, "Got exception flags %#lx.\n", record->ExceptionFlags);
    ok(!!record->ExceptionAddress, "Exception address is NULL.\n");
    ok(record->NumberParameters == 2, "Got parameter count %lu.\n", record->NumberParameters);
    if (record->ExceptionCode != STATUS_STOWED_EXCEPTION || record->NumberParameters != 2) return;

    /* The published debugger ABI puts the pointer array first and count second. */
    ok(record->ExceptionInformation[1] == (scenario == EXTERNAL_ARRAY ? 2 : 1),
       "Got stowed count %Iu.\n", record->ExceptionInformation[1]);
    if (!record->ExceptionInformation[1] || record->ExceptionInformation[1] > ARRAY_SIZE(pointers)) return;
    if (scenario == EXTERNAL_ARRAY)
        ok((void *)record->ExceptionInformation[0] == state->external_array, "Supplied array pointer changed.\n");
    if (!read_remote(process, (void *)record->ExceptionInformation[0], pointers,
                     record->ExceptionInformation[1] * sizeof(*pointers))) return;

    for (i = 0; i < record->ExceptionInformation[1]; ++i)
    {
        if (!read_remote(process, pointers[i], &info, sizeof(info))) continue;
        ok(info.size == sizeof(info), "Got stowed size %lu.\n", info.size);
        ok(info.signature == 0x53453032, "Got stowed signature %#lx.\n", info.signature);
        ok(info.result == (i ? E_INVALIDARG : expected), "Got HRESULT %#lx.\n", info.result);
        ok(!info.nested_type && !info.nested, "Unexpected nested exception %#lx, %p.\n", info.nested_type, info.nested);
        if (info.size != sizeof(info) || info.signature != 0x53453032) continue;
        if (scenario == EXTERNAL_ARRAY)
        {
            ok((info.thread_and_form & 3) == 2, "Got form %lu.\n", info.thread_and_form & 3);
            if (read_remote(process, info.data.text, text, sizeof(L"external one")))
                ok(!wcscmp(text, i ? L"external two" : L"external one"), "Supplied text changed.\n");
            continue;
        }
        ok((info.thread_and_form & 3) == 1, "Got form %lu.\n", info.thread_and_form & 3);
        ok(info.data.binary.word_size == sizeof(void *), "Got trace word size %lu.\n", info.data.binary.word_size);
        ok(info.data.binary.words && info.data.binary.words <= ARRAY_SIZE(frames), "Got trace count %lu.\n", info.data.binary.words);
        if ((info.thread_and_form & 3) != 1 || info.data.binary.word_size != sizeof(void *) ||
            !info.data.binary.words || info.data.binary.words > ARRAY_SIZE(frames)) continue;
        if (!read_remote(process, info.data.binary.frames, frames, info.data.binary.words * sizeof(*frames))) continue;
        ok(info.data.binary.address == frames[0], "Exception address and first frame differ.\n");
        if (scenario == WITHOUT_CONTEXT)
        {
            ok((info.thread_and_form & ~3u) == report_thread, "Fallback thread does not match reporter.\n");
            continue;
        }
        ok(state->capture_status == S_OK && state->capture_caller, "Capture setup failed, hr %#lx, caller %p.\n",
           state->capture_status, state->capture_caller);
        ok((info.thread_and_form & ~3u) == state->capture_thread, "Original capture thread was lost.\n");
        if (scenario == HANDED_OFF)
            ok(state->capture_thread != report_thread, "Handoff did not cross threads.\n");
        found = FALSE;
        for (j = 0; j < info.data.binary.words; ++j)
            if (frames[j] == state->capture_caller) found = TRUE;
        ok(found, "Original capture call site %p is missing from the reported stack.\n", state->capture_caller);
    }
}

static BOOL test_scenario(enum scenario scenario)
{
    char path[MAX_PATH], command[MAX_PATH + 64];
    STARTUPINFOA startup = {sizeof(startup)};
    PROCESS_INFORMATION process;
    struct child_state state;
    DEBUG_EVENT event;
    BYTE *base = NULL;
    ULONGLONG deadline;
    BOOL ret, exited = FALSE, observed = FALSE, fatal = FALSE;
    DWORD status, exit_code = ~0u, length;

    length = GetModuleFileNameA(NULL, path, sizeof(path));
    ok(length && length < sizeof(path), "GetModuleFileName returned %lu.\n", length);
    if (!length || length >= sizeof(path)) return FALSE;
    snprintf(command, sizeof(command), "\"%s\" rocontext child %u", path, scenario);
    ret = CreateProcessA(NULL, command, NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL, NULL, &startup, &process);
    ok(ret, "CreateProcess failed, error %lu.\n", GetLastError());
    if (!ret) return FALSE;
    deadline = GetTickCount64() + 30000;
    while (!exited && GetTickCount64() < deadline)
    {
        if (!WaitForDebugEvent(&event, 1000))
        {
            ok(GetLastError() == ERROR_SEM_TIMEOUT, "WaitForDebugEvent failed, error %lu.\n", GetLastError());
            continue;
        }
        status = DBG_CONTINUE;
        switch (event.dwDebugEventCode)
        {
        case CREATE_PROCESS_DEBUG_EVENT:
            base = event.u.CreateProcessInfo.lpBaseOfImage;
            if (event.u.CreateProcessInfo.hFile) CloseHandle(event.u.CreateProcessInfo.hFile);
            break;
        case LOAD_DLL_DEBUG_EVENT:
            if (event.u.LoadDll.hFile) CloseHandle(event.u.LoadDll.hFile);
            break;
        case EXCEPTION_DEBUG_EVENT:
            if (event.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT ||
                event.u.Exception.ExceptionRecord.ExceptionCode == STATUS_WX86_BREAKPOINT)
            {
                if (scenario == OBSERVER && base && read_remote(process.hProcess,
                    base + ((BYTE *)&child_state - (BYTE *)GetModuleHandleW(NULL)), &state, sizeof(state)))
                    observed |= state.magic == 0x524f4358 && state.scenario == OBSERVER && state.report_thread == event.dwThreadId;
            }
            else
            {
                status = DBG_EXCEPTION_NOT_HANDLED;
                if (!event.u.Exception.dwFirstChance)
                {
                    fatal = TRUE;
                    ok(scenario != OBSERVER, "Observer control received a fatal exception.\n");
                    if (base && read_remote(process.hProcess,
                        base + ((BYTE *)&child_state - (BYTE *)GetModuleHandleW(NULL)), &state, sizeof(state)))
                    {
                        ok(state.magic == 0x524f4358 && state.scenario == scenario, "Child setup marker is invalid.\n");
                        ok(!state.handler_hits, "Fail-fast entered %ld application handlers.\n", state.handler_hits);
                        check_context(process.hProcess, &event.u.Exception.ExceptionRecord, event.dwThreadId, scenario, &state);
                    }
                }
            }
            break;
        case EXIT_PROCESS_DEBUG_EVENT:
            exited = TRUE;
            exit_code = event.u.ExitProcess.dwExitCode;
            break;
        }
        ret = ContinueDebugEvent(event.dwProcessId, event.dwThreadId, status);
        ok(ret, "ContinueDebugEvent failed, error %lu.\n", GetLastError());
        if (!ret) break;
    }
    ok(exited, "Child did not exit within its deadline.\n");
    if (!exited)
    {
        TerminateProcess(process.hProcess, 91);
        deadline = GetTickCount64() + 5000;
        while (GetTickCount64() < deadline && WaitForDebugEvent(&event, 500))
        {
            if (event.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT && event.u.CreateProcessInfo.hFile)
                CloseHandle(event.u.CreateProcessInfo.hFile);
            if (event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && event.u.LoadDll.hFile)
                CloseHandle(event.u.LoadDll.hFile);
            ContinueDebugEvent(event.dwProcessId, event.dwThreadId, DBG_CONTINUE);
            if (event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) break;
        }
    }
    ok(WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0, "Child process remains alive.\n");
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (scenario == OBSERVER)
        ok(observed && !fatal && exit_code == 42, "Observer control failed, observed %d, fatal %d, exit %#lx.\n", observed, fatal, exit_code);
    else
        ok(fatal && exit_code == STATUS_STOWED_EXCEPTION, "Expected fatal stowed exception, got fatal %d, exit %#lx.\n", fatal, exit_code);
    trace("scenario=%u exited=%u fatal=%u code=%#lx\n", scenario, exited, fatal, exit_code);
    return exited && observed && !fatal && exit_code == 42;
}

START_TEST(rocontext)
{
    char **argv;
    unsigned int scenario;
    int argc = winetest_get_mainargs(&argv);

    pRoFailFastWithErrorContextInternal2 = (void *)GetProcAddress(GetModuleHandleW(L"combase.dll"),
                                                              "RoFailFastWithErrorContextInternal2");
    ok(!!pRoFailFastWithErrorContextInternal2, "Internal fail-fast export is absent.\n");
    if (!pRoFailFastWithErrorContextInternal2) return;
    if (argc >= 4 && !strcmp(argv[2], "child"))
    {
        scenario = atoi(argv[3]);
        if (scenario > EXTERNAL_ARRAY) ExitProcess(92);
        run_child(scenario);
        return;
    }
    if (!test_scenario(OBSERVER)) return;
    for (scenario = WITHOUT_CONTEXT; scenario <= EXTERNAL_ARRAY; ++scenario)
    {
        winetest_push_context("scenario %u", scenario);
        test_scenario(scenario);
        winetest_pop_context();
    }
}
