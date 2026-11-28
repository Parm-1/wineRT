/* SPDX-License-Identifier: LGPL-2.1-or-later */

#define COBJMACROS
#include "initguid.h"
#include "appxpackaging.h"
#include "shlwapi.h"
#include "wine/test.h"

static const char example[] =
    "<?xml version='1.0' encoding='UTF-8'?>\r\n"
    "<b:Bundle xmlns:b='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='2.0'>"
    "<b:Packages>"
    "<b:Package Type='application' Version='2.5.0.0' Architecture='x64' FileName='native.msix'"
    " Offset='4294967297' Size='2114'>"
    "<b:Resources><b:Resource Language='en-us' Scale='180' DXFeatureLevel='dx11'/></b:Resources>"
    "</b:Package>"
    "<b:Package Version='2.5.0.1' ResourceId='split' FileName='second.msix' Offset='0' Size='2115'>"
    "<b:Resources><b:Resource Language='fr-fr'/></b:Resources>"
    "</b:Package></b:Packages>"
    "<b:Identity Name='Demo.App' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
    "</b:Bundle>";

static const char schema5_native[] =
    "<?xml version='1.0' encoding='UTF-8' standalone='no'?>"
    "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
    " xmlns:b4='http://schemas.microsoft.com/appx/2018/bundle'"
    " xmlns:b5='http://schemas.microsoft.com/appx/2019/bundle' IgnorableNamespaces='b4 b5'>"
    "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
    "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
    " FileName='application.msix' Offset='46' Size='51947'>"
    "<Resources><Resource Language='en-us'/></Resources>"
    "<b4:Dependencies><b4:TargetDeviceFamily Name='Windows.Desktop' MinVersion='10.0.17763.0'"
    " MaxVersionTested='10.0.26300.0'/></b4:Dependencies>"
    "</Package></Packages></Bundle>";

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

static IAppxBundleReader *create_fixture_reader(IAppxBundleFactory *factory, const WCHAR *path)
{
    IAppxBundleReader *reader = NULL;
    IStream *stream;
    BYTE *data;
    DWORD size;
    HRESULT hr;

    if (!(data = read_fixture(path, &size))) return NULL;
    stream = SHCreateMemStream(data, size);
    ok(!!stream, "Could not create %s input stream.\n", wine_dbgstr_w(path));
    if (stream)
    {
        hr = IAppxBundleFactory_CreateBundleReader(factory, stream, &reader);
        ok(hr == S_OK, "Could not read %s, hr %#lx.\n", wine_dbgstr_w(path), hr);
        IStream_Release(stream);
    }
    free(data);
    return reader;
}

static void test_signature_footprint(IAppxBundleFactory *factory)
{
    IAppxFile *file = (void *)0xdeadbeef;
    IAppxBundleReader *reader;
    IStream *stream;
    BYTE header[4];
    WCHAR *name = NULL;
    ULONG count;
    HRESULT hr;

    if (!(reader = create_fixture_reader(factory, L"signed-bundle.msixbundle")))
    {
        win_skip("Supply the owned signed-bundle.msixbundle beside the test working directory.\n");
        return;
    }
    hr = IAppxBundleReader_GetFootprintFile(reader, APPX_BUNDLE_FOOTPRINT_FILE_TYPE_SIGNATURE, &file);
    ok(hr == S_OK && !!file, "Signed signature footprint returned %#lx, %p.\n", hr, file);
    if (SUCCEEDED(hr))
    {
        hr = IAppxFile_GetName(file, &name);
        ok(hr == S_OK && !lstrcmpW(name, L"AppxSignature.p7x"), "Signature name %s, hr %#lx.\n",
           wine_dbgstr_w(name), hr);
        CoTaskMemFree(name);
        hr = IAppxFile_GetStream(file, &stream);
        ok(hr == S_OK, "Signature stream returned %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IStream_Read(stream, header, sizeof(header), &count);
            ok(hr == S_OK && count == sizeof(header) && !memcmp(header, "PKCX", sizeof(header)),
               "Signature framing returned %#lx and %lu bytes.\n", hr, count);
            IStream_Release(stream);
        }
        IAppxFile_Release(file);
    }
    IAppxBundleReader_Release(reader);

    if (!(reader = create_fixture_reader(factory, L"unsigned-bundle.msixbundle")))
    {
        win_skip("Supply the Windows-compared unsigned-bundle.msixbundle beside the test working directory.\n");
        return;
    }
    file = (void *)0xdeadbeef;
    hr = IAppxBundleReader_GetFootprintFile(reader, APPX_BUNDLE_FOOTPRINT_FILE_TYPE_SIGNATURE, &file);
    ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && file == (void *)0xdeadbeef,
       "Unsigned signature footprint returned %#lx, %p.\n", hr, file);
    IAppxBundleReader_Release(reader);
}

