# Project state

_Last updated: 2026-12-03_

## Repository

- Official repository: https://github.com/KarimTV15/Story-Inside
  (SSH: `git@github.com:KarimTV15/Story-Inside.git`)
- `origin` currently uses HTTPS in the cloud development container (SSH is not
  available there). Either URL points at the same repository.
- Base commit: `5016906` "Initial commit" on `main` (preserved, untouched).
- Current development branch: `claude/vigilant-bardeen-05jbjx`
  (the planned `develop` branch has not been created yet).

## Commit status

| Status | Value |
|--------|-------|
| LOCAL COMMIT | `4d10929` build: add project foundation (plus this state update) |
| PUSHED | **No.** Push on 2026-12-03 failed: HTTP 403, Claude GitHub App has no access to KarimTV15/Story-Inside. Latest pushed commit is still `5016906`. |
| CI VERIFIED | not yet — no GitHub Actions run confirmed |
| RELEASED | none |

## Build status

- Linux (GCC 13, Ninja, `-Werror`): builds; 11/11 unit tests pass (local).
- Windows / macOS: not verified yet; awaiting CI.

## Gameplay milestone

None. Nothing is playable. Current work is project foundation only.

## Outstanding items

- Choose a project license (no LICENSE file yet).
- Fix GitHub access (connect GitHub / install the Claude GitHub App), then push.
- Decide whether to create `develop` from this branch and merge to `main`.
- Identify reference projects (e.g. an existing bis-recomp effort) and record
  their exact URLs and commits in `references/REFERENCES.md`.
- Confirm the supported ROM revision (game code + version) using
  `bisr-rominfo` on a legally owned dump.
- Next code milestone: ROM filesystem (FNT/FAT) and overlay table parsing.
