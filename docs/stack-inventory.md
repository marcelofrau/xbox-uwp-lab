# Ecosystem & Toolchain Inventory

What actually exists and ships across the Xbox Dev Mode UWP ecosystem as of
December 2026 — verified directly against local clones in `H:\Workspace` and
`F:\workspace`, separating upstream community foundations from battle-tested
forks and shipping apps.

---

## 1. Shipped Xbox UWP Portfolio (`marcelofrau`)

All active, GPL-3.0 / open-source projects validated on retail Xbox Series X|S:

| Project | Latest Release / State | Stack | Key Platform Milestones |
| --- | --- | --- | --- |
| [**gopher64**](https://github.com/marcelofrau/gopher64) | **`uwp-v1.2.6.925`** (Shipped) | Rust `1.100.1` (`x86_64-uwp-windows-msvc` `staticlib`), `SDL3-uwp`, `parallel-rdp` over **Mesa Dozen (Vulkan 1.2)**, XAudio2 DRC, ImGui | First shipping Tier-3 Rust `std` + Vulkan Dozen + Dual-View RW/RX VR4300/RSP dynarec (~60 VI/s), WebRTC/GGRS netplay |
| [**Ymir**](https://github.com/marcelofrau/Ymir) | **`uwp-v0.4.4.1440`** (Shipped) | C++20, `SDL3-uwp 3.4.16`, native **D3D12** + HLSL SM 6.0 CRT, XAudio2 DRC, Saturn BIOS Shell UI | Native D3D12 Sega Saturn, **physical Xbox optical CD-ROM streaming** (99.98% hit @ 60 fps), REST probe `:8765` |
| [**dosbox-pure-uwp**](https://github.com/marcelofrau/dosbox-pure-uwp) | **`v1.1.0.265`** (Shipped) | C++ (VS 2026 `v145`), D3D11, XAudio2 DRC (`±0.5%`), HTTP `ProbeServer` (`:9090–9099`) | x86 dynarec enabled (`VirtualAllocFromApp`/`VirtualProtectFromApp`), Dual-View origin, Edge-spoof mouse research |
| [**scummvm-uwp**](https://github.com/marcelofrau/scummvm-uwp) | **`v2026.4.1.162`** (Shipped) | C/C++, RetroArch UWP shell + ScummVM libretro core (`2026.4.1git`), D3D11 / Mesa GL, XAudio2 | Solved the Xbox tile-launch kill (ODS on libco stack + early `Activate` + async boot) |
| [**x-files-uwp**](https://github.com/marcelofrau/x-files-uwp) | Active (Shipped) | C#/XAML UWP (VS 2026), Win32 P/Invoke (`*FromAppW`) | Gamepad-first file manager; canonical reference for `FindFirstFileExFromAppW` + `GetLogicalDrives` |
| [**xb-homebrew-vault**](https://github.com/marcelofrau/xb-homebrew-vault) | Active (Shipped) | C# / .NET 10 / Avalonia desktop client | Device Portal `:11443` manager, SSH/SFTP, loopback exemption GUI, Emulation Revival catalog |
| [**StarfighterUWP**](https://github.com/marcelofrau/StarfighterUWP) | Active | WebView2 / WebGL2 | Browser remake study packaged for Xbox UWP |
| [**mame-uwp**](https://github.com/marcelofrau/mame-uwp) | In progress (`0.237` snapshot) | C++, GENie + `uwp_nozw.ps1` | Converged `1876 -> 8` compile errors toward `SUBTARGET=arcade`; restore plan targets `0.289` |

---

## 2. Core Libraries & Translation Layers

### `marcelofrau/mesa-uwp` (`gopher64/dzn-xbox`, HEAD `f73a118f147`) — Vulkan 1.2 & OpenGL 4.6 over D3D12
- Fork of `SternXD/mesa-uwp` (`26.2.2` base `34732bbc207`) hardened specifically
  for **retail Xbox Series X|S Vulkan via Mesa Dozen (`vulkan_dzn.dll`)**.
- Statically links `spirv_to_dxil`; requires Microsoft-signed `dxil.dll`
  (tested SDK `1.9.2602.17`).
- Adds critical Xbox fixes absent upstream: DXIL `atomicBinOp` `readnone` fix
  (`0dba19b733d`), `native16=0` narrow storage + `optimize_nir` loop fix,
  `WRITE_COMBINE` uploads + `WRITE_BACK` `HOST_CACHED` readbacks with
  `_mm_clflush` (`533a26e1dd8`), indirect dispatch copy skip (D-35,
  `00b0f45aeb9`), `CastingFullyTyped` for `MUTABLE` images, sync2 legacy
  barriers, `ALLOW_TEARING=0`, `MESA_LOG_FILE`.
- Also continues to supply OpenGL 4.6 (`opengl32.dll` + `libgallium_wgl.dll` +
  `gdi_uwp.cpp` shim) for GL ports. Full details in
  [vulkan-dozen.md](vulkan-dozen.md).

### `meson-uwp` (`1.11.2`, commit `0379d79b...`)
- Adds `--uwp` to Meson's Visual Studio backend (`--backend vs2026` / `vs2022`),
  emitting `AppContainerApplication`, `ApplicationType=Windows Store`,
  per-file `/ZW` handling, and Store CRT `/nodefaultlib` swaps. Required to
  build `mesa-uwp`.

### `SDL3-uwp` (`SternXD/SDL3-uwp`, branch `uwp-3.4.16`)
- Resurrects WinRT/UWP support deleted from upstream SDL3 (`SDL_PLATFORM_WINRT`,
  WinRT video/gamepad/filesystem/D3D11/D3D12/main).
- **Version note:** `Ymir` vendors `release-uwp-3.4.16` (`ddd5d4f9`, prebuilt as
  DLL to isolate `/ZW`), and `gopher64` ships `SDL3.dll` + `SDL3_ttf.dll`
  `3.4.16`. Older workspace clone `F:\workspace\SDL3-uwp` is on `uwp-3.4.14`.
- **Two mandatory runtime rules:**
  1. Set `SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1")` before `SDL_Init` (XInput &
     HIDAPI are disabled).
  2. **Never use `SDL_OpenAudioDeviceStream` (WASAPI)** on Xbox — it deadlocks
     permanently; replace with native synchronous XAudio2.

### `uwp-dep` (`worleydl/uwp-dep`)
- Prebuilt x64 binary depot (`SDL3.dll`, `SDL2.dll`, `libgallium_wgl.dll`,
  `opengl32.dll`, `dxil.dll`, `glfw3.dll`, `libuwp.dll`, `z-1.dll`) consumable
  via CMake `FetchContent`.
- **Freshness warning:** Ships older Mesa (`25.1.1`) and `SDL3` (`3.2.18`), and
  `glfw3.dll` lacks the PE `APPCONTAINER` bit (`0x160`). For modern Vulkan
  (`vulkan_dzn.dll`) or `SDL3 3.4.16`, build from `marcelofrau/mesa-uwp` and
  `SDL3-uwp` `3.4.16` (or fetch pinned release artifacts as `gopher64/scripts/uwp/fetch-dozen.ps1` does).

### `libuwp` (`worleydl/libuwp`, HEAD `a24bbaf`)
- Tiny C UWP glue library (`libuwp.h`): `uwp_GetActualSize`, `uwp_GetScreenSize`,
  `uwp_GetRefreshRate` (cached), `uwp_GetWindowReference`, `uwp_GetBundlePath`,
  `uwp_PickAFile`, `uwp_ProcessEvents`, `uwp_RegisterGamepadCallbacks`,
  `uwp_SetupHDR`, and **`uwp_LoadLibrary`** (workaround for MT DLLs loading
  sibling DLLs).

### `UWP-ImGui-Frontend` (`danprice142` / `marcelofrau/UWP-ImGui-Frontend`, **0BSD**)
- Reusable C++20 controller-first Dear ImGui frontend kit with zero emulator
  core dependency: responsive 1280×720+ home shell, Library table, split
  Settings/Graphics views, `CoreTextEditContext` Xbox on-screen keyboard,
  `FutureAccessList` storage picker, ScreenScraper + ES-DE metadata +
  `PasswordVault`, 8-player visual controller mapper, atomic profile store, and
  standalone D3D12 + WGI `UWP-SampleApp` (`F:\workspace\UWP-ImGui-Frontend\README.md`).

### Diagnostics: Built-In HTTP REST Probe vs. `uwp-xray-depot`
- **Built-in Winsock2 HTTP/JSON probe** (proven in `Ymir` `:8765`, `gopher64`
  `:8765`, `dosbox-pure-uwp 1.1.0` `:9090–9099`): zero external runtime deps,
  easy curl/PowerShell/agent automation (`/api/health`, `/api/perf`, `/api/logs`,
  `/api/mode`, header-gated control).
- **[`uwp-xray-depot`](https://github.com/marcelofrau/uwp-xray-depot)** (MIT,
  C++17): TCP JSON on ports `9000–9009`, `spdlog` 5-session rotation, **embedded
  Lua 5.4 sandboxed REPL** on main thread with live C++ variable binding
  (`bind`/`bind_struct`), integrates with `xb-homebrew-vault`. Heavier for
  shipping emulators, ideal as the dynamic scripting engine inside
  [probe-harness.md](probe-harness.md).

### Other Community & Reference UWP Components
- **`Vulkan-Loader`** (`LOADER_WINRT_APP=1`): compiles for UWP, but strips
  registry/adapter ICD discovery (`loader_windows.c:671-729`); production Vulkan
  ports bypass it and load `vulkan_dzn.dll` directly via `LoadPackagedLibrary`.
- **`ashes-vk-uwp` (`momo-AUX1`)**: Vulkan 1.0-over-D3D11 starter harness;
  limited to SM 5.0 via SPIRV-Cross without timeline semaphores — not suitable
  for modern compute Vulkan renderers like `parallel-rdp`.
- **`love-xbox-uwp` (`caorthann-celt`)**: LÖVE 11.5 as UWP DLL with optional
  ANGLE, HTTP downloads, and **LuaJIT enabled** (pinned UWP-compatible revision,
  x64 only).
- **`raylib-uwp` (`worleydl`)** & **`glfw-uwp` (`worleydl`)**: UWP-adapted
  game/windowing libraries (`uwp-compat` / `uwp-3.4`).
- **Community ecosystem reference:** `SternXD` (`mesa-uwp`, `meson-uwp`,
  `SDL3-uwp`, `uwp-dep`, `dawn-uwp`, `SternXD-wiki`), `worleydl` (`libuwp`,
  `glfw-uwp`, `raylib-uwp`, `plume-uwp`), `danprice142` (`UWP-ImGui-Frontend`,
  `Cemu-Libretro`, `Azahar-UWP`, `xenia-canary-uwp`), `caorthann-celt`
  (`love-xbox-uwp`, `SDL-uwp-gl`, OpenMW), `momo-AUX1` (`Ashes`, `UWP.js`,
  `wgpu`/`bevy` UWP), `juanresendiz813` (`eden-xbox`, uses `clang-cl`).

---

## 3. Who Consumes What (Updated Reality)

| Project | Windowing | Graphics | Audio | Dynarec / JIT | Diagnostics |
| --- | --- | --- | --- | --- | --- |
| **`Ymir`** | `SDL3-uwp 3.4.16` (DLL) | Native **D3D12** (+ HLSL CRT) | Native **XAudio2 + DRC** | None (interpreter) | HTTP REST `:8765` |
| **`gopher64`** | `SDL3-uwp 3.4.16` + ImGui | **Vulkan 1.2 via Mesa Dozen** | Native **XAudio2 + DRC** | **Dual-View RW/RX** (VR4300 + RSP) | HTTP REST `:8765` |
| **`dosbox-pure-uwp`** | C++/CX CoreWindow | Native **D3D11** | Native **XAudio2 + DRC** | **`VirtualAllocFromApp` / `Protect`** | HTTP `ProbeServer` `:9090–9099` |
| **`scummvm-uwp`** | SDL2-UWP / RetroArch shell | Native **D3D11** (+ Mesa GL plan) | XAudio2 | None | File log + VEH |
| **`dolphin`** | `SDL3-uwp` (submodule) | Native **D3D12 / D3D11** | — | JIT | — |
| **`ppsspp`** | Self-contained `*_UWP.vcxproj` | Native **D3D11** | — | W^X JIT | — |
