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
#define COBJMACROS
#include <stdarg.h>
#include "initguid.h"
#include "roapi.h"
#include "weakreference.h"
#include "winbase.h"
#include "winstring.h"
#include "wine/debug.h"
#include "wine/test.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"

static void test_IUriRuntimeClassFactory(void)
{
    static const WCHAR *class_name = L"Windows.Foundation.Uri";
    IAgileObject *agile_object = NULL, *tmp_agile_object = NULL;
    IInspectable *inspectable = NULL, *tmp_inspectable = NULL;
    IWwwFormUrlDecoderRuntimeClassFactory *decoder_factory;
    IUriRuntimeClassFactory *uri_factory = NULL;
    IActivationFactory *factory = NULL;
    IUriRuntimeClass *uri_class = NULL;
    HSTRING str, uri;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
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
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&agile_object);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IActivationFactory_QueryInterface(factory, &IID_IWwwFormUrlDecoderRuntimeClassFactory,
            (void **)&decoder_factory);
    ok(hr == E_NOINTERFACE, "Unexpected decoder factory, hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IWwwFormUrlDecoderRuntimeClassFactory_Release(decoder_factory);

    hr = IActivationFactory_QueryInterface(factory, &IID_IUriRuntimeClassFactory, (void **)&uri_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IUriRuntimeClassFactory_QueryInterface(uri_factory, &IID_IInspectable, (void **)&tmp_inspectable);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(tmp_inspectable == inspectable, "QueryInterface IID_IInspectable returned %p, expected %p.\n",
       tmp_inspectable, inspectable);
    IInspectable_Release(tmp_inspectable);
    IInspectable_Release(inspectable);

    hr = IUriRuntimeClassFactory_QueryInterface(uri_factory, &IID_IAgileObject, (void **)&tmp_agile_object);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    ok(tmp_agile_object == agile_object, "QueryInterface IID_IAgileObject returned %p, expected %p.\n",
       tmp_agile_object, agile_object);
    IAgileObject_Release(tmp_agile_object);
    IAgileObject_Release(agile_object);

    /* Test IUriRuntimeClassFactory_CreateUri() */
    hr = WindowsCreateString(L"https://www.winehq.org", wcslen(L"https://www.winehq.org"), &uri);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = IUriRuntimeClassFactory_CreateUri(uri_factory, NULL, &uri_class);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);

    hr = IUriRuntimeClassFactory_CreateUri(uri_factory, uri, &uri_class);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IUriRuntimeClass_get_Suspicious(uri_class, NULL);
    ok(hr == E_POINTER, "Got unexpected hr %#lx.\n", hr);
    IUriRuntimeClass_Release(uri_class);

    WindowsDeleteString(uri);

    IUriRuntimeClassFactory_Release(uri_factory);
    IActivationFactory_Release(factory);
    RoUninitialize();
}

