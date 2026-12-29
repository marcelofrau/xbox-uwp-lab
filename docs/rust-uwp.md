# Rust on Xbox Dev Mode UWP — Proven Production Architecture

In September 2026, Rust on Xbox UWP was an unproven high-risk spike blocked on
whether Tier-3 `x86_64-uwp-windows-msvc` `std` still compiled. By December 2026,
**full Rust `std` (including multi-threaded `tokio`, `reqwest`/`rustls`, WebRTC
netplay, and a 12k-LoC x86-64 dynarec) is proven and shipping on retail Xbox
Series X|S** in [`gopher64`](https://github.com/marcelofrau/gopher64)
(`uwp-v1.2.6.925`).

Two approaches were explored across the workspace; only one is recommended for
production ports.

---

## 1. Two Approaches Compared

| Dimension | `gopher64` (Shipping, **Recommended**) | `hello-uwp-rust` (Early PoC) |
| --- | --- | --- |
| Rust target | **Tier-3 `x86_64-uwp-windows-msvc`** (`-Z build-std=std,panic_abort` via `RUSTC_BOOTSTRAP=1`) | Desktop `x86_64-pc-windows-msvc` (avoids `rust-lang/rust#138257` `NtOpenFile` issue) |
| Linkage | **`staticlib`** (`gopher64.lib`) linked by MSVC MSBuild | `cdylib` (`hello_uwp_rust.dll`) via P/Invoke |
| Host shell | Native C++17 UWP `.vcxproj` (`SDL3-uwp`, `/ZW` only on `main.cpp`) | C# XAML UWP (`SwapChainPanel` + `CreateSwapChainForComposition`) |
| CRT / Import hygiene | Store CRT swap (`WindowsApp.lib`), gated by `audit-imports.ps1` (`dumpbin /imports`) | Desktop CRT + `runFullTrust` |
| Console verification | **Shipped & verified on retail Xbox Series X|S** (`1.2.6.925`) | Unverified on console (`hello-uwp-rust/docs/00-OVERVIEW.md:85`) |

**Key correction from early ecosystem notes:** While some community docs still
claim `x86_64-uwp-windows-msvc` is unusable because of `rust-lang/rust#138257`
(`NtOpenFile` in `std::fs::remove_dir_all`), `gopher64` proved that building a
**`staticlib` with `-Z build-std=std,panic_abort` on pinned stable Rust via
`RUSTC_BOOTSTRAP=1`** compiles cleanly, links cleanly against the Store CRT in
MSBuild, passes strict `dumpbin /imports` audits, and runs reliably on retail
Xbox (`gopher64/docs/xbox-port/05-rust-uwp-toolchain.md:1-58`,
`03-decisions.md:38-86`).

---

## 2. Proven Architecture (`staticlib` + Native C++ UWP Shell)

```mermaid
flowchart TD
    M["Package.appxmanifest
    AppContainer x64, v145 (VS 2026)
    StackReserveSize=8388608"] --> S
    S["C++17 UWP Host (.vcxproj)
    CompileAsWinRT (/ZW) ONLY on main.cpp
    Owns WinMain (via SDL3-uwp), LocalFolder, FileOpenPicker,
    ImGui shell, XAudio2, HTTP probe (:8765), Store CRT link"] -->|"C ABI
    gopher64_uwp_main / set_root"| R
    R["Rust staticlib (x86_64-uwp-windows-msvc)
    RUSTC_BOOTSTRAP=1, -Z build-std=std,panic_abort
    clang-cl + llvm-lib, target-cpu=x86-64-v3, tune-cpu=znver2
    Full std: tokio, reqwest/rustls, GGRS/WebRTC, custom dynarec"] --> D
    D["Packaged DLLs (App CRT)
    SDL3.dll, SDL3_ttf.dll, vulkan_dzn.dll, dxil.dll"]

    style S fill:#1f6feb,color:#fff
    style R fill:#238636,color:#fff
    style D fill:#9e6a03,color:#fff
```

Why `staticlib` + C++ MSBuild host wins:
- The C++ `.vcxproj` owns the final `link.exe` step, handling the UWP Store CRT
  swap (`WindowsApp.lib`, `vccorlib`, `vcruntime`/`ucrt` Store variants) and
  `/APPCONTAINER` cleanly without fighting Cargo linker flags.
- Isolating `/ZW` (C++/CX) to a single `main.cpp` translation unit keeps both
  Rust and all other C++ files standard (`gopher64/uwp/gopher64-uwp.vcxproj:66`).
- `panic = "abort"` eliminates unwinding across the FFI boundary, avoids runtime
  `dbghelp` unwinding dependencies, and removes the need for dynamic `.pdata`
  unwind registration in JIT trampolines.

---

## 3. Exact Working Toolchain & Build Invocation

Verified on pinned `rustc 1.100.1` (`rust-toolchain.toml:2`, edition `2024`),
`1.99.1` (`39.25 s`), and `nightly-2026-09-08` (`50.51 s`)
(`gopher64/docs/xbox-port/05-rust-uwp-toolchain.md:16-23`,
`scripts/uwp/build.ps1:37-97`):

1. Install the `rust-src` component matching the pinned toolchain.
2. Configure `.cargo/config.toml` for the UWP target (Zen 2 CPU tuning for Xbox
   Series X|S):

```toml
[target.x86_64-uwp-windows-msvc]
rustflags = ["-C", "target-cpu=x86-64-v3", "-Z", "tune-cpu=znver2"]

[env]
CC_x86_64_uwp_windows_msvc = "clang-cl"
CXX_x86_64_uwp_windows_msvc = "clang-cl"
AR_x86_64_uwp_windows_msvc = "llvm-lib"
```

3. Build the `staticlib`:

```powershell
$env:RUSTC_BOOTSTRAP = "1"
$env:RUSTC = "<rustup-sysroot>\bin\rustc.exe"   # prevent standalone rustc shadowing!
$env:LIB = ($env:LIB -replace '\\store(?=(;|$))', '') # strip \store for Cargo!

rustup run 1.100.1 cargo rustc --locked --lib --crate-type staticlib `
  --target x86_64-uwp-windows-msvc --no-default-features `
  -Z build-std=std,panic_abort `
  --config .cargo/uwp-links.toml `
  --config "profile.release.panic='abort'" `
  --release `
  --config profile.release.codegen-units=1 `
  --config "profile.release.lto='fat'" `
  -- --print native-static-libs
```

---

## 4. Production Build Pitfalls (Hard-Won Lessons)

Every one of these caused real build or runtime bugs during `gopher64` bring-up:

1. **Stale hashed vs. unhashed `.lib` in `target/.../deps/`:** Newer Cargo
   writes `<profile>\crate.lib` while older builds left `deps\crate-<hash>.lib`
   or stale `deps\crate.lib` — MSBuild silently linked a 7-day-old archive!
   Always pick the newest `.lib` by timestamp and atomically copy it to the
   expected link path (`gopher64/scripts/uwp/build.ps1:106-119`,
   `handoff-archive/2026-12-07-14.md:174-179`).
2. **Strip `\store` from `LIB` during Cargo builds:** Cargo needs desktop import
   libs while compiling `std` / build scripts; strip trailing `\store` segments
   from `LIB` for Cargo (`scripts/uwp/common.ps1:48-55`), and let MSBuild link
   against the Store CRT afterwards.
3. **Pin `RUSTC` and newest `clang-cl`:** Standalone `rustc` on `PATH` causes
   `E0514` ABI mismatch against `rustup`; older VS-bundled `clang-cl` triggers
   `STL1000` errors with newer MSVC STL (`scripts/uwp/build.ps1:29-33,91-94`).
4. **Never pass `-flto=thin` to C/C++ objects inside the staticlib:** MSVC
   `link.exe` cannot read LLVM bitcode archived into `.lib` (`build.rs:248-255`).
   Rust-side `lto = "fat"` runs *before* archiving and is safe.
5. **`cc-rs` does not define `WINAPI_FAMILY`:** Explicitly define
   `WINAPI_FAMILY=WINAPI_FAMILY_APP` and `_XBOX_UWP` in `build.rs` for any C/C++
   sources compiled via `cc`, and force-include a small compat header
   (`/FIuwp/compat/...`) to stub desktop-only declarations such as `MessageBoxA`
   (`build.rs:171-188`, `uwp/compat/g64_uwp_compat.h:1-36`).
6. **Gate every build with `dumpbin /imports`:** `scripts/uwp/audit-imports.ps1:28-46`
   automatically fails the build if any binary imports `winmm.dll`, `user32.dll`,
   `gdi32.dll`, `shell32.dll`, `dwmapi.dll`, `uxtheme.dll`, `advapi32.dll`
   (except ETW `EventRegister`/`EventUnregister`/`EventWriteTransfer`), desktop
   CRTs (`vcruntime140.dll`, `msvcp140.dll`), or any Debug CRT.
7. **Stack reserve size:** Default 1 MiB stack overflows on deep Rust call
   stacks (e.g., `postcard` savestate deserialization) — set
   `<StackReserveSize>8388608</StackReserveSize>` in the host `.vcxproj`
   (`gopher64-uwp.vcxproj:60`, commit `40d3f71`).

---

## 5. Verified `std` & Crate Compatibility Matrix (Retail Xbox Series)

Measured on retail Xbox Series X|S (`gopher64/Cargo.toml:34-75`,
`05-rust-uwp-toolchain.md:62-91`, `03-decisions.md` D-05/D-11/D-15/D-46):

| Crate / `std` Subsystem | Retail Xbox Status | Notes / Replacement |
| --- | --- | --- |
| `std::fs` | **Works** | Requires `runFullTrust` + `broadFileSystemAccess` (and `icacls` grant on external NTFS USB drives) |
| `std::thread`, `std::sync`, `std::time::Instant` | **Works** | Verified under heavy multi-threaded emulation + netplay |
| `tokio` (`rt-multi-thread`, `fs`, `macros`) | **Works** | **Drop the `process` feature** |
| `reqwest` + `rustls` | **Works** | Drop `system-proxy` (no registry in AppContainer); use **`ring` + `webpki-roots`** instead of `aws-lc-rs` (D-11) |
| `matchbox_socket` (WebRTC) + `ggrs` + `tokio-tungstenite` | **Works** | Verified live Xbox↔PC netplay over Wi-Fi and 5G with 0 desyncs (D-46) |
| UDP broadcast + TCP listeners (`std::net` / Winsock2) | **Works** | Requires `internetClient`, `internetClientServer`, `privateNetworkClientServer` |
| `spin_sleep` | **Blocked** | Imports `winmm.dll` (`timeBeginPeriod`). Replace with `CreateWaitableTimerExW(HIGH_RESOLUTION)` + 1.8 ms spin tail (`src/ui/uwp/time.rs`) |
| `dirs` | **Blocked** | Imports `shell32.dll`. Inject `LocalFolder` from the C++ host (`gopher64_uwp_set_root`) |
| `mimalloc` | **Excluded** | Use system heap on UWP (D-15) |
| `slint`, `rfd`, `open`, `winresource` | **Excluded** | Desktop GUI/shell crates; omit via `--no-default-features` and `build.rs` guards |
| `sdl3-sys` / `sdl3-ttf-sys` | **Works (prebuilt)** | Disable `build-from-source*`; link prebuilt `SDL3-uwp` DLLs via generated `.cargo/uwp-links.toml` (`scripts/uwp/gen-links.ps1`) |
