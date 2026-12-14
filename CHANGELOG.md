# Changelog

MCC Co-op 4 is one package with two runtimes. The package version is the
release/ZIP version; component versions are shown by `Status.cmd`, in the logs
and in this file. Halo 2 is experimental.

## Unreleased

### Halo: CE

### Halo 2 (experimental)

### Installer and packaging

### Build, CI and docs

## 0.8.2-beta.1 — 2026-12-15

**Package:** 0.8.2-beta.1 (beta) · **CE:** 0.7.3-beta.1 (beta) · **H2:** 0.1.0-dev (experimental)

### Halo: CE

- Fixed: at a level change one player could be left on the first frame of the
  next level's opening cutscene for good (their input still worked, the picture
  never moved, and reloading the checkpoint did not help), or end up one tick
  out of step and stop at a later checkpoint. If that player's PC started
  loading the next level late, its finished level could consume the next
  level's first input record. A client now leaves the input queue alone from the
  moment the level ends until its own load of the next level starts. The host
  ran no extra tick there either.
- Changed: on The Pillar of Autumn a player who dies after the pistols are
  handed out now respawns with the same pistol. The level's own co-op respawn
  loadout is empty (stock Halo CE brings respawning players back unarmed on
  this level only). A revert to before the armory restores stock behaviour.
- Added: the first crash inside the Halo CE engine writes one minidump next to
  the logs (`coop4-crash-*.dmp`, newest three kept). It is for the crash some
  players hit when leaving or restarting a game (`halo1+0x189953`), which the
  log alone cannot pin. The dump holds game memory, so `Collect-Logs` never
  includes it: share it by hand only if asked.

### Installer and packaging

- The 0.7.2-beta.1 runtime is recognised as an older build and upgraded in place.

## 0.8.1-beta.1 — 2026-12-15

**Package:** 0.8.1-beta.1 (beta) · **CE:** 0.7.2-beta.1 (beta) · **H2:** 0.1.0-dev (experimental)

### Halo: CE

