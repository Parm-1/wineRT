# Contributing to wineRT

wineRT tracks upstream Wine and develops compatibility for packaged Windows
applications on Linux. The [implementation guide](documentation/winert-implementation.md)
maps APIs to modules and tests. Start there to check whether a fix already
exists in this fork or in a newer Wine release.

## Report a problem

[Open a wineRT issue](https://github.com/Parm-1/wineRT/issues/new/choose)
with the smallest steps that reproduce the problem. Include the output of
`git rev-parse HEAD` or the package version and SHA-256, Linux distribution,
display driver, application version and any exact error code. Say whether a
new prefix reproduces it and which earlier build worked, if known.

Share only the relevant redacted lines. Remove account details, device
identifiers, signed URLs and local paths. Keep dumps, full logs, prefixes,
application binaries and proprietary fonts out of the issue.

Before reporting an issue to WineHQ, reproduce it on current upstream Wine
with a fresh prefix. Report downstream-only failures here.

## Develop a change

1. Start from a full clone. Identify the Wine base in [VERSION](VERSION)
   and compare the affected subsystem with that base.
2. Add a focused reproduction to the module's `tests/` directory. Prefer
   a small fixture that exercises the Windows API without requiring a
   particular application or account.
3. Keep each commit focused on one behavior. Follow the surrounding Wine
   style and preserve the original authors, copyright and license notices.
   Regenerate derived files with the project's tools when necessary.
4. Test the previous and changed code under the same conditions. Include
   the exact suite, test count, failures, skips and expected failures.
   Identify any native Windows comparison separately.
5. Describe the user-visible effect, the cause, the fix and remaining
   limitations in the pull request. Keep general Wine fixes suitable for
   submission through [WineHQ GitLab](https://gitlab.winehq.org/wine/wine/-/merge_requests).

## Run the checks

From the repository root, run the same tooling tests as
[GitHub Actions](.github/workflows/w4am.yml) with Python 3.12 or newer.

```sh
set -e
for script in tools/w4am-build tools/w4am-build-inner tools/w4am-sdk/install-packages tools/w4am-fetch-wine-tag
do
    sh -n "$script"
done
python3 -B tools/w4am-fetch-wine-tag-tests
python3 -B tools/w4am-managed-tests
python3 -B tools/w4am-package-tests
```

These tests exercise the build and package tooling. Run the affected Wine
tests as well. Use a disposable test system, a fresh prefix and an isolated
display. A Wine prefix alone does not isolate programs from the host.

The [Arch build guide](documentation/w4am-install.md#build-from-source)
covers the pinned SDK and package format. Report source tests and
installed-package checks separately. Review [known limitations](documentation/w4am-verified-fixes.md)
before making compatibility claims.

For packaged activation changes, run the following checks with Bubblewrap.
Set `TMPDIR` to a private directory on Btrfs or ext4 so Wine can track
the test package's file identity. The window check also needs Xvfb and
the x86-64 MinGW GCC toolchain.

```sh
./tools/w4am-activation-tests /absolute/path/to/new-build/stage/opt/wine-w4am
./tools/w4am-activation-tests /absolute/path/to/new-build/stage/opt/wine-w4am --window
```

The default check activates Wine's Whoami. The window check packages
Wine's Notepad and verifies that the returned process owns a visible
foreground window with the expected package identity. It checks message
delivery and client-area hit testing before requesting a normal close.
Both checks wait for Wine to stop and repeat activation in the same prefix.

For UI font changes, run the following check on the staged Arch runtime
with Bubblewrap and the x86-64 MinGW GCC toolchain installed.

```sh
./tools/w4am-font-tests /absolute/path/to/new-build/stage/opt/wine-w4am
```

The check uses a disposable prefix without host fonts. It verifies that
DirectWrite resolves a missing Segoe UI family to Wine's Tahoma and that
a user replacement survives a prefix update.

For Wayland startup changes, run the following check with Bubblewrap,
`wayland-info`, a C++20 compiler, pkg-config and Qt 6 Wayland Compositor
development files installed.

```sh
./tools/w4am-wayland-tests /absolute/path/to/new-build/stage/opt/wine-w4am
```

The test starts an offscreen Qt compositor in a private sandbox. It checks
that Wine's Notepad submits a window buffer and closes normally when the
compositor advertises version 1 of `wl_data_device_manager`. Exit status 77
means the installed Qt version does not offer this protocol configuration.
