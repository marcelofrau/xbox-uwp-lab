# Xbox Dev Mode UWP Limitations & Platform Findings

Sourced from working ports shipped and tested on retail Xbox Series X|S
hardware across `gopher64`, `Ymir`, `scummvm-uwp`, `dosbox-pure-uwp`,
`x-files-uwp`, `mesa-uwp`, `SDL3-uwp`, `dolphin`, `ppsspp`, `XBSX2`,
`RetroArch`, and `xenia-canary-uwp`.

Every claim below is either measured on retail hardware, quoted from a verified
source file, or explicitly flagged as still open.

---

## 1. Memory, Game Mode vs. App Mode, and Thread Stack

- **Measured retail Xbox Series X RAM & Virtual Memory ceilings (`10.0.26100.9691`,
  [2026-12-29 baseline](experiments/2026-12-29-series-x-baseline.md)):**
  - **Game Mode** (`<rescap:Capability Name="expandedResources" />` + Dev Home
    `App type: Game` or `DefaultUWPContentTypeToGame=true`): **`5,120 MB` (5 GB)**
    hard cap (`MemoryManager::AppMemoryUsageLimit` and `GlobalMemoryStatusEx`
    `total_phys_mb = total_pagefile_mb = 5120`). `TrySetAppMemoryUsageLimit`
    rejects requests > 5,120 MB (`6144`, `8192`, `12288` all return `false`).
  - **Untouched `MEM_COMMIT` counts 1:1:** Both `commit_untouched` and
    `commit_touched` via `VirtualAllocFromApp` stop at `4,992 MB` allocated
    (`peak_usage_mb = 5,031 MB`) with `ERROR_COMMITMENT_LIMIT (1455)` — clean
    failure if checked, zero overcommit.
  - **`MEM_RESERVE` is effectively free:** Sweeping `32,768 MB` (32 GB) of
    `VirtualAllocFromApp(MEM_RESERVE)` used only `+0.07 MB` of `AppMemoryUsage`
    (`max_app_addr = 0x00007FFFFFFEFFFF`).
  - **NEW — Hard `1,024 MB` simultaneous `MapViewOfFileFromApp` quota:** Both
    pagefile-backed and disk-backed simultaneous views stop at **exactly
    `1,024 MB`** (`ERROR_NOT_ENOUGH_MEMORY = 8`), verified identically at 64,
    128, and 256 MB step sizes!
  - **NEW — Disk-backed `file_map` bypasses 5 GB RAM accounting AND runs at
    12–14.7 GB/s when cached in OS RAM:**
    Mapping & writing **1,024 MB** simultaneous views over a `TempState` NVMe
    file increased `AppMemoryUsage` by only **`~1.9–2.0 MB`**, even while
    holding `4,608 MB` of private RAM (`5,632 MB` total simultaneously live!).
    Hot `file_map` bandwidth measured **`12,011 MB/s` write / `14,058 MB/s`
    read** (vs. `14,607 / 16,138 MB/s` raw private RAM — ~87% of RAM speed),
    while rolling 128 MB views streamed **`8,192 MB` (8 GB)** at `29.48 MB`
    app usage.
  - **D3D12 GPU heaps share the 5,120 MB Game Mode budget:** Both
    `D3D12_HEAP_TYPE_DEFAULT` and `UPLOAD` sweeps (`4,096 MB`, `dxgi_budget =
    4,147 MB`) increased `AppMemoryUsage` 1:1 (`4,141` / `4,396 MB`) — there is
    no separate 512 MB VRAM pool outside the 5 GB cap.
  - **Kernel-level Hypervisor RAM proof (`0.1.0.4`–`0.1.0.5`):**
    `ntdll.dll!NtQuerySystemInformation(SystemBasicInformation)` returns
    **`NumberOfPhysicalPages = 1,310,720` (`5,120 MB` exact)** — the Xbox
    Hypervisor literally only maps 5,120 MB of physical RAM into the UWP Game
    Mode guest VM (`DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL = 0 MB`, AWE fails
    `1314`). However:
    - **16 GB rolling `file_map`** (`TempState` NVMe, `16.08 GB` free) completed
      all **`16,384 MB`** at `28.59 MB` app usage (`~186–513 MB/s` cold SSD,
      `9.8–11.7 GB/s` hot up to 1,024 MB while holding 4,096 MB private RAM!).
    - **`SEC_RESERVE` 16 GB anonymous sections**, **`MEM_WRITE_WATCH` +
      `GetWriteWatch` (4 KB granularity)**, **`VirtualFree(..., MEM_DECOMMIT)`
      immediate commit reclamation** (`545.9 -> 33.9 MB`), and dynamic
      **`AddVectoredExceptionHandler` (`kernelbase.dll`)** **all work on retail
      Xbox (`0.1.0.6`, `debugger: false`)** — proving a **transparent 8–16 GB
      flat user-mode VEH + ZRAM (LZ4 in-RAM) pager** with **`9.44–9.60 µs`
      fault+decommit+commit latency** (zero manual bank switching!).
  - **VM hints & Large Pages:** `OfferVirtualMemory`, `ReclaimVirtualMemory`,
    and `DiscardVirtualMemory` all return `0` (`ERROR_SUCCESS`);
    `MEM_LARGE_PAGES` fails with `1314` (`ERROR_PRIVILEGE_NOT_HELD`).
  - **App Mode** (default when `DefaultUWPContentTypeToGame=false`): **`~1 GB`**
    cap — and on Xbox One, App Mode also restricts D3D12 down to FL 10.1
    (`scummvm-uwp/docs/XBOX-TILE-LAUNCH-KILL.md`).
  - **Debugger mask:** Running under the Visual Studio remote debugger lifts
    the 1 GB App Mode cap, masking out-of-memory kills until launched from the
    Xbox tile!
  - **Identity rename trap:** Changing the package identity resets the Dev Home
    `App type: Game` toggle back to `App` (`scummvm-uwp/docs/XBOX-TILE-LAUNCH-KILL.md`).
