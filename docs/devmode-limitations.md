# Xbox Dev Mode UWP limitations

Sourced from the working ports cloned alongside this repository. Every claim
below is either quoted from a file in that reference set, or explicitly flagged
as unverified. Paths are relative to `D:\workspace\_non_work_\`.

## Memory and the app-vs-game mode split

The maintainer reports roughly **5 GB available in game mode** on a Series X in
Dev Mode. That figure is **not corroborated anywhere in the reference set** and
should be treated as field experience pending measurement.

What the reference set does document is the *mechanism* rather than the numbers —
`dosbox-pure-uwp\docs\filebrowser\README.md:299-301`:

> ```
> - expandedResources is optional for file browser but needed for
>   Game Mode on Xbox (exclusive CPU cores + >=4GB memory).
>   Without it, emulator runs in "app mode" with fewer resources.
> ```

So the split is controlled by a manifest capability:

```xml
<rescap:Capability Name="expandedResources" />
```

Present in every port in the reference set except `xenia-canary-uwp` on its
`origin/Blades-UWP` branch, which notably omits it. Upstream RetroArch once went
the other way — `RetroArch\CHANGES.md:1539` records `- Xbox/UWP: Remove
expandedResources`.

An unrelated but adjacent storage cap, `dosbox-pure-uwp\README.md:123`:

> `- **Max 4GB** total ZIP size recommended for Xbox (storage limits)`

**Action item:** measure actual available memory in both modes on the Series X
during the SDL3 spike, and replace the 5 GB claim with a measurement.

## Dynamic code generation and JIT

This is the hardest constraint and the one most likely to decide whether a given
emulator can be ported at all.

The definitive writeup in the reference set is
`dosbox-pure-uwp\docs\DYNAREC_UWP.md`. The problem, at `:10-13`:

> ```
> VirtualAlloc returns NULL in AppContainer (UWP). malloc() fallback allocates
> non-executable memory. Dynarec crashes on first jump to generated x86 code.
> ```

The workaround, at `:17-21`:

> ``dosbox-uwp/local/dosbox-pure/src/cpu/dyn_cache.h``: replaced ``VirtualAlloc`` with
> ``VirtualAllocFromApp`` (same signature, UWP-compatible). Added
> ``cache_make_writable()``/``cache_make_executable()`` calls around code generation
> sites (``gen_runcodeInit``, ``gen_dh_fpu_saveInit``) using ``VirtualProtectFromApp``.

So dynamic code generation **is possible**, via the `...FromApp` API family, not
the plain Win32 memory APIs. Xenia does the same at its base layer:
`VirtualAllocFromApp` in `AllocFixed` (`xenia-canary-uwp\src\xenia\base\memory_win.cc:129`),
`VirtualProtectFromApp` in `Protect` (`:175`), `VirtualAlloc2FromApp` for
placeholder reservations (`:263`).

Two API availability floors are recorded in xenia:

- `xenia-canary-uwp\src\xenia\base\memory_win.cc:260` —
  `// VirtualAlloc2FromApp and MapViewOfFile3FromApp were added in 10.0.17134.0.`
- `xenia-canary-uwp\src\xenia\cpu\backend\x64\x64_code_cache_win.cc:246` —
  `// On UWP, FlushInstructionCache available starting from 10.0.16299.0.`

A manifest capability is also involved:

```xml
<Capability Name="codeGeneration" />
```

Declared by `dosbox-pure-uwp`, `XBSX2`, `Starfox64Recomp-uwp`, and xenia's UWP
branch. XBSX2 is the outlier that still calls plain `VirtualProtect` with
`PAGE_EXECUTE_READWRITE` (`XBSX2\common\Windows\WinHostSys.cpp:27,41`) and relies
on the `codeGeneration` + `runFullTrust` capability pair instead of the
`...FromApp` family.

Residual risks, quoted from `dosbox-pure-uwp\docs\DYNAREC_UWP.md:42-48`:

