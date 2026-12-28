/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "wine/appxpackaging.h"
#include "wine/test.h"
#include "bcrypt.h"
#include "shlwapi.h"

struct changing_stream
{
    IStream IStream_iface;
    const BYTE *data;
    ULONG size, position, rewinds, transferred;
};

static HRESULT WINAPI input_Stat(IStream *iface, STATSTG *stat, DWORD flags)
{
    struct changing_stream *input = CONTAINING_RECORD(iface, struct changing_stream, IStream_iface);

    memset(stat, 0, sizeof(*stat));
    stat->type = STGTY_STREAM;
    stat->cbSize.QuadPart = input->size;
    return S_OK;
}

static HRESULT WINAPI input_Seek(IStream *iface, LARGE_INTEGER offset, DWORD origin, ULARGE_INTEGER *position)
{
    struct changing_stream *input = CONTAINING_RECORD(iface, struct changing_stream, IStream_iface);

    if (origin != STREAM_SEEK_SET || offset.QuadPart) return STG_E_INVALIDFUNCTION;
    if (position) position->QuadPart = 0;
    input->position = 0;
    ++input->rewinds;
    return S_OK;
}

static HRESULT WINAPI input_Read(IStream *iface, void *buffer, ULONG size, ULONG *read)
{
    struct changing_stream *input = CONTAINING_RECORD(iface, struct changing_stream, IStream_iface);
    ULONG count = min(size, input->size - input->position);

    memcpy(buffer, input->data + input->position, count);
    if (count && !input->position && input->rewinds > 1) *(BYTE *)buffer = 0;
    input->position += count;
    input->transferred += count;
    if (read) *read = count;
    return count == size ? S_OK : S_FALSE;
}

static const IStreamVtbl input_vtbl =
{
    .Stat = input_Stat,
    .Seek = input_Seek,
    .Read = input_Read,
};

static BYTE *read_fixture(const WCHAR *path, DWORD *length)
{
    LARGE_INTEGER size;
    HANDLE file;
    BYTE *data = NULL;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 1024 * 1024 &&
        (data = malloc(size.QuadPart)))
    {
        if (!ReadFile(file, data, size.QuadPart, length, NULL) || *length != size.QuadPart)
        {
            free(data);
            data = NULL;
        }
    }
    CloseHandle(file);
    return data;
}

struct preflight
{
    unsigned int calls;
    IAppxPackageReader *reader;
    HRESULT result;
};

static HRESULT WINAPI observe_preflight(IAppxPackageReader *package, IAppxBundleReader *bundle, void *context)
{
    struct preflight *preflight = context;

    ok(!!package && !bundle, "Unexpected readers %p, %p.\n", package, bundle);
    ++preflight->calls;
    preflight->reader = package;
    return preflight->result;
}

static HRESULT WINAPI observe_bundle_preflight(IAppxPackageReader *package, IAppxBundleReader *bundle, void *context)
{
    unsigned int *calls = context;

    ok(!package && !!bundle, "Unexpected readers %p, %p.\n", package, bundle);
    ++*calls;
    return S_OK;
}

static void compare_stream(IStream *stream, const BYTE *bytes, ULONG size)
{
    BYTE buffer[4096];
    ULONG count, chunk;
    HRESULT hr;

    for (; size; size -= count, bytes += count)
    {
        chunk = min(size, sizeof(buffer));
        hr = IStream_Read(stream, buffer, chunk, &count);
        if (hr != S_OK || count != chunk || memcmp(buffer, bytes, chunk))
        {
            ok(0, "Stream mismatch with %lu bytes remaining, hr %#lx, count %lu.\n", size, hr, count);
            return;
        }
    }
    hr = IStream_Read(stream, buffer, 1, &count);
    ok(SUCCEEDED(hr) && !count, "End of stream returned %#lx, %lu bytes.\n", hr, count);
}

struct payload_expected
{
    const WCHAR *name;
    SIZE_T size;
    BYTE digest[32];
};