- **Default 1 MiB thread stack overflow:** UWP's default 1 MiB main-thread stack
  silently overflows on large stack frames (such as savestate deserialization in
  Rust or deep emulator call chains). Always set
  `<StackReserveSize>8388608</StackReserveSize>` (8 MiB) in the host `.vcxproj`
  (`gopher64/uwp/gopher64-uwp.vcxproj:60`, commit `40d3f71`).
- **Recommended archive ceiling:** `dosbox-pure-uwp/README.md:123` recommends a
  **4 GB max** total ZIP size for Xbox storage limits.

---

## 2. Dynamic Code Generation, W^X, and Dual-View Mapping

> **Full deep dive:** [dynarec-jit.md](dynarec-jit.md)

Summary of retail Xbox measurements:

- Requires `<rescap:Capability Name="codeGeneration" />`.
- Plain `VirtualAlloc`/`VirtualProtect` with `PAGE_EXECUTE_READWRITE` fails in
  AppContainer; `VirtualProtectFromApp` also rejects `PAGE_EXECUTE_READWRITE`.
- **`RW -> RX` works** (`VirtualProtectFromApp(..., PAGE_EXECUTE_READ)` passed
  `jit-smoke: PASS (ret=142)` on retail Xbox), **but `RX -> RW` re-protection
  FAILS on retail Xbox** (`gopher64/docs/xbox-port/03-decisions.md:363`).
- **Winning solution:** **Dual-View RW/RX section mapping** via
  `CreateFileMappingFromApp(INVALID_HANDLE_VALUE, ..., PAGE_EXECUTE_READWRITE | SEC_COMMIT)`
  + two `MapViewOfFileFromApp` views (`FILE_MAP_ALL_ACCESS` RW + `FILE_MAP_EXECUTE | FILE_MAP_READ` RX) + `FlushInstructionCache`. Zero `VirtualProtectFromApp`
  calls, zero TLB shootdowns, dense 16-byte packing, live in-place jump
  patching (`gopher64/src/ui/uwp/dynarec/arena.rs:133-185`, `dosbox-pure-uwp`
  `a2fdf8d`). Verified on retail Xbox (`RX_TO_RW_STATE=3`, 256 MiB VR4300 +
  32 MiB RSP arenas, 0 flushes).

---

## 3. Memory Mapping — Placeholders & Aliasing NOW PROVEN WORKING (`26100.9691`)

