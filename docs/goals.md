# Goals

## Context

This repository started in September 2026 to answer three foundational questions
before porting any C++ or Rust software to Xbox Series X|S Developer Mode (UWP):
could the toolchain build UWP cleanly, what does the platform actually allow and
forbid, and could SDL3 and Rust survive contact with an AppContainer?

By December 2026, **all Phase 1 questions are answered — not merely by hello-world
spikes, but by multiple full emulators shipping on retail Xbox Series X|S**
(`Ymir`, `gopher64`, `dosbox-pure-uwp`, `scummvm-uwp`, `x-files-uwp`,
`xb-homebrew-vault`).

`xbox-uwp-lab` is now a **living systems-engineering handbook and R&D hub** for
Xbox Dev Mode UWP: recording verified console measurements, production port
patterns (C++20, Rust `std`, Vulkan via Mesa Dozen, Dual-View RW/RX dynarecs,
XAudio2 DRC, physical optical CD-ROMs), tracking in-progress ports (`mame-uwp`),
and designing the next-generation **Agent-Driven Xbox Probe Harness**.

---

## Phase 1 Objectives — Completed (Sep–Dec 2026)

- [x] **Prove the environment.** Provisioned MSVC `v145` + Windows SDK
  `10.0.26100.0` locally and validated unattended `windows-2025` GitHub Actions
  MSIX release pipelines across `Ymir`, `gopher64`, and `dosbox-pure-uwp`.
  Licensing basis documented in [environment.md](environment.md).
- [x] **Map the platform from evidence.** Measured Game Mode (`5,120 MB`) vs.
  App Mode (`~1 GB`), solved the Xbox tile-launch kill (`scummvm-uwp` `58a476e`),
  discovered the SDL3 WASAPI deadlock → XAudio2 DRC pattern, mapped retail
  `SraKmd_arden` D3D12 caps (`sm=0x64`, `native16=0`), solved retail `RX -> RW`
  failure with Dual-View RW/RX JIT mapping, and proved physical optical CD-ROM
  streaming.
- [x] **Prove SDL3 + C++20 on Xbox (Spike 1).** Superseded by shipping
  [`Ymir`](targets/ymir.md) (`uwp-v0.4.4.1440`) and
  [`gopher64`](targets/gopher64.md) (`uwp-v1.2.6.925`).
- [x] **Prove Rust + Vulkan + Dynarec on Xbox (Spike 2).** Superseded by
  shipping [`gopher64`](targets/gopher64.md) (`uwp-v1.2.6.925`): Tier-3
  `x86_64-uwp-windows-msvc` `staticlib` with full `std` + `parallel-rdp` over
  Mesa Dozen (`marcelofrau/mesa-uwp`) + 12k-LoC Dual-View RW/RX VR4300/RSP
  dynarec running at ~60 VI/s.

---

## Phase 2 Objectives — Active (Dec 2026+)

1. **Keep the handbook authoritative and sourced.** Every new Xbox discovery,
   OS regression, Mesa Dozen commit, or toolchain pitfall gets distilled here
   with `repo/file:line` and commit citations so future ports start from truth
   rather than folklore.
2. **Build the Agent-Driven Xbox Probe Harness** ([probe-harness.md](probe-harness.md)).
   A minimal, hardened UWP probe app combining Winsock2 HTTP/JSON endpoints
   (`:8765`) + embedded Lua 5.4 dynamic scripts (`uwp-xray-depot` pattern) +
   PC-side MCP bridge (`xbox-probe-mcp`) so AI agents can empirically test
   undocumented UWP APIs, driver capabilities, memory ceilings, and OS limits
   directly on Series X|S hardware and write verified findings back to this lab.
3. **Unblock MAME UWP** ([targets/mame.md](targets/mame.md)). Finish M0
   (`0.237` `SUBTARGET=arcade`, 8 errors left), restore UWP OSD forward to
   `0.289`, and apply the proven Dual-View RW/RX DRC allocator.

---

## Non-goals

- Modifying, maintaining, or merging the shipping port repositories into this
  hub. Each port keeps its own repository; `xbox-uwp-lab` stays the central
  knowledge base (and optional home for probe harness specifications/tooling if
  approved).
- Microsoft Store submission. Dev Mode sideloading is the sole distribution
  target.
- ARM64 console targets. Xbox Series X|S hardware is x64 (Zen 2, AVX2).
- Sandbox escape or security-control bypasses. All research stays strictly
  within sanctioned Xbox Developer Mode UWP APIs and capabilities.
