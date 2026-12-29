# Spike 1 — SDL3 on Xbox (PASSED / Superseded by Shipping Ports)

**Status: PASSED (superseded by shipping ports).**

Originally scoped in September 2026 as the minimum C++/SDL3 hello-world
acceptance test for the UWP toolchain. Between September and December 2026,
every link in the chain — MSVC `v145` UWP compilation, `SDL3-uwp 3.4.16`
packaging, MSIX signing, Device Portal deployment, gamepad input, real TV
resolution, and network observability — was proven end to end on retail Xbox
Series X|S by **two full shipping emulators**:

- [**Ymir UWP**](../targets/ymir.md) (`uwp-v0.4.4.1440`) — C++20 + `SDL3-uwp 3.4.16`
  (prebuilt DLL isolating `/ZW`) + native D3D12 + XAudio2 DRC + HTTP probe `:8765`.
- [**gopher64 UWP**](../targets/gopher64.md) (`uwp-v1.2.6.925`) — C++17 host +
  Rust `staticlib` + `SDL3-uwp 3.4.16` + ImGui shell + Mesa Dozen Vulkan +
  XAudio2 DRC + HTTP probe `:8765`.

---

## Original Success Criteria — Verified Outcomes

- [x] **Toolchain builds `WindowsStore` x64 with MSVC `v145` + SDK `26100`.**
  Proven locally (VS 2026) and in GitHub Actions (`windows-2025`) across `Ymir`,
  `gopher64`, and `dosbox-pure-uwp 1.1.0`.
- [x] **`SDL3-uwp` builds and runs on retail Xbox Series X|S.** Both `Ymir` and
  `gopher64` ship `SDL3-uwp` branch `uwp-3.4.16` (`SDL3.dll` + `SDL3_ttf.dll`).
- [x] **Signed MSIX installs and launches from Xbox Dev Home tile.** Verified
  with `debugger: absent` (tile-launch kill solved — see
  [devmode-limitations.md](../devmode-limitations.md#4-tile-launch-kill-outputdebugstring-trap-and-lifecycle)).
- [x] **Gamepad input works.** Requires `SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1")`
  and `SDL_HINT_WINRT_HANDLE_BACK_BUTTON="1"` *before* `SDL_Init()` (otherwise
  `joysticks=0 gamepads=0`).
- [x] **Observability without VS Remote Debugger.** Both shipping apps run a
  built-in Winsock2 HTTP/JSON probe on port `:8765` (`/api/health`, `/api/perf`,
  `/api/logs`).

### Surprise failure caught along the way

- **`SDL3-uwp` WASAPI audio deadlocks permanently on Xbox:** Both `Ymir` (D20)
  and `gopher64` (D-08) proved `SDL_OpenAudioDeviceStream()` blocks forever in
  `ActivateAudioInterfaceAsync` / `WaitForCompletion()`. All shipping SDL3 ports
  bypass SDL3 audio and use **native synchronous XAudio2 + Dynamic Rate Control**.

---

## Status of the 4 Original Hardware Measurements

| Original Measurement | Status | Verified Result / Next Action |
| --- | --- | --- |
| **Available memory (App vs. Game Mode)** | **Answered** | `~1 GB` in App Mode vs. **`5,120 MB` (5 GB)** in Game Mode (`expandedResources` + Dev Home `App type: Game`). Verified in `gopher64` (`~1,100 / 5,120 MB` peak on *Perfect Dark*) and `scummvm-uwp`. |
| **Does `VirtualProtectFromApp` work on retail Series X?** | **Answered (with major twist!)** | **`RW -> RX` WORKS** (`jit-smoke: PASS (ret=142)`), **but `RX -> RW` FAILS on retail Xbox!** Solved permanently via **Dual-View RW/RX section mapping** (`CreateFileMappingFromApp` + two `MapViewOfFileFromApp` views). See [dynarec-jit.md](../dynarec-jit.md). |
| **Do `VirtualAlloc2FromApp` placeholders fail with `ERROR_INVALID_ADDRESS` (487)?** | **Still open** | Deferred to **Priority #1** in the [Xbox Probe Harness](../probe-harness.md). |
| **Is the "~250 ms activation watchdog" real?** | **Answered** | Superseded by `scummvm-uwp` (`58a476e`): the silent tile-launch kill was primarily **`OutputDebugString` raising `0x40010006` on a libco `malloc`'d stack** (TEB bounds mismatch → `EXCEPTION_STACK_INVALID`), compounded by late `CoreWindow::Activate()`. Calling `Activate()` immediately + gating `OutputDebugString` on `IsDebuggerPresent()` resolved it cleanly. |