static void test_child_identity_public_reader(IAppxBundleFactory *factory)
{
    static const struct
    {
        const WCHAR *path;
        HRESULT expected;
    }
    cases[] =
    {
        {L"identity-match-application.msixbundle", S_OK},
        {L"identity-match-resource.msixbundle", APPX_E_INVALID_MANIFEST},
        {L"identity-match-resource.signed.msixbundle", S_OK},
        {L"identity-mismatch-name.msixbundle", S_OK},
        {L"identity-name-case.msixbundle", S_OK},
        {L"identity-mismatch-publisher.msixbundle", S_OK},
        {L"identity-mismatch-version.msixbundle", S_OK},
        {L"identity-mismatch-architecture.msixbundle", S_OK},
        {L"identity-mismatch-resourceid.msixbundle", S_OK},
        {L"identity-mismatch-type.msixbundle", APPX_E_INVALID_MANIFEST},
        {L"identity-mismatch-type.signed.msixbundle", APPX_E_INVALID_MANIFEST},
        {L"identity-wrong-blockmap-uri.signed.msixbundle", S_OK},
        {L"legacy-application-packages.appxbundle", S_OK},
        {L"legacy-application-for-resource.appxbundle", APPX_E_INVALID_MANIFEST},
        {L"legacy-resource-for-application.appxbundle", APPX_E_INVALID_MANIFEST},
    };
    IAppxBundleReader *reader;
    IStream *stream;
    unsigned int i;
    BYTE *data;
    DWORD size;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(cases); ++i)
    {
        if (!(data = read_fixture(cases[i].path, &size)))
        {
            win_skip("Supply %s beside the test working directory.\n", wine_dbgstr_w(cases[i].path));
            continue;
        }
        stream = SHCreateMemStream(data, size);
        ok(!!stream, "Could not create a stream for %s.\n", wine_dbgstr_w(cases[i].path));
        free(data);
        if (!stream) continue;
        reader = (void *)0xdeadbeef;
        hr = IAppxBundleFactory_CreateBundleReader(factory, stream, &reader);
        todo_wine_if(i == 1)
            ok(hr == cases[i].expected, "%s returned %#lx, expected %#lx.\n",
               wine_dbgstr_w(cases[i].path), hr, cases[i].expected);
        if (reader && reader != (void *)0xdeadbeef) IAppxBundleReader_Release(reader);
        IStream_Release(stream);
    }
}

