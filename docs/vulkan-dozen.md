# Vulkan on Xbox Dev Mode UWP (Mesa Dozen / `vulkan_dzn`)

In September 2026, this lab assumed Vulkan on Xbox Dev Mode was impractical
because Dolphin and PPSSPP compiled it out. By December 2026, **Vulkan 1.2 over
Direct3D 12 via Mesa Dozen (`vulkan_dzn.dll`) is proven and shipping at 60 fps
on retail Xbox Series X|S** — powering
[`gopher64`](https://github.com/marcelofrau/gopher64) (`parallel-rdp`,
`1.2.6.925`) via the Xbox-patched fork
[`marcelofrau/mesa-uwp`](https://github.com/marcelofrau/mesa-uwp) (branch
`gopher64/dzn-xbox`, HEAD `f73a118f147`), alongside community ports such as
OnyxEMU (Azahar), `gow3_xbox`, WWHD-UWP, and `rpcs3-xbox`.

---

## 1. Runtime Architecture (Direct ICD, No Khronos Loader)

```mermaid
flowchart LR
    APP["App / Renderer
    (volk, Granite, parallel-rdp)"] -->|"LoadPackagedLibrary
    vk_icdNegotiateLoaderICDInterfaceVersion(5)
    vk_icdGetInstanceProcAddr"| DZN["vulkan_dzn.dll
    Mesa Dozen 26.2.2+
    (spirv_to_dxil statically linked)"]
    DZN -->|"SPIR-V -> NIR -> DXIL"| DXIL["dxil.dll
    Microsoft-signed validator
    (tested: SDK 1.9.2602.17)"]
    DZN -->|"D3D12 API +
    CreateSwapChainForCoreWindow"| D3D12["Xbox D3D12 Driver
    (SraKmd_arden)"]

    style APP fill:#1f6feb,color:#fff
    style DZN fill:#9e6a03,color:#fff
    style D3D12 fill:#238636,color:#fff
```

### Why production ports bypass Khronos `vulkan-1.dll`

Every shipped Dozen-on-Xbox port (`gopher64`, OnyxEMU, `rpcs3-xbox`,
`gow3_xbox`) loads `vulkan_dzn.dll` **directly** instead of going through
Khronos `Vulkan-Loader` (`gopher64/docs/xbox-port/04-vulkan-dozen.md:7-28,74-110`,
`11-prior-art.md:27-33`):

- In `Vulkan-Loader`, `WINAPI_FAMILY == WINAPI_FAMILY_APP` sets
  `LOADER_WINRT_APP 1` (`Vulkan-Loader/loader/vk_loader_platform.h:71-76`),
  compiling out `windows_read_manifest_from_d3d_adapters()` and
  `windows_get_device_registry_files()` (`loader_windows.c:43-58,671-729`), so
  normal registry/adapter ICD discovery fails with
  `VK_ERROR_INCOMPATIBLE_DRIVER` (and it still attempts desktop-style
  `LoadLibraryEx("gdi32.dll", ...)` at `loader_windows.c:88`).
- Loading the ICD directly removes the loader layer completely:
  1. Set Dozen env vars (`dzn_enable_8bit_loads_stores=true`, `DZN_DEBUG=...`)
     before loading (prefer `_putenv_s` alongside `SetEnvironmentVariableW` so
     UCRT `getenv` sees them — `04-vulkan-dozen.md:67`).
  2. Call `LoadPackagedLibrary(L"vulkan_dzn.dll", 0)`
     (`gopher64/uwp/compat/dozen_loader.cpp:41-109`).
  3. Call `vk_icdNegotiateLoaderICDInterfaceVersion(&ver)` with `ver = 5` and
     require `VK_SUCCESS` and `ver >= 5`.
  4. Resolve `vk_icdGetInstanceProcAddr` and hand it to `volk` / the renderer.

### `dxil.dll` and `dxcompiler.dll`

- `vulkan_dzn.dll` links `spirv_to_dxil` **statically** and links only the App
  CRT (`vccorlib140_app.dll`, `VCRUNTIME140_APP.dll`, `api-ms-win-*`)
  (`04-vulkan-dozen.md:18,89`).
