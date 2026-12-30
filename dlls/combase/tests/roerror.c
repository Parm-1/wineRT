/*
 * Copyright (c) 2018 Alistair Leslie-Hughes
 * Copyright 2025 Vibhav Pant
 * Copyright 2026 Anna R Békefi
 * Modified 2026-10-23: Reconstruct restricted error tests and strengthen
 * output ownership, lifetime and failure guards.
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
#include <stdarg.h>
#include <wchar.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"
#include "winternl.h"

#include "objbase.h"
#include "roapi.h"
#include "roerrorapi.h"

#include "wine/test.h"
#include "wine/exception.h"

#define EXPECT_REF(obj,ref) _expect_ref((IUnknown*)obj, ref, __LINE__)
static void _expect_ref(IUnknown* obj, ULONG ref, int line)
{
    ULONG rc;
    IUnknown_AddRef(obj);
    rc = IUnknown_Release(obj);
    ok_(__FILE__,line)(rc == ref, "expected refcount %ld, got %ld\n", ref, rc);
}

static void (WINAPI *pRoClearError)(void);

#define set_error_reporting_flags(f) set_error_reporting_flags_(__LINE__, f)
static void set_error_reporting_flags_(int line, UINT32 flags)
{
    UINT32 new_flags = ~flags;
    HRESULT hr;

    hr = RoSetErrorReportingFlags(flags);
    ok_(__FILE__, line)(hr == S_OK, "RoSetErrorReportingFlags failed, hr %#lx.\n", hr);
    hr = RoGetErrorReportingFlags(&new_flags);
    ok_(__FILE__, line)(hr == S_OK, "RoGetErrorReportingFlags failed, hr %#lx.\n", hr);
    ok_(__FILE__, line)(new_flags == flags, "Got unexpected flags %#x != %#x.\n", new_flags, flags);
}

static void test_GetRestrictedErrorInfo(void)
{
    IRestrictedErrorInfo *r_info = NULL, *r_info2 = NULL;
    ICreateErrorInfo *create_info;
    IErrorInfo *info;
    ULONG count;
    HRESULT hr;
    BOOL ret;

    /* Clear the current error object, if any. */
    hr = SetErrorInfo(0, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);

    /* The ICreateErrorInfo object returned by CreateErrorInfo does not supoprt IRestrictedErrorInfo. */
    hr = CreateErrorInfo(&create_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = ICreateErrorInfo_QueryInterface(create_info, &IID_IErrorInfo, (void **)&info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ICreateErrorInfo_Release(create_info);
    hr = SetErrorInfo(0, info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    /* GetRestrictedErrorInfo should return S_FALSE if the error object does not support IRestrictedErrorInfo. */
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);
    /* Nonetheless, GetRestrictedErrorInfo will still clear the current error. */
    count = IErrorInfo_Release(info);
    ok(count == 0, "Got unexpected count %lu.\n", count);
    hr = GetErrorInfo(0, &info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);
    if (hr == S_OK) IErrorInfo_Release(info);

    /* IRestrictedErrorInfo objects can only be created by the Ro* error reporting methods. */
    ret = RoOriginateError(E_INVALIDARG, NULL);
    ok(ret, "RoOriginateError failed.\n");
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (hr != S_OK || !r_info) return;
    hr = IRestrictedErrorInfo_QueryInterface(r_info, &IID_IErrorInfo, (void **)&info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IRestrictedErrorInfo_Release(r_info);
    hr = SetErrorInfo(0, info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IErrorInfo_Release(info);
    hr = GetRestrictedErrorInfo(&r_info2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(r_info2 == r_info, "Got unexpected r_info2 %p != %p.\n", r_info2, r_info);
    if (hr != S_OK || !r_info2) return;
    count = IRestrictedErrorInfo_Release(r_info2);
    ok(count == 0, "Got unexpected count %lu.\n", count);
}

/* Return the system-supplied description of an HRESULT code. If there isn't one, we only check whether error
 * descriptions are not empty strings. */
static BOOL get_hresult_message(HRESULT code, WCHAR *buf, ULONG len)
{
    return !!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM, NULL, code, 0, buf, len, NULL);
}

#define test_IRestrictedErrorInfo(info, code, rest_desc, ref) \
    test_IRestrictedErrorInfo_(__LINE__, info, code, rest_desc, ref)
static void test_IRestrictedErrorInfo_(int line, IRestrictedErrorInfo *r_info, HRESULT exp_code,
                                       const WCHAR *exp_rest_desc, const WCHAR *exp_ref)
{
    BSTR desc = NULL, rest_desc = NULL, sid = (BSTR)0xdeadbeef, ref = NULL, str;
    BSTR desc2 = NULL, rest_desc2 = NULL, sid2 = NULL;
    GUID guid = IID_IUnknown;
    HRESULT hr, code = S_OK;
    WCHAR default_msg[513];
    BOOL have_default_msg;
    const WCHAR *str2;
    IErrorInfo *info;
    ULONG count, ctx;

    have_default_msg = get_hresult_message(exp_code, default_msg, ARRAY_SIZE(default_msg));

    hr = IRestrictedErrorInfo_GetErrorDetails(r_info, &desc, &code, &rest_desc, &sid);
    ok_(__FILE__, line)(hr == S_OK, "GetErrorDetails failed, hr %#lx.\n", hr);
    ok_(__FILE__, line)(sid != (BSTR)0xdeadbeef, "GetErrorDetails did not write the SID output.\n");
    if (sid != (BSTR)0xdeadbeef) SysFreeString(sid);
    if (have_default_msg)
        ok_(__FILE__, line)(desc && !wcscmp(desc, default_msg), "Got desc %s != %s.\n", debugstr_w(desc),
                            debugstr_w(default_msg));
    else
        ok_(__FILE__, line)(desc && wcslen(desc), "Got desc %s.\n", debugstr_w(desc));
    ok_(__FILE__, line)(code == exp_code, "Got unexpected code %#lx.\n", code);
    if (exp_rest_desc || have_default_msg)
    {
        str2 = exp_rest_desc ? exp_rest_desc : default_msg;
        ok_(__FILE__, line)(rest_desc && !wcscmp(rest_desc, str2), "Got rest_desc %s != %s.\n", debugstr_w(rest_desc),
                            debugstr_w(str2));
    }
    else
        ok_(__FILE__, line)(rest_desc && wcslen(rest_desc), "Got rest_desc %s.\n", debugstr_w(rest_desc));

    /* Each call returns strings owned by its caller. Keeping two results alive
     * must not expose the object's internal storage or alias the two results. */
    hr = IRestrictedErrorInfo_GetErrorDetails(r_info, &desc2, &code, &rest_desc2, &sid2);
    ok_(__FILE__, line)(hr == S_OK, "Second GetErrorDetails failed, hr %#lx.\n", hr);
    if (hr == S_OK)
    {
        ok_(__FILE__, line)(desc && desc2 && desc2 != desc && !wcscmp(desc, desc2), "Description storage aliases or differs.\n");
        ok_(__FILE__, line)(rest_desc && rest_desc2 && rest_desc2 != rest_desc && !wcscmp(rest_desc, rest_desc2),
                            "Restricted description storage aliases or differs.\n");
    }
    if (desc2 != desc) SysFreeString(desc2);
    if (rest_desc2 != rest_desc) SysFreeString(rest_desc2);
    SysFreeString(sid2);
    SysFreeString(desc);
    SysFreeString(rest_desc);

    hr = IRestrictedErrorInfo_GetReference(r_info, &ref);
    ok_(__FILE__, line)(hr == S_OK, "GetReference failed, hr %#lx.\n", hr);
    ok_(__FILE__, line)((!ref && !exp_ref) || (ref && exp_ref && !wcscmp(ref, exp_ref)), "Got ref %s != %s.\n", debugstr_w(ref),
                        debugstr_w(exp_ref));
    SysFreeString(ref);

    /* IRestrictedErrorInfo objects also implement IErrorInfo. */
    hr = IRestrictedErrorInfo_QueryInterface(r_info, &IID_IErrorInfo, (void **)&info);
    ok_(__FILE__, line)(hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr);

    hr = IErrorInfo_GetGUID(info, &guid);
    ok_(__FILE__, line)(hr == S_OK, "GetGUID failed, hr %#lx.\n", hr);
    ok_(__FILE__, line)(IsEqualGUID(&guid, &GUID_NULL), "Got unexpected guid %s.\n", debugstr_guid(&guid));

    desc = NULL;
    hr = IErrorInfo_GetDescription(info, &desc);
    ok_(__FILE__, line)(hr == S_OK, "GetDescription failed, hr %#lx.\n", hr);
    if (have_default_msg)
        ok_(__FILE__, line)(desc && !wcscmp(desc, default_msg), "GetDescription returned desc %s != %s\n",
                            debugstr_w(desc), debugstr_w(default_msg));
    else
        ok_(__FILE__, line)(desc && wcslen(desc), "GetDescription returned desc %s.\n", debugstr_w(desc));
    SysFreeString(desc);

    str = (BSTR)0xdeadbeef;
    hr = IErrorInfo_GetSource(info, &str);
    ok_(__FILE__, line)(hr == S_OK, "GetSource failed, hr %#lx.\n", hr);
    ok_(__FILE__, line)(!str, "GetSource returned str %p.\n", debugstr_w(str));

    str = (BSTR)0xdeadbeef;
    hr = IErrorInfo_GetHelpFile(info, &str);
    ok_(__FILE__, line)(hr == S_OK, "GetHelpFile failed, hr %#lx.\n", hr);
    ok_(__FILE__, line)(!str, "GetHelpFile returned str %p.\n", debugstr_w(str));

    ctx = 0xdeadbeef;
    hr = IErrorInfo_GetHelpContext(info, &ctx);
    ok_(__FILE__, line)(hr == S_OK, "GetHelpContext failed, hr %#lx.\n", hr);
    ok_(__FILE__, line)(!ctx, "GetHelpContext returned ctx %#lx.\n", ctx);

    IErrorInfo_Release(info);
    /* GetRestrictedErrorInfo transfers ownership of the object to the caller. */
    count = IRestrictedErrorInfo_Release(r_info);
    ok_(__FILE__, line)(count == 0, "Got unexpected count %lu.\n", count);
}

static void test_SetRestrictedErrorInfo(void)
{
    IRestrictedErrorInfo *r_info = NULL, *r_info2 = NULL;
    HRESULT hr;
    BOOL ret;

    hr = SetErrorInfo(0, NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = SetRestrictedErrorInfo(NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    r_info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);
    ok(!r_info, "Got unexpected r_info %p.\n", r_info);

    ret = RoOriginateError(E_INVALIDARG, NULL);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(!!r_info, "Expected r_info != NULL.\n");
    if (hr != S_OK || !r_info || r_info == (IRestrictedErrorInfo *)0xdeadbeef) return;

    if (hr != S_OK || !r_info) return;
    hr = SetRestrictedErrorInfo(r_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IRestrictedErrorInfo_Release(r_info);

    hr = GetRestrictedErrorInfo(&r_info2);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(r_info2 == r_info, "Got unexpected r_info2 %p != %p.\n", r_info2, r_info);
    if (hr == S_OK)
        test_IRestrictedErrorInfo(r_info2, E_INVALIDARG, NULL, NULL);

    ret = RoOriginateError(E_FAIL, NULL);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    if (hr != S_OK || !r_info) return;
    hr = SetRestrictedErrorInfo(r_info);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = SetRestrictedErrorInfo(NULL);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IRestrictedErrorInfo_Release(r_info);

    r_info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);
    ok(!r_info, "Got unexpected r_info %p.\n", r_info);
}

static DWORD WINAPI test_RoClearError_thread(void *arg)
{
    void *before = NtCurrentTeb()->ReservedForOle;

    pRoClearError();

    ok(NtCurrentTeb()->ReservedForOle == before,
            "RoClearError changed ReservedForOle from %p to %p.\n",
            before, NtCurrentTeb()->ReservedForOle);

    return 0;
}

static void test_RoClearError(void)
{
    ICreateErrorInfo *create_info;
    IErrorInfo *info = NULL, *info2;
    HANDLE thread;
    ULONG count;
    DWORD wait;
    HRESULT hr;
    BOOL completed = FALSE;

    __TRY
    {
        pRoClearError();
        completed = TRUE;
    }
    __EXCEPT_ALL
    {
    }
    __ENDTRY;
    ok(completed, "RoClearError raised an exception.\n");
    if (!completed) return;

    /*
     * Calling RoClearError on a thread without COM initialization must
     * not create the ReservedForOle slot.
     */
    thread = CreateThread(NULL, 0, test_RoClearError_thread, NULL, 0, NULL);
    ok(!!thread, "CreateThread failed, error %lu.\n", GetLastError());
    if (thread)
    {
        wait = WaitForSingleObject(thread, INFINITE);
        ok(wait == WAIT_OBJECT_0, "WaitForSingleObject returned %lu.\n", wait);
        CloseHandle(thread);
    }

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr))
        return;

    /* Clearing an empty error slot is allowed. */
    pRoClearError();

    info2 = (IErrorInfo *)0xdeadbeef;
    hr = GetErrorInfo(0, &info2);
    ok(hr == S_FALSE, "GetErrorInfo returned %#lx.\n", hr);
    ok(!info2, "Got unexpected info %p.\n", info2);

    hr = CreateErrorInfo(&create_info);
    ok(hr == S_OK, "CreateErrorInfo returned %#lx.\n", hr);
    if (FAILED(hr))
    {
        RoUninitialize();
        return;
    }

    hr = ICreateErrorInfo_QueryInterface(create_info, &IID_IErrorInfo,
            (void **)&info);
    ok(hr == S_OK, "QueryInterface returned %#lx.\n", hr);
    ICreateErrorInfo_Release(create_info);
    if (FAILED(hr))
    {
        RoUninitialize();
        return;
    }

    EXPECT_REF(info, 1);

    hr = SetErrorInfo(0, info);
    ok(hr == S_OK, "SetErrorInfo returned %#lx.\n", hr);
    EXPECT_REF(info, 2);

    /*
     * RoClearError only affects the calling thread. Calling it from
     * another thread must not remove this thread's error object.
     */
    thread = CreateThread(NULL, 0, test_RoClearError_thread, NULL, 0, NULL);
    ok(!!thread, "CreateThread failed, error %lu.\n", GetLastError());
    if (thread)
    {
        wait = WaitForSingleObject(thread, INFINITE);
        ok(wait == WAIT_OBJECT_0, "WaitForSingleObject returned %lu.\n", wait);
        CloseHandle(thread);
    }

    EXPECT_REF(info, 2);

    info2 = (IErrorInfo *)0xdeadbeef;
    hr = GetErrorInfo(0, &info2);
    ok(hr == S_OK, "GetErrorInfo returned %#lx.\n", hr);
    ok(info2 == info, "Got unexpected info2 %p, expected %p.\n", info2, info);

    if (hr == S_OK)
        IErrorInfo_Release(info2);

    EXPECT_REF(info, 1);

    /* Store the object again, then clear it on the current thread. */
    hr = SetErrorInfo(0, info);
    ok(hr == S_OK, "SetErrorInfo returned %#lx.\n", hr);
    EXPECT_REF(info, 2);

    pRoClearError();
    EXPECT_REF(info, 1);

    info2 = (IErrorInfo *)0xdeadbeef;
    hr = GetErrorInfo(0, &info2);
    ok(hr == S_FALSE, "GetErrorInfo returned %#lx.\n", hr);
    ok(!info2, "Got unexpected info %p.\n", info2);

    /* Repeated calls with no current error must be harmless. */
    pRoClearError();
    EXPECT_REF(info, 1);

    count = IErrorInfo_Release(info);
    ok(count == 0, "Got unexpected refcount %lu.\n", count);

    RoUninitialize();
}

static DWORD WINAPI error_lifetime_thread(void *arg)
{
    IRestrictedErrorInfo *info = arg, *empty = NULL;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return 1;
    hr = GetRestrictedErrorInfo(&empty);
    ok(hr == S_FALSE && !empty, "Child inherited error state, hr %#lx, info %p.\n", hr, empty);
    if (hr == S_OK && empty) IRestrictedErrorInfo_Release(empty);
    hr = SetRestrictedErrorInfo(info);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);
    RoUninitialize();
    /* Leave the child's slot populated to exercise thread-exit cleanup. */
    return FAILED(hr);
}

static void test_error_lifetime(void)
{
    IRestrictedErrorInfo *parent = NULL, *child = NULL, *result = NULL;
    HANDLE thread;
    HRESULT hr;
    DWORD wait, code;
    BOOL ret;

    ret = RoOriginateErrorW(E_INVALIDARG, 0, L"parent");
    ok(ret, "RoOriginateErrorW failed.\n");
    hr = GetRestrictedErrorInfo(&parent);
    ok(hr == S_OK && parent, "GetRestrictedErrorInfo returned %#lx, info %p.\n", hr, parent);
    if (hr != S_OK || !parent) return;
    ret = RoOriginateErrorW(E_FAIL, 0, L"child");
    ok(ret, "RoOriginateErrorW failed.\n");
    hr = GetRestrictedErrorInfo(&child);
    ok(hr == S_OK && child, "GetRestrictedErrorInfo returned %#lx, info %p.\n", hr, child);
    if (hr != S_OK || !child)
    {
        IRestrictedErrorInfo_Release(parent);
        return;
    }
    hr = SetRestrictedErrorInfo(parent);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);
    EXPECT_REF(parent, 2);
    EXPECT_REF(child, 1);

    thread = CreateThread(NULL, 0, error_lifetime_thread, child, 0, NULL);
    ok(!!thread, "CreateThread failed, error %lu.\n", GetLastError());
    if (thread)
    {
        wait = WaitForSingleObject(thread, INFINITE);
        ok(wait == WAIT_OBJECT_0, "WaitForSingleObject returned %#lx.\n", wait);
        code = ~0;
        ret = GetExitCodeThread(thread, &code);
        ok(ret && !code, "GetExitCodeThread returned %d, code %lu.\n", ret, code);
        CloseHandle(thread);
    }
    EXPECT_REF(child, 1);
    hr = GetRestrictedErrorInfo(&result);
    ok(hr == S_OK && result == parent, "Parent error changed, hr %#lx, info %p.\n", hr, result);
    if (hr == S_OK && result) IRestrictedErrorInfo_Release(result);
    EXPECT_REF(parent, 1);
    test_IRestrictedErrorInfo(parent, E_INVALIDARG, L"parent", NULL);
    test_IRestrictedErrorInfo(child, E_FAIL, L"child", NULL);
}

