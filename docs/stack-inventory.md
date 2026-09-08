# Toolchain ecosystem inventory

The SternXD / worleydl / aerisarn circle has already solved a large part of the
"get a C++ graphical app onto Xbox UWP" problem. This is what each piece actually
provides, verified against the cloned sources rather than their READMEs.

Paths relative to `D:\workspace\_non_work_\`.

## uwp-dep — the keystone binary depot

`uwp-dep\README.md`: "A mini-depot repository to house dependencies required by
various UWP ports/projects."

**x64 only.** Layout is `x64/{bin,lib,include}` plus `lic/`. There is no `arm64`
directory, no toolchain file, and no MSBuild props. That is fine — Xbox Series
consoles are x64.

Consumption is via CMake. `uwp-dep\CMakeLists.txt` is `project(uwpDepot NONE)` and
declares four `SHARED IMPORTED GLOBAL` targets — `GLFW3`, `LIBUWP`, `SDL2`,
`SDL3` — each wired with `IMPORTED_LOCATION` → `x64/bin/<dll>`, `IMPORTED_IMPLIB`
→ `x64/lib/<lib>`, and `INTERFACE_INCLUDE_DIRECTORIES` → `x64/include`.

So a consumer does:

```cmake
add_subdirectory(uwp-dep)
target_link_libraries(app PRIVATE SDL3 LIBUWP)
```

`Starfox64Recomp-uwp\uwp\CMakeLists.txt:11-15` pulls it in via `FetchContent` from
`github.com/worleydl/uwp-dep`.

### Contents of `x64/bin`

| DLL | Size | Notes |
| --- | --- | --- |
| `SDL3.dll` | 1.6 MB | SDL 3.2.18 |
| `SDL2.dll` | 1.2 MB | |
| `libgallium_wgl.dll` | 12.7 MB | Mesa 25.1.1, the actual GL implementation |
| `opengl32.dll` | 41 KB | Mesa's WGL shim, **not** the system one |
| `dxil.dll` | 1.4 MB | Microsoft-signed DXIL validator |
| `glfw3.dll` | 346 KB | |
| `libuwp.dll` | 60.5 KB | The UWP glue layer — see below |
| `z-1.dll` | 82.5 KB | zlib |

Only four import libraries exist in `x64/lib`: `SDL2.lib`, `SDL3.lib`,
`libglfw3dll.lib`, `libuwp.lib`. Mesa, `dxil`, and zlib ship without import libs
because they are pure runtime drop-ins placed beside the app binary — UWP packages
every DLL inside the app anyway.

**PE verification.** All are PE32+ `0x8664`. The APPCONTAINER bit
(`dllcharacteristics 0x1160`) is set on `SDL2`, `SDL3`, `libgallium_wgl`,
`libuwp`, `opengl32`, and `z-1`. It is **not** set on `glfw3.dll` (`0x160`) or
`dxil.dll` (`0x4160`, Microsoft-signed). Worth knowing before trusting `glfw3` in
a store-mode package.

`opengl32.dll` imports only `libgallium_wgl.dll`, `VCRUNTIME140_APP.dll`, and
`api-ms-win-*` — confirming it is the Mesa shim and that everything links the
**App CRT**, not the desktop CRT.

### `libuwp` — the glue layer

`libuwp.lib` exports exactly:

```
uwp_GetBundleFilePath   uwp_GetBundlePath      uwp_GetRefreshRate
uwp_GetScreenSize       uwp_GetWindowReference uwp_PickAFile
uwp_ProcessEvents       uwp_RegisterGamepadCallbacks
uwp_SetupHDR
```

This is the minimum viable UWP host surface: get the CoreWindow, get real screen
size, pump events, wire gamepads, open a file picker, set up HDR. An embedded PDB
path reveals the origin — `G:\dev\uwp\Zelda64Recomp\vs2022-uwp\x64\Release\libuwp\libuwp.pdb`
— so it was extracted from the Zelda64Recomp UWP work.

`Starfox64Recomp-uwp\src\main\support.cpp:6-8` shows the consumption idiom:

```cpp
extern "C" __declspec(dllimport) void uwp_PickAFile(char* path);
```

One commit is worth noting for behaviour: `6bacc41` "libuwp: Cache refresh rate so
apps can poll heavily without killing performance".

## SDL3-uwp — the WinRT backend, resurrected

Branch `uwp-3.4.16`, three commits on top of upstream `fa2c02bb6`.

Upstream SDL3 **deleted** WinRT support. `include/SDL3/SDL_platform_defines.h:374`
changes the `#if WINAPI_FAMILY_WINRT` body from
`#error Windows RT/UWP is no longer supported in SDL` to
`#define SDL_PLATFORM_WINRT 1`. This fork brings the SDL2 backend forward.

