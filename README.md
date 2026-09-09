# xbox-uwp-lab

Research and planning hub for porting software to Xbox Series X|S running in
Developer Mode (UWP). This repository contains **documentation only** — no ports
live here. It exists to answer three questions before any porting work starts:

1. What can this development environment actually build, and what is missing?
2. What does the Xbox Dev Mode platform allow and forbid?
3. What is the shortest path from "empty folder" to "signed appx running on the
   console" — first for a C++/SDL3 hello world, then for Rust?

```mermaid
flowchart LR
    Q1["1. Environment
    can it build UWP?"] --> D1["docs/environment.md"]
    Q2["2. Platform
    what does Dev Mode forbid?"] --> D2["docs/devmode-limitations.md
    docs/filesystem.md"]
    Q3["3. Path to console
    shortest proven route"] --> D3["docs/port-recipe.md
    docs/spikes/*.md"]

    D1 --> S1["Spike 1: SDL3 hello world"]
    D2 --> S1
    D3 --> S1
    S1 --> S2["Spike 2: Rust hello world"]
    S2 --> PORTS["Ports — deferred
    docs/targets/*.md"]

    style D1 fill:#238636,color:#fff
    style S1 fill:#1f6feb,color:#fff
    style S2 fill:#9e6a03,color:#fff
    style PORTS fill:#30363d,color:#c9d1d9,stroke-dasharray: 5 5
```

Question 1 is answered as of 2026-09-08 — see [Status](#status). Questions 2 and
3 are mapped, not yet exercised on hardware; the spikes are next.

## Scope

**In scope:** environment provisioning, platform limitation research, the
recurring port recipe extracted from working ports, Rust-on-UWP feasibility, and
two proof-of-environment spikes (SDL3 and Rust).

**Out of scope:** the maintainer's shipping projects `x-files-uwp` and
`xb-homebrew-vault`. Both are in stabilization and are treated here strictly as
reference material — for filesystem patterns, manifest capabilities, and CI
shape. Nothing in this repository modifies them.

**Deferred:** the actual ports (Ymir, MAME, gopher64). Their dossiers are here to
capture research, not to start work. The immediate goal is a proven environment,
not a shipped port.

## For agents picking this up

[CLAUDE.md](CLAUDE.md) has the full handoff briefing: hard constraints, current
status, next steps, repo map, conventions. Two project subagents are defined
under [.claude/agents/](.claude/agents/): `spike-runner` (build/package/deploy
the spikes) and `port-researcher` (research a target dossier).

## Documents

| Document | Purpose |
| --- | --- |
| [docs/goals.md](docs/goals.md) | Objectives, non-goals, and definition of done |
| [docs/environment.md](docs/environment.md) | Audit of the current machine, what is missing, provisioning plan, licensing basis |
| [docs/install-guide.md](docs/install-guide.md) | Step-by-step: reproduce the provisioning done on this machine, on another |
| [docs/devmode-limitations.md](docs/devmode-limitations.md) | Memory, JIT, lifecycle, and API restrictions with sourced evidence |
| [docs/filesystem.md](docs/filesystem.md) | How UWP file access actually works on Xbox, and the three viable strategies |
| [docs/port-recipe.md](docs/port-recipe.md) | The five-step pattern every working port in the reference set follows |
| [docs/stack-inventory.md](docs/stack-inventory.md) | The SternXD/worleydl toolchain ecosystem and what each piece provides |
| [docs/deploy.md](docs/deploy.md) | Signing and deploying to the console over Device Portal |
| [docs/rust-uwp.md](docs/rust-uwp.md) | Feasibility analysis for targeting UWP from Rust |
| [docs/spikes/sdl3.md](docs/spikes/sdl3.md) | Spike 1 — SDL3 hello world, the environment acceptance test |
| [docs/spikes/rust.md](docs/spikes/rust.md) | Spike 2 — Rust hello world behind a C++/WinRT shell |
| [docs/targets/ymir.md](docs/targets/ymir.md) | Dossier — Sega Saturn, C++20 + SDL3, most tractable (deferred) |
| [docs/targets/gopher64.md](docs/targets/gopher64.md) | Dossier — N64 in Rust, blocked behind the Rust spike (deferred) |
| [docs/targets/mame.md](docs/targets/mame.md) | Dossier — hardest, unexamined, blocked on the W^X measurement (deferred) |

## Status

Environment **can now build UWP**. Provisioned 2026-09-08: MSVC v145
(`cl.exe` 19.51.36256), Windows SDK 10.0.26100.0, the C++/UWP component, and the
UWP MSBuild targets were added to the existing Build Tools 2026 instance. Verified
by compiling *and linking* an `/APPCONTAINER` binary with `/ZW`, against the Store
CRT and `WindowsApp.lib`, with `VirtualAllocFromApp` resolving. Full diff, the
component-ID corrections, and the smoke test in
[docs/environment.md](docs/environment.md).

Licensing is **resolved**. Build Tools carries no organization-size or revenue
restriction, but is a supplement requiring a Visual Studio license. Community
supplies that: its enterprise restriction explicitly preserves an unlimited-seat
carve-out for applications released under OSI-approved open-source licenses, and
everything in this workspace is GPL-3.0 by standing policy.

**No IDE dependency.** Build Tools does not ship `devenv.exe` — the whole chain
(compiler, linker, SDK tools, packaging, signing, deploy) is command-line and
scriptable, identically on a workstation or a CI runner. See
[docs/environment.md — Why no IDE](docs/environment.md#why-no-ide--devenvexe-never-runs-on-this-machine).

Next: Spike 1 (SDL3 hello world), then Spike 2 (Rust).

## License

GPL-3.0. See [LICENSE](LICENSE).