> - **Xbox certification**: JIT policies on Xbox Series may be stricter than
>   desktop UWP. Unknown if dynarec passes store verification.
> - **VirtualProtectFromApp**: Works on Windows 11 desktop. Xbox behavior untested.
> - **Exception handling**: If VirtualAllocFromApp or VirtualProtectFromApp fail,
>   dynarec logs the error and falls back to interpreter via existing
>   DISABLE_DYNAREC guard in config.h.

The last point is the pattern to copy: always keep an interpreter fallback behind
a compile-time guard, so a JIT failure degrades instead of crashing.

### W^X is enforced — the stronger statement

PPSSPP is more explicit than dosbox, and its conclusion is harsher. From
`ppsspp\Common\MemoryUtil.cpp:301-305`:

```c
// Needed on platforms that disable W^X pages for security. Even without block linking, still should be much faster than IR JIT.
// This might also come in useful for UWP (Universal Windows Platform) if I'm understanding things correctly.
#if PPSSPP_PLATFORM(IOS) || PPSSPP_PLATFORM(UWP) || defined(__OpenBSD__)
	return true;
```

That is `PlatformIsWXExclusive()` returning true for UWP, grouping it with iOS and
OpenBSD. Consequences in the same file:

- `AllocateExecutableMemory()` uses `PAGE_READWRITE`, **not**
  `PAGE_EXECUTE_READWRITE`, and calls `VirtualAllocFromApp` (`:167`).
- `AllocateMemoryPages()` does the same (`:234`).
- `ProtectMemoryPages()` (`:328-333`) uses `VirtualProtectFromApp` and asserts:
  `"Bad memory protect flags %d: W^X is in effect, can't both write and exec"`.

So a page may be writable or executable, never both at once. A JIT must explicitly
flip protection between emitting code and running it.

```mermaid
sequenceDiagram
    participant JIT as JIT / dynarec
    participant Mem as Memory page

    JIT->>Mem: VirtualAllocFromApp(PAGE_READWRITE)
    Note over Mem: writable, not executable
    JIT->>Mem: emit generated x86/native code
    JIT->>Mem: VirtualProtectFromApp(PAGE_EXECUTE)
    Note over Mem: cache_make_executable() —<br/>now executable, no longer writable
    JIT->>Mem: jump to generated code, run it
    JIT->>Mem: VirtualProtectFromApp(PAGE_READWRITE)
    Note over Mem: cache_make_writable() —<br/>flip back before the next emit
```

Calling plain `VirtualAlloc`/`VirtualProtect` with `PAGE_EXECUTE_READWRITE` — the
desktop shortcut every one of these engines started with — returns `NULL` or fails
outright in an AppContainer. There is no way to hold both flags at once on this
platform; the flip is mandatory, not an optimization. This matches the
`cache_make_writable()` / `cache_make_executable()` pair that dosbox added, and
confirms that pattern is mandatory rather than defensive.

**Relevance to the candidate ports.** This is the constraint that makes MAME the
hardest of the three targets — its dynamic recompilers are central, not optional,
and a codebase that assumes `PAGE_EXECUTE_READWRITE` needs its allocator reworked
rather than patched. It also affects gopher64, which is a Rust N64 emulator and
therefore has no `#ifdef` escape hatch to an interpreter unless one already exists
upstream.

## Memory mapping — placeholders do not work

The most valuable negative result in the reference set, because someone already
burned the time. `ppsspp\Common\MemArenaWin32.cpp:53-65`, from commit `67b4b68005`
"Comment on a failed UWP view aliasing attempt, document why it can't work":

```c
	// We just grabbed some RAM before using RESERVE. This commits it.
	//
	// NOTE: This ignores offset, so views don't alias - each gets its own storage. UWP defines
	// MASKED_PSP_MEMORY, which folds the uncached and kernel address bits away before they get
	// here, so the only casualties are the three VRAM mirrors at 0x04200000/0x04400000/0x04600000,
	// which practically nothing depends on.
	//
	// Don't try to fix this with placeholders: CreateFileMappingFromApp + VirtualAlloc2FromApp
	// (MEM_RESERVE_PLACEHOLDER) + MapViewOfFile3FromApp compiles and is available on the targeted
	// SDK, but the very first reservation fails at runtime with ERROR_INVALID_ADDRESS (487) - not
	// a per-view problem, the app container just won't hand out placeholders. Tried and reverted.
	void *ptr = VirtualAllocFromApp(viewbase, size, MEM_COMMIT, PAGE_READWRITE);
```

