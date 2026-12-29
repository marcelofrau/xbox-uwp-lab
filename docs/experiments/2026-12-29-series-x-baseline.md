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
- **NOTE ON `rx_to_rw: true`:** Here the page was flipped `RW -> RX -> RW`
  *without* executing it first; `gopher64` observed `RX -> RW` failure on
  active executed code pages — worth a targeted executed-page follow-up test.
- `OfferVirtualMemory`, `ReclaimVirtualMemory`, and `DiscardVirtualMemory` all
  return `0` (`ERROR_SUCCESS`). `MEM_LARGE_PAGES` fails with `1314`
  (`ERROR_PRIVILEGE_NOT_HELD`).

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