#define release_current_error(info) release_current_error_(__LINE__, info)
static void release_current_error_(int line, IRestrictedErrorInfo *info)
{
    ULONG count = IRestrictedErrorInfo_Release(info);
    ok_(__FILE__, line)(!count, "Retrieved error retains %lu references.\n", count);
}

#define check_matching_error(info, code, rest_desc) \
    check_matching_error_(__LINE__, info, code, rest_desc)

static void check_matching_error_(int line, IRestrictedErrorInfo *info,
        HRESULT expected_code, const WCHAR *expected_restricted_desc)
{
    BSTR description = NULL, restricted_description = NULL, sid = NULL;
    HRESULT hr, code = S_OK;

    hr = IRestrictedErrorInfo_GetErrorDetails(info, &description, &code,
            &restricted_description, &sid);
    ok_(__FILE__, line)(hr == S_OK, "GetErrorDetails returned %#lx.\n", hr);
    ok_(__FILE__, line)(code == expected_code,
            "Got error %#lx, expected %#lx.\n", code, expected_code);

    if (expected_restricted_desc)
        ok_(__FILE__, line)(restricted_description
                && !wcscmp(restricted_description, expected_restricted_desc),
                "Got restricted description %s, expected %s.\n",
                debugstr_w(restricted_description),
                debugstr_w(expected_restricted_desc));

    SysFreeString(description);
    SysFreeString(restricted_description);
    SysFreeString(sid);
}

