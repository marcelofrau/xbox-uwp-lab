# The port recipe

Every working port in the reference set follows the same five moves. This was not
designed; it is what independently converged. Deviating from it is possible but
should be a deliberate decision.

Paths are relative to `D:\workspace\_non_work_\`.

```mermaid
flowchart TD
    A["1. Wrap, don't fork
    upstream stays a library"] --> B["2. Package.appxmanifest
    in the new UWP target"]
    B --> C["3. Force store mode
    AppContainerApplication=true
    CMAKE_SYSTEM_NAME=WindowsStore"]
    C --> D["4. POSIX/CRT shim header
    force-included with /FI"]
    D --> E["5. Deploy over Device Portal
    not Visual Studio remote debug"]

    style A fill:#1f6feb,color:#fff
    style E fill:#238636,color:#fff
```

## 1. Do not fork the engine — wrap it

The upstream codebase stays a library and a **new UWP target owns `main`**. This
is the single most important structural decision, because it keeps upstream
mergeable.

Three observed shapes:

**Upstream builds as a static library, a separate appx project links it.**
`Starfox64Recomp-uwp\CMakeLists.txt:23-27` adds `option(UWP_BUILD ...)`; when on,
the main target becomes a `STATIC` library (`:154-158`), and
`Starfox64Recomp-uwp\uwp\CMakeLists.txt` builds the actual appx executable from
`uwp\main.cpp` — 45 lines whose payload is essentially `SDL_WinRTRunApp`.

**Upstream builds as a DLL, a wrapper loads it.**
`sm64ex-uwp\ports\uwp\BUILD.md:7-8` and
`scummvm-uwp\docs\ARCHITECTURE.md:16-40`. `scummvm-uwp` is not even a ScummVM
fork — it is a libretro frontend that `LoadLibrary`s the stock
`scummvm_libretro.dll`.

**A sibling MSBuild project in-tree.** `XBSX2\pcsx2-uwp\`,
`dosbox-pure-uwp\dosbox-uwp\`, and `xenia-canary-uwp` on `origin/Blades-UWP`.

The wrapper shape matters for Rust: gopher64 already declares
`crate-type = ["cdylib", "rlib"]`, which is structurally the "core as DLL + C++
UWP wrapper" pattern. See [rust-uwp.md](rust-uwp.md).

## 2. A `Package.appxmanifest` in the UWP target's folder

With the `rescap` namespace declared, `Executable="$targetnametoken$.exe"`, and
`EntryPoint="<namespace>.App"`.

References: `dosbox-pure-uwp\dosbox-uwp\Package.appxmanifest:34`,
`XBSX2\pcsx2-uwp\Package.appxmanifest:34`,
`sm64ex-uwp\ports\uwp\Package.appxmanifest:33`.

Capabilities are covered in [filesystem.md](filesystem.md). The tile/logo asset
set is a hard gate — see the packaging section of
[devmode-limitations.md](devmode-limitations.md).

## 3. Force the toolchain into store mode

**MSBuild:**

```xml
<AppContainerApplication>true</AppContainerApplication>
<ApplicationType>Windows Store</ApplicationType>
```

(`dosbox-pure-uwp\dosbox-uwp\dosbox-uwp.vcxproj:19-22`)

**CMake:**

```cmake
set(CMAKE_SYSTEM_NAME WindowsStore)
set(CMAKE_SYSTEM_VERSION 10.0.19041.0)
```

(`sm64ex-uwp\ports\uwp\CMakeLists.txt:3-4`, `Starfox64Recomp-uwp\uwp\CMakeLists.txt:5-6`)

Note the pinned SDK version. `Windows10SDK.19041` does not exist as an installable
component in the VS 2026 (18.x) channel — see the provisioning notes in
[environment.md](environment.md). The value that matters for console compatibility
is `WindowsTargetPlatformMinVersion`, not the SDK you build with; this repo builds
with SDK 26100 and targets `10.0.19041.0` as the minimum.

**Dependencies** come from one of two places: the `x64-uwp` vcpkg triplet
(`sm64ex-uwp\ports\uwp\CMakeLists.txt:10`) or a prebuilt binary repository
(`Starfox64Recomp-uwp\uwp\CMakeLists.txt:11-15` fetches
`github.com/worleydl/uwp-dep` via `FetchContent`). See
[stack-inventory.md](stack-inventory.md).

## 4. A POSIX/CRT shim layer, force-included

UWP's CRT is missing pieces that upstream C code assumes. The pattern is a single
prefix header injected into every translation unit with `/FI`.

`sm64ex-uwp\ports\uwp\uwp\compat\uwp_prefix.h`, injected at
`ports\uwp\CMakeLists.txt:100-110`, supplies `clock_gettime`, `ssize_t`,
`strcasecmp`, `S_ISDIR`. Siblings in the same directory: `dirent.cpp`,
`unistd.h`, `strings.h`, `sdl_winrt_stubs.cpp`.

RetroArch's equivalent is `RetroArch\uwp\std_filesystem_compat.h`.

## 5. Deploy over Device Portal, not Visual Studio

Covered in [deploy.md](deploy.md). Remote debugging through Visual Studio is
documented as unreliable, so the appx-over-REST path is the primary one.

## Cross-cutting: rendering

Which graphics path to pick, based on what the reference set actually shipped.

| Path | Who | Notes |
| --- | --- | --- |
| D3D11 + D2D/DirectWrite, no GL | `dosbox-pure-uwp`, `scummvm-uwp` | Links only OS libs: `d2d1.lib; d3d11.lib; dxgi.lib; windowscodecs.lib; dwrite.lib; xaudio2.lib` (`dosbox-pure-uwp\dosbox-uwp\dosbox-uwp.vcxproj:73`). Bundles nothing. Both explicitly refuse hardware-rendered libretro cores — `RETRO_ENVIRONMENT_SET_HW_RENDER` returns 0 to force the software path (`dosbox-pure-uwp\docs\ARCHITECTURE.md:103`). |
| D3D12 as the only hardware path | `XBSX2`, `Starfox64Recomp-uwp` | XBSX2 compiles out OpenGL and Vulkan entirely (`XBSX2\pcsx2\GS\GS.cpp:84-90`) and defaults to DX12 (`GSUtil.cpp:285-287`). Starfox64 ships RT64/plume on D3D12 and bundles `dxil.dll` + `dxcompiler.dll` (`uwp\CMakeLists.txt:29-32`). |
| SDL for windowing, D3D11 for pixels | `sm64ex-uwp` | `SDL_WinRTRunApp(SDL_main, nullptr)` (`ports\uwp\uwp\main.cpp:9`) with a custom `gfx_dxgi_uwp.cpp`; ships `d3dcompiler_47.dll` + `dxil.dll` from the SDK redist. |
| OpenGL via ANGLE, prebuilt DLLs | `RetroArch` | `pkg\msvc-uwp\RetroArch-msvcUWP\ANGLE\x64\{libEGL.dll,libGLESv2.dll}`, "compiled from a patched version of ANGLE (github.com/SternXD/angle)" (`ANGLE\README.md:3`). Context driver `gfx\drivers_context\uwp_egl_ctx.c`. |
| OpenGL via Mesa d3d12 gallium | `mesa-uwp` | Separate fork, same circle of authors. See [stack-inventory.md](stack-inventory.md). |

**GL is documented as fragile on UWP.** RetroArch defensively resets the driver:
`/* Reset driver to D3D11 if set to OpenGL on boot as cores can` …
(`RetroArch\uwp\uwp_main.cpp:437`), and `scummvm-uwp\docs\DISCOVERIES.md:56`
records "RetroArch persists `gl` as the video driver → menu crash risk".

**Implication for the spikes:** prefer SDL3 with a D3D backend over chasing
OpenGL. Mesa/ANGLE is a later optimization, not a starting point.

## Cross-cutting: input

Usually two mechanisms at once.

- **WinRT `Windows.Gaming.Input` directly.** `dosbox-pure-uwp\dosbox-uwp\Content\SdlInput.cpp:9`
  (`using namespace Windows::Gaming::Input;`), enumerating `Gamepad::Gamepads` at
  `:220`. Same in `scummvm-uwp\launcher\ScummVMFrontend\Content\SdlInput.cpp:7,67`.
  `x-files-uwp` also uses this — `XFiles\Navigation\GamepadInputService.cs` polls
  `Windows.Gaming.Input.Gamepad` with edge detection.
- **XInput via the UWP import library.** XBSX2 links `xinputuap.lib`
  (`XBSX2\pcsx2-uwp\pcsx2-uwp.vcxproj:90`) — note the `uap` suffix, the desktop
  `xinput.lib` will not do — and compiles out DirectInput entirely
  (`XBSX2\pcsx2\Input\InputManager.cpp:706-712,731-737`).
- **SDL game controller.** `sm64ex-uwp` and `Starfox64Recomp-uwp` route all input
  through SDL, unchanged from desktop.

A naming trap worth flagging: dosbox's and scummvm's file is called
`SdlInput.cpp` but the class is described as "SDL gamepad + UWP Gamepad API
fallback" (`dosbox-pure-uwp\docs\ARCHITECTURE.md:22`).

**Keyboard is always CoreWindow, never Win32.** `AcceleratorKeyActivated` is
required to see all keys — `RetroArch\uwp\uwp_main.cpp:577-582`:

> `/* Unlike CoreWindow::KeyDown/KeyUp events, this callback gets called for all keys`

XBSX2 has `pcsx2-uwp\src\UWPKeyboard.cpp`; xenia has `WinRTKeyboard.cpp`.

## Also recurring

- A self-signed dev certificate committed or generated per project. `XBSX2\pcsx2-uwp\pcsx2-uwp_TemporaryKey.pfx`;
  `scummvm-uwp\docs\DISCOVERIES.md:194-197` signs with `certs\dosbox-uwp.pfx`,
  password `dev`. `x-files-uwp\scripts\package.ps1` generates one at
  `certs\xfiles.pfx` and gitignores it — the better practice.
- A `scripts\` directory with `build.ps1`, `package.ps1`, `deploy-xbox.ps1`,
  `loopback-exempt.ps1`. Near-universal in the set; worth copying wholesale.
