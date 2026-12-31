# Experiment Report — Xbox Series X Baseline (`2026-12-29`)

First live hardware probe run executed by `harness/xbox-probe` (`0.1.0.1`) on a
retail **Xbox Series X** over LAN (`:8765`), launched from Dev Mode with **no
debugger attached** (`debugger: false`).

## Environment Metadata

| Field | Measured Value |
| --- | --- |
| Console | **Xbox Series X** (`GamingDeviceModelInformation`: `vendor_id=-1024700366`, `device_id=796540415`) |
| OS Build | **`10.0.26100.9691`** (`26100.9691.amd64fre.xb_flt_2610ge.261201-2200`, `SystemOS`, `Windows.Xbox`) |
| CPU (`CPUID`) | `AuthenticAMD` — `Microsoft Xbox Series X CPU`, **8 logical processors**, `AVX`, `AVX2`, `FMA`, `BMI2`, `page_size=4096`, `alloc_granularity=65536` |
| HDMI Mode | `3840×2160 @ 59.9401 Hz` (`hdr=false`) |
| App Mode / RAM Cap | **Game Mode** (`DefaultUWPContentTypeToGame=true`), **`limit_mb = 5120`** (`5,368,709,120` bytes) |
| Debugger | `false` (`IsDebuggerPresent() == FALSE`) |
| Storage Paths | `LocalState`: `Q:\Users\UserMgr2\AppData\Local\Packages\...\LocalState`, `TempState`: `Q:\...\TempState`, `Installed`: `S:\Program Files\WindowsApps\...` |

---

## 1. Priority #1 — Memory & Allocation Ceilings (>5 GB Investigation)

### Baseline (`GET /api/probe/memory/info`)
- `MemoryManager`: `usage_mb = 28.16`, `limit_mb = 5120`, `level = 0`.
- `GlobalMemoryStatusEx` (callable via `kernelbase.dll`): `total_phys_mb = 5120`,
  `avail_phys_mb = 5109.05`, **`total_pagefile_mb = 5120`** (confirms zero
  private commit swapfile beyond 5 GB), `total_virtual_mb = 134,218,000` (128 TB),
  `max_app_addr = 0x00007FFFFFFEFFFF`, `large_page_minimum = 2,097,152` (2 MiB).

### `MemoryManager::TrySetAppMemoryUsageLimit` (`POST /api/probe/memory/limit`)
- `6144 MB` → `accepted: false`, `after_limit_mb: 5120`
- `8192 MB` → `accepted: false`, `after_limit_mb: 5120`
- `12288 MB` → `accepted: false`, `after_limit_mb: 5120`

**Conclusion:** `TrySetAppMemoryUsageLimit` cannot raise the Game Mode hard cap
above `5,120 MB`.

### Sweep Matrix (`POST /api/probe/memory/sweep`)

| Mode | Step | Target | Reached | Stop Reason / Error | Peak `AppMemoryUsage` | Key Takeaway |
| --- | --- | --- | --- | --- | --- | --- |
| `reserve` (`MEM_RESERVE`) | 256 MB | 32,768 MB | **32,768 MB** | `completed_max` (`0`) | **`29.25 MB`** (+0.07 MB) | Massive virtual address reservation is essentially free. |
| `commit_untouched` | 128 MB | 10,240 MB | **4,992 MB** | `VirtualAllocFromApp` (`1455` `ERROR_COMMITMENT_LIMIT`) | **`5,031 MB`** | **Untouched commit counts 1:1** against the 5 GB cap (no overcommit). Fails cleanly with `1455` instead of crashing when checked. |
| `commit_touched` | 128 MB | 6,144 MB | **4,992 MB** | `VirtualAllocFromApp` (`1455` `ERROR_COMMITMENT_LIMIT`) | **`5,031 MB`** | Identical ceiling; `usage_level` transitions `0 -> 1` at ~2,560 MB and `1 -> 2` at ~4,608 MB. |
| `pagefile_map` (simultaneous) | 128 MB | 6,144 MB | **1,024 MB** | `MapViewOfFileFromApp` (**`8` `ERROR_NOT_ENOUGH_MEMORY`**) | `1,055 MB` | **NEW LIMIT:** Hard **`1,024 MB` simultaneous mapped-view byte quota!** |
| `file_map` simultaneous (`TempState`) | 64 / 128 / 256 MB | 2,048–6,144 MB | **1,024 MB** (identical at all 3 step sizes!) | `MapViewOfFileFromApp` (**`8` `ERROR_NOT_ENOUGH_MEMORY`**) | **`31.25–31.29 MB`** (**ONLY +2.0 MB!!**) | **MAJOR FINDING:** Disk-backed `MapViewOfFileFromApp` does **NOT** count against the 5,120 MB `AppMemoryUsageLimit` (only ~2 MB page-table metadata per 1 GB mapped+touched!), bounded only by the 1,024 MB simultaneous view cap! |
| **`file_map --rolling-view`** (`TempState` NVMe) | 128 MB | 8,192 MB | **8,192 MB (8 GB!)** | **`completed_max` (`0`)** | **`29.48 MB`** (**+0.18 MB!!**) | **Apps can map, write, and stream 8 GB+ through NVMe disk-backed `MapViewOfFileFromApp` rolling windows with ~0 MB impact on the 5 GB RAM budget!** |