static void test_metadata(IAppxBundleFactory *factory)
{
    IAppxBundleManifestPackageInfoEnumerator *packages, *other_packages;
    IAppxManifestQualifiedResourcesEnumerator *resources;
    IAppxManifestQualifiedResource *resource;
    IAppxBundleManifestPackageInfo *package;
    IAppxBundleManifestReader *reader = NULL;
    IAppxManifestPackageId *id;
    IStream *source, *stream;
    APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE type;
    APPX_PACKAGE_ARCHITECTURE architecture;
    DX_FEATURE_LEVEL level;
    const ULARGE_INTEGER size = {.QuadPart = sizeof(example) - 1};
    const UINT64 past_end = 0x8000000000000001ull;
    LARGE_INTEGER move;
    ULARGE_INTEGER position = {0};
    STATSTG stat;
    char bytes[sizeof(example)];
    WCHAR *str = NULL;
    UINT64 number;
    UINT32 scale;
    ULONG count;
    BOOL present;
    HRESULT hr;

    source = SHCreateMemStream((const BYTE *)example, sizeof(example) - 1);
    ok(!!source, "Could not create input stream.\n");
    if (!source) return;
    hr = IAppxBundleFactory_CreateBundleManifestReader(factory, source, &reader);
    ok(hr == S_OK, "Could not read manifest, hr %#lx.\n", hr);
    IStream_Release(source);
    if (FAILED(hr)) return;

    hr = IAppxBundleManifestReader_GetPackageId(reader, &id);
    ok(hr == S_OK, "GetPackageId returned %#lx.\n", hr);
    hr = IAppxManifestPackageId_GetPackageFullName(id, &str);
    ok(hr == S_OK && !lstrcmpW(str, L"Demo.App_2.5.0.0_neutral_~_nnmnn3jfk1vwm"),
       "Bundle full name %#lx, %s.\n", hr, wine_dbgstr_w(str));
    CoTaskMemFree(str);
    hr = IAppxManifestPackageId_GetPackageFamilyName(id, &str);
    ok(hr == S_OK && !lstrcmpW(str, L"Demo.App_nnmnn3jfk1vwm"), "Bundle family %#lx, %s.\n", hr, wine_dbgstr_w(str));
    CoTaskMemFree(str);
    IAppxManifestPackageId_Release(id);

    hr = IAppxBundleManifestReader_GetStream(reader, &stream);
    ok(hr == S_OK, "Could not get raw stream, hr %#lx.\n", hr);
    hr = IAppxBundleManifestReader_GetPackageInfoItems(reader, &packages);
    ok(hr == S_OK, "Could not get package list, hr %#lx.\n", hr);
    hr = IAppxBundleManifestReader_GetPackageInfoItems(reader, &other_packages);
    ok(hr == S_OK, "Could not get second package list, hr %#lx.\n", hr);
    IAppxBundleManifestReader_Release(reader);

    hr = IStream_Stat(stream, &stat, STATFLAG_NONAME);
    ok(hr == S_OK && stat.cbSize.QuadPart == size.QuadPart && stat.grfMode == STGM_READ,
       "Unexpected raw stream stat, hr %#lx, size %s, mode %#lx.\n", hr,
       wine_dbgstr_longlong(stat.cbSize.QuadPart), stat.grfMode);
    hr = IStream_Read(stream, bytes, sizeof(bytes), &count);
    ok(SUCCEEDED(hr) && count == sizeof(example) - 1 && !memcmp(bytes, example, count),
       "Raw manifest mismatch, hr %#lx, bytes %lu.\n", hr, count);
    hr = IStream_Write(stream, "!", 1, &count);
    ok(FAILED(hr), "Writing to read-only stream returned %#lx.\n", hr);
    move.QuadPart = (LONGLONG)past_end;
    hr = IStream_Seek(stream, move, STREAM_SEEK_SET, &position);
    ok(hr == S_OK && position.QuadPart == past_end, "Absolute seek returned %#lx at %s.\n",
       hr, wine_dbgstr_longlong(position.QuadPart));
    hr = IStream_Read(stream, bytes, 1, &count);
    ok(SUCCEEDED(hr) && !count, "Read past end returned %#lx, bytes %lu.\n", hr, count);
    move.QuadPart = -1;
    hr = IStream_Seek(stream, move, STREAM_SEEK_CUR, &position);
    ok(hr == S_OK && position.QuadPart == past_end - 1, "Relative seek returned %#lx at %s.\n",
       hr, wine_dbgstr_longlong(position.QuadPart));
    hr = IStream_Seek(stream, move, STREAM_SEEK_END, &position);
    ok(hr == S_OK && position.QuadPart == size.QuadPart - 1, "Seek from end returned %#lx at %s.\n",
       hr, wine_dbgstr_longlong(position.QuadPart));
    hr = IStream_Read(stream, bytes, 1, &count);
    ok(hr == S_OK && count == 1 && bytes[0] == '>', "Unexpected final byte, hr %#lx, bytes %lu.\n", hr, count);
    IStream_Release(stream);

    hr = IAppxBundleManifestPackageInfoEnumerator_GetCurrent(packages, &package);
    ok(hr == S_OK, "GetCurrent returned %#lx.\n", hr);
    hr = IAppxBundleManifestPackageInfo_GetPackageType(package, &type);
    ok(hr == S_OK && type == APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_APPLICATION, "Unexpected type %u, hr %#lx.\n", type, hr);
    hr = IAppxBundleManifestPackageInfo_GetFileName(package, &str);
    ok(hr == S_OK && !lstrcmpW(str, L"native.msix"), "Unexpected filename %s, hr %#lx.\n", wine_dbgstr_w(str), hr);
    CoTaskMemFree(str);
    hr = IAppxBundleManifestPackageInfo_GetOffset(package, &number);
    ok(hr == S_OK && number == 4294967297ull, "Unexpected offset %s, hr %#lx.\n", wine_dbgstr_longlong(number), hr);
    hr = IAppxBundleManifestPackageInfo_GetSize(package, &number);
    ok(hr == S_OK && number == 2114, "Unexpected size %s, hr %#lx.\n", wine_dbgstr_longlong(number), hr);
    hr = IAppxBundleManifestPackageInfo_GetPackageId(package, &id);
    ok(hr == S_OK, "GetPackageId returned %#lx.\n", hr);
    hr = IAppxManifestPackageId_GetArchitecture(id, &architecture);
    ok(hr == S_OK && architecture == APPX_PACKAGE_ARCHITECTURE_X64,
       "Unexpected architecture %u, hr %#lx.\n", architecture, hr);
    hr = IAppxManifestPackageId_GetVersion(id, &number);
    ok(hr == S_OK && number == 0x0002000500000000ull, "Unexpected version %s, hr %#lx.\n", wine_dbgstr_longlong(number), hr);
    IAppxManifestPackageId_Release(id);

    hr = IAppxBundleManifestPackageInfo_GetResources(package, &resources);
    ok(hr == S_OK, "GetResources returned %#lx.\n", hr);
    IAppxBundleManifestPackageInfo_Release(package);
    hr = IAppxManifestQualifiedResourcesEnumerator_GetCurrent(resources, &resource);
    ok(hr == S_OK, "Resource GetCurrent returned %#lx.\n", hr);
    IAppxManifestQualifiedResourcesEnumerator_Release(resources);
    hr = IAppxManifestQualifiedResource_GetLanguage(resource, &str);
    ok(hr == S_OK && !lstrcmpW(str, L"en-us"), "Unexpected language %s, hr %#lx.\n", wine_dbgstr_w(str), hr);
    CoTaskMemFree(str);
    hr = IAppxManifestQualifiedResource_GetScale(resource, &scale);
    ok(hr == S_OK && scale == 180, "Unexpected scale %u, hr %#lx.\n", scale, hr);
    hr = IAppxManifestQualifiedResource_GetDXFeatureLevel(resource, &level);
    ok(hr == S_OK && level == DX_FEATURE_LEVEL_11, "Unexpected feature %u, hr %#lx.\n", level, hr);
    IAppxManifestQualifiedResource_Release(resource);

    hr = IAppxBundleManifestPackageInfoEnumerator_MoveNext(packages, &present);
    ok(hr == S_OK && present, "Missing second row, hr %#lx.\n", hr);
    hr = IAppxBundleManifestPackageInfoEnumerator_GetCurrent(packages, &package);
    ok(hr == S_OK, "GetCurrent returned %#lx.\n", hr);
    hr = IAppxBundleManifestPackageInfo_GetPackageType(package, &type);
    ok(hr == S_OK && type == APPX_BUNDLE_PAYLOAD_PACKAGE_TYPE_RESOURCE, "Unexpected type %u, hr %#lx.\n", type, hr);
    hr = IAppxBundleManifestPackageInfo_GetOffset(package, &number);
    ok(hr == S_OK && !number, "Unexpected declared offset %s, hr %#lx.\n", wine_dbgstr_longlong(number), hr);
    hr = IAppxBundleManifestPackageInfo_GetPackageId(package, &id);
    ok(hr == S_OK, "GetPackageId returned %#lx.\n", hr);
    IAppxBundleManifestPackageInfo_Release(package);
    hr = IAppxManifestPackageId_GetArchitecture(id, &architecture);
    ok(hr == S_OK && architecture == APPX_PACKAGE_ARCHITECTURE_NEUTRAL,
       "Unexpected default architecture %u, hr %#lx.\n", architecture, hr);
    hr = IAppxManifestPackageId_GetResourceId(id, &str);
    ok(hr == S_OK && !lstrcmpW(str, L"split"), "Unexpected resource ID %s, hr %#lx.\n", wine_dbgstr_w(str), hr);
    CoTaskMemFree(str);
    IAppxManifestPackageId_Release(id);
    hr = IAppxBundleManifestPackageInfoEnumerator_MoveNext(packages, &present);
    ok(hr == S_OK && !present, "Expected end of rows, hr %#lx.\n", hr);
    hr = IAppxBundleManifestPackageInfoEnumerator_GetCurrent(packages, &package);
    ok(hr == E_BOUNDS && !package, "GetCurrent at end returned %#lx, %p.\n", hr, package);
    hr = IAppxBundleManifestPackageInfoEnumerator_MoveNext(packages, &present);
    ok(hr == E_BOUNDS, "MoveNext past end returned %#lx.\n", hr);
    IAppxBundleManifestPackageInfoEnumerator_Release(packages);

    hr = IAppxBundleManifestPackageInfoEnumerator_GetCurrent(other_packages, &package);
    ok(hr == S_OK, "Second enumerator did not retain first row, hr %#lx.\n", hr);
    hr = IAppxBundleManifestPackageInfo_GetOffset(package, &number);
    ok(hr == S_OK && number == 4294967297ull, "Second enumerator offset %s, hr %#lx.\n", wine_dbgstr_longlong(number), hr);
    IAppxBundleManifestPackageInfo_Release(package);
    IAppxBundleManifestPackageInfoEnumerator_Release(other_packages);
}

