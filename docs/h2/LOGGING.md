# Halo 2 logging (experimental)

Halo 2 logs are written by `h2_coop4.dll`, the experimental runtime in MCC Co-op 4. They exist to answer one question: what does the Halo 2 engine actually do when 3 or 4 players are in a campaign session? Offline success does not establish four-player co-op.

`h2_coop4.dll` is only loaded when Halo 2 is installed and the mode is `observe` or `coop4`. In `off` mode (or with a missing/malformed mode file) there is no Halo 2 log at all. The loader decisions are logged by the CE proxy `wtsapi32.dll` in the CE log (`%LOCALAPPDATA%\MccCoopResearch\CE\Logs`).

## Location, format and limits

Logs: `%LOCALAPPDATA%\MccCoopResearch\H2\Logs\h2coop4-<UTC>-<pid>.jsonl`.
One JSON object per line. `event` selects the schema below. Normal asynchronous
records also have `log_seq` (writer sequence) and `log_ms` (milliseconds since
logger start). Early synchronous records and raw loss/cap notices can lack them.
Sequence gaps and `log_dropped` indicate lost records. The writer has two 2 MiB
buffers, drains about every 100 ms, caps a file at 256 MiB, and keeps 40 logs.
Payloads over 1,021 bytes are dropped, so arrays are split into separate events.

Observation hooks run in **observe and coop4**. Each has eight full samples,
then at most one full sample per five seconds while being called. The worker
also reports each hook's counter at five-second intervals, including zero hits
or hooks that stopped firing. Counters contain the most recent argument/result
values; their accompanying detail events are sampled when emitted. N0/N1/N4
verbose diagnostics and stack traces have the same first-eight/five-second
policy (their periodic detail is on the next hit). `tick` runs at most once per
second from the existing 100 ms loader worker, without a new engine hook.
`obs_total` and `m1_hook_totals` give exit totals. Exit observation totals are
best effort if another thread owns the observation lock during process teardown.

All new game-memory reads validate overflow, committed/readable ranges and
page protections, then use ReadProcessMemory to tolerate mapping races. A
failed numeric read is `-1`; a failed pointer read is zero. Valid 32-bit native
sentinels such as `0xffffffff` appear as 4294967295. Eight-byte values use signed
64-bit decimal representation and preserve the native bits; pointers use hex
strings. Data is an observation, not an atomic simulation snapshot. A failed
codec can leave partial fields, which remain identifiable by its `result`.
Machine/player identities are opaque numeric engine identifiers, never names.

## Hook identifiers and arguments

`obs_hit` / `obs_counter`: `id`, cumulative `hits`, `a`, `b`, `c` (hex argument
values), `result` (native byte/dword, zero for void). On-hit records additionally
have `caller_rva` relative to halo2.dll; external callers use the all-ones
sentinel. Worker counters omit caller_rva. `obs_total`: `id`, `hits`.

| id | RVA | a / b / c | result and sample point |
|---|---|---|---|
| M1-ADM | 86B590 | session / join request / 0 | admission result, after original |
| M1-PROP | 4C9170 | container / client id / shared-property pointer | inserted id, after original |
| M1-DESC | 6A5DE0 | 0 / 0 / 0 | void, descriptor/global state after creation |
| M1-PALLOC | 69D2C0 | requested index / descriptor / 0 | allocated datum handle, after original |
| M1-MODE | 866570 | flags / 0 / 0 | void, after original |
| M1-WINIT | 88C540 | world / mode argument / third argument | void, after original; fourth/fifth arguments forwarded unchanged |
| M1-PROTO | 86ED80 | session / 0 / 0 | protocol return, after original |
| M1-ASER | 8B9770 | writer / opaque / actions | void, before original |
| M1-ADESER | 8B9580 | reader / opaque / actions | native byte result, after original |
| M1-USER | 8ACD10 | writer / update body / 0 | void, before original |
| M1-UDESER | 8ACA80 | reader / update body / 0 | native byte result, after original |
| M1-APPLY | 8671E0 | 0 / 0 / 0 | void, after original |
| M1-PSER | 8B8030 | writer / opaque / parameters | void, before original |
| M1-PDESER | 8B6850 | reader / opaque / parameters | native byte result, after original |
| M1-ADV | 88A590 | session/world / applied update / 0 | void, after original increments next-update |
| M1-SPAWN | 69E580 | player datum index / 0 / old unit | native byte result, after original |
| M1-BIND | 69E2A0 | player datum index / requested unit / old unit | void, after original |
| M1-OOSLATCH | 863CF0 | determinism-failure byte / 0 / 0 | void original, result unavailable (0 placeholder) |