static void test_RoGetMatchingRestrictedErrorInfo(void)
{
    static const WCHAR matching_message[] = L"Matching restricted error.";
    IRestrictedErrorInfo *info, *current;
    HSTRING_HEADER header;
    HSTRING message;
    HRESULT hr;
    BOOL ret;

    /* No current error: originate restricted error info matching hrIn. */
    hr = SetErrorInfo(0, NULL);
    ok(hr == S_OK, "SetErrorInfo returned %#lx.\n", hr);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = RoGetMatchingRestrictedErrorInfo(E_INVALIDARG, &info);
    ok(hr == S_OK, "RoGetMatchingRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
        check_matching_error(info, E_INVALIDARG, NULL);

    hr = GetRestrictedErrorInfo(&current);
    ok(hr == S_FALSE && !current, "Got hr %#lx, current %p.\n", hr, current);
    if (current) IRestrictedErrorInfo_Release(current);
    if (info)
        release_current_error(info);

    /*
     * If the current restricted error already matches hrIn, its
     * existing restricted description should be preserved.
     */
    hr = WindowsCreateStringReference(matching_message,
            ARRAY_SIZE(matching_message) - 1, &header, &message);
    ok(hr == S_OK, "WindowsCreateStringReference returned %#lx.\n", hr);

    ret = RoOriginateError(E_FAIL, message);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = RoGetMatchingRestrictedErrorInfo(E_FAIL, &info);
    ok(hr == S_OK, "RoGetMatchingRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
        check_matching_error(info, E_FAIL, matching_message);

    hr = GetRestrictedErrorInfo(&current);
    ok(hr == S_FALSE && !current, "Got hr %#lx, current %p.\n", hr, current);
    if (current) IRestrictedErrorInfo_Release(current);
    if (info)
        release_current_error(info);

    /*
     * If the current restricted error has a different HRESULT,
     * originate error info matching the requested HRESULT.
     */
    ret = RoOriginateError(E_FAIL, message);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = RoGetMatchingRestrictedErrorInfo(E_INVALIDARG, &info);
    ok(hr == S_OK, "RoGetMatchingRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
        check_matching_error(info, E_INVALIDARG, NULL);

    hr = GetRestrictedErrorInfo(&current);
    ok(hr == S_FALSE && !current, "Got hr %#lx, current %p.\n", hr, current);
    if (current) IRestrictedErrorInfo_Release(current);
    if (info)
        release_current_error(info);
}

static void test_RoCaptureErrorContext(void)
{
    static const WCHAR capture_message[] = L"Captured restricted error.";
    IRestrictedErrorInfo *info;
    HSTRING_HEADER header;
    HSTRING message;
    HRESULT hr;
    BOOL ret;

    /*
     * RoCaptureErrorContext is documented to be used after RoOriginateError.
     * Capturing the context should preserve the
     * current restricted error information.
     */
    hr = SetRestrictedErrorInfo(NULL);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);

    hr = WindowsCreateStringReference(capture_message,
            ARRAY_SIZE(capture_message) - 1, &header, &message);
    ok(hr == S_OK, "WindowsCreateStringReference returned %#lx.\n", hr);

    ret = RoOriginateError(E_FAIL, message);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    hr = RoCaptureErrorContext(E_FAIL);
    ok(hr == S_OK, "RoCaptureErrorContext returned %#lx.\n", hr);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
    {
        check_matching_error(info, E_FAIL, capture_message);
        release_current_error(info);
    }
}

static void test_error_storage(void)
{
    static const UINT32 flags[] =
    {
        RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS,
        RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS | RO_ERROR_REPORTING_USESETERRORINFO |
                RO_ERROR_REPORTING_SUPPRESSSETERRORINFO,
    };
    IRestrictedErrorInfo *info;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(flags); ++i)
    {
        set_error_reporting_flags(flags[i]);
        hr = RoGetMatchingRestrictedErrorInfo(E_FAIL, &info);
        ok(hr == E_UNEXPECTED && !info, "Got hr %#lx, info %p.\n", hr, info);
        if (info) IRestrictedErrorInfo_Release(info);

        hr = RoCaptureErrorContext(E_FAIL);
        ok(hr == S_OK, "RoCaptureErrorContext returned %#lx.\n", hr);
        hr = RoGetMatchingRestrictedErrorInfo(E_FAIL, &info);
        ok(hr == S_OK && !!info, "Got hr %#lx, info %p.\n", hr, info);
        if (info)
        {
            check_matching_error(info, E_FAIL, NULL);
            release_current_error(info);
        }

        hr = RoCaptureErrorContext(E_INVALIDARG);
        ok(hr == S_OK, "RoCaptureErrorContext returned %#lx.\n", hr);
        hr = RoCaptureErrorContext(S_FALSE);
        ok(hr == E_INVALIDARG, "RoCaptureErrorContext returned %#lx.\n", hr);
        hr = GetRestrictedErrorInfo(&info);
        ok(hr == S_FALSE && !info, "Got hr %#lx, info %p.\n", hr, info);
        if (info) IRestrictedErrorInfo_Release(info);
    }

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);
    ok(RoOriginateError(E_FAIL, NULL), "RoOriginateError failed.\n");
    hr = RoGetMatchingRestrictedErrorInfo(S_OK, &info);
    ok(hr == E_UNEXPECTED && !info, "Got hr %#lx, info %p.\n", hr, info);
    if (info) IRestrictedErrorInfo_Release(info);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got hr %#lx, info %p.\n", hr, info);
    if (info) IRestrictedErrorInfo_Release(info);
}

