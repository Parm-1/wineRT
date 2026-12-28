/*
 * Copyright 2022 Zhiyi Zhang for CodeWeavers
 * Copyright 2026 Conor McCarthy for CodeWeavers
 *
 * Modified for W4AM, 2026-10-22 and 2026-10-23: check returned array ownership
 * and identify the distribution changes.
 * Modified for W4AM, 2026-11-12: cover map view value cleanup and iterator GetMany.
 * Modified for W4AM, 2026-11-13: correct numeric-scalar expectations and check
 * the implemented IReference path and inspectable pass-through ownership.
 * Compare canonical IUnknown identities.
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

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "initguid.h"
#include "weakreference.h"
#include "roapi.h"
#include "rometadataresolution.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Foundation_Metadata
#include "windows.foundation.h"
#include "windows.foundation.metadata.h"
#include "wintypes_test.h"

#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"

#include "robuffer.h"

#include "wine/test.h"

static BOOL is_wow64;

static HRESULT get_activation_factory(const WCHAR *name, IActivationFactory **factory)
{
    HSTRING str = NULL;
    HRESULT hr;

    hr = WindowsCreateString(name, wcslen(name), &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)factory);
    WindowsDeleteString(str);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr);

    if (hr == REGDB_E_CLASSNOTREG)
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(name));

    return hr;
}

static BYTE *buffer_get_data(IBuffer *buffer)
{
    IBufferByteAccess *access;
    BYTE *data = NULL;
    HRESULT hr;

    hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&access);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IBufferByteAccess_Buffer(access, &data);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IBufferByteAccess_Release(access);

    return data;
}

#define DEFINE_ASYNC_COMPLETED_HANDLER(name, iface_type, async_type)                                \
    struct name                                                                                     \
    {                                                                                               \
        iface_type iface_type##_iface;                                                              \
        LONG refcount;                                                                              \
        BOOL invoked;                                                                               \
        HANDLE event;                                                                               \
    };                                                                                              \
                                                                                                    \
    static HRESULT WINAPI name##_QueryInterface(iface_type *iface, REFIID iid, void **out)          \
    {                                                                                               \
        if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IAgileObject) ||               \
            IsEqualGUID(iid, &IID_##iface_type))                                                    \
        {                                                                                           \
            IUnknown_AddRef(iface);                                                                 \
            *out = iface;                                                                           \
            return S_OK;                                                                            \
        }                                                                                           \
                                                                                                    \
        trace("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));                \
        *out = NULL;                                                                                \
        return E_NOINTERFACE;                                                                       \
    }                                                                                               \
                                                                                                    \
    static ULONG WINAPI name##_AddRef(iface_type *iface)                                            \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD(iface, struct name, iface_type##_iface);              \
        return InterlockedIncrement(&impl->refcount);                                               \
    }                                                                                               \
                                                                                                    \
    static ULONG WINAPI name##_Release(iface_type *iface)                                           \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD(iface, struct name, iface_type##_iface);              \
        ULONG ref = InterlockedDecrement(&impl->refcount);                                          \
        if (!ref) free(impl);                                                                       \
        return ref;                                                                                 \
    }                                                                                               \
                                                                                                    \
    static HRESULT WINAPI name##_Invoke(iface_type *iface, async_type *async, AsyncStatus status)   \
    {                                                                                               \
        struct name *impl = CONTAINING_RECORD(iface, struct name, iface_type##_iface);              \
        ok(!impl->invoked, "invoked twice\n");                                                      \
        impl->invoked = TRUE;                                                                       \
        if (impl->event) SetEvent(impl->event);                                                     \
        return S_OK;                                                                                \
    }                                                                                               \
                                                                                                    \
    static iface_type##Vtbl name##_vtbl =                                                           \
    {                                                                                               \
        name##_QueryInterface,                                                                      \
        name##_AddRef,                                                                              \
        name##_Release,                                                                             \
        name##_Invoke,                                                                              \
    };                                                                                              \
                                                                                                    \
    static iface_type *name##_create(HANDLE event)                                                  \
    {                                                                                               \
        struct name *impl;                                                                          \
                                                                                                    \
        if (!(impl = calloc(1, sizeof(*impl)))) return NULL;                                        \
        impl->iface_type##_iface.lpVtbl = &name##_vtbl;                                             \
        impl->event = event;                                                                        \
        impl->refcount = 1;                                                                         \
                                                                                                    \
        return &impl->iface_type##_iface;                                                           \
    }                                                                                               \
                                                                                                    \
    static DWORD await_##async_type(async_type *async, DWORD timeout)                               \
    {                                                                                               \
        iface_type *handler;                                                                        \
        HANDLE event;                                                                               \
        HRESULT hr;                                                                                 \
        DWORD ret;                                                                                  \
                                                                                                    \
        event = CreateEventW(NULL, FALSE, FALSE, NULL);                                             \
        ok(!!event, "CreateEventW failed, error %lu\n", GetLastError());                            \
        handler = name##_create(event);                                                             \
        ok(!!handler, "Failed to create completion handler\n");                                     \
        hr = async_type##_put_Completed(async, handler);                                            \
        ok(hr == S_OK, "put_Completed returned %#lx\n", hr);                                        \
        ret = WaitForSingleObject(event, timeout);                                                  \
        ok(!ret, "WaitForSingleObject returned %#lx\n", ret);                                       \
        CloseHandle(event);                                                                         \
        iface_type##_Release(handler);                                                              \
                                                                                                    \
        return ret;                                                                                 \
    }

#define check_async_info(a, b, c) check_async_info_(__LINE__, a, b, c)
static void check_async_info_(int line, void *async, AsyncStatus expect_status, HRESULT expect_hr)
{
    AsyncStatus async_status;
    IAsyncInfo *async_info;
    HRESULT hr, async_hr;
    UINT32 async_id;

    hr = IInspectable_QueryInterface(async, &IID_IAsyncInfo, (void **)&async_info);
    ok_(__FILE__, line)(hr == S_OK, "QueryInterface returned %#lx\n", hr);

    async_id = 0xdeadbeef;
    hr = IAsyncInfo_get_Id(async_info, &async_id);
    if (expect_status < 4) ok_(__FILE__, line)(hr == S_OK, "get_Id returned %#lx\n", hr);
    else ok_(__FILE__, line)(hr == E_ILLEGAL_METHOD_CALL, "get_Id returned %#lx\n", hr);
    ok_(__FILE__, line)(!!async_id, "got id %u\n", async_id);

    async_status = 0xdeadbeef;
    hr = IAsyncInfo_get_Status(async_info, &async_status);
    if (expect_status < 4) ok_(__FILE__, line)(hr == S_OK, "get_Status returned %#lx\n", hr);
    else ok_(__FILE__, line)(hr == E_ILLEGAL_METHOD_CALL, "get_Status returned %#lx\n", hr);
    ok_(__FILE__, line)(async_status == expect_status, "got status %u\n", async_status);

    async_hr = 0xdeadbeef;
    hr = IAsyncInfo_get_ErrorCode(async_info, &async_hr);
    if (expect_status < 4) ok_(__FILE__, line)(hr == S_OK, "get_ErrorCode returned %#lx\n", hr);
    else ok_(__FILE__, line)(hr == E_ILLEGAL_METHOD_CALL, "get_ErrorCode returned %#lx\n", hr);
    if (expect_status < 4) todo_wine_if(FAILED(expect_hr)) ok_(__FILE__, line)(async_hr == expect_hr, "got error %#lx\n", async_hr);
    else ok_(__FILE__, line)(async_hr == E_ILLEGAL_METHOD_CALL, "got error %#lx\n", async_hr);

    IAsyncInfo_Release(async_info);
}

#define check_interface(obj, iid, supported) check_interface_(__LINE__, obj, iid, supported)
static void check_interface_(unsigned int line, void *obj, const IID *iid, BOOL supported)
{
    HRESULT hr, expected_hr;
    IUnknown *iface = obj;
    IUnknown *unk;

    expected_hr = supported ? S_OK : E_NOINTERFACE;
    hr = IUnknown_QueryInterface(iface, iid, (void **)&unk);
    ok_(__FILE__, line)(hr == expected_hr, "Got hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
        IUnknown_Release(unk);
}

#define check_identity(obj1, obj2) check_identity_(__LINE__, obj1, obj2)
static void check_identity_(unsigned int line, void *obj1, void *obj2)
{
    IUnknown *iface1 = obj1, *iface2 = obj2;
    IUnknown *identity1 = NULL, *identity2 = NULL;
    HRESULT hr1, hr2;

    hr1 = IUnknown_QueryInterface(iface1, &IID_IUnknown, (void **)&identity1);
    ok_(__FILE__, line)(hr1 == S_OK && identity1, "First identity query returned %#lx, %p.\n", hr1, identity1);
    hr2 = IUnknown_QueryInterface(iface2, &IID_IUnknown, (void **)&identity2);
    ok_(__FILE__, line)(hr2 == S_OK && identity2, "Second identity query returned %#lx, %p.\n", hr2, identity2);
    if (SUCCEEDED(hr1) && SUCCEEDED(hr2) && identity1 && identity2)
        ok_(__FILE__, line)(identity1 == identity2, "Got different object identities %p, %p.\n", identity1, identity2);

    if (SUCCEEDED(hr2) && identity2) IUnknown_Release(identity2);
    if (SUCCEEDED(hr1) && identity1) IUnknown_Release(identity1);
}

static void test_interfaces(void)
{
    static WCHAR class_name[1024];
    IActivationFactory *factory;
    IUnknown *unk;
    HSTRING str;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    wcscpy(class_name, L"Windows.Foundation.Metadata.ApiInformation");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG) /* pre-win8 */, "Got hr %#lx.\n", hr);
    if (hr == S_OK)
    {
        check_interface(factory, &IID_IUnknown, TRUE);
        check_interface(factory, &IID_IInspectable, TRUE);
        check_interface(factory, &IID_IAgileObject, TRUE);
        check_interface(factory, &IID_IActivationFactory, TRUE);
        check_interface(factory, &IID_IApiInformationStatics, TRUE);
        check_interface(factory, &IID_IPropertyValueStatics, FALSE);
        IActivationFactory_Release(factory);
    }
    else
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
    WindowsDeleteString(str);

    wcscpy(class_name, L"Windows.Foundation.PropertyValue");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IActivationFactory, TRUE);
    check_interface(factory, &IID_IApiInformationStatics, FALSE);
    check_interface(factory, &IID_IPropertyValueStatics, TRUE);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);

    wcscpy(class_name, L"Windows.Storage.Streams.DataWriter");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IActivationFactory, TRUE);
    check_interface(factory, &IID_IDataWriterFactory, TRUE);
    check_interface(factory, &IID_IRandomAccessStreamReferenceStatics, FALSE);
    check_interface(factory, &IID_IApiInformationStatics, FALSE);
    check_interface(factory, &IID_IPropertyValueStatics, FALSE);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);

    wcscpy(class_name, L"Windows.Storage.Streams.RandomAccessStreamReference");
    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&unk);
    ok(hr == S_OK || broken(hr == E_NOINTERFACE) /* pre win10 v1809 */, "Got hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IUnknown_Release(unk);
    check_interface(factory, &IID_IActivationFactory, TRUE);
    check_interface(factory, &IID_IDataWriterFactory, FALSE);
    check_interface(factory, &IID_IRandomAccessStreamReferenceStatics, TRUE);
    check_interface(factory, &IID_IApiInformationStatics, FALSE);
    check_interface(factory, &IID_IPropertyValueStatics, FALSE);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);

    RoUninitialize();
}

