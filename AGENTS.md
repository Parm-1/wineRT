# Working on wineRT

wineRT is a downstream Wine fork. Start with [the implementation guide](documentation/winert-implementation.md)
and [the source index](llms.txt). Read [CONTRIBUTING.md](CONTRIBUTING.md)
for build commands, reporting guidance and test expectations.

## Before making changes

- Check the current branch, remote tips and full worktree status. Preserve
  unrelated changes. Use [VERSION](VERSION) to identify the upstream base.
- Treat `main` as the integration baseline. Clean compatibility work continues
  on `candidate/http-content-headers`. Direct, focused commits are allowed
  there. Coordinate merges to `main` with the maintainer.
- Leave archival tags fixed. Keep other worktrees, research environments,
  installed runtimes and existing profiles untouched. Treat supplied
  experimental patches and validation records as read-only evidence.

## Implementation and verification

Check existing Wine code and tests before adding an API. Reproduce the
failure with a generic fixture, then implement the smallest supported
behavior in the owning module. Keep temporary tracing, application-specific
workarounds and private configuration out of Wine.

Run tests on isolated systems with disposable prefixes and virtual displays.
Do not mount personal profiles, host display, clipboard, GPU or audio devices
into test containers. Keep proprietary files, credentials and raw logs out
of commits and reports.

Record the source revision, build and package hashes, loaded modules, backend,
test scope and known failures. Keep native Windows observations, focused
Wine tests and full package results separate. See [validation scope](documentation/w4am-verified-fixes.md).
A successful build alone cannot establish application compatibility.

Preserve upstream attribution and licensing. Public releases, changes to
repository visibility and publication of packages require explicit owner
approval.
