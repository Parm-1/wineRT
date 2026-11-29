/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "initguid.h"
#include "private.h"
#include "archive_private.h"
#include "wine/appxpackaging.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appxpackaging);

static LONG module_refs, factory_refs, package_factory_refs, class_refs;
static unixlib_handle_t archive_unixlib;
static BOOL package_archive_supported;
static BOOL deployment_archive_supported;
static BOOL authentication_archive_supported;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    struct archive_request probe = {.input_size = APPX_ARCHIVE_UNIX_ABI};

    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        if (!__wine_init_unix_call() && __wine_unixlib_handle && !WINE_UNIX_CALL(archive_unix_open, &probe))
        {
            archive_unixlib = __wine_unixlib_handle;
            probe.input_size = APPX_PACKAGE_ARCHIVE_UNIX_ABI;
            package_archive_supported = !WINE_UNIX_CALL(archive_unix_open, &probe);
            probe.input_size = APPX_DEPLOYMENT_ARCHIVE_UNIX_ABI;
            deployment_archive_supported = !WINE_UNIX_CALL(archive_unix_open, &probe);
            probe.input_size = APPX_AUTHENTICATION_ARCHIVE_UNIX_ABI;
            authentication_archive_supported = !WINE_UNIX_CALL(archive_unix_open, &probe);
        }
    }
    return TRUE;
}

HRESULT WINAPI __wine_create_appx_deployment_reader(IStream *stream, IAppxPackageReader **package,
                                                   IAppxBundleReader **bundle)
{
    enum appx_archive_kind kind;
    struct appx_archive archive;
    HRESULT hr;

    if (!package || !bundle) return E_POINTER;
    *package = NULL;
    *bundle = NULL;
    if (!stream) return E_INVALIDARG;
    if (!deployment_archive_supported) return E_NOTIMPL;
    if (FAILED(hr = appx_archive_open_deployment(archive_unixlib, stream, INT_MAX, &archive, &kind))) return hr;
    TRACE("deployment archive kind %s.\n", kind == APPX_ARCHIVE_BUNDLE ? "bundle" : "package");
    if (kind == APPX_ARCHIVE_BUNDLE) hr = appx_bundle_reader_create_from_archive(&archive, bundle);
    else hr = appx_package_reader_create_from_archive(&archive, package);
    appx_archive_close(&archive);
    return hr;
}

HRESULT WINAPI __wine_create_appx_deployment_reader_v2(IStream *stream, IAppxPackageReader **package,
                                                      IAppxBundleReader **bundle, PCCERT_CONTEXT *signer)
{
    enum appx_archive_kind kind;
    struct appx_archive archive;
    HRESULT hr;

    if (!package || !bundle || !signer) return E_POINTER;
    *package = NULL;
    *bundle = NULL;
    *signer = NULL;
    if (!stream) return E_INVALIDARG;
    if (!deployment_archive_supported || !authentication_archive_supported)
    {
        TRACE("authenticated deployment archive ABI unavailable.\n");
        return E_NOTIMPL;
    }
    if (FAILED(hr = appx_archive_open_deployment(archive_unixlib, stream, INT_MAX, &archive, &kind))) return hr;
    TRACE("authenticated deployment archive kind %s.\n", kind == APPX_ARCHIVE_BUNDLE ? "bundle" : "package");
    if (SUCCEEDED(hr = appx_archive_authenticate(&archive, kind, signer)))
    {
        if (kind == APPX_ARCHIVE_BUNDLE) hr = appx_bundle_reader_create_from_archive(&archive, bundle);
        else hr = appx_package_reader_create_from_archive(&archive, package);
        if (FAILED(hr))
        {
            CertFreeCertificateContext(*signer);
            *signer = NULL;
        }
    }
    appx_archive_close(&archive);
    return hr;
}

static HRESULT create_deployment_reader(IStream *input, wine_appx_deployment_preflight *preflight,
        void *context, IAppxPackageReader **package, IAppxBundleReader **bundle, PCCERT_CONTEXT *signer,
        struct wine_appx_authentication_evidence **evidence, IStream **snapshot)
{
    IAppxPackageReader *package_reader = NULL;
    IAppxBundleReader *bundle_reader = NULL;
    IAppxBundleManifestReader *bundle_manifest = NULL;
    const struct appx_archive *held;
    PCCERT_CONTEXT cert = NULL;
    struct wine_appx_authentication_evidence *auth = NULL;
    enum appx_archive_kind kind;
    struct appx_archive archive;
    IUnknown *owner;
    HRESULT hr;

