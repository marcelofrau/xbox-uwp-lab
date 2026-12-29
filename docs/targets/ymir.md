# Target Dossier — Ymir (SHIPPED: `uwp-v0.4.4.1440`)

**Status: SHIPPED and actively maintained on retail Xbox Series X|S.**

Sega Saturn emulator (`C++20`, D3D12, `SDL3-uwp`).
- Repository: [`marcelofrau/Ymir`](https://github.com/marcelofrau/Ymir) (local
  clone `H:\Workspace\Ymir`, fork of `StrikerX3/Ymir` `0.4.4`)
- Latest shipped release: **`uwp-v0.4.4.1440`** (`a703ea92`, tracked build
  number `1440` in `apps/ymir-sdl3/uwp/build_number.txt:1`)
- Package identity: `Ymir.SaturnEmulator.UWP` (`Package.appxmanifest.in:16-19`)

---

## Answers to the Original Open Questions

Every question flagged in the September 2026 dossier is now answered by shipping
code:

1. **SH-2 JIT or interpreter?** **Pure interpreter** across all Saturn CPU cores
   — zero JIT, zero executable memory allocation, no `codeGeneration` capability
   required (`Ymir/docs/uwp/README.md:38,128`, `Package.appxmanifest.in:63`).
2. **Renderer?** **Native Direct3D 12** hardware VDP renderer (with software VDP
   fallback) plus a custom single-pass **HLSL SM 6.0 CRT shader** (`crt_ps.hlsl`)
   and `Sharp` / `Nearest` / `Bilinear` scaling filters (<0.1 ms GPU cost,
   keeping intermediate `dispTexture` at native `1×` when active for ~25× less
   GPU fill). **Enhanced barriers forced off** on UWP (legacy `ResourceBarrier`,
   D17); DXIL pre-signed at build time via Windows SDK `dxc` (no runtime
   `dxcompiler.dll` / `dxil.dll` shipped, D5/D6).
3. **vcpkg `x64-uwp` dependencies?** Handled via `x64-uwp-static-md` triplet +
   two thin overlays in `vcpkg-overlay-ports/uwp/{rtmidi,tomlplusplus}` (dummy
   RtMidi without WinMM; header-only tomlplusplus); `curl`/`openssl`/`catch2`,
   Discord RPC, and update checker disabled (`!uwp`).
4. **Memory mirroring / `mio`?** Forked `vendor/mio` (`marcelofrau/mio`, branch
   `uwp`, ~40-line `MIO_WINAPI_APP=1` patch using `*FromApp` APIs) for disc
   image and backup RAM mapping.
5. **Memory & performance budget?** Fits comfortably inside Game Mode
   (`expandedResources`) at locked **60 fps (`100.1%`, p99 `16.37–16.94 ms`)**
   even while streaming from a physical Saturn CD.

---

## Architecture

```mermaid
flowchart TD
    M["Package.appxmanifest (Ymir.SaturnEmulator.UWP)
    expandedResources, broadFileSystemAccess, runFullTrust,
    optical + CD-ROM GUID 53f56308-..., NO codeGeneration"] --> APP
    APP["Ymir UWP (C++20, VS 2026 v145, AVX2, NO /ZW)
    Single guard macro: YMIR_PLATFORM_UWP"] --> SDL["vendor/SDL3-uwp 3.4.16 (prebuilt DLL)
    Isolates /ZW inside DLL; WGI hint before SDL_Init"]
    APP --> D3D["Native D3D12 Hardware VDP + HLSL SM 6.0 CRT
    Legacy barriers, DXGI_SCALING_STRETCH, pre-signed DXIL"]
    APP --> AUD["Native Synchronous XAudio2 + DRC (±1.5%)
    Replaces deadlocking SDL3 WASAPI (D20, D32)"]
    APP --> SHELL["Saturn BIOS-Inspired Shell UI (shell.toml)
    3D spheres, starfield, BGM, cover cache, desktop ImGui toggle"]
    APP --> CD["Physical Optical CD-ROM (host_cd_uwp.cpp)
    CustomDevice + IOCTL_SCSI_PASS_THROUGH (24-sector batches)"]
    APP --> PROBE["Winsock2 HTTP REST Probe (:8765)
    /api/{health,perf,pacing,audio,cd,catalog,boot,logs}"]

    style APP fill:#1f6feb,color:#fff
    style D3D fill:#238636,color:#fff
    style CD fill:#9e6a03,color:#fff
```

---

## Major Engineering Lessons Contributed to the Lab

1. **Isolating `/ZW` in a prebuilt `SDL3-uwp` DLL (`scripts/uwp/build-deps.ps1`):**
   Lets the entire Ymir C++20 codebase compile without `/ZW`, avoiding C++/CX
   syntax clashes while still using `SDL_main.h` for `WinMain`.
2. **SDL3 WASAPI Deadlock → Native XAudio2 + Dynamic Rate Control (D20, D32):**
   Proved `SDL_OpenAudioDeviceStream()` deadlocks permanently on Xbox; replaced
   with synchronous XAudio2 (`4096`-frame ring, `4 × 256` chunks, `SetFrequencyRatio`
   `±1.5%` DRC) achieving `0` underruns/overruns at 60 fps.
3. **Physical Xbox Optical CD-ROM Streaming (D27–D37):**
   First-class retail Saturn disc playback via `Windows.Devices.Custom::CustomDevice`
   + `IOCTL_SCSI_PASS_THROUGH`: 24-sector × 2352-byte batches under Xbox's 64 KB
   SCSI limit, `READ(10)` fallback (`5/20/00`), synthesized Q-subchannel,
   spin-up retries, seek-race fix (`cdblock.cpp:1020-1030`), and slot-loading
   tray-open override. Validated on *Sonic R* (`PLDS DG-6M5S`): **99.98% hit
   rate, 823.9 KB/s (4.78×), 0 SCSI errors, 60 fps**.
4. **CRT `_IOLBF` and `freopen()` Traps (D21):**
   Documented that MSVC `_IOLBF` behaves like `_IOFBF` (swallowing crash logs)
   and `freopen()` closes streams on failure causing `_dup2` asserts.
5. **ImGui Gamepad Deadlock & WGI Input Hint (D22, D23, D33):**
   Documented mandatory `SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1")` before
   `SDL_Init` and `io.ConfigNavCursorVisibleAlways = true`.
6. **REST Diagnostic Probe (`:8765`, D29, D36) & CI Release Pipeline:**
   Established the plain Winsock2 HTTP/JSON probe pattern (including live SH-2
   PC boot-hang classifier `/api/boot`), auto-incrementing `build_number.txt`
   (required to refresh AppContainer WFP firewall rules), and `windows-2025`
   draft-release ZIP packaging with `VCLibs` + `Install.ps1` + `_symbols.zip`.
