# CLAUDE.md

Guidance for Claude Code (or any agent) picking up this repository. Read this
before touching anything — several constraints below are not obvious from the
code/docs alone and getting them wrong has real consequences (licensing,
overwriting a maintainer's working projects, corporate IT flags).

## What this repository is

`xbox-uwp-lab` — **documentation-only** research hub for porting software to
Xbox Series X|S in Developer Mode (UWP). No ports live here; see
[README.md](README.md) for the three guiding questions and [docs/goals.md](docs/goals.md)
for objectives/non-goals/definition of done. Everything is in English, GPL-3.0,
public, at `github-personal:marcelofrau/xbox-uwp-lab`.

## Hard constraints — do not violate

- **Never modify `x-files-uwp` or `xb-homebrew-vault`.** Both are sibling repos
  under `D:\workspace\_non_work_\` (paths differ per machine — check what's
  actually there), maintained separately, in stabilization. This repo only reads
  them as reference material (filesystem patterns, manifest shape, CI). The same
  applies to every other reference project cited in the docs (`dosbox-pure-uwp`,
  `sm64ex-uwp`, `XBSX2`, `Starfox64Recomp-uwp`, `RetroArch`, `scummvm-uwp`,
  `xenia-canary-uwp`, `mesa-uwp`, `uwp-dep`, `SDL3-uwp`, etc.) — read-only, never
  commit into them.
- **Everything here is open source, GPL-3.0 by default**, deviating only when an
  upstream license forbids it (then pick another OSI-approved license, note why).
  This is not a style preference — it is the licensing basis for compiling UWP
  locally at all. See [docs/environment.md — Licensing](docs/environment.md#licensing)
  before assuming otherwise. Never propose closing the source.
- **No ports yet.** Ymir/MAME/gopher64 dossiers under `docs/targets/` are research
  only. Don't start implementing a port until both spikes below have passed on
  real hardware — the point of the ordering is that a Rust failure must be
  attributable to Rust, not to an unproven toolchain.
- **Docs only, in English.** No source trees belong in this repo. If a spike
  produces actual buildable code, it likely wants its own repo (mirroring how
  `x-files-uwp` etc. are separate) — ask before adding source here.
- **Git identity**: `Marcelo Frau <marcelofrau@gmail.com>`. **Remote must use the
  `github-personal` SSH host alias, not `github.com`** — the default
  `github.com` host in `~/.ssh/config` is bound to the corporate GPG/SSH key.
  Remote is `git@github-personal:marcelofrau/xbox-uwp-lab.git`. If cloning fresh
  on a new machine, either add that repo-specific remote or reuse the same
  `github-personal` host block already used by the sibling repos.
- **This machine (if still the corporate workstation) is under SAM/SCCM/Intune
  monitoring.** Past Visual Studio Community installs triggered IT emails. Read
  [docs/environment.md — Software asset management](docs/environment.md) fully
  before installing or removing anything Visual-Studio-related. Do not
  proactively notify IT — that recommendation was made and explicitly withdrawn
  once; see the commit history for why.

## Current status (2026-09-09)

**Environment objective: done on the toolchain side.** Provisioned 2026-09-08 on
the corporate workstation (`W11-4NSYSB4`) by adding components to an *existing*
Build Tools 2026 instance — no new product registered, no `Visual Studio
Community` entry created. MSVC v145 (`14.51.36231`), Windows SDK `10.0.26100.0`,
`ComponentGroup.UWP.VC.BuildTools`, and the UWP MSBuild targets are installed and
verified — including an actual `/APPCONTAINER` compile+link smoke test (not just
file existence). Full detail, the exact commands, and the verification table:
[docs/environment.md](docs/environment.md) and [docs/install-guide.md](docs/install-guide.md).

**Licensing: resolved.** Build Tools is a supplement to a Visual Studio license;
Community supplies that under the Section 2(c)(i) OSI open-source carve-out,
which explicitly survives the enterprise (>250 PC / >$1M revenue) restriction.
Verbatim EULA quotes in [docs/environment.md](docs/environment.md#licensing).
This conclusion depends on the GPL-3.0/OSI constraint above staying true.

**Not yet done:** nothing has been built, packaged, or deployed to the actual
console yet. That's the immediate next step — see below.

If picking this up on a **different machine** (the maintainer said a machine
change is coming): the toolchain provisioning in `docs/environment.md` /
`docs/install-guide.md` describes what was done on the corporate box specifically.
On a personal machine, check `docs/environment.md`'s "Environment split" table —
a personal desktop with a working SDK setup already existed and has the cleanest
licensing position (Individual License, no OSI condition needed at all).

## Next steps, in order

1. **Spike 1 — SDL3 hello world** ([docs/spikes/sdl3.md](docs/spikes/sdl3.md)).
   Build the existing `SDL3-uwp\VisualC-WinRT\SDL-UWP.sln` sample **unmodified**,
   package it, deploy over Device Portal (port 11443), confirm it runs on the
   Series X. This is the environment acceptance test — do this before anything
   else. Note: that solution likely targets `PlatformToolset=v143` /
   `WindowsTargetPlatformVersion=10.0.19041.0`; only v145 + SDK 26100 are
   installed, so retarget rather than installing v143 (see the note at the top of
   `spikes/sdl3.md`).
2. **Spike 2 — Rust hello world** ([docs/spikes/rust.md](docs/spikes/rust.md)),
   only after Spike 1 passes. Architecture: C++/WinRT shell owns activation
   (`IFrameworkView`), Rust core linked in as a `staticlib` via C ABI — Rust
   cannot itself be the UWP entry point. First unknown to resolve: does
   `cargo build -Z build-std=std,panic_abort --target x86_64-uwp-windows-msvc`
   even produce a `std` (Tier 3, unmaintained). See the decision tree in
   [docs/rust-uwp.md](docs/rust-uwp.md).
3. Only after both spikes pass: pick a target from `docs/targets/` (Ymir is
   flagged most tractable) and turn its dossier into an actual port plan —
   probably as a new, separate repository.

## Repo map

| Path | What |
| --- | --- |
| `README.md` | Entry point, scope, status, repo-level Mermaid diagram |
| `docs/goals.md` | Objectives, non-goals, definition of done |
| `docs/environment.md` | Machine audit, licensing (with EULA quotes), what was provisioned and how it was verified |
| `docs/install-guide.md` | Step-by-step reproduction of the provisioning, separate from the why/evidence in environment.md |
| `docs/devmode-limitations.md` | Sourced platform constraints: W^X memory, JIT, lifecycle, API gaps |
| `docs/filesystem.md` | UWP file access strategies on Xbox |
| `docs/port-recipe.md` | The five-step pattern every working reference port follows |
| `docs/stack-inventory.md` | The SternXD/worleydl toolchain ecosystem (`uwp-dep`, `SDL3-uwp`, `mesa-uwp`, `meson-uwp`) |
| `docs/deploy.md` | Signing, certificate trust, Device Portal deploy |
| `docs/rust-uwp.md` | Rust-on-UWP feasibility, architecture, decision tree |
| `docs/spikes/sdl3.md`, `docs/spikes/rust.md` | The two proof-of-environment spikes |
| `docs/targets/{ymir,gopher64,mame}.md` | Deferred port dossiers, ranked by tractability |
| `scripts/provision-uwp.cmd` | The exact script run to provision this machine |
| `.baseline/` | Gitignored pre-provisioning `state.json` snapshots, for diffing |

## Conventions

- **Diagrams are always Mermaid**, never ASCII art — GitHub renders it natively.
  Every doc that explains a flow, chain, or architecture should have one.
- Every non-obvious claim in the docs is **sourced with a `file:line` reference**
  into a reference project, or marked as inferred/unverified. Don't add
  speculation without flagging it as such.
- Component/package IDs for Visual Studio: **verify against the local
  `catalog.json`** (`C:\ProgramData\Microsoft\VisualStudio\Packages\_Instances\<id>\catalog.json`)
  before writing them into a doc or script. `vs_installer.exe modify --add
  <unknown-id>` fails **silently** — this has already caused one documented
  wrong instruction (`Windows10SDK.19041`, which doesn't exist in the 18.x
  channel).
- Commit messages: explain *why*, not just *what* — match the style already in
  `git log`.
