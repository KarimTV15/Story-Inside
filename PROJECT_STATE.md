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
| LOCAL COMMIT | none pending — local branch matches origin |
| PUSHED | Yes. `4d10929` (foundation) and `7c4c35e` pushed 2026-12-03 to `claude/vigilant-bardeen-05jbjx`, plus this state update. |
| CI VERIFIED | Yes for `5f5b76f`: [run 47164421620](https://github.com/KarimTV15/Story-Inside/actions/runs/47164421620) passed on Windows, Linux, macOS and the prohibited-data check. |
| RELEASED | none |

## Build status

- Linux (GCC 13, Ninja, `-Werror`): builds; 11/11 unit tests pass (local).
- Windows (MSVC), macOS (AppleClang), Linux: build + unit tests pass in GitHub Actions.

## Gameplay milestone

None. Nothing is playable. Current work is project foundation only.

## Outstanding items

- Choose a project license (no LICENSE file yet).
- Decide whether to create `develop` from this branch and merge to `main`.
- Identify reference projects (e.g. an existing bis-recomp effort) and record
  their exact URLs and commits in `references/REFERENCES.md`.
- Confirm the supported ROM revision (game code + version) using
  `bisr-rominfo` on a legally owned dump.
- Next code milestone: ROM filesystem (FNT/FAT) and overlay table parsing.