static const struct payload_expected stored_payloads[] =
{
    {L"icon.png", 5568, {0x33,0xfe,0x2a,0x35,0x75,0x3a,0xe4,0x35,0x0d,0xc8,0x01,0x00,0x4a,0x9d,0x5a,0xf8,
                         0x88,0x7c,0x70,0x02,0x8c,0x2b,0x03,0x49,0xe7,0x57,0x3a,0x64,0xdb,0x3c,0xea,0x88}},
    {L"unsigned.exe", 131073, {0x15,0xae,0x09,0xfb,0x23,0x92,0x23,0x6e,0x63,0xa5,0x7c,0xb5,0x02,0x74,0x10,0xd6,
                               0xc0,0x4e,0xab,0x86,0x57,0x65,0xad,0xd4,0x02,0xa9,0xb4,0xe5,0x4e,0xc6,0xe0,0x04}},
};

static const struct payload_expected deflated_payloads[] =
{
    {L"app.exe", 149605, {0x34,0x40,0x69,0x0e,0x5f,0x55,0x12,0x53,0x39,0xa8,0x96,0x25,0xe6,0x16,0xcc,0xfb,
                           0xd9,0x2f,0xce,0x85,0xf6,0xe8,0xf2,0x88,0x9f,0x51,0xb3,0xc2,0x50,0xfe,0xd6,0xe9}},
    {L"Assets/Square150x150Logo.png", 468,
     {0x69,0x87,0x3e,0x18,0x7c,0xa1,0xe2,0x89,0x3b,0x91,0xcb,0x3d,0x89,0xb5,0xda,0x61,
      0x0a,0x24,0x9a,0x54,0xba,0xe5,0x52,0x81,0xa6,0x8b,0xef,0x8a,0x95,0x1a,0x63,0xfc}},
    {L"Assets/Square44x44Logo.png", 136,
     {0x95,0x17,0x79,0xfc,0xf6,0x4c,0x26,0xad,0xc4,0xd5,0xf0,0x63,0x66,0xf9,0x35,0xc3,
      0x80,0x33,0x4e,0x39,0xf1,0xed,0xed,0x47,0xeb,0x64,0xf0,0x14,0x36,0xd0,0xfa,0x16}},
    {L"Assets/StoreLogo.png", 147,
     {0xa0,0x99,0x3f,0x53,0x34,0xdd,0x49,0x43,0x39,0x09,0xbb,0xc8,0x65,0x13,0x70,0xda,
      0xae,0x4e,0x4d,0x34,0xc6,0x53,0x1e,0xd1,0xeb,0x5d,0xdf,0x67,0xc1,0xc4,0x0e,0xf0}},
};

struct payload_observer
{
    const struct payload_expected *expected;
    unsigned int count, calls;
    HRESULT result;
};

static HRESULT WINAPI observe_payload(const WCHAR *name, const WCHAR *media_type, const BYTE *data,
                                      SIZE_T size, void *context)
{
    struct payload_observer *observer = context;
    const struct payload_expected *expected;
    BYTE digest[32];
    DWORD digest_size = sizeof(digest);
    BOOL hashed;

    ok(observer->calls < observer->count, "Unexpected payload %s.\n", wine_dbgstr_w(name));
    if (observer->calls >= observer->count) return E_FAIL;
    expected = observer->expected + observer->calls;
    ok(!wcscmp(name, expected->name), "Payload %u name %s.\n",
       observer->calls, wine_dbgstr_w(name));
    ok(!!media_type, "Payload %s has no media type.\n", wine_dbgstr_w(name));
    ok(size == expected->size, "Payload %s size %Iu, expected %Iu.\n",
       wine_dbgstr_w(name), size, expected->size);
    hashed = CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, NULL, data, size, digest, &digest_size);
    ok(hashed && digest_size == sizeof(digest), "Could not hash payload %s, error %lu.\n",
       wine_dbgstr_w(name), GetLastError());
    if (hashed) ok(!memcmp(digest, expected->digest, sizeof(digest)),
                   "Payload %s bytes differ from the authenticated fixture.\n", wine_dbgstr_w(name));
    ++observer->calls;
    return observer->result;
}

