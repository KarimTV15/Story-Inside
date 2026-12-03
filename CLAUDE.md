# CLAUDE.md — working rules for this repository

- Official remote: `KarimTV15/Story-Inside` (`origin`). It is the only push target.
- Never commit ROMs, extracted assets, ROM-derived generated code, BIOS/firmware,
  saves, CodeWarrior/`license.dat`, or credentials. Run
  `scripts/check-no-rom-data.sh` before committing.
- Reference projects live in `references/<name>/` (git-ignored). Never change
  their remotes or push to them. Record URL + commit in `references/REFERENCES.md`.
- Never force-push, delete remote branches, or rewrite published history.
- Build: `cmake -S . -B build && cmake --build build --parallel 2 && ctest --test-dir build`.
- Unit tests must use synthetic fixtures; ROM-dependent tests must not run in CI.
- After each meaningful milestone: build, test, commit, push, update PROJECT_STATE.md.
- In PROJECT_STATE.md always distinguish LOCAL COMMIT / PUSHED / CI VERIFIED / RELEASED.