static void test_IBufferStatics(void)
{
    static const WCHAR *class_name = L"Windows.Storage.Streams.Buffer";
    IBufferByteAccess *buffer_byte_access = NULL;
    IBufferFactory *buffer_factory = NULL;
    IActivationFactory *factory = NULL;
    UINT32 capacity, length;
    IBuffer *buffer = NULL;
    HSTRING str;
    HRESULT hr;
    BYTE *data;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "RoGetActivationFactory failed, hr %#lx.\n", hr);
    WindowsDeleteString(str);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
        RoUninitialize();
        return;
    }

    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IBufferByteAccess, FALSE);

    hr = IActivationFactory_QueryInterface(factory, &IID_IBufferFactory, (void **)&buffer_factory);
    ok(hr == S_OK, "QueryInterface IID_IBufferFactory failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IBufferFactory_Create(buffer_factory, 0, NULL);
    ok(hr == E_INVALIDARG, "IBufferFactory_Create failed, hr %#lx.\n", hr);
    }

    hr = IBufferFactory_Create(buffer_factory, 0, &buffer);
    ok(hr == S_OK, "IBufferFactory_Create failed, hr %#lx.\n", hr);

    check_interface(buffer, &IID_IAgileObject, TRUE);

    if (0) /* Crash on Windows */
    {
    hr = IBuffer_get_Capacity(buffer, NULL);
    ok(hr == E_INVALIDARG, "IBuffer_get_Capacity failed, hr %#lx.\n", hr);
    }

    capacity = 0xdeadbeef;
    hr = IBuffer_get_Capacity(buffer, &capacity);
    ok(hr == S_OK, "IBuffer_get_Capacity failed, hr %#lx.\n", hr);
    ok(capacity == 0, "IBuffer_get_Capacity returned capacity %u.\n", capacity);

    if (0) /* Crash on Windows */
    {
    hr = IBuffer_get_Length(buffer, NULL);
    ok(hr == E_INVALIDARG, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    }

    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 0, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_put_Length(buffer, 1);
    ok(hr == E_INVALIDARG, "IBuffer_put_Length failed, hr %#lx.\n", hr);

    hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&buffer_byte_access);
    ok(hr == S_OK, "QueryInterface IID_IBufferByteAccess failed, hr %#lx.\n", hr);

    check_interface(buffer_byte_access, &IID_IInspectable, TRUE);
    check_interface(buffer_byte_access, &IID_IAgileObject, TRUE);
    check_interface(buffer_byte_access, &IID_IBuffer, TRUE);

    if (0) /* Crash on Windows */
    {
    hr = IBufferByteAccess_Buffer(buffer_byte_access, NULL);
    ok(hr == E_INVALIDARG, "IBufferByteAccess_Buffer failed, hr %#lx.\n", hr);
    }

    data = NULL;
    hr = IBufferByteAccess_Buffer(buffer_byte_access, &data);
    ok(hr == S_OK, "IBufferByteAccess_Buffer failed, hr %#lx.\n", hr);
    ok(data != NULL, "IBufferByteAccess_Buffer returned NULL data.\n");

    IBufferByteAccess_Release(buffer_byte_access);
    IBuffer_Release(buffer);

    hr = IBufferFactory_Create(buffer_factory, 100, &buffer);
    ok(hr == S_OK, "IBufferFactory_Create failed, hr %#lx.\n", hr);

    capacity = 0;
    hr = IBuffer_get_Capacity(buffer, &capacity);
    ok(hr == S_OK, "IBuffer_get_Capacity failed, hr %#lx.\n", hr);
    ok(capacity == 100, "IBuffer_get_Capacity returned capacity %u.\n", capacity);

    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 0, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_put_Length(buffer, 1);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 1, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_put_Length(buffer, 100 + 1);
    ok(hr == E_INVALIDARG, "IBuffer_put_Length failed, hr %#lx.\n", hr);

    hr = IBuffer_put_Length(buffer, 100);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    length = 0;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 100, "IBuffer_get_Length returned length %u.\n", length);

    hr = IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&buffer_byte_access);
    ok(hr == S_OK, "QueryInterface IID_IBufferByteAccess failed, hr %#lx.\n", hr);

    hr = IBufferByteAccess_Buffer(buffer_byte_access, &data);
    ok(hr == S_OK, "IBufferByteAccess_Buffer failed, hr %#lx.\n", hr);

    /* Windows does not zero out data when changing Length */

    hr = IBuffer_put_Length(buffer, 0);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    data[0] = 1;
    data[10] = 10;
    length = 0xdeadbeef;
    hr = IBuffer_get_Length(buffer, &length);
    ok(hr == S_OK, "IBuffer_get_Length failed, hr %#lx.\n", hr);
    ok(length == 0, "IBuffer_get_Length returned length %u.\n", length);
    hr = IBuffer_put_Length(buffer, 1);
    ok(hr == S_OK, "IBuffer_put_Length failed, hr %#lx.\n", hr);
    ok(data[0] == 1, "Buffer returned %#x.\n", data[0]);
    ok(data[10] == 10, "Buffer returned %#x.\n", data[10]);

    IBufferByteAccess_Release(buffer_byte_access);
    IBuffer_Release(buffer);
    IBufferFactory_Release(buffer_factory);
    IActivationFactory_Release(factory);
    RoUninitialize();
}