    if (package) *package = NULL;
    if (bundle) *bundle = NULL;
    if (signer) *signer = NULL;
    if (evidence) *evidence = NULL;
    if (snapshot) *snapshot = NULL;
    if (!package || !bundle || (!signer && !evidence) || (signer && evidence) || !snapshot) return E_POINTER;
    if (!input || !preflight) return E_INVALIDARG;
    if (!deployment_archive_supported || !authentication_archive_supported)
    {
        TRACE("authenticated deployment archive ABI unavailable.\n");
        return E_NOTIMPL;
    }
    if (FAILED(hr = appx_archive_open_deployment(archive_unixlib, input, INT_MAX, &archive, &kind))) return hr;
    TRACE("deployment snapshot archive kind %s.\n", kind == APPX_ARCHIVE_BUNDLE ? "bundle" : "package");
    if (kind == APPX_ARCHIVE_BUNDLE)
    {
        if (FAILED(hr = appx_bundle_reader_create_from_archive(&archive, &bundle_reader))) goto done;
        held = appx_bundle_reader_archive(bundle_reader);
        owner = (IUnknown *)bundle_reader;
    }
    else
    {
        if (FAILED(hr = appx_package_reader_create_from_archive(&archive, &package_reader))) goto done;
        held = &archive;
        owner = (IUnknown *)package_reader;
    }
    if (FAILED(hr = preflight(package_reader, bundle_reader, context))) goto done;
    if (evidence)
    {
        if (FAILED(hr = appx_archive_authenticate_evidence(held, kind, &auth))) goto done;
    }
    else if (FAILED(hr = appx_archive_authenticate(held, kind, &cert))) goto done;
    if (bundle_reader)
    {
        if (FAILED(hr = IAppxBundleReader_GetManifest(bundle_reader, &bundle_manifest))) goto done;
        hr = appx_archive_bind_bundle_identities(held, bundle_manifest, MAX_BUNDLE_MANIFEST_SIZE);
        IAppxBundleManifestReader_Release(bundle_manifest);
        bundle_manifest = NULL;
        if (FAILED(hr)) goto done;
    }
    if ((!evidence && !cert) || (evidence && (!auth || !auth->signer || !auth->message_store)))
    {
        hr = E_UNEXPECTED;
        goto done;
    }
    if (FAILED(hr = appx_readonly_stream_create(owner, held->data, held->size, snapshot))) goto done;
    if (package_reader) appx_package_reader_adopt_archive(package_reader, &archive);
    *package = package_reader;
    *bundle = bundle_reader;
    if (evidence)
    {
        *evidence = auth;
        auth = NULL;
    }
    else
    {
        *signer = cert;
        cert = NULL;
    }
    return S_OK;

done:
    if (bundle_manifest) IAppxBundleManifestReader_Release(bundle_manifest);
    appx_authentication_evidence_free(auth);
    CertFreeCertificateContext(cert);
    if (bundle_reader) IAppxBundleReader_Release(bundle_reader);
    if (package_reader) IAppxPackageReader_Release(package_reader);
    appx_archive_close(&archive);
    return hr;
}

HRESULT WINAPI __wine_create_appx_deployment_reader_v3(IStream *input, wine_appx_deployment_preflight *preflight,
        void *context, IAppxPackageReader **package, IAppxBundleReader **bundle, PCCERT_CONTEXT *signer,
        IStream **snapshot)
{
    return create_deployment_reader(input, preflight, context, package, bundle, signer, NULL, snapshot);
}

HRESULT WINAPI __wine_create_appx_deployment_reader_v4(IStream *input, wine_appx_deployment_preflight *preflight,
        void *context, IAppxPackageReader **package, IAppxBundleReader **bundle,
        struct wine_appx_authentication_evidence **evidence, IStream **snapshot)
{
    return create_deployment_reader(input, preflight, context, package, bundle, NULL, evidence, snapshot);
}

