# How Halo 2 Co-op 4 works (experimental)

This page describes the Halo 2 half of MCC Co-op 4, in plain terms. It is an
experiment: the goal of the current builds is to observe a real Halo 2 campaign
session and try a guarded capacity change, not to promise finished four-player
co-op. Addresses are given as RVAs into the stock `halo2.dll` of Steam MCC
1.3528.0.0 (SHA-256 `de65b4f4...`); an MCC update moves them and the runtime
then refuses to install.

## Where it lives

MCC loads one proxy, `wtsapi32.dll`, from `MCC\Binaries\Win64`. That DLL contains
the CE runtime and a small independent loader. `h2_coop4.dll` sits next to it but
is only loaded when Halo 2 is opted in. Nothing in this package modifies
`halo2.dll` on disk; the Halo 2 side changes only one `careerdb.xml` byte and
three `MCC-Win64-Shipping.exe` bytes.

## Loader decisions

On every MCC start the CE proxy's loader worker looks at `h2_coop4.dll` and the
mode file `%LOCALAPPDATA%\MccCoopResearch\H2\h2coop4.cfg`. The file must contain
exactly `mode=observe` or `mode=coop4` (a trailing newline is allowed). Missing,
`mode=off` or malformed content means Halo 2 is off and `h2_coop4.dll` is never
loaded. The loader also requires MCC to have been started with the
anti-cheat-off flag and no Easy Anti-Cheat module present, and rechecks the EAC
state immediately before `LoadLibrary`. Its decision is logged in the CE log as
`h2_loader`.

`Install-Both.cmd` writes `mode=observe` when Halo 2 is installed and no mode
file exists. Only the explicit `advanced\Set-H2-Mode-Coop4.cmd` enables the
experiment. Mode changes apply the next time MCC starts.

## What the Halo 2 runtime does

`h2_coop4.dll` starts one worker thread. It first applies the anti-cheat/launch
policy, then opens its own log. It refuses and stops if anti-cheat is present or
the launch flag is missing. It waits for `halo2.dll` to load, using the Windows
loader notification API with a 100 ms polling fallback. When `halo2.dll` appears,
the runtime:

1. holds a reference to the image, hashes the file and compares it with the
   exact supported stock hash;
2. reads the MCC executable and `careerdb.xml` hashes and classifies the install
   as `stock`, `CE`, `H2`, `CE+H2` or unsupported/mixed;
3. for `coop4`, also confirms that the six exe bytes this package owns are in
   their installed state in memory (the three CE bytes and the three Halo 2
   bytes; see the README);
4. only then installs hooks. A wrong engine hash, a wrong install state or a
   preparation failure produces `refused` / `rollback` records and no behaviour
   change.

If `halo2.dll` is unloaded, the runtime stops acting on it (the image is already
gone), marks the engine as gone and logs `engine_unloaded_restart_required`. It
does not reuse the process for a second Halo 2 load; restart MCC.

## Modes

**`observe`** installs 18 observation detours plus pass-through N0/N1/N4
detours on session, descriptor, action, update, spawn and out-of-sync code
paths. They record arguments, results and counters; they never change arguments,
results, acknowledgements, serialization or spawn state. The two constant
patches (`893CA9`, `894125`) are not applied. This is the safe baseline for a
2-PC run.

**`coop4`** adds the guarded capacity experiment:

- a player-count constant is raised to 4 (RVA `893CA9`);
- the comparison that accepts more than two players is widened to 4 (RVA
  `894125`);
- the launch and player-count setter are detoured (`893ED0`, `873B70`) and only
  change their answer when the caller and session match a campaign co-op
  pattern;
- a validator gate (`6A6FA2`) returns accept for 2-4 active players, reject
  otherwise, or stock, again only inside a campaign co-op scope. Anything
  unrecognised falls back to the game's own behaviour.

All code changes are prepared first, then committed in one short transaction
with every other thread suspended and the loader lock held. If any check or
write fails, the transaction rolls back. A late EAC load revokes the changes and
restores the owned code.

## What it does not do

- It does not patch `halo2.dll` on disk, and the installer never touches it.
- It does not add an overlay, a peer build check or a custom network protocol.
- It does not force extra characters to spawn, teleport players, or run
  mission-script fixes for players 3 and 4.
- It does not work in matchmaking and refuses to run with anti-cheat on.

Log format and hook identifiers: [LOGGING.md](LOGGING.md). Live test protocol:
[TESTING.md](TESTING.md).

## Source map

| File | Contents |
|---|---|
| `h2/src/h2/h2_coop4.c` | worker, loader notifications, engine hash gate, log header |
| `h2/src/h2/runtime_state.c` | exact MCC exe/careerdb state recognition and mode gating |
| `h2/src/h2/m1.c` | guarded policy hooks (N0-N4), transaction, rollback |
| `h2/src/h2/observation.c` | the 18 pass-through observation detours |
| `h2/src/h2/m1_stub.S` | the small near stub used by the N4 gate |
| `h2/src/common/` | shared log writer, mode parser, hash and launch-policy helpers |
| `h2/tests/` | offline fake-engine, M1 transaction, log and safety tests |