Read that carefully, because it **contradicts** xenia's approach. Xenia calls
`VirtualAlloc2FromApp` for placeholder reservations at
`xenia-canary-uwp\src\xenia\base\memory_win.cc:263`. PPSSPP tried exactly that and
found it compiles, links, and fails at runtime with `ERROR_INVALID_ADDRESS` (487),
concluding "the app container just won't hand out placeholders."

Either xenia's UWP branch never exercised that path, or behaviour differs by OS
build. **Do not plan a port around memory-view aliasing on UWP** without proving it
first on the actual console.

PPSSPP's fallback is address masking — `ppsspp\Core\MemMap.h:87-90`:

```c
// UWP has such limited memory management that we need to mask
// even in 64-bit mode. Also, when using the sanitizer, we need to mask as well.
```

which defines `MASKED_PSP_MEMORY` with `MEMVIEW32_MASK = 0x3FFFFFFF` (`:105`), and
every `GetPointer*` / `Read*Unchecked` AND-masks the address. `GrabMemSpace()`
skips `CreateFileMapping` entirely (`hMemoryMapping = 0`) and `ReleaseView()`
no-ops.

This is a real architectural cost: emulators that rely on hardware memory mirroring
must fall back to software masking on every access.

## No dynamic library loading

Libraries must be inside the package. `SDL3-uwp\docs\README-winrt.md:52`:

> `* .DLL file loading.  Libraries *MUST* be packaged inside applications.  Loading anything outside of the app is not supported.`

The only permitted mechanism is `LoadPackagedLibrary` —
`SDL3-uwp\src\loadso\windows\SDL_sysloadso.c:41-45` notes "WinRT only publicly
supports LoadPackagedLibrary() for loading .dll".

PPSSPP simply refuses to compile its loaders:

- `ppsspp\Common\GPU\D3D11\D3D11Loader.cpp:4-6` —
  `#if PPSSPP_PLATFORM(UWP)` / `#error This file should not be compiled for UWP.`
- `ppsspp\Common\GPU\Vulkan\VulkanLoader.cpp:362-363` — `#elif PPSSPP_PLATFORM(UWP)`
  / `return nullptr;`, because `LoadLibrary("vulkan-1.dll")` is impossible.

Consequence: any plugin architecture, any runtime-discovered core, any
`dlopen`-style extension mechanism must be either statically linked or shipped in
the package and loaded via `LoadPackagedLibrary`. This affects libretro-style
designs directly — and explains why `scummvm-uwp` bundles its core DLL rather than
discovering it.

## Controller support is restricted to Xbox-compatible devices

`SDL3-uwp\docs\README-winrt.md:56-58`:

> ```
> Windows limits game-controller support in UWP apps to, "Xbox compatible controllers" (many controllers that work in Win32 apps, do not work in UWP, due to restrictions in UWP itself.)
> ```

Expanded later in the same document:

> "Windows only permits certain game controllers and joysticks to work within WinRT
> / UWP apps. Even if a game controller or joystick works in a Win32 app, that
> device is not guaranteed to work inside a WinRT / UWP app. According to
> Microsoft, "Xbox compatible controllers" should work inside UWP apps, potentially
> with more working in the future. This includes, but may not be limited to,
> Microsoft-made Xbox controllers and USB adapters."

DirectInput is unavailable — `SDL3-uwp` sets `HAVE_DINPUT_H 0`, and XBSX2 compiles
DirectInput out entirely. Plan for Xbox controllers only; do not promise arcade
sticks or exotic adapters.

## Display — CoreWindow lies on Xbox

`ppsspp\UWP\Common\DeviceResources.cpp:515-533`:

```cpp
// If we're running on Xbox, use the HDMI mode instead of the CoreWindow size.
// In UWP, the CoreWindow is always 1920x1080, even when running at 4K.
```