static void test_snapshot(wine_create_appx_deployment_reader_v3 *create,
                          wine_visit_appx_deployment_payloads *visit, HRESULT (WINAPI *can_unload)(void))
{
    struct changing_stream input = {{&input_vtbl}};
    struct preflight preflight = {0};
    IAppxPackageReader *package;
    IAppxBundleReader *bundle;
    IStream *snapshot, *clone, *manifest;
    PCCERT_CONTEXT signer;
    IAppxFile *file;
    BYTE *bytes, *xml, byte;
    DWORD size, xml_size;
    ULONG count = 0;
    HRESULT hr;

    package = (void *)1;
    bundle = (void *)1;
    signer = (void *)1;
    snapshot = (void *)1;
    hr = create(NULL, observe_preflight, &preflight, &package, &bundle, &signer, &snapshot);
    ok(hr == E_INVALIDARG && !package && !bundle && !signer && !snapshot,
       "Null input returned %#lx, %p, %p, %p, %p.\n", hr, package, bundle, signer, snapshot);

    if (!(bytes = read_fixture(L"deployment-fixture.appx", &size)))
    {
        win_skip("Supply the owned signed deployment-fixture.appx beside the test working directory.\n");
        return;
    }
    xml = read_fixture(L"deployment-manifest.xml", &xml_size);
    ok(!!xml, "Missing manifest reference for the supplied fixture.\n");
    if (!xml) goto done;
    input.data = bytes;
    input.size = size;

    preflight.result = E_ABORT;
    package = (void *)1;
    bundle = (void *)1;
    signer = (void *)1;
    snapshot = (void *)1;
    hr = create(&input.IStream_iface, observe_preflight, &preflight, &package, &bundle, &signer, &snapshot);
    ok(hr == E_ABORT && !package && !bundle && !signer && !snapshot,
       "Aborted preflight returned %#lx, %p, %p, %p, %p.\n", hr, package, bundle, signer, snapshot);
    ok(preflight.calls == 1 && input.rewinds == 1 && input.transferred == size,
       "Aborted preflight calls %u, rewinds %lu, bytes %lu.\n", preflight.calls, input.rewinds, input.transferred);
    ok(can_unload() == S_OK, "Preflight failure retained a reader.\n");

    preflight = (struct preflight){0};
    input.position = input.rewinds = input.transferred = 0;
    hr = create(&input.IStream_iface, observe_preflight, &preflight, &package, &bundle, &signer, &snapshot);
    ok(hr == S_OK && package && !bundle && signer && snapshot,
       "Valid input returned %#lx, %p, %p, %p, %p.\n", hr, package, bundle, signer, snapshot);
    if (FAILED(hr)) goto done;
    ok(preflight.calls == 1 && preflight.reader == package, "Preflight reader changed or called %u times.\n",
       preflight.calls);
    ok(input.rewinds == 1 && input.transferred == size, "Acquired %lu times, transferred %lu of %lu bytes.\n",
       input.rewinds, input.transferred, size);

    hr = IAppxPackageReader_GetFootprintFile(package, APPX_FOOTPRINT_FILE_TYPE_MANIFEST, &file);
    ok(hr == S_OK, "GetFootprintFile returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IAppxFile_GetStream(file, &manifest);
        ok(hr == S_OK, "GetStream returned %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            compare_stream(manifest, xml, xml_size);
            IStream_Release(manifest);
        }
        IAppxFile_Release(file);
    }
    if (visit)
    {
        struct payload_observer observer = {stored_payloads, ARRAY_SIZE(stored_payloads)};

        hr = visit(NULL, 1024 * 1024, observe_payload, &observer);
        ok(hr == E_INVALIDARG && !observer.calls, "Null payload reader returned %#lx.\n", hr);
        hr = visit(package, 1024 * 1024, NULL, &observer);
        ok(hr == E_INVALIDARG && !observer.calls, "Null payload callback returned %#lx.\n", hr);
        hr = visit(package, 5567, observe_payload, &observer);
        ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE) && !observer.calls,
           "Bounded payload visit returned %#lx after %u callbacks.\n", hr, observer.calls);
        observer.result = E_ABORT;
        hr = visit(package, 1024 * 1024, observe_payload, &observer);
        ok(hr == E_ABORT && observer.calls == 1, "Aborted payload visit returned %#lx after %u callbacks.\n",
           hr, observer.calls);
        observer = (struct payload_observer){stored_payloads, ARRAY_SIZE(stored_payloads)};
        hr = visit(package, 1024 * 1024, observe_payload, &observer);
        ok(hr == S_OK && observer.calls == 2, "Payload visit returned %#lx after %u callbacks.\n",
           hr, observer.calls);
    }
    else win_skip("Private authenticated payload visitor is unavailable.\n");
    IAppxPackageReader_Release(package);
    CertFreeCertificateContext(signer);

    hr = IStream_Write(snapshot, "!", 1, &count);
    ok(hr == STG_E_ACCESSDENIED && !count, "Snapshot write returned %#lx, %lu bytes.\n", hr, count);
    hr = IStream_Read(snapshot, &byte, 1, &count);
    ok(hr == S_OK && count == 1 && byte == bytes[0], "Snapshot first read returned %#lx, %lu bytes.\n", hr, count);
    hr = IStream_Clone(snapshot, &clone);
    ok(hr == S_OK, "Clone returned %#lx.\n", hr);
    IStream_Release(snapshot);
    if (SUCCEEDED(hr))
    {
        ok(can_unload() == S_FALSE, "Clone failed to keep the module's objects live.\n");
        compare_stream(clone, bytes + 1, size - 1);
        IStream_Release(clone);
    }
    ok(can_unload() == S_OK, "Snapshot reader or its stream leaked.\n");

