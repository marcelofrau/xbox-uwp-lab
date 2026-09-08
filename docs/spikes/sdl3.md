# Spike 1 — SDL3 hello world on Xbox

The acceptance test for the environment. Conventional C++, lowest risk, exercises
every link in the chain: MSVC UWP compilation, dependency consumption, appx
packaging, signing, Device Portal deployment, and on-console observability.

**Do this one first.** A failure here is an environment failure. A failure in
[the Rust spike](rust.md) after this passes is a Rust failure. That attribution is
the entire reason for the ordering.

## Prerequisites

- **Done** — MSVC v145, `ComponentGroup.UWP.VC.BuildTools`, and Windows SDK
  10.0.26100.0 installed and verified 2026-09-08, including an `/APPCONTAINER` link
  smoke test. Licensing settled. See [environment.md](../environment.md).
- Series X in Dev Mode, IP known, Device Portal reachable on port 11443.

Note before building: `SDL-UWP.vcxproj` will specify `PlatformToolset=v143` and
likely `WindowsTargetPlatformVersion=10.0.19041.0`. Only v145 and SDK 26100 are
installed here. Retarget the project (or pass
`/p:PlatformToolset=v145 /p:WindowsTargetPlatformVersion=10.0.26100.0`) rather than
installing the v143 toolset, and keep `WindowsTargetPlatformMinVersion` low so the
console still accepts the package.

## Starting point

Do not write a UWP shell from scratch. `SDL3-uwp` ships a working sample:

```
D:\workspace\_non_work_\SDL3-uwp\VisualC-WinRT\
    SDL-UWP.sln
    SDL-UWP.vcxproj        (x64 only, ApplicationType=Windows Store)
    testdraw\              (includes its own Package.appxmanifest)
```

Build that solution first, unmodified. If `testdraw` packages and runs on the
console, the environment is proven and everything after is application work.

Note `SDL-UWP.vcxproj` uses `ApplicationTypeRevision=8.2` while the newer ports use
`10.0`. If it fails to load, that is the first thing to bump.

## Then a minimal project of our own

Structure follows [port-recipe.md](../port-recipe.md):

```
spikes/sdl3-hello/
  CMakeLists.txt          or a hand-written .vcxproj
  Package.appxmanifest
  src/main.cpp            SDL3 window, clear to a colour, poll gamepad, quit on B
  Assets/                 minimal tile set
  scripts/
    build.ps1
    package.ps1
    deploy-xbox.ps1       copied from dosbox-pure-uwp
```

### Dependency wiring

Cheapest path is the prebuilt depot:

```cmake
set(CMAKE_SYSTEM_NAME WindowsStore)
set(CMAKE_SYSTEM_VERSION 10.0.19041.0)

FetchContent_Declare(uwp_dep GIT_REPOSITORY https://github.com/worleydl/uwp-dep.git)
FetchContent_MakeAvailable(uwp_dep)

target_link_libraries(sdl3_hello PRIVATE SDL3 LIBUWP)
```

That gives SDL 3.2.18 and `libuwp` with no SDL build of our own. Copy
`Starfox64Recomp-uwp\uwp\CMakeLists.txt:11-15` for the exact `FetchContent` form.

Building `SDL3-uwp` from source is the fallback if the depot's SDL is too old or
lacks a needed fix.

### Non-obvious requirements to get right the first time

These come from [devmode-limitations.md](../devmode-limitations.md) and are cheaper to
build in than to debug later.

1. **CRT swap.** Link `vccorlib.lib` and `msvcrt.lib` explicitly, with
   `/nodefaultlib:vccorlibd /nodefaultlib:msvcrtd` (or the non-`d` pair for
   Release), and drop `kernel32`/`user32`/`gdi32`. Order matters: `vccorlib` before
   `msvcrt`.
2. **`/ZW` only on the shell TU.** The WinRT glue file gets
   `<CompileAsWinRT>true</CompileAsWinRT>`; everything else gets `false`. Precompiled
   headers off.
3. **No `main`.** Entry point is
   `struct App : implements<App, IFrameworkViewSource, IFrameworkView>`, and the
   manifest needs `EntryPoint="<Namespace>.App"`. SDL's `SDL_WinRTRunApp` handles
   this — see `sm64ex-uwp\ports\uwp\uwp\main.cpp:9` and
   `Starfox64Recomp-uwp\uwp\main.cpp` (45 lines total).
4. **Reach activated fast.** The ~250 ms watchdog is real. Load nothing before the
   first present.
5. **Do not trust CoreWindow for size.** It reports 1920x1080 even at 4K. Use
   `uwp_GetScreenSize()` from `libuwp`, or `SDL_GetWinRTDeviceFamily()` plus the
   HDMI display mode.
6. **Full tile asset set**, at exact sizes, or packaging fails with `APPX1619`.
   Alternatively copy `sm64ex-uwp`'s deliberately assetless MSIX approach, which is
   the right call for a spike.
7. **Manifest capabilities**: `broadFileSystemAccess`, `runFullTrust`,
   `MinVersion="10.0.17763.0"`. Add `expandedResources` only when measuring memory.
8. **Build the log sidecar in now.** A TCP listener on port 9000 so
   `xb-homebrew-vault` can attach. Without it there is no observability, and the
   debugger is documented as unreliable. Requires the loopback exemption.

## Success criteria

- [ ] `SDL3-uwp`'s `testdraw` builds unmodified.
- [ ] Our own project compiles for `WindowsStore` x64.
- [ ] `makeappx` + `signtool` produce a signed, installable package.
- [ ] It installs on the Series X via Device Portal and launches.
- [ ] A window appears, cleared to a known colour, at the **real** output
      resolution.
- [ ] Gamepad input registers; B exits cleanly.
- [ ] Log lines arrive over TCP with no debugger attached.

## Measurements to take while we are there

The reference set does not answer these, and this spike is the cheapest chance to.

- **Available memory**, with and without `expandedResources`. This replaces the
  unverified ~5 GB figure in [devmode-limitations.md](../devmode-limitations.md) with a
  measurement.
- **Whether `VirtualProtectFromApp` actually works on Series X hardware.** The
  reference set explicitly marks this untested, and it decides whether any
  JIT-based emulator is portable. A twenty-line test: allocate with
  `VirtualAllocFromApp`, write a `ret`, flip to executable, call it.
- **Whether `VirtualAlloc2FromApp` placeholders fail with `ERROR_INVALID_ADDRESS`**
  as PPSSPP reports, or work as xenia assumes. These two sources contradict each
  other and the answer shapes any memory-mirroring emulator port.
- **The real activation deadline.** Deliberately delay the first present and find
  where it dies.

These four measurements are arguably worth more than the hello world itself.
Record results back into [devmode-limitations.md](../devmode-limitations.md).
