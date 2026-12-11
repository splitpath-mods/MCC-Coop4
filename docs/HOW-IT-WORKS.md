# How the Halo CE runtime works

This page covers the Halo CE side of MCC Co-op 4. The Halo 2 runtime is separate
and experimental: see [Halo 2: how it works](h2/HOW-IT-WORKS.md).

MCC's Halo CE co-op is **lockstep**: every PC runs the full simulation, and they stay identical because every PC applies the same player inputs on the same tick. The host collects input and sends one *tick record* per game tick. Stock MCC builds that record for exactly two players and sends it to exactly one client.

The mod is a `wtsapi32.dll` proxy. MCC loads it from its own folder, and every real `wtsapi32` call is forwarded to the Windows copy (`src/wts_forward.S`). The same DLL also contains a small, independent loader for the optional Halo 2 runtime; it is described in the Halo 2 page. The CE runtime runs on a background thread and:

1. checks that MCC (in the CE or CE+H2 state) and `halo1.dll` are the exact supported builds (SHA-256), that anti-cheat is off, and that every code location it will touch still holds the expected bytes. If any check fails it logs `refused` and does nothing else;
2. installs function hooks with MinHook, plus a few small code patches, inside `halo1.dll` (the CE engine).

## Netcode (players 3 and 4)

- **Wire format:** every tick record carries two extra player actions (players 3 and 4), appended by the tick serializer and read back by the deserializer.
- **Host:** it keeps one input slot per client. The stock input handler sees one combined packet whose acknowledgements are the *minimum* over all clients, so no record is discarded before every client has it. The stock sender runs once per client.
- **Clients:** they send input to the host (player 0) instead of to "the other PC". Each PC's player index becomes its logical id.
- **Start gate:** the CE matchmaking script only starts when it sees exactly 2 players. During that check the mod reports at most 2, and the real count everywhere else. The matchmaking wait is raised from 20 s to 45 s.
- **Drops:** a client whose connection closes for 1 s, or that goes silent for 15 s, is dropped from the host's acknowledgement minimum, so it cannot freeze everyone else.
- **Loading:** the host leaves the loading screen only when every connected client has loaded.

## Campaign scripts

CE's mission scripts were written for at most 2 players. The mod makes players 3 and 4 follow player 1 for script teleports, suspensions, vehicle seating and exits, and starting equipment. It also applies each map's kill and hazard volumes (read from that map's own script data) to players 3 and 4.

## Host menu

An in-game overlay (Dear ImGui on the game's DX11 swap chain) shows the session state. While it is open, the host's own input is replaced by a neutral action at the point where it enters the tick record, so every PC simulates the host standing still.

## Diagnostics

See [LOGGING.md](LOGGING.md). The engine's own debug-print function is compiled out of the shipping game; the mod redirects it into the log, with a formatter that never dereferences an unchecked pointer.

## Source map

| File | Contents |
|---|---|
| `src/ce_coop4.c` | runtime: hooks, netcode, scripts, watchers, logging, install, optional Halo 2 loader |
| `src/ce_coop4_logic.c/.h` | engine-independent logic (unit-tested on its own) |
| `src/ce_coop4_transport.inc` | experimental transport (off in release builds) |
| `src/ce_host_menu.cpp/.h` | overlay (Dear ImGui, `wtsapi32.dll` only) |
| `src/mcc_state.h` | the supported MCC executable/install states and package version |
| `src/probe_data.c/.h` | SHA-256, code-prefix checks, anti-cheat-off detection |
| `src/wts_forward.S`, `src/ce_coop4.def` | the 76 forwarded `wtsapi32` exports |
| `h2/` | experimental Halo 2 runtime, loader notifications and observation hooks |
| `tests/` | logic, full-runtime simulation (fake engine image), load, overlay and installer tests |
| `package/` | installer, log collector, double-click wrappers |

Engine addresses (RVAs) in the source refer to `halo1.dll` of MCC 1.3528.0.0 after the installer's byte patches (SHA-256 `f8f41ce2...`). An MCC update moves them, and the mod then refuses to load until it is ported. Halo 2 addresses refer to the stock `halo2.dll` of the same MCC build; see [Halo 2: how it works](h2/HOW-IT-WORKS.md).
