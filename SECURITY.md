# Security policy

MCC Co-op 4 runs inside MCC and exchanges network packets with the other players' PCs, so a bug in it could let one player crash or attack another player's game. Please report those privately.

The package has two runtimes: the Halo: CE runtime in `wtsapi32.dll`, and the experimental Halo 2 runtime in `h2_coop4.dll` (loaded by `wtsapi32.dll` only when Halo 2 is enabled and MCC is launched without anti-cheat). Both are in scope even though Halo 2 is experimental.

## Reporting a vulnerability

1. Open this repository's **Security** tab.
2. Choose **Report a vulnerability**.
3. Describe the problem, which version is affected, and how to reproduce it. Proof-of-concept code is welcome; keep it private in the report.

Only the maintainers can see the report. Please give them a reasonable chance to fix it before you talk about it publicly. You'll be credited in the fix unless you'd rather not be.

**In scope:** anything in this repository. That includes the CE netcode, the Halo 2 proxy/loader and engine hooks, the installer (`Install-MccCoop4.ps1`), the log collector (`Collect-MccCoop4Logs.ps1`), the double-click wrappers in `package/`, and the release build.

**Out of scope:** bugs in MCC itself or in Easy Anti-Cheat. Report those to their owners.

## Supported versions

Only the newest release gets fixes during the beta. Halo 2 is experimental, but security fixes for it are still supported.