void WINAPI __wine_free_appx_authentication_evidence(struct wine_appx_authentication_evidence *evidence)
{
    appx_authentication_evidence_free(evidence);
}

HRESULT WINAPI __wine_visit_appx_deployment_payloads(IAppxPackageReader *package, SIZE_T entry_limit,
        wine_appx_deployment_payload_callback *callback, void *context)
{
    if (!package) return E_INVALIDARG;
    return appx_package_reader_visit_payloads(package, entry_limit, callback, context);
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

static HRESULT WINAPI package_factory_QueryInterface(IAppxFactory *iface, REFIID iid, void **out)
{
    return appx_query_interface((IUnknown *)iface, iid, &IID_IAppxFactory, out);
}

static ULONG WINAPI package_factory_AddRef(IAppxFactory *iface)
{
    appx_object_addref();
    return InterlockedIncrement(&package_factory_refs);
}

static ULONG WINAPI package_factory_Release(IAppxFactory *iface)
{
    ULONG ref = InterlockedDecrement(&package_factory_refs);

    appx_object_release();
    return ref;
}

static HRESULT WINAPI package_factory_CreatePackageWriter(IAppxFactory *iface, IStream *stream,
                                                           APPX_PACKAGE_SETTINGS *settings, IAppxPackageWriter **out)
{
    FIXME("iface %p, stream %p, settings %p, out %p stub.\n", iface, stream, settings, out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI package_factory_CreatePackageReader(IAppxFactory *iface, IStream *stream,
                                                           IAppxPackageReader **out)
{
    TRACE("iface %p, stream %p, out %p.\n", iface, stream, out);
    if (!out) return E_POINTER;
    if (!stream || !package_archive_supported)
    {
        *out = NULL;
        return stream ? E_NOTIMPL : E_INVALIDARG;
    }
    return appx_package_reader_create(archive_unixlib, stream, out);
}

static HRESULT WINAPI package_factory_CreateManifestReader(IAppxFactory *iface, IStream *stream,
                                                            IAppxManifestReader **out)
{
    FIXME("iface %p, stream %p, out %p stub.\n", iface, stream, out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI package_factory_CreateBlockMapReader(IAppxFactory *iface, IStream *stream,
                                                            IAppxBlockMapReader **out)
{
    FIXME("iface %p, stream %p, out %p stub.\n", iface, stream, out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI package_factory_CreateValidatedBlockMapReader(IAppxFactory *iface, IStream *stream,
                                                                     LPCWSTR signature, IAppxBlockMapReader **out)
{
    FIXME("iface %p, stream %p, signature %s, out %p stub.\n", iface, stream, debugstr_w(signature), out);
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const IAppxFactoryVtbl package_factory_vtbl =
{
    package_factory_QueryInterface,
    package_factory_AddRef,
    package_factory_Release,
    package_factory_CreatePackageWriter,
    package_factory_CreatePackageReader,
    package_factory_CreateManifestReader,
    package_factory_CreateBlockMapReader,
    package_factory_CreateValidatedBlockMapReader,
};

static IAppxFactory package_factory = {&package_factory_vtbl};

struct class_factory
{
    IClassFactory IClassFactory_iface;
    IUnknown *factory;
};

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
    struct class_factory *factory = CONTAINING_RECORD(iface, struct class_factory, IClassFactory_iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    return IUnknown_QueryInterface(factory->factory, iid, out);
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

static struct class_factory bundle_class = {{&class_factory_vtbl}, (IUnknown *)&bundle_factory};
static struct class_factory package_class = {{&class_factory_vtbl}, (IUnknown *)&package_factory};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    TRACE("clsid %s, iid %s, out %p.\n", debugstr_guid(clsid), debugstr_guid(iid), out);
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(clsid, &CLSID_AppxBundleFactory))
        return IClassFactory_QueryInterface(&bundle_class.IClassFactory_iface, iid, out);
    if (IsEqualGUID(clsid, &CLSID_AppxFactory))
        return IClassFactory_QueryInterface(&package_class.IClassFactory_iface, iid, out);
    return CLASS_E_CLASSNOTAVAILABLE;
}