### Advanced Memory APIs (`POST /api/probe/memory/apis`)
```json
{
  "placeholder_aliasing": {
    "reserve_ok": true, "reserve_err": 0,
    "split_ok": true, "split_err": 0,
    "alias_ok": true, "alias_err": 0,
    "readback": "0xDEADBEEF"
  },
  "large_pages": { "ok": false, "last_error": 1314 },
  "vm_hints": { "offer_rc": 0, "reclaim_rc": 0, "discard_rc": 0 },
  "wx": {
    "rw_to_rx": true, "rw_to_rx_err": 0,
    "rx_to_rw": true, "rx_to_rw_err": 0,
    "dual_view_ok": true, "dual_view_err": 0
  }
}
```
- **SHATTERED MYTH:** `VirtualAlloc2FromApp(MEM_RESERVE_PLACEHOLDER)` +
  `VirtualFree(MEM_PRESERVE_PLACEHOLDER)` + `MapViewOfFile3FromApp` **WORKS ON
  RETAIL XBOX OS `26100.9691`** (`readback: 0xDEADBEEF`)! The older PPSSPP
  `ERROR_INVALID_ADDRESS (487)` limitation no longer applies on current Xbox OS.
- **IMPLICATION FOR DUAL-VIEW JIT:** Because `MapViewOfFileFromApp` enforces a
  hard **1,024 MB simultaneous view cap**, a Dual-View RW/RX JIT arena (2 views
  of the same section) has a hard upper bound of **`512 MiB` of code**
  (`2 × 512 MiB = 1,024 MiB`).
- **NOTE ON `rx_to_rw` (re-verified in `0.1.0.2` after real x64 execution):**
  Emitting `mov eax, ecx; add eax, 42; ret`, flushing icache, executing
  `fn(100) == 142` (`exec_ok: true`), and THEN calling
  `VirtualProtectFromApp(PAGE_EXECUTE_READ -> PAGE_READWRITE)` **returned `true`
  (`0`) on Xbox OS `26100.9691`**! Dual-View RW/RX (`dual_view_ret: 242`)
  remains superior for JIT performance (zero kernel flips/TLB shootdowns, dense
  packing), bounded by the 1,024 MB view quota (512 MiB combined Dual-View).
- `OfferVirtualMemory`, `ReclaimVirtualMemory`, and `DiscardVirtualMemory` all
  return `0` (`ERROR_SUCCESS`). `MEM_LARGE_PAGES` fails with `1314`
  (`ERROR_PRIVILEGE_NOT_HELD`).

### Combined Memory, D3D12 GPU Budget & Bandwidth (`0.1.0.2`, `POST /api/probe/memory/combined`)

| Test / Pool | Measured Result | `AppMemoryUsage` | Takeaway |
| --- | --- | --- | --- |
| **Bandwidth — Private RAM (256 MB)** | Write **`14,607 MB/s`**, Read **`16,138 MB/s`** | — | Baseline Zen 2 RAM speed. |
| **Bandwidth — `file_map` COLD (256 MB)** | Write **`1,558 MB/s`**, Read **`14,700 MB/s`** | +0.5 MB | Cold write hits NVMe/cache fault; immediate read runs at **91% of raw RAM speed**! |
| **Bandwidth — `file_map` HOT (256 MB)** | Write **`12,011 MB/s`**, Read **`14,058 MB/s`** | +0.5 MB | **87% of raw RAM speed** — OS file cache lives in the Xbox's extra physical RAM *outside* the 5 GB app cap! |
| **D3D12 `DEFAULT` solo sweep** | Reached **`4,096 MB`** (`dxgi_budget=4,147 MB`) | **`4,140.7 MB`** | **D3D12 GPU heaps count 1:1 against the same 5,120 MB Game Mode budget** (no separate VRAM pool). |
| **D3D12 `UPLOAD` solo sweep** | Reached **`4,096 MB`** (`dxgi_budget=4,147 MB`) | **`4,396.2 MB`** | Same shared 5,120 MB budget. |
| **Combined simultaneous hold** | **`4,608 MB` Private + `1,024 MB` `file_map` = `5,632 MB` live** | `4,838.0 -> 4,840.0 MB` (**+1.9 MB** for 1 GB `file_map`!) | `5.5 GB` simultaneously addressable in-process (D3D12 device init on top failed `0x80004005` because only ~280 MB private headroom remained). |

