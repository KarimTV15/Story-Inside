# Roadmap

Milestones are goals, not claims. "Upstream" means it works in bis-recomp
according to its own README; "untested in game" means implemented and
unit-tested but not yet run with the real ROM.

| Area | Status |
|---|---|
| Boot, intro, title, file select | Upstream |
| New game, opening scene, walking and talking | Upstream |
| Sound and music | Upstream (no vibrato/portamento yet) |
| Touch screen (mouse, controller cursor) | BISR, untested in game |
| Microphone | BISR, untested in game |
| Controller support | BISR, untested in game |
| Runtime on Linux/macOS | BISR: builds, unit tests pass; full game build there not yet scripted |
| ROM identification tool | BISR, tested |
| Battles | Not verified. Needs a play test to find what breaks |
| Saving and loading in game | Upstream has a save-file backend (`--save`); in-game save/load not verified |
| Full playthrough | Not started |
| Linux/macOS game build (setup script) | Not started |

## Proposed releases

| Version | Milestone |
|---|---|
| v0.1.0 | Native Windows build from your own ROM, with touch, mic and controller verified in game |
| v0.2.0 | Battles verified |
| v0.3.0 | In-game save/load verified |
| v0.5.0 | First playable: start to first major story point |
| v1.0.0 | Stable Windows release, full playthrough |
