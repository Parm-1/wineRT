/*
 * Copyright 2022 Nikolay Sivov for CodeWeavers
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

#include "initguid.h"
#include "cryptowinrt_private.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>

#include "wine/debug.h"
#include "objbase.h"

#include "bcrypt.h"
#include "wincrypt.h"

#define WIDL_using_Windows_Security_Cryptography
#include "windows.security.cryptography.h"
#include "weakreference.h"

/* The linked Buffer implementation defines IID_IBufferByteAccess. */
#undef INITGUID
#include "guiddef.h"
#include "buffer_helpers.h"

WINE_DEFAULT_DEBUG_CHANNEL(crypto);

extern IActivationFactory *buffer_activation_factory;

static HRESULT get_buffer_bytes( IBuffer *buffer, UINT32 length, BYTE **bytes, IBufferByteAccess **access )
{
    IBufferByteAccess *byte_access;
    HRESULT hr;

    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&byte_access ))) return hr;
    *bytes = NULL;
    if (SUCCEEDED(hr = IBufferByteAccess_Buffer( byte_access, bytes )) && length && !*bytes)
        hr = E_INVALIDARG;
    if (FAILED(hr))
    {
        IBufferByteAccess_Release( byte_access );
        return hr;
    }
    *access = byte_access;
    return S_OK;
}

HRESULT get_input_bytes( IBuffer *buffer, UINT32 *length, BYTE **bytes, IBufferByteAccess **access )
{
    UINT32 capacity;
    HRESULT hr;

    if (!buffer) return E_POINTER;
    if (FAILED(hr = IBuffer_get_Length( buffer, length ))) return hr;
    if (FAILED(hr = IBuffer_get_Capacity( buffer, &capacity ))) return hr;
    if (*length > capacity) return E_INVALIDARG;
    return get_buffer_bytes( buffer, *length, bytes, access );
}

HRESULT create_output_buffer( UINT32 length, IBuffer **out, BYTE **bytes, IBufferByteAccess **access )
{
    IBufferFactory *factory;
    IBuffer *buffer;
    HRESULT hr;

    /* Use the linked Wine Buffer implementation without public activation. */
    if (FAILED(hr = IActivationFactory_QueryInterface( buffer_activation_factory, &IID_IBufferFactory,
                                                        (void **)&factory ))) return hr;
    hr = IBufferFactory_Create( factory, length, &buffer );
    IBufferFactory_Release( factory );
    if (FAILED(hr)) return hr;

    if (FAILED(hr = IBuffer_put_Length( buffer, length )) ||
        FAILED(hr = get_buffer_bytes( buffer, length, bytes, access )))
    {
        IBuffer_Release( buffer );
        return hr;
    }

    *out = buffer;
    return S_OK;
}

struct cryptobuffer_factory
{
    IActivationFactory IActivationFactory_iface;
    ICryptographicBufferStatics ICryptographicBufferStatics_iface;
    LONG refcount;
};

