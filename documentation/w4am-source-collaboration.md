# Private W4AM Wine source collaboration

`Parm-1/wineRT` is the shared private home for Wine compatibility source.
Keep both this repository and the Apple Music application repository private.

## Clean-source parity

The wineRT maintainer owns clean Wine implementations and regression coverage.
For each lab result, first compare the existing code and tests with the
experimental source, its prerequisites and the observed failure. Reuse an
existing implementation when the controls agree. Otherwise isolate the
missing API behavior, reproduce it with a generic test and validate the
smallest maintainable change. Record native Windows observations separately
from Wine results and identify the loaded build in each comparison.

The lab owns frontier research and live application testing, including
account state, rendering, playback, stability and performance. Use its
published evidence for these checks. Leave its worktree, runtime and
profiles untouched. Distribution retains its package and release duties.
Record source decisions and remaining gaps in the project records for
asynchronous review. Release authority and account custody are unchanged.

## Branch roles

- `main` is the reproducible engineering baseline. Do not merge lab work into
  it without distribution-owner coordination and the required review.
- `candidate/http-content-headers` carries clean parity work. Direct commits
  are permitted there. Preserve a bisectable history.
- The lab owns its local `lab/wine-11.22-parity` worktree and any uncommitted
  experiments. The GitHub archive captures only the published checkpoint.

Before editing, verify the current branch, its remote tip, the `main`
baseline and the complete worktree status. For historical lab comparisons,
verify the archive tag against the checkpoint below. Leave the lab worktree
and its local branch unchanged.

## Archived GitHub branches

The following tags preserve the last published tips as of 2026-12-29.

| Tag | Checkpoint | Disposition |
| --- | --- | --- |
| `archive/2026-12-29/lab/wine-11.22-parity` | `aeae9ae3b36b` | All published commits were already reachable from `main`. |
| `archive/2026-12-29/codex/w4am-r601-d2d-rect-fastpath` | `aebc352719f3` | Candidate commit `06713be1c721` adapts the rectangle optimization. Touching figures retain general triangulation to avoid gaps and overdraw under transforms. |

The Direct2D branch also contained a standby notification experiment
(`8da116e72c07`). Keep the measured WNF subscription denial from
`7f0bcdc76883` and the architecture restriction from `32593cf73d13`.
Merging the archived branch wholesale would reintroduce a conflicting
subscription implementation.

## Checkpoints and pull requests

Commit one attributable Wine fix with its focused regression test or exact
target observation. Use the lab's sealed evidence for new handoffs. Keep
the archive tags fixed and do not recreate the retired GitHub branches.

Pull requests are optional for candidate work. Record the exact tested
commit and distinguish the following results.

- Focused generic source validation
- Isolated lab-only Apple Music observations
- Packaged-runtime results
- Missing source, dependencies, target coverage and independent review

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

## HTTP activation comparison, 2026-12-28

R3179p is integrated in `2b2f3949a1ada511234e94d0fa52ff25d2b95a58`
and present in both the engineering baseline and the candidate. The
private reference patch on 21ee6f8 with the R2648p prerequisites has
SHA-256 `4ad6efa67022c6ec26cf8c1bf8339406524a286756659b015bf5d76dcbe0353e`.
The clean implementation registers the runtime class and routes factory
activation through the existing content headers constructor. The lab's
R3182p control returned 0x80040111 with registration alone.

One x64 probe ran in a multithreaded apartment on native Windows and
in fresh prefixes for both packaged Wine builds. The following results
apply to `Windows.Web.Http.Headers.HttpContentHeaderCollection`.

| Target | RoGetActivationFactory | Factory activation | RoActivateInstance |
| --- | --- | --- | --- |
| Wine 21ee6f871bef | 0x80040154 | Unavailable | 0x80040154 |
| Wine f08d195b27e2 | S_OK | S_OK | S_OK |
| Windows 11 build 10.0.26300.0 | S_OK | S_OK | S_OK |

On both passing targets the first instance exposed the requested
`IHttpContentHeaderCollection` interface and exact runtime class name.
Two live instances from the same factory had distinct addresses.
`HttpBaseProtocolFilter` passed as a control on all three targets.
Probe SHA-256 was
`993678fc069b0f7db527b91643e2af6a427fb6570a4efb92e58b9d53de1d470f`.

The extended `windows.web:http` test in
`13593d57c092fb411bbb6e3879870456daa27d8c` reported two failures
on the predecessor and passed all 21 checks on f08d195. The test was
built separately against the packaged source. The private evidence
manifest `http.SHA256SUMS` has SHA-256
`ffe7a145fd559179183b8058a85516f7033609661cb034eb469137d072596eaf`.
These checks cover activation only. The separate offline Windows
package-context probe stopped before reporting its process identity.
No package-scoped class registration change follows from that run.