The main commit `7a7e54b5d` is **133 files, +10413/−309**, adding backends under
`src/core/winrt/`, `src/video/winrt/`, `src/audio/wasapi/SDL_wasapi_winrt.cpp`,
`src/filesystem/winrt/`, `src/locale/winrt/`, `src/misc/winrt/`,
`src/power/winrt/`, `src/main/winrt/`, plus WinRT variants of the D3D11 and D3D12
renderers.

New public API in `include/SDL3/SDL_system.h`: `SDL_WinRT_Path`,
`SDL_WinRT_DeviceFamily` (`UNKNOWN`/`DESKTOP`/`MOBILE`/`XBOX`),
`SDL_GetWinRTFSPath()`, `SDL_GetWinRTDeviceFamily()`.

Notable internal adaptations, each a symptom of a platform restriction:

- `src/io/SDL_iostream.c:124` — WinRT uses `CreateFile2` with
  `CREATEFILE2_EXTENDED_PARAMETERS` instead of `CreateFileW`.
- `src/loadso/windows/SDL_sysloadso.c:40-45` — "WinRT only publicly supports
  LoadPackagedLibrary() for loading .dll", so `handle = (void *)LoadPackagedLibrary(wstr, 0);`
- `CMakeLists.txt` gates on CMake's builtin `WINDOWS_STORE`, defines
  `SDL_BUILDING_WINRT=1` and `WINAPI_FAMILY=WINAPI_FAMILY_APP`, adds `/ZW` and
  `-EHsc`, disables DirectInput, DSound, D3D9, sensors, and `loadso`.
- **The CRT swap**, which is the single most transferable detail: link deps become
  `vccorlib$<$<CONFIG:Debug>:d>.lib msvcrt$<$<CONFIG:Debug>:d>.lib` with matching
  `/nodefaultlib:` entries, replacing `kernel32 user32 gdi32 …` entirely.

Ships `VisualC-WinRT/SDL-UWP.sln` and `SDL-UWP.vcxproj` (573 lines, **x64 only**,
`ApplicationType=Windows Store`, `ApplicationTypeRevision=8.2`), plus a
`testdraw/` sample with its own `Package.appxmanifest` — **the natural starting
point for the SDL3 spike.**

Documentation: a new 438-line `docs/README-winrt.md`. This is the best written
source of UWP restrictions in the whole reference set; quoted heavily in
[devmode-limitations.md](devmode-limitations.md).

### Xbox resolution handling

Commit `4df9707d5` "WinRT/UWP: Xbox TV output via GetWindowSize" adds
`WINRT_GetGamingDeviceMaxResolution()` mapping device model to resolution:

| Model | Resolution |
| --- | --- |
| Xbox One, One S | 1920x1080 |
| Series S | 2560x1440 |
| One X, Series X, devkits | 3840x2160 |
| Non-Microsoft vendor | 3840x2160 |
| Query failure | 1920x1080 |

This exists because **CoreWindow lies on Xbox** — see the display section of
[devmode-limitations.md](devmode-limitations.md).

## mesa-uwp — OpenGL as gallium d3d12 behind WGL

Single commit `34732bbc2`, "UWP: Add support for UWP and Xbox compatibility", by
Edoardo Canepa with worleydl and SternXD as co-authors. 63 files, +1163/−76.

**There is no software rasterizer.** `meson.options` sets
`gallium-drivers=['d3d12']`, `llvm='disabled'`, and string analysis of the shipped
`libgallium_wgl.dll` finds `d3d12` 33 times, `zink` 7, `radeonsi` 6, `virgl` 1,
and **zero** hits for `llvmpipe`, `softpipe`, `lavapipe`, or `swr`. OpenGL on Xbox
here means "translated to D3D12", full stop.

Vulkan is also present as `libvulkan_dzn` (dozen, `microsoft-experimental`),
requiring `dxil.dll`.

Build invocation, from its `README.rst` — note it requires the meson fork:

```
python3 meson.py setup build_release --wipe --backend=vs --uwp --buildtype=release \
  -Dcpp_std=vc++17 -Dcpp_args=["'/D _XBOX_UWP'"] -Dc_args=["'/D _XBOX_UWP'"] \
  -Db_pch=false -Dc_winlibs=[] -Dcpp_winlibs=[]
```

The interesting engineering is `src/gallium/winsys/uwp/gdi_uwp.cpp` (161 lines),
which **reimplements the GDI functions UWP removed** — `GetDC`, `ReleaseDC`,
`GetClientRect`, `DestroyWindow`, `GetPixelFormat`, `DescribePixelFormat`,
`SetPixelFormat`, `WindowFromDC`, `CreateWindowEx`, `AdjustWindowRectEx` — and
exports them from `libgallium_wgl` so EGL can call them. `GetClientRect` becomes
`0,0,uwp_get_width(),uwp_get_height()`; `WindowFromDC` returns the CoreWindow
`IUnknown*` cast to `HWND`; `CreateWindowEx` returns `NULL` with the comment:

