# CE Co-op 4 (public beta)

**Four-player online co-op for the Halo: Combat Evolved campaign in Halo: The Master Chief Collection (Steam, PC).**

Stock MCC allows two players in a CE campaign. This mod raises that to four, over the internet, using MCC's own lobby and network session. Each player plays on their own PC, full screen.

> **This is a beta, built to collect logs.** It works well enough to play missions end to end, but it has known bugs (below). Every game writes a detailed log on every PC. When something goes wrong, sending those logs (see [Reporting a bug](#reporting-a-bug)) is the most useful thing you can do.

Not affiliated with or endorsed by Microsoft, Xbox Game Studios, Halo Studios (343 Industries) or Saber Interactive. No game files are included in this repository or its releases.

---

## Status: what works, what doesn't

Tested so far by the author's group on 4 PCs, Halo CE campaign:

| Area | State |
|---|---|
| 4 players join, load and play a mission | works |
| Death and respawn for players 3 and 4 | works |
| Moving on to the next mission (e.g. *Halo* → *Truth and Reconciliation*) | works |
| Save & quit, then resume | works |
| Host's pause/menu screen stops the host's character from moving | **bug**, a fix is in this beta, untested in a real game |
| One player leaving (or crashing) ends the game for everyone | **bug**, a fix is in this beta, untested in a real game |
| Checkpoint/teleport triggers by player 3 or 4 leave the others behind | **known bug**, not fixed yet |
| Player-count UI and script triggers fired only by players 3/4 | not tested yet: reports welcome |
| Long sessions (whole campaign in one sitting) | not tested yet: reports welcome |

## Requirements

- **Steam** version of MCC, build **1.3528.0.0** (Steam build 19905945). The Microsoft Store / Xbox app version is not supported. When MCC updates, the installer will refuse until a new release supports the new build.
- Halo: Combat Evolved installed in MCC.
- Windows 10 or 11, 64-bit.
- **Easy Anti-Cheat must be off.** Launch MCC from Steam and pick *"Play Halo: MCC without anti-cheat"*. Never try to use this, or any mod, with EAC on.
- **Every player** installs the **same release**, and sets the **same party size**.

## Install

1. Download the latest `CE-Coop4-<version>.zip` from [Releases](../../releases) and extract it anywhere.
2. Close MCC completely.
3. Double-click **`Install.cmd`**.
   - It finds MCC through Steam. If it can't, run in PowerShell:
     `.\Install-CeCoop4.ps1 -Action Install -MccRoot 'D:\SteamLibrary\steamapps\common\Halo The Master Chief Collection'`
4. Set the number of players in the game (everyone must use the same number): **`Set-Players-2.cmd`**, **`-3.cmd`** or **`-4.cmd`**. The default is 4.
5. `Status.cmd` should report `"ready": true`.

What the installer changes (and checks with SHA-256 before and after):

| File | Bytes | Change |
|---|---|---|
| `Data\careerdb\careerdb.xml` | 1 | CE campaign lobby allows 4 players instead of 2 |
| `MCC\Binaries\Win64\MCC-Win64-Shipping.exe` | 3 | CE online co-op launch accepts more than 2 players |
| `halo1\halo1.dll` | 13 | co-op player count 4, matchmaking waits for 4, a player-record guard, network idle timeout 300 s |
| `MCC\Binaries\Win64\wtsapi32.dll` | new file | the mod (loaded by MCC; forwards every real `wtsapi32` call to Windows) |

## Uninstall

Close MCC, double-click **`Uninstall.cmd`**. It removes the DLL and puts all 17 bytes back (verified against the original SHA-256). Steam's *Verify integrity of game files* also restores the original files.

## Playing

1. Everyone: launch MCC **without anti-cheat**.
2. The host makes an online Halo CE campaign lobby and invites the others, as in stock 2-player co-op.
3. Start when everyone is in. The game waits up to 45 s for all players to connect.

## Reporting a bug

1. After the game where it went wrong, close MCC.
2. Double-click **`Collect-Logs.cmd`**. It creates `CE-Coop4-logs-<time>.zip` on your Desktop and prints a short summary.
3. [Open an issue](../../issues/new/choose) with the bug template and attach the ZIP.
4. **Ask the other players in that game to do the same**, and attach theirs to the same issue. This is a lockstep game: most bugs only make sense with every PC's log side by side.

Things that help: which player you were (host = player 1), the mission, roughly what time (and your time zone) it happened, and what you saw.

### What the logs contain (and don't)

Logs are in `%LOCALAPPDATA%\MccCoopResearch\CE\Logs`, one `coop4-<UTC time>-<process id>.jsonl` file per MCC start. The newest 40 are kept, and each file stops growing at 256 MB.

They contain: mod version and file hashes, Windows version, CPU count and RAM size, game state (ticks, player slots, network acknowledgements, load/checkpoint events, desync checks every 5 seconds), and engine debug text. If MCC crashes, they record where (module + offset, registers, nearby code addresses).

They do **not** contain: your gamertag, Steam or Xbox ids, IP addresses, PC name, Windows user name or folder paths. The mod never logs them. It also scrubs IP-address-like and id-like text from the engine's debug lines. `Collect-Logs` checks again for your user and PC name before zipping. Nothing is uploaded automatically: you choose what to share.

Details: [docs/LOGGING.md](docs/LOGGING.md).

## Building from source

Needs [Zig 0.15.2](https://ziglang.org/download/) and nothing else.

```powershell
powershell -ExecutionPolicy Bypass -File .\Build.ps1                 # zig.exe on PATH
powershell -ExecutionPolicy Bypass -File .\Build.ps1 -Zig C:\zig\zig.exe
powershell -ExecutionPolicy Bypass -File .\tools\Make-Release.ps1    # build + release ZIP
```

`Build.ps1` runs the logic tests, the full-runtime simulation tests, a proxy/export check, a load test, and the overlay input tests. If you have a patched `halo1.dll`, `-EngineForTest <path>` also tests against the real engine. The output is reproducible: the same source and Zig version give a byte-identical `wtsapi32.dll`, so you can check a release's SHA-256 against your own build.

How the mod works: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md).

## Contributing

Bug reports with logs, fixes and improvements are all welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) first: it has a few hard rules (no game files or game code, nothing that touches anti-cheat or matchmaking, signed-off commits). Everyone taking part follows the [Code of Conduct](CODE_OF_CONDUCT.md). Security problems go through [SECURITY.md](SECURITY.md), not public issues.

## License

[GPL-3.0](LICENSE). If you distribute a modified version, you must publish its source under the same license. Bundled libraries: [MinHook](third_party/minhook/LICENSE.txt) (BSD-2-Clause) and [Dear ImGui](third_party/imgui/LICENSE.txt) (MIT), see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

Halo and Halo: The Master Chief Collection are trademarks of Microsoft Corporation. This project only changes files on your own PC, and only with the reversible byte patches listed above.
