# CLAUDE.md

Guidance for AI agents picking up `xbox-uwp-lab`. Read this before touching
anything.

## What this repository is

`xbox-uwp-lab` is the **living systems-engineering handbook, R&D hub, and
hardware probe lab** for porting software to Xbox Series X|S in Developer Mode
(UWP). Everything is in English, GPL-3.0, public, at
`marcelofrau/xbox-uwp-lab`.

- `docs/` holds the sourced handbook, platform limits, and dossiers.
- `harness/` holds the lightweight **Xbox Dev Mode Probe Harness**
  (`xbox-probe` UWP app + `xbox_probe_mcp.py` CLI/optional MCP bridge +
  build/package/deploy scripts) paired with the project skill
  [`.agents/skills/xbox-probe/SKILL.md`](.agents/skills/xbox-probe/SKILL.md)
  for empirically probing memory limits (>5 GB), loopback/IPC networking,
  PE/WinRT APIs, and D3D12 caps directly on retail consoles.
- No emulator ports live here — those stay in their own repositories.

## Hard constraints — do not violate

- **Read-only on all sibling repositories.** Never modify or commit into
  `Ymir`, `gopher64`, `mesa-uwp`, `dosbox-pure-uwp`, `scummvm-uwp`, `mame-uwp`,
  `x-files-uwp`, `xb-homebrew-vault`, `UWP-ImGui-Frontend`, `uwp-xray-depot`,
  `SDL3-uwp`, `uwp-dep`, etc. (cloned across `H:\Workspace` and `F:\workspace`
  on `YODA`). This repo only reads them as primary evidence.
- **Open source, GPL-3.0 by default** (deviating only when an upstream license
  forbids it, still OSI-approved). Preserves compatibility with the Build Tools
  licensing analysis in [docs/environment.md](docs/environment.md).
- **Sanctioned Xbox Dev Mode scope only.** Probing and research focus strictly
  on legitimate UWP APIs, capabilities, driver caps, memory budgets, W^X/JIT
  rules, and performance telemetry — never sandbox escapes or access-control
  bypasses.
- **No fabricated claims.** Every non-obvious platform claim must cite a real
  `repo/path/file:line`, commit SHA, or retail console measurement — or be
  explicitly marked as unverified / open.
- **Git identity:** `Marcelo Frau <marcelofrau@gmail.com>`. On corporate
  workstations where `github.com` is bound to a work key, use the
  `github-personal` SSH host alias; on personal workstation `YODA`, `origin` is
  `git@github.com:marcelofrau/xbox-uwp-lab.git`.

## Current status (2026-12-29)

- **Phase 1 — COMPLETE.** Environment provisioning (VS 2026 `v145` + Windows
  SDK `26100` + `windows-2025` CI), Spike 1 (SDL3), and Spike 2 (Rust) all
  passed and were superseded by full shipping ports on retail Xbox Series X|S:
  - **[`Ymir`](docs/targets/ymir.md)** (`uwp-v0.4.4.1440`): C++20, `SDL3-uwp
    3.4.16`, native D3D12 + HLSL CRT, XAudio2 DRC, physical optical CD-ROM,
    Saturn BIOS Shell UI, HTTP probe `:8765`.
  - **[`gopher64`](docs/targets/gopher64.md)** (`uwp-v1.2.6.925`): Rust
    `1.100.1` Tier-3 `x86_64-uwp-windows-msvc` `staticlib` (`-Z build-std`),
    `parallel-rdp` over **Mesa Dozen (`marcelofrau/mesa-uwp`)**, ~12.1k-LoC
    **Dual-View RW/RX VR4300 + RSP dynarec** (~60 VI/s), XAudio2 DRC, WebRTC/GGRS
    netplay, HTTP probe `:8765`.
  - **`dosbox-pure-uwp`** (`v1.1.0.265`) & **`scummvm-uwp`** (`v2026.4.1.162`):
    shipped with solved tile-launch kill (`58a476e`), XAudio2 DRC, dynarec, and
    HTTP `ProbeServer`.
- **Phase 2 — ACTIVE:**
  1. **Agent-Driven Xbox Probe Harness** ([docs/probe-harness.md](docs/probe-harness.md), `v0.1.0.9`):
     Live Winsock2 HTTP/JSON probe (`:8765`), Direct2D TV HUD + `DisplayRequest`
     keep-awake, unified `:8765`/`:11443` CLI (`xbox_probe_mcp.py`), Phase 2
     zero-rebuild Win64 FFI / Dual-View x64 / <1 s compiled DLL upload, and
     vendored LZ4/zstd ZRAM v2 + IoRing benchmarks. Already characterized the
     retail Series X (`26100.9691`) 5,120 MB Hyper-V RAM partition + proven
     12 GB multi-threaded ZRAM v2 pager ([docs/memory-architecture.md](docs/memory-architecture.md)),
     native `PackageManager` `.msix` install without loopback/SSH
     ([docs/native-package-management.md](docs/native-package-management.md)),
     104 Device Portal endpoints ([docs/device-portal-api.md](docs/device-portal-api.md)),
     and the complete on-Xbox Store/Portal blueprint
     ([docs/xbox-web-portal-blueprint.md](docs/xbox-web-portal-blueprint.md),
     [docs/xb-vault-uwp-plan.md](docs/xb-vault-uwp-plan.md)).
  2. **[`mame-uwp`](docs/targets/mame.md)**: M0 `0.237` `SUBTARGET=arcade`
     bring-up (`1876 -> 8` errors left), then restore UWP OSD forward to `0.289`
     with Dual-View RW/RX DRC.