Historically, `ppsspp/Common/MemArenaWin32.cpp:53-65` (commit `67b4b68005`)
recorded that `VirtualAlloc2FromApp(MEM_RESERVE_PLACEHOLDER)` +
`MapViewOfFile3FromApp` failed at runtime with `ERROR_INVALID_ADDRESS` (487),
contradicting Xenia's UWP branch (`memory_win.cc:263`).

**Resolved on retail Xbox Series X (`10.0.26100.9691`, 2026-12-29,
[baseline report](experiments/2026-12-29-series-x-baseline.md)):**
- `VirtualAlloc2FromApp(MEM_RESERVE | MEM_RESERVE_PLACEHOLDER)` → **`ok` (`0`)**
- `VirtualFree(MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)` split → **`ok` (`0`)**
- Dual `MapViewOfFile3FromApp(..., MEM_REPLACE_PLACEHOLDER)` aliasing → **`ok` (`0`),
  wrote `0xDEADBEEF` to view 1 and read back `0xDEADBEEF` from view 2!**

Hardware memory mirroring / fastmem via placeholders **is viable** on modern
Xbox Series X OS builds, subject to the `1,024 MB` simultaneous mapped-view
quota documented in §1.

---

## 4. Tile-Launch Kill, `OutputDebugString` Trap, and Lifecycle

In September 2026, silent tile-launch deaths in `scummvm-uwp` (~225 ms after
start, while working indefinitely under the VS debugger) were suspected to be an
undocumented "~250 ms activation watchdog". In October 2026, `scummvm-uwp`
**solved and verified the actual root causes**
(`scummvm-uwp/docs/XBOX-TILE-LAUNCH-KILL.md`, commit `58a476e`):

```mermaid
flowchart TD
    A["App launched from Xbox tile
    (no debugger attached)"] --> B["OutputDebugString called
    (from Mesa os_log_message or logger)"]
    B --> C["Raises first-chance exception
    0x40010006 / 0x4001000A"]
    C --> D{"Current thread on a
    custom malloc'd stack?
    (e.g. libco amd64.c)"}
    D -->|Yes: TEB StackBase/Limit mismatch| E["RtlDispatchException ->
    EXCEPTION_STACK_INVALID
    SILENT PROCESS KILL
    (bypasses SetUnhandledExceptionFilter)"]
    D -->|No: normal thread stack| F["Check CoreWindow::Activate()
    + App vs Game RAM cap"]

    style E fill:#da3633,color:#fff
    style F fill:#238636,color:#fff
```

Three rules to survive tile launch unconditionally:

1. **Gate every `OutputDebugString` call behind `IsDebuggerPresent()`**
   (`scummvm-uwp` `58a476e`, `gopher64/uwp/host/host_log.cpp:36,88`). If a third-
   party DLL (such as Mesa or a libretro core on a custom coroutine stack) calls
   `OutputDebugString` unconditionally, install a VEH returning
   `EXCEPTION_CONTINUE_EXECUTION` for `0x40010006`, `0x40010007`, and
   `0x4001000A` (no logging/allocating/locking inside the VEH).
   - **Important API-partition caveat:** `AddVectoredExceptionHandler` is **not**
     in the strict UWP API partition (`gopher64/uwp/host/host_log.cpp:69`) —
     for strict AppContainer / Store-CRT builds, use
     `SetUnhandledExceptionFilter` with raw lock-free `WriteFile` and avoid
     unguarded `OutputDebugString`.
2. **Call `CoreWindow::GetForCurrentThread()->Activate()` immediately** at
   startup and move heavy work (ZIP extraction, asset loading, shader
   precompilation, DLL loading) to an async worker while the UI thread pumps
   events and presents a blank/splash frame (`scummvm-uwp` `58a476e`). Do not
   call `ProcessEvents` before `SDL_Init`.
3. **Never tear down the swapchain on `SDL_EVENT_WILL_ENTER_BACKGROUND`:** UWP
   does not deliver `RENDER_DEVICE_RESET` on resume, leaving a permanent black
   screen (`gopher64/docs/xbox-port/06-platform-layer.md:142`).
4. **Always test from the Xbox tile** (`debugger: absent`), never trust F5
   debugger runs alone.

---

## 5. Audio: SDL3 WASAPI Deadlock & XAudio2 Dynamic Rate Control

One of the highest-impact findings across **three** independent ports (`Ymir`,
`gopher64`, `dosbox-pure-uwp`):

