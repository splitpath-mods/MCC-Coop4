## What this changes

<!-- One or two sentences. Link the issue it fixes, e.g. "Fixes #12". -->

Components touched (tick all that apply):

- [ ] Halo: CE runtime
- [ ] Halo 2 runtime (experimental)
- [ ] Installer / package
- [ ] Build / CI
- [ ] Docs only

## How it was tested

<!-- .\Build.ps1 builds both DLLs and runs all offline tests. For netcode,
     timing or game-state changes: how many PCs, which game, which mission,
     how long, plus the Collect-Logs ZIPs from every player.
     For Halo 2 engine changes: offline tests pass, and live 4-PC status is
     either "not run" or "run (logs attached)". -->

## Checklist

- [ ] Every commit is signed off (`git commit -s`), see [CONTRIBUTING.md](../CONTRIBUTING.md#signing-off-your-commits-dco)
- [ ] No game files, game code or decompiled/disassembled game listings are added or linked
- [ ] Nothing here bypasses anti-cheat or works in matchmaking
- [ ] Halo 2 engine work stays observe-first: no forced spawn or teleport, no mission-script dumps
- [ ] For Halo 2 engine changes: offline tests pass, and the live 4-PC status is stated above (not run / run with logs)
- [ ] New log fields contain no personal data, and are documented in `docs/LOGGING.md` (CE) or `docs/h2/LOGGING.md` (Halo 2)
- [ ] `CHANGELOG.md` has a line under **Unreleased**, in the right component section (if behaviour changed)
- [ ] If a shipped DLL hash changed, I recorded the old and new SHA-256 and why
- [ ] No files from `work/`, `build/`, or private research notes are included
- [ ] AI-assisted parts, if any, are named below and I have reviewed them

<!-- AI assistance (if any): -->
