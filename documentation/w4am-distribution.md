# wineRT runtime and packaging

The x86-64 Arch Linux preview provides a Wine runtime, a managed launcher
and tools for local package development. Apple Music for Windows is the
first application target. See the [preview guide](w4am-install.md) for the
build procedure and [validation record](w4am-verified-fixes.md) for known
limitations.

## Wine 11.22 build pin

The upstream development tag is `wine-11.22`, commit
`9f8c4ae4d35c7ff4153267aba9618c026f5f5583`. The distribution revision
adds the compatibility changes and the build, packaging, and launcher
tools. The package's `build-info.txt` identifies both revisions. Test
results apply to the source and package checksums named in their
validation records.

Use a clean checkout of the target source revision and the pinned SDK
recipe under `tools/w4am-sdk`. The build and package scripts produce
separate source and runtime archives, package metadata, dependency
records and checksums. The [installation guide](w4am-install.md#build-from-source)
has the build commands. Builds use deterministic archive metadata. The
previous preview's reproducibility check compared independent fresh
checkouts on one host using the same pinned SDK. New revisions require
their own comparison.

## Runtime profiles

The ordinary Wine profile reports Universal API Contract major 10. A managed
runtime may explicitly select the bounded `WINE_WINRT_UNIVERSAL_API_CONTRACT_MAJOR`
profile. The packaged controller admits only the qualified major 12 value and
carries it through fresh profile creation, loose registration, migration,
reopen and activation. The controller also exposes a bounded fixed-WebView2
setup contract. It copies a caller-verified runtime with the loose layout,
writes only explicitly named WebView2 policy values to generation-local paths,
and verifies the required runtime files and policies before each qualified
launch. It distributes or downloads no WebView2 payload. A caller must
provide the runtime and explicitly select the profile.
Reporting a contract does not imply that every API in it is
implemented, and ambient user settings are not release policy.

## Loose development packages

The checked development registration path for mixed-extension manifests
supports one active x86-64 package per Wine prefix. The package directory
and executables must remain at their registered paths. Dependencies must
resolve to exactly one explicitly registered framework per declaration.
Current-user discovery and ordinary application activation use the checked
registration. For a full-trust application with a single declared COM
executable server and no custom arguments, a local class lookup can
start the declared executable with `-Embedding`. Wine checks the registered
file and uses the declaring application's identity, even when the server
has its own executable. This path does not install proxy stubs. Aliases,
file handlers and protocol handlers remain metadata only.
Administrative queries across all users remain unavailable.

Removing one of these development packages retires its registration.
Wine leaves the caller's layout, its ACLs, and LocalState in place.
Processes already running retain the package graph selected at startup.
Ordinary child processes started without a separate activation use the
parent's credentials and have no V5 package identity.

## Signed packages and timestamps

The [AppX reader](https://github.com/Parm-1/wineRT/tree/main/dlls/appxpackaging) checks archive integrity, signature
footprints, signed content and package identity. [Crypt32](https://github.com/Parm-1/wineRT/tree/main/dlls/crypt32)
implements RFC 3161 timestamp handling, including certificate references
and large issuer serial numbers. [Deployment](https://github.com/Parm-1/wineRT/tree/main/dlls/appxdeploymentclient)
applies additional publisher, chain, timestamp and staging checks.

A successful reader or timestamp test covers only that operation. Store
licensing, deployment of a complete bundle, rollback and application launch
each require their own verification. Keep the system trust policy in force
when testing signed packages.

## Licensing and source

Wine's license terms and upstream attribution are in `LICENSE`,
`COPYING.LIB`, and `AUTHORS`. See `NOTICES.md` for additional notices.
The Arch package carries its exact corresponding Wine source archive and
checksum in `/opt/wine-w4am/share/doc/wine-w4am/`. The packaging output
also provides the source archive separately.

The project distributes Wine-built components and project tools. Apple
Music and its framework dependencies come from their authorized
distributors. Remove personal profiles, credentials, account logs, and
proprietary application payloads from any material submitted with an
issue or release.
