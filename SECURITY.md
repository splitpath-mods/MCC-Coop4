# Security policy

CE Co-op 4 runs inside MCC and exchanges network packets with the other players' PCs, so a bug in it could let one player crash or attack another player's game. Please report those privately.

## Reporting a vulnerability

1. Open this repository's **Security** tab.
2. Choose **Report a vulnerability**.
3. Describe the problem, which version is affected, and how to reproduce it. Proof-of-concept code is welcome; keep it private in the report.

Only the maintainers can see the report. Please give them a reasonable chance to fix it before you talk about it publicly. You'll be credited in the fix unless you'd rather not be.

**In scope:** anything in this repository. That includes the network message handling, the installer (`Install-CeCoop4.ps1`), the log collector, and the release build.

**Out of scope:** bugs in MCC itself or in Easy Anti-Cheat. Report those to their owners.

## Supported versions

Only the newest release gets fixes during the beta.