done:
    free(xml);
    free(bytes);
}

static void test_deflated_payloads(wine_create_appx_deployment_reader_v3 *create,
                                   wine_visit_appx_deployment_payloads *visit)
{
    struct payload_observer observer = {deflated_payloads, ARRAY_SIZE(deflated_payloads)};
    struct preflight preflight = {0};
    IAppxPackageReader *package = NULL;
    IAppxBundleReader *bundle = NULL;
    PCCERT_CONTEXT signer = NULL;
    IStream *stream, *snapshot = NULL;
    BYTE *bytes;
    DWORD size;
    HRESULT hr;

    if (!visit)
    {
        win_skip("Private authenticated payload visitor is unavailable.\n");
        return;
    }
    if (!(bytes = read_fixture(L"deployment-deflate-fixture.appx", &size)))
    {
        win_skip("Supply deployment-deflate-fixture.appx beside the test working directory.\n");
        return;
    }
    stream = SHCreateMemStream(bytes, size);
    free(bytes);
    ok(!!stream, "Could not create deflated fixture stream.\n");
    if (!stream) return;
    hr = create(stream, observe_preflight, &preflight, &package, &bundle, &signer, &snapshot);
    ok(hr == S_OK && package && !bundle && signer && snapshot,
       "Deflated fixture returned %#lx, %p, %p, %p, %p.\n", hr, package, bundle, signer, snapshot);
    if (SUCCEEDED(hr))
    {
        hr = visit(package, 1024 * 1024, observe_payload, &observer);
        ok(hr == S_OK && observer.calls == observer.count,
           "Deflated payload visit returned %#lx after %u callbacks.\n", hr, observer.calls);
    }
    if (snapshot) IStream_Release(snapshot);
    if (package) IAppxPackageReader_Release(package);
    CertFreeCertificateContext(signer);
    IStream_Release(stream);
}

