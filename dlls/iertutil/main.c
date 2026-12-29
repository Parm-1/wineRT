/*
 * Copyright 2024-2026 Zhiyi Zhang for CodeWeavers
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

#include "private.h"
#include "iertutil_classes.h"

WINE_DEFAULT_DEBUG_CHANNEL(iertutil);

struct uri
{
    IUriRuntimeClass IUriRuntimeClass_iface;
    IUriRuntimeClassWithAbsoluteCanonicalUri IUriRuntimeClassWithAbsoluteCanonicalUri_iface;
    IStringable IStringable_iface;
    IUri *uri;
    LONG ref;
};

static inline struct uri *impl_from_IUriRuntimeClass(IUriRuntimeClass *iface)
{
    return CONTAINING_RECORD(iface, struct uri, IUriRuntimeClass_iface);
}

static HRESULT STDMETHODCALLTYPE uri_QueryInterface(IUriRuntimeClass *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IUnknown)
        || IsEqualGUID(iid, &IID_IInspectable)
        || IsEqualGUID(iid, &IID_IUriRuntimeClass))
    {
        IUnknown_AddRef(iface);
        *out = iface;
        return S_OK;
    }
    if (IsEqualGUID(iid, &IID_IUriRuntimeClassWithAbsoluteCanonicalUri))
    {
        struct uri *impl = impl_from_IUriRuntimeClass(iface);

        IUriRuntimeClass_AddRef(iface);
        *out = &impl->IUriRuntimeClassWithAbsoluteCanonicalUri_iface;
        return S_OK;
    }
    if (IsEqualGUID(iid, &IID_IStringable))
    {
        struct uri *impl = impl_from_IUriRuntimeClass(iface);

        IUriRuntimeClass_AddRef(iface);
        *out = &impl->IStringable_iface;
        return S_OK;
    }

    FIXME("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE uri_AddRef(IUriRuntimeClass *iface)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);
    ULONG ref = InterlockedIncrement(&impl->ref);
    TRACE("iface %p, ref %lu.\n", iface, ref);
    return ref;
}

static ULONG STDMETHODCALLTYPE uri_Release(IUriRuntimeClass *iface)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    TRACE("iface %p, ref %lu.\n", iface, ref);

    if (!ref)
    {
        IUri_Release(impl->uri);
        free(impl);
    }

    return ref;
}

static HRESULT STDMETHODCALLTYPE uri_GetIids(IUriRuntimeClass *iface, ULONG *iid_count,
        IID **iids)
{
    FIXME("iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE uri_GetRuntimeClassName(IUriRuntimeClass *iface,
                                                         HSTRING *class_name)
{
    FIXME("iface %p, class_name %p stub!\n", iface, class_name);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE uri_GetTrustLevel(IUriRuntimeClass *iface, TrustLevel *trust_level)
{
    FIXME("iface %p, trust_level %p stub!\n", iface, trust_level);
    return E_NOTIMPL;
}

static HRESULT uri_prop_to_hstring(IUri *uri, Uri_PROPERTY prop, HSTRING *out)
{
    BSTR bstr = NULL;
    HRESULT hr;

    hr = IUri_GetPropertyBSTR(uri, prop, &bstr, 0);
    if (FAILED(hr))
    {
        *out = NULL;
        return hr;
    }

    if (hr == S_FALSE || !SysStringLen(bstr))
    {
        SysFreeString(bstr);
        *out = NULL;
        return S_OK;
    }

    hr = WindowsCreateString(bstr, SysStringLen(bstr), out);
    SysFreeString(bstr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE uri_AbsoluteUri(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_ABSOLUTE_URI, value);
}

static HRESULT STDMETHODCALLTYPE uri_DisplayUri(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_DISPLAY_URI, value);
}

static HRESULT STDMETHODCALLTYPE uri_Domain(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_DOMAIN, value);
}

static HRESULT STDMETHODCALLTYPE uri_Extension(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_EXTENSION, value);
}

static HRESULT STDMETHODCALLTYPE uri_Fragment(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_FRAGMENT, value);
}

static HRESULT STDMETHODCALLTYPE uri_Host(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_HOST, value);
}

static HRESULT STDMETHODCALLTYPE uri_Password(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_PASSWORD, value);
}

static HRESULT STDMETHODCALLTYPE uri_Path(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_PATH, value);
}

static HRESULT STDMETHODCALLTYPE uri_Query(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_QUERY, value);
}

static HRESULT STDMETHODCALLTYPE uri_QueryParsed(IUriRuntimeClass *iface,
                                                 IWwwFormUrlDecoderRuntimeClass **decoder)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);
    HSTRING query = NULL;
    HRESULT hr;

    TRACE("iface %p, decoder %p.\n", iface, decoder);

    if (!decoder) return E_POINTER;
    *decoder = NULL;
    if (FAILED(hr = uri_prop_to_hstring(impl->uri, Uri_PROPERTY_QUERY, &query))) return hr;
    hr = www_form_url_decoder_create(query, decoder);
    WindowsDeleteString(query);
    return hr;
}

static HRESULT STDMETHODCALLTYPE uri_RawUri(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_RAW_URI, value);
}

static HRESULT STDMETHODCALLTYPE uri_SchemeName(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_SCHEME_NAME, value);
}

static HRESULT STDMETHODCALLTYPE uri_UserName(IUriRuntimeClass *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);

    TRACE("iface %p, value %p.\n", iface, value);

    return uri_prop_to_hstring(impl->uri, Uri_PROPERTY_USER_NAME, value);
}

static HRESULT STDMETHODCALLTYPE uri_Port(IUriRuntimeClass *iface, INT32 *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);
    DWORD port;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IUri_GetPropertyDWORD(impl->uri, Uri_PROPERTY_PORT, &port, 0);
    if (hr == S_OK)
    {
        *value = port;
        return S_OK;
    }

    return S_FALSE;
}

static HRESULT STDMETHODCALLTYPE uri_Suspicious(IUriRuntimeClass *iface, boolean *value)
{
    struct uri *impl = impl_from_IUriRuntimeClass(iface);
    BSTR absolute_uri = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    if (!value) return E_POINTER;
    if (FAILED(hr = IUri_GetAbsoluteUri(impl->uri, &absolute_uri))) return hr;

    *value = hr == S_FALSE || !SysStringLen(absolute_uri);
    SysFreeString(absolute_uri);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE uri_Equals(IUriRuntimeClass *iface, IUriRuntimeClass *uri,
                                            boolean *value)
{
    FIXME("iface %p, uri %p, value %p stub!\n", iface, uri, value);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE uri_CombineUri(IUriRuntimeClass *iface, HSTRING relative_uri,
                                                IUriRuntimeClass **instance)
{
    FIXME("iface %p, relative_uri %s, instance %p stub!\n", iface, debugstr_hstring(relative_uri), instance);
    return E_NOTIMPL;
}

static const struct IUriRuntimeClassVtbl uri_vtbl =
{
    uri_QueryInterface,
    uri_AddRef,
    uri_Release,
    /* IInspectable methods */
    uri_GetIids,
    uri_GetRuntimeClassName,
    uri_GetTrustLevel,
    /* IUriRuntimeClass methods */
    uri_AbsoluteUri,
    uri_DisplayUri,
    uri_Domain,
    uri_Extension,
    uri_Fragment,
    uri_Host,
    uri_Password,
    uri_Path,
    uri_Query,
    uri_QueryParsed,
    uri_RawUri,
    uri_SchemeName,
    uri_UserName,
    uri_Port,
    uri_Suspicious,
    uri_Equals,
    uri_CombineUri,
};

