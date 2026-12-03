# Reference repositories

External projects are cloned into `references/<name>/` for study only.
Those clones are **git-ignored** (`references/*/`) and are never pushed to
Story-Inside. Never change their `origin` remotes and never push to them.

If code from a reference is ever incorporated into BISR, record the exact
source file, commit and license here and in `THIRD_PARTY_NOTICES.md`.

| Name | URL | Commit | License | Purpose | Incorporated code? |
|------|-----|--------|---------|---------|--------------------|
| _none cloned yet_ | | | | | |

To add one:

```bash
git clone <url> references/<name>
git -C references/<name> rev-parse HEAD   # record this hash above
```