- `dxil.dll` is a **hard runtime requirement**: `dxil_validator.cpp:32-70,179-185`
  loads `DXIL.dll` next to `vulkan_dzn.dll` to validate every generated DXIL
  module. Ship a current Microsoft-signed SDK `dxil.dll` — an older bundled
  `dxil.dll` caused an unhandled validator exception on Xbox, solved by SDK
  `1.9.2602.17` (`SHA-256 DB108FFE...`)
  (`gopher64/docs/xbox-port/21-first-xbox-smoke-test.md:67-71`,
  `memory-handoff.md:72-73`).
- `dxcompiler.dll` is **optional diagnostics only** (`dxil_validator.cpp:199-225`);
  commit `c75131e7fc8` logs UTF-8 validator errors and HRESULTs even without it.

### CoreWindow WSI and thread-affinity traps

- Under `_XBOX_UWP`, `mesa-uwp/src/vulkan/wsi/wsi_common_win32.cpp:934` calls
  `factory->CreateSwapChainForCoreWindow(queue, uwp_get_window_reference(), ...)`
  with `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL` and `DXGI_SCALING_STRETCH`.
- `vkCreateWin32SurfaceKHR` accepts a dummy `HWND` (e.g., `(HWND)1`), which
  `mesa-uwp` ignores (`04-vulkan-dozen.md:119-125`). Do **not** pass
  `SDL_WINDOW_VULKAN` to `SDL_CreateWindow` (WinRT SDL has no
  `Vulkan_CreateSurface`, `04-vulkan-dozen.md:135`).
- **UI-thread trap:** `uwp_get_corewindow()` caches
  `CoreWindow::GetForCurrentThread()` forever (`src/util/uwp_util.cpp:25-31`).
  The first `vkCreateSwapchainKHR` **must** run on the UI (ASTA) thread, and
  only *after* `CoreWindow::Activate()` because `uwp_get_width()/height()` also
  cache HDMI dimensions permanently (`19-rendering-bringup-xbox.md:10-14,76-80`).
- **Never attach two swapchains to the same CoreWindow simultaneously** (e.g.,
  D3D11 shell + Dozen): `scummvm-uwp` proved this deadlocks with
  `WrongThreadException` (`19-rendering-bringup-xbox.md:48-51`). Destroy the
  frontend renderer completely before starting Vulkan, or use external-image
  composition (OnyxEMU / `gow3_xbox` strategy).

---

## 2. Measured Retail Xbox D3D12 / Dozen Capabilities

Captured directly from retail Xbox `gopher64-mesa.log` (`2026-11-24`,
`gopher64/docs/xbox-port/23-xbox-visual-distortion-plan.md:130-134`,
`handoff-archive/2026-11-12-12-06.md:337-339,388-396`):

```text
G64-DZN-CAPS: "SraKmd_arden" warp=0 fl=0xb000 sm=0x64 uma=1 ccuma=1 heap_tier=2
  typed_uav_load_ext=1 wave=64-64 native16=0 view_inst_tier=0 cast_fully_typed=1
  enhanced_barriers=0 relaxed_casting=0 unrestricted_pitch=0 ext_cmd_info=0
```