- **SDL3-uwp WASAPI deadlocks permanently on Xbox:** Both `Ymir` (D20,
  `Ymir/docs/uwp/HANDOFF.md:340-476`) and `gopher64` (D-08,
  `gopher64/docs/xbox-port/03-decisions.md:169`) proved that
  `SDL_OpenAudioDeviceStream()` blocks forever inside
  `ActivateAudioInterfaceAsync()` → `WaitForCompletion()`
  (`SDL_wasapi_winrt.cpp:306,317`, `SDL_WaitSemaphore` with no timeout). Pumping
  the CoreWindow dispatcher 4,994 times over 10 seconds did **not** unblock it.
- **Mandatory workaround: native synchronous XAudio2** (`XAudio2Create` →
  `CreateMasteringVoice` using the 7-arg SDK 10.0.28000 signature with
  `AudioCategory_GameEffects` → `CreateSourceVoice`,
  `Ymir/apps/ymir-sdl3/src/app/audio/xaudio2_backend.cpp:66-107`).
- **Xbox XAudio2 ring floor & crystal drift:**
  - Buffer rings below ~48 ms crackle on Xbox (`4 × 12 ms = 48 ms` floor noted
    in `docs/xbox-uwp-ecosystem.md:295`; `dosbox-pure-uwp` uses `8 × 8 ms = 64 ms`
    targeting 32 ms; `Ymir` uses a 4096-frame / ~93 ms ring with `4 × 256`
    submitted chunks targeting 35 ms).
  - **QPC vs. audio DAC crystal drift** inevitably causes periodic pops or
    underruns unless corrected with **closed-loop Dynamic Rate Control (DRC)**
    via hardware `IXAudio2SourceVoice::SetFrequencyRatio()`:
    - `Ymir` (D32): `±1.5%` max skew (`kMaxRateSkew = 0.015f`), smoothing `0.08`,
      deadband `0.0002f` → `0` underruns/overruns on *Sega Rally* at 60 fps.
    - `dosbox-pure-uwp` (`1.1.0.265`): `±0.5%` max skew toward 32 ms →
      `audio_write_ms` max dropped `3.11 ms -> 0.02 ms`, `0` underruns at 70 Hz.
    - `gopher64` (D-36/D-37/D-41): `SetFrequencyRatio` drift control + short-gap
      concealment + pitch-preserving time stretching (2.5–14 ms correlated
      period repeat with 4 ms crossfade) when emulation dips below real time.

---

## 6. Display, Graphics, and Swapchain Rules

> **Full Vulkan / Mesa Dozen deep dive:** [vulkan-dozen.md](vulkan-dozen.md)

- **CoreWindow lies about resolution:** `CoreWindow` always reports
  `1920×1080` on Xbox even at 4K (`ppsspp/UWP/Common/DeviceResources.cpp:515-533`).
  Query `HdmiDisplayInformation::GetCurrentDisplayMode()` (after
  `CoreWindow::Activate()`) or `GetGamingDeviceModelInformation()`.
- **CoreWindow swapchain constraints (`Ymir` D18, `mesa-uwp` `533a26e1dd8`):**
  - Use `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL` and **`DXGI_SCALING_STRETCH`**.
  - **Do not** use `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING`,
    `VK_PRESENT_MODE_IMMEDIATE_KHR`, frame-latency waitable objects, or
    `SetMaximumFrameLatency` on Xbox CoreWindow swapchains.
  - **Never attach two swapchains to the same CoreWindow simultaneously**
    (deadlocks with `WrongThreadException`, `scummvm-uwp`).
- **D3D12 driver ceilings on retail Xbox (`SraKmd_arden`):**
  - `D3D_FEATURE_LEVEL_11_0` (`0xb000`), **Shader Model 6.4 (`0x64`)**,
    `wave=64-64`, `Native16BitShaderOpsSupported=0`,
    **`EnhancedBarriersSupported=0`** (force legacy `ResourceBarrier`, as in
    `Ymir` D17 and `XBSX2`), `RelaxedFormatCastingSupported=0`,
    `ExtendedCommandInfoSupported=0`, `ViewInstancingTier=0`,
    `CastingFullyTypedFormatSupported=1`, `TypedUAVLoadAdditionalFormats=1`.
  - CPU writes to `WRITE_BACK` D3D12 heaps are **invisible to the GPU** on
    Xbox Series — use `WRITE_COMBINE` for uploads and `_mm_clflush` +
    `_mm_mfence` on non-coherent `WRITE_BACK` readback heaps
    (`mesa-uwp` `533a26e1dd8`).
  - Pre-compile and sign DXIL shaders at build time with Windows SDK `dxc` (has
    `dxil.dll`) when possible (`Ymir` D5/D6) to avoid shipping `dxcompiler.dll`.
  - Cap parallel shader precompilation threads at 2 (`dolphin/Source/Core/VideoCommon/ShaderCache.cpp:72`);
    Xbox PSO compiles take 0.4–0.7 s each.

