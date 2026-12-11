# Halo 2 live test protocol (experimental)

This is the test plan for live runs of the Halo 2 part of **MCC Co-op 4**. It is written to be followed without any programming knowledge. You are testing an experiment, not playing a finished mod: it may crash, show missing players, or desynchronise. That is useful data - please finish the run sheet and send the logs even when it goes wrong.

Read the [main README](../../README.md) first for what the package does and does not do. Halo 2 is **experimental** and has never been tested in a real game. Halo 2 becomes beta only after at least one successful live 4-PC run.

---

## 0. Before you start

You need:

- **4 PCs** that can run Halo 2 in MCC. Label them **A (host)**, **B**, **C**, **D**.
  Keep those labels for every run, log bundle and note.
- **The same release ZIP on every PC** (same file name and same SHA-256). The current package is `MCC-Coop4-0.8.0-beta.1` (Halo 2 component `0.1.0-dev`). Mixing builds is not supported and there is no automatic peer build check yet.
- Steam MCC **1.3528.0.0** with Halo 2 installed (and Halo: CE installed too, because `Install-Both.cmd` installs both games). **Halo 2: Anniversary is not used** - this mod targets the classic Halo 2 campaign (`halo2.dll`).
- About **2 hours** for the first pass (setup plus three runs). Runs can be split
  over days; keep the labels consistent.
- A way to send files (the log ZIPs) back to the developer.

Rules for every run:

- **MCC must be started with anti-cheat OFF.** In Steam, press Play and choose
  **"Play Halo: MCC without anti-cheat"**. If MCC starts with Easy Anti-Cheat,
  the mod logs `refused` / `anti_cheat_enabled_launch` and does nothing.
- **Never use matchmaking.** Campaign co-op only, private lobby.
- **Fresh mission start**, not an old checkpoint or saved film. No Workshop
  fixes, no AlphaRing, no other mods.
- **Normal difficulty, no skulls, no Iron.** Classic graphics, not Anniversary.
- **All PCs use the same release, the same Halo 2 mode** (observe or coop4) and
  the same number of players. Change mode only while MCC is closed.
- **Restart MCC when switching between Halo CE and Halo 2.** Do not do it in
  one session.
- Do not edit game files, do not delete files from MCC, and do not use Cheat
  Engine/Frida/other tools on MCC. If something breaks, Steam -> MCC ->
  Properties -> Installed Files -> **Verify integrity of game files** repairs it.

### Which mission first, and how long

**Cairo Station** (the first Halo 2 mission), fresh start, Normal, no skulls, classic graphics.

Play until you reach the **first area where you can walk and shoot** (the hangar/first combat space after the opening). That is normally 5-10 minutes. Do not complete the mission and do not use a checkpoint from an earlier run. Cairo Station is chosen because its normal flow has no scripted teleport of player 1, so it shows what the game does natively with extra players. If the opening cutscene or a door prevents players 3-4 from appearing, that itself is a result - stop and collect logs; do not try to force it.

Aim for roughly **15 minutes of play per load**, plus the movement checks below. The whole run can stop earlier if something fails.

---

## 1. Install on every PC (once per release)

Do this on **A, B, C and D**, one PC at a time.

1. **Close MCC completely**, including the tray icon. Check Task Manager for
   `MCC-Win64-Shipping.exe` or `MCCLauncher.exe`.
