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
- Branches: `develop` for ongoing work; merge to `main` only for a verified release milestone.
- `port/` is derived from DenisTRW/bis-recomp (GPL-3.0-only). Keep upstream
  attribution; note BISR changes in comments ("BISR:") and CHANGELOG.md.
- The Windows app is `src/launcher/` (logic in `core.cpp`, unit-tested; window in
  `win32_main.cpp`). Bundled tools are pinned in `scripts/windows_tools.json`
  (official URLs + SHA-256 only; never invent either).
- New runtime source files must also go into `scripts/smoke_test_package.py`.
- New runtime source files must be added to all three build paths:
  `port/recomp/runtime/run_pc.bat`, `run_boot.bat` and `port/recomp/setup_game.py`
  (and `cmake/port.cmake`).
- Never claim a game feature works unless it was run with the real ROM; say
  "unit-tested" or "untested in game" otherwise.