So querying the window gives 1920x1080 regardless of the real output. The correct
source is `HdmiDisplayInformation::GetCurrentDisplayMode()`, or
`GetGamingDeviceModelInformation()` to map console model to maximum resolution —
`SDL3-uwp` implements the latter (see [stack-inventory.md](stack-inventory.md) for
the model-to-resolution table).

PPSSPP also applies Xbox-specific DPI correction:
`m_effectiveDpi = 96.0f / m_logicalSize.Height * 1080.0f` (`:477`), and skips the
Microsoft Basic Render Driver adapter with `// Skip, very slow and not usefull for
Xbox` (`:257`).

## Graphics driver fragility

Not a hard limit, but a pattern of defensive workarounds that says something about
driver quality in Dev Mode.

- `dolphin\Source\Core\VideoBackends\D3D12\VideoBackend.cpp:69` —
  `g_backend_info.bSupportsLogicOp = false;` on UWP.
- `dolphin\Source\Core\VideoCommon\ShaderCache.cpp:72` — thread count clamped to 2,
  "On Xbox, reduce the number of precompiler threads to avoid overwhelming the
  driver"; `:82` "On Xbox, always wait for shaders to compile before starting to
  avoid driver issues"; `:893,921` pipeline disk-cache serialization disabled.
- `dolphin\Source\Core\VideoCommon\XboxUberShaderWorkarounds.cpp` — an entire file
  inside `#ifdef WINRT_XBOX`, forcing simplified blending, passthrough geometry,
  limited texture variants, `MAX_COMPILER_THREADS=2`, `MAX_SHADER_VARIANTS=64`, and
  noting "Default mode is the most restrictive for stability".
- `mesa-uwp\src\microsoft\vulkan\dzn_cmd_buffer.c` —
  `// Instance masks not supported on UWP driver at time of writing`.

Note the tension with the startup watchdog: Dolphin waits for shader compilation
before starting, while the watchdog punishes slow activation. Both constraints are
real; reconciling them is a per-port design problem.

## Other API gaps

Collected from what the ports had to stub or remove:

- **GDI is largely absent.** `mesa-uwp` had to reimplement ten GDI entry points —
  see [stack-inventory.md](stack-inventory.md).
- **No `MapVirtualKey()`**, so scancode/keycode conversion is unreliable
  (`README-winrt.md`).
- **No programmatic custom cursors** — "These don't appear to be supported by
  WinRT."
- **No `SDL_WarpMouseInWindow()` / `SDL_WarpMouseGlobal()`** — "This are not
  currently supported by WinRT itself."
- **No compilation with anything other than Visual C++** (`README-winrt.md`). This
  is a direct constraint on the Rust plan; see [rust-uwp.md](rust-uwp.md).
- Also stubbed across the ports: dbghelp, `CreateToolhelp32Snapshot`,
  `SetWindowsHookEx`, DirectSound, console APIs, `SetErrorMode`,
  `EnumDisplaySettings`, `GetConsoleWindow`, `GetFileVersionInfo`, `SetupAPI.h`.

## Storage path semantics

From `SDL3-uwp\include\SDL3\SDL_system.h`:

- `SDL_WINRT_PATH_INSTALLED_LOCATION` — "The installed app's root directory. Files
  here are likely to be read-only."
- `SDL_WINRT_PATH_TEMP_FOLDER` — "Files written here may be deleted at any time."

See [filesystem.md](filesystem.md) for the full picture.

## Process lifecycle — the startup watchdog

The least obvious failure mode, and the one most likely to waste days. From
`scummvm-uwp\docs\DISCOVERIES.md:811-821`:

> "Death occurs at consistent **~225ms** after `CoreApplication::Run start` …
> Under debugger, runs indefinitely… **H-Struct-A: Activation watchdog timing
> (STRONGEST)** Xbox UWP process lifecycle requires the app to reach "activated"
> state within ~250ms."

A second hypothesis at `:823-829` attributes some silent deaths to
`OutputDebugString` from the core becoming an unhandled first-chance exception
(`DBG_PRINT exception 0x40010006`) when no debugger is attached.

Practical consequences:

- The app must reach activated state and present a first frame fast. Do not block
  the activation path on asset loading, shader compilation, or filesystem scans.
- Behaviour differs with and without a debugger attached, so "works when
  debugging" proves nothing.