---

## 7. Input: Gamepads, Keyboards, and the Physical USB Mouse Allowlist

- **Gamepad enumeration trap:** In `SDL3-uwp`, XInput and HIDAPI are disabled;
  you **must** call `SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1")` *before*
  `SDL_Init()`, or `joysticks=0 gamepads=0` (`Ymir/docs/uwp/TESTING.md:166-176`,
  `gopher64/docs/xbox-port/06-platform-layer.md:23`). When using WinRT
  `Windows.Gaming.Input` directly, always enumerate `Gamepad::Gamepads` at
  startup because `GamepadAdded` does not fire for already-connected controllers.
- **Xbox-compatible controllers only:** DirectInput is unavailable
  (`HAVE_DINPUT_H 0`). Set `SDL_HINT_WINRT_HANDLE_BACK_BUTTON=1` (or handle
  `SystemNavigationManager::BackRequested`) so the B button does not minimize
  the app.
- **ImGui gamepad navigation deadlock (`Ymir` D22/D23/D33):** Never gate
  `ImGuiConfigFlags_NavEnableGamepad` on `io.NavActive` (circular deadlock with
  no keyboard), and set `io.ConfigNavCursorVisibleAlways = true` to avoid
  dropped first-`A` presses.
- **Keyboard:** Always use CoreWindow `AcceleratorKeyActivated` (not `KeyDown`/
  `KeyUp`) to receive all keys (`RetroArch/uwp/uwp_main.cpp:577-582`).