static void test_authentication_evidence(wine_create_appx_deployment_reader_v4 *create,
        wine_free_appx_authentication_evidence *free_evidence, HRESULT (WINAPI *can_unload)(void))
{
    struct wine_appx_authentication_evidence *evidence = NULL;
    struct preflight preflight = {0};
    IAppxPackageReader *package = NULL;
    IAppxBundleReader *bundle = NULL;
    PCCERT_CONTEXT stored = NULL;
    IStream *stream, *snapshot = NULL;
    BYTE *bytes;
    DWORD size;
    HRESULT hr;

    if (!create || !free_evidence)
    {
        win_skip("Private deployment reader v4 is unavailable.\n");
        return;
    }
    if (!(bytes = read_fixture(L"deployment-deflate-fixture.appx", &size)))
    {
        win_skip("Supply deployment-deflate-fixture.appx beside the test working directory.\n");
        return;
    }
    stream = SHCreateMemStream(bytes, size);
    free(bytes);
    ok(!!stream, "Could not create authentication evidence stream.\n");
    if (!stream) return;
    hr = create(stream, observe_preflight, &preflight, &package, &bundle, &evidence, &snapshot);
    ok(hr == S_OK && package && !bundle && evidence && snapshot,
       "Evidence reader returned %#lx, %p, %p, %p, %p.\n", hr, package, bundle, evidence, snapshot);
    IStream_Release(stream);
    if (FAILED(hr) || !package || !evidence || !snapshot)
    {
        if (snapshot) IStream_Release(snapshot);
        if (package) IAppxPackageReader_Release(package);
        if (evidence) free_evidence(evidence);
        return;
    }
    ok(evidence->signer && evidence->message_store, "Evidence omitted primary certificate material.\n");
    ok(!evidence->timestamp && !evidence->timestamp_signer && !evidence->timestamp_store,
       "Non-timestamped fixture returned timestamp material %p, %p, %p.\n",
       evidence->timestamp, evidence->timestamp_signer, evidence->timestamp_store);
    IStream_Release(snapshot);
    IAppxPackageReader_Release(package);
    ok(can_unload() == S_FALSE, "Authentication evidence failed to retain the module.\n");
    if (evidence->signer && evidence->message_store)
    {
        stored = CertFindCertificateInStore(evidence->message_store,
                X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_EXISTING, evidence->signer, NULL);
        ok(!!stored, "Primary signer was not retained in the message store, error %lu.\n", GetLastError());
        if (stored)
        {
            ok(stored->cbCertEncoded == evidence->signer->cbCertEncoded &&
               !memcmp(stored->pbCertEncoded, evidence->signer->pbCertEncoded, stored->cbCertEncoded),
               "Message store returned a different primary signer.\n");
            CertFreeCertificateContext(stored);
        }
    }
    free_evidence(evidence);
    ok(can_unload() == S_OK, "Authentication evidence leaked a module reference.\n");
}

static void test_timestamp_evidence(wine_create_appx_deployment_reader_v4 *create,
                                    wine_free_appx_authentication_evidence *free_evidence)
{
    struct wine_appx_authentication_evidence *evidence = NULL;
    struct preflight preflight = {0};
    IAppxPackageReader *package = NULL;
    IAppxBundleReader *bundle = NULL;
    IStream *stream, *snapshot = NULL;
    BYTE *bytes;
    DWORD size;
    HRESULT hr;

    if (!create || !free_evidence) return;
    if (!(bytes = read_fixture(L"deployment-timestamp-fixture.appx", &size)))
    {
        win_skip("Supply deployment-timestamp-fixture.appx beside the test working directory.\n");
        return;
    }
    stream = SHCreateMemStream(bytes, size);
    free(bytes);
    ok(!!stream, "Could not create timestamp evidence stream.\n");
    if (!stream) return;
    hr = create(stream, observe_preflight, &preflight, &package, &bundle, &evidence, &snapshot);
    ok(hr == S_OK && package && !bundle && evidence && snapshot,
       "Timestamp evidence returned %#lx, %p, %p, %p, %p.\n", hr, package, bundle, evidence, snapshot);
    if (SUCCEEDED(hr) && evidence)
    {
        ok(evidence->signer && evidence->message_store, "Timestamp evidence omitted primary material.\n");
        ok(evidence->timestamp && evidence->timestamp_signer && evidence->timestamp_store,
           "Timestamp evidence omitted verified material %p, %p, %p.\n",
           evidence->timestamp, evidence->timestamp_signer, evidence->timestamp_store);
        if (evidence->timestamp)
            ok(evidence->timestamp->pTimeStamp &&
               (evidence->timestamp->pTimeStamp->ftTime.dwLowDateTime ||
                evidence->timestamp->pTimeStamp->ftTime.dwHighDateTime),
               "Timestamp evidence returned no authenticated time.\n");
    }
    if (snapshot) IStream_Release(snapshot);
    if (package) IAppxPackageReader_Release(package);
    if (evidence) free_evidence(evidence);
    IStream_Release(stream);
}