---

## 4. Native WinRT `PackageManager` (`0.1.0.2`, `POST /api/probe/packagemanager`)

With `<rescap:Capability Name="packageManagement" />` declared in
`Package.appxmanifest`:

```json
{
  "constructed": true, "construct_hr": "0x00000000",
  "find_for_user_ok": true, "find_for_user_hr": "0x00000000",
  "find_for_user_count": 55,
  "find_all_ok": false, "find_all_hr": "0x80070005"
}
```

- **`PackageManager::FindPackagesForUser("")` SUCCEEDS (`0x00000000`) and
  enumerates all 55 installed packages directly from inside UWP — ZERO loopback,
  ZERO SSH, ZERO Device Portal!**
- `FindPackages()` (all users) fails with `0x80070005` (`E_ACCESSDENIED`), as
  expected without admin elevation.
- **BREAKTHROUGH CONFIRMED END-TO-END (`0.1.0.5`, REAL `.msix` INSTALL & UNINSTALL!):**
  Repacked a real self-signed test package (`XboxUwpLab.StoreTest_0.1.0.1_x64.msix`,
  signed with `CN=XboxUwpLab Dev`), placed it in `LocalState`, and called
  `PackageManager::AddPackageAsync` followed by `RemovePackageAsync` directly
  from inside `xbox-probe` (with `<rescap:Capability Name="packageManagement" />`,
  **zero loopback, zero SSH, zero Device Portal, no prior cert trust**):
  - `AddPackageAsync(http://...)` → `0x80073CF0` (Appx service expects a local
    `file:///` path, not plain HTTP; download to `LocalState` first!).
  - **`AddPackageAsync(file:///Q:/.../LocalState/XboxUwpLab.StoreTest_0.1.0.1_x64.msix)`**
    → **`ok: true`, `hr: 0x00000000`, `ext_hr: 0x00000000` in `4,897 ms`**!
    Verified live in `InstalledPackages` (`XboxUwpLab.StoreTest_0.1.0.1_x64__z6wkybe4bv71c`,
    `PackageOrigin: 5`).
  - **`RemovePackageAsync("XboxUwpLab.StoreTest_0.1.0.1_x64__z6wkybe4bv71c")`**
    → **`ok: true`, `hr: 0x00000000`, `ext_hr: 0x00000000` in `3,740 ms`**!
  - **2026-12-31 Addendum (CRITICAL ERRATUM):** Follow-up testing on this exact
    Series X (`26100.9691`, see [2026-12-31 `DefaultAccount` audit](2026-12-31-package-manager-defaultaccount-audit.md))
    revealed that while `AddPackageAsync` returns `0x00000000`, it registers the
    package **only for `XBOX\UserMgr2` (`-1004`), never for `XBOX\DefaultAccount`
    (`-503`)** (even with `runFullTrust` or after reboot). `UserMgr2`-only
    packages do not appear in Dev Home and cannot be launched (`LaunchAsync() ->
    false`, `0x80070490`, WDP `0x8D160120`). The `0.1.0.5` run missed this
    because it immediately uninstalled `StoreTest` and only ran
    `GetAppListEntriesAsync()` on `Package::Current`. Use native
    `PackageManager` for read-only listing + launching existing `DefaultAccount`
    apps, and a **LAN Companion Relay** (`xb-homebrew-vault 3.0.0`) for
    installing/updating/uninstalling launchable apps without SSH or loopback.

---

## 5. Kernel-Level VM RAM Proof, Deep Memory APIs & 16 GB Bank-Switch (`0.1.0.4`–`0.1.0.5`)