- **Physical USB mouse is blocked by an Xbox identity allowlist:**
  - Normal sideloaded UWP identities receive **zero hardware mouse input** —
    `CoreWindow::Pointer*` and `MouseDevice::MouseMoved` remain dead, and
    `GameInput` mouse returns `0x80004001 E_NOTIMPL`
    (`dosbox-pure-uwp/docs/mouse-xsupport/04-xbox-identity-and-mouse.md:1-352`).
    (Xbox's controller "mouse mode" is virtual cursor emulation, not USB mouse.)
  - **Known Dev Mode workaround (Microsoft Edge identity):** Repackaging with
    `Identity Name="Microsoft.MicrosoftEdge"` and
    `Publisher="CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, S=Washington, C=US"`
    (PFN suffix `8wekyb3d8bbwe`), signed with a self-signed cert whose subject
    round-trips in **exact RDN order** (OpenSSL drops `S=` and MSIX reverses
    RDNs — pass `/C=US/ST=Washington/L=Redmond/O=Microsoft Corporation/CN=Microsoft Corporation`
    and verify unpacked manifest, else `0x8007000B`). Tradeoffs: breaks
    in-place updates, isolates `LocalState`, and may collide by PFN
    (`0x80073CF3`). Dev Mode only. Earlier evidence suggesting every suffixed
    name was rejected was not reproduced; the same publisher/cert with
    `Microsoft.MicrosoftEdge.XboxProbe` also received physical mouse input in the
    retail-console test below.
- **Probe harness verification (2026-12-30, retail Xbox, tile launch):** The
  normal package identity `XboxUwpLab.Probe_z6wkybe4bv71c` received zero events
  after a physical mouse move/click/wheel test in `0.1.0.15`. The same executable
  as `Microsoft.MicrosoftEdge_8wekyb3d8bbwe` (`0.1.0.17`) produced 129
  `CoreWindow` events (117 moved, 6 pressed, 6 released) and 439
  `MouseDevice::MouseMoved` events. A suffixed identity,
  `Microsoft.MicrosoftEdge.XboxProbe_8wekyb3d8bbwe`, also produced 78 pointer
  events and 232 `MouseDevice` events. This A/B result confirms a Microsoft Edge
  **prefix** allowlist on the tested console, not an exact-name-only rule.
  Probe `0.1.0.16+` exposes the counters live on the TV HUD and via
  `python harness/mcp/xbox_probe_mcp.py input-mouse [--reset]`.
  Edge identity did **not** exceed the existing Game-sized VM: under both normal
  and Edge identities, `TrySetAppMemoryUsageLimit(8192)` remained false at
  5120 MB; the Edge touched-commit sweep reached 4864 MB then failed at the next
  256 MB step with `VirtualAllocFromApp` error 1455. A package-profile test is
  currently **inconclusive** for App-vs-Game policy: builds without
  `expandedResources` reported 5120 MB for both Edge and non-Edge identities on
  this console, so no RAM effect is attributed to the Edge name from those runs.

- **External research + probe diagnostics (2026-12-30):** Public Microsoft
  documentation and UWP-on-Xbox field reports explain the earlier “App Mode
  without `expandedResources` still got 5 GB” result: Dev Home's *Treat UWP apps
  as games by default* and per-title App type override package classification.
  Probe `0.1.0.19` now reports both
  `MemoryManager::ExpectedAppMemoryUsageLimit` and `HasExpandedResources` so
  future matrix runs cannot infer Game Mode from the numeric limit alone.
  On the normal tile-launched probe, the live values were
  `expected_limit_mb=5120` and `has_expanded_resources=true` (`0x00000000`).

- **Public evidence for the next matrix (checked 2026-12-30):** Microsoft Learn
  states that `hevcPlayback` gives foreground apps 3.25 GB rather than the normal
  app budget, makes the app exclusive with games, and is not described as
  additive to Game Mode (`learn.microsoft.com/.../hevc-xbox`). Microsoft Q&A and
  Chuck Walbourn's UWP-on-Xbox guidance state that physical mouse input is
  enabled only for selected UWP titles and is not generally self-enabled.
  Walbourn also documents that Dev Home / *Treat UWP apps as games by default*
  controls Game classification independently of `expandedResources`. These
  are external hypotheses/constraints, while only the measurements elsewhere
  in this section are retail-console evidence.

- **Controlled resource-policy matrix (2026-12-30, Series X, tile launch):**
  With `DefaultUWPContentTypeToGame=false` and newly installed package families,
  normal App mode reported `limit_mb=1024`, `expected_limit_mb=1024`, and
  `HasExpandedResources=false`; its WDDM shared-system figure was 832 MB.
  An Edge-prefix identity with `hevcPlayback` in that same App classification
  reported `limit_mb=3328`, `expected_limit_mb=3328`, `HasExpandedResources=false`,
  and `extended_limit_mb=0`. A touched-commit sweep reached 3,072 MB allocated,
  3,112.55 MB app usage, then failed on the next 256 MB block with error 1455.
  That package still received 58 `CoreWindow` mouse events and 246
  `MouseDevice::MouseMoved` events. Thus Edge identity and HEVC are independent
  policies: Edge controls mouse delivery; `hevcPlayback` changes the App-mode
  budget, while neither adds memory on top of Game mode. After the test,
  `DefaultUWPContentTypeToGame` was restored to `true`, and the normal probe again
  reported `limit_mb=5120`, `expected_limit_mb=5120`, and
  `HasExpandedResources=true`.


- **Edge identity A/B policy matrix (2026-12-30, Series X, tile launch):**
  `Microsoft.MicrosoftEdge.XboxProbe` under the original Microsoft publisher
  and the same identity under the lab's own `CN=XboxUwpLab Dev` publisher both
  received physical mouse input; publisher identity is therefore not sufficient
  to explain the allowlist. The lab-publisher variant produced 131 `CoreWindow`
  mouse events (82 moved, 20 pressed, 20 released, 9 wheel) and 536
  `MouseDevice::MouseMoved` events. A normal-identity control remained at zero.
  Outside mouse delivery, the same loopback cases, PackageManager access,
  D3D12 caps, W^X/placeholder behavior, and 5120 MB limit were observed for Edge
  and normal identities.

---

## 8. Physical Optical CD-ROM Access

Proven on retail Xbox Series X in `Ymir` (`uwp-v0.4.4.1440`, *Sonic R* physical
CD at **99.98% cache hit rate, 823.9 KB/s / 4.78×, 0 SCSI errors, 60 fps**,
~10 retail Saturn discs confirmed booting, `Ymir/docs/uwp/HANDOFF.md:14-15`,
`libs/ymir-core/src/ymir/media/host_cd_uwp.cpp:39-50,94,328,609`):

- Declare `<DeviceCapability Name="optical" />` and the CD-ROM device interface
  GUID `53f56308-b6bf-11d0-94f2-00a0c91efb8b` in `Package.appxmanifest`.
- Open the drive via `Windows.Devices.Custom::CustomDevice` and issue raw
  `IOCTL_SCSI_PASS_THROUGH` (`IOControlCode(0x04, 0x401, ...)`).
- **Hard Xbox drive limits:**
  - **64 KB SCSI transfer cap:** Batch raw 2352-byte sectors to **24 sectors**
    (`56,448 B < 64 KB`).
  - `READ(10)` is rejected by the Xbox optical drive (`5/20/00`); use `READ CD`.
  - P-W 2448-byte subchannel reads stall — synthesize Q-subchannel from TOC.
  - Ignore the slot-loading "tray open" bit (`host_cd_uwp.cpp:609`).
  - Retry transient spin-up errors and hop WinRT calls off the ASTA UI thread
    (never call `.get()` on WinRT async from the STA/UI thread).

---

## 9. CRT, Timers, Dynamic Loading, and Other API Gaps

- **No external DLL loading:** All DLLs must be packaged inside the MSIX and
  loaded via `LoadPackagedLibrary` (never plain `LoadLibrary`). For MT DLLs that
  must load sibling DLLs, see `libuwp`'s `uwp_LoadLibrary`.
- **MSVC `_IOLBF` and `freopen()` traps (`Ymir` D21, `gopher64` `06-platform-layer.md:129`):**
  - On MSVC, `setvbuf(..., _IOLBF, ...)` behaves identically to `_IOFBF` (full
    buffering), swallowing crash logs! Always use **`_IONBF`**.
  - MSVC `freopen()` closes the stream on failure, triggering `_dup2` CRT
    asserts. Redirect stdout/stderr via `CreateFile2FromAppW` →
    `_open_osfhandle` → `_dup2`.
- **No `timeBeginPeriod` (`winmm.dll`):** Use QPC +
  `CreateWaitableTimerExW(..., CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, ...)` +
  short spin tail (`gopher64/src/ui/uwp/time.rs`).
- **Forbidden/absent APIs:** `SDL_SetCursor` throws `0x80070714` (`gopher64`
  D-04); no GDI, no `MapVirtualKey`, no `SDL_WarpMouse*`, no `DirectSound`, no
  `DirectInput`, no `SetWindowsHookEx`, no `CreateToolhelp32Snapshot`, no
  `GetConsoleWindow`, no `SetupAPI.h`, no `AddVectoredExceptionHandler` in
  strict UWP API partition, no `D3DKMT` PCIe adapter IDs.
- **No NTFS junctions in AppX registration:** `Add-AppxPackage` / build staging
  refuses junctions (`gopher64/scripts/uwp/common.ps1:57-63`).

---

## 10. Observability, Networking, and Packaging Traps

- **HTTP/JSON REST Probe is the preferred debugging loop:** Visual Studio Remote
  Debugger disconnects frequently and masks tile-launch/RAM bugs. Recent ports
  (`Ymir`, `gopher64` on port `8765`; `dosbox-pure-uwp 1.1.0` on `9090–9099`)
  embed a lightweight **Winsock2 HTTP/1.1 JSON probe server** (`/api/health`,
  `/api/perf`, `/api/logs`, `/api/mode`, remote control) — simpler and lower
  maintenance than `uwp-xray-depot` (TCP + Lua 5.4 REPL on `9000–9009`), though
  `uwp-xray-depot`'s Lua 5.4 REPL remains ideal for dynamic exploration
  ([probe-harness.md](probe-harness.md)).
- **WFP firewall refresh trap (`Ymir` D29):** Adding `privateNetworkClientServer`
  / `internetClientServer` to an existing package identity may not refresh
  Xbox's AppContainer firewall rules unless the **MSIX version number bumps**.
  Auto-increment `build_number.txt` on every build.
- **Loopback & Local IPC boundary (measured on retail Xbox Series X
  `26100.9691`, [baseline report](experiments/2026-12-29-series-x-baseline.md)):**
  - **Intra-process loopback WORKS without `CheckNetIsolation`:** Winsock2
    TCP/UDP on `127.0.0.1`, `::1`, and the console's own LAN IP (`~0.8–1.3 ms`),
    plus WinRT `StreamSocketListener`/`StreamSocket` (`localhost`, `127.0.0.1`,
    LAN IP) all succeed!
  - **Local Named Pipes (`\\.\pipe\LOCAL\...`) WORK (`0.31 ms` RTT!)** via
    `CreateNamedPipeW` (`kernelbase.dll`) + `CreateFile2FromAppW` — the fastest
    local IPC channel inside AppContainer.
  - **`AF_UNIX` is NOT supported** (`WSAEAFNOSUPPORT = 10047`).
  - **Cross-process connections to SystemOS services (e.g., Device Portal
    `127.0.0.1:11443` and `<lan-ip>:11443`) are silently dropped by WFP**
    (`WSAETIMEDOUT = 10060`) — even over the console's own LAN IP.
  - **Native `PackageManager` (`rescap:packageManagement`) — `UserMgr2` vs `DefaultAccount` boundary (`2026-12-31` audit, [full report](experiments/2026-12-31-package-manager-defaultaccount-audit.md)):**
    - `FindPackagesForUser("")` / `FindPackagesForUser(<DefaultAccount SID>)` succeed (`0x00000000`) and `AppListEntry::LaunchAsync()` launches apps **already registered for `XBOX\DefaultAccount`** offline with zero loopback.
    - **Critical trap:** In-app `AddPackageAsync`, `AddPackageByUriAsync`, `RequestAddPackageAsync`, and `RegisterPackageByFullNameAsync` (with or without `runFullTrust`) return `0x00000000` but register packages **only for `XBOX\UserMgr2` (`-1004`), never for `XBOX\DefaultAccount` (`-503`)**, and `ProvisionPackageForAllUsersAsync` fails `0x80070005`. `UserMgr2`-only packages do not appear in Dev Home and cannot be launched (`LaunchAsync() -> false`, Dev Home `0x80070490`, WDP `0x8D160120`), even after a console reboot; likewise, UWP `RemovePackageAsync` cannot remove `DefaultAccount` (Device Portal) packages.
    - **Proven production solution:** **LAN Companion Relay** (`xb-homebrew-vault 3.0.0` on PC/Android exposing an authenticated streaming Device Portal relay on TCP `:8766` + UDP `:8767` auto-discovery). Registers installed apps for `XBOX\DefaultAccount` cleanly and also supports cross-app User Folders (`/api/filesystem/apps/*`) for `x-files-uwp` — zero SSH, zero `CheckNetIsolation`, survives console reboots.
- **Packaging asset gate (`APPX1619`):** Exact tile/logo/splash dimensions are
  mandatory (e.g., 200% splash assets); `sm64ex-uwp`'s assetless manifest trick
  works only for quick internal spikes.
- **Certificate trust:** PC sideloading requires importing the self-signed
  `.cer` elevated into `LocalMachine\Root` and `LocalMachine\TrustedPeople`
  (else `0x800B0109`). On Xbox, install via Device Portal → Certificates (or
  `xb-homebrew-vault`).

---

## Open Questions (Next Probe Harness Experiments)

1. Does `VirtualAllocFromApp` + simultaneous 1,024 MB `file_map` allow
   `~4,950 MB + 1,024 MB = ~6 GB` simultaneously addressable in RAM at once,
   and does D3D12 `dedicated_vram_mb (512 MB)` sit inside or outside the
   5,120 MB `AppMemoryUsageLimit`?
2. Why did `VirtualProtectFromApp(RX -> RW)` succeed on an unexecuted page in
   `xbox-probe` (`26100.9691`) while failing on executed JIT pages in `gopher64`?
3. Does a bundled `GameInput.dll` (`GameInputKindMouse`) work under an
   Edge-spoofed identity, or return `E_NOTIMPL` across all Dev Mode identities?
4. How do Series S memory/view ceilings and D3D12 caps compare to the Series X
   baseline?