2. Extract the release ZIP to a normal folder, for example
   `C:\MCC-Coop4\`. Do not run it from inside the ZIP.
3. Double-click **`Status.cmd`** first (read-only). On a clean install it says
   `ready: false` and shows the MCC state. It must **not** say `unknown`,
   `mixed` or `foreign`.
4. Double-click **`Install-Both.cmd`**. Expected:
   - it reports the exe state changing to `ce+h2` and both `MaxPlayers` digits
     patched (`Halo1=4 Halo2=4`);
   - it installs `wtsapi32.dll` and `h2_coop4.dll`;
   - it says the Halo 2 mode was set to `observe` (only if no mode file existed).
5. Run **`Status.cmd`** again. Expected: **`ready: true`**, exe `ce+h2`,
   careerdb `ce+h2`, `Halo1=4 Halo2=4`, `halo1 ce`, `halo2 stock`,
   `wtsapi32` current (CE Co-op 4 `0.7.1-beta.1`), `h2_coop4` current,
   no AlphaRing or foreign-mod conflict, and `H2: ready (mode observe)`.
6. Set the mode for the run:
   - Run 1: `observe` is the default. If needed, double-click
     **`advanced\Set-H2-Mode-Observe.cmd`**.
   - Run 2: double-click **`advanced\Set-H2-Mode-Coop4.cmd`**.
   Each prints the mode and verifies it was written. Re-run `Status.cmd` if you
   are unsure; `mode` must match on every PC.
7. Start MCC **with anti-cheat off** (see below) once, just to confirm the mod
   loads, then close it. Optional: after closing, run `Collect-Logs.cmd` and
   confirm the ZIP contains a recent Halo 2 log. This "smoke test" does not need
   to join a game.

**Refusals:** the installer deliberately refuses if AlphaRing or another
`wtsapi32.dll` is already in MCC, or if a different `h2_coop4.dll` is present.
Do not delete foreign files to get around it. Uninstall that mod (or move its
file away as its own instructions say) and try again. The new installer
recognises and replaces older CE Co-op 4 proxies; upgrade them with
`Install-Both.cmd`, not with the old kit's `Uninstall.cmd`. Send the exact
Status/Install output if you are stuck.

### Starting MCC without anti-cheat

1. In Steam, open your Library and select **Halo: The Master Chief Collection**.
2. Press **Play** and choose **"Play Halo: MCC without anti-cheat"** (the exact
   wording varies slightly by Steam version; it is the option that mentions
   anti-cheat being disabled).
3. MCC may ask once more; choose the anti-cheat-disabled option.
4. Do not use the normal Play entry. If MCC was already running with EAC,
   close it completely and start again.

If you only see a normal Play button, right-click MCC in Steam -> **Properties**
-> **General** -> **Launch Options** and add `-no-eac`, then start MCC. The mod
checks for that flag and logs a refusal if it is missing.

---

## 2. Run 1 - observe baseline, 2 PCs (A + B)

**Goal:** make a normal two-player Halo 2 campaign session while the mod only
watches, so we can see which native code paths MCC actually uses. Nothing about
extra players is enabled in this run.

Both PCs:

1. Confirm `Status.cmd` says **`H2 ready`**, **`mode: observe`** and
   `ready: true`.
2. Close MCC if open; start MCC **without anti-cheat** on A and B.
3. A: Halo 2 -> Campaign -> Co-op lobby, Normal. B: join A's lobby (or A invites
   B). There must be exactly **2 players**.
4. Start **Cairo Station**, fresh, classic graphics.
5. Play to the first walkable/shooting area. Keep it short: about 10-15 minutes,
   no mission completion.
6. Movement check, in the starting area:
   - A moves alone for **10 seconds** while B stands still. B says whether A's
     character moved.
   - B moves alone for **10 seconds** while A stands still. A says whether B's
     character moved.
   - Both move around for **60 seconds**. Confirm on both screens that each
     player controls their own character.
7. Note on both PCs: which character you control (Master Chief / Arbiter),
   whether the other player's character looks correct, and any stutter, freeze,
   "out of sync" message or disconnect.
8. Quit to the MCC menu normally, then close MCC from the menu.
9. On **both** PCs run **`Collect-Logs.cmd`**. Rename the Desktop ZIP:
   `A-run1-observe.zip`, `B-run1-observe.zip`. Do not skip this even if the run
   was perfect.

If MCC shows a mode/version mismatch or A/B cannot see each other in the lobby,
stop, collect the logs from both PCs and report it; do not try random fixes.

---

## 3. Run 2 - coop4, 3 players (A + B + C), then 4 (A + B + C + D)

**Goal:** see whether the guarded capacity changes let 3, then 4, players join
one campaign lobby and each receive a controllable character.

### 3a. Three players

All three PCs:

1. Confirm `Status.cmd` says **`H2 ready`**, **`mode: coop4`** and
   `ready: true`.
2. Close MCC completely; start it again without anti-cheat (the mode is read
   when the engine loads).
3. A creates a Halo 2 Campaign co-op lobby, Normal. **Invite B and C before
   launching the mission**, so all three are in the lobby at once. If the lobby
   will not hold three, or C is refused, write down the exact on-screen text
   and time, then collect logs - this is one of the main things we are testing.
4. Start **Cairo Station**, fresh, classic graphics, every PC the same mission
   and settings.
5. **Wait up to 120 seconds** after the load for all three characters to become
   controllable. Do not wait longer and do not try to "fix" it by reloading
   repeatedly; a timeout is a result to report.
6. Write down what each PC sees: number of characters, who controls whom,
   whether player 3 is missing, invisible, frozen or standing idle.
7. Movement check, in the first safe area:
   - A moves alone for **10 seconds**; B and C watch and say what moved.
   - B moves alone for 10 seconds; A and C watch.
   - C moves alone for 10 seconds; A and B watch.
   - All three move for **60 seconds**, staying in the same area.
   - On every PC, confirm whose character moved and whether it was smooth.
8. If the game reports "out of sync", freezes, or a player drops: stop moving,
   leave the game running for **20 seconds** (so the log can record the stall),
   then quit normally if possible. If it is truly frozen, close it with Task
   Manager and write "forced close" plus the time.
9. Quit to the menu and close MCC normally. On **all three** PCs run
   **`Collect-Logs.cmd`**; rename `A-run2a-coop4-3p.zip`,
   `B-run2a-coop4-3p.zip`, `C-run2a-coop4-3p.zip`.

### 3b. Four players

All four PCs:

1. Confirm `Status.cmd` still says **`H2 ready`**, **`mode: coop4`** and
   `ready: true` (D must also be installed from the same release).
2. Close MCC; start it again without anti-cheat on A, B, C and D.
3. A creates the campaign lobby, Normal, and invites B, C and D **before**
   launching. If the lobby holds only three, record the exact message.
4. Start **Cairo Station**, fresh, classic graphics, same settings everywhere.
5. Wait up to **120 seconds** for all four characters to be controllable.
6. Record what each PC sees: four distinct characters? which player controls
   which? any missing/invisible/idle character?
7. Movement check:
   - A alone 10 s; B, C, D watch.
   - B alone 10 s; A, C, D watch.
   - C alone 10 s; A, B, D watch.
   - D alone 10 s; A, B, C watch.
   - All four move for **60 seconds** in the first area.
   A run only counts if every PC confirms all four characters move correctly.
8. Fault handling is the same as 3a: stop, wait 20 seconds, quit normally if
   possible, otherwise force-close and note it.
9. Close MCC. On **all four** PCs run **`Collect-Logs.cmd`**; rename
   `A-run2b-coop4-4p.zip`, `B-run2b-coop4-4p.zip`, and so on.

### Optional follow-up (only if time allows)

With all four still installed and MCC closed, repeat a fresh Cairo Station load
once to test re-entry. The combined package has both games installed; do not
uninstall Halo CE or Halo 2 in the middle of a run. Any reciprocal uninstall or
CE coexistence check is a separate maintainer task, only if the lead asks for
it.

---

## 4. If it hangs, freezes or crashes

1. **Stop pressing buttons.** Note the PC label, local time, what was on screen,
   and the last thing that happened (lobby join, mission load, first movement,
   etc.).
2. If the game is still responding, **leave it running for 20 seconds**. The
   mod records a heartbeat every 10 seconds; this gives it a chance to write
   the stall/heartbeat and any last events.
3. Try to quit through the game menu. If the window is frozen, use Task Manager
   -> end `MCC-Win64-Shipping.exe` (or "End task" on MCC). Write "forced close".
4. **Do not uninstall, reinstall or delete logs yet.** Run `Collect-Logs.cmd`
   on that PC first. Then restart the PC (or at least MCC) before trying again.
5. If MCC itself gives a crash dialog, take a photo/screenshot of it and include
   it with the logs. Do not send a memory dump unless the developer asks.
6. A missing `process_exit` line at the end of a log is expected after a forced
   close; it does not mean the log is useless.

Retry policy: one clean retry per stage. If the same stage fails twice the same
way, stop and report; do not spend the session repeating it.

---

## 5. Collecting and sending logs

The mod writes JSONL logs to
`%LOCALAPPDATA%\MccCoopResearch\H2\Logs\h2coop4-<UTC>-<pid>.jsonl`. CE logs are
separate, in `%LOCALAPPDATA%\MccCoopResearch\CE\Logs`. Do not open or edit them;
`Collect-Logs.cmd` does the work:

1. Close MCC first (the current log is flushed on a normal exit).
2. Double-click **`Collect-Logs.cmd`**. It reads the newest logs from the last
   24 hours (at most 6 of each game), replaces your Windows user name and PC
   name with `<redacted>`, and writes **`MCC-Coop4-logs-<UTC>.zip`** on your
   Desktop. The ZIP can contain both CE and Halo 2 logs from that PC.
3. Rename it with the PC label and run, for example
   `C-run2a-coop4-3p.zip`.
4. Run it on **every PC after every run**, including runs that seemed fine and
   runs where MCC crashed. One ZIP per PC per run.
   The ZIP may also contain logs from earlier runs on that PC (it takes the
   newest files). That is fine; the timestamps identify them.
5. Send all ZIPs for a run together with:
   - the run sheet below (copy/paste it into your message),
   - the exact text of any error/refusal dialog,
   - the rough times (local) of lobby join, mission load and any freeze.
6. Keep the ZIPs until the developer confirms they arrived.

The log collector's `summary.txt` includes the installer status, package and
component versions, CE party size, Halo 2 mode, MCC file states and a digest of
each log. It does **not** include your Windows user name, PC name, IP address or
Steam/Xbox IDs. In-game player names/aliases may still appear; send the ZIPs
privately to the developer, not to a public issue, until they have been
reviewed.

### Run sheet (copy for each run)

| Field | Value |
|---|---|
| Package / release | MCC-Coop4-<version> |
| Run / stage | 1 observe / 2a coop4 3p / 2b coop4 4p |
| Date and local time | |
| PCs present (A/B/C/D) | |
| Mode on every PC | observe / coop4 |
| MCC build | 1.3528.0.0 |
| Lobby result (2/3/4 players) | |
| Mission + fresh start? | Cairo Station, fresh / other |
| Time to controllable (s) | |
| Characters seen per PC | A: / B: / C: / D: |
| Movement checks passed? | yes/no, which player failed |
| Any OOS/freeze/crash? | |
| Log ZIPs attached | A: / B: / C: / D: |
| Notes (exact dialogs, times) | |

---

## 6. What we are checking

You do not need to answer these yourself; the logs and your notes are the
evidence. Hook names and log fields are described in
[docs/h2/LOGGING.md](LOGGING.md).

| # | Question | What the runs should show | Where to see it |
|---|---|---|---|
| 1 | Does MCC online use the native capacity/launch code, or a different session/roster path? | In run 1 (observe, 2 players) the logs should show whether the native launch checks (N0/N1/N4) and session/admission records are reached at all. Two PCs playing while native peers says 1 means a separate path is involved. | Run 1 logs (`N1_hit`, `N4_hit`, `obs_admission`, `obs_parameters`) |
| 2 | Do the exe patches B1-B3 admit 3/4 players and populate descriptors everywhere? | Run 2a/2b: the lobby actually holds 3 then 4, and each PC's log shows the extra identities/descriptors. A lobby refusal or a missing descriptor is the answer for that stage. | Lobby result + run 2 logs (`obs_descriptor`, `obs_property`) |
| 3 | Do extra players get controllable units at a fresh load? | Each PC sees 3 (then 4) distinct characters, one controlled locally, and can move them. Missing/invisible/idle units are a spawn/ownership result, not a networking pass. | Your notes + `obs_spawn`/`obs_units` lines |
| 4 | Which transport runs, and does native fan-out/ack cover all PCs? | Every PC sees every other PC's movement; the logs show updates being received and applied, not just sent. One client receiving updates but another not is a transport result. | Movement checks + `obs_actions`/`obs_update`/`obs_apply_oos` |
| 5 | Do native out-of-sync/time/random checks work with four peers? | No native OOS message in a clean 60-second four-player movement test; if OOS appears, the log records the first mismatch/stall. Local interpolation differences alone are not OOS. | Game message + `oos`/`det_failure`/`obs_apply_oos`/`tick` |
| 6 | Does the mod install early enough, and does pinning survive re-entry? | The log shows hooks ready before the relevant calls, and an optional second fresh load behaves the same. | `halo2_loaded`, `m1_ready`, `hook_first_hit`; optional follow-up |
| 7 | Do both games coexist on the real install? | These runs exercise the combined CE+H2 install. A clean `Status.cmd`, no CE refusal, and both games starting after an MCC restart is the expected evidence. Reciprocal uninstall is a separate check. | Status output + startup logs |

Stop conditions for a successful pass: all expected PCs joined; each PC sees
the expected number of distinct characters; each PC can move its own character
and sees all others move; no native OOS; logs from every PC cover the whole
run. A mission completion, checkpoint, death/revert, vehicle or late join is
**not** required and is outside this test.

If a stage fails, that is the expected outcome of an experiment. Do not try
speculative workarounds (editing files, mode/count combinations, extra patches
or "fix" tools). A clean failed run with complete logs is more useful than a
messy retry.

---

## 7. Quick troubleshooting

| Symptom | What to do |
|---|---|
| `Status.cmd` says `ready: false` | Run `Install-Both.cmd` again and read the first error. Send the full output. |
| Installer refuses, naming an old CE Co-op 4 proxy | Run `Install-Both.cmd` to upgrade it. Do not use the old kit's `Uninstall.cmd`. |
| Installer refuses, naming AlphaRing or a foreign `wtsapi32.dll` | Remove/disable that mod as its own instructions say; do not delete files blindly. |
| Installer refuses a foreign `h2_coop4.dll` | Move the other file away, then retry. |
| `SHA256SUMS.txt` mismatch | The ZIP is corrupt or was edited. Re-extract the exact release ZIP; do not install. |
| MCC starts but no Halo 2 log appears | Halo 2 is not installed, the mode is `off`, or MCC was launched with anti-cheat on. Check `Status.cmd`, run `advanced\Set-H2-Mode-Observe.cmd`, and start MCC without anti-cheat. |
| `Collect-Logs.cmd` says no logs in 24 h | MCC was not run with this build on that PC, or the clock is wrong. Check the log folder and try `-Hours 72` as the script suggests. |
| Lobby shows only 2 players / third player refused | Record the exact dialog and time, collect logs, stop. This is a Q2 result; do not use other mods to force it. |
| A player is missing/invisible/idle after load | Wait no more than 120 s total, note exactly what you see on each PC, collect logs, stop. This is a Q3 result. |
| `out of sync` / freeze | Stop movement, wait 20 s, quit or force-close, collect logs. This is a Q5 result. |
| Halo CE or Halo 2 behaves oddly after switching | Close MCC completely, then start it again. Same-session switching is not supported. |
| MCC won't start after a crash | Close it, reboot the PC, start again without anti-cheat. If it persists, Steam -> Verify integrity of game files, then reinstall the mod. |

Do not test on the real MCC install with EAC on, do not use matchmaking, and do
not share a test build publicly. Halo 2 is an experiment.