- Avoid unguarded debug output in release builds.

A concrete instance of the same class of bug, from the Godot port —
`Mega-Man-X8-16-bit-uwp-edition\docs\Licoes_do_Port_Godot3_para_UWP_Xbox.md:49`:

> `O cache tentava aquecer 177 partículas e shaders antes da primeira tela. No UWP isso podia fechar o aplicativo.`
>
> ("The cache tried to warm 177 particles and shaders before the first screen.
> On UWP this could crash the app.")

## Debugging is unreliable

`dosbox-pure-uwp\README.md:373`:

> "Xbox UWP development is painful — the Visual Studio Remote Debugger
> disconnects constantly, and the Xbox Device Portal web UI is slow."

The established workaround is an out-of-band log/REPL sidecar over TCP. The
reference implementation is `extern\uwp-xray-depot`, compiled only under
`#ifdef XB_INSPECTOR_ENABLED` (`dosbox-pure-uwp\README.md:367`). The maintainer's
own `xb-homebrew-vault` implements the PC-side counterpart, discovering agents on
TCP ports 9000-9009 via `XrayAgentService.cs`.

**Plan on this.** Build the log sidecar into the SDL3 spike from the start rather
than discovering later that nothing is observable.

## Network loopback is blocked in AppContainer

AppContainer processes cannot reach localhost by default. Every affected project
ships an exemption helper:

- `dosbox-pure-uwp\scripts\loopback-exempt.ps1` — adds a `CheckNetIsolation`
  exemption for the package family.
- `x-files-uwp\tools\liberate-loopback.ps1` / `.sh`, documented in
  `x-files-uwp\docs\PORTAL-APPDATA.md`.
- `xb-homebrew-vault` exposes this as a GUI feature (`LoopbackExemptViewModel`).

This matters directly for the log sidecar above, if it listens on localhost.

## Release-build subsystem trap

Two independent ports hit the same class of problem where a `WINDOWS` subsystem
release build crashes at startup.

The Godot lane's workaround, from
`Mega-Man-X8-16-bit-uwp-edition\docs\Guia_de_Build_e_Configuracao_do_Manifesto_UWP_v2.md:23-33`:
run `EDITBIN /subsystem:CONSOLE` on the exported executable and add a native
`FreeConsole()` helper.

The C++ lane avoids it structurally — `Starfox64Recomp-uwp\CMakeLists.txt:296-306`
skips `/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup` entirely when `UWP_BUILD` is on.

## Certificate trust

`Mega-Man-X8-16-bit-uwp-edition\docs\Licoes_do_Port_Godot3_para_UWP_Xbox.md:74`:

> `O erro 0x800B0109 no PC indica que o certificado autoassinado não foi confiado… foi necessário importá-lo, com elevação, em LocalMachine\Root e LocalMachine\TrustedPeople.`
>
> ("Error 0x800B0109 on PC means the self-signed certificate wasn't trusted…
> it had to be imported, elevated, into LocalMachine\Root and
> LocalMachine\TrustedPeople.")

On the console side the equivalent step is installing the `.cer` through Device
Portal → Certificates. See [deploy.md](deploy.md).

## Packaging asset gate

Tile and logo assets are a hard packaging requirement, not cosmetic. The full
44/71/150/310 set plus splash and store logo is needed, at exact sizes.
`scummvm-uwp\docs\DISCOVERIES.md:112` records the failure:
`APPX1619 — asset sizes wrong for their roles`, and `:125` notes
"Native splash bitmaps are size-locked by scale".

`sm64ex-uwp` sidesteps this with a deliberately assetless MSIX — worth copying
for the spikes, where artwork is noise.

## Filesystem

Covered separately and in depth in [filesystem.md](filesystem.md), because it has
three distinct viable strategies rather than one constraint.

## Open questions

- Actual memory ceilings in app mode versus game mode on Series X. Measure.
- Whether `VirtualProtectFromApp` behaves on Series X hardware as it does on
  desktop Windows 11. The reference set explicitly marks this untested.
- Whether the ~250 ms activation watchdog is a real documented platform limit or
  an empirical artifact of one project's boot path.