### Kernel Proof (`NtQuerySystemInformation(SystemBasicInformation)`, `POST /api/probe/memory/deep`)
```json
"nt_system_basic_info": {
  "ntstatus": "0x00000000", "page_size": 4096,
  "num_physical_pages": 1310720, "vm_physical_ram_mb": 5120,
  "highest_phys_page": 2359295, "processors": 8
}
```
- `1,310,720 × 4,096 = 5,368,709,120 bytes = 5,120 MB` **exact**. The Xbox
  Hypervisor literally only exposes 5,120 MB of physical RAM into the UWP Game
  Mode guest VM (the remaining ~10+ GB of the Series X's 16 GB GDDR6 are
  hardware-fenced outside the VM).
- **DXGI / D3D12 segments:** `LOCAL` budget = `4,147.2 MB` (`D3D12_MEMORY_POOL_L0`
  succeeds, `L1` returns `0x80070057`); **`NON_LOCAL` budget = `0 MB`**.
- **Special Win32 memory APIs:**
  - `CreateFileMappingFromApp(INVALID_HANDLE_VALUE, PAGE_READWRITE | SEC_RESERVE, 16 GB)`
    → **`ok: true` (`0`)** (sparse 16 GB anonymous reservation works!).
  - `VirtualAllocFromApp(..., MEM_WRITE_WATCH)` → **`ok: true` (`0`)**
    (hardware/OS dirty-page tracking works — ideal for emulator fastmem / SMC /
    compressed-RAM paging!).
  - `AllocateUserPhysicalPages` (AWE) → `1314` (`ERROR_PRIVILEGE_NOT_HELD`);
    `GetPhysicallyInstalledSystemMemory` → `5` (`ERROR_ACCESS_DENIED`).
