# Target Dossier — gopher64 (SHIPPED: `uwp-v1.2.6.925`)

**Status: SHIPPED and verified on retail Xbox Series X|S.**

In September 2026, this dossier concluded `gopher64` was *"the least likely to
succeed soon"* because of three seemingly fatal blockers: Tier-3 Rust `std`,
Vulkan (`parallel-rdp`), and N64 dynamic recompilation under UWP W^X. By
December 2026, **all three blockers were solved and shipped together** at locked
~60 VI/s on retail Xbox Series hardware.

- Repository: [`marcelofrau/gopher64`](https://github.com/marcelofrau/gopher64)
  (local clone `F:\workspace\gopher64`, fork of `gopher64/gopher64` `1.2.6`)
- Latest shipped release: **`uwp-v1.2.6.925`** (HEAD `e7d0afa`, build number
  `925` in `uwp/build_number.txt:1`)
- Companion Mesa fork: [`marcelofrau/mesa-uwp`](https://github.com/marcelofrau/mesa-uwp)
  (branch `gopher64/dzn-xbox`, HEAD `f73a118f147`)

---

## How All Three "Fatal Blockers" Were Conquered

| September 2026 Blocker | December 2026 Shipped Solution | Deep-Dive Doc |
| --- | --- | --- |
| **1. Tier-3 Rust `std`** (`x86_64-uwp-windows-msvc`) | Builds cleanly on pinned stable `rustc 1.100.1` via `RUSTC_BOOTSTRAP=1` + `-Z build-std=std,panic_abort` + `clang-cl` (`target-cpu=x86-64-v3`, `tune-cpu=znver2`), linked as `staticlib` into a C++17 UWP host with `dumpbin /imports` audit. Full `std`, `tokio`, `reqwest`/`rustls`/`ring`, and WebRTC/GGRS netplay work on Xbox. | [rust-uwp.md](../rust-uwp.md) |
| **2. Vulkan (`parallel-rdp`)** | Loaded directly via `LoadPackagedLibrary(L"vulkan_dzn.dll", 0)` -> `negotiate(5)` -> `vk_icdGetInstanceProcAddr` (bypassing `vulkan-1.dll`) against Xbox-patched **Mesa Dozen (`vulkan_dzn.dll`)** + Microsoft-signed `dxil.dll` (`1.9.2602.17`). Fixed the RDNA2 DXIL `readnone` atomic DCE bug (`0dba19b733d`), `native16=0` `optimize_nir` hang, `WRITE_COMBINE` + `WRITE_BACK`/`clflush` readbacks (`rdp_sync` -> `0.04 ms`), and indirect dispatch copies (`1.086 -> 0.027 ms`). | [vulkan-dozen.md](../vulkan-dozen.md) |
| **3. Dynarec under W^X** | Custom ~12,154-LoC pure-Rust x86-64 **VR4300 + RSP block dynarec** (zero extra Cargo deps, `std::mem::offset_of!`, 500M-insn × 7-ROM lockstep oracle) backed by **Dual-View RW/RX section mapping** (`CreateFileMappingFromApp` + two `MapViewOfFileFromApp` views), bypassing retail Xbox's `RX -> RW` re-protection failure. 256 MiB VR4300 + 32 MiB RSP arenas, 0 flushes. | [dynarec-jit.md](../dynarec-jit.md) |

---

## Shipped Architecture

```mermaid
flowchart TD
    HOST["C++17 UWP Host (uwp/gopher64-uwp.vcxproj)
    VS 2026 v145, AVX2, StackReserveSize=8388608
    /ZW ONLY on uwp/host/main.cpp (LocalFolder, FileOpenPicker)"] --> SHELL["ImGui Frontend Shell (imgui_impl_sdlrenderer3)
    Library grid, box art, netplay rooms, settings
    Torn down before game launch (1 CoreWindow = 1 swapchain)"]
    HOST -->|"C ABI: gopher64_uwp_main"| RUST["Rust Core staticlib (x86_64-uwp-windows-msvc)
    Edition 2024, rustc 1.100.1, -Z build-std=std,panic_abort"]
    RUST --> JIT["VR4300 + RSP x86-64 Block Dynarec (~12.1k LoC)
    Dual-View RW/RX Arena (256 MiB + 32 MiB), Flat Soft-TLB,
    virtual jr_cache, SMC strikes, spin/semaphore fast-service"]
    RUST --> VK["parallel-rdp / Granite -> Direct ICD Loader
    vulkan_dzn.dll (marcelofrau/mesa-uwp) + dxil.dll -> Xbox D3D12"]
    RUST --> PAUSE["In-Game Pause Overlay (D-45)
    CPU-rasterized ImGui alpha-blended at VI boundary"]
    HOST --> AUD["Native XAudio2 + DRC + Short-Gap Concealment
    & Pitch-Preserving Time Stretch (D-08/D-37/D-41)"]
    HOST --> PROBE["HTTP Probe Server (:8765)
    /status, /perf, /mode?dynarec=0|1|2, /logs, remote control"]

    style HOST fill:#1f6feb,color:#fff
    style RUST fill:#238636,color:#fff
    style JIT fill:#9e6a03,color:#fff
    style VK fill:#9e6a03,color:#fff
```

---

## Verified Retail Xbox Series Performance

Measured on retail Xbox Series hardware (`gopher64/docs/xbox-port/26-dynarec-checklist.md:40-42,161-221`):

- **Super Mario 64:** `59.86–60.0 VI/s` (`0` frames > 20 ms at 1×; `60.0 VI/s` at
  2× Sharp Bilinear)
- **Mario Kart 64:** `59.90 VI/s`
- **Cruis'n USA (race):** `32–40.5 VI/s` (interpreter) → **`59.85 VI/s`**
  (`0` frames > 33 ms; RSP halved `9.37 -> 4.64 ms`; indirect pool
  `1.086 -> 0.0271 ms`)
- **Cruis'n World:** `59.45 VI/s` (`0` frames > 33 ms)
- **GoldenEye 007:** `43.2 VI/s` (interpreter) → **`58.05 VI/s`** (`rdp_sync`
  `0.04 ms` avg)
- **Perfect Dark:** `~35 VI/s` (interpreter) → **`52.8 VI/s`** (`174 MiB` arena
  peak, `0` flushes, `~1,100 / 5,120 MB` RAM)
- **Netplay (D-46):** WebRTC (`matchbox_socket`) + `ggrs` + Nostr TLS relays
  verified live Xbox↔PC over Wi-Fi and 5G with `0` desyncs.

---

## Upstream Fidelity & CI Discipline

- `main` mirrors `upstream/main`; port code lives on `uwp/main` with positive
  gating (`cfg(target_vendor = "uwp")`, `#ifdef GOPHER64_UWP`, `// UWP-PORT: (D-xx)`).
- `.github/workflows/uwp.yml` (`windows-2025`) installs matching `clang-cl`,
  caches `SDL3-uwp` and SHA-pinned Mesa Dozen + `dxil.dll`, builds Rust + host
  `.vcxproj`, enforces `audit-imports.ps1`, and packages `uwp-vX.Y.Z.R` draft
  releases with `VCLibs` and `Install.ps1`.