DEFINE_IINSPECTABLE(uri_canonical, IUriRuntimeClassWithAbsoluteCanonicalUri, struct uri, IUriRuntimeClass_iface)
DEFINE_IINSPECTABLE(uri_stringable, IStringable, struct uri, IUriRuntimeClass_iface)

static HRESULT WINAPI uri_stringable_ToString(IStringable *iface, HSTRING *value)
{
    struct uri *impl = impl_from_IStringable(iface);

    if (!value) return E_POINTER;
    return uri_AbsoluteUri(&impl->IUriRuntimeClass_iface, value);
}

static const IStringableVtbl uri_stringable_vtbl =
{
    uri_stringable_QueryInterface,
    uri_stringable_AddRef,
    uri_stringable_Release,
    uri_stringable_GetIids,
    uri_stringable_GetRuntimeClassName,
    uri_stringable_GetTrustLevel,
    uri_stringable_ToString,
};

static BOOL uri_ascii_hex(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}

static HRESULT WINAPI uri_canonical_AbsoluteCanonicalUri(IUriRuntimeClassWithAbsoluteCanonicalUri *iface,
        HSTRING *value)
{
    struct uri *impl = impl_from_IUriRuntimeClassWithAbsoluteCanonicalUri(iface);
    static const WCHAR hex[] = L"0123456789ABCDEF";
    BSTR absolute = NULL;
    unsigned char *utf8;
    WCHAR *escaped, *p;
    UINT length;
    HRESULT hr;
    int i, size;

    TRACE("iface %p, value %p.\n", iface, value);

    if (!value) return E_POINTER;
    *value = NULL;
    hr = IUri_GetPropertyBSTR(impl->uri, Uri_PROPERTY_ABSOLUTE_URI, &absolute, Uri_PUNYCODE_IDN_HOST);
    if (FAILED(hr)) return hr;
    if (!(length = SysStringLen(absolute)))
    {
        SysFreeString(absolute);
        return S_OK;
    }

    if (length > INT_MAX)
    {
        SysFreeString(absolute);
        return E_OUTOFMEMORY;
    }
    size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, absolute, length, NULL, 0, NULL, NULL);
    if (!size || size > UINT_MAX / (3 * sizeof(WCHAR)) || !(utf8 = malloc(size)))
    {
        hr = size ? E_OUTOFMEMORY : HRESULT_FROM_WIN32(GetLastError());
        SysFreeString(absolute);
        return hr;
    }
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, absolute, length, (char *)utf8, size, NULL, NULL))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        SysFreeString(absolute);
        free(utf8);
        return hr;
    }
    SysFreeString(absolute);

    if (!(escaped = malloc((size_t)size * 3 * sizeof(*escaped))))
    {
        free(utf8);
        return E_OUTOFMEMORY;
    }
    /* Encode bytes after parsing so URI delimiters and existing escapes keep their meaning. */
    for (i = 0, p = escaped; i < size; ++i)
    {
        unsigned char c = utf8[i];

        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                || (c && strchr("-._~:/?#[]@!$&'()*+,;=", c))
                || (c == '%' && size - i > 2 && uri_ascii_hex(utf8[i + 1]) && uri_ascii_hex(utf8[i + 2])))
            *p++ = c;
        else
        {
            *p++ = '%';
            *p++ = hex[c >> 4];
            *p++ = hex[c & 0x0f];
        }
    }
    hr = WindowsCreateString(escaped, p - escaped, value);
    free(escaped);
    free(utf8);
    return hr;
}