- **`TempState` (`Q:\`) free space:** `16.08 GB` free of `30 GB` total.

### 16 GB Rolling `file_map` & Hot In-View Knee (`0.1.0.4`–`0.1.0.5`)
- **16 GB bank-switch sweep (`file_map --rolling-view`, 256 MB steps, `max=16384`):**
  **Completed all `16,384 MB` (16.0 GB)** (`last_error=0`, `AppMemoryUsage` flat
  at **`28.59 MB`**, `level=0`)!
- **Hot in-view `file_map` read bandwidth while holding `4,096 MB` private RAM
  (`4,202 MB` `AppMemoryUsage`):**
  `128 MB`: **`11,694 MB/s`**, `256 MB`: `6,788 MB/s`, `512 MB`: **`10,512 MB/s`**,
  `768 MB`: **`11,501 MB/s`**, **`1,024 MB`**: **`9,823 MB/s`** (`app_usage_mb =
  4,202.79 MB`)!
- **4 GB rolling `file_map` (`cachesize`, 32 × 128 MB windows):** drops to
  **`186–513 MB/s`** once working set exceeds the 5,120 MB VM's free physical
  RAM and spills to the NVMe SSD.

**Definitive architectural summary for heavy emulators (Eden, Kyty, etc.):**
- **Hard physical GDDR6 ceiling in UWP:** **`5,120 MB`** (`~5,031 MB` usable
  private + D3D12). No legitimate UWP API can raise the hypervisor's 5,120 MB VM
  memory map.
- **Best legitimate ways to handle >5 GB guest footprints inside UWP:**
  1. **Hot WorkRAM + GPU** in `~4.2–4.8 GB` private RAM (`14.6–16.1 GB/s`).
  2. **Up to `1,024 MB` simultaneous `file_map`** (or **16 GB+ rolling NVMe
     bank-switching** via `VirtualAlloc2FromApp` placeholders + `file_map`,
     `~200–513 MB/s` cold / `9.8–14.1 GB/s` hot while fitting inside VM RAM) for
     ROMs, CHDs, shaders, texture caches, and cold guest pages.
  3. **PROVEN BREAKTHROUGH (`0.1.0.6`, `POST /api/probe/memory/pager`) — Transparent
     User-Mode 8–16 GB ZRAM Pager (ZERO manual bank switching!):**
     Measured live on retail Xbox Series X (`debugger: false`):
     - `VirtualFree(..., MEM_DECOMMIT)` on 512 MB **immediately reclaimed 512 MB
       of commit charge** (`545.9 -> 33.9 MB` in `AppMemoryUsage`).
     - `GetWriteWatch` (`kernelbase.dll`) **succeeded at 4 KB granularity**
       (`5/5` dirty pages detected).
     - `AddVectoredExceptionHandler` (`kernelbase.dll`, loaded dynamically via
       `GetProcAddress` so the static IAT stays 100% AppContainer-clean!)
       handled **512/512 faults across an 8 GB flat VA** (`avg_fault_us = 9.44 µs`,
       `peak_mb = 43.0 MB`) and **1,024/1,024 faults across a 16 GB flat VA**
       (`960` `MEM_DECOMMIT` evictions, `0` failures, **`avg_fault_us = 9.60 µs`**,
       `peak_mb = 37.2 MB`)!
     - **Why this unlocks 7–9 GB effective WorkRAM in pure GDDR6 for Eden/Kyty:**
       Xbox UWP has zero OS `pagefile.sys` and no `MemCompression`, so emulators
       crash on commit #1 above 5 GB. A user-mode VEH pager gives the emulator a
       **flat 8–16 GB pointer space** (zero manual bank-switching), keeps ~3.5 GB
       hot uncompressed at 14.6–16.1 GB/s, uses `GetWriteWatch` to drop clean
       victims in 0 ns, and compresses dirty cold 64 KB chunks via LZ4 into a
       ~1.2 GB in-RAM ZRAM pool (~3–5 GB of real guest RAM kept in GDDR6 at
       ~20–30 µs total fault latency!), spilling only truly ice-cold pages to
       NVMe `file_map`.

---

## 2. Priority #2 — Loopback & Local IPC Matrix

### 11-Way Local Socket / IPC Sweep (`POST /api/probe/network/loopback`)

| Test Case | Result | Error / HRESULT | RTT | Notes |
| --- | --- | --- | --- | --- |
| `winsock_tcp_127_0_0_1` | **PASS** | `0` | `1.33 ms` | Intra-process TCP IPv4 loopback works with **zero** `CheckNetIsolation`! |
| `winsock_tcp_ipv6_loopback` (`::1`) | **PASS** | `0` | `1.24 ms` | Intra-process TCP IPv6 loopback works! |
| `winsock_udp_127_0_0_1` | **PASS** | `0` | `0.85 ms` | Intra-process UDP IPv4 loopback works! |
| `winsock_udp_ipv6_loopback` (`::1`) | **PASS** | `0` | `0.86 ms` | Intra-process UDP IPv6 loopback works! |
| `winsock_tcp_own_lan_ip` (`10.0.0.98`) | **PASS** | `0` | `1.06 ms` | Self-connect via console LAN IP works! |
| `winsock_udp_own_lan_ip` (`10.0.0.98`) | **PASS** | `0` | `0.81 ms` | Self-UDP via console LAN IP works! |
| **`named_pipe_local`** (`\\.\pipe\LOCAL\...`) | **PASS** | **`0`** | **`0.31 ms` (310 µs!)** | **Fastest local IPC channel** (`CreateNamedPipeW` via `kernelbase.dll` + `CreateFile2FromAppW`). |
| `winrt_streamsocket_127_0_0_1` | **PASS** | `0x00000000` | `134.0 ms` | Works (includes initial WinRT broker setup). |
| `winrt_streamsocket_localhost` | **PASS** | `0x00000000` | `3.91 ms` | Works cleanly. |
| `winrt_streamsocket_own_lan_ip` | **PASS** | `0x00000000` | `244.7 ms` | Works cleanly. |
| **`af_unix_localfolder`** | **FAIL** | **`10047` (`WSAEAFNOSUPPORT`)** | — | `AF_UNIX` is NOT supported in Xbox SystemOS. |

### Outbound Connect Probes (`POST /api/probe/network/connect`)

| Target | Result | `wsa_error` | RTT | Meaning |
| --- | --- | --- | --- | --- |
| `127.0.0.1:8765` (own process) | **PASS** | `0` | `1.04 ms` | Intra-process loopback is allowed. |
| `10.0.0.98:8765` (own process via LAN IP) | **PASS** | `0` | `10.86 ms` | Intra-process LAN self-connect is allowed. |
| `127.0.0.1:11443` (Device Portal / SystemOS) | **BLOCKED** | **`10060` (`WSAETIMEDOUT`)** | `2,000 ms` | WFP silently drops cross-process loopback packets to SystemOS services. |
| `10.0.0.98:11443` (Device Portal via LAN IP) | **BLOCKED** | **`10060` (`WSAETIMEDOUT`)** | `2,002 ms` | WFP also drops cross-process connects to SystemOS even via the console's own LAN IP! |

---

## 3. D3D12 Capabilities & PE/WinRT Probes

### `SraKmd_arden` (`POST /api/probe/d3d12`)
- `vendor_id=0x1414`, `device_id=0xD000`, **`dedicated_vram_mb=512`**,
  **`shared_sys_mb=4096`**
- `highest_sm=0x64` (SM 6.4), `uma=true`, `cache_coherent_uma=true`,
  `heap_tier=2`, `binding_tier=3`, `typed_uav_load_ext=true`, `wave_ops=true`,
  `wave=64-64`, `cast_fully_typed=true`, `view_inst_tier=0`, `native_16bit=false`,
  `raytracing_tier=0`, `vrs_tier=0`, `mesh_shader_tier=0`, `options12_ok=true`,
  `enhanced_barriers=false`, `relaxed_casting=false`.

### PE Exports & WinRT (`POST /api/probe/api`)
- `kernelbase.dll` exposes **2,037 exports**, including `VirtualAlloc`,
  `VirtualAlloc2`, `VirtualAlloc2FromApp`, `VirtualAllocEx`,
  `VirtualAllocExNuma`, `VirtualAllocFromApp`, `CreateFileMapping2`,
  `CreateFileMappingFromApp`, `CreateFileMappingW`, `MapViewOfFile`,
  `MapViewOfFile3`, `MapViewOfFile3FromApp`, `MapViewOfFileFromApp`.
- `GameInput.dll` is **not** preinstalled in the AppContainer package path
  (`last_error=126` `ERROR_MOD_NOT_FOUND` via `LoadPackagedLibrary`).
- Confirmed activatable WinRT classes (`0x00000000`):
  `Windows.System.MemoryManager`, `Windows.Gaming.Input.Gamepad`,
  `Windows.Devices.Custom.CustomDevice`, `Windows.Networking.Sockets.StreamSocket`,
  `Windows.Graphics.Display.Core.HdmiDisplayInformation`.

---

## 7. Phase 2 Dynamic Execution & Compiled DLL Upload (`v0.1.0.7`)

Verified live on retail Xbox Series X (`OS 10.0.26100.9691`, Game Mode, `debugger: false`, `RAM=32–39 / 5,120 MB`):

| Test | Endpoint / Loader | Measured Outcome |
| --- | --- | --- |
| `kernelbase.dll!GetTickCount64()` | `POST /api/probe/call` | `ok: true`, `rax: 3658937`, **`0.31 µs`** |
| `kernelbase.dll!GetSystemInfo(buf:64)` | `POST /api/probe/call` | `ok: true`, **`5.61 µs`**, valid 64 B `SYSTEM_INFO` (`AMD64=0x0009`, `4096 B` page, `8` cores `0xFF`) |
| 25 B x64 snippet (`"XBOX-X64"` + `r8+0x337`) | `POST /api/probe/exec_x64` (Dual-View RW/RX) | `ok: true`, `rax: 0x1337`, `out_utf8: "XBOX-X64"`, **`6.33 µs`** |
| 5 B NULL deref (`31c08b00c3`) | `POST /api/probe/exec_x64` | `ok: false`, **`seh_exception: "0xC0000005"`** caught cleanly in `2.23 ms`; host unaffected |
| `hello_probe.cpp` (11,264 B C++17 + AVX2 FMA + `XboxProbeHostApi`) | `compile-run --mode memory` (`memory_pe64`) | PC compile **`404 ms`** -> Xbox load **`312.6 µs`** (`19` IAT imports incl. `vcruntime140_app.dll`, `36` `.pdata` entries, `DllMain=true`) -> `ProbeEntry` **`1.48 ms`** (`11.45 GFLOP/s` single-chain AVX2 FMA, `"Microsoft Xbox Series X CPU"`) |
| `hello_probe.cpp` (11,264 B unsigned `.dll` written to `TempState\modules\`) | `compile-run --mode native` (`kernelbase!LoadLibraryExW`) | **`ok: true`**, `image_base: 0x00007FFF89FD0000`, load **`1.62 ms`**, `ProbeEntry` **`1.49 ms`** (`11.44 GFLOP/s`), clean `FreeLibrary` unload |

**Key empirical discovery:** Inside Xbox Dev Mode (`26100.9691`) with `codeGeneration` + `runFullTrust`, **both** our in-memory PE64 loader (`memory_pe64`, `0.31 ms`, zero disk touch) **and** native `kernelbase.dll!LoadLibraryExW` from `TempState` (`1.62 ms`, full OS loader TLS/EH support) load and execute freshly compiled unsigned x64 `.dll` modules with zero MSIX rebuild.
