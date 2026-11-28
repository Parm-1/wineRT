/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "wine/appxpackaging.h"
#include "wine/test.h"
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

static void test_snapshot(wine_create_appx_deployment_reader_v3 *create, HRESULT (WINAPI *can_unload)(void))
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
        {L"identity-mismatch-type.signed.msixbundle", APPX_E_INVALID_PACKAGING_LAYOUT, 1},
        {L"identity-wrong-blockmap-uri.signed.msixbundle", APPX_E_INVALID_BLOCKMAP, 0},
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
    HRESULT (WINAPI *can_unload)(void);
    HMODULE module;

    if (!(module = LoadLibraryW(L"appxpackaging.dll")))
    {
        win_skip("AppxPackaging is unavailable.\n");
        return;
    }
    create = (void *)GetProcAddress(module, "__wine_create_appx_deployment_reader_v3");
    can_unload = (void *)GetProcAddress(module, "DllCanUnloadNow");
    if (create && can_unload)
    {
        test_snapshot(create, can_unload);
        test_bundle_child_identity(create);
    }
    else win_skip("Private deployment reader v3 is unavailable.\n");
    FreeLibrary(module);
}
