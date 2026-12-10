# Contributing to CE Co-op 4

Thanks for helping. This is a beta, and the most useful help right now is **playing it and sending logs**. Code is welcome too, under the rules below.

By taking part you agree to follow the [Code of Conduct](CODE_OF_CONDUCT.md).

## Ways to help

| What | How |
|---|---|
| **Play and report bugs** | Use the [bug report form](../../issues/new/choose) and attach `Collect-Logs.cmd` ZIPs from **every** player in that game. One player's log rarely explains a lockstep bug. |
| **Confirm or narrow down a bug** | Comment on an existing issue: "also happens to me on mission X with 3 players", plus your logs. |
| **Ask for help or share ideas** | Use [Discussions](../../discussions), so the issue list stays a list of bugs. |
| **Improve the docs** | Corrections to the README and `docs/` are easy first pull requests. |
| **Fix bugs or add features** | Read the rules below first. For anything bigger than a small fix, open an issue or discussion before you start, so nobody wastes a weekend on something that can't be merged. |

## Hard rules

A pull request that breaks any of these is closed without review. They protect the project, and everyone who forks it, from takedowns.

1. **No game files and no game code.** Never add, link to, or paste:
   - MCC or Halo files (`.exe`, `.dll`, `.map`, assets, audio, saves), whole or in part;
   - decompiled or disassembled listings of game code, or code ported from them;
   - leaked builds, internal tools, or anything taken from Microsoft, 343 Industries, Halo Studios or Bungie.

   What is fine: addresses (RVAs), short byte signatures for finding a function, the few patched bytes the installer uses, and descriptions in your own words of what the game does.2. **Co-op with anti-cheat off, nothing else.** The mod only runs when MCC is started without Easy Anti-Cheat. Contributions must not bypass or weaken anti-cheat, work in matchmaking, touch accounts or Xbox services, or give one player an unfair advantage.
3. **No personal data in logs.** New log fields must not contain gamertags, Steam or Xbox ids, IP addresses, PC or user names, or file paths. If engine text might contain them, pass it through the existing scrubber.
4. **Sign off every commit (DCO).** See [Signing off](#signing-off-your-commits-dco). A check on every pull request enforces it.
5. **Your contribution is licensed under GPL-3.0**, the same as the project. Only submit work you have the right to submit.

## Signing off your commits (DCO)

The project uses the [Developer Certificate of Origin](https://developercertificate.org/) instead of a contributor licence agreement. You keep the copyright to your work. By signing off you confirm you wrote the change, or have the right to submit it, under the project's licence.

Add the sign-off with `-s`:

```
git commit -s -m "Fix late-join tick drift"
```

This adds a line like `Signed-off-by: Your Name <you@example.com>`. Its email must match the commit's author email. A GitHub `noreply` address is fine and keeps your real email private.

Forgot? Fix the last commit with `git commit --amend -s --no-edit`, or all commits on your branch with `git rebase --signoff main`, then `git push --force-with-lease`.

## AI-assisted contributions

You may use AI tools. You are still the author: read, understand and test everything you submit, and be ready to explain any line of it. Say in the pull request which parts were AI-assisted. Large unreviewed AI-generated changes will be closed.

## Making a change

1. Fork the repo and create a branch from `main`.
2. Keep each pull request to **one** fix or feature. Small ones get reviewed faster.
3. Build and test locally if you can (Windows, [Zig 0.15.2](https://ziglang.org/download/)):
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\Build.ps1
   ```
   Every test must pass. CI runs the same build on every pull request. A maintainer has to approve CI runs for first-time contributors, so the first run may take a little while to start.
4. If you change behaviour:
   - add or update a test in `tests/` where possible;
   - document any new or changed log event in [`docs/LOGGING.md`](docs/LOGGING.md);
   - add a line under **Unreleased** in [`CHANGELOG.md`](CHANGELOG.md).
5. **Netcode, timing or game-state changes need a real test.** Play a session with at least two PCs (ideally all four) and attach the `Collect-Logs` ZIPs to the pull request. Say which mission and how long you played.
6. Fill in the pull request template.

### Code style

- C11 for the mod, C++17 only for the ImGui overlay. Match the style of the surrounding code.
- No new dependencies without discussing it first. Changes to `third_party/` must say where the code came from and keep its licence file.
- Engine addresses are for MCC **1.3528.0.0** after the installer's patches. Say so if you add new ones, and explain in a comment what the address is.
- The release DLL must stay reproducible: no timestamps, absolute paths or machine-specific data in the build.

## Review

The project has one maintainer, working in their spare time, so reviews can take a while. A maintainer may ask for changes or decline a pull request that doesn't fit the project. That's not personal. Pull requests are squash-merged into `main`, and the squashed commit keeps your sign-off.

## Security problems

Don't open a public issue for a vulnerability, for example a crafted network packet that crashes or takes over another player's game. Follow [SECURITY.md](SECURITY.md) instead.