static inline struct cryptobuffer_factory *impl_from_IActivationFactory(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct cryptobuffer_factory, IActivationFactory_iface);
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_factory_QueryInterface(
        IActivationFactory *iface, REFIID iid, void **out)
{
    struct cryptobuffer_factory *factory = impl_from_IActivationFactory(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IUnknown) ||
        IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) ||
        IsEqualGUID(iid, &IID_IActivationFactory))
    {
        IUnknown_AddRef(iface);
        *out = &factory->IActivationFactory_iface;
        return S_OK;
    }

    if (IsEqualGUID(iid, &IID_ICryptographicBufferStatics))
    {
        IUnknown_AddRef(iface);
        *out = &factory->ICryptographicBufferStatics_iface;
        return S_OK;
    }

    FIXME("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE cryptobuffer_factory_AddRef(IActivationFactory *iface)
{
    struct cryptobuffer_factory *factory = impl_from_IActivationFactory(iface);
    ULONG refcount = InterlockedIncrement(&factory->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE cryptobuffer_factory_Release(IActivationFactory *iface)
{
    struct cryptobuffer_factory *factory = impl_from_IActivationFactory(iface);
    ULONG refcount = InterlockedDecrement(&factory->refcount);

    TRACE("iface %p, refcount %lu.\n", iface, refcount);

    return refcount;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_factory_GetIids(
        IActivationFactory *iface, ULONG *iid_count, IID **iids)
{
    FIXME("iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_factory_GetRuntimeClassName(
        IActivationFactory *iface, HSTRING *class_name)
{
    FIXME("iface %p, class_name %p stub!\n", iface, class_name);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_factory_GetTrustLevel(
        IActivationFactory *iface, TrustLevel *trust_level)
{
    FIXME("iface %p, trust_level %p stub!\n", iface, trust_level);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_factory_ActivateInstance(
        IActivationFactory *iface, IInspectable **instance)
{
    FIXME("iface %p, instance %p stub!\n", iface, instance);
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl cryptobuffer_factory_vtbl =
{
    cryptobuffer_factory_QueryInterface,
    cryptobuffer_factory_AddRef,
    cryptobuffer_factory_Release,
    /* IInspectable methods */
    cryptobuffer_factory_GetIids,
    cryptobuffer_factory_GetRuntimeClassName,
    cryptobuffer_factory_GetTrustLevel,
    /* IActivationFactory methods */
    cryptobuffer_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE(cryptobuffer_statics, ICryptographicBufferStatics, struct cryptobuffer_factory, IActivationFactory_iface);

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_Compare(
        ICryptographicBufferStatics *iface, IBuffer *object1, IBuffer *object2, boolean *is_equal)
{
    FIXME("iface %p, object1 %p, object2 %p, is_equal %p stub!\n", iface, object1, object2, is_equal);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_GenerateRandom(
        ICryptographicBufferStatics *iface, UINT32 length, IBuffer **buffer)
{
    FIXME("iface %p, length %u, buffer %p stub!\n", iface, length, buffer);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_GenerateRandomNumber(
        ICryptographicBufferStatics *iface, UINT32 *value)
{
    TRACE("iface %p, value %p.\n", iface, value);

    BCryptGenRandom(NULL, (UCHAR *)value, sizeof(*value), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_CreateFromByteArray(
        ICryptographicBufferStatics *iface, UINT32 value_size, BYTE *value, IBuffer **buffer)
{
    IBufferByteAccess *access;
    BYTE *data;
    HRESULT hr;

    TRACE("iface %p, value_size %u, value %p, buffer %p.\n", iface, value_size, value, buffer);

    if (!buffer) return E_POINTER;
    *buffer = NULL;
    if (value_size && !value) return E_POINTER;

    if (FAILED(hr = create_output_buffer(value_size, buffer, &data, &access))) return hr;
    if (value_size) memcpy(data, value, value_size);
    IBufferByteAccess_Release(access);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_CopyToByteArray(
        ICryptographicBufferStatics *iface, IBuffer *buffer, UINT32 *value_size, BYTE **value)
{
    IBufferByteAccess *access;
    BYTE *data, *copy;
    UINT32 length;
    HRESULT hr;

    TRACE("iface %p, buffer %p, value_size %p, value %p.\n", iface, buffer, value_size, value);

    if (value_size) *value_size = 0;
    if (value) *value = NULL;
    if (!value_size || !value) return E_POINTER;

    if (FAILED(hr = get_input_bytes(buffer, &length, &data, &access))) return hr;
    if (length)
    {
        if ((copy = CoTaskMemAlloc(length)))
        {
            memcpy(copy, data, length);
            *value_size = length;
            *value = copy;
        }
        else hr = E_OUTOFMEMORY;
    }
    IBufferByteAccess_Release(access);
    return hr;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_DecodeFromHexString(
        ICryptographicBufferStatics *iface, HSTRING value, IBuffer **buffer)
{
    FIXME("iface %p, value %p, buffer %p stub!\n", iface, value, buffer);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_EncodeToHexString(
        ICryptographicBufferStatics *iface, IBuffer *buffer, HSTRING *value)
{
    FIXME("iface %p, buffer %p, value %p stub!\n", iface, buffer, value);

    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_DecodeFromBase64String(
        ICryptographicBufferStatics *iface, HSTRING value, IBuffer **buffer)
{
    IBufferByteAccess *access;
    DWORD size = 0;
    UINT32 length;
    IBuffer *out;
    const WCHAR *string;
    BYTE *data;
    HRESULT hr;

    TRACE("iface %p, value %p, buffer %p.\n", iface, value, buffer);

    if (!buffer) return E_POINTER;
    *buffer = NULL;
    string = WindowsGetStringRawBuffer(value, &length);
    if (length && !CryptStringToBinaryW(string, length, CRYPT_STRING_BASE64, NULL, &size, NULL, NULL))
        return HRESULT_FROM_WIN32(GetLastError());

    if (FAILED(hr = create_output_buffer(size, &out, &data, &access))) return hr;
    if (size && !CryptStringToBinaryW(string, length, CRYPT_STRING_BASE64, data, &size, NULL, NULL))
        hr = HRESULT_FROM_WIN32(GetLastError());
    IBufferByteAccess_Release(access);
    if (FAILED(hr)) IBuffer_Release(out);
    else *buffer = out;
    return hr;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_EncodeToBase64String(
        ICryptographicBufferStatics *iface, IBuffer *buffer, HSTRING *value)
{
    IBufferByteAccess *buffer_access;
    HSTRING_BUFFER str_buffer;
    void *data = NULL;
    UINT32 length = 0;
    DWORD ret_length;
    WCHAR *str;
    HRESULT hr;

    TRACE("iface %p, buffer %p, value %p.\n", iface, buffer, value);

    if (buffer)
    {
        IBuffer_get_Length(buffer, &length);
        if (length)
        {
            if (SUCCEEDED(IBuffer_QueryInterface(buffer, &IID_IBufferByteAccess, (void **)&buffer_access)))
            {
                IBufferByteAccess_Buffer(buffer_access, (byte **)&data);
                IBufferByteAccess_Release(buffer_access);
            }
        }
    }

    if (!length)
        return WindowsCreateString(NULL, 0, value);

    if (!data)
        return E_FAIL;

    if (!CryptBinaryToStringW(data, length, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, NULL, &ret_length))
        return E_FAIL;

    if (FAILED(hr = WindowsPreallocateStringBuffer(ret_length, &str, &str_buffer)))
        return hr;

    if (!CryptBinaryToStringW(data, length, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, str, &ret_length))
    {
        WindowsDeleteStringBuffer(str_buffer);
        return E_FAIL;
    }

    return WindowsPromoteStringBuffer(str_buffer, value);
}

static HRESULT get_utf8_conversion_error(BOOL encode)
{
    DWORD error = GetLastError();

    if (encode && error == ERROR_NO_UNICODE_TRANSLATION) return E_INVALIDARG;
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

static HRESULT get_utf8_size(const WCHAR *str, UINT32 length, UINT32 *size)
{
    UINT32 total = 0, chunk;
    int count;

    if (length > INT_MAX) return E_OUTOFMEMORY;

    while (length)
    {
        /* Bound each sizing call by the worst-case three bytes per code unit. */
        chunk = min(length, INT_MAX / 3);
        if (chunk < length && IS_SURROGATE_PAIR(str[chunk - 1], str[chunk])) --chunk;

        count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, str, chunk, NULL, 0, NULL, NULL);
        if (count <= 0) return get_utf8_conversion_error(TRUE);
        if ((UINT32)count > INT_MAX - total) return E_OUTOFMEMORY;
        total += count;

        str += chunk;
        length -= chunk;
    }

    *size = total;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_ConvertStringToBinary(
        ICryptographicBufferStatics *iface, HSTRING value, BinaryStringEncoding encoding,
        IBuffer **buffer)
{
    IBufferByteAccess *access;
    UINT32 length, size, i;
    IBuffer *output;
    const WCHAR *str;
    BYTE *data;
    HRESULT hr;
    unsigned int low;
    int count;

    TRACE("iface %p, value %p, encoding %d, buffer %p.\n", iface, value, encoding, buffer);

    if (!buffer) return E_POINTER;
    *buffer = NULL;
    if (encoding != BinaryStringEncoding_Utf8 && encoding != BinaryStringEncoding_Utf16LE &&
        encoding != BinaryStringEncoding_Utf16BE) return E_NOTIMPL;

    str = WindowsGetStringRawBuffer(value, &length);
    if (!length) return S_OK;

    if (encoding == BinaryStringEncoding_Utf8)
    {
        if (FAILED(hr = get_utf8_size(str, length, &size))) return hr;
    }
    else
    {
        if (length > UINT32_MAX / sizeof(WCHAR)) return E_OUTOFMEMORY;
        size = length * sizeof(WCHAR);
    }

    if (FAILED(hr = create_output_buffer(size, &output, &data, &access))) return hr;
    if (encoding == BinaryStringEncoding_Utf8)
    {
        count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, str, length, (char *)data, size, NULL, NULL);
        if (count <= 0) hr = get_utf8_conversion_error(TRUE);
        else if ((UINT32)count != size) hr = E_INVALIDARG;
    }
    else
    {
        low = encoding == BinaryStringEncoding_Utf16BE;
        for (i = 0; i < length; ++i, data += 2)
        {
            data[low] = str[i];
            data[1 - low] = str[i] >> 8;
        }
    }
    IBufferByteAccess_Release(access);
    if (FAILED(hr)) IBuffer_Release(output);
    else *buffer = output;
    return hr;
}

static HRESULT STDMETHODCALLTYPE cryptobuffer_statics_ConvertBinaryToString(
        ICryptographicBufferStatics *iface, BinaryStringEncoding encoding, IBuffer *buffer, HSTRING *value)
{
    IBufferByteAccess *access;
    HSTRING_BUFFER string;
    UINT32 length, count, i;
    unsigned int low;
    BYTE *data;
    WCHAR *str;
    HRESULT hr;
    int converted;

    TRACE("iface %p, encoding %d, buffer %p, value %p.\n", iface, encoding, buffer, value);

    if (!value) return E_POINTER;
    *value = NULL;
    if (encoding != BinaryStringEncoding_Utf8 && encoding != BinaryStringEncoding_Utf16LE &&
        encoding != BinaryStringEncoding_Utf16BE) return S_OK;

    if (FAILED(hr = get_input_bytes(buffer, &length, &data, &access))) return hr;
    if (!length) goto done;

    if (encoding == BinaryStringEncoding_Utf8)
    {
        if (length > INT_MAX)
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        converted = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data, length, NULL, 0);
        if (converted <= 0)
        {
            hr = get_utf8_conversion_error(FALSE);
            goto done;
        }
        count = converted;
    }
    else
    {
        if (length % sizeof(WCHAR))
        {
            hr = OLE_E_CANTCONVERT;
            goto done;
        }
        count = length / sizeof(WCHAR);
    }

#ifndef _WIN64
    /* Leave room for the string header and terminator on 32-bit builds. */
    if (count > PTRDIFF_MAX / sizeof(WCHAR))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
#endif
    if (FAILED(hr = WindowsPreallocateStringBuffer(count, &str, &string))) goto done;
    if (encoding == BinaryStringEncoding_Utf8)
    {
        converted = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data, length, str, count);
        if (converted <= 0) hr = get_utf8_conversion_error(FALSE);
        else if (converted != count) hr = E_INVALIDARG;
    }
    else
    {
        low = encoding == BinaryStringEncoding_Utf16BE;
        for (i = 0; i < count; ++i, data += 2)
            str[i] = data[low] | (data[1 - low] << 8);
    }

    if (SUCCEEDED(hr)) hr = WindowsPromoteStringBuffer(string, value);
    if (FAILED(hr)) WindowsDeleteStringBuffer(string);

done:
    IBufferByteAccess_Release(access);
    return hr;
}

static const struct ICryptographicBufferStaticsVtbl cryptobuffer_statics_vtbl =
{
    cryptobuffer_statics_QueryInterface,
    cryptobuffer_statics_AddRef,
    cryptobuffer_statics_Release,
    /* IInspectable methods */
    cryptobuffer_statics_GetIids,
    cryptobuffer_statics_GetRuntimeClassName,
    cryptobuffer_statics_GetTrustLevel,
    /* ICryptographicBufferStatics methods */
    cryptobuffer_statics_Compare,
    cryptobuffer_statics_GenerateRandom,
    cryptobuffer_statics_GenerateRandomNumber,
    cryptobuffer_statics_CreateFromByteArray,
    cryptobuffer_statics_CopyToByteArray,
    cryptobuffer_statics_DecodeFromHexString,
    cryptobuffer_statics_EncodeToHexString,
    cryptobuffer_statics_DecodeFromBase64String,
    cryptobuffer_statics_EncodeToBase64String,
    cryptobuffer_statics_ConvertStringToBinary,
    cryptobuffer_statics_ConvertBinaryToString,
};

static struct cryptobuffer_factory cryptobuffer_factory =
{
    .IActivationFactory_iface.lpVtbl = &cryptobuffer_factory_vtbl,
    .ICryptographicBufferStatics_iface.lpVtbl = &cryptobuffer_statics_vtbl,
    .refcount = 1,
};

IActivationFactory *cryptobuffer_activation_factory = &cryptobuffer_factory.IActivationFactory_iface;

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
    FIXME("clsid %s, riid %s, out %p stub!\n", debugstr_guid(clsid), debugstr_guid(riid), out);
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    const WCHAR *name = WindowsGetStringRawBuffer(classid, NULL);

    TRACE("classid %s, factory %p.\n", debugstr_hstring(classid), factory);

    *factory = NULL;

    if (!wcscmp(name, RuntimeClass_Windows_Security_Cryptography_CryptographicBuffer))
        IActivationFactory_QueryInterface(cryptobuffer_activation_factory, &IID_IActivationFactory, (void **)factory);
    if (!wcscmp(name, RuntimeClass_Windows_Security_Credentials_KeyCredentialManager))
        IActivationFactory_QueryInterface(credentials_activation_factory, &IID_IActivationFactory, (void **)factory);

    if (!wcscmp(name, RuntimeClass_Windows_Security_Cryptography_Core_HashAlgorithmNames))
        IActivationFactory_QueryInterface(hash_algorithm_names_activation_factory, &IID_IActivationFactory,
                                         (void **)factory);

    if (!wcscmp(name, RuntimeClass_Windows_Security_Cryptography_Core_HashAlgorithmProvider))
        IActivationFactory_QueryInterface(hash_algorithm_provider_activation_factory, &IID_IActivationFactory,
                                         (void **)factory);

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}