static void test_RoTransformError(void)
{
    static const WCHAR original_message[] = L"Original restricted error.";
    static const WCHAR transform_message[] = L"Transformed restricted error.";
    static const WCHAR transform_w_message[] = L"Transformed W error.";
    static const WCHAR embedded_message[] =
            {'W', 'i', 'n', 'e', '\0', 'H', 'Q'};
    IRestrictedErrorInfo *info;
    HSTRING_HEADER original_header, transform_header;
    HSTRING original, transformed, embedded;
    HRESULT hr;
    BOOL ret;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr))
        return;

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO);

    hr = SetRestrictedErrorInfo(NULL);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);

    hr = WindowsCreateStringReference(original_message,
            ARRAY_SIZE(original_message) - 1, &original_header, &original);
    ok(hr == S_OK, "WindowsCreateStringReference returned %#lx.\n", hr);

    hr = WindowsCreateStringReference(transform_message,
            ARRAY_SIZE(transform_message) - 1, &transform_header, &transformed);
    ok(hr == S_OK, "WindowsCreateStringReference returned %#lx.\n", hr);

    /*
     * Transform an existing failure HRESULT to another failure HRESULT.
     * The new restricted error object should contain the new HRESULT and
     * the supplied informative message.
     */
    ret = RoOriginateError(E_FAIL, original);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    ret = RoTransformError(E_FAIL, E_INVALIDARG, transformed);
    ok(ret, "RoTransformError returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
    {
        check_matching_error(info, E_INVALIDARG, transform_message);
        release_current_error(info);
    }

    /*
     * If oldError and newError are identical, RoTransformError has no
     * effect and returns FALSE. The existing error information remains.
     */
    ret = RoOriginateError(E_FAIL, original);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    ret = RoTransformError(E_FAIL, E_FAIL, transformed);
    ok(!ret, "RoTransformError returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
    {
        check_matching_error(info, E_FAIL, original_message);
        release_current_error(info);
    }

    /*
     * Two success HRESULTs have no effect and return FALSE.
     */
    hr = SetRestrictedErrorInfo(NULL);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);

    ret = RoTransformError(S_OK, S_FALSE, transformed);
    ok(!ret, "RoTransformError returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!info, "Got unexpected info %p.\n", info);

    /*
     * A NULL HSTRING returns TRUE, reports a generic message and
     * associates the transformed error with the COM error channel.
     */
    ret = RoTransformError(E_FAIL, E_INVALIDARG, NULL);
    ok(ret, "RoTransformError returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
        test_IRestrictedErrorInfo(info, E_INVALIDARG, NULL, NULL);

    /*
     * An explicitly empty wide-character message reports error information
     * and returns TRUE.
     */
    hr = SetRestrictedErrorInfo(NULL);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);

    ret = RoTransformErrorW(E_FAIL, E_INVALIDARG, 0, L"");
    ok(ret, "RoTransformErrorW returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
        release_current_error(info);

    /*
     * Test the wide-character entry point directly.
     */
    ret = RoOriginateError(E_FAIL, original);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    ret = RoTransformErrorW(E_FAIL, E_ABORT,
            ARRAY_SIZE(transform_w_message) - 1, transform_w_message);
    ok(ret, "RoTransformErrorW returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
    {
        check_matching_error(info, E_ABORT, transform_w_message);
        release_current_error(info);
    }

    /*
     * RoTransformError does not support embedded NUL characters in an
     * HSTRING. Only characters before the first NUL are reported.
     */
    hr = WindowsCreateString(embedded_message,
            ARRAY_SIZE(embedded_message), &embedded);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);

    ret = RoOriginateError(E_FAIL, original);
    ok(ret, "RoOriginateError returned %d.\n", ret);

    ret = RoTransformError(E_FAIL, E_INVALIDARG, embedded);
    ok(ret, "RoTransformError returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!!info, "Expected info != NULL.\n");

    if (hr == S_OK && info)
    {
        check_matching_error(info, E_INVALIDARG, L"Wine");
        release_current_error(info);
    }

    WindowsDeleteString(embedded);

    /*
     * SUPPRESSSETERRORINFO prevents association of the transformed error
     * object with the COM error channel.
     */
    hr = SetRestrictedErrorInfo(NULL);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO
            | RO_ERROR_REPORTING_SUPPRESSSETERRORINFO
            | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);

    ret = RoTransformErrorW(E_FAIL, E_INVALIDARG,
            ARRAY_SIZE(transform_w_message) - 1, transform_w_message);
    ok(ret, "RoTransformErrorW returned %d.\n", ret);

    info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    ok(!info, "Got unexpected info %p.\n", info);

    /* Restore the default state for the remaining tests. */
    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO);
    SetRestrictedErrorInfo(NULL);

    RoUninitialize();
}

static BOOL exception_caught;
static HRESULT exp_hresult;
static ULONG exp_len;
static const WCHAR *exp_msg;
/* If FALSE, don't compare the message length and string for equality. */
static BOOL have_default_msg;

static LONG WINAPI rooriginate_handler(EXCEPTION_POINTERS *ptr)
{
    const EXCEPTION_RECORD *rec = ptr->ExceptionRecord;
    HRESULT hr;
    ULONG_PTR len;
    const WCHAR *msg;

    if (rec->ExceptionCode != EXCEPTION_RO_ORIGINATEERROR) return EXCEPTION_CONTINUE_SEARCH;
    hr = rec->ExceptionInformation[0];
    len = rec->ExceptionInformation[1];
    msg = (const WCHAR *)rec->ExceptionInformation[2];

    exception_caught = TRUE;
    ok(rec->NumberParameters == 3, "Got unexpected NumberParameters %lu.\n", rec->NumberParameters);
    ok(rec->ExceptionCode == EXCEPTION_RO_ORIGINATEERROR, "Got unexpected ExceptionCode %#lx.\n", rec->ExceptionCode);
    ok(hr == exp_hresult, "Got unexpected ExceptionInformation[0] %#lx != %#lx.\n", hr, exp_hresult);
    ok(len, "Got unexpected ExceptionInformation[1] %Iu.\n", len);
    ok(msg && len == wcslen(msg), "Got unexpected ExceptionInformation[2] %s.\n", debugstr_w(msg));
    if (have_default_msg)
    {
        ok(len == exp_len, "Got unexpected ExceptionInformation[1] %Iu != %lu.\n", len, exp_len);
        ok(msg && !wcscmp(msg, exp_msg), "Got unexpected ExceptionInformation[2] %s != %s.\n", debugstr_w(msg),
           debugstr_w(exp_msg));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void test_error_reporting(void)
{
    static const HRESULT test_codes[] = {E_INVALIDARG, E_FAIL, E_BOUNDS, E_NOINTERFACE, E_ABORT, E_CHANGED_STATE, RO_E_CLOSED, 0xdeffbeef};
    static const WCHAR message_nul[] = {'W', 'i', 'n', 'e', '\0', 'H', 'Q', '\0'};
    static const WCHAR *message = L"Wine is not an emulator.";

    WCHAR message_large[600], message_trunc[513], default_msg[513];
    const BOOL debugger = IsDebuggerPresent();
    IRestrictedErrorInfo *r_info;
    void *handler;
    HRESULT hr;
    BOOL ret;
    int i;

    /* RoOriginateError will only raise a structured exception if:
     *   A debugger is attached to the process, or
     *   RO_ERROR_REPORTING_FORCEEXCEPTIONS is set.
     * FORCEEXCEPTIONS takes precedence over SUPPRESSEXCEPTIONS. */
    handler = RtlAddVectoredExceptionHandler(1, rooriginate_handler);
    ok(!!handler, "RtlAddVectoredExceptionHandler returned NULL.\n");

    /* Using non-failure HRESULT values returns FALSE. No error information is set, and no exception is thrown. */
    exception_caught = FALSE;
    ret = RoOriginateError(S_OK, NULL);
    ok(!ret, "RoOriginateError returned %d.\n", ret);
    ok(!exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
    /* RoOriginateLanguageException has the same effect as RoOriginateError. */
    exception_caught = FALSE;
    ret = RoOriginateLanguageException(S_OK, NULL, NULL);
    ok(!ret, "RoOriginateLanguageException returned %d.\n", ret);
    ok(!exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_FORCEEXCEPTIONS);
    exception_caught = FALSE;
    ret = RoOriginateError(S_FALSE, NULL);
    ok(!ret, "RoOriginateError returned %d.\n", ret);
    ok(!exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
    exception_caught = FALSE;
    ret = RoOriginateLanguageException(S_FALSE, NULL, NULL);
    ok(!ret, "RoOriginateLanguageException returned %d.\n", ret);
    ok(!exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);

    wmemset(message_large, L'a', ARRAY_SIZE(message_large));
    message_large[ARRAY_SIZE(message_large) - 1] = L'\0';
    memcpy(message_trunc, message_large, sizeof(WCHAR) * 512);
    message_trunc[512] = L'\0';

   for (i = 0; i < ARRAY_SIZE(test_codes); i++)
   {
       HSTRING_BUFFER hstr_buf;
       HSTRING_HEADER hstr_hdr;
       HSTRING msg = NULL;
       IErrorInfo *info;
       WCHAR *buf;

       winetest_push_context("test_codes[%d]", i);

       default_msg[0] = L'\0';
       have_default_msg = get_hresult_message(test_codes[i], default_msg, ARRAY_SIZE(default_msg));

       set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO);
       exception_caught = FALSE;
       exp_hresult = test_codes[i];
       exp_len = wcslen(default_msg);
       exp_msg = default_msg[0] ? default_msg : NULL;
       ret = RoOriginateError(test_codes[i], NULL);
       ok(ret, "RoOriginateError returned %d.\n", ret);
       ok(exception_caught == debugger, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], NULL, NULL);
       exception_caught = FALSE;
       ret = RoOriginateLanguageException(test_codes[i], NULL, NULL);
       ok(ret, "RoOriginateLanguageException returned %d.\n", ret);
       ok(exception_caught == debugger, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK) test_IRestrictedErrorInfo(r_info, test_codes[i], NULL, NULL);

       /* A NULL string with a non-zero length is accepted. */
       exception_caught = FALSE;
       ret = RoOriginateErrorW(test_codes[i], 3, NULL);
       ok(ret, "RoOriginateError returned %d.\n", ret);
       ok(exception_caught == debugger, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], NULL, NULL);

       /* RO_ERROR_REPORTING_FORCEEXCEPTIONS overrides RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS */
       set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS |
                                 RO_ERROR_REPORTING_FORCEEXCEPTIONS);
       exception_caught = FALSE;
       ret = RoOriginateErrorW(test_codes[i], 0, NULL);
       ok(ret, "RoOriginateErrorW returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], NULL, NULL);

       set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO);
       exception_caught = FALSE;
       exp_len = wcslen(message);
       exp_msg = message;
       have_default_msg = TRUE;
       /* RoOriginateError with a custom error message. */
       WindowsCreateStringReference(message, wcslen(message), &hstr_hdr, &msg);
       ret = RoOriginateError(test_codes[i], msg);
       ok(ret, "RoOriginateError returned %d.\n", ret);
       ok(exception_caught == debugger, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message, NULL);
       exception_caught = FALSE;
       ret = RoOriginateLanguageException(test_codes[i], msg, NULL);
       ok(ret, "RoOriginateLanguageException returned %d.\n", ret);
       ok(exception_caught == debugger, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if(hr == S_OK) test_IRestrictedErrorInfo(r_info, test_codes[i], message, NULL);

       set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_FORCEEXCEPTIONS);
       exception_caught = FALSE;
       ret = RoOriginateErrorW(test_codes[i], wcslen(message), message);
       ok(ret, "RoOriginateErrorW returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message, NULL);

       exception_caught = FALSE;
       ret = RoOriginateErrorW(test_codes[i], 0, message);
       ok(ret, "RoOriginateErrorW returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message, NULL);

       /* Error messages longer than 512 characters are truncated. */
       exception_caught = FALSE;
       exp_len = wcslen(message_trunc);
       exp_msg = message_trunc;
       WindowsCreateStringReference(message_large, wcslen(message_large), &hstr_hdr, &msg);
       ret = RoOriginateError(test_codes[i], msg);
       ok(ret, "RoOriginateError returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message_trunc, NULL);
       exception_caught = FALSE;
       ret = RoOriginateLanguageException(test_codes[i], msg, NULL);
       ok(ret, "RoOriginateLanguageException returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if(hr == S_OK) test_IRestrictedErrorInfo(r_info, test_codes[i], message_trunc, NULL);

       exception_caught = FALSE;
       ret = RoOriginateErrorW(test_codes[i], wcslen(message_large), message_large);
       ok(ret, "RoOriginateErrorW returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message_trunc, NULL);

       exception_caught = FALSE;
       ret = RoOriginateErrorW(test_codes[i], 0, message_large);
       ok(ret, "RoOriginateErrorW returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message_trunc, NULL);

       /* RoOriginateError with a custom error message containing an embedded NUL. */
       exception_caught = FALSE;
       exp_len = wcslen(message_nul);
       exp_msg = message_nul;
       hr = WindowsPreallocateStringBuffer(ARRAY_SIZE(message_nul), &buf, &hstr_buf);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       memcpy(buf, message_nul, sizeof(message_nul));
       hr = WindowsPromoteStringBuffer(hstr_buf, &msg);
       ok(hr == S_OK, "Got unexpected hr %#lx\n", hr);
       ret = RoOriginateError(test_codes[i], msg);
       ok(ret, "RoOriginateError returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       /* MSDN says that RoOriginateError uses SetErrorInfo to set the error object for the current thread, so we
        * should be able to get it through GetErrorInfo as well. */
       hr = GetErrorInfo(0, &info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK)
       {
           hr = IErrorInfo_QueryInterface(info, &IID_IRestrictedErrorInfo, (void **)&r_info);
           ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
           IErrorInfo_Release(info);
           if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message_nul, NULL);
       }
       exception_caught = FALSE;
       ret = RoOriginateLanguageException(test_codes[i], msg, NULL);
       ok(ret, "RoOriginateLanguageException returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if(hr == S_OK) test_IRestrictedErrorInfo(r_info, test_codes[i], message_nul, NULL);
       WindowsDeleteString(msg);

       exception_caught = FALSE;
       ret = RoOriginateErrorW(test_codes[i], ARRAY_SIZE(message_nul), message_nul);
       ok(ret, "RoOriginateErrorW returned %d.\n", ret);
       ok(exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
       hr = GetRestrictedErrorInfo(&r_info);
       ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
       if (hr == S_OK && r_info) test_IRestrictedErrorInfo(r_info, test_codes[i], message_nul, NULL);

       winetest_pop_context();
   }

    /* Disable SetErrorInfo, and suppress exceptions. */
    exception_caught = FALSE;
    set_error_reporting_flags(RO_ERROR_REPORTING_NONE | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);
    ret = RoOriginateError(E_FAIL, NULL);
    ok(ret, "RoOriginateError returned %d.\n", ret);
    ok(!exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
    r_info = (IRestrictedErrorInfo *)0xdeadbeef;
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);
    ok(!r_info, "Got unexpected r_info %p\n", r_info);
    exception_caught = FALSE;
    ret = RoOriginateLanguageException(E_FAIL, NULL, NULL);
    ok(ret, "RoOriginateLanguageException returned %d.\n", ret);
    ok(!exception_caught, "Got unexpected exception_caught %d.\n", exception_caught);
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);
    ret = RtlRemoveVectoredExceptionHandler(handler);
    ok(ret, "RtlRemoveVectoredExceptionHandler returned %d.\n", ret);

    /* RO_ERROR_REPORTING_SUPPRESSSETERRORINFO overrides RO_ERROR_REPORTING_USESETERRORINFO. */
    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSSETERRORINFO);
    ret = RoOriginateError(E_FAIL, NULL);
    ok(ret, "RoOriginateError returned %d.\n", ret);
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);
    ret = RoOriginateLanguageException(E_FAIL, NULL, NULL);
    ok(ret, "RoOriginateLanguageException returned %d.\n", ret);
    hr = GetRestrictedErrorInfo(&r_info);
    ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);

    /* Restore the default flags. */
    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO);
}

static LONG exception_refs = 1;

static HRESULT WINAPI exception_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IAgileObject))
        return E_NOINTERFACE;
    *out = iface;
    IUnknown_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI exception_AddRef(IUnknown *iface)
{
    return InterlockedIncrement(&exception_refs);
}

static ULONG WINAPI exception_Release(IUnknown *iface)
{
    return InterlockedDecrement(&exception_refs);
}

static const IUnknownVtbl exception_vtbl =
{
    exception_QueryInterface,
    exception_AddRef,
    exception_Release,
};

static void check_language_exception(IUnknown *expected)
{
    IUnknown *exception = (IUnknown *)0xdeadbeef, *identity = NULL, *other = NULL;
    ILanguageExceptionErrorInfo *language;
    IRestrictedErrorInfo *info;
    HRESULT hr;

    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    if (hr != S_OK) return;

    hr = IRestrictedErrorInfo_QueryInterface(info, &IID_ILanguageExceptionErrorInfo, (void **)&language);
    ok(hr == S_OK, "QueryInterface(ILanguageExceptionErrorInfo) returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IRestrictedErrorInfo_QueryInterface(info, &IID_IUnknown, (void **)&identity);
        ok(hr == S_OK, "QueryInterface(IUnknown) returned %#lx.\n", hr);
        hr = ILanguageExceptionErrorInfo_QueryInterface(language, &IID_IUnknown, (void **)&other);
        ok(hr == S_OK, "QueryInterface(IUnknown) returned %#lx.\n", hr);
        ok(identity == other, "Got identity %p, expected %p.\n", other, identity);
        if (identity) IUnknown_Release(identity);
        if (other) IUnknown_Release(other);
        IRestrictedErrorInfo_Release(info);

        hr = ILanguageExceptionErrorInfo_GetLanguageException(language, &exception);
        ok(hr == S_OK, "GetLanguageException returned %#lx.\n", hr);
        ok(exception == expected, "Got exception %p, expected %p.\n", exception, expected);
        ILanguageExceptionErrorInfo_Release(language);
        if (expected) EXPECT_REF(expected, 2);
        if (SUCCEEDED(hr) && exception && exception != (IUnknown *)0xdeadbeef) IUnknown_Release(exception);
    }
    else IRestrictedErrorInfo_Release(info);

    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got second error %#lx, info %p.\n", hr, info);
    if (hr == S_OK && info) IRestrictedErrorInfo_Release(info);
}

static void test_language_exception(void)
{
    static IUnknown object = {&exception_vtbl};
    IRestrictedErrorInfo *info;
    HRESULT hr;
    BOOL ret;

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);
    ret = RoOriginateError(E_FAIL, NULL);
    ok(ret, "RoOriginateError failed.\n");
    check_language_exception(NULL);

    ret = RoOriginateLanguageException(S_OK, NULL, &object);
    ok(!ret, "Unexpected success.\n");
    EXPECT_REF(&object, 1);
    ret = RoOriginateLanguageException(E_NOINTERFACE, NULL, &object);
    ok(ret, "RoOriginateLanguageException failed.\n");
    EXPECT_REF(&object, 2);
    check_language_exception(&object);
    EXPECT_REF(&object, 1);

    /* Replacing an unread error releases the stored exception. */
    ret = RoOriginateLanguageException(E_FAIL, NULL, &object);
    ok(ret, "RoOriginateLanguageException failed.\n");
    EXPECT_REF(&object, 2);
    ret = RoOriginateLanguageException(E_FAIL, NULL, NULL);
    ok(ret, "RoOriginateLanguageException failed.\n");
    EXPECT_REF(&object, 1);
    check_language_exception(NULL);

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS |
                              RO_ERROR_REPORTING_SUPPRESSSETERRORINFO);
    ret = RoOriginateLanguageException(E_FAIL, NULL, &object);
    ok(ret, "RoOriginateLanguageException failed.\n");
    EXPECT_REF(&object, 1);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got error %#lx, info %p.\n", hr, info);
    if (hr == S_OK && info) IRestrictedErrorInfo_Release(info);
}