No observation detour changes arguments, results, acknowledgements,
serialization, spawn state or OOS flags. Every original is invoked exactly once.
In `coop4` mode the five guarded policy sites (N0-N4) are additionally active;
in `observe` they are pass-through diagnostics.

## Observation detail events

These follow the associated obs_hit or on-hit obs_counter under the same rate
limit. `id` identifies the hook where listed. Repeated descriptor/input events
are grouped by the immediately preceding hook sample; they are not per-frame
streams. Concurrent samples may interleave; use `id` on detail records.
Each hook increments an atomic hit counter. Only the first eight hits and a
five-second sample read transient codec buffers on the calling thread. The
worker reports atomic totals every five seconds and polls persistent state
without excluding codec threads. Worker `obs_counter` rows contain `id` and
`hits`; on-hit sample rows retain their argument/result fields.

| event | fields and meaning |
|---|---|
| obs_admission | `state`, `policy`, `max_peers`, `max_players`, `peers`, `players` (existing), `joining`; `reserved`, `pending` count reservation entries whose corresponding byte equals 1 (unreadable entries do not count) |
| obs_property | `vtable` (raw pointer), `key_source`, `record_count` after original, `record_count_before`, `id_count`, `property` (dereferenced shared pointer) |
| obs_property_record | `key`, `record`, `vtable`, `key_source`, `property`; first matching key in the post-call pair array; scan bounded to 256 entries; absent if no safe match |
| obs_options | `machine_mask`, `local_known`, `local_machine`, `players_total` |
| obs_descriptor | `id`, `slot`, `active`, `left`, `user`, `controller`, `machine`, `identity`; 16 options/parameters descriptors or one allocation descriptor; allocation slot is requested datum index |
| obs_mode | `id`, `sim_type`, `world_mode`, `state`, `protocol`; unavailable/non-session fields are -1; WINIT mode argument is also generic b |
| obs_actions | `id`, `action`, `update`, `user_mask` (four local-user slots), `global_flags`, `ack_start`, `acks` (eight unchanged stored mask dwords) |
| obs_input | `id`, `slot`, `controls`, `action_flags`, `pitch_bits`, `throttle_x_bits`, `throttle_y_bits`, `trigger_bits`; movement float fields are raw IEEE-754 dwords to preserve NaNs and maintain valid JSON; selected by four-user actions mask or sixteen-player update mask |
| obs_update | `id`, `update`, `flags`, `player_mask`, `verify_time`, `verify_rng`, `resolved_mask` (ADV only; -1 for wire buffers), `machine_mask`, `prediction_mask` |
| obs_units | `update`, `mask`, `units` (16 native resolved unit object indices, from applied U+0x704) |
| obs_parameters | `id`, `update`, `incremental`, `mode`, `max_peers`, `max_players`, `protocol`, `machine_mask`, `oos`, `det_failure`, `countdown_valid`, `countdown_running`, `countdown_timer`, `delay_reason` |
| obs_apply_oos | `id`, `sim_type`, `next_update`, `verify_latch`, `oos`, `det_failure` |
| obs_spawn | `id`, `player`, `old_unit`, `unit` after original, `flags`, `local_user`; missing old unit uses the unsigned 64-bit all-ones value |
| tick | `game_time` (native time +8; milliseconds assumed by research), `update` (world next-update +0x34), `rng` (synchronous seed), `oos`, `det_failure`, `players` |

Each tick player entry is `[slot, unit_index, alive, position]`. At most 16 slots
are scanned; a nonzero/non-ffff datum salt and safe player-pool-relative data
address are required. Full handles additionally validate the salt. `unit_index`
is player+0x2C; it is never confused with local-user at +0x28. `alive` and
`position` are currently **null**. The observation manifest does not establish a
complete safe object-data resolver or exact alive/position layout. Calling the
engine resolver would introduce unchecked internal reads, so this build does
not call it. `H2ObsObjectOwner` provides the checked object+0x140 field reader
and is tested offline, but no unverified resolver is used to feed it at runtime.
Neither a present unit nor a session/countdown mode is claimed to mean alive
or all-peers-ready. Game time and RNG are direct readers, not hooked getters.

