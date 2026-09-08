# Target dossier — Ymir

**Status: deferred.** Research only. No work begins until both spikes pass.

Sega Saturn emulator. Local clone at `D:\workspace\_non_work_\Ymir`, upstream
`ymir-emu/Ymir`.

## Current state

- C++20, CMake + vcpkg.
- Applications: `apps\ymir-sdl3`, `apps\ymir-headless`, `apps\ymir-dbg`.
- **No UWP support whatsoever.** Zero hits for UWP, WinRT, or appxmanifest across
  `*.md`, `*.cmake`, and `*.json`. This is a porting candidate, not a port.

## Why it is the most attractive of the three

1. **Already on SDL3.** The primary frontend is `ymir-sdl3`, and `SDL3-uwp` plus the
   `uwp-dep` depot exist precisely to serve that. The windowing, input, and audio
   layers are the parts already solved by the ecosystem — see
   [stack-inventory.md](../stack-inventory.md).
2. **CMake + vcpkg.** Both have UWP paths: `set(CMAKE_SYSTEM_NAME WindowsStore)` and
   the `x64-uwp` triplet, as used by `sm64ex-uwp\ports\uwp\CMakeLists.txt:3-10`.
3. **Modern C++20 codebase**, so likely less legacy Win32 assumption to shim than an
   older project.
4. **The wrapper pattern fits cleanly.** Turn the core into a static library and add
   a `uwp/` target owning the WinRT entry point, exactly as
   `Starfox64Recomp-uwp\CMakeLists.txt:154-158` does.

## Open questions to answer before committing

Ordered by how much they would change the estimate.

1. **Does Ymir use a dynamic recompiler for SH-2, or an interpreter?** This is the
   decisive question. W^X is enforced on UWP and `PAGE_EXECUTE_READWRITE` is
   rejected — see [devmode-limitations.md](../devmode-limitations.md). A pure
   interpreter sidesteps the whole problem; a JIT means reworking the allocator to
   `VirtualAllocFromApp` + `VirtualProtectFromApp` with explicit W→X flips.
2. **What is its renderer?** If it draws through SDL3's renderer, the D3D11/D3D12
   WinRT backends in `SDL3-uwp` cover it. If it requires OpenGL or Vulkan directly,
   that is a much larger problem — both Dolphin and PPSSPP abandoned GL/Vulkan on
   UWP and forced D3D.
3. **How many vcpkg dependencies have an `x64-uwp` triplet?** Any dependency without
   one has to be built by hand or replaced. This is usually where the real time goes.
4. **Does it need memory mirroring?** The Saturn has multiple RAM regions; if the
   emulator relies on view aliasing, note that PPSSPP found
   `VirtualAlloc2FromApp` placeholders fail at runtime on UWP.
5. **Memory footprint versus the console budget.** Saturn is a modest system, so this
   is probably fine, but it should be measured rather than assumed.

## Sketch of the approach

Contingent on the answers above.

```
Ymir/
  CMakeLists.txt          + option(UWP_BUILD) — core becomes STATIC when set
  apps/ymir-uwp/          new target
    CMakeLists.txt        CMAKE_SYSTEM_NAME=WindowsStore, SDK 10.0.19041.0
    App.cpp               implements<App, IFrameworkViewSource, IFrameworkView>
    Package.appxmanifest  broadFileSystemAccess, runFullTrust, expandedResources
    compat/uwp_prefix.h   /FI-injected POSIX shims
```

Upstream stays mergeable: one `option()` and one new directory, following
`Starfox64Recomp-uwp\CMakeLists.txt:23-27`.

## Rough sequence

1. Answer questions 1 and 2 by reading the source. Cheap, and either answer could
   disqualify the target.
2. Audit the vcpkg manifest against `x64-uwp` triplet availability.
3. Get the core compiling as a static library for `WindowsStore` — expect a long
   tail of CRT and POSIX shims.
4. Add the WinRT shell, reusing the spike's shell wholesale.
5. Filesystem: point saves and BIOS at `LocalFolder`, probe a writable external root.
   See [filesystem.md](../filesystem.md).
6. Input via SDL3's game controller layer, which the WinRT backend already supports.

## Honest estimate

Cannot be given until questions 1 and 2 are answered. If the answers are
"interpreter" and "SDL3 renderer", this is the most tractable Xbox UWP emulator port
available in the reference set. If they are "JIT" and "Vulkan", it moves closer to
MAME's difficulty.
