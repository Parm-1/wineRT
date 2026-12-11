# Wine integration for Apple Music on Linux

This project builds a Wine-derived runtime for x86-64 Arch Linux. The
runtime and launcher are available for preview testing. A distribution
build has yet to demonstrate verified Apple Music setup, sign-in, and
playback. See the [installation guide](w4am-install.md) for supported
preview use and [validation scope](w4am-verified-fixes.md) for what has
been checked.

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

The ordinary Wine profile reports Universal API Contract major 10. A managed
runtime may explicitly select the bounded `WINE_WINRT_UNIVERSAL_API_CONTRACT_MAJOR`
profile; the packaged controller admits only the qualified major 12 value and
carries it through fresh profile creation, loose registration, migration,
reopen and activation. The controller also exposes a bounded fixed-WebView2
setup contract: it copies a caller-verified runtime with the loose layout,
writes only explicitly named WebView2 policy values to generation-local paths,
and verifies the required runtime files and policies before each qualified
launch. It distributes or downloads no WebView2 payload. The Apple-facing
package owns the runtime identity and whether to request either profile.
Reporting a contract does not imply that every API in it is
implemented, and ambient user settings are not release policy.

## Loose development packages

The checked development registration path for mixed-extension manifests
supports one active x86-64 package per Wine prefix. The package directory
and executables must remain at their registered paths. Dependencies must
resolve to exactly one explicitly registered framework per declaration.
Current-user discovery and ordinary application activation use the checked
registration. Extensions such as aliases, file or protocol handlers, and
packaged COM are stored as metadata pending their runtime implementations.
Administrative queries across all users remain unavailable.

Removing one of these development packages retires its registration.
Wine leaves the caller's layout, its ACLs, and LocalState in place.
Processes already running retain the package graph selected at startup.
Ordinary child processes started without a separate activation use the
parent's credentials and have no V5 package identity.

## RFC 3161 timestamp verification repair

The local Wine 11.22 source candidate
`5cd75fa62c36e1f91bc7457c98385089b67921f2` updates the timestamp verifier to
parse additional ESS certificate references, handle large issuer serials as
integer blobs, and build its supporting store from public-key X.509 certificate
choices while retaining attribute-certificate choices in the signed token. A
focused, isolated Crypt32 component overlay matched the retained Windows
comparison for four genuine timestamp tokens and rejected unrelated data with
`NTE_BAD_HASH`. This verifies the public timestamp API path only; it does not
establish APPX package trust, Store policy, package installation, or Apple Music
compatibility. The exact source commit is identified above; the corresponding
private evidence record is `wine-11.22-timestamp-ess-r1`. Independent review
remains outstanding, and the candidate has not been released or pushed.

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
