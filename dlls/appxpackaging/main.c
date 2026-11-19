/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "initguid.h"
#include "private.h"
#include "archive_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appxpackaging);

static LONG module_refs, factory_refs, class_refs;
static unixlib_handle_t archive_unixlib;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    struct archive_request probe = {.input_size = APPX_ARCHIVE_UNIX_ABI};

    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        if (!__wine_init_unix_call() && __wine_unixlib_handle && !WINE_UNIX_CALL(archive_unix_open, &probe))
            archive_unixlib = __wine_unixlib_handle;
    }
    return TRUE;
}

void appx_object_addref(void)
{
    InterlockedIncrement(&module_refs);
}

void appx_object_release(void)
{
    InterlockedDecrement(&module_refs);
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return InterlockedCompareExchange(&module_refs, 0, 0) ? S_FALSE : S_OK;
}

static HRESULT WINAPI bundle_factory_QueryInterface(IAppxBundleFactory *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IAppxBundleFactory) && !IsEqualGUID(iid, &IID_IUnknown)) return E_NOINTERFACE;
    IAppxBundleFactory_AddRef(iface);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI bundle_factory_AddRef(IAppxBundleFactory *iface)
{
    appx_object_addref();
    return InterlockedIncrement(&factory_refs);
}

static ULONG WINAPI bundle_factory_Release(IAppxBundleFactory *iface)
{
    ULONG ref = InterlockedDecrement(&factory_refs);

    appx_object_release();
    return ref;
}

static HRESULT WINAPI bundle_factory_CreateBundleWriter(IAppxBundleFactory *iface, IStream *stream, UINT64 version,
                                                        IAppxBundleWriter **writer)
{
    FIXME("iface %p, stream %p, version %s, writer %p stub.\n", iface, stream, wine_dbgstr_longlong(version), writer);
    if (!writer) return E_POINTER;
    *writer = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI bundle_factory_CreateBundleReader(IAppxBundleFactory *iface, IStream *stream,
                                                        IAppxBundleReader **reader)
{
    TRACE("iface %p, stream %p, reader %p.\n", iface, stream, reader);
    if (!reader) return E_POINTER;
    *reader = NULL;
    if (!archive_unixlib) return E_NOTIMPL;
    if (!stream) return E_INVALIDARG;
    return appx_bundle_reader_create(archive_unixlib, stream, reader);
}

static HRESULT WINAPI bundle_factory_CreateBundleManifestReader(IAppxBundleFactory *iface, IStream *stream,
                                                                IAppxBundleManifestReader **reader)
{
    TRACE("iface %p, stream %p, reader %p.\n", iface, stream, reader);
    if (!reader) return E_POINTER;
    *reader = NULL;
    if (!stream) return E_INVALIDARG;
    return bundle_manifest_create(stream, reader);
}

static const IAppxBundleFactoryVtbl bundle_factory_vtbl =
{
    bundle_factory_QueryInterface,
    bundle_factory_AddRef,
    bundle_factory_Release,
    bundle_factory_CreateBundleWriter,
    bundle_factory_CreateBundleReader,
    bundle_factory_CreateBundleManifestReader,
};

static IAppxBundleFactory bundle_factory = {&bundle_factory_vtbl};

static HRESULT WINAPI class_factory_QueryInterface(IClassFactory *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IClassFactory) && !IsEqualGUID(iid, &IID_IUnknown)) return E_NOINTERFACE;
    IClassFactory_AddRef(iface);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI class_factory_AddRef(IClassFactory *iface)
{
    appx_object_addref();
    return InterlockedIncrement(&class_refs);
}

static ULONG WINAPI class_factory_Release(IClassFactory *iface)
{
    ULONG ref = InterlockedDecrement(&class_refs);

    appx_object_release();
    return ref;
}

static HRESULT WINAPI class_factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    return IAppxBundleFactory_QueryInterface(&bundle_factory, iid, out);
}

static HRESULT WINAPI class_factory_LockServer(IClassFactory *iface, BOOL lock)
{
    if (lock) appx_object_addref();
    else appx_object_release();
    return S_OK;
}

static const IClassFactoryVtbl class_factory_vtbl =
{
    class_factory_QueryInterface,
    class_factory_AddRef,
    class_factory_Release,
    class_factory_CreateInstance,
    class_factory_LockServer,
};

static IClassFactory class_factory = {&class_factory_vtbl};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    TRACE("clsid %s, iid %s, out %p.\n", debugstr_guid(clsid), debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(clsid, &CLSID_AppxBundleFactory)) return CLASS_E_CLASSNOTAVAILABLE;
    return IClassFactory_QueryInterface(&class_factory, iid, out);
}
