# The Xbox Dev Mode Port Recipe (2026 Edition)

Every shipping port across the workspace (`Ymir`, `gopher64`, `dosbox-pure-uwp`,
`scummvm-uwp`, `XBSX2`, `Starfox64Recomp-uwp`, `sm64ex-uwp`, `RetroArch`) has
converged on a proven blueprint. What started in September 2026 as a 5-step C++
checklist now covers **C++20, Rust, Vulkan (Mesa Dozen), XAudio2 DRC, JIT
dynarecs, gamepad-first UI shells, and CI release packaging**.

```mermaid
flowchart TD
    A["1. Isolate port code
    Wrap as staticlib/DLL, or positive-gated
    fork (YMIR_PLATFORM_UWP / GOPHER64_UWP)"] --> B["2. Store-mode host (.vcxproj or CMake)
    VS 2026 (v145), x64 AVX2/znver2,
    /ZW on main.cpp ONLY, 8 MiB stack"]
    B --> C["3. Proven subsystem stack
    D3D12 or Mesa Dozen (Vulkan)
    XAudio2 + DRC (skip SDL3 WASAPI!)
    WGI gamepad + *FromApp filesystem"]
    C --> D["4. Hardened lifecycle + HTTP probe
    Early Activate(), IsDebuggerPresent() ODS gate,
    Dual-View JIT (if dynarec), REST probe :8765"]
    D --> E["5. Automated gates & CI release
    dumpbin import audit, build_number.txt,
    windows-2025 CI -> signed MSIX + VCLibs ZIP"]

    style A fill:#1f6feb,color:#fff
    style C fill:#9e6a03,color:#fff
    style E fill:#238636,color:#fff
```

---

## 1. Upstream Isolation Strategy

Choose one of two proven layouts depending on how invasive the port is:

- **Wrapper + `staticlib` / DLL (best when upstream engine needs minimal
  changes):**
  - `gopher64`: Rust core builds as `staticlib` (`x86_64-uwp-windows-msvc`),
    linked into a port-owned `uwp/` MSBuild `.vcxproj`. Upstream touches are
    strictly positive-gated (`cfg(target_vendor = "uwp")`, `#ifdef GOPHER64_UWP`)
    with `// UWP-PORT: <reason> (D-xx)` markers; `main` mirrors `upstream/main`
    and port work lives on `uwp/main`
    (`gopher64/docs/xbox-port/00-upstream-fidelity-rules.md`).
  - `Starfox64Recomp-uwp`: `option(UWP_BUILD)` turns core into `STATIC`,
    `uwp/` builds the appx.
  - `scummvm-uwp`: RetroArch UWP shell loads stock `scummvm_libretro.dll`.
- **Single-macro positive-gated fork (best when core, VDP, and CMake change
  together):**
  - `Ymir`: `YMIR_PLATFORM_UWP` macro across core/frontend, port-owned
    `apps/ymir-sdl3/src/platform/uwp/` + `docs/uwp/` + `scripts/uwp/`, with
    separate `shell.toml` so upstream `settings.cpp` stays clean
    (`Ymir/docs/uwp/README.md:10-25`).

Never modify git submodules directly — wrap them with `/FI` force-included
compat headers or generated `OUT_DIR` translation units (`gopher64`), or fork
only the minimal dependency (`marcelofrau/mio` ~40-line `MIO_WINAPI_APP=1` patch
in `Ymir`).

---

## 2. Host Project, Toolchain & Manifest

- **Toolchain:** Visual Studio 2026 (`v145`, Windows SDK `10.0.26100.0`+,
  `MinVersion="10.0.17763.0"` or `10.0.19041.0`) — both `Ymir`, `gopher64`, and
  `dosbox-pure-uwp 1.1.0` run on `v145` locally and `windows-2025` in CI.
  Enable AVX2 (`/arch:AVX2`; Rust `-C target-cpu=x86-64-v3 -Z tune-cpu=znver2`)
  for Series X|S (note: excludes Xbox One Jaguar).
- **Store mode:**
  - MSBuild: `<AppContainerApplication>true</AppContainerApplication>`,
    `<ApplicationType>Windows Store</ApplicationType>`,
    **`<StackReserveSize>8388608</StackReserveSize>`** (8 MiB, prevents
    savestate stack overflows).
  - CMake: `set(CMAKE_SYSTEM_NAME WindowsStore)` with `x64-uwp-static-md` vcpkg
    triplet + overlays for desktop-only deps (`Ymir/vcpkg-overlay-ports/uwp/`).
- **Isolate `/ZW` (C++/CX):**
  - Either prebuild `SDL3-uwp` (`3.4.16`) as a DLL so `/ZW` lives inside
    `SDL3.dll` (`Ymir` builds the app itself with C++20 and **no `/ZW`**), OR
    enable `<CompileAsWinRT>true</CompileAsWinRT>` **only on `uwp/host/main.cpp`**
    (`gopher64/uwp/gopher64-uwp.vcxproj:66`) for `LocalFolder` / `FileOpenPicker`.
- **Standard `Package.appxmanifest` capabilities:**
  - Always: `broadFileSystemAccess`, `runFullTrust`, `removableStorage`,
    `internetClient`, `internetClientServer`, `privateNetworkClientServer`.
  - Game Mode (5,120 MB RAM + exclusive cores): `expandedResources`.
  - JIT / Dynarec only: `codeGeneration` (omit for pure interpreters like Ymir).
  - Physical disc drives only: `<DeviceCapability Name="optical" />` + CD-ROM
    GUID `53f56308-b6bf-11d0-94f2-00a0c91efb8b`.

---