static void check_manifest_result(IAppxBundleFactory *factory, const char *xml, const char *label, BOOL accepted)
{
    IAppxBundleManifestReader *reader = NULL;
    IStream *source;
    HRESULT hr;

    source = SHCreateMemStream((const BYTE *)xml, strlen(xml));
    ok(!!source, "Could not create %s input stream.\n", label);
    if (!source) return;
    hr = IAppxBundleFactory_CreateBundleManifestReader(factory, source, &reader);
    ok(accepted ? hr == S_OK && !!reader : FAILED(hr) && !reader,
       "%s returned %#lx, %p, expected %s.\n", label, hr, reader, accepted ? "success" : "failure");
    if (reader) IAppxBundleManifestReader_Release(reader);
    IStream_Release(source);
}

static void test_schema5_manifest(IAppxBundleFactory *factory)
{
    static const char alias[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
        " xmlns:future='http://schemas.microsoft.com/appx/2018/bundle' IgnorableNamespaces='future'>"
        "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='application.msix' Offset='46' Size='51947'>"
        "<future:Dependencies><future:TargetDeviceFamily Name='Windows.Desktop'"
        " MinVersion='10.0.17763.0' MaxVersionTested='10.0.26300.0'/></future:Dependencies>"
        "<Resources><Resource Language='en-us'/></Resources>"
        "</Package></Packages></Bundle>";
    static const char wrong_uri[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
        " xmlns:b4='urn:wrong' IgnorableNamespaces='b4'>"
        "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='application.msix' Offset='46' Size='51947'>"
        "<Resources><Resource Language='en-us'/></Resources>"
        "<b4:Dependencies><b4:TargetDeviceFamily Name='Windows.Desktop' MinVersion='10.0.17763.0'"
        " MaxVersionTested='10.0.26300.0'/></b4:Dependencies>"
        "</Package></Packages></Bundle>";
    static const char missing_minimum[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
        " xmlns:b4='http://schemas.microsoft.com/appx/2018/bundle' IgnorableNamespaces='b4'>"
        "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='application.msix' Offset='46' Size='51947'>"
        "<Resources><Resource Language='en-us'/></Resources>"
        "<b4:Dependencies><b4:TargetDeviceFamily Name='Windows.Desktop'"
        " MaxVersionTested='10.0.26300.0'/></b4:Dependencies>"
        "</Package></Packages></Bundle>";
    static const char duplicate_dependencies[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
        " xmlns:b4='http://schemas.microsoft.com/appx/2018/bundle' IgnorableNamespaces='b4'>"
        "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='application.msix' Offset='46' Size='51947'>"
        "<Resources><Resource Language='en-us'/></Resources>"
        "<b4:Dependencies><b4:TargetDeviceFamily Name='Windows.Desktop' MinVersion='10.0.17763.0'"
        " MaxVersionTested='10.0.26300.0'/></b4:Dependencies>"
        "<b4:Dependencies><b4:TargetDeviceFamily Name='Windows.Universal' MinVersion='10.0.0.0'"
        " MaxVersionTested='10.0.26300.0'/></b4:Dependencies>"
        "</Package></Packages></Bundle>";
    static const char leading_zero_version[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
        " xmlns:b4='http://schemas.microsoft.com/appx/2018/bundle' IgnorableNamespaces='b4'>"
        "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='application.msix' Offset='46' Size='51947'>"
        "<Resources><Resource Language='en-us'/></Resources>"
        "<b4:Dependencies><b4:TargetDeviceFamily Name='Windows.Desktop' MinVersion='01.0.17763.0'"
        " MaxVersionTested='10.0.26300.0'/></b4:Dependencies>"
        "</Package></Packages></Bundle>";
    static const char spaced_ignorable[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
        " xmlns:b4='http://schemas.microsoft.com/appx/2018/bundle' IgnorableNamespaces=' b4'>"
        "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='application.msix' Offset='46' Size='51947'>"
        "<Resources><Resource Language='en-us'/></Resources>"
        "</Package></Packages></Bundle>";
    static const char rows_prefix[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='5.0'"
        " xmlns:b4='http://schemas.microsoft.com/appx/2018/bundle' IgnorableNamespaces='b4'>"
        "<Identity Name='Demo.ValidApp' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='application.msix' Offset='46' Size='51947'>"
        "<Resources><Resource Language='en-us'/></Resources><b4:Dependencies>";
    static const char row[] =
        "<b4:TargetDeviceFamily Name='Windows.Desktop' MinVersion='10.0.17763.0'"
        " MaxVersionTested='10.0.26300.0'/>";
    static const char rows_suffix[] = "</b4:Dependencies></Package></Packages></Bundle>";
    IAppxBundleManifestPackageInfoEnumerator *packages;
    IAppxBundleManifestPackageInfo *package;
    IAppxBundleManifestReader *reader = NULL;
    IAppxManifestPackageId *id;
    IStream *source;
    UINT64 number;
    WCHAR *str = NULL;
    char buffer[sizeof(rows_prefix) + 129 * (sizeof(row) - 1) + sizeof(rows_suffix)];
    char *end;
    unsigned int i;
    HRESULT hr;

    source = SHCreateMemStream((const BYTE *)schema5_native, sizeof(schema5_native) - 1);
    ok(!!source, "Could not create schema-5 input stream.\n");
    if (!source) return;
    hr = IAppxBundleFactory_CreateBundleManifestReader(factory, source, &reader);
    ok(hr == S_OK && !!reader, "Exact schema-5 manifest returned %#lx, %p.\n", hr, reader);
    IStream_Release(source);
    if (reader)
    {
        hr = IAppxBundleManifestReader_GetPackageInfoItems(reader, &packages);
        ok(hr == S_OK, "Schema-5 package list returned %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IAppxBundleManifestPackageInfoEnumerator_GetCurrent(packages, &package);
            ok(hr == S_OK, "Schema-5 package row returned %#lx.\n", hr);
            if (SUCCEEDED(hr))
            {
                hr = IAppxBundleManifestPackageInfo_GetFileName(package, &str);
                ok(hr == S_OK && !lstrcmpW(str, L"application.msix"),
                   "Schema-5 filename %s, hr %#lx.\n", wine_dbgstr_w(str), hr);
                CoTaskMemFree(str);
                str = NULL;
                hr = IAppxBundleManifestPackageInfo_GetOffset(package, &number);
                ok(hr == S_OK && number == 46, "Schema-5 offset %s, hr %#lx.\n",
                   wine_dbgstr_longlong(number), hr);
                hr = IAppxBundleManifestPackageInfo_GetSize(package, &number);
                ok(hr == S_OK && number == 51947, "Schema-5 size %s, hr %#lx.\n",
                   wine_dbgstr_longlong(number), hr);
                hr = IAppxBundleManifestPackageInfo_GetPackageId(package, &id);
                ok(hr == S_OK, "Schema-5 package ID returned %#lx.\n", hr);
                if (SUCCEEDED(hr))
                {
                    hr = IAppxManifestPackageId_GetName(id, &str);
                    ok(hr == S_OK && !lstrcmpW(str, L"Demo.ValidApp"),
                       "Schema-5 name %s, hr %#lx.\n", wine_dbgstr_w(str), hr);
                    CoTaskMemFree(str);
                    str = NULL;
                    hr = IAppxManifestPackageId_GetVersion(id, &number);
                    ok(hr == S_OK && number == 0x0002000500000000ull,
                       "Schema-5 version %s, hr %#lx.\n", wine_dbgstr_longlong(number), hr);
                    IAppxManifestPackageId_Release(id);
                }
                IAppxBundleManifestPackageInfo_Release(package);
            }
            IAppxBundleManifestPackageInfoEnumerator_Release(packages);
        }
        IAppxBundleManifestReader_Release(reader);
    }

    check_manifest_result(factory, alias, "schema-5 renamed alias", TRUE);
    check_manifest_result(factory, wrong_uri, "schema-5 wrong dependency URI", FALSE);
    check_manifest_result(factory, missing_minimum, "schema-5 missing MinVersion", FALSE);
    check_manifest_result(factory, duplicate_dependencies, "schema-5 duplicate Dependencies", FALSE);
    check_manifest_result(factory, leading_zero_version, "schema-5 leading-zero MinVersion", FALSE);
    check_manifest_result(factory, spaced_ignorable, "schema-5 spaced IgnorableNamespaces", FALSE);
    end = buffer + sprintf(buffer, "%s", rows_prefix);
    for (i = 0; i < 129; ++i)
    {
        memcpy(end, row, sizeof(row) - 1);
        end += sizeof(row) - 1;
    }
    sprintf(end, "%s", rows_suffix);
    check_manifest_result(factory, buffer, "schema-5 129 TargetDeviceFamily rows", FALSE);
}

static void check_invalid_manifest(IAppxBundleFactory *factory, const char *xml, const char *label, BOOL malformed)
{
    IAppxBundleManifestReader *reader = NULL;
    IStream *source;
    HRESULT hr;

    source = SHCreateMemStream((const BYTE *)xml, strlen(xml));
    ok(!!source, "Could not create %s input stream.\n", label);
    if (!source) return;
    hr = IAppxBundleFactory_CreateBundleManifestReader(factory, source, &reader);
    ok((malformed ? hr == APPX_E_INVALID_MANIFEST : FAILED(hr)) && !reader,
       "%s returned %#lx, %p.\n", label, hr, reader);
    if (reader) IAppxBundleManifestReader_Release(reader);
    IStream_Release(source);
}

static void test_invalid_manifests(IAppxBundleFactory *factory)
{
    static const char malformed[] = "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='2.0'><";
    static const char prefix[] =
        "<Bundle xmlns='http://schemas.microsoft.com/appx/2013/bundle' SchemaVersion='2.0'>"
        "<Identity Name='Demo.App' Publisher='CN=Expected-Signer' Version='2.5.0.0'/>"
        "<Packages><Package Type='application' Version='2.5.0.0' Architecture='x64'"
        " FileName='app.msix' Offset='44' Size='2114'>";
    static const char suffix[] = "</Package></Packages></Bundle>";
    static const struct
    {
        const char *resources;
        const char *label;
    }
    invalid[] =
    {
        {"", "missing Resources"},
        {"<Resources/>", "self-closing Resources"},
        {"<Resources></Resources>", "empty Resources"},
        {"<Resources><Resource Scale='200'/></Resources>", "unsupported base Scale 200"},
        {"<Resources><Resource Scale='0180'/></Resources>", "nonliteral base Scale 0180"},
    };
    static const char resource[] = "<Resource Language='en-us'/>";
    char buffer[sizeof(prefix) + sizeof(suffix) + 201 * sizeof(resource) + 32];
    char *end;
    unsigned int i;

    check_invalid_manifest(factory, malformed, "malformed XML", TRUE);
    for (i = 0; i < ARRAY_SIZE(invalid); ++i)
    {
        sprintf(buffer, "%s%s%s", prefix, invalid[i].resources, suffix);
        check_invalid_manifest(factory, buffer, invalid[i].label, FALSE);
    }

    end = buffer + sprintf(buffer, "%s<Resources>", prefix);
    for (i = 0; i < 201; ++i)
    {
        memcpy(end, resource, sizeof(resource) - 1);
        end += sizeof(resource) - 1;
    }
    sprintf(end, "</Resources>%s", suffix);
    check_invalid_manifest(factory, buffer, "201 Resource rows", FALSE);
}

START_TEST(bundle)
{
    IAppxBundleFactory *factory = NULL;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "Could not initialize COM, hr %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = CoCreateInstance(&CLSID_AppxBundleFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IAppxBundleFactory,
                          (void **)&factory);
    if (hr == REGDB_E_CLASSNOTREG)
        win_skip("AppxBundleFactory is not available.\n");
    else
        ok(hr == S_OK, "Could not create AppxBundleFactory, hr %#lx.\n", hr);
    if (factory)
    {
        test_metadata(factory);
        test_schema5_manifest(factory);
        test_invalid_manifests(factory);
        test_signature_footprint(factory);
        test_child_identity_public_reader(factory);
        IAppxBundleFactory_Release(factory);
    }
    CoUninitialize();
}