## Loader, policy, exception and writer events

| event | fields and meaning |
|---|---|
| h2coop4_start | `version`, `package_version`, `pid`, `log_format` |
| system_info | `build`, `log_format`, `proxy_sha256`, `mod_sha256`, `mcc_sha256`, `mcc_supported`, `halo2_present`, `halo2_sha256`, `windows`, `cpus`, `ram_mb`, `steam_install`, `no_eac_arg`, `utc`; MCC hash support is diagnostic, engine hash is enforced |
| loader_notify | `available`, optionally `status`, `fallback`, `poll_fallback_ms` |
| halo2_loaded | `base`, `size`, `sha256`, `verified`, `mode` |
| halo2_unloaded | `base`, `size`, `was_verified`; supported installed image is pinned, and an unexpected unload requires an MCC restart |
| engine_mode | `mode` (observe/coop4), read once on acquisition |
| runtime_state | `state` (stock/CE/H2/CE+H2/unsupported_or_mixed), `exe_sha256`, `xml_sha256`, `loaded_bytes_match`, `coop4`, `allowed` |
| refused | `reason`; hash refusals also `required`, `actual`; launch refusal may include `hint`; installation refuses on unsupported bytes, preparation, quiescence or transaction failure |
| hook_installed / patch_applied | `id`, `rva`, `bytes` (owned write span); emitted only after complete transaction succeeds |
| m1_ready | `mode`, `behavior_writes` (legacy 5 policy sites in coop4, 0 in observe; observation writes excluded), `pinned` |
| rollback | `reason`; restoration cases may include `complete`, `resources_retained`; incomplete restoration retains callable code/resources |
| hook_first_hit | `id` (N0/N1/N4), `caller_rva`, `max_players`, `max_peers`, `peer_count`, `membership_count`, `active_coop_count`, `scope` |
| launch_result | `caller_rva`, `result`, `membership_count` |
| N1_hit | `trace`, `caller_module`, `caller_rva`, `scope`, `caller_ok`, `state`, `campaign`, `requested`, `effective`, `max_players`, `max_peers`, `peer_count`, `membership_count` |
| N4_hit | `trace`, `active_coop_count`, `scope`, `failed_condition`, `decision` (stock/accept/reject), `validator_return_module`, `validator_return_rva`, `N0_caller_rva`, `options`, `launch_frame`, `type`, `coop`, `session_campaign`, `session_state`, `max_players`, `max_peers`, `peer_count`, `membership_count` |
| hook_frame | `id`, `trace`, `frame` (zero-based), `module` (basename), `rva`; up to 24 attempted frames, joined to N1/N4 by trace |
| hook_frames | `id`, `trace`, `count`, `minimum_three`; missing frames are not fabricated |
| m1_hook_totals | `N0`, `N1`, `N4` cumulative counts, including hits suppressed by rate limiting |
| exception | `n`, `code`, `at`, `access`, `fault_addr`, `thread`, `stack_modules`, `rax`, `rbx`, `rcx`, `rdx`, `rsi`, `rdi`, `r8`, `r9`; first 16 qualifying first-chance exceptions only; stack_modules are return-address candidates, not an unwind; handler continues normal exception processing |
| process_exit | `exceptions_seen`, `process_terminating`; best-effort flush, abrupt termination can omit it |
| log_dropped | `lines_total` (cumulative oversized/queue-overflow drops) |
| log_cap_reached | `note` (file cap reached; later records omitted) |

The shared logger provides a profile-path scrubber for text callers; observation
records accept no player text or filesystem path strings. Raw pointers, engine
identities and exception registers remain diagnostic data. Inspect logs before
sharing them. No network traffic or player text is captured by these hooks.

## Collecting and privacy

`Collect-Logs.cmd` (which runs `Collect-MccCoop4Logs.ps1`) packs the newest Halo 2
logs together with any CE logs and writes `summary.txt` with the package
version, installer status, mode, MCC file states and a short digest of each log.
Before packing it replaces this PC's Windows user name and computer name with
`<redacted>`. The log itself never records names, accounts, IP addresses, PC
names or paths.