static ILanguageExceptionErrorInfo2 *get_language_error(IRestrictedErrorInfo *info)
{
    ILanguageExceptionErrorInfo2 *language = NULL;
    HRESULT hr;

    hr = IRestrictedErrorInfo_QueryInterface(info, &IID_ILanguageExceptionErrorInfo2, (void **)&language);
    ok(hr == S_OK, "QueryInterface(ILanguageExceptionErrorInfo2) returned %#lx.\n", hr);
    return language;
}

static void test_propagation_context(void)
{
    static IUnknown object = {&exception_vtbl};
    ILanguageExceptionErrorInfo2 *root, *first = NULL, *second = NULL, *previous = NULL, *nested = NULL;
    IRestrictedErrorInfo *info;
    IUnknown *exception;
    HRESULT hr;

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);
    ok(RoOriginateErrorW(E_FAIL, 0, L"origin"), "RoOriginateErrorW failed.\n");
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    if (hr != S_OK) return;
    root = get_language_error(info);
    IRestrictedErrorInfo_Release(info);
    if (!root) return;

    hr = ILanguageExceptionErrorInfo2_GetPropagationContextHead(root, &first);
    ok(hr == S_OK && !first, "Got hr %#lx, head %p.\n", hr, first);
    hr = ILanguageExceptionErrorInfo2_CapturePropagationContext(root, &object);
    ok(hr == S_OK, "CapturePropagationContext returned %#lx.\n", hr);
    EXPECT_REF(&object, 2);
    hr = ILanguageExceptionErrorInfo2_GetPropagationContextHead(root, &first);
    ok(hr == S_OK && !!first, "Got hr %#lx, head %p.\n", hr, first);
    hr = ILanguageExceptionErrorInfo2_CapturePropagationContext(root, NULL);
    ok(hr == S_OK, "CapturePropagationContext returned %#lx.\n", hr);
    hr = ILanguageExceptionErrorInfo2_GetPropagationContextHead(root, &second);
    ok(hr == S_OK && second && second != first, "Got hr %#lx, head %p.\n", hr, second);
    ILanguageExceptionErrorInfo2_Release(root);
    if (first) ILanguageExceptionErrorInfo2_Release(first);
    if (!second) return;

    /* The held head owns the earlier capture even after the root is released. */
    hr = ILanguageExceptionErrorInfo2_GetLanguageException(second, &exception);
    ok(hr == S_OK && !exception, "Got hr %#lx, exception %p.\n", hr, exception);
    hr = ILanguageExceptionErrorInfo2_GetPreviousLanguageExceptionErrorInfo(second, &previous);
    ok(hr == S_OK && previous == first, "Got hr %#lx, previous %p, expected %p.\n", hr, previous, first);
    if (previous)
    {
        hr = ILanguageExceptionErrorInfo2_GetLanguageException(previous, &exception);
        ok(hr == S_OK && exception == &object, "Got hr %#lx, exception %p.\n", hr, exception);
        if (exception) IUnknown_Release(exception);
        hr = ILanguageExceptionErrorInfo2_QueryInterface(previous, &IID_IRestrictedErrorInfo, (void **)&info);
        ok(hr == S_OK, "QueryInterface returned %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            check_matching_error(info, E_FAIL, L"origin");
            IRestrictedErrorInfo_Release(info);
        }
        ILanguageExceptionErrorInfo2_Release(previous);
    }

    /* Capturing on a history entry starts an independent list. */
    hr = ILanguageExceptionErrorInfo2_CapturePropagationContext(second, &object);
    ok(hr == S_OK, "CapturePropagationContext returned %#lx.\n", hr);
    hr = ILanguageExceptionErrorInfo2_GetPropagationContextHead(second, &nested);
    ok(hr == S_OK && nested && nested != first, "Got hr %#lx, nested %p.\n", hr, nested);
    if (nested)
    {
        hr = ILanguageExceptionErrorInfo2_GetPreviousLanguageExceptionErrorInfo(nested, &previous);
        ok(hr == S_OK && !previous, "Got hr %#lx, previous %p.\n", hr, previous);
        if (previous) ILanguageExceptionErrorInfo2_Release(previous);
        ILanguageExceptionErrorInfo2_Release(nested);
    }
    ILanguageExceptionErrorInfo2_Release(second);
    EXPECT_REF(&object, 1);
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got hr %#lx, info %p.\n", hr, info);
}