> `/*There is only a single corewindow in our model, and we don't even have control over it*/`

`src/util/uwp_util.cpp` provides `uwp_get_window_reference/height/width` and
`is_running_on_xbox()` (checks `AnalyticsInfo::VersionInfo().DeviceFamily() == L"Windows.Xbox"`).
Size queries must be marshalled to the UI thread:

> `/* This function must be performed within UI thread, otherwise it will cause a crash in specific cases https://github.com/libretro/RetroArch/issues/13491 */`

Presentation goes through
`src/gallium/winsys/d3d12/wgl/d3d12_wgl_framebuffer_uwp.cpp` (279 lines) using
`CreateSwapChainForCoreWindow`, two buffers, `ALLOW_TEARING`, `FLIP_SEQUENTIAL`.

**Version skew to be aware of:** the depot ships Mesa 25.1.1 while the `mesa-uwp`
source tree is at 26.2.2. The prebuilt binary is older than the source.

## meson-uwp — a `--uwp` builtin option

Single commit `8961a3e3f`, four files, +78/−6. **No cross files.** It adds `uwp` as
a builtin meson option (readonly, default `false`) and teaches
`mesonbuild/backend/vs2010backend.py` to emit UWP project properties:
`AppContainerApplication`, `ApplicationType=Windows Store`, `AppxPackage`,
`GenerateWindowsMetadata`, `WindowsTargetPlatformVersion` + `MinVersion`,
`ApplicationTypeRevision=10.0`.

It also handles the `/ZW` subtlety correctly: `/ZW` is swallowed from the raw
argument list and re-emitted as `<CompileAsWinRT>true</CompileAsWinRT>`, while
every other target gets `<CompileAsWinRT>false</CompileAsWinRT>` plus
`<PrecompiledHeader>NotUsing</PrecompiledHeader>`. UWP non-static link args get
the `/nodefaultlib:vccorlib(d) /nodefaultlib:msvcrt(d)` + explicit
`vccorlib(d).lib msvcrt(d).lib` treatment.

This exists essentially to build `mesa-uwp`. It is not a general-purpose need
unless a target uses meson.

## Who actually consumes what

An important correction to the assumption that these repos form one stack — they
mostly do not.

| Project | uwp-dep | SDL3-uwp | mesa-uwp |
| --- | --- | --- | --- |
| `Starfox64Recomp-uwp` | yes, via `FetchContent` | — | — |
| `dolphin` | **no** | yes, as a git submodule | **no** |
| `ppsspp` | **no** | **no** | **no** |
| `RetroArch` | — | — | no — bundles patched ANGLE instead |

`dolphin`'s `.gitmodules` points `Externals/SDL/SDL` at
`https://github.com/SternXD/SDL3-uwp.git`, and its
`Source/DolphinWinRT/DolphinWinRT.vcxproj` project-references
`Externals\SDL\SDL\VisualC-WinRT\SDL-UWP.vcxproj`. It consumes nothing else from
the depot, and grep finds zero hits for `uwp-dep`, `mesa`, `glfw`, or
`libgallium`.

`ppsspp` is fully self-contained — a per-module `*_UWP.vcxproj` for every
component (`CoreUWP`, `CommonUWP`, `GPU_UWP`, `UI_UWP`, `zlib_UWP`, and a dozen
more) and its own `UWP/UWPHelpers/` storage layer. It is also the **only** project
in the set whose UWP project targets both x64 and ARM64.

**Conclusion.** `uwp-dep` + `SDL3-uwp` is the reusable core for new work.
`mesa-uwp` is only needed if a target genuinely requires desktop OpenGL and cannot
be moved to D3D. `meson-uwp` is only needed to build Mesa itself.

## Graphics backend reality check

Every mature port in the set converged on **D3D**, and compiled the alternatives
out:

- `dolphin` — `Source/VSProps/Base.Dolphin.props:45-46` gates `HAS_OPENGL` on
  `WINRT_XBOX==0` and does the same for `HAS_VULKAN`. Dolphin-UWP is D3D12/D3D11
  only.
- `ppsspp` — `Core/Config.cpp:1573` `// Enforce D3D11.` with
  `iGPUBackend = (int)GPUBackend::DIRECT3D11;`, and `:566` `IsBackendEnabled`
  rejects anything non-D3D11.

Take this seriously when planning a port: OpenGL via Mesa is available but is the
road less travelled, and the two most mature emulator ports both abandoned it.