## 3. Proven Subsystem Choices

| Subsystem | Recommended Choice | Avoid / Watch Out For |
| --- | --- | --- |
| **Windowing / Entry** | `SDL3-uwp` (`3.4.16`, `SDL_main.h` -> `SDL_WinRTRunApp`) or thin C++/WinRT `IFrameworkView` | Don't pass `SDL_WINDOW_VULKAN` to `SDL_CreateWindow`; don't attach two swapchains to one CoreWindow |
| **Graphics** | **D3D12** (native hardware renderers, Enhanced Barriers OFF, pre-signed DXIL via SDK `dxc`), **D3D11** (2D/SW framebuffers), or **Vulkan via `marcelofrau/mesa-uwp` Dozen (`vulkan_dzn.dll` + `dxil.dll`)** loaded directly via `LoadPackagedLibrary` | Skip Khronos `vulkan-1.dll`, skip Ashes for modern Vulkan, drop `ALLOW_TEARING` & waitable swapchains, use `DXGI_SCALING_STRETCH` |
| **Audio** | **Native synchronous XAudio2** (`48–64 ms` ring + closed-loop **DRC via `SetFrequencyRatio`** `±0.5%–1.5%`) | **NEVER use `SDL3-uwp` WASAPI** (`SDL_OpenAudioDeviceStream` deadlocks forever on Xbox!) |
| **Input** | `SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1")` + `SDL_HINT_WINRT_HANDLE_BACK_BUTTON="1"` *before* `SDL_Init`, or direct `Windows.Gaming.Input` | `GamepadAdded` misses pre-connected pads; `SDL_SetCursor` throws `0x80070714`; physical USB mouse blocked on normal identities |
| **Frontend UI** | Dear ImGui (`imgui_impl_sdlrenderer3` or [`UWP-ImGui-Frontend`](https://github.com/marcelofrau/UWP-ImGui-Frontend) 0BSD kit) + CPU-rasterized pause overlay if core owns Vulkan (`gopher64` D-45) | Set `io.ConfigNavCursorVisibleAlways = true`; never gate `NavEnableGamepad` on `io.NavActive` |
| **Filesystem** | `*FromAppW` APIs (`CreateFile2FromAppW` -> `_open_osfhandle` -> `_fdopen`), `FileOpenPicker` + `LocalFolder` staging, writable-root probe | Never use `StorageFolder` for arbitrary drive traversal; remind users of `icacls E:\ /grant "*S-1-15-2-1:(OI)(CI)F" /T` for NTFS USB |
| **Dynarec / JIT** | **Dual-View RW/RX section mapping** (`CreateFileMappingFromApp` + two `MapViewOfFileFromApp` views) + `FlushInstructionCache` + 256 MiB arena + epoch guard | Never rely on `VirtualProtectFromApp(RX -> RW)` — it fails on retail Xbox! |
| **Rust Core** | Tier-3 `x86_64-uwp-windows-msvc` `staticlib` + `RUSTC_BOOTSTRAP=1` + `-Z build-std=std,panic_abort` + `clang-cl` | Strip `\store` from `LIB` during Cargo; avoid `spin_sleep`, `dirs`, `mimalloc`, `aws-lc-rs`, `tokio/process` |

---

## 4. Lifecycle Hardening & Built-In Observability

Bake these four items into the shell before porting a single gameplay feature:

1. **Early `CoreWindow::Activate()`** + async heavy initialization so the console
   tile launch always succeeds (`scummvm-uwp` `58a476e`).
2. **Crash-safe logging:** Redirect stdout/stderr with `CreateFile2FromAppW` →
   `_open_osfhandle` → `_dup2` + **`_IONBF`** (never `_IOLBF` or `freopen`),
   gate `OutputDebugString` behind `IsDebuggerPresent()`, and install
   `SetUnhandledExceptionFilter` writing lock-free `WriteFile` logs.
3. **Built-in Winsock2 HTTP/JSON probe server** (port `8765`, matching `Ymir`
   and `gopher64`): `/api/health`, `/api/perf`, `/api/logs`, `/api/mode`, plus
   header-gated remote control. Keep hot-path timing telemetry sampled (e.g.,
   1-in-64).
4. **Never rely on VS Remote Debugger** for final sign-off — always verify
   cold-boot launch from the Xbox Dev Home tile with `debugger: absent`.

---

## 5. Automated Gates, Build Numbering & CI Releases

Follow the shipping pipeline proven in `Ymir/.github/workflows/uwp.yml` and
`gopher64/.github/workflows/uwp.yml`:

- **Import audit gate (`audit-imports.ps1`):** Run `dumpbin /imports` on every
  EXE and DLL before packaging; fail on forbidden desktop DLLs (`winmm`,
  `user32`, `gdi32`, `shell32`, `dwmapi`, `uxtheme`, desktop CRTs, Debug CRTs).
- **Tracked `build_number.txt`:** Auto-increment the 4th MSIX version component
  on every build (reverted on failure; `-NoBump` for local A/B tests) so Xbox
  refreshes WFP firewall rules and keeps the last 2 packages pruned.
- **GitHub Actions `windows-2025`:** Tag `uwp-vX.Y.Z.R` (separate from upstream
  `v*` tags) creates a **draft GitHub Release** containing a self-contained ZIP:
  `.msix`, `.cer`, `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx`,
  `Install.ps1`, `INSTALL.md`, licenses, plus a separate `_symbols.zip` (PDBs).
- **Deploy loop:** Use `scripts/deploy-xbox.ps1` (Device Portal REST `:11443`)
  or **`xb-homebrew-vault`** for fast iteration.