static void test_transform_history(void)
{
    ILanguageExceptionErrorInfo2 *root, *current, *previous = NULL;
    IRestrictedErrorInfo *info;
    HRESULT hr;

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);
    ok(RoOriginateErrorW(E_FAIL, 0, L"origin"), "RoOriginateErrorW failed.\n");
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    if (hr != S_OK) return;
    root = get_language_error(info);
    if (!root)
    {
        IRestrictedErrorInfo_Release(info);
        return;
    }
    hr = ILanguageExceptionErrorInfo2_CapturePropagationContext(root, NULL);
    ok(hr == S_OK, "CapturePropagationContext returned %#lx.\n", hr);
    hr = SetRestrictedErrorInfo(info);
    ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);
    IRestrictedErrorInfo_Release(info);

    /* Transform links the original error itself, even if it has a capture. */
    ok(RoTransformErrorW(E_FAIL, E_ABORT, 0, NULL), "RoTransformErrorW failed.\n");
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
    if (hr == S_OK)
    {
        current = get_language_error(info);
        if (current)
        {
            hr = ILanguageExceptionErrorInfo2_GetPreviousLanguageExceptionErrorInfo(current, &previous);
            ok(hr == S_OK && previous == root, "Got hr %#lx, previous %p, expected %p.\n", hr, previous, root);
            if (previous) ILanguageExceptionErrorInfo2_Release(previous);
            ILanguageExceptionErrorInfo2_Release(current);
        }
        hr = SetRestrictedErrorInfo(info);
        ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);
        IRestrictedErrorInfo_Release(info);
    }
    ILanguageExceptionErrorInfo2_Release(root);

    ok(RoTransformErrorW(E_ABORT, S_FALSE, 0, NULL), "RoTransformErrorW failed.\n");
    hr = GetRestrictedErrorInfo(&info);
    ok(hr == S_FALSE && !info, "Got hr %#lx, info %p.\n", hr, info);
    if (info) IRestrictedErrorInfo_Release(info);
}