static const IUriRuntimeClassWithAbsoluteCanonicalUriVtbl uri_canonical_vtbl =
{
    uri_canonical_QueryInterface,
    uri_canonical_AddRef,
    uri_canonical_Release,
    uri_canonical_GetIids,
    uri_canonical_GetRuntimeClassName,
    uri_canonical_GetTrustLevel,
    uri_canonical_AbsoluteCanonicalUri,
};

struct iertutil
{
    IActivationFactory IActivationFactory_iface;
    const IID *iid;
    union
    {
        IUriRuntimeClassFactory uri;
        IWwwFormUrlDecoderRuntimeClassFactory decoder;
    } factory;
    LONG ref;
};

static inline struct iertutil *impl_from_IActivationFactory(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct iertutil, IActivationFactory_iface);
}

static HRESULT STDMETHODCALLTYPE iertutil_QueryInterface(IActivationFactory *iface, REFIID iid,
                                                         void **out)
{
    struct iertutil *impl = impl_from_IActivationFactory(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable)
            || IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = iface;
    else if (IsEqualGUID(iid, impl->iid))
        *out = &impl->factory;
    else
        return E_NOINTERFACE;

    IActivationFactory_AddRef(iface);
    return S_OK;
}

static ULONG STDMETHODCALLTYPE iertutil_AddRef(IActivationFactory *iface)
{
    struct iertutil *impl = impl_from_IActivationFactory(iface);
    ULONG ref = InterlockedIncrement(&impl->ref);
    TRACE("iface %p, ref %lu.\n", iface, ref);
    return ref;
}

static ULONG STDMETHODCALLTYPE iertutil_Release(IActivationFactory *iface)
{
    struct iertutil *impl = impl_from_IActivationFactory(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);
    TRACE("iface %p, ref %lu.\n", iface, ref);
    return ref;
}

