# Changelog

## 0.7.0-beta.1: first public beta

First public release, built to collect logs from testers.

- **Logging:** every line gets `log_seq` and `log_ms`. Lines are written by a background thread, never on the game thread. Each log is capped at 256 MB and the newest 40 are kept. New `system_info` header with hashes, Windows build, CPUs and RAM. New `exception` crash records (module + offset, registers, stack code addresses). New `process_exit` marker, and refusals now carry the actual `halo1.dll` hash. Engine debug text is scrubbed of IP- and id-like strings.
- **Installer:** one script for Steam MCC 1.3528.0.0. It patches 17 bytes in your own `careerdb.xml`, `MCC-Win64-Shipping.exe` and `halo1.dll`, with SHA-256 checks before and after; the patches are fully reversible. It also has Status, Uninstall and SetPlayers.
- **Log collector:** `Collect-Logs.cmd` writes a ZIP and a summary for GitHub issues.
- **Gameplay:** same as private test build 0.6.2: the host menu blocks the host's movement in the networked tick record, a player whose connection closes is dropped after 1 s instead of stalling everyone, and session-loss attribution is logged. Both fixes are untested in a real game.