## Repo map

| Path | What |
| --- | --- |
| `README.md` | Entry point, shipped portfolio, knowledge map, status |
| `docs/goals.md` | Phase 1 completed milestones & Phase 2 objectives |
| `docs/environment.md` | Active `YODA` + CI setup, production build traps, historical `W11-4NSYSB4` SAM/licensing audit |
| `docs/install-guide.md` | Step-by-step Build Tools CLI provisioning guide |
| `docs/devmode-limitations.md` | Retail-verified Xbox Dev Mode limits (RAM, stack, tile-launch kill, audio, display, input/mouse, optical CD, CRT) |
| `docs/memory-architecture.md` | Retail Series X RAM internals: 5,120 MB GameOS partition, 1,024 MB `MapView` quota, GDDR6 vs NVMe bandwidth, transparent 8–16 GB VEH + ZRAM pager |
| `docs/native-package-management.md` | 11-way loopback/IPC matrix & proven native `PackageManager` (`rescap:packageManagement`) standalone `.msix` store blueprint |
| `docs/xbox-web-portal-blueprint.md` | Full On-Xbox Web Portal, Homebrew Store, File Manager & Live Telemetry Dashboard architecture (synthesizing `x-files-uwp`, `xb-homebrew-vault`, and `xbox-probe` + live Series X API measurements) |
| `docs/xb-vault-uwp-plan.md` | Draft implementation plan (M0→M6) for writing `xb-homebrew-vault` natively on Xbox, referencing donor repositories with ~80% reusable code |
| `docs/dynarec-jit.md` | W^X reality (`RX -> RW` fails!), Dual-View RW/RX mapping, arena sizing, emitter/TLB/SMC/RSP JIT lessons |
| `docs/vulkan-dozen.md` | Vulkan 1.2 via `marcelofrau/mesa-uwp` (`vulkan_dzn.dll`), `SraKmd_arden` caps, DXIL/cache/barrier/D-35 fixes, rendering comparison |
| `docs/rust-uwp.md` | Tier-3 `x86_64-uwp-windows-msvc` `staticlib` + `-Z build-std`, crate matrix, production pitfalls |
| `docs/filesystem.md` | `*FromAppW`, `runFullTrust`, `FileOpenPicker`, `CustomDevice` optical CD, NTFS USB `icacls` |
| `docs/port-recipe.md` | Battle-tested 2026 port blueprint (C++20 / Rust / Vulkan / XAudio2 DRC / HTTP probe / CI) |
| `docs/stack-inventory.md` | Shipped portfolio & ecosystem library inventory |
| `docs/deploy.md` | Signing, `build_number.txt` WFP rule, `windows-2025` CI ZIPs, Device Portal `:11443`, HTTP probes |
| `docs/probe-harness.md` | Xbox Dev Mode Probe Harness (`harness/`), HTTP `:8765`, CLI & workspace skill |
| `docs/device-portal-api.md` | Live-verified Xbox Series X Device Portal (`:11443`) REST API map (104 routes) |
| `docs/experiments/2026-12-29-series-x-baseline.md` | Retail Series X (`26100.9691`) baseline & Phase 2 measurements (memory >5 GB, loopback/IPC, D3D12, PE/WinRT, FFI/x64/DLL upload) |
| `docs/experiments/2026-12-29-memx-exploration.md` | Deep >5 GB memory exploration (VM census, dirty file views, placeholder alias dedup, unbuffered NVMe 2 GB/s, IoRing) |
| `docs/experiments/2026-12-29-bench-stress-codec-zram.md` | Sustained 6-core CPU/RAM stress, LZ4/zstd codecs, IoRing reads, and proven 12 GB multi-threaded ZRAM v2 pager |
| `docs/spikes/{sdl3,rust}.md` | Completed spike records (superseded by `Ymir` and `gopher64`) |
| `docs/targets/{ymir,gopher64,mame}.md` | Port dossiers (`Ymir` shipped, `gopher64` shipped, `MAME` in progress) |
| `scripts/provision-uwp.cmd` | Build Tools CLI provisioning script |

## Conventions

- **Diagrams are always Mermaid**, never ASCII art.
- **Cite every non-obvious claim** with `repo/path/file:line`, commit SHA, or
  measured Xbox log output.
- **Verify Visual Studio component IDs against local `catalog.json`** before
  writing them into docs or scripts (`vs_installer.exe modify --add` ignores
  unknown IDs silently).
- **Commit messages explain *why*, not just *what*.**
