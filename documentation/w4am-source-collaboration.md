# Private W4AM Wine source collaboration

`Parm-1/wine-uwp` is the shared private home for Wine compatibility source.
Keep both this repository and the Apple Music application repository private.

## Branch roles

- `main` is the reproducible engineering baseline. Do not merge lab work into
  it without distribution-owner coordination and the required review.
- `lab/wine-11.22-parity` carries isolated frontier development. Continue from
  the existing lab worktree, preserve all uncommitted work, and inventory the
  full dirty state before staging.
- Use focused successor branches only for coherent changes ready for a draft
  pull request. Preserve a bisectable history.

Before editing, verify local and remote `main`, the remote lab branch, the
current branch, and the complete worktree status. Do not reset, replace, or
clean unrelated lab changes.

## Checkpoints and pull requests

Commit one attributable Wine fix with its focused regression test or exact
target observation. Push source-only lab checkpoints to the private lab branch.
Never use a broad add command in the mixed lab worktree.

For a coherent integration candidate, open a draft pull request against
`main`. Record the exact tested commit and distinguish:

- focused generic source validation;
- isolated lab-only Apple Music observations;
- packaged-runtime results; and
- missing source, dependencies, target coverage, and independent review.

Coordinate with the distribution owner before merging into `main`. A successful
lab run, source build, draft pull request, or green check does not by itself
establish a packaged or release result.

## Repository ownership

Keep Wine implementations and generic Wine fixtures here. Keep Apple-specific
setup, package acquisition, launcher, profile, release, and user documentation
in `Parm-1/apple-music-on-linux`. Leave general MSIX deployment work with the
Wine MSIX Installer owner.

Do not commit vendor binaries, credentials, private profiles, native fonts,
screenshots, symbols, package payloads, or raw traces. Retain exact private
evidence locally, run GUI validation on an isolated test desktop, and keep
runtime and release boundaries explicit.
