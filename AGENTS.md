# Clean distribution source

This repository owns the independent Wine source reconstruction, builds,
packaging and validation. The separate frontier research task owns ongoing
experiments. Do not use that task for joint planning, reviews, routine status
bookkeeping, publication or runtime scheduling.

The user authorized a one-way verified-fix handoff on 2026-10-24. Follow the
canonical `documentation/w4am-verified-fixes.md` on local branch
`integration/distribution-20261022` (read with `git show` from either worktree).
At a verified milestone, update that index and send the frontier owner one
compact source/evidence-bound notice so matching defects are not rediscovered.
This narrow exception includes setup/intake confirmation; it does not transfer
writers, replace the lab runtime, enable subagents or turn the two owners into
a planning/review loop. Build-only work is not a verified fix. The lab owner
records applicability and actual loaded-runtime verification in the lab's
existing records; this owner never marks an entry fixed in the lab by inference.

Use frozen research source and evidence as read-only inputs. Do not change the
frontier checkout, lab, running processes, profiles or installed runtime.
Reconstruct focused changes here against the pinned Wine base; an experimental
runtime advancing does not establish production correctness.

Keep validation self-contained: dedicated containers or test machines, private
Wine prefixes and virtual displays, with no host display, clipboard, audio,
GPU or personal-profile mounts. Bound resource use. Do not infer isolation from
a different desktop workspace or from an empty process listing.

Follow the source/change policy and evidence boundaries in
[documentation/w4am-distribution.md](documentation/w4am-distribution.md).
Preserve upstream attribution and licenses. Exclude proprietary payloads and
credentials. Keep failures and unverified behavior explicit. Public release
requires a complete, reviewable candidate and final user approval.
