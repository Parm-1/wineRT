# Arch Linux preview guide

The x86-64 preview provides the Wine runtime, a managed profile launcher,
and the direct Wine wrappers. It does not yet provide a qualified Apple
Music setup. The Apple app, its frameworks, and account sign-in are
outside the preview package.

## Build from source

Use a full Git clone of [wineRT](https://github.com/Parm-1/wineRT).
Check out the revision you want to test and record `git rev-parse HEAD`.
The build uses Git history to check the upstream base. GitHub's automatic
ZIP files and source tarballs omit this history.

Install Git, tar, gzip, coreutils, rootless Podman and Python 3.12 or
later. Run the build and packager as your regular user. Verify your
Podman setup before starting.

```sh
test "$(podman info --format '{{.Host.Security.Rootless}}')" = true
```

From the clean checkout, recover the pinned Wine release tag before
building. The helper verifies the exact annotated tag object and fetches
it from WineHQ if your checkout lacks it. Use new output directories
outside the checkout for the build and package.

```sh
./tools/w4am-fetch-wine-tag &&
./tools/w4am-build /absolute/path/to/new-build 2 &&
./tools/w4am-package /absolute/path/to/new-build /absolute/path/to/new-package-output
```

A cold SDK build needs network access to fetch the pinned Arch base
image and packages. The Wine compile and Arch packaging run offline.
The packager uses the exact local SDK image recorded by
`tools/w4am-build` and verifies its sealed build inputs. Package on
the same machine before removing that image. Keep the corresponding
source archive, checksum manifest, dependency record, `PKGBUILD` and
build metadata with the binary package.

## Install a preview

The following steps apply to a locally built package or an authenticated
preview supplied separately. This guide does not announce a binary release.
Use a fully updated x86-64 Arch Linux test system and keep your existing
Pacman signature policy. If it rejects an unsigned package, stop.

Pacman resolves the declared Linux dependencies using installed packages
and your configured Arch repositories. If your repositories cannot
satisfy a dependency or shared-library version, stop and resolve the
repository mismatch before installing. The Wine package does not contain
Apple Music or Microsoft frameworks.

Substitute the package path and expected SHA-256 from your own build
manifest or an authenticated release record. Verify your local build with
`(cd /absolute/path/to/new-package-output && sha256sum --strict --check SHA256SUMS)`.

```sh
package='./wine-w4am-candidate-VERSION-x86_64.pkg.tar.zst'
package_sha256='EXPECTED_SHA256_FROM_AUTHENTICATED_RELEASE_RECORD'
printf '%s  %s\n' "$package_sha256" "$package" |
    sha256sum --check --strict - &&
    sudo pacman -U "$package"
```

Check the installed package identity and files.

```sh
pacman -Q wine-w4am-candidate
pacman -Qkk wine-w4am-candidate
wine-w4am --version
```

The package installs Wine under `/opt/wine-w4am`. Its
`share/doc/wine-w4am` directory contains `build-info.txt`, the license
and notices, and `source.tar.gz` with the matching `source.sha256`.
To check the installed source archive, run:

```sh
(cd /opt/wine-w4am/share/doc/wine-w4am && sha256sum --strict --check source.sha256)
```

Keep the exact archive and authenticated checksum for any package you
may need to reinstall.

## Run the managed preview

Open **Wine W4AM (Managed)** to launch Wine Configuration. You can also
run `wine-w4am-managed WINDOWS_PROGRAM [ARG ...]`. Use an absolute path
for files outside the profile. A systemd user manager with cgroup v2
task accounting is required.

To launch a full-trust Windows app already registered in the managed
profile, pass its exact application user model ID (AUMID):

```sh
wine-w4am-managed --app-id 'PACKAGE_FAMILY!APPLICATION_ID'
```

The command requests normal activation without app arguments. The app
runs in the same managed session as other Windows programs. This option
requires an existing registration. The owned full-trust test app
validated the activation route on the prior preview. The integrated
command still needs an installed-package check. Apple Music setup
and launch are outside that test.

First activation creates a private managed profile and a matching
runtime under `wine-w4am-managed` in your absolute `XDG_DATA_HOME` or
`$HOME/.local/share`. Reserve room for an extra runtime copy and the
profile. A repeat launch reopens the same pair. Direct access to files
through Wine's host drive mappings uses the host files.

Close the application normally and let the launcher return before
changing the package. A second managed launch is refused while the
service still owns a process. The service status and session output are
available through these commands.

```sh
systemctl --user show --property=ActiveState --value wine-w4am-managed.service
journalctl --user -u wine-w4am-managed.service
```

## Recover a managed profile after a package change

Managed profiles are paired with a particular Wine package release.
An upgrade to a different release can cause the launcher to refuse the
existing profile. Only specific predecessor packages support migration.
Keep the previous package and a backup before upgrading.

1. Close the application and wait for the launcher to return. Use the
   status and journal commands above to confirm the managed session has
   ended. Keep the managed profile directory intact.
2. Back up the closed `wine-w4am-managed` directory and locate the exact
   package that last opened it successfully.
3. Use [Install a preview](#install-a-preview) to verify and reinstall
   that package. Open the managed launcher again with the same
   `XDG_DATA_HOME` and confirm your saved profile is available.

Reinstalling the prior release was verified with a synthetic profile.
If the launcher reports unknown data or the prior package is unavailable,
preserve the profile and record the launcher output for recovery.

## Update or roll back a direct Wine profile

The `wine-w4am` and `wineserver-w4am` wrappers default to
`$XDG_DATA_HOME/wine-w4am` for an absolute data directory, or
`$HOME/.local/share/wine-w4am` otherwise. An explicit `WINEPREFIX`
selects another prefix.

1. Close applications in that profile normally and run
   `wineserver-w4am -w` with the same prefix selection. Back up the
   closed prefix and keep the previous package and its authenticated
   checksum.
2. Follow [Install a preview](#install-a-preview) with the new
   package and checksum. Pacman upgrades the installed runtime.
3. To roll back, close Wine again and repeat the same verified
   Pacman installation with the earlier package. If the earlier
   runtime needs its original prefix, restore the matching backup
   to a separate directory and select it with `WINEPREFIX`.

## Remove the preview

Close the profile and wait for its Wine server as described above.
For a managed session, close the application normally and wait for
the launcher to return.

```sh
sudo pacman -R wine-w4am-candidate
```

The prefixes and managed runtime data stay in your home directory.
Keep any data you want to recover private.

## Apple Music

The [official Microsoft Store listing](https://apps.microsoft.com/detail/9pfhdd62mxs1)
identifies Apple Music. The preview can verify and stage the pinned
installer inputs for a private setup test. Signed installation under
Wine, sign-in, session persistence and playback are still open.

### Check the graphics driver

If a window opens but stays blank, check the renderer in the same test
environment as Wine. On X11, `glxinfo -B` from Arch's `mesa-utils` shows
the OpenGL renderer. For Vulkan, `vulkaninfo --summary` from `vulkan-tools`
lists the devices available to the loader. Record the driver and version.

In an isolated X11 test without GPU access, `7d6e1b7` drew content with
Mesa's software Vulkan driver (`vulkan-swrast`) but showed a single color
with only OpenGL available. A focused test of the adapter changes through
`4f0ed50` drew content with Mesa's llvmpipe and no Vulkan driver. Check
again after a repaint. Include the Wine revision, display backend, renderer
and whether the image survived the repaint in a bug report.

### Stage the pinned Apple Music bundle

Use a new output file in an existing private directory that supports
hard links. The helper checks the exact size and SHA-256 for version
1.1792.39941.0 before publishing the file. To stage a local original:

```sh
w4am-fetch-apple /path/to/private-directory/AppleMusic.msixbundle \
    --from-file /path/to/original.msixbundle
```

For a fresh temporary link to that exact Microsoft delivery object,
pass the link through standard input. In Bash:

```bash
read -rs apple_url
printf '%s\n' "$apple_url" | w4am-fetch-apple \
    /path/to/private-directory/AppleMusic.msixbundle --from-url-stdin
unset apple_url
```

The helper accepts the pinned Microsoft object without redirects.
The independently pinned hash applies to both HTTP and HTTPS
delivery. HTTPS uses normal certificate validation. Keep the output
private and outside package artifacts. This step acquires the bundle
for subsequent signed deployment.

### Stage x64 framework dependencies

For a private setup test with Apple Music 1.1792.39941.0, run the helper
as your regular user. Use a new output directory inside an existing
private directory.

```sh
w4am-fetch-vclibs --extract /path/to/private-directory/AppleMusicFrameworks
```

In a source checkout, run `./tools/w4am-fetch-vclibs` with the same
arguments. The checkout command needs Python 3.12 or later, and the
download requires curl.

The tool downloads the pinned Microsoft WinGet dependency archive, checks
its SHA-256, and stages the original x64 APPX files for VCLibs 14.0.33519.0
and VCLibs UWPDesktop 14.0.33728.0 together. Add
`--from-file /path/to/previous-download.zip` to use a local archive.
For ZIP output, omit `--extract` and give a new ZIP filename in a
directory that supports hard links.

Keep the APPX files and ZIP outside the source checkout and package
artifacts. This step stages framework inputs for later signature
validation and signed deployment.

### Prepare a private Apple Music program directory

Use a new destination in an existing private directory. As your regular
user, pass your original Apple Music 1.1792.39941.0 Microsoft Store
bundle to prepare its x64 program files offline:

```sh
w4am-prepare-apple /path/to/original.msixbundle /path/to/private/AppleMusic
```

The command checks the exact bundle size and SHA-256 before reading its
x64 app package. It uses a temporary copy of the bundle in the destination's
parent directory, so allow space for both the bundle and the program files.

You can also pass a copy of the Apple Music program directory from your
Windows installation. This input supports x64 versions 1.1540.23042.0
and 1.1792.39941.0. Include the original `AppxBlockMap.xml` and
`AppxSignature.p7x` alongside the program files.

```sh
w4am-prepare-apple /path/to/copied/AppleMusic /path/to/private/AppleMusic
```

Both inputs use the pinned release metadata and verify each program file
listed in the block map. Store the output privately and keep the Microsoft
framework packages available separately. The command copies only the
declared program files and the two original metadata files. Registration,
sign-in and playback require separate runtime validation.