| Capability | Measured Retail Xbox Value | Practical Consequence |
| --- | --- | --- |
| Adapter / Vulkan API | `SraKmd_arden` / Vulkan `1.2.328` | AMD RDNA2 behind Xbox UWP D3D12 driver |
| Feature level | `0xb000` (`D3D_FEATURE_LEVEL_11_0`) | Standard D3D12 baseline |
| **Shader Model** | **`0x64` (SM 6.4)** | **No SM 6.5/6.6**: no `EXT_descriptor_indexing` (bindless), no `KHR_buffer_device_address`, no `subgroupSizeControl`, no native `StartVertexLocation` |
| **Wave size** | **`64–64`** | AMD wavefront 64 (vs. NVIDIA 32) |
| **`Native16BitShaderOpsSupported`** | **`0` (`native16=0`)** | 8/16-bit SSBO storage must be lowered via `lower_int16` + 32-bit atomics |
| Memory architecture | `uma=1`, `ccuma=1`, `heap_tier=2` | Despite `ccuma=1`, CPU `WRITE_BACK` uploads are **not GPU-visible** (see §3) |
| `CastingFullyTypedFormatSupported` | **`1`** | Keep `MUTABLE` images fully-typed (avoid `TYPELESS` sampling corruption) |
| `EnhancedBarriersSupported` | **`0`** | Legacy `ResourceBarrier` path only — sync2 layouts must map cleanly |
| `RelaxedFormatCastingSupported` | **`0`** | — |
| `UnrestrictedBufferTextureCopyPitch` | **`0`** | — |
| `ExtendedCommandInfoSupported` | **`0`** | Use `DXIL_SPIRV_SYSVAL_TYPE_RUNTIME_DATA` for first-vertex/base-instance |
| `ViewInstancingTier` | **`0`** | `SetViewInstanceMask` disabled (`dzn_cmd_buffer.c:3248`) |

For desktop parity testing against these exact Xbox limits, `mesa-uwp` provides
`DZN_DEBUG=no16bit,nobindless,legacycaps` (`ff24bcabd60`, `0d32c663299`) and
`DZN_G64_MAX_SHADER_MODEL=0x64` (`0d5764304ac`).

---

## 3. Critical Xbox Fixes & Optimizations in `marcelofrau/mesa-uwp`

Stock upstream Mesa Dozen fails or crawls on retail Xbox Series. Branch
`gopher64/dzn-xbox` (`34732bbc207`..`f73a118f147`) resolved every blocker:

| Issue | Commit | Root Cause & Fix | Verified Xbox Impact |
| --- | --- | --- | --- |
| **Scrambled rendering / dropped 8 & 16-bit SSBO writes** | `0dba19b733d` | `dxil_function.c:37,77` marked `dx.op.atomicBinOp` & `atomicCompareExchange` as `DXIL_ATTR_KIND_READ_NONE`. NVIDIA ignores it; **Xbox's AMD RDNA2 LLVM compiler dead-code-eliminated every atomic with an unused return value** — silently deleting every `lower_int16` 8/16-bit store! Changed to `DXIL_ATTR_KIND_NONE`. | Compute shaders stopped being DCE'd; `ssbo32_atomic`/`ssbo16` passed `0/64` mismatches; *SM64* rendered pixel-perfect at `60.0 VI/s`. Also revealed `ubershader` caused `D3D12: Removing Device` on frame 61 -> use split pipelines (`G64_UBERSHADER=0`). |
| **Black-screen `optimize_nir` infinite loop + `native16=0`** | `fe2d56c90ca`, `f476404419f`, `d6e68972f0a` | Exposed `KHR_8bit_storage`/`KHR_16bit_storage` SSBO access via `lower_int16` without native 16-bit ALU; disabled `support_16bit_alu` and gated `dxil_nir_lower_var_bit_size` (fixing infinite loop); gated PSV `max_expected_wave_lane_count` on DXIL minor `>= 6` (fixing `0x80aa0013`). | `parallel-rdp` shaders compile and validate cleanly on `sm=0x64` / `native16=0`. |
| **CPU upload invisibility + slow readbacks** | `797c123548e`, `533a26e1dd8` | On Xbox Series, CPU writes to `WRITE_BACK` heaps are invisible to the GPU. Forced `HOST_VISIBLE\|HOST_COHERENT` uploads to **`WRITE_COMBINE`** (`cache_coherent_uma = false`), dropped `HOST_COHERENT` from `HOST_CACHED` so readback buffers use **`WRITE_BACK`** (`allow_write_back = true`), and added `_mm_clflush` + `_mm_mfence` in `Flush`/`InvalidateMappedMemoryRanges` (`dzn_device.c:566-574,2665-2675,3117-3166`). | `R-02 cpu-write visibility: ok (16384 words)`; *GoldenEye 007* `rdp_sync` dropped to **`0.04 ms` avg (`0.28 ms` p95)**. |
| **Indirect dispatch 64 KiB staging overhead (D-35)** | `00b0f45aeb9` | Recorded `metadata->reads_num_workgroups` (`dxil_spirv_nir.c:975`). When false, skips the root signature / `BaseGroup` copy and executes `ExecuteIndirect` directly on the app's buffer (`dzn_cmd_buffer.c:5882-5885`). | *Cruis'n USA* indirect pool interval dropped **`1.086 ms -> 0.0271 ms`**, lifting race FPS **`52.8 -> 59.81 VI/s`**. |
| **`MUTABLE` image corruption** | `1392d2938ef` | Retail Xbox mis-samples `TYPELESS` mutable images. Skipped `TYPELESS` promotion when `CastingFullyTypedFormatSupported` is true (`dzn_image.c:236-239`). | Clean texture sampling across mutable RTV/SRV views. |
| **Sync2 legacy barrier UB & 1-layer `*_ARRAY` views** | `c0ea943b3b1` | `dzn_image_layout_to_state()` hit `UNREACHABLE()` (`__assume(0)`) on `ATTACHMENT_OPTIMAL`/`READ_ONLY_OPTIMAL` when `EnhancedBarriersSupported=0`; fixed + forced `TEXTURE*_ARRAY` dimension for 1-layer array views (`dzn_image.c:49-54,697-724`). | Eliminated legacy-barrier UB and view-dimension mismatches. |
| **Fence wait & barrier overhead + swapchain tearing** | `533a26e1dd8`, `f73a118f147` | Fast-pathed `dzn_sync_wait` with `GetCompletedValue` + TLS event reuse (`dzn_sync.c:145-177`); dropped `ALLOW_TEARING` & `VK_PRESENT_MODE_IMMEDIATE_KHR` on UWP (`wsi_common_win32.cpp:405-409,912-917`); trimmed legacy barriers under `_XBOX_UWP` (note: **breaks NVIDIA**, so desktop sets `DZN_DEBUG=fullbarriers`). | Lower CPU overhead and clean VSync presentation on Xbox. |
| **MSVC `/O2` miscompiles & diagnostics** | `1fcac79c1ce`, `e0b7050c266`, `c0b607c9d6c`, `795513ef78c`, `fd37265269e` | Fixed `bool \|=` miscompile in bindless lowering, self-alias SSBO merge, null `var` guard, real `mesa_loge` logger for `nir_to_dxil`, `MESA_LOG_FILE` on Windows, and SM 6.5 gate on `startVertexLocation`. | Reliable Release builds and persistent console diagnostics. |

### Ecosystem PSO & hardware caveats (`11-prior-art.md:45-64`)

- **PSO compile latency:** Xbox driver PSO compiles take **0.4–0.7 s** each
  (OnyxEMU `0017`). Ship a disk pipeline cache (`driver.vkcache`) and cap
  parallel precompile threads (Dolphin caps at 2).
- **Series S strictness:** Less RAM and stricter DXIL validation (OnyxEMU
  `0008`/`0016`, WWHD lowering validator target to `1.7`).
- **Device removal triggers:** Out-of-family views, integer-texture sampling,
  `DENY_SHADER_RESOURCE` on mapped buffers (OnyxEMU `0011`), and monolithic
  ubershaders after the `readnone` fix.

---

## 4. Building `vulkan_dzn.dll` for UWP

Reproduced from `gopher64/docs/xbox-port/22-dozen-storage-investigation.md:133-182`:

- **Mesa fork:** `marcelofrau/mesa-uwp`, branch `gopher64/dzn-xbox`.
- **Meson fork:** `meson-uwp` (`1.11.2`, commit `0379d79b...`, adds `--uwp` VS
  backend + `vccorlib` link swap) running in a Python venv with `Mako`, `PyYAML`,
  `packaging`, `PLY`.
- **Configure (inside x64 VS Developer environment):**

