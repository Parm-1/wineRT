/*
 * Modified 2026-10-23: Backport error reporting and repair restricted-error
 * output initialization, ownership, context transfer and exception reporting.
 * Copyright 2014 Martin Storsjo
 * Copyright 2016 Michael Müller
 * Copyright 2025 Vibhav Pant
 * Copyright 2026 Anna R Békefi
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
#include "ntstatus.h"
#include "objbase.h"
#include "ctxtcall.h"
#include "comsvcs.h"
#include "initguid.h"
#include "roapi.h"
#include "roparameterizediid.h"
#include "roerrorapi.h"
#include "winstring.h"
#include "errhandlingapi.h"

#include "combase_private.h"

#include "wine/exception.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(combase);

struct activatable_class_data
{
    ULONG size;
    DWORD unk;
    DWORD module_len;
    DWORD module_offset;
    DWORD threading_model;
};

static HRESULT get_library_for_classid(const WCHAR *classid, WCHAR **out)
{
    ACTCTX_SECTION_KEYED_DATA data;
    HKEY hkey_root, hkey_class;
    DWORD type, size;
    HRESULT hr;
    WCHAR *buf = NULL;

    *out = NULL;

    /* search activation context first */
    data.cbSize = sizeof(data);
    if (FindActCtxSectionStringW(FIND_ACTCTX_SECTION_KEY_RETURN_HACTCTX, NULL,
            ACTIVATION_CONTEXT_SECTION_WINRT_ACTIVATABLE_CLASSES, classid, &data))
    {
        struct activatable_class_data *activatable_class = (struct activatable_class_data *)data.lpData;
        void *ptr = (BYTE *)data.lpSectionBase + activatable_class->module_offset;
        *out = wcsdup(ptr);
        return S_OK;
    }

    /* load class registry key */
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\WindowsRuntime\\ActivatableClassId",
                      0, KEY_READ, &hkey_root))
        return REGDB_E_READREGDB;
    if (RegOpenKeyExW(hkey_root, classid, 0, KEY_READ, &hkey_class))
    {
        WARN("Class %s not found in registry\n", debugstr_w(classid));
        RegCloseKey(hkey_root);
        return REGDB_E_CLASSNOTREG;
    }
    RegCloseKey(hkey_root);

    /* load (and expand) DllPath registry value */
    if (RegQueryValueExW(hkey_class, L"DllPath", NULL, &type, NULL, &size))
    {
        hr = REGDB_E_READREGDB;
        goto done;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ)
    {
        hr = REGDB_E_READREGDB;
        goto done;
    }
    if (!(buf = malloc(size)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (RegQueryValueExW(hkey_class, L"DllPath", NULL, NULL, (BYTE *)buf, &size))
    {
        hr = REGDB_E_READREGDB;
        goto done;
    }
    if (type == REG_EXPAND_SZ)
    {
        WCHAR *expanded;
        DWORD len = ExpandEnvironmentStringsW(buf, NULL, 0);
        if (!(expanded = malloc(len * sizeof(WCHAR))))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        ExpandEnvironmentStringsW(buf, expanded, len);
        free(buf);
        buf = expanded;
    }

    *out = buf;
    RegCloseKey(hkey_class);
    return S_OK;

done:
    free(buf);
    RegCloseKey(hkey_class);
    return hr;
}


/***********************************************************************
 *      RoInitialize (combase.@)
 */
HRESULT WINAPI RoInitialize(RO_INIT_TYPE type)
{
    switch (type) {
    case RO_INIT_SINGLETHREADED:
        return CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    default:
        FIXME("type %d\n", type);
    case RO_INIT_MULTITHREADED:
        return CoInitializeEx(NULL, COINIT_MULTITHREADED);
    }
}

/***********************************************************************
 *      RoUninitialize (combase.@)
 */
void WINAPI RoUninitialize(void)
{
    CoUninitialize();
}

/***********************************************************************
 *      RoGetActivationFactory (combase.@)
 */
HRESULT WINAPI DECLSPEC_HOTPATCH RoGetActivationFactory(HSTRING classid, REFIID iid, void **class_factory)
{
    PFNGETACTIVATIONFACTORY pDllGetActivationFactory;
    BOOL embedded_null;
    IActivationFactory *factory;
    WCHAR *library;
    HMODULE module;
    HRESULT hr;

    FIXME("(%s, %s, %p): semi-stub\n", debugstr_hstring(classid), debugstr_guid(iid), class_factory);

    if (!class_factory) return E_INVALIDARG;
    *class_factory = NULL;
    if (!iid) return E_INVALIDARG;

    /* The activation context and registry both use null-terminated names. */
    if (FAILED(hr = WindowsStringHasEmbeddedNull(classid, &embedded_null))) return hr;
    if (embedded_null) return REGDB_E_CLASSNOTREG;

    if (FAILED(hr = ensure_mta()))
        return hr;

    hr = get_library_for_classid(WindowsGetStringRawBuffer(classid, NULL), &library);
    if (FAILED(hr))
    {
        ERR("Failed to find library for %s\n", debugstr_hstring(classid));
        return hr;
    }

    if (!(module = LoadLibraryW(library)))
    {
        ERR("Failed to load module %s\n", debugstr_w(library));
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto done;
    }

    if (!(pDllGetActivationFactory = (void *)GetProcAddress(module, "DllGetActivationFactory")))
    {
        ERR("Module %s does not implement DllGetActivationFactory\n", debugstr_w(library));
        hr = E_FAIL;
        goto done;
    }

    TRACE("Found library %s for class %s\n", debugstr_w(library), debugstr_hstring(classid));

    hr = pDllGetActivationFactory(classid, &factory);
    if (SUCCEEDED(hr))
    {
        hr = IActivationFactory_QueryInterface(factory, iid, class_factory);
        if (SUCCEEDED(hr))
        {
            TRACE("Created interface %p\n", *class_factory);
            module = NULL;
        }
        IActivationFactory_Release(factory);
    }
    else
    {
        ERR("Class %s not found in %s, hr %#lx.\n", wine_dbgstr_hstring(classid), debugstr_w(library), hr);
    }

done:
    free(library);
    if (module) FreeLibrary(module);
    return hr;
}

/***********************************************************************
 *      RoGetParameterizedTypeInstanceIID (combase.@)
 */
HRESULT WINAPI RoGetParameterizedTypeInstanceIID(UINT32 name_element_count, const WCHAR **name_elements,
                                                 const IRoMetaDataLocator *meta_data_locator, GUID *iid,
                                                 ROPARAMIIDHANDLE *hiid)
{
    FIXME("stub: %d %p %p %p %p\n", name_element_count, name_elements, meta_data_locator, iid, hiid);
    if (iid) *iid = GUID_NULL;
    if (hiid) *hiid = INVALID_HANDLE_VALUE;
    return E_NOTIMPL;
}

/***********************************************************************
 *      RoActivateInstance (combase.@)
 */
HRESULT WINAPI RoActivateInstance(HSTRING classid, IInspectable **instance)
{
    IActivationFactory *factory;
    HRESULT hr;

    FIXME("(%p, %p): semi-stub\n", classid, instance);

    hr = RoGetActivationFactory(classid, &IID_IActivationFactory, (void **)&factory);
    if (SUCCEEDED(hr))
    {
        hr = IActivationFactory_ActivateInstance(factory, instance);
        IActivationFactory_Release(factory);
    }

    return hr;
}

struct agile_reference
{
    IAgileReference IAgileReference_iface;
    enum AgileReferenceOptions option;
    IStream *marshal_stream;
    CRITICAL_SECTION cs;
    IUnknown *obj;
    BOOLEAN is_agile;
    IUnknown *ctx;
    LONG ref;
};

static HRESULT marshal_object_in_agile_reference(struct agile_reference *ref, REFIID riid, IUnknown *obj)
{
    HRESULT hr;

    hr = CreateStreamOnHGlobal(0, TRUE, &ref->marshal_stream);
    if (FAILED(hr))
        return hr;

    hr = CoMarshalInterface(ref->marshal_stream, riid, obj, MSHCTX_INPROC, NULL, MSHLFLAGS_TABLESTRONG);
    if (FAILED(hr))
    {
        IStream_Release(ref->marshal_stream);
        ref->marshal_stream = NULL;
    }
    return hr;
}

static inline struct agile_reference *impl_from_IAgileReference(IAgileReference *iface)
{
    return CONTAINING_RECORD(iface, struct agile_reference, IAgileReference_iface);
}

static HRESULT WINAPI agile_ref_QueryInterface(IAgileReference *iface, REFIID riid, void **obj)
{
    TRACE("(%p, %s, %p)\n", iface, debugstr_guid(riid), obj);

    if (!riid || !obj) return E_INVALIDARG;

    if (IsEqualGUID(riid, &IID_IUnknown)
        || IsEqualGUID(riid, &IID_IAgileObject)
        || IsEqualGUID(riid, &IID_IAgileReference))
    {
        IUnknown_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    *obj = NULL;
    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI agile_ref_AddRef(IAgileReference *iface)
{
    struct agile_reference *impl = impl_from_IAgileReference(iface);
    return InterlockedIncrement(&impl->ref);
}

static ULONG WINAPI agile_ref_Release(IAgileReference *iface)
{
    struct agile_reference *impl = impl_from_IAgileReference(iface);
    LONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);

        if (impl->obj)
            IUnknown_Release(impl->obj);

        if (impl->marshal_stream)
        {
            LARGE_INTEGER zero = {0};

            IStream_Seek(impl->marshal_stream, zero, STREAM_SEEK_SET, NULL);
            CoReleaseMarshalData(impl->marshal_stream);
            IStream_Release(impl->marshal_stream);
        }
        DeleteCriticalSection(&impl->cs);
        free(impl);
    }

    return ref;
}

struct marshal_context_params
{
    struct agile_reference *impl;
    REFIID iid;
};

static HRESULT WINAPI marshal_object_in_context(ComCallData *arg)
{
    struct marshal_context_params *params = (struct marshal_context_params *)arg;
    HRESULT hr;

    hr = marshal_object_in_agile_reference(params->impl, params->iid, params->impl->obj);
    IUnknown_Release(params->impl->obj);
    params->impl->obj = NULL;
    return hr;
}

static HRESULT WINAPI agile_ref_Resolve(IAgileReference *iface, REFIID riid, void **obj)
{
    struct agile_reference *impl = impl_from_IAgileReference(iface);
    LARGE_INTEGER zero = {0};
    void *cur_ctx;
    HRESULT hr;

    TRACE("(%p, %s, %p)\n", iface, debugstr_guid(riid), obj);

    if (impl->is_agile)
        return IUnknown_QueryInterface(impl->obj, riid, obj);

    if (FAILED(hr = CoGetContextToken((ULONG_PTR *)&cur_ctx)))
        return hr;

    EnterCriticalSection(&impl->cs);
    if (impl->option == AGILEREFERENCE_DELAYEDMARSHAL && impl->marshal_stream == NULL)
    {
        struct marshal_context_params params = { impl, riid };
        IContextCallback *ctx;

        if (FAILED(hr = IUnknown_QueryInterface(impl->ctx, &IID_IContextCallback, (void **)&ctx)))
        {
            LeaveCriticalSection(&impl->cs);
            return hr;
        }

        hr = IContextCallback_ContextCallback(ctx, marshal_object_in_context, (ComCallData *)&params,
                                              &IID_IContextCallback, 5, NULL);
        IContextCallback_Release(ctx);
        if (FAILED(hr))
        {
            LeaveCriticalSection(&impl->cs);
            return hr;
        }
    }

    if (SUCCEEDED(hr = IStream_Seek(impl->marshal_stream, zero, STREAM_SEEK_SET, NULL)))
        hr = CoUnmarshalInterface(impl->marshal_stream, riid, obj);

    LeaveCriticalSection(&impl->cs);
    return hr;
}

static const IAgileReferenceVtbl agile_ref_vtbl =
{
    agile_ref_QueryInterface,
    agile_ref_AddRef,
    agile_ref_Release,
    agile_ref_Resolve,
};

static BOOL object_has_interface(IUnknown *obj, REFIID iid)
{
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface(obj, iid, (void **)&unk);
    if (SUCCEEDED(hr))
        IUnknown_Release(unk);
    return SUCCEEDED(hr);
}

/***********************************************************************
 *      RoGetAgileReference (combase.@)
 */
HRESULT WINAPI RoGetAgileReference(enum AgileReferenceOptions option, REFIID riid, IUnknown *obj,
                                   IAgileReference **agile_reference)
{
    struct apartment *apt;
    struct agile_reference *impl;
    HRESULT hr;

    TRACE("(%d, %s, %p, %p).\n", option, debugstr_guid(riid), obj, agile_reference);

    if (option != AGILEREFERENCE_DEFAULT && option != AGILEREFERENCE_DELAYEDMARSHAL)
        return E_INVALIDARG;

    if (!(apt = apartment_get_current_or_mta()))
    {
        ERR("Apartment not initialized\n");
        return CO_E_NOTINITIALIZED;
    }
    rpc_start_remoting(apt);
    apartment_release(apt);

    if (!object_has_interface(obj, riid))
        return E_NOINTERFACE;
    if (object_has_interface(obj, &IID_INoMarshal))
        return CO_E_NOT_SUPPORTED;

    impl = calloc(1, sizeof(*impl));
    if (!impl)
        return E_OUTOFMEMORY;

    impl->IAgileReference_iface.lpVtbl = &agile_ref_vtbl;
    impl->option = option;
    impl->is_agile = object_has_interface(obj, &IID_IAgileObject);
    impl->ref = 1;
    if (FAILED(hr = CoGetContextToken((ULONG_PTR *)&impl->ctx)))
    {
        free( impl );
        return hr;
    }

    if (option == AGILEREFERENCE_DELAYEDMARSHAL || impl->is_agile)
    {
        impl->obj = obj;
        IUnknown_AddRef(impl->obj);
    }
    else if (option == AGILEREFERENCE_DEFAULT)
    {
        if (FAILED(hr = marshal_object_in_agile_reference(impl, riid, obj)))
        {
            free(impl);
            return hr;
        }
    }

    InitializeCriticalSection(&impl->cs);

    *agile_reference = &impl->IAgileReference_iface;
    return S_OK;
}

/***********************************************************************
 *      RoFailFastWithErrorContextInternal2 (combase.@)
 */
void WINAPI RoFailFastWithErrorContextInternal2(HRESULT error, ULONG exception_count, /* pointer array */void *information)
{
    EXCEPTION_RECORD record = {0};

    TRACE("%#lx, %lu, %p.\n", error, exception_count, information);

    record.ExceptionCode = STATUS_STOWED_EXCEPTION;
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
    record.ExceptionAddress = __builtin_return_address(0);
    record.NumberParameters = 2;
    record.ExceptionInformation[0] = (ULONG_PTR)information;
    record.ExceptionInformation[1] = exception_count;
    RaiseFailFastException(&record, NULL, 0);
}

/***********************************************************************
 *      RoGetApartmentIdentifier (combase.@)
 */
HRESULT WINAPI RoGetApartmentIdentifier(UINT64 *identifier)
{
    FIXME("(%p): stub\n", identifier);

    if (!identifier)
        return E_INVALIDARG;

    *identifier = 0xdeadbeef;
    return S_OK;
}

/***********************************************************************
 *      RoRegisterForApartmentShutdown (combase.@)
 */
HRESULT WINAPI RoRegisterForApartmentShutdown(IApartmentShutdown *callback,
        UINT64 *identifier, APARTMENT_SHUTDOWN_REGISTRATION_COOKIE *cookie)
{
    HRESULT hr;

    FIXME("(%p, %p, %p): stub\n", callback, identifier, cookie);

    hr = RoGetApartmentIdentifier(identifier);
    if (FAILED(hr))
        return hr;

    if (cookie)
        *cookie = (void *)0xcafecafe;
    return S_OK;
}

/***********************************************************************
 *      RoGetServerActivatableClasses (combase.@)
 */
HRESULT WINAPI RoGetServerActivatableClasses(HSTRING name, HSTRING **classes, DWORD *count)
{
    FIXME("(%p, %p, %p): stub\n", name, classes, count);

    if (count)
        *count = 0;
    return S_OK;
}

/***********************************************************************
 *      RoRegisterActivationFactories (combase.@)
 */
HRESULT WINAPI RoRegisterActivationFactories(HSTRING *classes, PFNGETACTIVATIONFACTORY *callbacks,
                                             UINT32 count, RO_REGISTRATION_COOKIE *cookie)
{
    FIXME("(%p, %p, %d, %p): stub\n", classes, callbacks, count, cookie);

    return S_OK;
}

struct error_context
{
    USHORT frame_count;
    DWORD thread_id;
    void *frames[32];
};

/* Documented STOWED_EXCEPTION_INFORMATION_V2 layout. This type is not in
 * the public Windows headers, so keep the definition private to combase. */
struct stowed_exception_information
{
    ULONG size, signature;
    HRESULT result;
    DWORD thread_id_and_form;
    union
    {
        struct
        {
            void *address;
            ULONG word_size, word_count;
            void *frames;
        } binary;
        WCHAR *text;
    } data;
    ULONG nested_type;
    void *nested;
};

C_ASSERT(offsetof(struct stowed_exception_information, data) == 16);
C_ASSERT(sizeof(struct stowed_exception_information) == (sizeof(void *) == 8 ? 56 : 40));

struct restricted_error_info
{
    IRestrictedErrorInfo IRestrictedErrorInfo_iface;
    IErrorInfo IErrorInfo_iface;
    ILanguageExceptionErrorInfo2 ILanguageExceptionErrorInfo2_iface;
    IUnknown *language_exception;
    BSTR description;
    BSTR restricted_description;
    HRESULT code;
    LONG ref;

    /* Only the head can change after publication. Each link owns a reference. */
    struct restricted_error_info *previous, *head;
    struct restricted_error_info *release_next;
    SRWLOCK context_lock;
    struct error_context context;
};

static inline struct restricted_error_info *impl_from_IRestrictedErrorInfo(IRestrictedErrorInfo *iface)
{
    return CONTAINING_RECORD(iface, struct restricted_error_info, IRestrictedErrorInfo_iface);
}

static HRESULT WINAPI restricted_error_info_QueryInterface(IRestrictedErrorInfo *iface, REFIID iid, void **out)
{
    struct restricted_error_info *impl = impl_from_IRestrictedErrorInfo(iface);

    TRACE("(%p, %s, %p)\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IRestrictedErrorInfo))
    {
        IRestrictedErrorInfo_AddRef((*out = &impl->IRestrictedErrorInfo_iface));
        return S_OK;
    }
    if (IsEqualGUID(iid, &IID_ILanguageExceptionErrorInfo) || IsEqualGUID(iid, &IID_ILanguageExceptionErrorInfo2))
    {
        *out = &impl->ILanguageExceptionErrorInfo2_iface;
        IRestrictedErrorInfo_AddRef(iface);
        return S_OK;
    }
    if (IsEqualGUID(iid, &IID_IErrorInfo))
    {
        IErrorInfo_AddRef((*out = &impl->IErrorInfo_iface));
        return S_OK;
    }

    *out = NULL;
    FIXME("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
    return E_NOINTERFACE;
}

static ULONG WINAPI restricted_error_info_AddRef(IRestrictedErrorInfo *iface)
{
    struct restricted_error_info *impl = impl_from_IRestrictedErrorInfo(iface);
    TRACE("(%p)\n", iface);
    return InterlockedIncrement(&impl->ref);
}

static ULONG WINAPI restricted_error_info_Release(IRestrictedErrorInfo *iface)
{
    struct restricted_error_info *impl = impl_from_IRestrictedErrorInfo(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    TRACE("(%p)\n", iface);

    if (ref) return ref;

    /* An entry may itself have a history. Walk both links without recursing
     * or allocating memory while releasing a potentially long chain. */
    impl->release_next = NULL;
    while (impl)
    {
        struct restricted_error_info *next = impl->release_next;

        if (impl->previous && !InterlockedDecrement(&impl->previous->ref))
        {
            impl->previous->release_next = next;
            next = impl->previous;
        }
        if (impl->head && !InterlockedDecrement(&impl->head->ref))
        {
            impl->head->release_next = next;
            next = impl->head;
        }
        SysFreeString(impl->description);
        if (impl->language_exception) IUnknown_Release(impl->language_exception);
        SysFreeString(impl->restricted_description);
        free(impl);
        impl = next;
    }
    return 0;
}

static HRESULT WINAPI restricted_error_info_GetErrorDetails(IRestrictedErrorInfo *iface, BSTR *ret_desc, HRESULT *code,
                                                            BSTR *ret_restricted_desc, BSTR *sid)
{
    struct restricted_error_info *impl = impl_from_IRestrictedErrorInfo(iface);
    BSTR desc, restricted_desc;

    TRACE("(%p, %p, %p, %p, %p)\n", iface, ret_desc, code, ret_restricted_desc, sid);

    *ret_desc = NULL;
    *ret_restricted_desc = NULL;
    *sid = NULL;

    if (!(desc = SysAllocStringLen(impl->description, SysStringLen(impl->description)))) return E_OUTOFMEMORY;
    if (!(restricted_desc = SysAllocStringLen(impl->restricted_description, SysStringLen(impl->restricted_description))))
    {
        SysFreeString(desc);
        return E_OUTOFMEMORY;
    }
    *code = impl->code;
    *ret_desc = desc;
    *ret_restricted_desc = restricted_desc;

    return S_OK;
}

static HRESULT WINAPI restricted_error_info_GetReference(IRestrictedErrorInfo *iface, BSTR *reference)
{
    TRACE("(%p, %p)\n", iface, reference);
    /* These originated errors have no reference string. */
    *reference = NULL;
    return S_OK;
}

static const IRestrictedErrorInfoVtbl restricted_error_info_vtbl =
{
    /* IUnknown */
    restricted_error_info_QueryInterface,
    restricted_error_info_AddRef,
    restricted_error_info_Release,
    /* IRestrictedErrorInfo */
    restricted_error_info_GetErrorDetails,
    restricted_error_info_GetReference,
};

static HRESULT get_restricted_error_code(IRestrictedErrorInfo *iface, HRESULT *code)
{
    BSTR description = NULL, restricted_description = NULL, sid = NULL;
    HRESULT hr;

    if (iface->lpVtbl == &restricted_error_info_vtbl)
    {
        *code = impl_from_IRestrictedErrorInfo(iface)->code;
        return S_OK;
    }

    hr = IRestrictedErrorInfo_GetErrorDetails(iface, &description, code, &restricted_description, &sid);
    SysFreeString(description);
    SysFreeString(restricted_description);
    SysFreeString(sid);
    return hr;
}

static HRESULT capture_restricted_error_context(IRestrictedErrorInfo *iface)
{
    struct error_context context = {0};
    struct restricted_error_info *impl;

    if (iface->lpVtbl != &restricted_error_info_vtbl)
        return E_NOINTERFACE;

    impl = impl_from_IRestrictedErrorInfo(iface);

    context.thread_id = GetCurrentThreadId();
    context.frame_count = RtlCaptureStackBackTrace(1, ARRAY_SIZE(context.frames), context.frames, NULL);
    if (!context.frame_count) return E_FAIL;

    /* Walk the stack before taking the lock; publish one complete snapshot. */
    AcquireSRWLockExclusive(&impl->context_lock);
    impl->context = context;
    ReleaseSRWLockExclusive(&impl->context_lock);

    return S_OK;
}

static inline struct restricted_error_info *impl_from_IErrorInfo(IErrorInfo *iface)
{
    return CONTAINING_RECORD(iface, struct restricted_error_info, IErrorInfo_iface);
}

static void link_restricted_error(IErrorInfo *dst_iface,
        IRestrictedErrorInfo *src_iface)
{
    struct restricted_error_info *dst, *src;

    if (!src_iface || src_iface->lpVtbl != &restricted_error_info_vtbl)
        return;

    dst = impl_from_IErrorInfo(dst_iface);
    src = impl_from_IRestrictedErrorInfo(src_iface);

    /* Preserve the original record, including its own propagation history. */
    IRestrictedErrorInfo_AddRef(src_iface);
    dst->previous = src;
    AcquireSRWLockShared(&src->context_lock);
    dst->context = src->context;
    ReleaseSRWLockShared(&src->context_lock);
}

static HRESULT WINAPI error_info_QueryInterface(IErrorInfo *iface, REFIID iid, void **out)
{
    struct restricted_error_info *impl = impl_from_IErrorInfo(iface);
    TRACE("(%p, %s, %p)\n", iface, debugstr_guid(iid), out);
    return IRestrictedErrorInfo_QueryInterface(&impl->IRestrictedErrorInfo_iface, iid, out);
}

static ULONG WINAPI error_info_AddRef(IErrorInfo *iface)
{
    struct restricted_error_info *impl = impl_from_IErrorInfo(iface);
    TRACE("(%p)\n", iface);
    return IRestrictedErrorInfo_AddRef(&impl->IRestrictedErrorInfo_iface);
}

static ULONG WINAPI error_info_Release(IErrorInfo *iface)
{
    struct restricted_error_info *impl = impl_from_IErrorInfo(iface);
    TRACE("(%p)\n", iface);
    return IRestrictedErrorInfo_Release(&impl->IRestrictedErrorInfo_iface);
}

static HRESULT WINAPI error_info_GetDescription(IErrorInfo *iface, BSTR *description)
{
    struct restricted_error_info *impl = impl_from_IErrorInfo(iface);

    TRACE("(%p, %p)\n", iface, description);

    *description = SysAllocStringLen(impl->description, SysStringLen(impl->description));
    return *description ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI error_info_GetGUID(IErrorInfo *iface, GUID *guid)
{
    TRACE("(%p, %p)\n", iface, guid);
    memset(guid, 0, sizeof(*guid));
    return S_OK;
}

static HRESULT WINAPI error_info_GetHelpContext(IErrorInfo *iface, DWORD *context)
{
    TRACE("(%p, %p)\n", iface, context);
    *context = 0;
    return S_OK;
}

static HRESULT WINAPI error_info_GetHelpFile(IErrorInfo *iface, BSTR *file)
{
    TRACE("(%p, %p)\n", iface, file);
    *file = NULL;
    return S_OK;
}

static HRESULT WINAPI error_info_GetSource(IErrorInfo *iface, BSTR *source)
{
    TRACE("(%p, %p)\n", iface, source);
    *source = NULL;
    return S_OK;
}

static const IErrorInfoVtbl error_info_vtbl =
{
    /* IUnknown */
    error_info_QueryInterface,
    error_info_AddRef,
    error_info_Release,
    /* IErrorInfo */
    error_info_GetGUID,
    error_info_GetSource,
    error_info_GetDescription,
    error_info_GetHelpFile,
    error_info_GetHelpContext
};

static inline struct restricted_error_info *impl_from_ILanguageExceptionErrorInfo2(ILanguageExceptionErrorInfo2 *iface)
{
    return CONTAINING_RECORD(iface, struct restricted_error_info, ILanguageExceptionErrorInfo2_iface);
}

static HRESULT WINAPI language_error_QueryInterface(ILanguageExceptionErrorInfo2 *iface, REFIID iid, void **out)
{
    struct restricted_error_info *impl = impl_from_ILanguageExceptionErrorInfo2(iface);

    return IRestrictedErrorInfo_QueryInterface(&impl->IRestrictedErrorInfo_iface, iid, out);
}

static ULONG WINAPI language_error_AddRef(ILanguageExceptionErrorInfo2 *iface)
{
    struct restricted_error_info *impl = impl_from_ILanguageExceptionErrorInfo2(iface);

    return IRestrictedErrorInfo_AddRef(&impl->IRestrictedErrorInfo_iface);
}

static ULONG WINAPI language_error_Release(ILanguageExceptionErrorInfo2 *iface)
{
    struct restricted_error_info *impl = impl_from_ILanguageExceptionErrorInfo2(iface);

    return IRestrictedErrorInfo_Release(&impl->IRestrictedErrorInfo_iface);
}

static HRESULT WINAPI language_error_GetLanguageException(ILanguageExceptionErrorInfo2 *iface, IUnknown **exception)
{
    struct restricted_error_info *impl = impl_from_ILanguageExceptionErrorInfo2(iface);

    if (!exception) return E_POINTER;
    if ((*exception = impl->language_exception)) IUnknown_AddRef(*exception);
    return S_OK;
}

static HRESULT WINAPI language_error_GetPreviousLanguageExceptionErrorInfo(ILanguageExceptionErrorInfo2 *iface,
        ILanguageExceptionErrorInfo2 **previous)
{
    struct restricted_error_info *impl = impl_from_ILanguageExceptionErrorInfo2(iface);

    if (!previous) return E_POINTER;
    *previous = impl->previous ? &impl->previous->ILanguageExceptionErrorInfo2_iface : NULL;
    if (*previous) ILanguageExceptionErrorInfo2_AddRef(*previous);
    return S_OK;
}

static HRESULT WINAPI language_error_CapturePropagationContext(ILanguageExceptionErrorInfo2 *iface, IUnknown *exception);

static HRESULT WINAPI language_error_GetPropagationContextHead(ILanguageExceptionErrorInfo2 *iface,
        ILanguageExceptionErrorInfo2 **head)
{
    struct restricted_error_info *impl = impl_from_ILanguageExceptionErrorInfo2(iface);

    if (!head) return E_POINTER;
    AcquireSRWLockShared(&impl->context_lock);
    *head = impl->head ? &impl->head->ILanguageExceptionErrorInfo2_iface : NULL;
    if (*head) ILanguageExceptionErrorInfo2_AddRef(*head);
    ReleaseSRWLockShared(&impl->context_lock);
    return S_OK;
}

static const ILanguageExceptionErrorInfo2Vtbl language_error_vtbl =
{
    language_error_QueryInterface,
    language_error_AddRef,
    language_error_Release,
    language_error_GetLanguageException,
    language_error_GetPreviousLanguageExceptionErrorInfo,
    language_error_CapturePropagationContext,
    language_error_GetPropagationContextHead,
};

static HRESULT restricted_error_info_create(HRESULT code, ULONG len_msg, const WCHAR *message, ULONG len_desc,
                                           const WCHAR *desc, IUnknown *exception, IErrorInfo **info)
{
    struct restricted_error_info *impl;

    *info = NULL;
    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;

    impl->IRestrictedErrorInfo_iface.lpVtbl = &restricted_error_info_vtbl;
    impl->IErrorInfo_iface.lpVtbl = &error_info_vtbl;
    impl->ILanguageExceptionErrorInfo2_iface.lpVtbl = &language_error_vtbl;
    impl->code = code;
    impl->ref = 1;
    InitializeSRWLock(&impl->context_lock);
    if (!(impl->description = SysAllocStringLen(desc, len_desc)))
    {
        free(impl);
        return E_OUTOFMEMORY;
    }
    /* If the caller did not provide a message, use the description. */
    if (!len_msg)
    {
        message = impl->description;
        len_msg = len_desc;
    }
    if (!(impl->restricted_description = SysAllocStringLen(message, len_msg)))
    {
        SysFreeString(impl->description);
        free(impl);
        return E_OUTOFMEMORY;
    }
    if ((impl->language_exception = exception)) IUnknown_AddRef(exception);
    *info = &impl->IErrorInfo_iface;
    return S_OK;
}

/* Only the in-process apartment dispatch path can pass a private error copy.
 * Language objects still have to cross the apartment boundary through COM. */
struct error_copy
{
    struct error_copy *next;
    struct restricted_error_info *source, *dest;
    IStream *stream;
};

static struct error_copy *copy_error_node(struct restricted_error_info *source)
{
    struct error_copy *copy;
    IErrorInfo *info;

    if (!(copy = calloc(1, sizeof(*copy)))) return NULL;
    if (FAILED(restricted_error_info_create(source->code, SysStringLen(source->restricted_description),
            source->restricted_description, SysStringLen(source->description), source->description, NULL, &info)))
    {
        free(copy);
        return NULL;
    }
    copy->source = source;
    copy->dest = impl_from_IErrorInfo(info);
    return copy;
}

static BOOL prepare_error_history(struct call_error *error, struct restricted_error_info *source)
{
    struct error_copy *tail, *copy;
    struct restricted_error_info *head;

    if (!(tail = copy_error_node(source))) return FALSE;
    error->entries = tail;
    error->info = &tail->dest->IErrorInfo_iface;

    /* The source root keeps all previous entries alive. Capturing a new
     * head only prepends to the list, so no external call needs the lock. */
    for (copy = tail; copy; copy = copy->next)
    {
        source = copy->source;
        copy->source = NULL;
        AcquireSRWLockShared(&source->context_lock);
        copy->dest->context = source->context;
        head = source->head;
        ReleaseSRWLockShared(&source->context_lock);

        if (source->language_exception)
        {
            if (object_has_interface(source->language_exception, &IID_INoMarshal)) return FALSE;
            if (CoMarshalInterThreadInterfaceInStream(&IID_IUnknown, source->language_exception,
                    &copy->stream) != S_OK) return FALSE;
        }
        if (source->previous)
        {
            if (!(tail->next = copy_error_node(source->previous))) return FALSE;
            tail = tail->next;
            copy->dest->previous = tail->dest;
        }
        if (head)
        {
            if (!(tail->next = copy_error_node(head))) return FALSE;
            tail = tail->next;
            copy->dest->head = tail->dest;
        }
    }
    return TRUE;
}

void finish_call_error(struct call_error *error, BOOL deliver)
{
    struct error_copy *copy;
    BOOL valid = deliver;

    while ((copy = error->entries))
    {
        error->entries = copy->next;
        if (copy->stream)
        {
            if (valid)
            {
                IUnknown *object = NULL;

                if (CoGetInterfaceAndReleaseStream(copy->stream, &IID_IUnknown, (void **)&object) == S_OK && object)
                    copy->dest->language_exception = object;
                else
                    valid = FALSE;
            }
            else
            {
                CoReleaseMarshalData(copy->stream);
                IStream_Release(copy->stream);
            }
        }
        free(copy);
    }
    if (deliver) set_error_info(valid ? error->info : NULL);
    if (error->info) IErrorInfo_Release(error->info);
    error->info = NULL;
}

void take_call_error(struct call_error *error)
{
    IErrorInfo *info;

    if (get_error_info(&info) != S_OK) return;
    if (info->lpVtbl != &error_info_vtbl)
        error->info = copy_classic_error(info);
    else if (!prepare_error_history(error, impl_from_IErrorInfo(info)))
        finish_call_error(error, FALSE);

    IErrorInfo_Release(info);
    /* A custom marshaler may have supplied an error of its own. */
    set_error_info(NULL);
}

static HRESULT WINAPI language_error_CapturePropagationContext(ILanguageExceptionErrorInfo2 *iface, IUnknown *exception)
{
    struct restricted_error_info *impl = impl_from_ILanguageExceptionErrorInfo2(iface), *entry;
    IErrorInfo *info;
    HRESULT hr;

    /* Calling the supplied object or walking the stack can reenter COM. */
    hr = restricted_error_info_create(impl->code, SysStringLen(impl->restricted_description),
            impl->restricted_description, SysStringLen(impl->description), impl->description, exception, &info);
    if (FAILED(hr)) return hr;
    entry = impl_from_IErrorInfo(info);
    if (FAILED(hr = capture_restricted_error_context(&entry->IRestrictedErrorInfo_iface)))
    {
        IErrorInfo_Release(info);
        return hr;
    }

    AcquireSRWLockExclusive(&impl->context_lock);
    entry->previous = impl->head;
    impl->head = entry;
    ReleaseSRWLockExclusive(&impl->context_lock);
    return S_OK;
}

/***********************************************************************
 *      GetRestrictedErrorInfo (combase.@)
 */
HRESULT WINAPI GetRestrictedErrorInfo(IRestrictedErrorInfo **info)
{
    IErrorInfo *error_info;
    HRESULT hr;

    TRACE("(%p)\n", info);

    *info = NULL;
    hr = get_error_info(&error_info);
    if (hr != S_OK) return hr;

    hr = IErrorInfo_QueryInterface(error_info, &IID_IRestrictedErrorInfo, (void **)info);
    IErrorInfo_Release(error_info);
    return FAILED(hr) ? S_FALSE : S_OK;
}

/***********************************************************************
 *      SetRestrictedErrorInfo (combase.@)
 */
HRESULT WINAPI SetRestrictedErrorInfo(IRestrictedErrorInfo *info)
{
    IErrorInfo *error_info = NULL;
    HRESULT hr;

    TRACE("(%p)\n", info);

    if (!info)
        return set_error_info(NULL);

    hr = IRestrictedErrorInfo_QueryInterface(info, &IID_IErrorInfo, (void **)&error_info);
    if (FAILED(hr))
        return hr;

    hr = set_error_info(error_info);
    IErrorInfo_Release(error_info);
    return hr;
}

/***********************************************************************
 *      RoClearError (combase.@)
 */
void WINAPI RoClearError(void)
{
    struct tlsdata *tlsdata = NtCurrentTeb()->ReservedForOle;
    IErrorInfo *error_info;

    TRACE("()\n");

    if (!tlsdata)
        return;

    error_info = tlsdata->errorinfo;
    tlsdata->errorinfo = NULL;

    if (error_info)
        IErrorInfo_Release(error_info);
}

static BOOL originate_error(HRESULT error, UINT max_len, const WCHAR *message, IUnknown *exception, BOOL capture);

static HRESULT take_matching_error(HRESULT error, IRestrictedErrorInfo **info, BOOL capture)
{
    IRestrictedErrorInfo *current;
    HRESULT hr, code;

    *info = NULL;
    hr = GetRestrictedErrorInfo(&current);
    if (FAILED(hr)) return hr;
    if (hr == S_OK)
    {
        hr = get_restricted_error_code(current, &code);
        if (FAILED(hr))
        {
            SetRestrictedErrorInfo(current);
            IRestrictedErrorInfo_Release(current);
            return hr;
        }
        if (code == error)
        {
            *info = current;
            return S_OK;
        }
        IRestrictedErrorInfo_Release(current);
    }

    if (SUCCEEDED(error)) return E_UNEXPECTED;
    if (!originate_error(error, 0, NULL, NULL, capture)) return E_FAIL;
    hr = GetRestrictedErrorInfo(info);
    return hr == S_FALSE ? E_UNEXPECTED : hr;
}

/***********************************************************************
 *      RoGetMatchingRestrictedErrorInfo (combase.@)
 */
HRESULT WINAPI RoGetMatchingRestrictedErrorInfo(HRESULT error, IRestrictedErrorInfo **info)
{
    TRACE("%#lx, %p.\n", error, info);

    if (!info) return E_POINTER;
    return take_matching_error(error, info, FALSE);
}

/***********************************************************************
 *      RoCaptureErrorContext (combase.@)
 */
HRESULT WINAPI RoCaptureErrorContext(HRESULT error)
{
    IRestrictedErrorInfo *info;
    HRESULT hr;

    TRACE("%#lx.\n", error);

    if (SUCCEEDED(error))
    {
        RoClearError();
        return E_INVALIDARG;
    }

    if (FAILED(hr = take_matching_error(error, &info, TRUE))) return hr;
    hr = capture_restricted_error_context(info);
    if (SUCCEEDED(hr)) hr = SetRestrictedErrorInfo(info);
    IRestrictedErrorInfo_Release(info);
    return hr;
}

static LONG WINAPI rooriginate_handler(EXCEPTION_POINTERS *ptrs)
{
    EXCEPTION_RECORD *rec = ptrs->ExceptionRecord;
    return (rec->ExceptionCode == EXCEPTION_RO_ORIGINATEERROR) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI rotransform_handler(EXCEPTION_POINTERS *ptrs)
{
    EXCEPTION_RECORD *rec = ptrs->ExceptionRecord;

    return rec->ExceptionCode == EXCEPTION_RO_TRANSFORMERROR
            ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

static BOOL originate_error(HRESULT error, UINT max_len, const WCHAR *message, IUnknown *exception, BOOL capture)
{
    BOOL set_error, raise_exception, ret = TRUE;
    UINT32 flags, len_msg = 0, len_desc;
    WCHAR desc[512];

    TRACE("%#lx, %u, %p, %p\n", error, max_len, message, exception);

    if (SUCCEEDED(error)) return FALSE;
    RoGetErrorReportingFlags(&flags);
    /* An explicit context capture publishes an error even if automatic storage is disabled. */
    set_error = capture || ((flags & RO_ERROR_REPORTING_USESETERRORINFO) &&
                            !(flags & RO_ERROR_REPORTING_SUPPRESSSETERRORINFO));
    /* We raise a structured exception if a debugger is present and SUPPRESSEXCEPTIONS is not set.
     * However, FORCEEXCEPTIONS being set will always cause an exception to be raised. */
    raise_exception = (IsDebuggerPresent() && !(flags & RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS)) ||
                      (flags & RO_ERROR_REPORTING_FORCEEXCEPTIONS);
    if (set_error || raise_exception)
    {
        /* Get the HRESULT description. */
        if (!(len_desc = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM, NULL, error, 0, desc, ARRAY_SIZE(desc), NULL)))
            len_desc = swprintf(desc, ARRAY_SIZE(desc), L"Error code '%#lx'.\r\n", error);
        /* If the caller provided a message, find the terminating NUL and truncate it to 512 characters. */
        if (message)
        {
            max_len = max_len ? min(max_len, 512) : 512;
            while (len_msg < max_len && message[len_msg]) len_msg++;
        }
    }
    if (set_error)
    {
        IErrorInfo *info = NULL;
        HRESULT hr;

        if (FAILED(restricted_error_info_create(error, len_msg, message, len_desc, desc, exception, &info)))
            ret = FALSE;
        /* If restricted_error_info_create failed, this clears the current error object. */
        if (FAILED(hr = set_error_info(info)))
        {
            FIXME("Failed to set current error: %#lx\n", hr);
            ret = FALSE;
        }
        if (info) IErrorInfo_Release(info);
    }
    if (raise_exception)
    {
        const WCHAR *src = len_msg ? message : desc;
        ULONG len = len_msg ? len_msg : len_desc;
        WCHAR str[513];

        /* The message is bounded above and only borrowed during RaiseException. */
        memcpy(str, src, len * sizeof(WCHAR));
        str[len] = L'\0';

        __TRY
        {
            ULONG_PTR args[3];

            args[0] = error;
            args[1] = len;
            args[2] = (ULONG_PTR)str;
            RaiseException(EXCEPTION_RO_ORIGINATEERROR, 0, 3, args);
        }
        __EXCEPT(rooriginate_handler)
        {
        }
        __ENDTRY;
    }

    return ret;
}

/***********************************************************************
 *      RoOriginateLanguageException (combase.@)
 */
BOOL WINAPI RoOriginateLanguageException(HRESULT error, HSTRING message, IUnknown *language_exception)
{
    const WCHAR *buf;
    UINT32 len;

    buf = WindowsGetStringRawBuffer(message, &len);
    return originate_error(error, len, buf, language_exception, FALSE);
}

/***********************************************************************
 *      RoOriginateError (combase.@)
 */
BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message)
{
    return RoOriginateLanguageException(error, message, NULL);
}

/***********************************************************************
 *      RoOriginateErrorW (combase.@)
 */
BOOL WINAPI RoOriginateErrorW(HRESULT error, UINT max_len, const WCHAR *message)
{
    return originate_error(error, max_len, message, NULL, FALSE);
}

/***********************************************************************
 *      RoTransformErrorW (combase.@)
 */
BOOL WINAPI RoTransformErrorW(HRESULT old_error, HRESULT new_error,
        UINT max_len, const WCHAR *message)
{
    IRestrictedErrorInfo *old_info = NULL;
    IErrorInfo *new_info = NULL;
    BOOL set_error, raise_exception, ret = TRUE;
    UINT32 flags, len_msg = 0, len_desc;
    HRESULT hr, old_code = S_OK;
    WCHAR desc[512];

    TRACE("%#lx, %#lx, %u, %p.\n", old_error, new_error, max_len, message);

    if (old_error == new_error)
        return FALSE;

    if (SUCCEEDED(old_error) && SUCCEEDED(new_error))
        return FALSE;

    if (message)
    {
        max_len = max_len ? min(max_len, 512) : 512;

        while (len_msg < max_len && message[len_msg])
            len_msg++;
    }

    RoGetErrorReportingFlags(&flags);

    set_error = flags & RO_ERROR_REPORTING_USESETERRORINFO
            && !(flags & RO_ERROR_REPORTING_SUPPRESSSETERRORINFO);

    raise_exception = (IsDebuggerPresent()
            && !(flags & RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS))
            || (flags & RO_ERROR_REPORTING_FORCEEXCEPTIONS);

    if (set_error || raise_exception)
    {
        if (!(len_desc = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM, NULL,
                new_error, 0, desc, ARRAY_SIZE(desc), NULL)))
            len_desc = swprintf(desc, ARRAY_SIZE(desc),
                    L"Error code '%#lx'.\r\n", new_error);
    }

    if (set_error && SUCCEEDED(new_error))
        RoClearError();
    else if (set_error)
    {
        hr = GetRestrictedErrorInfo(&old_info);
        if (hr == S_OK)
        {
            hr = get_restricted_error_code(old_info, &old_code);

            if (FAILED(hr) || old_code != old_error)
            {
                IRestrictedErrorInfo_Release(old_info);
                old_info = NULL;
            }
        }
        else
        {
            old_info = NULL;
        }

        if (FAILED(restricted_error_info_create(new_error, len_msg, message,
                len_desc, desc, NULL, &new_info)))
        {
            ret = FALSE;
        }
        else
        {
            if (old_info)
                link_restricted_error(new_info, old_info);

            if (FAILED(hr = set_error_info(new_info)))
            {
                FIXME("Failed to set current error: %#lx\n", hr);
                ret = FALSE;
            }
        }

        if (old_info)
            IRestrictedErrorInfo_Release(old_info);
        if (new_info)
            IErrorInfo_Release(new_info);
    }

    if (raise_exception)
    {
        const WCHAR *src = len_msg ? message : desc;
        ULONG len = len_msg ? len_msg : len_desc;
        WCHAR str[513];

        memcpy(str, src, len * sizeof(WCHAR));
        str[len] = L'\0';

        __TRY
        {
            ULONG_PTR args[4];

            args[0] = old_error;
            args[1] = new_error;
            args[2] = len;
            args[3] = (ULONG_PTR)str;

            RaiseException(EXCEPTION_RO_TRANSFORMERROR, 0, 4, args);
        }
        __EXCEPT(rotransform_handler)
        {
        }
        __ENDTRY;
    }

    return ret;
}

/***********************************************************************
 *      RoTransformError (combase.@)
 */
BOOL WINAPI RoTransformError(HRESULT old_error, HRESULT new_error,
        HSTRING message)
{
    const WCHAR *buf;
    UINT32 len;

    TRACE("%#lx, %#lx, %s.\n",
            old_error, new_error, debugstr_hstring(message));

    if (!message)
        return RoTransformErrorW(old_error, new_error, 0, NULL);

    buf = WindowsGetStringRawBuffer(message, &len);
    return RoTransformErrorW(old_error, new_error, len, buf);
}

/***********************************************************************
 *      RoReportUnhandledError (combase.@)
 */
HRESULT WINAPI RoReportUnhandledError(IRestrictedErrorInfo *info)
{
    FIXME("(%p): stub\n", info);
    return S_OK;
}

static LONG error_reporting_flags = RO_ERROR_REPORTING_USESETERRORINFO;
/***********************************************************************
 *      RoSetErrorReportingFlags (combase.@)
 */
HRESULT WINAPI RoSetErrorReportingFlags(UINT32 flags)
{
    UINT32 valid_flags = RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS | RO_ERROR_REPORTING_FORCEEXCEPTIONS |
                         RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSSETERRORINFO;

    TRACE("(%08x)\n", flags);

    if (flags & ~valid_flags) return E_INVALIDARG;
    WriteRelease(&error_reporting_flags, flags);
    return S_OK;
}

/***********************************************************************
 *      RoGetErrorReportingFlags (combase.@)
 */
HRESULT WINAPI RoGetErrorReportingFlags(UINT32 *flags)
{
    TRACE("(%p)\n", flags);

    if (!flags)
        return E_POINTER;

    *flags = ReadAcquire(&error_reporting_flags);
    return S_OK;
}


/***********************************************************************
 *      CleanupTlsOleState (combase.@)
 */
void WINAPI CleanupTlsOleState(void *unknown)
{
    FIXME("(%p): stub\n", unknown);
}

/***********************************************************************
 *      DllGetActivationFactory (combase.@)
 */
HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    FIXME("(%s, %p): stub\n", debugstr_hstring(classid), factory);

    return REGDB_E_CLASSNOTREG;
}

/***********************************************************************
 *      RoFailFastWithErrorContext (combase.@)
 */
void WINAPI RoFailFastWithErrorContext(HRESULT hr)
{
    struct stowed_exception_information information = {0}, *information_array[] = {&information};
    struct tlsdata *tlsdata = NtCurrentTeb()->ReservedForOle;
    struct error_context context = {0};
    struct restricted_error_info *impl;

    TRACE("%#lx.\n", hr);

    /* TLS owns this reference. Avoid allocation and arbitrary COM callbacks in
     * a fatal path; never wait for another thread that may already have failed. */
    if (tlsdata && tlsdata->errorinfo && tlsdata->errorinfo->lpVtbl == &error_info_vtbl)
    {
        impl = impl_from_IErrorInfo(tlsdata->errorinfo);
        if (impl->code == hr && TryAcquireSRWLockShared(&impl->context_lock))
        {
            context = impl->context;
            ReleaseSRWLockShared(&impl->context_lock);
        }
    }
    if (!context.frame_count)
    {
        context.thread_id = GetCurrentThreadId();
        context.frame_count = RtlCaptureStackBackTrace(1, ARRAY_SIZE(context.frames), context.frames, NULL);
    }

    information.size = sizeof(information);
    information.signature = 0x53453032; /* STOWED_EXCEPTION_INFORMATION_V2_SIGNATURE, 'SE02'. */
    information.result = hr;
    information.thread_id_and_form = (context.thread_id & ~3u) | 1; /* Binary form. */
    information.data.binary.address = context.frame_count ? context.frames[0] : __builtin_return_address(0);
    information.data.binary.word_size = sizeof(void *);
    information.data.binary.word_count = context.frame_count;
    information.data.binary.frames = context.frames;

    RoFailFastWithErrorContextInternal2(hr, ARRAY_SIZE(information_array), information_array);
}
