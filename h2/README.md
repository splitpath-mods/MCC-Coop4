# h2/ — Halo 2 runtime (experimental)

Source for `h2_coop4.dll`, the optional Halo 2 part of MCC Co-op 4. It is **experimental and has never been tested in a real game**. Players install it with `Install-Both.cmd`. `wtsapi32.dll` loads it only when the Halo 2 mode is `observe` or `coop4` and MCC was started without anti-cheat.

| Path | What it is |
|---|---|
| `src/h2/h2_coop4.c` | Worker, `halo2.dll` load/unload tracking, supported-image gate |
| `src/h2/m1.*`, `m1_stub.S` | The guarded capacity hooks (`coop4` mode) and their all-or-nothing install/rollback |
| `src/h2/observation.*` | Pass-through hooks that only log what the engine does (`observe` mode) |
| `src/h2/runtime_state.*`, `expected.h` | Accepted MCC exe states and the exact stock `halo2.dll` identity |
| `src/common/` | Mode file parser (`mode.h`), anti-cheat launch check, hashing, logger. `mode.h` is shared with the loader in `src/ce_coop4.c` |
| `tests/` | Offline tests with a fake `halo2.dll` and fake anti-cheat module; run by the root `Build.ps1` |

The root `Build.ps1` builds this DLL. The installer that sets it up is `package/Install-MccCoop4.ps1`.

Docs:
- How it works: [docs/h2/HOW-IT-WORKS.md](../docs/h2/HOW-IT-WORKS.md)
- How to run a test session: [docs/h2/TESTING.md](../docs/h2/TESTING.md)
- What the logs contain: [docs/h2/LOGGING.md](../docs/h2/LOGGING.md)

Live testing follows the observe-first protocol in TESTING.md. Please file results with the **Halo 2 live test report** issue form.
