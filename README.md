# MCC Co-op 4 (public beta)

**Four-player online campaign co-op for Halo: Combat Evolved and classic Halo 2 in Halo: The Master Chief Collection (Steam, PC).** One ZIP, one installer.

Stock MCC allows two players in a campaign. This package raises that to four, over the internet, using MCC's own lobby and network session. Each player plays on their own PC, full screen.

**Quick start:** everyone in the group downloads the **same** ZIP, closes MCC, runs `Install.cmd` (Halo CE) and the same `Set-Players-N.cmd`, then launches MCC *without anti-cheat*. Anyone can host: the host makes an online campaign lobby and invites the others. There is no separate host or client build.

> **Halo 2 is experimental.** It has never been tested in a real game. It is off unless you install it with `Install-Both.cmd`, and it starts in **observe** mode, which only writes logs. Everything about Halo 2 here may crash, desync, or fail to give players 3 and 4 a controllable character. Logs are the deliverable.

> **Halo: CE is a beta, built to collect logs.** It works well enough to play missions end to end, but it has known bugs (below). Every game writes a detailed log on every PC. When something goes wrong, sending those logs (see [Reporting a bug](#reporting-a-bug)) is the most useful thing you can do.

Not affiliated with or endorsed by Microsoft, Xbox Game Studios, Halo Studios (343 Industries) or Saber Interactive. No game files are included in this repository or its releases.

---

## Status: what works, what doesn't

| Game | State | What you get |
|---|---|---|
| Halo: CE | **Beta** | 4 players play missions end to end; known bugs; logs wanted |
| Halo 2 (classic) | **Experimental** | Lobby/roster capacity plus a guarded engine experiment; players 3–4 are not fully supported; expect crashes and desync |

### Halo: CE (beta)

Tested so far by the author's group on 4 PCs, Halo CE campaign:

| Area | State |
|---|---|
| 4 players join, load and play a mission | works |
| Death and respawn for players 3 and 4 | works |
| Moving on to the next mission (e.g. *Halo* → *Truth and Reconciliation*) | works |
| Save & quit, then resume | works |
| Host's pause/menu screen stops the host's character from moving | **bug**, fix included since 0.7.0, not yet confirmed in a real game |
| One player leaving (or crashing) ends the game for everyone | **bug**, fix included since 0.7.0, not yet confirmed in a real game |
| Checkpoint/teleport triggers by player 3 or 4 leave the others behind | **known bug**, not fixed yet |
| Player-count UI and script triggers fired only by players 3/4 | not tested yet: reports welcome |
| Long sessions (whole campaign in one sitting) | not tested yet: reports welcome |

### Halo 2 (classic, experimental)

- **Never tested in-game.** The runtime, mode handling, engine checks and a guarded capacity experiment are implemented, but no live 4-PC mission has been played.
- Installed only when you run **`Install-Both.cmd`** (or `advanced\Install-H2-Only.cmd`). It starts in **observe** mode: hooks only record what the game does and change nothing.
- `advanced\Set-H2-Mode-Coop4.cmd` enables the guarded experiment. Players 3 and 4 are not fully supported: they may not spawn, may have no controllable character, and do not get mission-script fixes (teleports, vehicles, cutscenes, transitions).
- No in-game overlay and no automatic peer build check yet.
- Halo 2: Anniversary is not used; this targets the classic campaign (`halo2.dll`).
- Halo 2 becomes beta only after at least one successful live 4-PC run.

## Requirements

- **Steam** version of MCC, build **1.3528.0.0** (Steam build 19905945). The Microsoft Store / Xbox app version is not supported. When MCC updates, the installer will refuse until a new release supports the new build.
- The MCC game(s) you want to mod: Halo: Combat Evolved and/or Halo 2 installed in MCC.
- Windows 10 or 11, 64-bit.
- **Easy Anti-Cheat must be off.** Launch MCC from Steam and pick *"Play Halo: MCC without anti-cheat"*. Never try to use this, or any mod, with EAC on.
- **Every player** installs the **same release**, sets the **same party size** (CE), and uses the **same mode** (Halo 2).

## Install

1. Download the latest `MCC-Coop4-<version>.zip` from [Releases](../../releases) and extract it anywhere. (The first published release (currently 0.8.2-beta.1) will follow after a play test; until then, [build it from source](#building-from-source) or take the ZIP from a passing [build run](../../actions/workflows/build.yml).)
2. Close MCC completely.
3. Double-click **`Install.cmd`** for Halo CE only, or **`Install-Both.cmd`** for CE plus experimental Halo 2.
   - They find MCC through Steam. If they can't, run in PowerShell:
     `.\Install-MccCoop4.ps1 -Action Install -Games CE -McCRoot 'D:\SteamLibrary\steamapps\common\Halo The Master Chief Collection'` (use `-Games Both` for CE + H2).
4. Run **`Status.cmd`**. Every component you installed must report ready:
   - CE only: `ce.ready: true`;
   - CE + H2: `ce.ready: true` and `h2.ready: true`.
5. CE: set the number of players in the game (everyone must use the same number): **`Set-Players-2.cmd`**, **`-3.cmd`** or **`-4.cmd`**. The default is 4.
6. Halo 2: choose the mode (everyone must use the same mode). `Install-Both.cmd` writes **observe**; use `advanced\Set-H2-Mode-Observe.cmd`, `advanced\Set-H2-Mode-Coop4.cmd` or `advanced\Set-H2-Mode-Off.cmd` to change it while MCC is closed.
7. **Restart MCC when switching between Halo CE and Halo 2.** Same-session switching is not supported in this release.

**Upgrading from CE 0.6.x or 0.7.0:** close MCC and run the new **`Install.cmd`** (or `Install-Both.cmd`). The installer recognises the old proxy and replaces it. **Do not run the old kit's `Uninstall.cmd` over a combined install**; it does not know about the Halo 2 files. Uninstall with the new kit's `Uninstall.cmd` if you want to start clean.

### What the installer changes

Every change is to your own files, is checked with SHA-256 before and after, and is reversible.

| Game | File | Bytes | Change |
|---|---|---|---|
| CE | `Data\careerdb\careerdb.xml` | 1 | Halo 1 Campaign `MaxPlayers` 2 → 4 |
| CE | `MCC\Binaries\Win64\MCC-Win64-Shipping.exe` | 3 | CE launch path accepts more than 2 players |
| CE | `halo1\halo1.dll` | 13 | co-op player count, matchmaking wait, a player-record guard, network idle timeout 300 s |
| H2 | `Data\careerdb\careerdb.xml` | 1 | Halo 2 Campaign `MaxPlayers` 2 → 4 |
| H2 | `MCC\Binaries\Win64\MCC-Win64-Shipping.exe` | 3 | H2 launch path accepts more than 2 players |
| Both | `MCC\Binaries\Win64\wtsapi32.dll` | new file | CE proxy/runtime, and the optional Halo 2 loader |
| H2 | `MCC\Binaries\Win64\h2_coop4.dll` | new file | Halo 2 runtime experiment |

`halo2.dll` is **never modified**. The installer also removes an old H2 0.1.0-dev `dsound.dll` loader that it can identify; this package does not use `dsound.dll`.

## Playing

### Halo: CE

1. Everyone: launch MCC **without anti-cheat**.
2. The host makes an online Halo CE campaign lobby and invites the others, as in stock 2-player co-op.
3. Start when everyone is in. The game waits up to 45 s for all players to connect.

### Halo 2 (experimental)

Follow [docs/h2/TESTING.md](docs/h2/TESTING.md). Start with **Cairo Station**, fresh, Normal, classic graphics, on every PC. Use the same release and the same Halo 2 mode everywhere, and keep the session short. Collect logs after every run, including runs that fail.

## Uninstall

Close MCC and double-click **`Uninstall.cmd`**. It removes both games' bytes and this package's DLLs, verified against the original SHA-256. To remove one game only, use `advanced\Uninstall-CE.cmd` or `advanced\Uninstall-H2.cmd`. Logs and settings are kept. Steam's *Verify integrity of game files* also restores the original files.

## Reporting a bug

1. After the game where it went wrong, close MCC.
2. Double-click **`Collect-Logs.cmd`**. It creates `MCC-Coop4-logs-<time>.zip` on your Desktop and prints a short summary. It includes CE and Halo 2 logs.
3. [Open an issue](../../issues/new/choose) with the bug template and attach the ZIP. For a structured Halo 2 test session, use the **Halo 2 live test report** template instead.
4. **Ask the other players in that game to do the same**, and attach theirs to the same issue. This is a lockstep game: most bugs only make sense with every PC's log side by side.

Things that help: which game you were playing, which player you were (host = player 1), the mission, roughly what time (and your time zone) it happened, and what you saw.

### What the logs contain (and don't)

CE logs are in `%LOCALAPPDATA%\MccCoopResearch\CE\Logs`, one `coop4-<UTC time>-<process id>.jsonl` file per MCC start. Halo 2 logs are in `%LOCALAPPDATA%\MccCoopResearch\H2\Logs`, one `h2coop4-<UTC time>-<process id>.jsonl` per MCC start with Halo 2 enabled. The newest 40 of each are kept, and each file stops growing at 256 MB.

They contain: mod and package versions and file hashes, Windows version, CPU count and RAM size, game state (ticks, player slots, network acknowledgements, load/checkpoint events, desync checks), and engine debug text. If MCC crashes, they record where (module + offset, registers, nearby code addresses). Halo 2 logs add the loader decisions, mode, runtime state and observation-hook counters.

They do **not** contain: your gamertag, Steam or Xbox ids, IP addresses, PC name, Windows user name or folder paths. The mod never logs them. It also scrubs IP-address-like and id-like text from the engine's debug lines. `Collect-Logs` checks again for your user and PC name before zipping. Nothing is uploaded automatically: you choose what to share.

Details: [docs/LOGGING.md](docs/LOGGING.md) (CE) and [docs/h2/LOGGING.md](docs/h2/LOGGING.md) (Halo 2).

## How it works

The mod is one proxy DLL, `wtsapi32.dll`, that MCC loads from its own folder; every real `wtsapi32` call is forwarded to the Windows copy. It contains the CE runtime and a small, independent Halo 2 loader.

- **Halo CE:** the runtime checks that MCC and `halo1.dll` are the exact supported builds (SHA-256), that anti-cheat is off, and that every code location it will touch still holds the expected bytes. It then installs function hooks with MinHook, plus the bytes the installer applied, inside `halo1.dll`. It accepts the MCC executable in the CE or CE+H2 state, so both games can be installed at once.
- **Halo 2:** `wtsapi32.dll` loads `h2_coop4.dll` only when the Halo 2 runtime is installed, the mode file says `observe` or `coop4`, and MCC was started with anti-cheat off. `h2_coop4.dll` then waits for `halo2.dll`, checks its exact stock SHA-256, and installs observation hooks (observe) or the guarded capacity experiment (coop4). It never writes to `halo2.dll` on disk.

How the CE side works: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md). Halo 2: [docs/h2/HOW-IT-WORKS.md](docs/h2/HOW-IT-WORKS.md).

## Compatibility and conflicts

- **AlphaRing** also installs a `wtsapi32.dll`. It conflicts with this package; the installer refuses to overwrite it. Uninstall AlphaRing first.
- Any other mod that ships a `wtsapi32.dll` is refused for the same reason. This package will not overwrite an unidentified WTS module.
- A foreign `dsound.dll` (for example DSOAL) is left alone. Only an identifiable old H2 Co-op 4 loader is replaced or removed.
- MCC must be closed while installing, uninstalling or changing settings.
- Steam *Verify integrity of game files* restores stock MCC; run the installer again afterwards.
- This is for private campaign co-op only. Do not use it in matchmaking, and never with anti-cheat on.

## Building from source

Needs [Zig 0.15.2](https://ziglang.org/download/) and nothing else.

```powershell
powershell -ExecutionPolicy Bypass -File .\Build.ps1                 # zig.exe on PATH
powershell -ExecutionPolicy Bypass -File .\Build.ps1 -Zig C:\zig\zig.exe
powershell -ExecutionPolicy Bypass -File .\tools\Make-Release.ps1    # build + release ZIP
```

`Build.ps1` builds both DLLs and runs all CE and Halo 2 offline tests: logic, full-runtime simulation, proxy/export checks, load tests, overlay input and the combined-policy tests. `-EngineForTest <patched halo1.dll>` and `-Halo2ForTest <stock halo2.dll>` add optional tests against real engine images. Output is `build\release\wtsapi32.dll`, `h2_coop4.dll`, `SHA256SUMS.txt` and `build-info.json`. The unified installer has its own offline suite:

```powershell
powershell -ExecutionPolicy Bypass -File .\tests\installer\Test-MccInstaller.ps1
```

The DLLs are reproducible: the same source and Zig version give byte-identical files, so you can check a release's SHA-256 against your own build.

## Contributing

Bug reports with logs, fixes and improvements are all welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) first: it has a few hard rules (no game files or game code, nothing that touches anti-cheat or matchmaking, signed-off commits). Everyone taking part follows the [Code of Conduct](CODE_OF_CONDUCT.md). Security problems go through [SECURITY.md](SECURITY.md), not public issues.

## License

[GPL-3.0](LICENSE). If you distribute a modified version, you must publish its source under the same license. Bundled libraries: [MinHook](third_party/minhook/LICENSE.txt) (BSD-2-Clause, used in both DLLs) and [Dear ImGui](third_party/imgui/LICENSE.txt) (MIT, used in `wtsapi32.dll`), see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

Halo, Halo 2 and Halo: The Master Chief Collection are trademarks of Microsoft Corporation. This project only changes files on your own PC, and only with the reversible byte patches listed above.
