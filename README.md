<p align="center">
  <img src="docs/assets/social-preview-small.jpg" alt="Xbox UWP Lab — Dev Mode Research • Rust • Vulkan • Dynarec" width="100%" />
</p>

# xbox-uwp-lab

Systems-engineering handbook, research hub, and R&D lab for porting C++, Rust,
Vulkan, and JIT/dynarec software to **Xbox Series X|S Developer Mode (UWP)**.

Everything in this repository is grounded in **retail Xbox Series hardware
measurements**, verified commits, and exact `file:line` citations extracted from
shipping ports — no folklore, no guesswork.

```mermaid
flowchart LR
    subgraph CORE["Platform Truth (Retail Xbox Verified)"]
        ENV["Toolchain & CI
        VS 2026 v145 + windows-2025
        docs/environment.md"]
        LIM["Dev Mode Limits
        5 GB Game Mode, Tile-Launch Kill,
        XAudio2 DRC, Optical CD, Mouse Allowlist
        docs/devmode-limitations.md"]
        FS["Filesystem & I/O
        *FromAppW, NTFS icacls, SCSI CD
        docs/filesystem.md"]
    end

    subgraph BREAK["Proven Breakthroughs (2026)"]
        RUST["Tier-3 Rust std (staticlib)
        x86_64-uwp-windows-msvc + -Z build-std
        docs/rust-uwp.md"]
        VK["Vulkan 1.2 via Mesa Dozen
        SraKmd_arden SM 6.4, DXIL readnone fix,
        WC + clflush, D-35 indirect skip
        docs/vulkan-dozen.md"]
        JIT["Dynarec / JIT under W^X
        RX->RW fails -> Dual-View RW/RX Arena,
        256 MiB, VR4300 + RSP @ 60 VI/s
        docs/dynarec-jit.md"]
    end

    subgraph NEXT["Shipping & Next"]
        SHIP["Shipped Ports
        Ymir 0.4.4.1440 • gopher64 1.2.6.925
        DOSBox Pure 1.1.0 • ScummVM 2026.4"]
        MAME["In Progress
        MAME UWP (0.237 -> 0.289)
        docs/targets/mame.md"]
        PROBE["Active: Agent Probe Harness (v0.1.0.9)
        HTTP :8765 + TV HUD + Device Portal CLI
        FFI / Dual-View x64 / Live DLL Upload
        12 GB ZRAM v2 • IoRing 2 GB/s • PackageManager
        docs/probe-harness.md"]
    end

    ENV --> RUST
    LIM --> VK
    LIM --> JIT
    FS --> SHIP
    RUST --> SHIP
    VK --> SHIP
    JIT --> SHIP
    JIT --> MAME
    LIM --> PROBE

    style RUST fill:#238636,color:#fff
    style VK fill:#238636,color:#fff
    style JIT fill:#238636,color:#fff
    style SHIP fill:#1f6feb,color:#fff
    style PROBE fill:#9e6a03,color:#fff
```

---

## Status (December 2026)