static void test_IApiInformationStatics(void)
{
    static const struct
    {
        const WCHAR *name;
        unsigned int max_major;
    }
    present_contracts[] =
    {
        { L"Windows.Foundation.UniversalApiContract", 10, },
    };

    static const WCHAR *class_name = L"Windows.Foundation.Metadata.ApiInformation";
    IAgileObject *agile_object = NULL, *tmp_agile_object = NULL;
    IInspectable *inspectable = NULL, *tmp_inspectable = NULL;
    IApiInformationStatics *statics = NULL;
    IActivationFactory *factory = NULL;
    HSTRING str, str2;
    unsigned int i, j;
    BOOLEAN ret;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "RoGetActivationFactory failed, hr %#lx.\n", hr);
    WindowsDeleteString(str);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
        RoUninitialize();
        return;
    }

    hr = IActivationFactory_QueryInterface(factory, &IID_IInspectable, (void **)&inspectable);
    ok(hr == S_OK, "QueryInterface IID_IInspectable failed, hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&agile_object);
    ok(hr == S_OK, "QueryInterface IID_IAgileObject failed, hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IApiInformationStatics, (void **)&statics);
    ok(hr == S_OK, "QueryInterface IID_IApiInformationStatics failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_QueryInterface(statics, &IID_IInspectable, (void **)&tmp_inspectable);
    ok(hr == S_OK, "QueryInterface IID_IInspectable failed, hr %#lx.\n", hr);
    ok(tmp_inspectable == inspectable, "QueryInterface IID_IInspectable returned %p, expected %p.\n",
            tmp_inspectable, inspectable);
    IInspectable_Release(tmp_inspectable);

    hr = IApiInformationStatics_QueryInterface(statics, &IID_IAgileObject, (void **)&tmp_agile_object);
    ok(hr == S_OK, "QueryInterface IID_IAgileObject failed, hr %#lx.\n", hr);
    ok(tmp_agile_object == agile_object, "QueryInterface IID_IAgileObject returned %p, expected %p.\n",
            tmp_agile_object, agile_object);
    IAgileObject_Release(tmp_agile_object);

    /* IsTypePresent() */
    hr = WindowsCreateString(L"Windows.Foundation.FoundationContract",
            wcslen(L"Windows.Foundation.FoundationContract"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsTypePresent(statics, NULL, &ret);
    ok(hr == E_INVALIDARG, "IsTypePresent failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsTypePresent(statics, str, NULL);
    ok(hr == E_INVALIDARG, "IsTypePresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsTypePresent(statics, str, &ret);
    ok(hr == S_OK, "IsTypePresent failed, hr %#lx.\n", hr);
    ok(ret == TRUE, "IsTypePresent returned FALSE.\n");

    WindowsDeleteString(str);

    hr = WindowsCreateString(L"Wine.Does.Not.Exist", wcslen(L"Wine.Does.Not.Exist"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsTypePresent(statics, str, &ret);
    ok(hr == S_OK, "IsTypePresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsTypePresent returned TRUE.\n");

    WindowsDeleteString(str);

    /* IsMethodPresent() */
    hr = WindowsCreateString(L"Windows.Foundation.Metadata.IApiInformationStatics",
            wcslen(L"Windows.Foundation.Metadata.IApiInformationStatics"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"IsTypePresent", wcslen(L"IsTypePresent"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsMethodPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsMethodPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsMethodPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsMethodPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsMethodPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsMethodPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsMethodPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsMethodPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsMethodPresent returned FALSE.\n");

    /* IsMethodPresentWithArity() */
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, NULL, str2, 1, &ret);
    ok(hr == E_INVALIDARG, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, NULL, 1, &ret);
    todo_wine
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsMethodPresentWithArity returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 0, &ret);
    todo_wine
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsMethodPresentWithArity returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 2, &ret);
    todo_wine
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsMethodPresentWithArity returned FALSE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 1, NULL);
    ok(hr == E_INVALIDARG, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsMethodPresentWithArity(statics, str, str2, 1, &ret);
    todo_wine
    ok(hr == S_OK, "IsMethodPresentWithArity failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsMethodPresentWithArity returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsEventPresent() */
    hr = WindowsCreateString(L"Windows.Devices.Enumeration.IDeviceWatcher",
            wcslen(L"Windows.Devices.Enumeration.IDeviceWatcher"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Added", wcslen(L"Added"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsEventPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsEventPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsEventPresent(statics, str, NULL, &ret);
    todo_wine
    ok(hr == S_OK, "IsEventPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsEventPresent returned FALSE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsEventPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsEventPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsEventPresent(statics, str, str2, &ret);
    todo_wine
    ok(hr == S_OK, "IsEventPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsEventPresent returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsPropertyPresent() */
    hr = WindowsCreateString(L"Windows.Devices.Enumeration.IDeviceWatcher",
            wcslen(L"Windows.Devices.Enumeration.IDeviceWatcher"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Status", wcslen(L"Status"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsPropertyPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsPropertyPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsPropertyPresent(statics, str, NULL, &ret);
    todo_wine
    ok(hr == S_OK, "IsPropertyPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsPropertyPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsPropertyPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsPropertyPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsPropertyPresent(statics, str, str2, &ret);
    todo_wine
    ok(hr == S_OK, "IsPropertyPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsPropertyPresent returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsReadOnlyPropertyPresent() */
    hr = WindowsCreateString(L"Windows.Devices.Enumeration.IDeviceWatcher",
            wcslen(L"Windows.Devices.Enumeration.IDeviceWatcher"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Id", wcslen(L"Id"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, str, NULL, &ret);
    ok(hr == S_OK, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsReadOnlyPropertyPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);
    }

    ret = TRUE;
    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsReadOnlyPropertyPresent returned TRUE.\n");

    WindowsDeleteString(str);
    hr = WindowsCreateString(L"Wine.Does.Not.Exist", wcslen(L"Wine.Does.Not.Exist"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    ret = TRUE;
    hr = IApiInformationStatics_IsReadOnlyPropertyPresent(statics, str, str2, &ret);
    ok(hr == S_OK, "IsReadOnlyPropertyPresent failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsReadOnlyPropertyPresent returned TRUE for an absent type.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsWriteablePropertyPresent() */
    hr = WindowsCreateString(L"Windows.Gaming.Input.ForceFeedback.IForceFeedbackEffect",
            wcslen(L"Windows.Gaming.Input.ForceFeedback.IForceFeedbackEffect"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Gain", wcslen(L"Gain"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, str, NULL, &ret);
    todo_wine
    ok(hr == S_OK, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsWriteablePropertyPresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsWriteablePropertyPresent(statics, str, str2, &ret);
    todo_wine
    ok(hr == S_OK, "IsWriteablePropertyPresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE || broken(ret == FALSE) /* Win10 1507 */,
            "IsWriteablePropertyPresent returned FALSE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsEnumNamedValuePresent */
    hr = WindowsCreateString(L"Windows.Foundation.Metadata.GCPressureAmount",
            wcslen(L"Windows.Foundation.Metadata.GCPressureAmount"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    hr = WindowsCreateString(L"Low", wcslen(L"Low"), &str2);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, NULL, str2, &ret);
    ok(hr == E_INVALIDARG, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);

    ret = TRUE;
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, NULL, &ret);
    todo_wine
    ok(hr == S_OK, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsEnumNamedValuePresent returned TRUE.\n");

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, str2, NULL);
    ok(hr == E_INVALIDARG, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, str2, &ret);
    todo_wine
    ok(hr == S_OK, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsEnumNamedValuePresent returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsEnumNamedValuePresent(statics, str, str, &ret);
    todo_wine
    ok(hr == S_OK, "IsEnumNamedValuePresent failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsEnumNamedValuePresent returned TRUE.\n");

    WindowsDeleteString(str2);
    WindowsDeleteString(str);

    /* IsApiContractPresentByMajor */
    hr = WindowsCreateString(L"Windows.Foundation.FoundationContract",
            wcslen(L"Windows.Foundation.FoundationContract"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, NULL, 1, &ret);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 1, NULL);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 1, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsApiContractPresentByMajor returned FALSE.\n");

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 0, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsApiContractPresentByMajor returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, 999, &ret);
    ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx.\n", hr);
    ok(ret == FALSE, "IsApiContractPresentByMajor returned TRUE.\n");

    WindowsDeleteString(str);

    /* IsApiContractPresentByMajorAndMinor */
    hr = WindowsCreateString(L"Windows.Foundation.FoundationContract",
            wcslen(L"Windows.Foundation.FoundationContract"), &str);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);

    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, NULL, 1, 0, &ret);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);

    if (0) /* Crash on Windows */
    {
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 1, 0, NULL);
    ok(hr == E_INVALIDARG, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    }

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 1, 0, &ret);
    todo_wine
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsApiContractPresentByMajorAndMinor returned FALSE.\n");

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 0, 999, &ret);
    todo_wine
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE, "IsApiContractPresentByMajorAndMinor returned FALSE.\n");

    ret = FALSE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 1, 999, &ret);
    todo_wine
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == TRUE || broken(ret == FALSE) /* Win10 1507 */,
            "IsApiContractPresentByMajorAndMinor returned FALSE.\n");

    ret = TRUE;
    hr = IApiInformationStatics_IsApiContractPresentByMajorAndMinor(statics, str, 999, 999, &ret);
    todo_wine
    ok(hr == S_OK, "IsApiContractPresentByMajorAndMinor failed, hr %#lx.\n", hr);
    todo_wine
    ok(ret == FALSE, "IsApiContractPresentByMajorAndMinor returned TRUE.\n");

    WindowsDeleteString(str);

    /* Test API contracts presence. */
    for (i = 0; i < ARRAY_SIZE(present_contracts); ++i)
    {
        hr = WindowsCreateString(present_contracts[i].name, wcslen(present_contracts[i].name), &str);
        ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
        for (j = 0; j <= present_contracts[i].max_major; ++j)
        {
            ret = FALSE;
            hr = IApiInformationStatics_IsApiContractPresentByMajor(statics, str, j, &ret);
            ok(hr == S_OK, "IsApiContractPresentByMajor failed, hr %#lx, i %u, major %u.\n", hr, i, j);
            ok(ret == TRUE, "IsApiContractPresentByMajor returned FALSE, i %u, major %u.\n", i, j);
        }
        WindowsDeleteString(str);
    }

    if (!strcmp( winetest_platform, "wine" ))
    {
        static const WCHAR contract_name[] = L"Windows.Foundation.UniversalApiContract";
        static const WCHAR env_name[] = L"WINE_WINRT_UNIVERSAL_API_CONTRACT_MAJOR";
        unsigned int expected_major = 10;
        WCHAR profile[6];
        DWORD len;

        len = GetEnvironmentVariableW( env_name, profile, ARRAY_SIZE(profile) );
        if (len && len < ARRAY_SIZE(profile))
        {
            unsigned int k, value = 0;

            for (k = 0; k < len && profile[k] >= L'0' && profile[k] <= L'9'; ++k)
                value = value * 10 + profile[k] - L'0';
            if (k == len && profile[0] != L'0' && value <= 19) expected_major = value;
        }

        hr = WindowsCreateString( contract_name, ARRAY_SIZE(contract_name) - 1, &str );
        ok( hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr );
        for (i = 10; i <= 20; ++i)
        {
            ret = i > expected_major;
            hr = IApiInformationStatics_IsApiContractPresentByMajor( statics, str, i, &ret );
            ok( hr == S_OK, "Profile query %u returned hr %#lx.\n", i, hr );
            ok( ret == (i <= expected_major), "Profile query %u returned %u, expected maximum %u.\n",
                    i, ret, expected_major );
        }

        if (len < ARRAY_SIZE(profile))
        {
            ok( SetEnvironmentVariableW( env_name, expected_major == 12 ? L"10" : L"12" ),
                    "SetEnvironmentVariableW failed, error %lu.\n", GetLastError() );
            i = expected_major == 12 ? 12 : 11;
            hr = IApiInformationStatics_IsApiContractPresentByMajor( statics, str, i, &ret );
            ok( hr == S_OK, "Stable profile query %u returned hr %#lx.\n", i, hr );
            ok( ret == (i <= expected_major),
                    "Stable profile query %u changed to %u, expected maximum %u.\n",
                    i, ret, expected_major );
            ok( SetEnvironmentVariableW( env_name, len ? profile : NULL ),
                    "SetEnvironmentVariableW restore failed, error %lu.\n", GetLastError() );
        }
        WindowsDeleteString( str );
    }

    IApiInformationStatics_Release(statics);
    IAgileObject_Release(agile_object);
    IInspectable_Release(inspectable);
    IActivationFactory_Release(factory);
    RoUninitialize();
}

static void free_property_value_array(enum PropertyType type, unsigned int count, void *array)
{
    unsigned int i;

    if (type == PropertyType_StringArray)
        for (i = 0; i < count; ++i) WindowsDeleteString(((HSTRING *)array)[i]);
    CoTaskMemFree(array);
}

static void test_IPropertyValueStatics(void)
{
    static const WCHAR *class_name = L"Windows.Foundation.PropertyValue";
    static const BYTE byte_value = 0x12;
    static const INT16 int16_value = 0x1234;
    static const UINT16 uint16_value = 0x1234;
    static const INT32 int32_value= 0x1234abcd;
    static const UINT32 uint32_value = 0x1234abcd;
    static const INT64 int64_value = 0x12345678abcdef;
    static const UINT64 uint64_value = 0x12345678abcdef;
    static const FLOAT float_value = 1.5;
    static const DOUBLE double_value = 1.5;
    static const WCHAR wchar_value = 0x1234;
    static const boolean boolean_value = TRUE;
    static const struct DateTime datetime_value = {0x12345678abcdef};
    static const struct TimeSpan timespan_value = {0x12345678abcdef};
    static const struct Point point_value = {1, 2};
    static const struct Size size_value = {1, 2};
    static const struct Rect rect_value = {1, 2, 3, 4};
    IAgileObject *agile_object = NULL, *tmp_agile_object = NULL;
    IInspectable *inspectable = NULL, *tmp_inspectable = NULL;
    IPropertyValueStatics *statics = NULL;
    IActivationFactory *factory = NULL;
    IReference_BYTE *iref_byte;
    IReference_INT16 *iref_int16;
    IReference_INT32 *iref_int32;
    IReference_UINT32 *iref_uint32;
    IReference_INT64 *iref_int64;
    IReference_UINT64 *iref_uint64;
    IReference_boolean *iref_boolean;
    IReference_HSTRING *iref_hstring;
    IReference_FLOAT *iref_float;
    IReference_DOUBLE *iref_double;
    IReference_DateTime *iref_datetime;
    IReference_TimeSpan *iref_timespan;
    IReference_GUID *iref_guid;
    IReference_Point *iref_point;
    IReference_Size *iref_size;
    IReference_Rect *iref_rect;
    IPropertyValue *value = NULL;
    enum PropertyType type;
    unsigned int i, count;
    BYTE byte, *ptr_byte;
    HSTRING str, ret_str;
    INT16 ret_int16;
    INT32 ret_int32;
    UINT32 ret_uint32;
    INT64 ret_int64;
    UINT64 ret_uint64;
    FLOAT ret_float;
    DOUBLE ret_double;
    struct DateTime ret_datetime;
    struct TimeSpan ret_timespan;
    GUID ret_guid;
    struct Point ret_point;
    struct Size ret_size;
    struct Rect ret_rect;
    boolean ret;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "RoGetActivationFactory failed, hr %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
        WindowsDeleteString(str);
        RoUninitialize();
        return;
    }

    hr = IActivationFactory_QueryInterface(factory, &IID_IInspectable, (void **)&inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&agile_object);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IPropertyValueStatics, (void **)&statics);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_QueryInterface(statics, &IID_IInspectable, (void **)&tmp_inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(tmp_inspectable == inspectable, "QueryInterface IID_IInspectable returned %p, expected %p.\n",
            tmp_inspectable, inspectable);
    IInspectable_Release(tmp_inspectable);
    IInspectable_Release(inspectable);

    hr = IPropertyValueStatics_QueryInterface(statics, &IID_IAgileObject, (void **)&tmp_agile_object);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(tmp_agile_object == agile_object, "QueryInterface IID_IAgileObject returned %p, expected %p.\n",
            tmp_agile_object, agile_object);
    IAgileObject_Release(tmp_agile_object);
    IAgileObject_Release(agile_object);

    /* Parameter checks */
    hr = IPropertyValueStatics_CreateUInt8(statics, 0x12, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateUInt8(statics, 0x12, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(value == (IPropertyValue *)inspectable, "Expected the same pointer.\n");
    IInspectable_Release(inspectable);

    hr = IPropertyValue_get_Type(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, &ret);
    ok(hr == TYPE_E_TYPEMISMATCH, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateString(statics, (HSTRING)-1, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    IPropertyValue_Release(value);

    /* Parameter checks for array types */
    hr = IPropertyValueStatics_CreateUInt8Array(statics, 1, NULL, &inspectable);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateUInt8Array(statics, 1, &byte, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValueStatics_CreateUInt8Array(statics, 1, &byte, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(value == (IPropertyValue *)inspectable, "Expected the same pointer.\n");
    IInspectable_Release(inspectable);

    hr = IPropertyValue_get_Type(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetBoolean(value, &ret);
    ok(hr == TYPE_E_TYPEMISMATCH, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetUInt8Array(value, NULL, &ptr_byte);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetUInt8Array(value, &count, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IPropertyValue_GetUInt8Array(value, &count, &ptr_byte);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    IPropertyValue_Release(value);
    CoTaskMemFree(ptr_byte);

    /* PropertyType_Empty */
    hr = IPropertyValueStatics_CreateEmpty(statics, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    inspectable = (IInspectable *)0xdeadbeef;
    hr = IPropertyValueStatics_CreateEmpty(statics, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(inspectable == NULL, "Got unexpected inspectable.\n");

    /* Inspectables pass through unchanged with an owned output reference. */
    inspectable = (IInspectable *)0xdeadbeef;
    hr = IPropertyValueStatics_CreateInspectable(statics, NULL, &inspectable);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    ok(inspectable == NULL, "Got unexpected inspectable %p.\n", inspectable);

    hr = IPropertyValueStatics_CreateInt32(statics, int32_value, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        tmp_inspectable = NULL;
        hr = IPropertyValueStatics_CreateInspectable(statics, inspectable, &tmp_inspectable);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(tmp_inspectable == inspectable, "Expected the same inspectable.\n");
        if (SUCCEEDED(hr) && tmp_inspectable)
        {
            IInspectable_Release(inspectable);
            hr = IInspectable_QueryInterface(tmp_inspectable, &IID_IPropertyValue, (void **)&value);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (SUCCEEDED(hr))
            {
                hr = IPropertyValue_GetInt32(value, &ret_int32);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                ok(ret_int32 == int32_value, "Got unexpected value %d.\n", ret_int32);
                IPropertyValue_Release(value);
            }
            IInspectable_Release(tmp_inspectable);
        }
        else IInspectable_Release(inspectable);
    }

    /* Test a single property value */
#define TEST_PROPERTY_VALUE(PROPERTY_TYPE, TYPE, VALUE, NUMERIC)                             \
    do                                                                                       \
    {                                                                                        \
        TYPE expected_value;                                                                 \
                                                                                             \
        inspectable = NULL;                                                                  \
        hr = IPropertyValueStatics_Create##PROPERTY_TYPE(statics, VALUE, &inspectable);      \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(inspectable != NULL, "Got unexpected inspectable.\n");                            \
                                                                                             \
        hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value); \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        IInspectable_Release(inspectable);                                                   \
                                                                                             \
        hr = IPropertyValue_get_Type(value, &type);                                          \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(type == PropertyType_##PROPERTY_TYPE, "Got unexpected type %d.\n",                \
           PropertyType_##PROPERTY_TYPE);                                                    \
                                                                                             \
        ret = !(NUMERIC);                                                                    \
        hr = IPropertyValue_get_IsNumericScalar(value, &ret);                                \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(ret == (NUMERIC), "Got unexpected numeric scalar %u.\n", ret);                    \
                                                                                             \
        hr = IPropertyValue_Get##PROPERTY_TYPE(value, &expected_value);                      \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(!memcmp(&VALUE, &expected_value, sizeof(VALUE)), "Got unexpected value.\n");      \
                                                                                             \
        IPropertyValue_Release(value);                                                       \
    } while (0);

    TEST_PROPERTY_VALUE(UInt8, BYTE, byte_value, TRUE)
    TEST_PROPERTY_VALUE(Int16, INT16, int16_value, TRUE)
    TEST_PROPERTY_VALUE(UInt16, UINT16, uint16_value, TRUE)
    TEST_PROPERTY_VALUE(Int32, INT32, int32_value, TRUE)
    TEST_PROPERTY_VALUE(UInt32, UINT32, uint32_value, TRUE)
    TEST_PROPERTY_VALUE(Int64, INT64, int64_value, TRUE)
    TEST_PROPERTY_VALUE(UInt64, UINT64, uint64_value, TRUE)
    TEST_PROPERTY_VALUE(Single, FLOAT, float_value, TRUE)
    TEST_PROPERTY_VALUE(Double, DOUBLE, double_value, TRUE)
    TEST_PROPERTY_VALUE(Char16, WCHAR, wchar_value, FALSE)
    TEST_PROPERTY_VALUE(Boolean, boolean, boolean_value, FALSE)
    TEST_PROPERTY_VALUE(String, HSTRING, str, FALSE)
    TEST_PROPERTY_VALUE(DateTime, DateTime, datetime_value, FALSE)
    TEST_PROPERTY_VALUE(TimeSpan, TimeSpan, timespan_value, FALSE)
    TEST_PROPERTY_VALUE(Guid, GUID, IID_IPropertyValue, FALSE)
    TEST_PROPERTY_VALUE(Point, Point, point_value, FALSE)
    TEST_PROPERTY_VALUE(Size, Size, size_value, FALSE)
    TEST_PROPERTY_VALUE(Rect, Rect, rect_value, FALSE)

#undef TEST_PROPERTY_VALUE

    /* Test property value array */
#define TEST_PROPERTY_COUNT 2
#define TEST_PROPERTY_VALUE_ARRAY(PROPERTY_TYPE, TYPE, VALUE)                                   \
    do                                                                                          \
    {                                                                                           \
        TYPE values[TEST_PROPERTY_COUNT], *expected_values, *other_values = NULL;               \
        unsigned int other_count = 0;                                                           \
                                                                                                \
        for (i = 0; i < TEST_PROPERTY_COUNT; i++)                                               \
            memcpy(&values[i], &VALUE, sizeof(VALUE));                                          \
                                                                                                \
        hr = IPropertyValueStatics_Create##PROPERTY_TYPE(statics, TEST_PROPERTY_COUNT, values,  \
                                                         NULL);                                 \
        ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);                                   \
                                                                                                \
        inspectable = NULL;                                                                     \
        hr = IPropertyValueStatics_Create##PROPERTY_TYPE(statics, TEST_PROPERTY_COUNT, values,  \
                                                         &inspectable);                         \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(inspectable != NULL, "Got unexpected inspectable.\n");                               \
                                                                                                \
        hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value);    \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        IInspectable_Release(inspectable);                                                      \
                                                                                                \
        hr = IPropertyValue_get_Type(value, &type);                                             \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(type == PropertyType_##PROPERTY_TYPE, "Got unexpected type %d.\n",                   \
           PropertyType_##PROPERTY_TYPE);                                                       \
                                                                                                \
        ret = TRUE;                                                                             \
        hr = IPropertyValue_get_IsNumericScalar(value, &ret);                                   \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(ret == FALSE, "Expected not numeric scalar.\n");                                     \
                                                                                                \
        count = 0;                                                                              \
        hr = IPropertyValue_Get##PROPERTY_TYPE(value, &count, &expected_values);                \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        ok(count == TEST_PROPERTY_COUNT, "Got unexpected count %u.\n", count);                  \
        ok(expected_values != values, "Got same pointer.\n");                                   \
        for (i = 0; i < TEST_PROPERTY_COUNT; i++)                                               \
            ok(!memcmp(&VALUE, &expected_values[i], sizeof(VALUE)), "Got unexpected value.\n"); \
                                                                                                \
        hr = IPropertyValue_Get##PROPERTY_TYPE(value, &other_count, &other_values);             \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                        \
        if (FAILED(hr)) { IPropertyValue_Release(value); break; }                                \
        ok(other_count == TEST_PROPERTY_COUNT, "Got unexpected count %u.\n", other_count);      \
        ok(other_values != expected_values, "Getter returned the same array buffer.\n");        \
        /* Avoid freeing an internal buffer in broken implementations. */                       \
        if (other_values == expected_values)                                                    \
        {                                                                                       \
            IPropertyValue_Release(value);                                                      \
            break;                                                                              \
        }                                                                                       \
        free_property_value_array(type, count, expected_values);                                \
        IPropertyValue_Release(value);                                                          \
        for (i = 0; i < other_count; i++)                                                       \
        {                                                                                       \
            if (type == PropertyType_StringArray)                                               \
                ok(!wcscmp(WindowsGetStringRawBuffer(((HSTRING *)other_values)[i], NULL),        \
                        class_name), "String did not survive release.\n");                     \
            else                                                                                \
                ok(!memcmp(&VALUE, &other_values[i], sizeof(VALUE)),                             \
                        "Array did not survive release.\n");                                   \
        }                                                                                       \
        free_property_value_array(type, other_count, other_values);                             \
    } while (0);

    TEST_PROPERTY_VALUE_ARRAY(UInt8Array, BYTE, byte_value)
    TEST_PROPERTY_VALUE_ARRAY(Int16Array, INT16, int16_value)
    TEST_PROPERTY_VALUE_ARRAY(UInt16Array, UINT16, uint16_value)
    TEST_PROPERTY_VALUE_ARRAY(Int32Array, INT32, int32_value)
    TEST_PROPERTY_VALUE_ARRAY(UInt32Array, UINT32, uint32_value)
    TEST_PROPERTY_VALUE_ARRAY(Int64Array, INT64, int64_value)
    TEST_PROPERTY_VALUE_ARRAY(UInt64Array, UINT64, uint64_value)
    TEST_PROPERTY_VALUE_ARRAY(SingleArray, FLOAT, float_value)
    TEST_PROPERTY_VALUE_ARRAY(DoubleArray, DOUBLE, double_value)
    TEST_PROPERTY_VALUE_ARRAY(Char16Array, WCHAR, wchar_value)
    TEST_PROPERTY_VALUE_ARRAY(BooleanArray, boolean, boolean_value)
    TEST_PROPERTY_VALUE_ARRAY(StringArray, HSTRING, str)
    TEST_PROPERTY_VALUE_ARRAY(DateTimeArray, DateTime, datetime_value)
    TEST_PROPERTY_VALUE_ARRAY(TimeSpanArray, TimeSpan, timespan_value)
    TEST_PROPERTY_VALUE_ARRAY(GuidArray, GUID, IID_IPropertyValue)
    TEST_PROPERTY_VALUE_ARRAY(PointArray, Point, point_value)
    TEST_PROPERTY_VALUE_ARRAY(SizeArray, Size, size_value)
    TEST_PROPERTY_VALUE_ARRAY(RectArray, Rect, rect_value)

#undef TEST_PROPERTY_VALUE_ARRAY
#undef TEST_PROPERTY_COUNT

    /* Test IReference<*> interface */
#define TEST_PROPERTY_VALUE_IREFERENCE(TYPE, IFACE_TYPE, VALUE, RET_OBJ, RET_VALUE)          \
    do                                                                                       \
    {                                                                                        \
        hr = IPropertyValueStatics_Create##TYPE(statics, VALUE, &inspectable);               \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        if (FAILED(hr)) break;                                                               \
                                                                                             \
        hr = IInspectable_QueryInterface(inspectable, &IID_IPropertyValue, (void **)&value); \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        if (FAILED(hr)) { IInspectable_Release(inspectable); break; }                        \
        check_identity(inspectable, value);                                                  \
                                                                                             \
        hr = IPropertyValue_QueryInterface(value, &IID_##IFACE_TYPE, (void **)&RET_OBJ);     \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        if (FAILED(hr))                                                                      \
        {                                                                                    \
            IPropertyValue_Release(value);                                                   \
            IInspectable_Release(inspectable);                                               \
            break;                                                                           \
        }                                                                                    \
                                                                                             \
        hr = IFACE_TYPE##_get_Value(RET_OBJ, &RET_VALUE);                                    \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                     \
        ok(!memcmp(&RET_VALUE, &VALUE, sizeof(VALUE)), "Got unexpected value.\n");           \
                                                                                             \
        IFACE_TYPE##_Release(RET_OBJ);                                                       \
        IPropertyValue_Release(value);                                                       \
        IInspectable_Release(inspectable);                                                   \
    } while (0);

    TEST_PROPERTY_VALUE_IREFERENCE(UInt8, IReference_BYTE, byte_value, iref_byte, byte)
    TEST_PROPERTY_VALUE_IREFERENCE(Int16, IReference_INT16, int16_value, iref_int16, ret_int16)
    TEST_PROPERTY_VALUE_IREFERENCE(Int32, IReference_INT32, int32_value, iref_int32, ret_int32)
    TEST_PROPERTY_VALUE_IREFERENCE(UInt32, IReference_UINT32, uint32_value, iref_uint32, ret_uint32)
    TEST_PROPERTY_VALUE_IREFERENCE(Int64, IReference_INT64, int64_value, iref_int64, ret_int64)
    TEST_PROPERTY_VALUE_IREFERENCE(UInt64, IReference_UINT64, uint64_value, iref_uint64, ret_uint64)
    TEST_PROPERTY_VALUE_IREFERENCE(Boolean, IReference_boolean, boolean_value, iref_boolean, ret)
    TEST_PROPERTY_VALUE_IREFERENCE(String, IReference_HSTRING, str, iref_hstring, ret_str)
    TEST_PROPERTY_VALUE_IREFERENCE(Single, IReference_FLOAT, float_value, iref_float, ret_float)
    TEST_PROPERTY_VALUE_IREFERENCE(Double, IReference_DOUBLE, double_value, iref_double, ret_double)
    TEST_PROPERTY_VALUE_IREFERENCE(DateTime, IReference_DateTime, datetime_value, iref_datetime, ret_datetime)
    TEST_PROPERTY_VALUE_IREFERENCE(TimeSpan, IReference_TimeSpan, timespan_value, iref_timespan, ret_timespan)
    TEST_PROPERTY_VALUE_IREFERENCE(Guid, IReference_GUID, IID_IPropertyValue, iref_guid, ret_guid)
    TEST_PROPERTY_VALUE_IREFERENCE(Point, IReference_Point, point_value, iref_point, ret_point)
    TEST_PROPERTY_VALUE_IREFERENCE(Size, IReference_Size, size_value, iref_size, ret_size)
    TEST_PROPERTY_VALUE_IREFERENCE(Rect, IReference_Rect, rect_value, iref_rect, ret_rect)

#undef TEST_PROPERTY_VALUE_IREFERENCE

    /* IReference<Int32> must lead back to the same numeric property value. */
    hr = IPropertyValueStatics_CreateInt32(statics, int32_value, &inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IInspectable_QueryInterface(inspectable, &IID_IReference_INT32, (void **)&iref_int32);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IReference_INT32_QueryInterface(iref_int32, &IID_IPropertyValue, (void **)&value);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            if (SUCCEEDED(hr))
            {
                check_identity(inspectable, value);
                ret = FALSE;
                hr = IPropertyValue_get_IsNumericScalar(value, &ret);
                ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
                ok(ret == TRUE, "Expected a numeric scalar.\n");
                IPropertyValue_Release(value);
            }
            IReference_INT32_Release(iref_int32);
        }
        IInspectable_Release(inspectable);
    }

    IPropertyValueStatics_Release(statics);
    IActivationFactory_Release(factory);
    WindowsDeleteString(str);
    RoUninitialize();
}

#define test_metadata_file_paths(paths, count, exp_path, exp_path_wow64) \
    test_metadata_file_paths_(__LINE__, paths, count, exp_path, exp_path_wow64)
static void test_metadata_file_paths_(int line, HSTRING *paths, UINT32 count, const WCHAR *exp_path,
                                      const WCHAR *exp_path_wow64)
{
    UINT32 i;

    ok_(__FILE__, line)(count == 1, "got count %I32u\n", count);
    if (count)
    {
        const WCHAR *str = WindowsGetStringRawBuffer(paths[0], NULL);

        ok((!is_wow64 && !wcsicmp(str, exp_path)) || (is_wow64 && !wcsicmp(str, exp_path_wow64)) ||
               broken(is_wow64 && !wcsicmp(str, exp_path_wow64)) /* win8, win10 1507 */,
           "got %s\n", wine_dbgstr_w(str));
    }

    for (i = 0; i < count; i++)
        WindowsDeleteString(paths[i]);
    CoTaskMemFree(paths);
}

static void test_RoResolveNamespace(void)
{
    static const WCHAR foundation[] = L"c:\\windows\\system32\\winmetadata\\windows.foundation.winmd";
    static const WCHAR foundation_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.foundation.winmd";
    static const WCHAR networking[] = L"c:\\windows\\system32\\winmetadata\\windows.networking.winmd";
    static const WCHAR networking_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.networking.winmd";
    static const WCHAR ui[] = L"c:\\windows\\system32\\winmetadata\\windows.ui.winmd";
    static const WCHAR ui_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.ui.winmd";
    static const WCHAR ui_xaml[] = L"c:\\windows\\system32\\winmetadata\\windows.ui.xaml.winmd";
    static const WCHAR ui_xaml_wow64[] = L"c:\\windows\\sysnative\\winmetadata\\windows.ui.xaml.winmd";

    static void *dummy = (void *)0xdeadbeef;
    HSTRING name, *paths = dummy, *namespaces = dummy;
    DWORD count = 0xdeadbeef, count2 = 0xdeadbeef, i;
    HSTRING_HEADER hdr;
    HRESULT hr;
    static const struct
    {
        const WCHAR *namespace;
        DWORD        len_namespace;
        const WCHAR *path;
        const WCHAR *path_wow64;
    }
    tests[] =
    {
        { L"Windows.Networking.Connectivity", ARRAY_SIZE(L"Windows.Networking.Connectivity") - 1,
          networking, networking_wow64 },
        { L"Windows.Foundation", ARRAY_SIZE(L"Windows.Foundation") - 1,
          foundation, foundation_wow64 },
        { L"Windows.Foundation.Collections", ARRAY_SIZE(L"Windows.Foundation.Collections") - 1,
            foundation, foundation_wow64 },
        { L"Windows.Foundation.NonExistent", ARRAY_SIZE(L"Windows.Foundation.NonExistent") - 1,
            foundation, foundation_wow64 },
        { L"Windows.UI", ARRAY_SIZE(L"Windows.UI") - 1, ui, ui_wow64 },
        { L"Windows.UI.Xaml", ARRAY_SIZE(L"Windows.UI.Xaml") - 1, ui_xaml, ui_xaml_wow64 },
    };

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "got %#lx\n", hr);

    hr = RoResolveNamespace(NULL, NULL, 0, NULL, &count, &paths, &count2, &namespaces);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!count, "got count %lu\n", count);
    ok(!count2, "got count2 %lu\n", count2);
    ok(!paths, "got paths %p\n", paths);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    paths = dummy;
    count = 0xdeadbeef;
    WindowsCreateStringReference(L"Windows.Foundation\0", wcslen(L"Windows.Foundation") + 1, &hdr, &name);
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, &paths, NULL, NULL);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!count, "got count %lu\n", count);
    ok(!paths, "got paths %p\n", paths);

    WindowsCreateStringReference(L"Windows..Foundation", wcslen(L"Windows..Foundation"), &hdr, &name);
    paths = dummy;
    count = 0xdeadbeef;
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, &paths, NULL, NULL);
    ok(hr == RO_E_METADATA_NAME_NOT_FOUND, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);
    ok(!count, "got count %lu\n", count);

    paths = dummy;
    hr = RoResolveNamespace(name, NULL, 0, NULL, NULL, &paths, NULL, NULL);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);

    count = 0xdeadbeef;
    namespaces = dummy;
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, NULL, NULL, &namespaces);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!count, "got count %lu\n", count);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    paths = namespaces = dummy;
    hr = RoResolveNamespace(name, NULL, 0, NULL, NULL, &paths, NULL, &namespaces);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    count = count2 = 0xdeadbeef;
    hr = RoResolveNamespace(name, NULL, 0, NULL, &count, NULL, &count2, NULL);
    ok(hr == E_INVALIDARG, "got hr %#lx\n", hr);
    ok(!paths, "got paths %p\n", paths);
    ok(!namespaces, "got namespaces %p\n", namespaces);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%lu: ", i);
        hr = WindowsCreateString(tests[i].namespace, tests[i].len_namespace, &name);
        ok(hr == S_OK, "got %#lx\n", hr);

        count = 0;
        paths = NULL;
        hr = RoResolveNamespace(name, NULL, 0, NULL, &count, &paths, 0, NULL);
        todo_wine_if(hr == RO_E_METADATA_NAME_NOT_FOUND) ok(hr == S_OK, "got %#lx\n", hr);
        todo_wine_if(hr == RO_E_METADATA_NAME_NOT_FOUND)
            test_metadata_file_paths(paths, count, tests[i].path, tests[i].path_wow64);

        WindowsDeleteString(name);
        winetest_pop_context();
    }

    RoUninitialize();
}

static void test_RoParseTypeName(void)
{
    static const struct
    {
        const WCHAR *type_name;
        HRESULT hr;
        DWORD parts_count;
        const WCHAR *parts[16];
    }
    tests[] =
    {
        /* Invalid type names */
        {L"", E_INVALIDARG},
        {L" ", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"`", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"<", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L">", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L",", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"`<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a b", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a,b", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"1<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L" a", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L" a ", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a<", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`1<>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a<b>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`<b> ", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"`1<b>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L" a`1<b>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`1<b>c", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`1<b,>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`2<b, <c, d>>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`10<b1, b2, b3, b4, b5, b6, b7, b8, b9, b10>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`0xa<b1, b2, b3, b4, b5, b6, b7, b8, b9, b10>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        {L"a`a<b1, b2, b3, b4, b5, b6, b7, b8, b9, b10>", RO_E_METADATA_INVALID_TYPE_FORMAT},
        /* Valid type names */
        {L"1", S_OK, 1, {L"1"}},
        {L"a", S_OK, 1, {L"a"}},
        {L"-", S_OK, 1, {L"-"}},
        {L"a ", S_OK, 1, {L"a"}},
        {L"0`1<b>", S_OK, 2, {L"0`1", L"b"}},
        {L"a`1<b>", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1<b> ", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1<b >", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1< b>", S_OK, 2, {L"a`1", L"b"}},
        {L"a`1< b >", S_OK, 2, {L"a`1", L"b"}},
        {L"a`2<b,c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`2<b, c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`2<b ,c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`2<b , c>", S_OK, 3, {L"a`2", L"b", L"c"}},
        {L"a`3<b, c, d>", S_OK, 4, {L"a`3", L"b", L"c", L"d"}},
        {L"a`1<b`1<c>>", S_OK, 3, {L"a`1", L"b`1", L"c"}},
        {L"a`1<b`2<c, d>>", S_OK, 4, {L"a`1", L"b`2", L"c", L"d"}},
        {L"a`2<b`2<c, d>, e>", S_OK, 5, {L"a`2", L"b`2", L"c", L"d", L"e"}},
        {L"a`2<b, c`2<d, e>>", S_OK, 5, {L"a`2", L"b", L"c`2", L"d", L"e"}},
        {L"a`9<b1, b2, b3, b4, b5, b6, b7, b8, b9>", S_OK, 10, {L"a`9", L"b1", L"b2", L"b3", L"b4", L"b5", L"b6", L"b7", L"b8", L"b9"}},
        {L"Windows.Foundation.IExtensionInformation", S_OK, 1, {L"Windows.Foundation.IExtensionInformation"}},
        {L"Windows.Foundation.IReference`1<Windows.UI.Color>", S_OK, 2, {L"Windows.Foundation.IReference`1", L"Windows.UI.Color"}},
        {L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IMapView`2<Windows.Foundation.Collections.IVector`1<String>, String>>",
         S_OK, 5, {L"Windows.Foundation.Collections.IIterator`1",
                   L"Windows.Foundation.Collections.IMapView`2",
                   L"Windows.Foundation.Collections.IVector`1",
                   L"String",
                   L"String"}},
    };
    HSTRING type_name, *parts;
    const WCHAR *buffer;
    DWORD parts_count;
    unsigned int i, j;
    HRESULT hr;

    /* Parameter checks */
    hr = WindowsCreateString(L"a", 1, &type_name);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = RoParseTypeName(NULL, &parts_count, &parts);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    /* Crash on Windows */
    if (0)
    {
    hr = RoParseTypeName(type_name, NULL, &parts);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);

    hr = RoParseTypeName(type_name, &parts_count, NULL);
    ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
    }

    hr = RoParseTypeName(type_name, &parts_count, &parts);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(parts_count == 1, "Got unexpected %ld.\n", parts_count);
    hr = WindowsDeleteString(parts[0]);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    CoTaskMemFree(parts);
    hr = WindowsDeleteString(type_name);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    /* Parsing checks */
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s", wine_dbgstr_w(tests[i].type_name));

        if (tests[i].type_name)
        {
            hr = WindowsCreateString(tests[i].type_name, wcslen(tests[i].type_name), &type_name);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }
        else
        {
            type_name = NULL;
        }

        parts_count = 0;
        hr = RoParseTypeName(type_name, &parts_count, &parts);
        ok(hr == tests[i].hr, "Got unexpected hr %#lx.\n", hr);
        if (FAILED(hr))
        {
            hr = WindowsDeleteString(type_name);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            winetest_pop_context();
            continue;
        }
        ok(parts_count == tests[i].parts_count, "Got unexpected %lu.\n", parts_count);

        for (j = 0; j < parts_count; j++)
        {
            winetest_push_context("%s", wine_dbgstr_w(tests[i].parts[j]));

            buffer = WindowsGetStringRawBuffer(parts[j], NULL);
            ok(!lstrcmpW(tests[i].parts[j], buffer), "Got unexpected %s.\n", wine_dbgstr_w(buffer));
            hr = WindowsDeleteString(parts[j]);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

            winetest_pop_context();
        }
        CoTaskMemFree(parts);

        hr = WindowsDeleteString(type_name);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        winetest_pop_context();
    }
}

struct map_view_value
{
    IInspectable IInspectable_iface;
    LONG ref;
    unsigned int destroyed;
    IMap_HSTRING_IInspectable *map;
};

static HRESULT WINAPI map_view_value_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IAgileObject )) return E_NOINTERFACE;
    IInspectable_AddRef( (*out = iface) );
    return S_OK;
}

static ULONG WINAPI map_view_value_AddRef( IInspectable *iface )
{
    struct map_view_value *value = CONTAINING_RECORD( iface, struct map_view_value, IInspectable_iface );
    return InterlockedIncrement( &value->ref );
}

static ULONG WINAPI map_view_value_Release( IInspectable *iface )
{
    struct map_view_value *value = CONTAINING_RECORD( iface, struct map_view_value, IInspectable_iface );
    ULONG ref = InterlockedDecrement( &value->ref );
    UINT32 size = 0xdeadbeef;
    HRESULT hr;

    if (!ref)
    {
        ++value->destroyed;
        /* The view must keep the map alive throughout its value callbacks. */
        hr = IMap_HSTRING_IInspectable_get_Size( value->map, &size );
        ok( hr == S_OK, "get_Size failed, hr %#lx.\n", hr );
        ok( !size, "Got size %u.\n", size );
    }
    return ref;
}

static HRESULT WINAPI map_view_value_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_value_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_value_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    return E_NOTIMPL;
}

static const IInspectableVtbl map_view_value_vtbl =
{
    map_view_value_QueryInterface,
    map_view_value_AddRef,
    map_view_value_Release,
    map_view_value_GetIids,
    map_view_value_GetRuntimeClassName,
    map_view_value_GetTrustLevel,
};

static void test_map_view_release(void)
{
    IActivationFactory *factory;
    HRESULT hr;
    unsigned int mode, i;

    /* Custom value acceptance and exact view retention are not qualified on Windows. */
    if (strcmp( winetest_platform, "wine" ))
    {
        win_skip( "Wine map view ownership regression.\n" );
        return;
    }

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = get_activation_factory( RuntimeClass_Windows_Foundation_Collections_PropertySet, &factory );
    if (FAILED(hr)) goto done;

    for (mode = 0; mode < 2; ++mode)
    {
        struct map_view_value values[2] = {0};
        IMap_HSTRING_IInspectable *map = NULL;
        IMapView_HSTRING_IInspectable *view = NULL;
        IIterable_IKeyValuePair_HSTRING_IInspectable *iterable = NULL;
        IIterator_IKeyValuePair_HSTRING_IInspectable *iterator = NULL;
        IInspectable *inspectable;
        HSTRING keys[2] = {0};
        boolean replaced;

        winetest_push_context( "mode %u", mode );
        hr = IActivationFactory_ActivateInstance( factory, &inspectable );
        ok( hr == S_OK, "ActivateInstance failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto next;
        hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
        IInspectable_Release( inspectable );
        ok( hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto next;

        for (i = 0; i < ARRAY_SIZE(values); ++i)
        {
            values[i].IInspectable_iface.lpVtbl = &map_view_value_vtbl;
            values[i].ref = 1;
            values[i].map = map; /* borrowed; the view owns the map during the final callback */
            hr = WindowsCreateString( i ? L"second" : L"first", i ? 6 : 5, &keys[i] );
            ok( hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr );
            if (FAILED(hr)) goto next;
            hr = IMap_HSTRING_IInspectable_Insert( map, keys[i], &values[i].IInspectable_iface, &replaced );
            ok( hr == S_OK, "Insert failed, hr %#lx.\n", hr );
            if (FAILED(hr)) goto next;
            ok( !replaced, "Unexpected replacement.\n" );
            ok( values[i].ref == 2, "Got value %u ref %ld.\n", i, values[i].ref );
        }
        hr = IMap_HSTRING_IInspectable_GetView( map, &view );
        ok( hr == S_OK, "GetView failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto next;
        if (mode)
        {
            hr = IMapView_HSTRING_IInspectable_QueryInterface( view,
                    &IID_IIterable_IKeyValuePair_HSTRING_IInspectable, (void **)&iterable );
            ok( hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr );
            if (FAILED(hr)) goto next;
            hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
            IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
            iterable = NULL;
            ok( hr == S_OK, "First failed, hr %#lx.\n", hr );
            if (FAILED(hr)) goto next;
        }
        for (i = 0; i < ARRAY_SIZE(values); ++i)
            ok( values[i].ref == 3, "Got value %u ref %ld.\n", i, values[i].ref );

        if (mode)
        {
            hr = IMap_HSTRING_IInspectable_Clear( map );
            ok( hr == S_OK, "Clear failed, hr %#lx.\n", hr );
        }
        else for (i = 0; i < ARRAY_SIZE(keys); ++i)
        {
            hr = IMap_HSTRING_IInspectable_Remove( map, keys[i] );
            ok( hr == S_OK, "Remove failed, hr %#lx.\n", hr );
        }
        IMap_HSTRING_IInspectable_Release( map );
        map = NULL;
        for (i = 0; i < ARRAY_SIZE(values); ++i)
        {
            ok( values[i].ref == 2, "Got value %u ref %ld.\n", i, values[i].ref );
            IInspectable_Release( &values[i].IInspectable_iface );
            ok( values[i].ref == 1, "Got value %u ref %ld.\n", i, values[i].ref );
            ok( !values[i].destroyed, "Value %u destroyed prematurely.\n", i );
        }
        IMapView_HSTRING_IInspectable_Release( view );
        view = NULL;
        if (iterator)
        {
            for (i = 0; i < ARRAY_SIZE(values); ++i)
            {
                ok( values[i].ref == 1, "Got value %u ref %ld.\n", i, values[i].ref );
                ok( !values[i].destroyed, "Value %u destroyed before iterator release.\n", i );
            }
            IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
            iterator = NULL;
        }
        for (i = 0; i < ARRAY_SIZE(values); ++i)
        {
            ok( !values[i].ref, "Got value %u ref %ld.\n", i, values[i].ref );
            ok( values[i].destroyed == 1, "Value %u destroyed %u times.\n", i, values[i].destroyed );
        }
next:
        if (iterator) IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
        if (iterable) IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
        if (view) IMapView_HSTRING_IInspectable_Release( view );
        if (map) IMap_HSTRING_IInspectable_Release( map );
        for (i = 0; i < ARRAY_SIZE(keys); ++i) WindowsDeleteString( keys[i] );
        winetest_pop_context();
    }
    IActivationFactory_Release( factory );
done:
    RoUninitialize();
}


/* Local regression controls, not native assertions about custom COM values or
 * the timing of map invalidation. The harness keeps a live map reference across
 * every callback; no callback uses an object after its controlling final Release. */
struct map_reentrant_value
{
    IInspectable IInspectable_iface;
    LONG ref;
    LONG armed;
    LONG destroyed;
    LONG revived;
    LONG callbacks;
    HRESULT clear_hr;
    IMap_HSTRING_IInspectable *map; /* borrowed from the still-live harness */
    struct map_reentrant_value *second;
};

static HRESULT WINAPI map_reentrant_value_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IInspectable ) &&
        !IsEqualGUID( iid, &IID_IAgileObject )) return E_NOINTERFACE;
    IInspectable_AddRef( (*out = iface) );
    return S_OK;
}

static ULONG WINAPI map_reentrant_value_AddRef( IInspectable *iface )
{
    struct map_reentrant_value *value = CONTAINING_RECORD( iface, struct map_reentrant_value, IInspectable_iface );
    ULONG ref = InterlockedIncrement( &value->ref );

    if (ref == 1) InterlockedIncrement( &value->revived );
    if (InterlockedExchange( &value->armed, 0 ))
    {
        InterlockedIncrement( &value->callbacks );
        value->clear_hr = IMap_HSTRING_IInspectable_Clear( value->map );
        if (value->second)
            ok( !value->second->destroyed, "Second value destroyed inside snapshot AddRef/Clear.\n" );
    }
    return ref;
}

static ULONG WINAPI map_reentrant_value_Release( IInspectable *iface )
{
    struct map_reentrant_value *value = CONTAINING_RECORD( iface, struct map_reentrant_value, IInspectable_iface );
    ULONG ref = InterlockedDecrement( &value->ref );

    if (!ref) InterlockedIncrement( &value->destroyed );
    /* Stack storage deliberately survives a broken implementation's premature
     * Release, so the retention assertion can detect it without freeing memory. */
    return ref;
}

static const IInspectableVtbl map_reentrant_value_vtbl =
{
    map_reentrant_value_QueryInterface,
    map_reentrant_value_AddRef,
    map_reentrant_value_Release,
    map_view_value_GetIids,
    map_view_value_GetRuntimeClassName,
    map_view_value_GetTrustLevel,
};

static void test_map_reentrant_snapshot(void)
{
    IActivationFactory *factory = NULL;
    unsigned int mode, i;
    HRESULT hr;

    if (strcmp( winetest_platform, "wine" ))
    {
        win_skip( "Wine map reentrant storage regression; native policy is unqualified.\n" );
        return;
    }
    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = get_activation_factory( RuntimeClass_Windows_Foundation_Collections_PropertySet, &factory );
    if (FAILED(hr)) goto done;

    /* Positive snapshot, GetView/Clear, raw First/Clear, Insert/Clear, Lookup/Clear. */
    for (mode = 0; mode < 5; ++mode)
    {
        struct map_reentrant_value values[3] = {0};
        IMap_HSTRING_IInspectable *map = NULL;
        IMapView_HSTRING_IInspectable *view = NULL;
        IIterable_IKeyValuePair_HSTRING_IInspectable *iterable = NULL;
        IIterator_IKeyValuePair_HSTRING_IInspectable *iterator = NULL;
        IInspectable *inspectable = NULL, *lookup = NULL;
        HSTRING keys[2] = {0};
        UINT32 size = 0xdeadbeef;
        boolean replaced = FALSE;
        BOOL owned[3] = {TRUE, TRUE, TRUE};

        winetest_push_context( "mode %u", mode );
        for (i = 0; i < ARRAY_SIZE(values); ++i)
        {
            values[i].IInspectable_iface.lpVtbl = &map_reentrant_value_vtbl;
            values[i].ref = 1;
            values[i].clear_hr = E_UNEXPECTED;
        }
        hr = IActivationFactory_ActivateInstance( factory, &inspectable );
        ok( hr == S_OK && inspectable, "ActivateInstance failed, hr %#lx, instance %p.\n", hr, inspectable );
        if (FAILED(hr) || !inspectable) goto next;
        hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
        IInspectable_Release( inspectable );
        inspectable = NULL;
        ok( hr == S_OK && map, "Map QI failed, hr %#lx, map %p.\n", hr, map );
        if (FAILED(hr) || !map) goto next;
        for (i = 0; i < ARRAY_SIZE(values); ++i) values[i].map = map;
        for (i = 0; i < ARRAY_SIZE(keys); ++i)
        {
            hr = WindowsCreateString( i ? L"b" : L"a", 1, &keys[i] );
            ok( hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr );
            if (FAILED(hr)) goto next;
            hr = IMap_HSTRING_IInspectable_Insert( map, keys[i], &values[i].IInspectable_iface, &replaced );
            ok( hr == S_OK && !replaced, "Insert failed, hr %#lx, replaced %u.\n", hr, replaced );
            if (FAILED(hr)) goto next;
            IInspectable_Release( &values[i].IInspectable_iface );
            owned[i] = FALSE;
            ok( values[i].ref == 1, "Value %u ref %ld.\n", i, values[i].ref );
        }
        if (mode == 1 || mode == 2)
        {
            values[0].second = &values[1];
            values[0].armed = 1;
        }
        if (mode <= 1)
        {
            hr = IMap_HSTRING_IInspectable_GetView( map, &view );
            ok( hr == S_OK && view, "GetView failed, hr %#lx, view %p.\n", hr, view );
            if (FAILED(hr) || !view) goto next;
            hr = IMapView_HSTRING_IInspectable_get_Size( view, &size );
            ok( hr == (mode ? E_CHANGED_STATE : S_OK), "View size hr %#lx.\n", hr );
            if (!mode) ok( size == 2, "View size %u.\n", size );
            if (!mode)
            {
                hr = IMap_HSTRING_IInspectable_Clear( map );
                ok( hr == S_OK, "Clear failed, hr %#lx.\n", hr );
            }
            for (i = 0; i < 2; ++i)
            {
                ok( values[i].ref == 1, "Value %u ref %ld after snapshot/Clear.\n", i, values[i].ref );
                ok( !values[i].destroyed, "Value %u destroyed before view release.\n", i );
            }
        }
        else if (mode == 2)
        {
            hr = IMap_HSTRING_IInspectable_QueryInterface( map,
                    &IID_IIterable_IKeyValuePair_HSTRING_IInspectable, (void **)&iterable );
            ok( hr == S_OK && iterable, "Iterable QI failed, hr %#lx, iterable %p.\n", hr, iterable );
            if (FAILED(hr) || !iterable) goto next;
            hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
            /* Existing Wine policy: the mutation invalidates the captured view. */
            ok( hr == E_CHANGED_STATE, "First returned hr %#lx.\n", hr );
        }
        else if (mode == 3)
        {
            values[2].armed = 1;
            replaced = TRUE;
            hr = IMap_HSTRING_IInspectable_Insert( map, keys[0], &values[2].IInspectable_iface, &replaced );
            ok( hr == S_OK && !replaced, "Reentrant Insert hr %#lx, replaced %u.\n", hr, replaced );
            if (FAILED(hr)) goto next;
            hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
            ok( hr == S_OK && size == 1, "Inserted map size %u, hr %#lx.\n", size, hr );
            hr = IMap_HSTRING_IInspectable_Lookup( map, keys[0], &lookup );
            ok( hr == S_OK && lookup == &values[2].IInspectable_iface,
                    "Inserted value lost, hr %#lx, value %p.\n", hr, lookup );
            if (lookup) IInspectable_Release( lookup );
            lookup = NULL;
            ok( values[2].callbacks == 1 && values[2].clear_hr == S_OK,
                    "Insert callback count %ld, hr %#lx.\n", values[2].callbacks, values[2].clear_hr );
        }
        else
        {
            values[0].armed = 1;
            hr = IMap_HSTRING_IInspectable_Lookup( map, keys[0], &lookup );
            ok( hr == S_OK && lookup == &values[0].IInspectable_iface,
                    "Lookup value lost, hr %#lx, value %p.\n", hr, lookup );
            ok( !values[0].destroyed, "Lookup value destroyed before return.\n" );
            if (lookup) IInspectable_Release( lookup );
            lookup = NULL;
        }
        if (mode == 1 || mode == 2 || mode == 4)
            ok( values[0].callbacks == 1 && values[0].clear_hr == S_OK,
                    "Snapshot/lookup callback count %ld, hr %#lx.\n", values[0].callbacks, values[0].clear_hr );
        if (mode != 3)
        {
            hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
            ok( hr == S_OK && !size, "Map size %u after Clear, hr %#lx.\n", size, hr );
        }
next:
        if (lookup) IInspectable_Release( lookup );
        if (iterator) IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
        if (iterable) IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
        if (view) IMapView_HSTRING_IInspectable_Release( view );
        /* Keep the harness map reference until every possible value callback ends. */
        if (map) IMap_HSTRING_IInspectable_Clear( map );
        for (i = 0; i < ARRAY_SIZE(values); ++i)
        {
            values[i].armed = 0;
            if (owned[i]) IInspectable_Release( &values[i].IInspectable_iface );
            ok( !values[i].ref, "Value %u leaked ref %ld.\n", i, values[i].ref );
            ok( values[i].destroyed == 1, "Value %u destroyed %ld times.\n", i, values[i].destroyed );
            ok( !values[i].revived, "Value %u revived %ld times.\n", i, values[i].revived );
        }
        if (map) IMap_HSTRING_IInspectable_Release( map );
        if (inspectable) IInspectable_Release( inspectable );
        for (i = 0; i < ARRAY_SIZE(keys); ++i) WindowsDeleteString( keys[i] );
        winetest_pop_context();
    }
done:
    if (factory) IActivationFactory_Release( factory );
    RoUninitialize();
}

static void check_map_getmany_pair( IKeyValuePair_HSTRING_IInspectable *pair, HSTRING *keys,
                                   unsigned int *seen )
{
    IInspectable *inspectable = NULL;
    IPropertyValue *property = NULL;
    HSTRING key = NULL;
    UINT32 value = 0;
    unsigned int i;
    HRESULT hr;
    INT32 order;

    hr = IKeyValuePair_HSTRING_IInspectable_get_Key( pair, &key );
    ok( hr == S_OK, "get_Key failed, hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    for (i = 0; i < 3; ++i)
    {
        hr = WindowsCompareStringOrdinal( key, keys[i], &order );
        ok( hr == S_OK, "WindowsCompareStringOrdinal failed, hr %#lx.\n", hr );
        if (SUCCEEDED(hr) && !order) break;
    }
    WindowsDeleteString( key );
    ok( i < 3, "Unexpected pair key.\n" );
    if (i == 3) return;
    ok( !(*seen & (1u << i)), "Duplicate entry %u.\n", i );
    *seen |= 1u << i;

    hr = IKeyValuePair_HSTRING_IInspectable_get_Value( pair, &inspectable );
    ok( hr == S_OK, "get_Value failed, hr %#lx.\n", hr );
    ok( !!inspectable, "No pair value.\n" );
    if (FAILED(hr) || !inspectable) return;
    hr = IInspectable_QueryInterface( inspectable, &IID_IPropertyValue, (void **)&property );
    IInspectable_Release( inspectable );
    ok( hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IPropertyValue_GetUInt32( property, &value );
    ok( hr == S_OK, "GetUInt32 failed, hr %#lx.\n", hr );
    ok( value == 1000 + i, "Entry %u has value %u.\n", i, value );
    IPropertyValue_Release( property );
}

static void test_map_getmany(void)
{
    static const struct
    {
        UINT32 capacities[7];
        unsigned int calls;
    }
    tests[] =
    {
        {{0, 1, 0, 1, 1, 4, 0}, 7},
        {{0, 4, 4, 0}, 4},
        {{0, 3, 4, 0}, 4},
    };
    IActivationFactory *factory = NULL;
    IPropertyValueStatics *statics = NULL;
    IMap_HSTRING_IInspectable *map = NULL;
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable = NULL;
    IIterator_IKeyValuePair_HSTRING_IInspectable *iterator = NULL;
    IInspectable *inspectable;
    HSTRING name, keys[3] = {0};
    unsigned int mode, call, i, seen, consumed;
    boolean replaced, has_current;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = get_activation_factory( RuntimeClass_Windows_Foundation_Collections_PropertySet, &factory );
    if (FAILED(hr)) goto done;
    hr = WindowsCreateString( RuntimeClass_Windows_Foundation_PropertyValue,
                             wcslen( RuntimeClass_Windows_Foundation_PropertyValue ), &name );
    ok( hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK, "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "ActivateInstance failed, hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    IInspectable_Release( inspectable );
    ok( hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    for (i = 0; i < ARRAY_SIZE(keys); ++i)
    {
        WCHAR key[] = L"a";

        key[0] += i;
        hr = WindowsCreateString( key, 1, &keys[i] );
        ok( hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto done;
        hr = IPropertyValueStatics_CreateUInt32( statics, 1000 + i, &inspectable );
        ok( hr == S_OK, "CreateUInt32 failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto done;
        hr = IMap_HSTRING_IInspectable_Insert( map, keys[i], inspectable, &replaced );
        IInspectable_Release( inspectable );
        ok( hr == S_OK, "Insert failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto done;
        ok( !replaced, "Unexpected replacement.\n" );
    }
    hr = IMap_HSTRING_IInspectable_QueryInterface( map,
            &IID_IIterable_IKeyValuePair_HSTRING_IInspectable, (void **)&iterable );
    ok( hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    for (mode = 0; mode < ARRAY_SIZE(tests); ++mode)
    {
        winetest_push_context( "mode %u", mode );
        hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
        ok( hr == S_OK, "First failed, hr %#lx.\n", hr );
        if (FAILED(hr))
        {
            winetest_pop_context();
            goto done;
        }
        seen = consumed = 0;
        for (call = 0; call < tests[mode].calls; ++call)
        {
            IKeyValuePair_HSTRING_IInspectable *items[4] = {0}, *current = NULL;
            HSTRING current_key = NULL, key = NULL;
            UINT32 capacity = tests[mode].capacities[call], expected = min( capacity, 3 - consumed );
            UINT count = 0xdeadbeef;
            INT32 order;
            HRESULT many_hr;

            winetest_push_context( "call %u, capacity %u", call, capacity );
            hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &has_current );
            ok( hr == S_OK, "get_HasCurrent failed, hr %#lx.\n", hr );
            ok( has_current == (consumed < 3), "Unexpected HasCurrent %u.\n", has_current );
            if (consumed < 3)
            {
                hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &current );
                ok( hr == S_OK, "get_Current failed, hr %#lx.\n", hr );
                if (SUCCEEDED(hr) && current)
                {
                    hr = IKeyValuePair_HSTRING_IInspectable_get_Key( current, &current_key );
                    ok( hr == S_OK, "get_Key failed, hr %#lx.\n", hr );
                    IKeyValuePair_HSTRING_IInspectable_Release( current );
                    current = NULL;
                }
            }
            hr = many_hr = IIterator_IKeyValuePair_HSTRING_IInspectable_GetMany( iterator, capacity, items, &count );
            ok( hr == S_OK, "GetMany failed, hr %#lx.\n", hr );
            if (SUCCEEDED(hr))
            {
                ok( count <= capacity, "Count %u exceeds capacity %u.\n", count, capacity );
                ok( count == expected, "Got count %u, expected %u.\n", count, expected );
                /* Keep a faulty count from making the regression read beyond its buffer. */
                for (i = 0; i < min( count, capacity ); ++i)
                {
                    ok( !!items[i], "Uninitialized pair %u.\n", i );
                    if (items[i]) check_map_getmany_pair( items[i], keys, &seen );
                }
                if (count && capacity && items[0] && current_key)
                {
                    hr = IKeyValuePair_HSTRING_IInspectable_get_Key( items[0], &key );
                    ok( hr == S_OK, "get_Key failed, hr %#lx.\n", hr );
                    if (SUCCEEDED(hr))
                    {
                        hr = WindowsCompareStringOrdinal( current_key, key, &order );
                        ok( hr == S_OK, "WindowsCompareStringOrdinal failed, hr %#lx.\n", hr );
                        ok( !order, "GetMany did not start at Current.\n" );
                    }
                    WindowsDeleteString( key );
                }
                if (!capacity && consumed < 3 && current_key)
                {
                    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &current );
                    ok( hr == S_OK, "get_Current failed, hr %#lx.\n", hr );
                    if (SUCCEEDED(hr) && current)
                    {
                        hr = IKeyValuePair_HSTRING_IInspectable_get_Key( current, &key );
                        ok( hr == S_OK, "get_Key failed, hr %#lx.\n", hr );
                        if (SUCCEEDED(hr))
                        {
                            hr = WindowsCompareStringOrdinal( current_key, key, &order );
                            ok( hr == S_OK, "WindowsCompareStringOrdinal failed, hr %#lx.\n", hr );
                            ok( !order, "Zero capacity advanced Current.\n" );
                        }
                        WindowsDeleteString( key );
                        IKeyValuePair_HSTRING_IInspectable_Release( current );
                    }
                }
            }
            WindowsDeleteString( current_key );
            /* Release every returned reference without asserting unused-slot behavior. */
            if (SUCCEEDED(many_hr))
                for (i = 0; i < capacity; ++i)
                    if (items[i]) IKeyValuePair_HSTRING_IInspectable_Release( items[i] );
            consumed += expected;
            hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &has_current );
            ok( hr == S_OK, "get_HasCurrent failed, hr %#lx.\n", hr );
            ok( has_current == (consumed < 3), "Unexpected HasCurrent %u.\n", has_current );
            winetest_pop_context();
        }
        ok( seen == 7, "Got entries mask %#x.\n", seen );
        IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
        iterator = NULL;
        winetest_pop_context();
    }
done:
    if (iterator) IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
    if (iterable) IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    if (map) IMap_HSTRING_IInspectable_Release( map );
    if (statics) IPropertyValueStatics_Release( statics );
    if (factory) IActivationFactory_Release( factory );
    for (i = 0; i < ARRAY_SIZE(keys); ++i) WindowsDeleteString( keys[i] );
    RoUninitialize();
}

/* Test only the documented partition contract, without assuming native split
 * availability, partition sizes/order, or behavior after map mutation. */
static unsigned int check_map_split_view( IMapView_HSTRING_IInspectable *view, HSTRING *keys, UINT32 count )
{
    unsigned int mask = 0;
    UINT32 i, size = 0, found_count = 0;
    HRESULT hr;

    hr = IMapView_HSTRING_IInspectable_get_Size( view, &size );
    ok( hr == S_OK, "get_Size failed, hr %#lx.\n", hr );
    for (i = 0; i < count; ++i)
    {
        IInspectable *inspectable = NULL;
        IPropertyValue *property = NULL;
        UINT32 value = 0;
        boolean found = FALSE;

        hr = IMapView_HSTRING_IInspectable_HasKey( view, keys[i], &found );
        ok( hr == S_OK, "HasKey failed, hr %#lx.\n", hr );
        if (FAILED(hr) || !found) continue;
        mask |= 1u << i;
        ++found_count;
        hr = IMapView_HSTRING_IInspectable_Lookup( view, keys[i], &inspectable );
        ok( hr == S_OK, "Lookup failed, hr %#lx.\n", hr );
        ok( !!inspectable, "No value for key %u.\n", i );
        if (FAILED(hr) || !inspectable) continue;
        hr = IInspectable_QueryInterface( inspectable, &IID_IPropertyValue, (void **)&property );
        IInspectable_Release( inspectable );
        ok( hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr );
        ok( !!property, "No property value for key %u.\n", i );
        if (FAILED(hr) || !property) continue;
        hr = IPropertyValue_GetUInt32( property, &value );
        ok( hr == S_OK, "GetUInt32 failed, hr %#lx.\n", hr );
        ok( value == 2000 + i, "Key %u has value %u.\n", i, value );
        IPropertyValue_Release( property );
    }
    ok( size == found_count, "Size %u, found %u known keys.\n", size, found_count );
    return mask;
}

static BOOL get_map_split( IMapView_HSTRING_IInspectable *view, IMapView_HSTRING_IInspectable **first,
                          IMapView_HSTRING_IInspectable **second )
{
    IMapView_HSTRING_IInspectable *a = NULL, *b = NULL;
    UINT32 size = 0;
    HRESULT hr;

    *first = *second = NULL;
    hr = IMapView_HSTRING_IInspectable_get_Size( view, &size );
    ok( hr == S_OK, "get_Size failed, hr %#lx.\n", hr );
    if (FAILED(hr)) return FALSE;
    hr = IMapView_HSTRING_IInspectable_Split( view, &a, &b );
    ok( hr == S_OK, "Split failed, hr %#lx.\n", hr );
    /* Failed-call output ownership is not established. Do not dereference or
     * release outputs that may be uninitialized or dangling on failure. */
    if (FAILED(hr)) return FALSE;
    /* This is Wine's chosen policy, not a requirement on native maps. */
    if (!strcmp( winetest_platform, "wine" ))
    {
        if (size >= 2) ok( a && b, "Wine did not split a view of size %u.\n", size );
        else ok( !a && !b, "Wine split a view of size %u.\n", size );
    }
    ok( !!a == !!b, "Only one split view returned, %p, %p.\n", a, b );
    if (!a || !b)
    {
        if (a) IMapView_HSTRING_IInspectable_Release( a );
        if (b) IMapView_HSTRING_IInspectable_Release( b );
        return FALSE;
    }
    *first = a;
    *second = b;
    return TRUE;
}

static void test_map_split(void)
{
    static const UINT32 counts[] = {0, 1, 2, 3, 5};
    IPropertyValueStatics *statics = NULL;
    IActivationFactory *factory = NULL;
    HSTRING name, keys[5] = {0};
    unsigned int test, i;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = get_activation_factory( RuntimeClass_Windows_Foundation_Collections_PropertySet, &factory );
    if (FAILED(hr)) goto done;
    hr = WindowsCreateString( RuntimeClass_Windows_Foundation_PropertyValue,
                             wcslen( RuntimeClass_Windows_Foundation_PropertyValue ), &name );
    ok( hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK, "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;
    for (i = 0; i < ARRAY_SIZE(keys); ++i)
    {
        WCHAR key[] = L"a";

        key[0] += i;
        hr = WindowsCreateString( key, 1, &keys[i] );
        ok( hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto done;
    }
    for (test = 0; test < ARRAY_SIZE(counts); ++test)
    {
        IMapView_HSTRING_IInspectable *view = NULL, *first = NULL, *second = NULL;
        IMapView_HSTRING_IInspectable *third = NULL, *fourth = NULL;
        IMap_HSTRING_IInspectable *map = NULL;
        IInspectable *inspectable = NULL;
        unsigned int first_mask, second_mask, third_mask, fourth_mask;
        UINT32 count = counts[test];
        boolean replaced;

        winetest_push_context( "count %u", count );
        hr = IActivationFactory_ActivateInstance( factory, &inspectable );
        ok( hr == S_OK, "ActivateInstance failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto next;
        hr = IInspectable_QueryInterface( inspectable, &IID_IMap_HSTRING_IInspectable, (void **)&map );
        IInspectable_Release( inspectable );
        ok( hr == S_OK, "QueryInterface failed, hr %#lx.\n", hr );
        if (FAILED(hr)) goto next;
        for (i = 0; i < count; ++i)
        {
            hr = IPropertyValueStatics_CreateUInt32( statics, 2000 + i, &inspectable );
            ok( hr == S_OK, "CreateUInt32 failed, hr %#lx.\n", hr );
            if (FAILED(hr)) goto next;
            hr = IMap_HSTRING_IInspectable_Insert( map, keys[i], inspectable, &replaced );
            IInspectable_Release( inspectable );
            ok( hr == S_OK, "Insert failed, hr %#lx.\n", hr );
            if (FAILED(hr)) goto next;
            ok( !replaced, "Unexpected replacement.\n" );
        }
        hr = IMap_HSTRING_IInspectable_GetView( map, &view );
        ok( hr == S_OK, "GetView failed, hr %#lx.\n", hr );
        ok( !!view, "No root view.\n" );
        if (FAILED(hr) || !view) goto next;
        ok( check_map_split_view( view, keys, count ) == (1u << count) - 1,
            "Root view does not contain all entries.\n" );
        /* Views retain their owner; this is release, not mutation. */
        IMap_HSTRING_IInspectable_Release( map );
        map = NULL;
        if (!get_map_split( view, &first, &second )) goto next;
        IMapView_HSTRING_IInspectable_Release( view );
        view = NULL;
        first_mask = check_map_split_view( first, keys, count );
        second_mask = check_map_split_view( second, keys, count );
        ok( !(first_mask & second_mask), "Split views overlap, %#x, %#x.\n", first_mask, second_mask );
        ok( (first_mask | second_mask) == (1u << count) - 1,
            "Split union %#x does not cover root.\n", first_mask | second_mask );
        /* In particular, the second view must split its own entries, not a
         * prefix of the original map. Implementations may decline to split. */
        if (!get_map_split( second, &third, &fourth )) goto next;
        IMapView_HSTRING_IInspectable_Release( first );
        IMapView_HSTRING_IInspectable_Release( second );
        first = second = NULL;
        third_mask = check_map_split_view( third, keys, count );
        fourth_mask = check_map_split_view( fourth, keys, count );
        ok( !(third_mask & fourth_mask), "Recursive views overlap, %#x, %#x.\n", third_mask, fourth_mask );
        ok( (third_mask | fourth_mask) == second_mask,
            "Recursive union %#x does not cover second view %#x.\n", third_mask | fourth_mask, second_mask );
next:
        if (fourth) IMapView_HSTRING_IInspectable_Release( fourth );
        if (third) IMapView_HSTRING_IInspectable_Release( third );
        if (second) IMapView_HSTRING_IInspectable_Release( second );
        if (first) IMapView_HSTRING_IInspectable_Release( first );
        if (view) IMapView_HSTRING_IInspectable_Release( view );
        if (map) IMap_HSTRING_IInspectable_Release( map );
        winetest_pop_context();
    }
done:
    for (i = 0; i < ARRAY_SIZE(keys); ++i) WindowsDeleteString( keys[i] );
    if (statics) IPropertyValueStatics_Release( statics );
    if (factory) IActivationFactory_Release( factory );
    RoUninitialize();
}

static void test_IPropertySet(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_Foundation_Collections_PropertySet;
    IActivationFactory *propset_factory;
    IPropertyValueStatics *propval_statics;
    IInspectable *inspectable, *val, *val1, *val2, *val3;
    IPropertySet *propset;
    IMap_HSTRING_IInspectable *map;
    IMapView_HSTRING_IInspectable *map_view;
    IObservableMap_HSTRING_IInspectable *observable_map;
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IIterator_IKeyValuePair_HSTRING_IInspectable *iterator;
    IKeyValuePair_HSTRING_IInspectable *pair;
    BOOLEAN boolean;
    HRESULT hr;
    HSTRING name, key1, key2;
    IPropertyValue *propval;
    UINT32 uint32 = 0;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = WindowsCreateString( class_name, wcslen( class_name ), &name );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = RoGetActivationFactory( name, &IID_IActivationFactory, (void **)&propset_factory );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        goto done;
    }

    class_name = RuntimeClass_Windows_Foundation_PropertyValue;
    hr = WindowsCreateString( class_name, wcslen( class_name ), &name );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&propval_statics);
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "RoGetActivationFactory failed, hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        IActivationFactory_Release( propset_factory );
        goto done;
    }

    hr = IActivationFactory_ActivateInstance( propset_factory, &inspectable );
    IActivationFactory_Release( propset_factory );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IInspectable_QueryInterface( inspectable, &IID_IPropertySet, (void **)&propset );
    IInspectable_Release( inspectable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );

    hr = IPropertySet_QueryInterface( propset, &IID_IObservableMap_HSTRING_IInspectable, (void **)&observable_map );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    IObservableMap_HSTRING_IInspectable_Release( observable_map );

    hr = IPropertySet_QueryInterface( propset, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    IPropertySet_Release( propset );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );

    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, NULL, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, NULL, &val );
    ok( hr == E_BOUNDS, "Got hr %#lx\n", hr );

    hr = IPropertyValueStatics_CreateUInt32( propval_statics, 0xdeadbeef, &val1 );
    ok( hr == S_OK, "CreateUInt32 failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_Insert( map, NULL, val1, &boolean );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );

    hr = IPropertyValueStatics_CreateUInt32( propval_statics, 0xc0decafe, &val2 );
    ok( hr == S_OK, "CreateUInt32 failed, got %#lx\n", hr );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_Insert( map, NULL, val2, &boolean );
    IInspectable_Release( val2 );
    ok( boolean, "Got boolean %d.\n", boolean );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, NULL, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, NULL, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    hr = IInspectable_QueryInterface( val, &IID_IPropertyValue, (void **)&propval );
    IInspectable_Release( val );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IPropertyValue_GetUInt32( propval, &uint32 );
    IPropertyValue_Release( propval );
    ok( hr == S_OK, "GetUInt32, got %#lx\n", hr );
    ok( uint32 == 0xc0decafe, "Got uint32 %u\n", uint32 );

    hr = WindowsCreateString( L"foo", 3, &key1 );
    ok( hr == S_OK, "WindowsCreateString failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_Lookup( map, key1, &val );
    ok( hr == E_BOUNDS, "Got hr %#lx\n", hr );
    hr = IMap_HSTRING_IInspectable_Insert( map, key1, val1, &boolean );
    IInspectable_Release( val1 );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, key1, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, key1, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    hr = IInspectable_QueryInterface( val, &IID_IPropertyValue, (void **)&propval );
    IInspectable_Release( val );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IPropertyValue_GetUInt32( propval, &uint32 );
    IPropertyValue_Release( propval );
    ok( hr == S_OK, "GetUInt32, got %#lx\n", hr );
    ok( uint32 == 0xdeadbeef, "Got uint32 %u\n", uint32 );
    WindowsDeleteString( key1 );

    hr = WindowsCreateString( L"bar", 3, &key2 );
    ok( hr == S_OK, "WindowsCreateString failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, key2, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    hr = IPropertyValueStatics_CreateUInt64( propval_statics, 0xdeadbeefdeadbeef, &val3 );
    ok( hr == S_OK, "CreateUInt32 failed, got %#lx\n", hr );
    boolean = TRUE;
    hr = IMap_HSTRING_IInspectable_Insert( map, key2, val3, &boolean );
    IInspectable_Release( val3 );
    ok( hr == S_OK, "Insert failed, got %#lx\n", hr );
    ok( !boolean, "Got boolean %d.\n", boolean );
    boolean = FALSE;
    hr = IMap_HSTRING_IInspectable_HasKey( map, key2, &boolean );
    ok( hr == S_OK, "HasKey failed, got %#lx\n", hr );
    ok( boolean, "Got boolean %d.\n", boolean );
    hr = IMap_HSTRING_IInspectable_Lookup( map, key2, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    if (SUCCEEDED(hr))
    {
        IPropertyValue *propval;
        UINT64 uint64 = 0;

        hr = IInspectable_QueryInterface( val, &IID_IPropertyValue, (void **)&propval );
        IInspectable_Release( val );
        ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
        hr = IPropertyValue_GetUInt64( propval, &uint64 );
        IPropertyValue_Release( propval );
        ok( hr == S_OK, "GetUInt32, got %#lx\n", hr );
        ok( uint64 == 0xdeadbeefdeadbeef, "Got uint64 %I64u\n", uint64 );
    }

    check_interface( map, &IID_IAgileObject, TRUE );
    hr = IMap_HSTRING_IInspectable_QueryInterface( map, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
                                                   (void **)&iterable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    ok( hr == S_OK, "got %#lx\n", hr );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );

    check_interface( iterator, &IID_IAgileObject, TRUE );
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &boolean );
    ok( hr == S_OK, "Got hr %#lx\n", hr );
    ok( boolean == TRUE, "Got %u\n", boolean );

    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &pair );
    ok( hr == S_OK, "Got hr %#lx\n", hr );
    check_interface( pair, &IID_IAgileObject, TRUE );
    hr = IKeyValuePair_HSTRING_IInspectable_get_Key( pair, &key2 );
    ok( hr == S_OK, "Got %#lx\n", hr );
    WindowsDeleteString( key2 );
    hr = IKeyValuePair_HSTRING_IInspectable_get_Value( pair, &val );
    ok( hr == S_OK, "Got %#lx\n", hr );
    IInspectable_Release( val );

    hr = IMap_HSTRING_IInspectable_GetView( map, &map_view );
    ok( hr == S_OK, "GetView failed, got %#lx\n", hr );

    check_interface( map_view, &IID_IAgileObject, TRUE );
    hr = IMapView_HSTRING_IInspectable_QueryInterface( map_view, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
                                                       (void **)&iterable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IMapView_HSTRING_IInspectable_Lookup( map_view, key2, &val );
    ok( hr == S_OK, "Lookup failed, got %#lx\n", hr );
    IInspectable_Release( val );


    /* after map is modified, associated objects are invalidated */
    hr = IMap_HSTRING_IInspectable_Remove( map, key2 );
    ok( hr == S_OK, "Remove failed, got %#lx\n", hr );

    hr = IKeyValuePair_HSTRING_IInspectable_get_Key( pair, &key2 );
    ok( hr == S_OK, "Got %#lx\n", hr );
    WindowsDeleteString( key2 );
    hr = IKeyValuePair_HSTRING_IInspectable_get_Value( pair, &val );
    ok( hr == S_OK, "Got %#lx\n", hr );
    IInspectable_Release( val );
    IKeyValuePair_HSTRING_IInspectable_Release( pair );

    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &boolean );
    ok( hr == S_OK, "Got hr %#lx\n", hr );
    ok( boolean == TRUE, "Got %u\n", boolean );
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &pair );
    ok( hr == E_CHANGED_STATE, "Got hr %#lx\n", hr );
    IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );

    hr = IMapView_HSTRING_IInspectable_Lookup( map_view, key2, &val );
    ok( hr == E_CHANGED_STATE, "Got hr %#lx\n", hr );
    WindowsDeleteString( key2 );
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    ok( hr == E_CHANGED_STATE, "got %#lx\n", hr );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    IMapView_HSTRING_IInspectable_Release( map_view );

    hr = IMap_HSTRING_IInspectable_GetView( map, &map_view );
    ok( hr == S_OK, "GetView failed, got %#lx\n", hr );
    hr = IMapView_HSTRING_IInspectable_QueryInterface( map_view, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
                                                       (void **)&iterable );
    ok( hr == S_OK, "QueryInterface failed, got %#lx\n", hr );
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    ok( hr == S_OK, "got %#lx\n", hr );
    IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    IMapView_HSTRING_IInspectable_Release( map_view );

    IMap_HSTRING_IInspectable_Release( map );
    IPropertyValueStatics_Release( propval_statics );
done:
    RoUninitialize();
}

DEFINE_ASYNC_COMPLETED_HANDLER(async_uint32_result_handler, IAsyncOperationCompletedHandler_UINT32, IAsyncOperation_UINT32)

static void test_DataWriter(void)
{
    static const WCHAR *in_memory_stream_statics_name = L"Windows.Storage.Streams.InMemoryRandomAccessStream";
    static const WCHAR *data_writer_statics_name = L"Windows.Storage.Streams.DataWriter";
    IAsyncOperationWithProgress_IBuffer_UINT32 *op_with_progress;
    IRandomAccessStream *in_memory_stream = (void *)0xdeadbeef;
    IOutputStream *detached_stream = (void *)0xdeadbeef;
    IOutputStream *output_stream = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    IInspectable *inspectable = (void *)0xdeadbeef;
    const UINT64 uint64_value = 0xdeadbeefcafef00d;
    IDataWriterFactory *data_writer_factory = NULL;
    IAsyncOperation_UINT32 *operation;
    IAsyncOperation_boolean *bool_op;
    IInputStream *input_stream;
    IDataWriter *data_writer;
    BYTE byte_value = 0xab;
    IBuffer *buffer;
    UINT64 value64;
    UINT32 value;
    UINT res, i;
    HRESULT hr;
    BYTE *data;
    LONG ref;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "got %#lx\n", hr);

    if (FAILED(hr = get_activation_factory(data_writer_statics_name, &factory)))
    {
        RoUninitialize();
        return;
    }

    hr = IActivationFactory_ActivateInstance(factory, &inspectable);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IActivationFactory_QueryInterface(factory, &IID_IDataWriterFactory, (void **)&data_writer_factory);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IActivationFactory_Release(factory);

    hr = IInspectable_QueryInterface(inspectable, &IID_IDataWriter, (void **)&data_writer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IInspectable_Release(inspectable);

    check_interface(data_writer, &IID_IAgileObject, TRUE);

    hr = IDataWriter_DetachStream(data_writer, &output_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!output_stream, "got stream %p.\n", output_stream);

    hr = IDataWriter_WriteBytes(data_writer, 8, (BYTE *)&uint64_value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);
    hr = IDataWriter_FlushAsync(data_writer, &bool_op);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);

    hr = IDataWriter_DetachBuffer(data_writer, &buffer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IBuffer_get_Length(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 8, "got length %u.\n", value);

    data = buffer_get_data(buffer);
    memcpy(&value64, data, sizeof(value64));
    ok(value64 == uint64_value, "got %I64x.\n", value64);

    IBuffer_Release(buffer);

    ref = IDataWriter_Release(data_writer);
    ok(ref == 0, "got ref %ld.\n", ref);

    get_activation_factory(in_memory_stream_statics_name, &factory);

    hr = IActivationFactory_ActivateInstance(factory, &inspectable);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IInspectable_QueryInterface(inspectable, &IID_IRandomAccessStream, (void **)&in_memory_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IInspectable_Release(inspectable);

    hr = IRandomAccessStream_QueryInterface(in_memory_stream, &IID_IOutputStream, (void **)&output_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IDataWriterFactory_CreateDataWriter(data_writer_factory, output_stream, &data_writer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IOutputStream_Release(output_stream);

    for (i = 0; i < 2; ++i)
    {
        winetest_push_context("%u", i);

        hr = IDataWriter_DetachBuffer(data_writer, &buffer);
        ok(hr == S_OK, "got hr %#lx.\n", hr);
        hr = IBuffer_get_Capacity(buffer, &value);
        ok(hr == S_OK, "got hr %#lx.\n", hr);
        /* Capacity starts small */
        ok(value > 0 && value <= 16384, "got capacity %u.\n", value);
        hr = IBuffer_get_Length(buffer, &value);
        ok(hr == S_OK, "got hr %#lx.\n", hr);
        ok(value == 0, "got length %u.\n", value);
        IBuffer_Release(buffer);

        winetest_pop_context();
    }

    hr = IDataWriter_WriteBytes(data_writer, 8, (BYTE *)&uint64_value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    /* Writing is allowed while storing, and the data will be stored by the next StoreAsync() call */
    hr = IDataWriter_WriteBytes(data_writer, 1, &byte_value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    res = await_IAsyncOperation_UINT32(operation, 1000);
    ok(res == 0, "await_IAsyncOperation_UINT32 returned %#x\n", res);
    check_async_info(operation, Completed, S_OK);
    hr = IAsyncOperation_UINT32_GetResults(operation, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 8, "got written %u.\n", value);
    check_async_info(operation, Completed, S_OK);
    ref = IAsyncOperation_UINT32_Release(operation);
    ok(ref == 0, "got ref %ld.\n", ref);

    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    /* Storing replaces the buffer */
    hr = IDataWriter_DetachBuffer(data_writer, &buffer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IBuffer_get_Length(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 0, "got length %u.\n", value);
    /* Use the buffer later */

    res = await_IAsyncOperation_UINT32(operation, 1000);
    ok(res == 0, "await_IAsyncOperation_UINT32 returned %#x\n", res);
    check_async_info(operation, Completed, S_OK);
    hr = IAsyncOperation_UINT32_GetResults(operation, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 1, "got written %u.\n", value);
    ref = IAsyncOperation_UINT32_Release(operation);
    ok(ref == 0, "got ref %ld.\n", ref);

    hr = IRandomAccessStream_get_Size(in_memory_stream, &value64);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value64 == 9, "got size %lu.\n", (long)value64);
    hr = IRandomAccessStream_get_Position(in_memory_stream, &value64);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value64 == 9, "got pos %lu.\n", (long)value64);

    data = buffer_get_data(buffer);
    hr = IBuffer_get_Capacity(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value >= 9, "got capacity %u.\n", value);
    memset(data, 0xcd, 9);

    hr = IRandomAccessStream_QueryInterface(in_memory_stream, &IID_IInputStream, (void **)&input_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);

    hr = IRandomAccessStream_Seek(in_memory_stream, 0);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IInputStream_ReadAsync(input_stream, buffer, 9, 0, &op_with_progress);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IBuffer_Release(buffer);
    hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults(op_with_progress, &buffer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ref = IAsyncOperationWithProgress_IBuffer_UINT32_Release(op_with_progress);
    ok(ref == 0, "got ref %ld.\n", ref);
    hr = IBuffer_get_Length(buffer, &value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(value == 9, "got read %u.\n", value);

    data = buffer_get_data(buffer);
    memcpy(&value64, data, sizeof(value64));
    ok(value64 == uint64_value, "got %I64x.\n", value64);
    ok(data[8] == byte_value, "got %#x.\n", data[8]);

    ref = IDataWriter_Release(data_writer);
    ok(ref == 0, "got ref %ld.\n", ref);

    /* Releasing the data writer closes all streams */
    hr = IInputStream_ReadAsync(input_stream, buffer, 8, 0, &op_with_progress);
    ok(hr == RO_E_CLOSED, "got hr %#lx.\n", hr);

    IBuffer_Release(buffer);
    IInputStream_Release(input_stream);
    ref = IRandomAccessStream_Release(in_memory_stream);
    ok(ref == 0, "got ref %ld.\n", ref);

    /* DetachStream() */

    hr = IActivationFactory_ActivateInstance(factory, &inspectable);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IActivationFactory_Release(factory);
    hr = IInspectable_QueryInterface(inspectable, &IID_IRandomAccessStream, (void **)&in_memory_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IInspectable_Release(inspectable);

    hr = IRandomAccessStream_QueryInterface(in_memory_stream, &IID_IOutputStream, (void **)&output_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IDataWriterFactory_CreateDataWriter(data_writer_factory, output_stream, &data_writer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IOutputStream_Release(output_stream);

    hr = IDataWriter_DetachStream(data_writer, &detached_stream);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(detached_stream == output_stream, "got stream %p.\n", detached_stream);
    IOutputStream_Release(detached_stream);

    hr = IDataWriter_StoreAsync(data_writer, &operation);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);
    hr = IDataWriter_FlushAsync(data_writer, &bool_op);
    ok(hr == HRESULT_FROM_WIN32(ERROR_INVALID_OPERATION), "got hr %#lx.\n", hr);

    ref = IDataWriter_Release(data_writer);
    ok(ref == 0, "got ref %ld.\n", ref);
    ref = IRandomAccessStream_Release(in_memory_stream);
    ok(ref == 0, "got ref %ld.\n", ref);
    ref = IDataWriterFactory_Release(data_writer_factory);
    ok(ref == 1, "got ref %ld.\n", ref);

    RoUninitialize();
}

START_TEST(wintypes)
{
    IsWow64Process(GetCurrentProcess(), &is_wow64);

    test_interfaces();
    test_IApiInformationStatics();
    test_IBufferStatics();
    test_IPropertyValueStatics();
    test_RoParseTypeName();
    test_RoResolveNamespace();
    test_IPropertySet();
    test_map_view_release();
    test_map_reentrant_snapshot();
    test_map_getmany();
    test_map_split();
    test_DataWriter();
}