```powershell
$env:CC = 'cl'
$env:CXX = 'cl'
python <meson-uwp>\meson.py setup <build> <mesa-uwp> `
  --backend vs2026 --uwp --buildtype release `
  -Dvulkan-drivers=microsoft-experimental -Dgallium-drivers= -Dopengl=false `
  -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled `
  -Dplatforms=windows -Dllvm=disabled -Dzlib=disabled -Dzstd=disabled `
  -Dexpat=disabled -Dbuild-tests=false -Dmicrosoft-clc=disabled `
  -Dspirv-to-dxil=false -Dshader-cache=disabled -Db_vscrt=md
```

- **Place `Directory.Build.targets` at `<build>`** to inject `_XBOX_UWP`,
  disable PCH, and keep PDB symbols:

```xml
<Project>
  <ItemDefinitionGroup><ClCompile>
    <PrecompiledHeader>NotUsing</PrecompiledHeader>
    <PreprocessorDefinitions>_XBOX_UWP;_SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS;%(PreprocessorDefinitions)</PreprocessorDefinitions>
  </ClCompile></ItemDefinitionGroup>
</Project>
```

- **Compile:** build `src\microsoft\vulkan\*vulkan_dzn*.vcxproj` directly with
  `MSBuild /p:Configuration=release /p:Platform=x64` (solution target names
  contain `@` and fail by name). Package `vulkan_dzn.dll` + Microsoft-signed
  `dxil.dll` in the MSIX root.

---

## 5. Rendering Paths Comparison on Xbox UWP

| Path | Stack | Best For | Tradeoffs & Limits | Proven Xbox Apps |
| --- | --- | --- | --- | --- |
| **Native D3D12** | D3D12 + CoreWindow swapchain | Performance-critical emulators & new renderers | Fastest, full control; disable Enhanced Barriers on UWP; pre-sign DXIL at build time (no runtime `dxcompiler.dll`) | Ymir, XBSX2, Xenia Canary, Dolphin, Cemu-UWP, xemu-uwp, `UWP-ImGui-Frontend` |
| **Native D3D11 / D2D** | D3D11 / Direct2D | Software framebuffers, 2D, UI/media | Simplest, rock-solid; lower feature ceiling than D3D12 | `dosbox-pure-uwp`, `scummvm-uwp`, PPSSPP, Flycast, RetroArch D3D11 |
| **Vulkan via Mesa Dozen** | App -> `vulkan_dzn.dll` -> `dxil.dll` -> D3D12 | Vulkan-only renderers (`parallel-rdp`, etc.) | Vulkan 1.2; SM 6.4 / `native16=0`; 0.4–0.7 s PSO compiles; requires Xbox-patched `mesa-uwp` (`gopher64/dzn-xbox`) | **`gopher64`** (60 VI/s), OnyxEMU (60 fps), `gow3_xbox`, WWHD-UWP, `rpcs3-xbox` |
| **OpenGL via Mesa Gallium D3D12** | `opengl32.dll` + `libgallium_wgl.dll` -> D3D12 | Desktop OpenGL 4.6 ports | Prebuilt in `uwp-dep`; requires `dxil.dll`; cannot share CoreWindow with D3D11 simultaneously | `uwp_gl_sample`, `scummvm-uwp` (GL plan), Azahar-UWP, GZDoom, `raylib-uwp` |
| **ANGLE (GLES -> D3D)** | `libEGL.dll` + `libGLESv2.dll` -> D3D | GLES / SDL2 indie engines | Lightweight for GLES; not desktop GL or Vulkan | RetroArch ANGLE, `love-xbox-uwp`, OpenMW |
| **Ashes (Vulkan -> D3D11)** | `vulkan-1.dll` -> `ashesXBoxRenderer.dll` -> D3D11 | Minimal Vulkan 1.0 starter tests | **Not viable for modern Vulkan**: SM 5.0 via SPIRV-Cross, no timeline semaphores, no `shaderInt16`, D3D11 only (`gopher64/docs/xbox-port/03-decisions.md` D-07) | `ashes-vk-uwp` (harness only) |
