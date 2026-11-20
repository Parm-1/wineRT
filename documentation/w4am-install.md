# Arch Linux preview guide

The x86-64 preview provides the Wine runtime, a managed profile launcher,
and the direct Wine wrappers. It does not yet provide a qualified Apple
Music setup. The Apple app, its frameworks, and account sign-in are
outside the preview package.

## Build from source

Use a full Git checkout at the exact distribution commit listed with the
preview. Install Git, the archive tools and rootless Podman. Packaging also
requires Python 3.12 or later.

From the clean checkout, recover the pinned Wine release tag before
building. The helper verifies the exact annotated tag object and fetches
it from WineHQ if your checkout lacks it. Use new output directories
outside the checkout for the build and package.

```sh
./tools/w4am-fetch-wine-tag &&
./tools/w4am-build /absolute/path/to/new-build 2 &&
./tools/w4am-package /absolute/path/to/new-build /absolute/path/to/new-package-output
```

The build uses the SDK recipe and pinned package list under
`tools/w4am-sdk`. The packager requires the matching SDK image recorded
by the completed build, verifies the sealed source and binary inputs, and
builds the Arch package without network access. Keep the corresponding
source archive, checksum manifest, dependency record, `PKGBUILD` and
build metadata with the binary package.

## Install a preview

Use a fully updated Arch system and the source and checksum from an
authenticated package record. Install the exact verified Arch package
with Pacman so the system's package trust policy and dependencies apply.
The following placeholders identify values supplied by that record.

```sh
package='./wine-w4am-candidate-VERSION-x86_64.pkg.tar.zst'
package_sha256='EXPECTED_SHA256_FROM_AUTHENTICATED_RELEASE_RECORD'
printf '%s  %s\n' "$package_sha256" "$package" |
    sha256sum --check --strict - &&
    sudo pacman -U "$package"
```

The package installs the runtime under `/opt/wine-w4am`. Start Wine
using one of the commands below.

## Run the managed preview

Open **Wine W4AM (Managed)** to launch Wine Configuration. You can also
run `wine-w4am-managed WINDOWS_PROGRAM [ARG ...]`. Use an absolute path
for files outside the profile. A systemd user manager with cgroup v2
task accounting is required.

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

The managed preview supports same-release reopens. A different release,
an unfamiliar existing prefix, or a damaged runtime requires recovery
before launch. Managed migration and rollback are still under
development.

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
identifies Apple Music. The full setup requires verified acquisition of
the app and its dependencies, a supported signed install path, and
validation of sign-in, session persistence and audio playback. These
steps are outside this Wine preview.

### Stage x64 framework dependencies

For a private setup test with Apple Music 1.1792.39941.0, run this
from the source checkout with Python 3.12 or later and curl installed.
Use a new output path in an existing private directory.

```sh
./tools/w4am-fetch-vclibs /path/to/private-directory/AppleMusicFrameworks.zip
```

The tool downloads the pinned Microsoft WinGet dependency archive and
checks its SHA-256 and the exact x64 members for VCLibs 14.0.33519.0 and
VCLibs UWPDesktop 14.0.33728.0. It leaves the verified ZIP at the
requested path. Use `--from-file /path/to/previous-download.zip` to
apply the same checks to a local copy.

Keep the ZIP outside the source checkout. This step stages framework
inputs for later signature validation and signed deployment. Apple
Music acquisition and installation remain outside this preview.