static HRESULT WINAPI local_exception_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_INoMarshal)) return E_NOINTERFACE;
    *out = iface;
    IUnknown_AddRef(iface);
    return S_OK;
}

static const IUnknownVtbl local_exception_vtbl =
{
    local_exception_QueryInterface,
    exception_AddRef,
    exception_Release,
};

static LONG stream_refs = 1;

static HRESULT WINAPI stream_QueryInterface(IStream *iface, REFIID iid, void **out)
{
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IStream)) return E_NOINTERFACE;
    *out = iface;
    IStream_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI stream_AddRef(IStream *iface)
{
    return InterlockedIncrement(&stream_refs);
}

static ULONG WINAPI stream_Release(IStream *iface)
{
    return InterlockedDecrement(&stream_refs);
}

static void check_empty_error(void)
{
    IErrorInfo *info;
    HRESULT hr = GetErrorInfo(0, &info);

    ok(hr == S_FALSE && !info, "Got hr %#lx, info %p.\n", hr, info);
    if (info) IErrorInfo_Release(info);
}

enum { CALL_EMPTY, CALL_CLASSIC, CALL_RESTRICTED, CALL_LANGUAGE, CALL_REFUSED };

static HRESULT WINAPI stream_Commit(IStream *iface, DWORD flags)
{
    static IUnknown local = {&local_exception_vtbl};
    WCHAR description[] = L"server";
    ILanguageExceptionErrorInfo2 *language;
    IRestrictedErrorInfo *restricted;
    ICreateErrorInfo *create;
    IErrorInfo *info;
    HRESULT hr;

    check_empty_error();
    switch (flags)
    {
    case CALL_CLASSIC:
        hr = CreateErrorInfo(&create);
        ok(hr == S_OK, "CreateErrorInfo returned %#lx.\n", hr);
        if (FAILED(hr)) return hr;
        hr = ICreateErrorInfo_SetDescription(create, description);
        ok(hr == S_OK, "SetDescription returned %#lx.\n", hr);
        hr = ICreateErrorInfo_QueryInterface(create, &IID_IErrorInfo, (void **)&info);
        ICreateErrorInfo_Release(create);
        ok(hr == S_OK, "QueryInterface returned %#lx.\n", hr);
        if (FAILED(hr)) return hr;
        hr = SetErrorInfo(0, info);
        ok(hr == S_OK, "SetErrorInfo returned %#lx.\n", hr);
        IErrorInfo_Release(info);
        break;
    case CALL_RESTRICTED:
        ok(RoOriginateErrorW(E_ACCESSDENIED, 0, L"restricted"), "RoOriginateErrorW failed.\n");
        return S_OK;
    case CALL_LANGUAGE:
    case CALL_REFUSED:
        ok(RoOriginateLanguageException(E_INVALIDARG, NULL, (IUnknown *)iface), "Origination failed.\n");
        hr = GetRestrictedErrorInfo(&restricted);
        ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
        if (hr != S_OK) return hr;
        if ((language = get_language_error(restricted)))
        {
            hr = ILanguageExceptionErrorInfo2_CapturePropagationContext(language,
                    flags == CALL_REFUSED ? &local : NULL);
            ok(hr == S_OK, "CapturePropagationContext returned %#lx.\n", hr);
            ILanguageExceptionErrorInfo2_Release(language);
        }
        hr = SetRestrictedErrorInfo(restricted);
        ok(hr == S_OK, "SetRestrictedErrorInfo returned %#lx.\n", hr);
        IRestrictedErrorInfo_Release(restricted);
        break;
    }
    return E_FAIL;
}