static void test_IUriRuntimeClass(void)
{
    static const struct
    {
        const WCHAR *src;
        const WCHAR *RawUri;
        const WCHAR *AbsoluteUri;
        const WCHAR *DisplayUri;
        const WCHAR *Domain;
        const WCHAR *Extension;
        const WCHAR *Fragment;
        const WCHAR *Host;
        const WCHAR *Password;
        const WCHAR *Path;
        const WCHAR *Query;
        const WCHAR *SchemeName;
        const WCHAR *UserName;
        INT32 Port;
        BOOL invalid;
    }
    tests[] =
    {
        /* Invalid URIs */
        {L"://example.com", .invalid = TRUE},
        {L"//", .invalid = TRUE},
        {L"//a", .invalid = TRUE},
        {L"a", .invalid = TRUE},
        {L"///a", .invalid = TRUE},
        {L"http://www.host.com:port", .invalid = TRUE},
        {L"http://example.com:+80/", .invalid = TRUE},
        {L"http://example.com:-80/", .invalid = TRUE},
        {L"http_s://example.com", .invalid = TRUE},
        {L"/a/b/c/./../../g", .invalid = TRUE},
        {L"mid/content=5/../6", .invalid = TRUE},
        {L"#frag", .invalid = TRUE},
        {L"http://example.com/a%2z", .invalid = TRUE},
        {L"http://example.com/a%z", .invalid = TRUE},
        {L"http://u:p?a@", .invalid = TRUE},
        {L"http://[1]/", .invalid = TRUE},
        {L"http://[fe80::1ff:fe23:4567:890a%eth0]/", .invalid = TRUE},
        {L"http://[fe80::1ff:fe23:4567:890a%25eth0]/", .invalid = TRUE},
        /* Valid URIs */
        /* URI syntax tests */
        {L"http:", L"http:", NULL, L"http:", NULL, NULL, NULL, NULL, NULL, NULL, NULL, L"http", NULL, 80},
        {L"http:/", L"http:/", NULL, L"http:/", NULL, NULL, NULL, NULL, NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://u:p@", L"http://u:p@", L"http://u:p@/", L"http:///", NULL, NULL, NULL, NULL, L"p", L"/", NULL, L"http", L"u", 80},
        {L"http://u:p;a@", L"http://u:p;a@", L"http://u:p;a@/", L"http:///", NULL, NULL, NULL, NULL, L"p;a", L"/", NULL, L"http", L"u", 80},
        {L"http://u;a:p@", L"http://u;a:p@", L"http://u;a:p@/", L"http:///", NULL, NULL, NULL, NULL, L"p", L"/", NULL, L"http", L"u;a", 80},
        {L"http://u:p:a@", L"http://u:p:a@", L"http://u:p:a@/", L"http:///", NULL, NULL, NULL, NULL, L"p:a", L"/", NULL, L"http", L"u", 80},
        {L"http://example.com", L"http://example.com", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://example.com/", L"http://example.com/", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://example.com:/", L"http://example.com:/", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"dummy://example.com:/", L"dummy://example.com:/", L"dummy://example.com:/", L"dummy://example.com:/", L"example.com:", NULL, NULL, L"example.com:", NULL, L"/", NULL, L"dummy", NULL, -1},
        {L"http://example.com:80/", L"http://example.com:80/", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"https://example.com:443/", L"https://example.com:443/", L"https://example.com/", L"https://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"https", NULL, 443},
        {L"http://example.com/data", L"http://example.com/data", L"http://example.com/data", L"http://example.com/data", L"example.com", NULL, NULL, L"example.com", NULL, L"/data", NULL, L"http", NULL, 80},
        {L"http://example.com/data/", L"http://example.com/data/", L"http://example.com/data/", L"http://example.com/data/", L"example.com", NULL, NULL, L"example.com", NULL, L"/data/", NULL, L"http", NULL, 80},
        {L"http://u:p@example.com/", L"http://u:p@example.com/", L"http://u:p@example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", L"p", L"/", NULL, L"http", L"u", 80},
        {L"http://u@example.com/", L"http://u@example.com/", L"http://u@example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", L"u", 80},
        {L"http://user:@example.com", L"http://user:@example.com", L"http://user:@example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", L"user", 80},
        {L"http://:pass@example.com", L"http://:pass@example.com", L"http://:pass@example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", L"pass", L"/", NULL, L"http", NULL, 80},
        {L"http://:@example.com", L"http://:@example.com", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"1http://example.com", L"1http://example.com", L"1http://example.com/", L"1http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"1http", NULL, -1},
        {L"ahttp://example.com", L"ahttp://example.com", L"ahttp://example.com/", L"ahttp://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"ahttp", NULL, -1},
        {L"http://example.com?q=a?b", L"http://example.com?q=a?b", L"http://example.com/?q=a?b", L"http://example.com/?q=a?b", L"example.com", NULL, NULL, L"example.com", NULL, L"/", L"?q=a?b", L"http", NULL, 80},
        {L"http://example.com?q=a b", L"http://example.com?q=a b", L"http://example.com/?q=a b", L"http://example.com/?q=a b", L"example.com", NULL, NULL, L"example.com", NULL, L"/", L"?q=a b", L"http", NULL, 80},
        {L"http://example.com#a b", L"http://example.com#a b", L"http://example.com/#a b", L"http://example.com/#a b", L"example.com", NULL, L"#a b", L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://a/b/c?d#e", L"http://a/b/c?d#e", L"http://a/b/c?d#e", L"http://a/b/c?d#e", NULL, NULL, L"#e", L"a", NULL, L"/b/c", L"?d", L"http", NULL, 80},
        {L"mailto:John.Doe@example.com", L"mailto:John.Doe@example.com", L"mailto:John.Doe@example.com", L"mailto:John.Doe@example.com", NULL, L".com", NULL, NULL, NULL, L"John.Doe@example.com", NULL, L"mailto", NULL, -1},
        {L"news:comp.infosystems.www.servers.unix", L"news:comp.infosystems.www.servers.unix", L"news:comp.infosystems.www.servers.unix", L"news:comp.infosystems.www.servers.unix", NULL, L".unix", NULL, NULL, NULL, L"comp.infosystems.www.servers.unix", NULL, L"news", NULL, -1},
        {L"tel:+1-816-555-1212", L"tel:+1-816-555-1212", L"tel:+1-816-555-1212", L"tel:+1-816-555-1212", NULL, NULL, NULL, NULL, NULL, L"+1-816-555-1212", NULL, L"tel", NULL, -1},
        {L"telnet://192.0.2.16:80/", L"telnet://192.0.2.16:80/", L"telnet://192.0.2.16:80/", L"telnet://192.0.2.16:80/", NULL, NULL, NULL, L"192.0.2.16", NULL, L"/", NULL, L"telnet", NULL, 80},
        {L"urn:oasis:names:specification:docbook:dtd:xml:4.1.2", L"urn:oasis:names:specification:docbook:dtd:xml:4.1.2", L"urn:oasis:names:specification:docbook:dtd:xml:4.1.2", L"urn:oasis:names:specification:docbook:dtd:xml:4.1.2", NULL, L".2", NULL, NULL, NULL, L"oasis:names:specification:docbook:dtd:xml:4.1.2", NULL, L"urn", NULL, -1},
        {L"urn:ietf:rfc:2648", L"urn:ietf:rfc:2648", L"urn:ietf:rfc:2648", L"urn:ietf:rfc:2648", NULL, NULL, NULL, NULL, NULL, L"ietf:rfc:2648", NULL, L"urn", NULL, -1},
        /* IPv4 hosts */
        {L"http://1/", L"http://1/", L"http://0.0.0.1/", L"http://0.0.0.1/", NULL, NULL, NULL, L"0.0.0.1", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://1.2/", L"http://1.2/", L"http://1.0.0.2/", L"http://1.0.0.2/", NULL, NULL, NULL, L"1.0.0.2", NULL, L"/", NULL, L"http", NULL, 80},
        {L"dummy://1.2/", L"dummy://1.2/", L"dummy://1.2/", L"dummy://1.2/", NULL, NULL, NULL, L"1.2", NULL, L"/", NULL, L"dummy", NULL, -1},
        {L"http://1.2.3/", L"http://1.2.3/", L"http://1.2.0.3/", L"http://1.2.0.3/", NULL, NULL, NULL, L"1.2.0.3", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://1.2.3.4/", L"http://1.2.3.4/", L"http://1.2.3.4/", L"http://1.2.3.4/", NULL, NULL, NULL, L"1.2.3.4", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://4294967296/", L"http://4294967296/", L"http://4294967296/", L"http://4294967296/", NULL, NULL, NULL, L"4294967296", NULL, L"/", NULL, L"http", NULL, 80},
        /* IPv6 hosts */
        {L"http://[::1]/", L"http://[::1]/", L"http://[::1]/", L"http://[::1]/", NULL, NULL, NULL, L"::1", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://[::1]:8080/", L"http://[::1]:8080/", L"http://[::1]:8080/", L"http://[::1]:8080/", NULL, NULL, NULL, L"::1", NULL, L"/", NULL, L"http", NULL, 8080},
        {L"http://[::ffff:127.0.0.1]/", L"http://[::ffff:127.0.0.1]/", L"http://[::ffff:127.0.0.1]/", L"http://[::ffff:127.0.0.1]/", NULL, NULL, NULL, L"::ffff:127.0.0.1", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://[2001:db8::7]/", L"http://[2001:db8::7]/", L"http://[2001:db8::7]/", L"http://[2001:db8::7]/", NULL, NULL, NULL, L"2001:db8::7", NULL, L"/", NULL, L"http", NULL, 80},
        /* Domain. Domain is the registrable domain name, which is the effective top-level domain plus one */
        {L"http://www.example.com", L"http://www.example.com", L"http://www.example.com/", L"http://www.example.com/", L"example.com", NULL, NULL, L"www.example.com", NULL, L"/", NULL, L"http", NULL, 80},
        /* Default ports */
        {L"ftp://", L"ftp://", L"ftp:///", L"ftp:///", NULL, NULL, NULL, NULL, NULL, L"/", NULL, L"ftp", NULL, 21},
        {L"telnet://", L"telnet://", L"telnet:///", L"telnet:///", NULL, NULL, NULL, NULL, NULL, L"/", NULL, L"telnet", NULL, 23},
        {L"http://", L"http://", L"http:///", L"http:///", NULL, NULL, NULL, NULL, NULL, L"/", NULL, L"http", NULL, 80},
        {L"https://", L"https://", L"https:///", L"https:///", NULL, NULL, NULL, NULL, NULL, L"/", NULL, L"https", NULL, 443},
        {L"https://example.com:0", L"https://example.com:0", L"https://example.com:0/", L"https://example.com:0/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"https", NULL, 0},
        {L"dummy://example.com:0", L"dummy://example.com:0", L"dummy://example.com:0/", L"dummy://example.com:0/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"dummy", NULL, 0},
        /* Extension */
        {L"http://example.com/.txt", L"http://example.com/.txt", L"http://example.com/.txt", L"http://example.com/.txt", L"example.com", L".txt", NULL, L"example.com", NULL, L"/.txt", NULL, L"http", NULL, 80},
        {L"http://example.com/1.txt", L"http://example.com/1.txt", L"http://example.com/1.txt", L"http://example.com/1.txt", L"example.com", L".txt", NULL, L"example.com", NULL, L"/1.txt", NULL, L"http", NULL, 80},
        {L"http://example.com/1..txt", L"http://example.com/1..txt", L"http://example.com/1..txt", L"http://example.com/1..txt", L"example.com", L".txt", NULL, L"example.com", NULL, L"/1..txt", NULL, L"http", NULL, 80},
        {L"http://example.com/1.2.txt", L"http://example.com/1.2.txt", L"http://example.com/1.2.txt", L"http://example.com/1.2.txt", L"example.com", L".txt", NULL, L"example.com", NULL, L"/1.2.txt", NULL, L"http", NULL, 80},
        /* Backslash normalization */
        {L"dummy://a\\b//c\\d?e\\f#g\\h", L"dummy://a\\b//c\\d?e\\f#g\\h", L"dummy://a\\b//c\\d?e\\f#g\\h", L"dummy://a\\b//c\\d?e\\f#g\\h", NULL, NULL, L"#g\\h", L"a\\b", NULL, L"//c\\d", L"?e\\f", L"dummy", NULL, -1},
        {L"http://a\\b//c\\d?e\\f#g\\h", L"http://a\\b//c\\d?e\\f#g\\h", L"http://a/b//c/d?e\\f#g\\h", L"http://a/b//c/d?e\\f#g\\h", NULL, NULL, L"#g\\h", L"a", NULL, L"/b//c/d", L"?e\\f", L"http", NULL, 80},
        {L"file://\\sample\\sample.bundle", L"file://\\sample\\sample.bundle", L"file:///sample/sample.bundle", L"file:///sample/sample.bundle", NULL, L".bundle", NULL, NULL, NULL, L"/sample/sample.bundle", NULL, L"file", NULL, -1},
        /* Dot segments removal */
        {L"http://example.com/.", L"http://example.com/.", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://example.com/..", L"http://example.com/..", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://example.com/...", L"http://example.com/...", L"http://example.com/...", L"http://example.com/...", L"example.com", L".", NULL, L"example.com", NULL, L"/...", NULL, L"http", NULL, 80},
        {L"http://example.com/a/.", L"http://example.com/a/.", L"http://example.com/a/", L"http://example.com/a/", L"example.com", NULL, NULL, L"example.com", NULL, L"/a/", NULL, L"http", NULL, 80},
        {L"http://example.com/a/..", L"http://example.com/a/..", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://example.com/a/b/../../c", L"http://example.com/a/b/../../c", L"http://example.com/c", L"http://example.com/c", L"example.com", NULL, NULL, L"example.com", NULL, L"/c", NULL, L"http", NULL, 80},
        {L"http://example.com/a/b/.././c", L"http://example.com/a/b/.././c", L"http://example.com/a/c", L"http://example.com/a/c", L"example.com", NULL, NULL, L"example.com", NULL, L"/a/c", NULL, L"http", NULL, 80},
        {L"http://example.com/a/b/..", L"http://example.com/a/b/..", L"http://example.com/a/", L"http://example.com/a/", L"example.com", NULL, NULL, L"example.com", NULL, L"/a/", NULL, L"http", NULL, 80},
        {L"http://example.com/a/b/.", L"http://example.com/a/b/.", L"http://example.com/a/b/", L"http://example.com/a/b/", L"example.com", NULL, NULL, L"example.com", NULL, L"/a/b/", NULL, L"http", NULL, 80},
        /* Implicit file scheme */
        {L"a:", L"a:", L"file:///a:", L"file:///a:", NULL, NULL, NULL, NULL, NULL, L"/a:", NULL, L"file", NULL, -1},
        {L"A:", L"A:", L"file:///A:", L"file:///A:", NULL, NULL, NULL, NULL, NULL, L"/A:", NULL, L"file", NULL, -1},
        {L"a:/", L"a:/", L"file:///a:/", L"file:///a:/", NULL, NULL, NULL, NULL, NULL, L"/a:/", NULL, L"file", NULL, -1},
        {L"z:/", L"z:/", L"file:///z:/", L"file:///z:/", NULL, NULL, NULL, NULL, NULL, L"/z:/", NULL, L"file", NULL, -1},
        {L"a://", L"a://", L"file:///a://", L"file:///a://", NULL, NULL, NULL, NULL, NULL, L"/a://", NULL, L"file", NULL, -1},
        {L"a:b/c", L"a:b/c", L"file:///a:b/c", L"file:///a:b/c", NULL, NULL, NULL, NULL, NULL, L"/a:b/c", NULL, L"file", NULL, -1},
        {L"ab:c/d", L"ab:c/d", L"ab:c/d", L"ab:c/d", NULL, NULL, NULL, NULL, NULL, L"c/d", NULL, L"ab", NULL, -1},
        /* White spaces */
        {L"http:// example.com/", L"http:// example.com/", L"http://%20example.com/", L"http://%20example.com/", L"%20example.com", NULL, NULL, L"%20example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://\texample.com/", L"http://example.com/", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://\rexample.com/", L"http://example.com/", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"http://\nexample.com/", L"http://example.com/", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        /* Percent encoding */
        {L"http://example.com/a%20b", L"http://example.com/a%20b", L"http://example.com/a%20b", L"http://example.com/a%20b", L"example.com", NULL, NULL, L"example.com", NULL, L"/a%20b", NULL, L"http", NULL, 80},
        {L"http://example.com/a%2f/b", L"http://example.com/a%2f/b", L"http://example.com/a%2f/b", L"http://example.com/a%2f/b", L"example.com", NULL, NULL, L"example.com", NULL, L"/a%2f/b", NULL, L"http", NULL, 80},
        {L"http://example.com/a%2F/b", L"http://example.com/a%2F/b", L"http://example.com/a%2F/b", L"http://example.com/a%2F/b", L"example.com", NULL, NULL, L"example.com", NULL, L"/a%2F/b", NULL, L"http", NULL, 80},
        {L"http://%FF%FF%FF.com", L"http://%FF%FF%FF.com", L"http://%ff%ff%ff.com/", L"http://%ff%ff%ff.com/", L"%ff%ff%ff.com", NULL, NULL, L"%ff%ff%ff.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"dummy://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"dummy://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"dummy://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"dummy://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"exam ple.com", NULL, L"#frag ment", L"exam ple.com", L"pass word", L"/pa th", L"?qu ery=val ue", L"dummy", L"us er", -1},
        {L"http://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"http://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"http://us%20er:pass%20word@exam%20ple.com/pa%20th?qu ery=val ue#frag ment", L"http://exam%20ple.com/pa%20th?qu ery=val ue#frag ment", L"exam%20ple.com", NULL, L"#frag ment", L"exam%20ple.com", L"pass%20word", L"/pa%20th", L"?qu ery=val ue", L"http", L"us%20er", 80},
        {L"https://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"https://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"https://us%20er:pass%20word@exam%20ple.com/pa%20th?qu ery=val ue#frag ment", L"https://exam%20ple.com/pa%20th?qu ery=val ue#frag ment", L"exam%20ple.com", NULL, L"#frag ment", L"exam%20ple.com", L"pass%20word", L"/pa%20th", L"?qu ery=val ue", L"https", L"us%20er", 443},
        {L"ftp://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"ftp://us er:pass word@exam ple.com/pa th?qu ery=val ue#frag ment", L"ftp://us%20er:pass%20word@exam%20ple.com/pa%20th?qu ery=val ue#frag ment", L"ftp://exam%20ple.com/pa%20th?qu ery=val ue#frag ment", L"exam%20ple.com", NULL, L"#frag ment", L"exam%20ple.com", L"pass%20word", L"/pa%20th", L"?qu ery=val ue", L"ftp", L"us%20er", 21},
        {L"file://a b/c d", L"file://a b/c d", L"file://a%20b/c%20d", L"file://a%20b/c%20d", NULL, NULL, NULL, L"a%20b", NULL, L"/c%20d", NULL, L"file", NULL, -1},
        {L"http://example.com/path/to /resource", L"http://example.com/path/to /resource", L"http://example.com/path/to%20/resource", L"http://example.com/path/to%20/resource", L"example.com", NULL, NULL, L"example.com", NULL, L"/path/to%20/resource", NULL, L"http", NULL, 80},
        /* Unicode */
        {L"http://example.com/\u00e4\u00f6\u00fc", L"http://example.com/\u00e4\u00f6\u00fc", L"http://example.com/\u00e4\u00f6\u00fc", L"http://example.com/\u00e4\u00f6\u00fc", L"example.com", NULL, NULL, L"example.com", NULL, L"/\u00e4\u00f6\u00fc", NULL, L"http", NULL, 80},
        /* Miscellaneous tests */
        {L"HTTP://EXAMPLE.COM/", L"HTTP://EXAMPLE.COM/", L"http://example.com/", L"http://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"http", NULL, 80},
        {L"dummy:", L"dummy:", L"dummy:", L"dummy:", NULL, NULL, NULL, NULL, NULL, NULL, NULL, L"dummy", NULL, -1},
        {L"dummy://example.com", L"dummy://example.com", L"dummy://example.com/", L"dummy://example.com/", L"example.com", NULL, NULL, L"example.com", NULL, L"/", NULL, L"dummy", NULL, -1},
    };
    static const WCHAR *class_name = L"Windows.Foundation.Uri";
    IActivationFactory *activation_factory = NULL;
    IUriRuntimeClassFactory *uri_factory = NULL;
    IUriRuntimeClass *uri_class = NULL;
    IInspectable *inspectable = NULL;
    IPropertyValue *prop_value;
    const WCHAR *buffer;
    boolean suspicious;
    INT32 int32_value;
    HSTRING str, uri;
    unsigned int i;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = WindowsCreateString(class_name, wcslen(class_name), &str);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&activation_factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "RoGetActivationFactory failed, hr %#lx.\n", hr);
    WindowsDeleteString(str);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w(class_name));
        RoUninitialize();
        return;
    }

    hr = IActivationFactory_QueryInterface(activation_factory, &IID_IUriRuntimeClassFactory, (void **)&uri_factory);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s", wine_dbgstr_w(tests[i].src));

        hr = WindowsCreateString(tests[i].src, wcslen(tests[i].src), &uri);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IUriRuntimeClassFactory_CreateUri(uri_factory, uri, &uri_class);
        if (tests[i].invalid)
        {
            ok(hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr);
            WindowsDeleteString(uri);
            winetest_pop_context();
            continue;
        }
        else
        {
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        }

        if (i == 0)
        {
            hr = IUriRuntimeClass_QueryInterface(uri_class, &IID_IInspectable, (void **)&inspectable);
            ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
            ok(uri_class == (void *)inspectable, "QueryInterface IID_IInspectable returned %p, expected %p.\n",
               inspectable, uri_factory);
            IInspectable_Release(inspectable);

            hr = IUriRuntimeClass_QueryInterface(uri_class, &IID_IPropertyValue, (void **)&prop_value);
            ok(hr == E_NOINTERFACE, "Got unexpected hr %#lx.\n", hr);
        }

#define TEST_HSTRING(prop)                                                                         \
    winetest_push_context(#prop);                                                                  \
    str = NULL;                                                                                    \
    hr = IUriRuntimeClass_get_##prop(uri_class, &str);                                             \
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                               \
    ok(str != uri, "Expected a different pointer.\n");                                             \
    if (tests[i].prop)                                                                             \
    {                                                                                              \
        ok(!!str, "Expected a valid pointer.\n");                                                  \
        buffer = WindowsGetStringRawBuffer(str, NULL);                                             \
        ok(!wcscmp(buffer, tests[i].prop), "Expected %s, got %s.\n", wine_dbgstr_w(tests[i].prop), \
           debugstr_hstring(str));                                                                 \
        WindowsDeleteString(str);                                                                  \
    }                                                                                              \
    else                                                                                           \
    {                                                                                              \
        ok(!str, "Expected a NULL pointer.\n");                                                    \
    }                                                                                              \
    winetest_pop_context();

#define TEST_INT32(prop)                                                                    \
    winetest_push_context(#prop);                                                           \
    hr = IUriRuntimeClass_get_##prop(uri_class, &int32_value);                              \
    if (tests[i].prop == -1)                                                                \
    {                                                                                       \
        ok(hr == S_FALSE, "Got unexpected hr %#lx.\n", hr);                                 \
    }                                                                                       \
    else                                                                                    \
    {                                                                                       \
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);                                    \
        ok(int32_value == tests[i].prop, "Expected " #prop " %d, got %d.\n", tests[i].prop, \
           int32_value);                                                                    \
    }                                                                                       \
    winetest_pop_context();

        TEST_HSTRING(AbsoluteUri)
        TEST_HSTRING(DisplayUri)
        TEST_HSTRING(Domain)
        TEST_HSTRING(Extension)
        TEST_HSTRING(Fragment)
        TEST_HSTRING(Host)
        TEST_HSTRING(Password)
        TEST_HSTRING(Path)
        TEST_HSTRING(Query)
        TEST_HSTRING(RawUri)
        TEST_HSTRING(SchemeName)
        TEST_HSTRING(UserName)
        TEST_INT32(Port)

        suspicious = 0xcc;
        hr = IUriRuntimeClass_get_Suspicious(uri_class, &suspicious);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(suspicious == !tests[i].AbsoluteUri, "Expected suspicious %u, got %u.\n",
           !tests[i].AbsoluteUri, suspicious);

#undef TEST_INT32
#undef TEST_HSTRING

        IUriRuntimeClass_Release(uri_class);
        WindowsDeleteString(uri);
        winetest_pop_context();
    }

    IUriRuntimeClassFactory_Release(uri_factory);
    IActivationFactory_Release(activation_factory);
    RoUninitialize();
}


static void test_canonical_uri(void)
{
    static const WCHAR class_name[] = L"Windows.Foundation.Uri";
    static const struct
    {
        const WCHAR *input, *canonical;
    }
    tests[] =
    {
        {L"https://example.test/a?x=a b&y=%2F#part", L"https://example.test/a?x=a%20b&y=%2F#part"},
        {L"https://example.test/caf\u00e9?q=\U0001f3b5", L"https://example.test/caf%C3%A9?q=%F0%9F%8E%B5"},
        {L"https://b\u00fc" L"cher.example/caf\u00e9", L"https://xn--bcher-kva.example/caf%C3%A9"},
    };
    IUriRuntimeClassWithAbsoluteCanonicalUri *canonical, *again;
    IUriRuntimeClassFactory *factory = NULL;
    IUriRuntimeClass *uri = NULL;
    IUnknown *identity, *other;
    IStringable *stringable, *string_again;
    HSTRING name, input, value, absolute;
    unsigned int i;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = WindowsCreateString(class_name, ARRAY_SIZE(class_name) - 1, &name);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(name, &IID_IUriRuntimeClassFactory, (void **)&factory);
    WindowsDeleteString(name);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        winetest_push_context("Case %u", i);
        hr = WindowsCreateString(tests[i].input, wcslen(tests[i].input), &input);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IUriRuntimeClassFactory_CreateUri(factory, input, &uri);
        WindowsDeleteString(input);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (FAILED(hr)) goto next;
        hr = IUriRuntimeClass_QueryInterface(uri, &IID_IUriRuntimeClassWithAbsoluteCanonicalUri,
                (void **)&canonical);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (FAILED(hr))
        {
            IUriRuntimeClass_Release(uri);
            goto next;
        }
        absolute = NULL;
        hr = IUriRuntimeClass_get_AbsoluteUri(uri, &absolute);
        ok(hr == S_OK, "Got unexpected AbsoluteUri hr %#lx.\n", hr);
        stringable = NULL;
        hr = IUriRuntimeClassWithAbsoluteCanonicalUri_QueryInterface(canonical, &IID_IStringable,
                (void **)&stringable);
        ok(hr == S_OK, "Got unexpected IStringable hr %#lx.\n", hr);
        identity = other = NULL;
        hr = IUriRuntimeClass_QueryInterface(uri, &IID_IUnknown, (void **)&identity);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        hr = IUriRuntimeClassWithAbsoluteCanonicalUri_QueryInterface(canonical, &IID_IUnknown, (void **)&other);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(identity == other, "Got identities %p and %p.\n", identity, other);
        if (other) IUnknown_Release(other);
        if (stringable)
        {
            other = NULL;
            hr = IStringable_QueryInterface(stringable, &IID_IUnknown, (void **)&other);
            ok(hr == S_OK && identity == other, "Got IStringable identity %p, expected %p, hr %#lx.\n",
                    other, identity, hr);
            if (other) IUnknown_Release(other);

            string_again = NULL;
            hr = IUriRuntimeClass_QueryInterface(uri, &IID_IStringable, (void **)&string_again);
            ok(hr == S_OK && stringable == string_again, "Got IStringable %p, expected %p, hr %#lx.\n",
                    string_again, stringable, hr);
            if (string_again) IStringable_Release(string_again);

            hr = IStringable_QueryInterface(stringable, &IID_IUriRuntimeClass, (void **)&other);
            ok(hr == S_OK && (void *)other == uri, "Got URI %p, expected %p, hr %#lx.\n", other, uri, hr);
            if (SUCCEEDED(hr)) IUnknown_Release(other);
        }
        if (identity) IUnknown_Release(identity);
        again = NULL;
        hr = IUriRuntimeClassWithAbsoluteCanonicalUri_QueryInterface(canonical,
                &IID_IUriRuntimeClassWithAbsoluteCanonicalUri, (void **)&again);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        ok(canonical == again, "Got interfaces %p and %p.\n", canonical, again);
        if (again) IUriRuntimeClassWithAbsoluteCanonicalUri_Release(again);
        IUriRuntimeClass_Release(uri);

        hr = IUriRuntimeClassWithAbsoluteCanonicalUri_get_AbsoluteCanonicalUri(canonical, &value);
        ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            const WCHAR *buffer = WindowsGetStringRawBuffer(value, NULL);

            ok(!wcscmp(buffer, tests[i].canonical), "Got canonical URI %s.\n", wine_dbgstr_w(buffer));
            WindowsDeleteString(value);
        }
        IUriRuntimeClassWithAbsoluteCanonicalUri_Release(canonical);
        if (stringable)
        {
            value = NULL;
            hr = IStringable_ToString(stringable, &value);
            ok(hr == S_OK && !wcscmp(WindowsGetStringRawBuffer(value, NULL),
                    WindowsGetStringRawBuffer(absolute, NULL)), "Got ToString hr %#lx, string %s, expected %s.\n",
                    hr, wine_dbgstr_hstring(value), wine_dbgstr_hstring(absolute));
            WindowsDeleteString(value);
            IStringable_Release(stringable);
        }
        WindowsDeleteString(absolute);
    next:
        winetest_pop_context();
    }
    IUriRuntimeClassFactory_Release(factory);
done:
    RoUninitialize();
}

#define QUERY_ITERATOR_ENTRY_COUNT 128
#define QUERY_ITERATOR_THREAD_COUNT 8

struct query_iterator_thread_context
{
    IIterator_IWwwFormUrlDecoderEntry *iterator;
    HANDLE start_event;
    LONG *seen;
    LONG failures;
};

static UINT32 query_entry_index(HSTRING value)
{
    const WCHAR *buffer = WindowsGetStringRawBuffer(value, NULL);
    UINT32 index = 0;

    if (!*buffer) return ~0u;
    while (*buffer)
    {
        if (*buffer < '0' || *buffer > '9') return ~0u;
        index = index * 10 + *buffer++ - '0';
        if (index >= QUERY_ITERATOR_ENTRY_COUNT) return ~0u;
    }
    return index;
}

static DWORD WINAPI query_iterator_thread(void *param)
{
    struct query_iterator_thread_context *context = param;
    IWwwFormUrlDecoderEntry *entry;
    HSTRING value;
    UINT32 count, index;
    HRESULT hr, init_hr;

    init_hr = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(init_hr)) InterlockedIncrement(&context->failures);
    WaitForSingleObject(context->start_event, INFINITE);

    if (SUCCEEDED(init_hr)) for (;;)
    {
        entry = NULL;
        count = 0xdeadbeef;
        hr = IIterator_IWwwFormUrlDecoderEntry_GetMany(context->iterator, 1, &entry, &count);
        if (FAILED(hr) || count > 1 || (count && !entry))
        {
            InterlockedIncrement(&context->failures);
            if (entry) IWwwFormUrlDecoderEntry_Release(entry);
            break;
        }
        if (!count) break;

        value = NULL;
        hr = IWwwFormUrlDecoderEntry_get_Value(entry, &value);
        index = SUCCEEDED(hr) ? query_entry_index(value) : ~0u;
        if (index == ~0u || InterlockedIncrement(&context->seen[index]) != 1)
            InterlockedIncrement(&context->failures);
        WindowsDeleteString(value);
        IWwwFormUrlDecoderEntry_Release(entry);
    }

    if (SUCCEEDED(init_hr)) RoUninitialize();
    IIterator_IWwwFormUrlDecoderEntry_Release(context->iterator);
    return 0;
}

static void test_query_iterator_concurrency(IUriRuntimeClassFactory *factory)
{
    IIterable_IWwwFormUrlDecoderEntry *iterable = NULL;
    IIterator_IWwwFormUrlDecoderEntry *iterator = NULL;
    IWwwFormUrlDecoderRuntimeClass *decoder = NULL;
    IUriRuntimeClass *uri = NULL;
    IAgileObject *agile = NULL;
    struct query_iterator_thread_context context = {0};
    HANDLE threads[QUERY_ITERATOR_THREAD_COUNT];
    WCHAR query[4096];
    HSTRING input;
    UINT32 i, thread_count = 0;
    int length, offset;
    HRESULT hr;

    offset = swprintf(query, ARRAY_SIZE(query), L"https://example.test/path?");
    ok(offset > 0, "Failed to format query prefix.\n");
    for (i = 0; i < QUERY_ITERATOR_ENTRY_COUNT && offset > 0; ++i)
    {
        length = swprintf(query + offset, ARRAY_SIZE(query) - offset,
                i ? L"&item=%u" : L"item=%u", i);
        if (length < 0) offset = -1;
        else offset += length;
    }
    ok(offset > 0 && offset < ARRAY_SIZE(query), "Failed to format iterator query.\n");
    if (offset <= 0 || offset >= ARRAY_SIZE(query)) return;

    hr = WindowsCreateString(query, offset, &input);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = IUriRuntimeClassFactory_CreateUri(factory, input, &uri);
    WindowsDeleteString(input);
    ok(hr == S_OK, "CreateUri failed, hr %#lx.\n", hr);
    if (FAILED(hr)) return;
    hr = IUriRuntimeClass_get_QueryParsed(uri, &decoder);
    ok(hr == S_OK, "QueryParsed failed, hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IWwwFormUrlDecoderRuntimeClass_QueryInterface(decoder,
            &IID_IIterable_IWwwFormUrlDecoderEntry, (void **)&iterable);
    ok(hr == S_OK, "IIterable query failed, hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IIterable_IWwwFormUrlDecoderEntry_First(iterable, &iterator);
    ok(hr == S_OK, "First failed, hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    hr = IIterator_IWwwFormUrlDecoderEntry_QueryInterface(iterator,
            &IID_IAgileObject, (void **)&agile);
    ok(hr == S_OK, "Iterator is not agile, hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;
    if (agile) IAgileObject_Release(agile);

    context.iterator = iterator;
    context.start_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    context.seen = calloc(QUERY_ITERATOR_ENTRY_COUNT, sizeof(*context.seen));
    ok(!!context.start_event && !!context.seen, "Failed to allocate concurrency test state.\n");
    if (!context.start_event || !context.seen) goto done;

    for (i = 0; i < QUERY_ITERATOR_THREAD_COUNT; ++i)
    {
        IIterator_IWwwFormUrlDecoderEntry_AddRef(iterator);
        threads[thread_count] = CreateThread(NULL, 0, query_iterator_thread, &context, 0, NULL);
        if (!threads[thread_count])
        {
            IIterator_IWwwFormUrlDecoderEntry_Release(iterator);
            ok(0, "Failed to create iterator thread %u.\n", i);
            break;
        }
        ++thread_count;
    }
    SetEvent(context.start_event);
    for (i = 0; i < thread_count; ++i)
    {
        ok(WaitForSingleObject(threads[i], INFINITE) == WAIT_OBJECT_0,
                "Failed waiting for iterator thread %u.\n", i);
        CloseHandle(threads[i]);
    }
    ok(!context.failures, "Got %ld iterator thread failures.\n", context.failures);
    for (i = 0; i < QUERY_ITERATOR_ENTRY_COUNT; ++i)
        ok(context.seen[i] == 1, "Entry %u was returned %ld times.\n", i, context.seen[i]);

done:
    free(context.seen);
    if (context.start_event) CloseHandle(context.start_event);
    if (iterator) IIterator_IWwwFormUrlDecoderEntry_Release(iterator);
    if (iterable) IIterable_IWwwFormUrlDecoderEntry_Release(iterable);
    if (decoder) IWwwFormUrlDecoderRuntimeClass_Release(decoder);
    if (uri) IUriRuntimeClass_Release(uri);
}

static void test_uri_query_parsed(void)
{
    static const WCHAR class_name[] = L"Windows.Foundation.Uri";
    static const WCHAR uri_text[] =
            L"https://example.test/path?name=first+value&encoded=%E2%99%AB&name=second&empty=";
    IVectorView_IWwwFormUrlDecoderEntry *view = NULL;
    IIterable_IWwwFormUrlDecoderEntry *iterable = NULL;
    IIterator_IWwwFormUrlDecoderEntry *iterator = NULL;
    IWwwFormUrlDecoderRuntimeClass *decoder = NULL;
    IWwwFormUrlDecoderEntry *entry = NULL, *items[2] = {NULL, NULL};
    IUriRuntimeClassFactory *factory = NULL;
    IUriRuntimeClass *uri = NULL;
    IUnknown *identity = NULL, *other = NULL;
    HSTRING class, input, name, value = NULL;
    boolean has_current;
    UINT32 count, size;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = WindowsCreateString(class_name, ARRAY_SIZE(class_name) - 1, &class);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(class, &IID_IUriRuntimeClassFactory, (void **)&factory);
    WindowsDeleteString(class);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    hr = WindowsCreateString(uri_text, ARRAY_SIZE(uri_text) - 1, &input);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IUriRuntimeClassFactory_CreateUri(factory, input, &uri);
    WindowsDeleteString(input);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    hr = IUriRuntimeClass_get_QueryParsed(uri, NULL);
    ok(hr == E_POINTER, "Got unexpected null-output hr %#lx.\n", hr);
    decoder = (void *)0xdeadbeef;
    hr = IUriRuntimeClass_get_QueryParsed(uri, &decoder);
    ok(hr == S_OK, "QueryParsed failed, hr %#lx.\n", hr);
    ok(!!decoder && decoder != (void *)0xdeadbeef, "Expected a query decoder.\n");
    if (FAILED(hr)) goto done;

    hr = IWwwFormUrlDecoderRuntimeClass_QueryInterface(decoder, &IID_IUnknown, (void **)&identity);
    ok(hr == S_OK, "IUnknown query failed, hr %#lx.\n", hr);
    hr = IWwwFormUrlDecoderRuntimeClass_QueryInterface(decoder,
            &IID_IVectorView_IWwwFormUrlDecoderEntry, (void **)&view);
    ok(hr == S_OK, "IVectorView query failed, hr %#lx.\n", hr);
    hr = IVectorView_IWwwFormUrlDecoderEntry_QueryInterface(view, &IID_IUnknown, (void **)&other);
    ok(hr == S_OK && identity == other, "Got identities %p and %p, hr %#lx.\n", identity, other, hr);
    if (other) IUnknown_Release(other);
    other = NULL;
    hr = IVectorView_IWwwFormUrlDecoderEntry_get_Size(view, &size);
    ok(hr == S_OK && size == 4, "Got size %u, hr %#lx.\n", size, hr);
    count = 0xdeadbeef;
    hr = IVectorView_IWwwFormUrlDecoderEntry_GetMany(view, size, 0, NULL, &count);
    ok(hr == E_BOUNDS, "Got count %u, hr %#lx.\n", count, hr);

    hr = WindowsCreateString(L"name", 4, &name);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = IWwwFormUrlDecoderRuntimeClass_GetFirstValueByName(decoder, name, &value);
    WindowsDeleteString(name);
    ok(hr == S_OK && !wcscmp(WindowsGetStringRawBuffer(value, NULL), L"first value"),
            "Got value %s, hr %#lx.\n", wine_dbgstr_hstring(value), hr);
    WindowsDeleteString(value);
    value = NULL;

    hr = IVectorView_IWwwFormUrlDecoderEntry_GetAt(view, 1, &entry);
    ok(hr == S_OK, "GetAt failed, hr %#lx.\n", hr);
    hr = IWwwFormUrlDecoderEntry_get_Name(entry, NULL);
    ok(hr == E_POINTER, "Got unexpected null-name hr %#lx.\n", hr);
    value = (void *)0xdeadbeef;
    hr = IWwwFormUrlDecoderEntry_get_Name(entry, &value);
    ok(hr == S_OK && value != (void *)0xdeadbeef, "Got name %p, hr %#lx.\n", value, hr);
    if (value != (void *)0xdeadbeef)
    {
        ok(!wcscmp(WindowsGetStringRawBuffer(value, NULL), L"encoded"),
                "Got name %s.\n", wine_dbgstr_hstring(value));
        WindowsDeleteString(value);
    }
    value = NULL;
    hr = IWwwFormUrlDecoderEntry_get_Value(entry, NULL);
    ok(hr == E_POINTER, "Got unexpected null-value hr %#lx.\n", hr);
    value = (void *)0xdeadbeef;
    hr = IWwwFormUrlDecoderEntry_get_Value(entry, &value);
    ok(hr == S_OK && value != (void *)0xdeadbeef, "Got value %p, hr %#lx.\n", value, hr);
    if (value != (void *)0xdeadbeef)
    {
        ok(!wcscmp(WindowsGetStringRawBuffer(value, NULL), L"\x266b"),
                "Got value %s.\n", wine_dbgstr_hstring(value));
        WindowsDeleteString(value);
    }
    value = NULL;
    IWwwFormUrlDecoderEntry_Release(entry);
    entry = NULL;

    hr = IWwwFormUrlDecoderRuntimeClass_QueryInterface(decoder,
            &IID_IIterable_IWwwFormUrlDecoderEntry, (void **)&iterable);
    ok(hr == S_OK, "IIterable query failed, hr %#lx.\n", hr);
    hr = IIterable_IWwwFormUrlDecoderEntry_QueryInterface(iterable, &IID_IUnknown, (void **)&other);
    ok(hr == S_OK && identity == other, "Got identities %p and %p, hr %#lx.\n", identity, other, hr);
    if (other) IUnknown_Release(other);
    other = NULL;
    hr = IIterable_IWwwFormUrlDecoderEntry_First(iterable, &iterator);
    ok(hr == S_OK, "First failed, hr %#lx.\n", hr);

    IUnknown_Release(identity);
    identity = NULL;
    IIterable_IWwwFormUrlDecoderEntry_Release(iterable);
    iterable = NULL;
    IVectorView_IWwwFormUrlDecoderEntry_Release(view);
    view = NULL;
    IWwwFormUrlDecoderRuntimeClass_Release(decoder);
    decoder = NULL;

    hr = IIterator_IWwwFormUrlDecoderEntry_get_HasCurrent(iterator, &has_current);
    ok(hr == S_OK && has_current, "Got HasCurrent %u, hr %#lx.\n", has_current, hr);
    count = 0xdeadbeef;
    hr = IIterator_IWwwFormUrlDecoderEntry_GetMany(iterator, 2, items, &count);
    ok(hr == S_OK && count == 2, "Got count %u, hr %#lx.\n", count, hr);
    if (items[0]) IWwwFormUrlDecoderEntry_Release(items[0]);
    if (items[1]) IWwwFormUrlDecoderEntry_Release(items[1]);
    items[0] = items[1] = NULL;
    hr = IIterator_IWwwFormUrlDecoderEntry_get_Current(iterator, &entry);
    ok(hr == S_OK, "Current after GetMany failed, hr %#lx.\n", hr);
    if (entry)
    {
        hr = IWwwFormUrlDecoderEntry_get_Value(entry, &value);
        ok(hr == S_OK && !wcscmp(WindowsGetStringRawBuffer(value, NULL), L"second"),
                "Got value %s, hr %#lx.\n", wine_dbgstr_hstring(value), hr);
        WindowsDeleteString(value);
        value = NULL;
        IWwwFormUrlDecoderEntry_Release(entry);
        entry = NULL;
    }

done:
    if (identity) IUnknown_Release(identity);
    if (other) IUnknown_Release(other);
    if (entry) IWwwFormUrlDecoderEntry_Release(entry);
    if (items[0]) IWwwFormUrlDecoderEntry_Release(items[0]);
    if (items[1]) IWwwFormUrlDecoderEntry_Release(items[1]);
    if (iterator) IIterator_IWwwFormUrlDecoderEntry_Release(iterator);
    if (iterable) IIterable_IWwwFormUrlDecoderEntry_Release(iterable);
    if (view) IVectorView_IWwwFormUrlDecoderEntry_Release(view);
    if (decoder) IWwwFormUrlDecoderRuntimeClass_Release(decoder);
    if (uri) IUriRuntimeClass_Release(uri);
    if (factory) test_query_iterator_concurrency(factory);
    if (factory) IUriRuntimeClassFactory_Release(factory);
    RoUninitialize();
}

static void test_decoder_factory(void)
{
    static const WCHAR text[] = L"?x=first+value&x=second&&encoded=%26%3D&";
    IWwwFormUrlDecoderRuntimeClassFactory *factory;
    IWwwFormUrlDecoderRuntimeClass *decoder;
    IVectorView_IWwwFormUrlDecoderEntry *view;
    IWeakReferenceSource *source;
    IWeakReference *weak = NULL;
    IActivationFactory *activation;
    IUriRuntimeClassFactory *uri;
    IInspectable *instance;
    HSTRING name, input, value;
    UINT32 size;
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize returned %#lx.\n", hr);
    if (FAILED(hr)) return;

    hr = WindowsCreateString(RuntimeClass_Windows_Foundation_WwwFormUrlDecoder,
            ARRAY_SIZE(RuntimeClass_Windows_Foundation_WwwFormUrlDecoder) - 1, &name);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = RoGetActivationFactory(name, &IID_IWwwFormUrlDecoderRuntimeClassFactory, (void **)&factory);
    WindowsDeleteString(name);
    ok(hr == S_OK, "Decoder factory returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    hr = IWwwFormUrlDecoderRuntimeClassFactory_QueryInterface(factory, &IID_IUriRuntimeClassFactory, (void **)&uri);
    ok(hr == E_NOINTERFACE, "Unexpected URI factory, hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IUriRuntimeClassFactory_Release(uri);
    hr = IWwwFormUrlDecoderRuntimeClassFactory_QueryInterface(factory, &IID_IActivationFactory, (void **)&activation);
    ok(hr == S_OK, "Activation factory returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IActivationFactory_GetRuntimeClassName(activation, &name);
        ok(hr == E_ILLEGAL_METHOD_CALL, "GetRuntimeClassName returned %#lx.\n", hr);
        if (SUCCEEDED(hr)) WindowsDeleteString(name);
        hr = IActivationFactory_ActivateInstance(activation, &instance);
        ok(hr == E_NOTIMPL, "ActivateInstance returned %#lx.\n", hr);
        if (SUCCEEDED(hr)) IInspectable_Release(instance);
        IActivationFactory_Release(activation);
    }

    decoder = NULL;
    hr = IWwwFormUrlDecoderRuntimeClassFactory_CreateWwwFormUrlDecoder(factory, NULL, &decoder);
    ok(hr == E_POINTER && !decoder, "Null input returned %#lx, %p.\n", hr, decoder);
    if (decoder) IWwwFormUrlDecoderRuntimeClass_Release(decoder);

    hr = WindowsCreateString(L"?", 1, &input);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = IWwwFormUrlDecoderRuntimeClassFactory_CreateWwwFormUrlDecoder(factory, input, &decoder);
    WindowsDeleteString(input);
    ok(hr == S_OK, "CreateWwwFormUrlDecoder returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IWwwFormUrlDecoderRuntimeClass_QueryInterface(decoder, &IID_IVectorView_IWwwFormUrlDecoderEntry,
                (void **)&view);
        ok(hr == S_OK, "Vector view returned %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IVectorView_IWwwFormUrlDecoderEntry_get_Size(view, &size);
            ok(hr == S_OK && size == 1, "Expected one empty field, got %u, hr %#lx.\n", size, hr);
            IVectorView_IWwwFormUrlDecoderEntry_Release(view);
        }
        IWwwFormUrlDecoderRuntimeClass_Release(decoder);
    }

    hr = WindowsCreateString(text, ARRAY_SIZE(text) - 1, &input);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = IWwwFormUrlDecoderRuntimeClassFactory_CreateWwwFormUrlDecoder(factory, input, &decoder);
    WindowsDeleteString(input);
    IWwwFormUrlDecoderRuntimeClassFactory_Release(factory);
    ok(hr == S_OK, "CreateWwwFormUrlDecoder returned %#lx.\n", hr);
    if (FAILED(hr)) goto done;

    hr = WindowsCreateString(L"x", 1, &name);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    hr = IWwwFormUrlDecoderRuntimeClass_GetFirstValueByName(decoder, name, &value);
    WindowsDeleteString(name);
    ok(hr == S_OK && !wcscmp(WindowsGetStringRawBuffer(value, NULL), L"first value"),
            "GetFirstValueByName returned %#lx.\n", hr);
    if (SUCCEEDED(hr)) WindowsDeleteString(value);

    hr = WindowsCreateString(L"missing", 7, &name);
    ok(hr == S_OK, "WindowsCreateString returned %#lx.\n", hr);
    value = NULL;
    hr = IWwwFormUrlDecoderRuntimeClass_GetFirstValueByName(decoder, name, &value);
    WindowsDeleteString(name);
    ok(hr == E_INVALIDARG && !value, "Missing key returned %#lx, %p.\n", hr, value);
    WindowsDeleteString(value);

    hr = IWwwFormUrlDecoderRuntimeClass_QueryInterface(decoder, &IID_IWeakReferenceSource, (void **)&source);
    ok(hr == S_OK, "IWeakReferenceSource returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IWeakReferenceSource_GetWeakReference(source, &weak);
        ok(hr == S_OK, "GetWeakReference returned %#lx.\n", hr);
        IWeakReferenceSource_Release(source);
    }
    hr = IWwwFormUrlDecoderRuntimeClass_QueryInterface(decoder, &IID_IVectorView_IWwwFormUrlDecoderEntry, (void **)&view);
    IWwwFormUrlDecoderRuntimeClass_Release(decoder);
    ok(hr == S_OK, "Vector view returned %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IVectorView_IWwwFormUrlDecoderEntry_get_Size(view, &size);
        ok(hr == S_OK && size == 5, "Expected five entries including empty fields, got %u, hr %#lx.\n", size, hr);
        if (weak)
        {
            hr = IWeakReference_Resolve(weak, &IID_IWwwFormUrlDecoderRuntimeClass, &instance);
            ok(hr == S_OK && instance, "Resolve returned %#lx, %p.\n", hr, instance);
            if (SUCCEEDED(hr) && instance) IInspectable_Release(instance);
        }
        IVectorView_IWwwFormUrlDecoderEntry_Release(view);
    }
    if (weak)
    {
        instance = (void *)0xdeadbeef;
        hr = IWeakReference_Resolve(weak, &IID_IWwwFormUrlDecoderRuntimeClass, &instance);
        ok(hr == S_OK && !instance, "Resolve after release returned %#lx, %p.\n", hr, instance);
        IWeakReference_Release(weak);
    }
done:
    RoUninitialize();
}

START_TEST(iertutil)
{
    test_IUriRuntimeClassFactory();
    test_IUriRuntimeClass();
    test_canonical_uri();
    test_uri_query_parsed();
    test_decoder_factory();
}
