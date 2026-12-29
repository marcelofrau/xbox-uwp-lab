# Spike 2 — Rust on Xbox (PASSED / Shipped in `gopher64`)

**Status: PASSED and shipped on retail Xbox Series X|S.**

Originally framed in September 2026 as the highest-risk experiment in the lab —
uncertain whether Tier-3 `x86_64-uwp-windows-msvc` could even compile `std`.
Both an early standalone PoC (`hello-uwp-rust`) and a full production N64
emulator ([`gopher64`](../targets/gopher64.md), `uwp-v1.2.6.925`) resolved
every phase of this spike.

Full production recipe and crate compatibility matrix live in
[rust-uwp.md](../rust-uwp.md).

---

## Phase A — Does Tier-3 `std` Still Build?

**Result: YES — and you don't even need a nightly channel.**

- `gopher64` compiles Tier-3 `x86_64-uwp-windows-msvc` on **pinned stable
  Rust** (`rustc 1.100.1`, edition `2024`; also verified on `1.99.1` in `39.25 s`
  and `nightly-2026-09-08` in `50.51 s`) using `RUSTC_BOOTSTRAP=1` + `rust-src`
  + `-Z build-std=std,panic_abort` (`gopher64/docs/xbox-port/05-rust-uwp-toolchain.md:16-23`,
  `scripts/uwp/build.ps1:37-97`).
- No `#![no_std]` fallback was needed.
- **Early PoC contrast (`F:\workspace\hello-uwp-rust`):** Avoided
  `x86_64-uwp-windows-msvc` due to `rust-lang/rust#138257` (`NtOpenFile` in
  `std::fs::remove_dir_all`), compiling a desktop `x86_64-pc-windows-msvc`
  `cdylib` hosted by a C# XAML `SwapChainPanel` shell (unverified on console).
  `gopher64` proved the cleaner, Store-CRT-compliant Tier-3 `staticlib` path
  works on real hardware.

---

## Phase B — Rust `staticlib` Behind a Native C++ UWP Shell

**Result: PASSED — exact architecture predicted by this lab works in production.**

- Rust emits `crate-type = ["staticlib"]` for `x86_64-uwp-windows-msvc` with
  `clang-cl` / `llvm-lib`, `-C target-cpu=x86-64-v3 -Z tune-cpu=znver2`, and
  `panic = "abort"` (fat LTO on Rust; no `-flto=thin` on C/C++ objects).
- A C++17 UWP `.vcxproj` host (`AppContainerApplication=true`, `v145`,
  `StackReserveSize=8388608`, `/ZW` isolated to `uwp/host/main.cpp`) links
  `gopher64.lib` + `WindowsApp.lib` + Store CRT and runs `dumpbin /imports`
  (`audit-imports.ps1`) to reject any forbidden desktop DLLs.
- Key build fixes discovered:
  - Strip trailing `\store` from `LIB` during the Cargo invocation (`common.ps1:48-55`).
  - Pin `RUSTC` to the `rustup` sysroot binary and select the newest `clang-cl`.
  - Copy the newest timestamped `gopher64.lib` atomically so MSBuild never links
    a stale hashed archive from `target/.../deps/`.

---

## Phase C — Retail Xbox `std` & Crate Capability Table

Verified live on retail Xbox Series X|S (`gopher64 1.2.6.925`):

| Subsystem | Outcome | Details |
| --- | --- | --- |
| `std::fs` (LocalFolder & external paths) | **PASS** | Works under `runFullTrust` + `broadFileSystemAccess` (+ `icacls` grant on external NTFS USB) |
| `std::thread` & `std::sync` | **PASS** | Multi-threaded emulation, audio, and probe server verified |
| `std::time::Instant` | **PASS** | Works; replace `spin_sleep` (`winmm`) with `CreateWaitableTimerExW(HIGH_RESOLUTION)` + spin tail |
| `tokio` (`rt-multi-thread`, `fs`, `macros`) | **PASS** | Drop the `process` feature |
| `reqwest` + `rustls` | **PASS** | Drop `system-proxy`; use `ring` + `webpki-roots` (not `aws-lc-rs`) |
| `std::net` / UDP / TCP / WebRTC (`matchbox_socket` + `ggrs` + Nostr TLS) | **PASS** | Live Xbox↔PC netplay verified over Wi-Fi and 5G with 0 desyncs |
| `std::process` | **Not used** | Excluded (AppContainer process-launch limits) |

---

## Success Criteria — Final Checklist

- [x] Phase A outcome recorded (`-Z build-std=std,panic_abort` passes on pinned
      `1.100.1` via `RUSTC_BOOTSTRAP=1`).
- [x] Rust compiles to `staticlib` for `x86_64-uwp-windows-msvc`.
- [x] C++ UWP shell links it cleanly against the Store CRT and passes
      `dumpbin /imports`.
- [x] Signed MSIX installs and runs on retail Xbox Series X|S.
- [x] Full `std` and crate capability matrix verified on real hardware (far
      beyond a hello-world color clear — full N64 emulation + Vulkan Dozen +
      Dual-View JIT + WebRTC netplay at 60 VI/s).