static const IStreamVtbl stream_vtbl =
{
    stream_QueryInterface,
    stream_AddRef,
    stream_Release,
    NULL, NULL, NULL, NULL, NULL,
    stream_Commit,
};

static DWORD WINAPI call_stream(void *arg)
{
    IRestrictedErrorInfo *restricted;
    ILanguageExceptionErrorInfo2 *language, *head = NULL;
    IUnknown *exception = NULL;
    BSTR description = NULL;
    IErrorInfo *info;
    IStream *stream;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return 1;
    hr = CoGetInterfaceAndReleaseStream(arg, &IID_IStream, (void **)&stream);
    ok(hr == S_OK, "CoGetInterfaceAndReleaseStream returned %#lx.\n", hr);
    if (hr == S_OK)
    {
        ok(RoOriginateError(E_ABORT, NULL), "RoOriginateError failed.\n");
        hr = IStream_Commit(stream, CALL_EMPTY);
        ok(hr == E_FAIL, "Commit returned %#lx.\n", hr);
        check_empty_error();

        hr = IStream_Commit(stream, CALL_CLASSIC);
        ok(hr == E_FAIL, "Commit returned %#lx.\n", hr);
        hr = GetErrorInfo(0, &info);
        ok(hr == S_OK, "GetErrorInfo returned %#lx.\n", hr);
        if (hr == S_OK)
        {
            hr = IErrorInfo_GetDescription(info, &description);
            ok(hr == S_OK && description && !wcscmp(description, L"server"),
                    "Got hr %#lx, description %s.\n", hr, debugstr_w(description));
            SysFreeString(description);
            IErrorInfo_Release(info);
        }

        /* The method result and the error record are independent. */
        hr = IStream_Commit(stream, CALL_RESTRICTED);
        ok(hr == S_OK, "Commit returned %#lx.\n", hr);
        hr = GetRestrictedErrorInfo(&restricted);
        ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
        if (hr == S_OK)
        {
            check_matching_error(restricted, E_ACCESSDENIED, L"restricted");
            IRestrictedErrorInfo_Release(restricted);
        }
        check_empty_error();

        hr = IStream_Commit(stream, CALL_LANGUAGE);
        ok(hr == E_FAIL, "Commit returned %#lx.\n", hr);
        hr = GetRestrictedErrorInfo(&restricted);
        ok(hr == S_OK, "GetRestrictedErrorInfo returned %#lx.\n", hr);
        if (hr == S_OK)
        {
            if ((language = get_language_error(restricted)))
            {
                hr = ILanguageExceptionErrorInfo2_GetLanguageException(language, &exception);
                ok(hr == S_OK && !!exception, "Got hr %#lx, exception %p.\n", hr, exception);
                if (exception) IUnknown_Release(exception);
                hr = ILanguageExceptionErrorInfo2_GetPropagationContextHead(language, &head);
                ok(hr == S_OK && !!head, "Got hr %#lx, head %p.\n", hr, head);
                if (head) ILanguageExceptionErrorInfo2_Release(head);
                ILanguageExceptionErrorInfo2_Release(language);
            }
            IRestrictedErrorInfo_Release(restricted);
        }

        /* One local-only history entry prevents delivery of the whole record. */
        hr = IStream_Commit(stream, CALL_REFUSED);
        ok(hr == E_FAIL, "Commit returned %#lx.\n", hr);
        check_empty_error();
        IStream_Release(stream);
    }
    RoUninitialize();
    return 0;
}

static void test_call_error(void)
{
    static IStream stream = {&stream_vtbl};
    IStream *packet;
    HANDLE thread;
    DWORD index;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_SINGLETHREADED);
    ok(hr == S_OK, "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = CoMarshalInterThreadInterfaceInStream(&IID_IStream, (IUnknown *)&stream, &packet);
    ok(hr == S_OK, "CoMarshalInterThreadInterfaceInStream returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        ok(RoOriginateError(E_PENDING, NULL), "RoOriginateError failed.\n");
        thread = CreateThread(NULL, 0, call_stream, packet, 0, NULL);
        ok(!!thread, "CreateThread failed, error %lu.\n", GetLastError());
        if (thread)
        {
            hr = CoWaitForMultipleHandles(0, 10000, 1, &thread, &index);
            ok(hr == S_OK, "CoWaitForMultipleHandles returned %#lx.\n", hr);
            if (FAILED(hr)) ExitProcess(1);
            CloseHandle(thread);
            check_empty_error();
        }
        else
        {
            CoReleaseMarshalData(packet);
            IStream_Release(packet);
        }
    }
    RoUninitialize();
    EXPECT_REF(&stream, 1);
    ok(exception_refs == 1, "Unexpected exception refcount %ld.\n", exception_refs);
}

START_TEST(roerror)
{
    UINT32 original_flags;
    HRESULT hr;

    pRoClearError = (void *)GetProcAddress(GetModuleHandleA("combase.dll"), "RoClearError");
    ok(!!pRoClearError, "RoClearError is not exported.\n");
    hr = RoGetErrorReportingFlags(&original_flags);
    ok(hr == S_OK, "RoGetErrorReportingFlags returned %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return;

    set_error_reporting_flags(RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS);
    test_GetRestrictedErrorInfo();
    test_SetRestrictedErrorInfo();
    if (pRoClearError) test_RoClearError();
    test_error_lifetime();
    test_RoGetMatchingRestrictedErrorInfo();
    test_RoCaptureErrorContext();
    test_error_storage();
    test_RoTransformError();
    test_error_reporting();
    test_language_exception();
    test_propagation_context();
    test_transform_history();

    hr = SetErrorInfo(0, NULL);
    ok(hr == S_OK, "SetErrorInfo returned %#lx.\n", hr);
    RoUninitialize();

    test_call_error();
    set_error_reporting_flags(original_flags);
}