static void test_bundle_child_identity(wine_create_appx_deployment_reader_v3 *create)
{
    static const struct
    {
        const WCHAR *path;
        HRESULT expected;
        unsigned int expected_calls;
    }
    cases[] =
    {
        {L"identity-match-application.signed.msixbundle", S_OK, 1},
        {L"identity-match-resource.signed.msixbundle", S_OK, 1},
        {L"identity-match-extension.signed.msixbundle", S_OK, 1},
        {L"identity-mismatch-name.signed.msixbundle", APPX_E_INVALID_PACKAGING_LAYOUT, 1},
        {L"identity-mismatch-publisher.signed.msixbundle", APPX_E_INVALID_PACKAGING_LAYOUT, 1},
        {L"identity-mismatch-version.signed.msixbundle", APPX_E_INVALID_PACKAGING_LAYOUT, 1},
        {L"identity-mismatch-architecture.signed.msixbundle", APPX_E_INVALID_PACKAGING_LAYOUT, 1},
        {L"identity-mismatch-resourceid.signed.msixbundle", APPX_E_INVALID_PACKAGING_LAYOUT, 1},
        {L"identity-mismatch-type.signed.msixbundle", APPX_E_INVALID_MANIFEST, 0},
        {L"identity-wrong-blockmap-uri.signed.msixbundle", S_OK, 1},
    };
    IAppxPackageReader *package;
    IAppxBundleReader *bundle;
    PCCERT_CONTEXT signer;
    IStream *stream, *snapshot;
    unsigned int calls, i;
    BYTE *bytes;
    DWORD size;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        if (!(bytes = read_fixture(cases[i].path, &size)))
        {
            win_skip("Supply %s beside the test working directory.\n", wine_dbgstr_w(cases[i].path));
            continue;
        }
        stream = SHCreateMemStream(bytes, size);
        ok(!!stream, "Could not create a stream for %s.\n", wine_dbgstr_w(cases[i].path));
        free(bytes);
        if (!stream) continue;
        calls = 0;
        package = (void *)1;
        bundle = (void *)1;
        signer = (void *)1;
        snapshot = (void *)1;
        hr = create(stream, observe_bundle_preflight, &calls, &package, &bundle, &signer, &snapshot);
        ok(hr == cases[i].expected, "%s returned %#lx, expected %#lx.\n",
           wine_dbgstr_w(cases[i].path), hr, cases[i].expected);
        ok(calls == cases[i].expected_calls, "%s called preflight %u times, expected %u.\n",
           wine_dbgstr_w(cases[i].path), calls, cases[i].expected_calls);
        if (SUCCEEDED(hr))
        {
            ok(!package && !!bundle && !!signer && !!snapshot,
               "%s returned outputs %p, %p, %p, %p.\n", wine_dbgstr_w(cases[i].path),
               package, bundle, signer, snapshot);
            IAppxBundleReader_Release(bundle);
            CertFreeCertificateContext(signer);
            IStream_Release(snapshot);
        }
        else
            ok(!package && !bundle && !signer && !snapshot,
               "%s retained outputs %p, %p, %p, %p.\n", wine_dbgstr_w(cases[i].path),
               package, bundle, signer, snapshot);
        IStream_Release(stream);
    }
}

START_TEST(deployment)
{
    wine_create_appx_deployment_reader_v3 *create;
    wine_create_appx_deployment_reader_v4 *create_v4;
    wine_free_appx_authentication_evidence *free_evidence;
    wine_visit_appx_deployment_payloads *visit;
    HRESULT (WINAPI *can_unload)(void);
    HMODULE module;

    if (!(module = LoadLibraryW(L"appxpackaging.dll")))
    {
        win_skip("AppxPackaging is unavailable.\n");
        return;
    }
    create = (void *)GetProcAddress(module, "__wine_create_appx_deployment_reader_v3");
    create_v4 = (void *)GetProcAddress(module, "__wine_create_appx_deployment_reader_v4");
    free_evidence = (void *)GetProcAddress(module, "__wine_free_appx_authentication_evidence");
    visit = (void *)GetProcAddress(module, "__wine_visit_appx_deployment_payloads");
    can_unload = (void *)GetProcAddress(module, "DllCanUnloadNow");
    if (create && can_unload)
    {
        test_snapshot(create, visit, can_unload);
        test_deflated_payloads(create, visit);
        test_authentication_evidence(create_v4, free_evidence, can_unload);
        test_timestamp_evidence(create_v4, free_evidence);
        test_bundle_child_identity(create);
    }
    else win_skip("Private deployment reader v3 is unavailable.\n");
    FreeLibrary(module);
}
