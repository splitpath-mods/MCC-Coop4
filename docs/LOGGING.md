# Halo CE log format (beta, `log_format` 2)

This page describes the Halo CE runtime's log. Halo 2 writes its own log; see
[Halo 2 logging](h2/LOGGING.md). `Collect-Logs.cmd` collects both.

One file per MCC start: `%LOCALAPPDATA%\MccCoopResearch\CE\Logs\coop4-<UTC start>-<pid>.jsonl`.
Every line is one JSON object with an `event` field. A background thread writes the lines, so the game thread never waits on the disk. Each line also gets:

- `log_seq`: line number in this process, starting at 1. A gap means lines were dropped (the in-memory queue was full). A `log_dropped` line reports the running total.
- `log_ms`: milliseconds since the log was opened. Many events also carry `ms`, which is Windows uptime and is comparable between logs from the same PC.

Limits: 256 MB per file (then one `log_cap_reached` line), and the newest 40 files are kept.

## Reading a log

| Event | Meaning |
|---|---|
| `coop4_start` | first line: mod version, flavor, pid |
| `system_info` | mod/MCC SHA-256, `mcc_supported`, Windows build, CPUs, RAM, Steam install, anti-cheat-off launch flag, UTC start time |
| `refused` | the mod disabled itself: `reason` says why (MCC not patched/updated, anti-cheat on, unsupported `halo1.dll` with its `actual` hash) |
| `coop4_ready` | hooks installed, the mod is active |
| `party_size` | the configured number of players |
| `engine_state` | error code, quit flag, ready, player count, host flag, session present, `role` (this PC's player slot, 0 = host) |
| `launch_state`, `mm_*`, `assign_*` | joining and starting a game |
| `load_coop*`, `ready_reset`, `level_edge`, `level_dequeue`, `clients_ready` | level loads |
| `canary` | every 150 ticks (5 s): tick, RNG and a player-state digest. The same tick must show the same values on every PC; the first mismatch is where a desync began |
| `rec_code` | checkpoint restore / revert records |
| `members_connected`, `client_dropped`, `dest_retarget`, `session_change` | players connecting, leaving and being dropped |
| `session_callback` | MCC reported the session lost (error 8), with the calling module and the state at that moment |
| `menu_*`, `overlay_*` | the in-game menu and its input blocking |
| `script_follow`, `follow_probe`, `lethal_*`, `revert_seen` | campaign-script handling for players 3 and 4 (teleports, kill volumes, reverts) |
| `sim_stalled`, `event_flag_stuck`, `object_slots_low` | the simulation stopped advancing, or engine limits were reached |
| `mp_log` | MCC/engine debug text (the shipping game compiles it out; the mod captures it). Scrubbed of IP-like and id-like text |
| `heartbeat`, `stats` | every 10 s: counters and simulation cost |
| `exception` | a CPU fault was seen (first chance, at most 16 per run): code, `at` (`halo1+0x…`, `mcc+0x…`, `coop4+0x…` or a raw address), fault address, registers, code addresses found on the stack. Some first-chance faults are handled by the game and are harmless; the last one before a log ends without `process_exit` is usually the crash |
| `process_exit` | MCC closed normally. A log that does not end with this line ended in a crash or a forced close |

## Comparing logs from one game

Put every player's log from the same game in one folder and run:

```
python tools/Compare-CeCoop4Canary.py <log1> <log2> [<log3> <log4>]
```

It lines up the `canary` events by map and tick, and reports the first one that differs.

## Privacy

The mod never writes gamertags, Steam/Xbox ids, IP addresses, PC or Windows user names, or folder paths. In `mp_log` text, which comes from the engine, IPv4 addresses become `x.x.x.x`, digit runs of 15 or more become `#`, and the folder name after `Users\` becomes `*`. `Collect-MccCoop4Logs.ps1` also replaces this PC's user name and computer name, wherever they appear, before zipping.
