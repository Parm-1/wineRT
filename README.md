# wineRT · Windows Runtime compatibility for Linux

**wineRT is an independently maintained fork of [Wine](https://www.winehq.org/)
for running and testing packaged Windows apps on Linux.** It extends Wine's
Windows Runtime (WinRT), Universal Windows Platform (UWP) and AppX/MSIX
support. Apple Music for Windows is the first compatibility target.

wineRT tracks new upstream Wine releases. It builds on the work of the
[Wine project authors](AUTHORS). This is an unofficial downstream project
maintained separately from WineHQ.

[Changes from upstream Wine](documentation/winert-implementation.md) ·
[Build from source](#build-on-arch-linux) ·
[Validation](documentation/w4am-verified-fixes.md) ·
[Source index for agents](llms.txt)

> **Developer preview for x86-64 Arch Linux.** The clean package still needs
> end-to-end verification of Apple Music installation, sign-in persistence,
> navigation and playback. Lossless output remains unverified.
> This repository supplies Wine source and tools. It does not ship Apple Music,
> Microsoft frameworks or WebView2.

## What wineRT adds to Wine

A packaged app can find its executable and still fail at startup. It may need
a package identity to find its settings, a WinRT factory to create an HTTP
request, and a compositor to display the result. wineRT connects those paths
across Wine's DLLs, drivers and server.

| Area | Changes relative to upstream Wine |
| --- | --- |
| [AppX and MSIX](documentation/winert-implementation.md#packages-and-activation) | Read archives and manifests, check signed payloads, register loose layouts, resolve framework dependencies and activate an app with its package identity. |
| [WinRT and COM](documentation/winert-implementation.md#winrt-and-com) | Add activation and metadata queries, property values, restricted errors, dispatch queues, thread pool timers and cross-apartment marshaling fixes. |
| [Storage and web APIs](documentation/winert-implementation.md#storage-and-networking) | Resolve package files, persist local settings, parse JSON, construct HTTP requests and deliver buffered responses through WinHTTP. |
| [Graphics and input](documentation/winert-implementation.md#graphics-and-input) | Retain DirectComposition visual trees and DXGI frames, present through Wayland and X11, and route pointer and wheel input. |
| [Text and localization](documentation/winert-implementation.md#text-and-localization) | Improve DirectWrite font fallback, language and resource selection, date formatting and numeral conversion. |
| [Media and audio](documentation/winert-implementation.md#media-and-audio) | Extend system media controls, endpoint handling, PCM resampling and 24-bit PulseAudio rendering. |

The [implementation guide](documentation/winert-implementation.md) covers the
supporting Wine server, security, runtime and build changes. Its
[index of integrated changes](documentation/winert-implementation.md#integrated-changes)
links to source and tests for XML, storage, HTTP streaming, WinRT marshaling,
Direct2D, composition input and audio.

## Build on Arch Linux

Use a clean, full checkout, Git, tar, gzip, coreutils, rootless Podman and
Python 3.12 or newer. Run as a regular user. The SDK bootstrap uses the
network. Compilation and packaging run offline on the same machine.

```sh
git clone https://github.com/Parm-1/wineRT.git
cd wineRT
out="$(mktemp -d)" &&
./tools/w4am-fetch-wine-tag &&
./tools/w4am-build "$out/build" 2 &&
./tools/w4am-package "$out/build" "$out/package" &&
(cd "$out/package" && sha256sum --check SHA256SUMS) &&
printf 'Package and corresponding source in %s/package\n' "$out"
```

The `w4am` names identify the project's build and preview tools. See the
[build and installation guide](documentation/w4am-install.md#build-from-source)
for prerequisites and the [runtime profiles](documentation/w4am-distribution.md)
for package limits. Use a dedicated test environment and a fresh Wine prefix.

## Investigate a compatibility issue

Start with the **runtime class or failing API**. For example,
`Windows.Web.Http.Headers.HttpContentHeaderCollection` links a
[class registration](dlls/windows.web/classes.idl) to a
[factory](dlls/windows.web/main.c), the
[headers implementation](dlls/windows.web/http_headers.c) and
[HTTP tests](dlls/windows.web/tests/http.c).

Include the Wine revision, package hash if applicable, display backend, error
code and a minimal reproducer in reports. Keep credentials, account data,
private logs and proprietary packages out of reports and commits.
[Find related implementations and tests](documentation/winert-implementation.md#search-the-source).

## Working with upstream Wine

Please report wineRT issues here first. Before filing a WineHQ issue,
reproduce it on current upstream Wine with a fresh prefix and include a
minimal test. Keep general Wine fixes separate from application setup so
they can be proposed through [WineHQ GitLab](https://gitlab.winehq.org/wine/wine/-/merge_requests).

## How wineRT follows Wine releases

The repository contains the full Wine source and Git history. You can build
wineRT directly from a checkout. As [WineHQ](https://gitlab.winehq.org/wine/wine)
publishes releases, we review what upstream has implemented, retire redundant
changes and test the remaining fixes against the new base.

Each build pins a specific upstream release for reproducibility. [VERSION](VERSION)
identifies the base in this checkout. The [implementation guide](documentation/winert-implementation.md)
records the exact revisions behind its comparison. To see your checkout's
changes after fetching the pinned tag, run

```sh
base=$(sed -n 's/^Wine version /wine-/p' VERSION)
git diff --stat "$base" HEAD
```

The [original Wine README](documentation/README-wine.md) covers upstream
build and usage instructions.

## License and attribution

Wine is licensed under the GNU Lesser General Public License, version 2.1
or later. See [LICENSE](LICENSE), [COPYING.LIB](COPYING.LIB),
[AUTHORS](AUTHORS) and [third-party notices](NOTICES.md). Keep the
corresponding source archive and notices with distributed builds.