- **Phase 1 — Complete.** The original September 2026 questions (MSVC UWP
  toolchain, SDL3 spike, Rust spike, W^X JIT viability, Vulkan viability) are
  all **answered and proven on retail Xbox Series X|S** by shipping emulators:
  - [**Ymir UWP**](docs/targets/ymir.md) (`uwp-v0.4.4.1440`) — Sega Saturn in
    C++20 + `SDL3-uwp 3.4.16`, native D3D12 + HLSL SM 6.0 CRT, XAudio2 DRC,
    **physical Xbox optical CD-ROM streaming**, Saturn BIOS Shell UI, HTTP probe
    `:8765`.
  - [**gopher64 UWP**](docs/targets/gopher64.md) (`uwp-v1.2.6.925`) — N64 in
    **Tier-3 Rust `1.100.1` (`x86_64-uwp-windows-msvc` `staticlib`)**,
    `parallel-rdp` over **Vulkan 1.2 / Mesa Dozen (`marcelofrau/mesa-uwp`)**,
    ~12.1k-LoC **Dual-View RW/RX VR4300 + RSP dynarec** (~60 VI/s), WebRTC/GGRS
    netplay, HTTP probe `:8765`.
  - [**dosbox-pure-uwp**](https://github.com/marcelofrau/dosbox-pure-uwp)
    (`v1.1.0.265`) & [**scummvm-uwp**](https://github.com/marcelofrau/scummvm-uwp)
    (`v2026.4.1.162`) — solved the Xbox tile-launch kill (ODS on libco stack +
    early `Activate`), XAudio2 DRC, x86 dynarec, and USB mouse identity research.
- **Phase 2 — Active:**
  - **[Agent-Driven Xbox Probe Harness](docs/probe-harness.md)** (`harness/`, `v0.1.0.9`) —
    live Xbox Dev Mode UWP probe app (Winsock2 HTTP `:8765`, live Direct2D TV
    HUD + keep-awake, Device Portal `:11443` CLI, **zero-rebuild Win64 FFI,
    Dual-View x64 micro-runner & <1 s compiled C++/Rust DLL upload/execution**,
    vendored LZ4/zstd ZRAM v2 & IoRing benchmarks, and workspace skill
    [`.agents/skills/xbox-probe/SKILL.md`](.agents/skills/xbox-probe/SKILL.md)).
    Already proved a **[12 GB multi-threaded VEH + LZ4 ZRAM pager in ~3.9 GB RAM
    with 2.09 GB/s IoRing NVMe](docs/memory-architecture.md)**, mapped the **[native
    `PackageManager` `UserMgr2` vs `DefaultAccount` boundary & proven LAN Companion
    Relay architecture](docs/native-package-management.md)**, and the full **[`xb-vault-uwp`
    On-Xbox Store & Web Portal plan](docs/xb-vault-uwp-plan.md)** on retail Xbox Series X.
  - **[MAME UWP](docs/targets/mame.md)** — `0.237` M0 bring-up (`1876 -> 8`
    errors left), restoring official UWP OSD forward to `0.289`
    (`SUBTARGET=arcade`) with Dual-View RW/RX DRC.

---

## Shipped Reference Portfolio

| Project | Release | Core Tech | Highlights |
| --- | --- | --- | --- |
| [**gopher64**](https://github.com/marcelofrau/gopher64) | `uwp-v1.2.6.925` | Rust `staticlib` + Mesa Dozen (Vulkan) + Dual-View JIT | ~60 VI/s N64, `parallel-rdp`, VR4300+RSP dynarec, WebRTC netplay |
| [**Ymir**](https://github.com/marcelofrau/Ymir) | `uwp-v0.4.4.1440` | C++20 + `SDL3-uwp 3.4.16` + Native D3D12 | 60 fps Sega Saturn, physical optical CD-ROM, HLSL CRT, Saturn Shell |
| [**mesa-uwp**](https://github.com/marcelofrau/mesa-uwp) | `gopher64/dzn-xbox` | Mesa 26.2.2 Dozen (`vulkan_dzn.dll`) | Retail Xbox Vulkan 1.2 fixes (`readnone` atomics, `clflush`, D-35) |
| [**dosbox-pure-uwp**](https://github.com/marcelofrau/dosbox-pure-uwp) | `v1.1.0.265` | C++ (VS 2026 `v145`) + D3D11 + XAudio2 DRC | x86 dynarec, `ProbeServer`, Edge-spoof mouse research |
| [**scummvm-uwp**](https://github.com/marcelofrau/scummvm-uwp) | `v2026.4.1.162` | C/C++ + libretro + D3D11 / Mesa GL | Solved Xbox tile-launch kill (`58a476e`), 2026.4.1git core |
| [**x-files-uwp**](https://github.com/marcelofrau/x-files-uwp) | Active | C#/XAML UWP + `*FromAppW` P/Invoke | Gamepad-first Xbox file manager |
| [**xb-homebrew-vault**](https://github.com/marcelofrau/xb-homebrew-vault) | Active | .NET 10 / Avalonia desktop manager | Device Portal `:11443`, SSH/SFTP, loopback exemption, catalog |
| [**uwp-xray-depot**](https://github.com/marcelofrau/uwp-xray-depot) | Active | C++17 TCP + Lua 5.4 REPL (`:9000–9009`) | Remote diagnostics & live Lua scripting engine |

---

## Documents

### Core Platform & Engineering Deep Dives

| Document | Purpose |
| --- | --- |
| [**docs/memory-architecture.md**](docs/memory-architecture.md) | **Retail Series X (`26100.9691`) RAM internals** — 5,120 MB GameOS Hyper-V partition proof, 1,024 MB `MapView` cap, GDDR6 vs NVMe bandwidth, and **proven 8–16 GB transparent VEH + ZRAM WorkRAM pager** |
| [**docs/native-package-management.md**](docs/native-package-management.md) | **Xbox UWP `PackageManager`, `DefaultAccount` Trap & Companion Relay** — 11-way loopback/IPC matrix, `UserMgr2`-only install erratum, and proven zero-SSH LAN Companion Relay (`xb-homebrew-vault 3.0.0`) |
| [**docs/xbox-web-portal-blueprint.md**](docs/xbox-web-portal-blueprint.md) | **On-Xbox Web Portal, Store & System Manager Blueprint** — live-verified native CPU/RAM/VRAM/IO/Net graphing APIs, `x-files-uwp` + `xb-homebrew-vault` + `xbox-probe` synthesis, sandbox boundaries & REST/WS spec |
| [**docs/xb-vault-uwp-plan.md**](docs/xb-vault-uwp-plan.md) | **Draft Plan: `xb-vault-uwp` (On-Xbox `xb-homebrew-vault`)** — concrete M0→M6 roadmap referencing donor codebases (`xb-homebrew-vault`, `x-files-uwp`, `xbox-probe`, `uwp-xray-depot`, `xbox-game-vault`) with ~80% code reuse |
| [**docs/dynarec-jit.md**](docs/dynarec-jit.md) | Retail Xbox W^X reality (`RX -> RW` fails!), Dual-View RW/RX section mapping, 256 MiB arena sizing, VR4300 + RSP emitter/TLB/SMC lessons |
| [**docs/vulkan-dozen.md**](docs/vulkan-dozen.md) | Vulkan 1.2 via `marcelofrau/mesa-uwp` (`vulkan_dzn.dll`), `SraKmd_arden` caps, DXIL `readnone` fix, `WRITE_COMBINE` + `clflush`, D-35, build recipe & renderer matrix |
| [**docs/rust-uwp.md**](docs/rust-uwp.md) | Production Tier-3 `x86_64-uwp-windows-msvc` `staticlib` (`-Z build-std=std,panic_abort`), crate compatibility matrix, build pitfalls |
| [**docs/devmode-limitations.md**](docs/devmode-limitations.md) | Retail-verified limits: 5,120 MB Game Mode, 8 MiB stack, solved tile-launch kill, SDL3 WASAPI deadlock -> XAudio2 DRC, USB mouse allowlist, optical CD-ROM, CRT traps |
| [**docs/port-recipe.md**](docs/port-recipe.md) | Battle-tested 2026 port blueprint (C++20 / Rust / Vulkan / XAudio2 DRC / ImGui / HTTP probe `:8765` / CI) |
| [**docs/filesystem.md**](docs/filesystem.md) | `*FromAppW`, `runFullTrust`, `FileOpenPicker` staging, `CustomDevice` optical SCSI, external NTFS USB `icacls` |
| [**docs/deploy.md**](docs/deploy.md) | Signing (incl. exact RDN order), `build_number.txt` WFP rule, `windows-2025` release ZIPs, Device Portal `:11443`, HTTP probes |
| [**docs/stack-inventory.md**](docs/stack-inventory.md) | Complete library, fork, and shipped-port ecosystem inventory |

### R&D, Toolchains, Spikes & Target Dossiers

| Document | Purpose |
| --- | --- |
| [**docs/probe-harness.md**](docs/probe-harness.md) | **Live (`v0.1.0.9`)** — Xbox Dev Mode Probe Harness (`harness/`), HTTP `:8765`, TV HUD, Device Portal CLI, **FFI / Dual-View x64 / <1 s compiled DLL upload**, LZ4/zstd ZRAM v2 & IoRing bench, & `.agents/skills/xbox-probe` |
| [**docs/device-portal-api.md**](docs/device-portal-api.md) | Live-mapped **Xbox Series X Device Portal (`:11443`) REST API** (104 routes, `DefaultUWPContentTypeToGame`, `/ext/screenshot`, `/api/registryeditor/*`) |
| [**docs/experiments/2026-12-31-package-manager-defaultaccount-audit.md**](docs/experiments/2026-12-31-package-manager-defaultaccount-audit.md) | **Retail Series X `PackageManager` `DefaultAccount` audit & Companion Relay proof** — full `AddPackage*`/`runFullTrust`/reboot matrix proving `UserMgr2`-only registration, plus live E2E proof of LAN Companion Relay `3.0.0` (XBVault UWP + X-Files) |
| [**docs/experiments/2026-12-29-series-x-baseline.md**](docs/experiments/2026-12-29-series-x-baseline.md) | **Live Series X (`26100.9691`) baseline & Phase 2 log** — 5,120 MB kernel proof, 16 GB NVMe `file_map`, VEH pager, native `PackageManager` (+ 12-31 erratum), 11-way loopback/IPC, FFI/x64/DLL upload |
| [**docs/experiments/2026-12-29-memx-exploration.md**](docs/experiments/2026-12-29-memx-exploration.md) | **Beyond 5 GB `memory-x` exploration** — VM census, dirty file views at commit ceiling, 64 KB placeholder alias dedup, Rtl XPRESS codecs, 2 GB/s unbuffered NVMe & IoRing caps |
| [**docs/experiments/2026-12-29-bench-stress-codec-zram.md**](docs/experiments/2026-12-29-bench-stress-codec-zram.md) | **Sustained load, LZ4/zstd & 12 GB ZRAM v2 pager proof** — 6-core CPU scaling (`35.6 GB/s` RAM), IoRing `2.09 GB/s`, file-backed vs pagefile view quotas, **12 GB guest RAM in ~3.9 GB (4 threads, 0 errors)** |
| [**docs/goals.md**](docs/goals.md) | Phase 1 completed milestones and Phase 2 objectives |
| [**docs/environment.md**](docs/environment.md) | Active personal desktop (`YODA`) + CI setup, production build traps, and historical corporate Build Tools licensing audit |
| [**docs/install-guide.md**](docs/install-guide.md) | Step-by-step Visual Studio Build Tools CLI provisioning guide |
| [**docs/spikes/sdl3.md**](docs/spikes/sdl3.md) | Spike 1 — **PASSED** (superseded by `Ymir` & `gopher64`) |
| [**docs/spikes/rust.md**](docs/spikes/rust.md) | Spike 2 — **PASSED** (superseded by `gopher64`) |
| [**docs/targets/ymir.md**](docs/targets/ymir.md) | Dossier — **SHIPPED** (`uwp-v0.4.4.1440`, Sega Saturn, C++20 + D3D12 + optical CD) |
| [**docs/targets/gopher64.md**](docs/targets/gopher64.md) | Dossier — **SHIPPED** (`uwp-v1.2.6.925`, N64, Rust + Mesa Dozen Vulkan + Dual-View dynarec) |
| [**docs/targets/mame.md**](docs/targets/mame.md) | Dossier — **IN PROGRESS** (`0.237` M0 bring-up at 8 errors left, targeting `0.289` `SUBTARGET=arcade`) |

## For agents picking this up

Read [CLAUDE.md](CLAUDE.md) for current status, conventions, read-only sibling
repo rules, and project subagents under [.claude/agents/](.claude/agents/).

## License

GPL-3.0. See [LICENSE](LICENSE).