static HRESULT STDMETHODCALLTYPE iertutil_GetIids(IActivationFactory *iface, ULONG *iid_count,
                                                  IID **iids)
{
    struct iertutil *impl = impl_from_IActivationFactory(iface);

    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    if (!(*iids = CoTaskMemAlloc(2 * sizeof(**iids)))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IActivationFactory;
    (*iids)[1] = *impl->iid;
    *iid_count = 2;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iertutil_GetRuntimeClassName(IActivationFactory *iface,
                                                              HSTRING *class_name)
{
    if (!class_name) return E_POINTER;
    *class_name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT STDMETHODCALLTYPE iertutil_GetTrustLevel(IActivationFactory *iface,
                                                        TrustLevel *trust_level)
{
    if (!trust_level) return E_POINTER;
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iertutil_ActivateInstance(IActivationFactory *iface,
                                                           IInspectable **instance)
{
    if (!instance) return E_POINTER;
    *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl activation_factory_vtbl =
{
    iertutil_QueryInterface,
    iertutil_AddRef,
    iertutil_Release,
    /* IInspectable methods */
    iertutil_GetIids,
    iertutil_GetRuntimeClassName,
    iertutil_GetTrustLevel,
    /* IActivationFactory methods */
    iertutil_ActivateInstance,
};

DEFINE_IINSPECTABLE_(uri_factory, IUriRuntimeClassFactory, struct iertutil,
        impl_from_IUriRuntimeClassFactory, factory.uri, &impl->IActivationFactory_iface)

static HRESULT STDMETHODCALLTYPE uri_factory_CreateUri(IUriRuntimeClassFactory *iface,
                                                       HSTRING uri_string,
                                                       IUriRuntimeClass **instance)
{
    const WCHAR *raw_buffer;
    struct uri *uri_impl;
    HRESULT hr;
    IUri *uri;

    TRACE("iface %p, uri_string %s, instance %p.\n", iface, debugstr_hstring(uri_string), instance);

    if (!uri_string)
        return E_POINTER;

    raw_buffer = WindowsGetStringRawBuffer(uri_string, NULL);
    hr = CreateUri(raw_buffer, Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME | Uri_CREATE_NO_DECODE_EXTRA_INFO, 0, &uri);
    if (FAILED(hr))
    {
        *instance = NULL;
        return E_INVALIDARG;
    }

    uri_impl = calloc(1, sizeof(*uri_impl));
    if (!uri_impl)
    {
        IUri_Release(uri);
        return E_OUTOFMEMORY;
    }

    uri_impl->IUriRuntimeClass_iface.lpVtbl = &uri_vtbl;
    uri_impl->IUriRuntimeClassWithAbsoluteCanonicalUri_iface.lpVtbl = &uri_canonical_vtbl;
    uri_impl->IStringable_iface.lpVtbl = &uri_stringable_vtbl;
    uri_impl->uri = uri;
    uri_impl->ref = 1;

    *instance = &uri_impl->IUriRuntimeClass_iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE uri_factory_CreateWithRelativeUri(IUriRuntimeClassFactory *iface,
                                                                   HSTRING base_uri,
                                                                   HSTRING relative_uri,
                                                                   IUriRuntimeClass **instance)
{
    FIXME("iface %p, base_uri %s, relative_uri %s, instance %p stub!\n", iface,
          debugstr_hstring(base_uri), debugstr_hstring(relative_uri), instance);
    return E_NOTIMPL;
}

static const struct IUriRuntimeClassFactoryVtbl uri_factory_vtbl =
{
    uri_factory_QueryInterface,
    uri_factory_AddRef,
    uri_factory_Release,
    /* IInspectable methods */
    uri_factory_GetIids,
    uri_factory_GetRuntimeClassName,
    uri_factory_GetTrustLevel,
    /* IUriRuntimeClassFactory methods */
    uri_factory_CreateUri,
    uri_factory_CreateWithRelativeUri,
};

DEFINE_IINSPECTABLE_(decoder_factory, IWwwFormUrlDecoderRuntimeClassFactory, struct iertutil,
        impl_from_IWwwFormUrlDecoderRuntimeClassFactory, factory.decoder, &impl->IActivationFactory_iface)

static HRESULT WINAPI decoder_factory_CreateWwwFormUrlDecoder(IWwwFormUrlDecoderRuntimeClassFactory *iface,
        HSTRING query, IWwwFormUrlDecoderRuntimeClass **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!query) return E_POINTER;
    return www_form_url_decoder_create(query, out);
}

static const IWwwFormUrlDecoderRuntimeClassFactoryVtbl decoder_factory_vtbl =
{
    decoder_factory_QueryInterface,
    decoder_factory_AddRef,
    decoder_factory_Release,
    decoder_factory_GetIids,
    decoder_factory_GetRuntimeClassName,
    decoder_factory_GetTrustLevel,
    decoder_factory_CreateWwwFormUrlDecoder,
};

static struct iertutil uri_factory =
{
    {&activation_factory_vtbl},
    &IID_IUriRuntimeClassFactory,
    {.uri = {&uri_factory_vtbl}},
    1
};

static struct iertutil decoder_factory =
{
    {&activation_factory_vtbl},
    &IID_IWwwFormUrlDecoderRuntimeClassFactory,
    {.decoder = {&decoder_factory_vtbl}},
    1
};

typedef struct
{
    IClassFactory IClassFactory_iface;
    HRESULT (*pfnCreateInstance)(IUnknown *pUnkOuter, LPVOID *ppObj);
} ClassFactory;

static inline ClassFactory *impl_from_IClassFactory(IClassFactory *iface)
{
    return CONTAINING_RECORD(iface, ClassFactory, IClassFactory_iface);
}

static HRESULT WINAPI CF_QueryInterface(IClassFactory *iface, REFIID riid, void **ppv)
{
    *ppv = NULL;

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory))
    {
        *ppv = iface;
        return S_OK;
    }

    WARN("(%p)->(%s %p)\n", iface, debugstr_guid(riid), ppv);
    return E_NOINTERFACE;
}

static ULONG WINAPI CF_AddRef(IClassFactory *iface)
{
    return 2;
}

static ULONG WINAPI CF_Release(IClassFactory *iface)
{
    return 1;
}

static HRESULT WINAPI CF_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid,
                                        void **ppv)
{
    ClassFactory *This = impl_from_IClassFactory(iface);
    IUnknown *unk;
    HRESULT hr;

    TRACE("(%p)->(%p %s %p)\n", iface, outer, debugstr_guid(riid), ppv);

    *ppv = NULL;

    if (outer && !IsEqualGUID(riid, &IID_IUnknown))
        return CLASS_E_NOAGGREGATION;

    hr = This->pfnCreateInstance(outer, (void **)&unk);
    if (FAILED(hr))
        return hr;

    hr = IUnknown_QueryInterface(unk, riid, ppv);
    IUnknown_Release(unk);
    return hr;
}

static HRESULT WINAPI CF_LockServer(IClassFactory *iface, BOOL dolock)
{
    TRACE("(%d)\n", dolock);
    return S_OK;
}

static const IClassFactoryVtbl ClassFactoryVtbl =
{
    CF_QueryInterface,
    CF_AddRef,
    CF_Release,
    CF_CreateInstance,
    CF_LockServer
};

static ClassFactory CUriCF = {{&ClassFactoryVtbl}, Uri_Construct};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
    TRACE("clsid %s, riid %s, out %p.\n", debugstr_guid(clsid), debugstr_guid(riid), out);

    if (IsEqualGUID(clsid, &CLSID_CUri))
        return IClassFactory_QueryInterface(&CUriCF.IClassFactory_iface, riid, out);

    FIXME("%s: no class found.\n", debugstr_guid(clsid));
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    static const WCHAR *const uri = RuntimeClass_Windows_Foundation_Uri;
    static const WCHAR *const decoder = RuntimeClass_Windows_Foundation_WwwFormUrlDecoder;
    const WCHAR *name;
    UINT32 length;

    TRACE("classid %s, factory %p.\n", debugstr_hstring(classid), factory);

    if (!factory) return E_POINTER;
    *factory = NULL;
    name = WindowsGetStringRawBuffer(classid, &length);
    if (length == wcslen(uri) && !memcmp(name, uri, length * sizeof(*name)))
        *factory = &uri_factory.IActivationFactory_iface;
    else if (length == wcslen(decoder) && !memcmp(name, decoder, length * sizeof(*name)))
        *factory = &decoder_factory.IActivationFactory_iface;
    else
        return CLASS_E_CLASSNOTAVAILABLE;

    IActivationFactory_AddRef(*factory);
    return S_OK;
}