- Fixed: with 3 or 4 players the host could be left frozen at the start of
  The Pillar of Autumn (able to look around but not move, even after a
  checkpoint). The level scripts' `(players)` list is the player table in
  reverse (the engine's list add prepends), so `player0` is the last player to
  join, not the host. The mod assumed the opposite, so its "do the same to the
  extra players" hooks never ran, and the cutscene's unsuspend reached player 3
  instead of the host. The mod now reads players in the scripts' order, which
  also makes the extra-player handling for teleports, suspends, vehicle seats
  and starting equipment work as designed on every level.

### Installer and packaging

- The 0.7.1-beta.1 runtime is recognised as an older build and upgraded in place.

## 0.8.0-beta.1 — 2026-12-11

**Package:** 0.8.0-beta.1 (beta) · **CE:** 0.7.1-beta.1 (beta) · **H2:** 0.1.0-dev (experimental)

First combined release: one ZIP, one installer, two games.

### Halo: CE

- The CE runtime accepts the MCC executable in the `CE` or `CE+H2` state and
  logs which one it found, so Halo CE and Halo 2 can be installed together.
  Gameplay is unchanged from 0.7.0.
- One installer now handles upgrades from CE 0.6.x and 0.7.0 builds in place.
- The installer and runtime still control CE party size with the same
  `%LOCALAPPDATA%\MccCoopResearch\CE\coop4-players.txt` file.

### Halo 2 (experimental)

- First combined package. The Halo 2 runtime is experimental: it has never been
  tested in a real game and does not reliably give players 3 and 4 a
  controllable character.
- Halo 2 is off unless installed with `Install-Both.cmd` (or
  `advanced\Install-H2-Only.cmd`), and starts in `observe` mode, which only
  writes logs. `coop4` is a separate explicit choice.
- Strict `off` / `observe` / `coop4` mode parsing. A missing or malformed
  `h2coop4.cfg` means off, and `h2_coop4.dll` is not loaded at all.
- `wtsapi32.dll` loads `h2_coop4.dll` only when the runtime is installed, the
  mode is `observe` or `coop4`, and MCC was launched with anti-cheat off.
- The Halo 2 runtime verifies the exact stock `halo2.dll` hash and the supported
  MCC executable/careerdb states before installing hooks. `halo2.dll` is never
  modified on disk.
- Observation hooks record session, descriptor, action, update, spawn and
  out-of-sync data in both modes. `coop4` adds a guarded capacity experiment
  behind caller/scope checks and a single rollback-safe transaction.
- Unloading `halo2.dll` now stops the runtime and requires an MCC restart; the
  old unload path could leave stale M1 state.
- The `dsound.dll` proxy is removed. An identifiable old H2 0.1.0-dev
  `dsound.dll` is replaced or removed; foreign audio proxies are left alone.

### Installer and packaging

- `Install-MccCoop4.ps1` replaces the CE-only installer and the old H2
  installer: `Install`, `Uninstall`, `Status`, `SetPlayers` and `SetH2Mode`,
  with `-Games CE|H2|Both`.
- `Install.cmd` installs CE only; `Install-Both.cmd` adds experimental Halo 2;
  `advanced\` holds H2-only install, per-game uninstall and the H2 mode
  switches. `Uninstall.cmd` removes both games.
- The installer recognises Stock, CE, H2 and CE+H2 MCC states, patches only the
  bytes each game owns, and can remove either game without touching the other.
  Failed transactions roll back byte-exactly.
- One log collector for both games (`Collect-Logs.cmd` /
  `Collect-MccCoop4Logs.ps1`); the ZIP is now `MCC-Coop4-logs-<UTC>.zip`.
- Release ZIPs contain both DLLs, `SHA256SUMS.txt`, `build-info.json`, the
  package scripts and the licenses, with forward-slash entry names and
  deterministic timestamps.

### Build, CI and docs

- One root `Build.ps1` builds `wtsapi32.dll` and `h2_coop4.dll` and runs the CE
  and Halo 2 offline tests. The unified installer has its own offline suite in
  `tests/installer/Test-MccInstaller.ps1`.
- `tools\Make-Release.ps1` builds the deterministic `MCC-Coop4-0.8.0-beta.1`
  ZIP and checks it for private paths.
- Halo 2 user docs moved to `docs/h2/`; added an installer-compatible test
  protocol, logging reference and how-it-works page.
- Issue templates now ask which game, the package version and the Halo 2 mode;
  added a Halo 2 live test report template.

### Known limitations

- Halo 2 players 3–4 may not spawn, may lack a controllable character, and do
  not get mission-script fixes (teleports, vehicles, cutscenes, transitions).
- Halo 2 has no overlay and no automatic peer build check.
- Expect Halo 2 crashes and desync; the logs are the deliverable.
- MCC must be restarted when switching between Halo CE and Halo 2.
- CE's checkpoint/teleport bug for players 3/4 is still open, and the 0.7.0 menu
  and disconnect fixes remain untested in a real game.

## 0.7.0-beta.1 — first public beta

First public release, built to collect logs from testers.

- **Logging:** every line gets `log_seq` and `log_ms`. Lines are written by a background thread, never on the game thread. Each log is capped at 256 MB and the newest 40 are kept. New `system_info` header with hashes, Windows build, CPUs and RAM. New `exception` crash records (module + offset, registers, stack code addresses). New `process_exit` marker, and refusals now carry the actual `halo1.dll` hash. Engine debug text is scrubbed of IP- and id-like strings.
- **Installer:** one script for Steam MCC 1.3528.0.0. It patches 1 `careerdb.xml` byte, 3 `MCC-Win64-Shipping.exe` bytes and 13 `halo1.dll` bytes, with SHA-256 checks before and after; the patches are fully reversible. It also has Status, Uninstall and SetPlayers.
- **Log collector:** `Collect-Logs.cmd` writes a ZIP and a summary for GitHub issues.
- **Gameplay:** same as private test build 0.6.2: the host menu blocks the host's movement in the networked tick record, a player whose connection closes is dropped after 1 s instead of stalling everyone, and session-loss attribution is logged. Both fixes are untested in a real game.
