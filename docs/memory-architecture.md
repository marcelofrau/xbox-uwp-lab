# Xbox Series X|S Dev Mode Memory Architecture & Transparent ZRAM Paging

Deep-dive systems reference for Xbox Series X|S Developer Mode (UWP) memory
limits, hypervisor partitioning, undocumented quotas, and legitimate user-mode
paging architectures for memory-heavy emulators (such as Switch / PS4 / PS3).

Every number in this document was **measured directly on a retail Xbox Series X**
(`OS 10.0.26100.9691`, Game Mode, `debugger: false`) on 2026-12-29 via
[`harness/xbox-probe`](../harness/xbox-probe) (`0.1.0.1`–`0.1.0.6`). Full raw
experiment logs live in
[experiments/2026-12-29-series-x-baseline.md](experiments/2026-12-29-series-x-baseline.md).

---

## 1. Why UWP Only Sees 5 GB of the Series X's 16 GB GDDR6

The Xbox Series X contains **16 GB of physical GDDR6**, but Xbox OS runs on a
hardware-enforced Hyper-V hypervisor (AMD SEV/SME) that splits physical RAM into
isolated partitions:

```mermaid
flowchart TB
    HW["Xbox Series X Physical Hardware
    16,384 MB (16 GB) Unified GDDR6 + Internal NVMe SSD"] --> HV["Xbox Hypervisor (Hardware-Enforced Partitions)"]

    HV --> SYS["SystemOS Partition
    Measured via Device Portal /api/resourcemanager/systemperf:
    CommitLimit = 811,008 pages = 3,168 MB (~3.1 GB)
    Hosts Dev Home, Device Portal :11443, SSH :22, Dashboard"]

    HV --> UWP["UWP Game Mode VM (Expanded Resources)
    Kernel proof via ntdll!NtQuerySystemInformation(SystemBasicInformation):
    NumberOfPhysicalPages = 1,310,720 x 4 KB = 5,120 MB EXACT
    Zero OS pagefile.sys (total_pagefile_mb == 5,120 MB)
    D3D12 LOCAL budget = 4,147.2 MB (shared inside same 5,120 MB!)"]

    HV --> ERA["GDK / Exclusive Title Partition (EraOS)
    Remaining ~7.7+ GB hardware-fenced outside UWP VM
    Inaccessible from UWP Dev Mode APIs"]

    UWP --> NVME["TempState / LocalState (Q:\ on Internal NVMe SSD)
    Measured: 16.08 GB free / 30 GB total
    Disk-backed file_map bypasses AppMemoryUsageLimit (+2 MB/GB)
    Up to 1,024 MB simultaneous mapped views; 16 GB+ rolling views"]

    style HW fill:#1f6feb,color:#fff
    style UWP fill:#238636,color:#fff
    style ERA fill:#da3633,color:#fff
    style NVME fill:#9e6a03,color:#fff
```

### Kernel-level proof (`ntdll.dll!NtQuerySystemInformation`)

Querying `SystemBasicInformation` (`class 0`) directly from `ntdll.dll` inside
the UWP Game Mode process returned:

```json
{
  "ntstatus": "0x00000000",
  "page_size": 4096,
  "num_physical_pages": 1310720,
  "vm_physical_ram_mb": 5120,
  "highest_phys_page": 2359295,
  "processors": 8
}
```

`1,310,720 × 4,096 bytes = 5,368,709,120 bytes = 5,120.00 MB` exact.

**Critical takeaway:** The 5 GB UWP ceiling is **not** a soft Windows job-object
quota that can be raised with an API call — the guest Windows kernel inside the
UWP VM literally only receives 5,120 MB of physical pages from the hypervisor,
with **zero OS `pagefile.sys`** (`GlobalMemoryStatusEx`:
`total_phys_mb = total_pagefile_mb = 5120`) and **no Windows `MemCompression`**.

---

## 2. Complete Measured Limits & API Behavior Matrix

| Mechanism / API | Measured Result on Series X (`26100.9691`) | Error / Notes |
| --- | --- | --- |
| `MemoryManager::TrySetAppMemoryUsageLimit` (`6 / 8 / 12 GB`) | **Rejected** (`accepted: false`) | Hard-clamped at `5,120 MB` |
| `VirtualAllocFromApp(MEM_RESERVE)` | **32,768 MB+ (32 GB+)** | Costs only `+0.07 MB` RAM (`max_app_addr = 0x7FFFFFFEFFFF`) |
| `VirtualAllocFromApp(MEM_COMMIT)` untouched | **`4,992 MB` reached** (`5,031 MB` peak) | Stops cleanly with `1455` (`ERROR_COMMITMENT_LIMIT`); **zero overcommit!** |
| `VirtualAllocFromApp(MEM_COMMIT)` touched | **`4,992 MB` reached** (`5,031 MB` peak) | `usage_level`: `0->1` at ~2.5 GB, `1->2` at ~4.6 GB |
| `VirtualFree(..., MEM_DECOMMIT)` (512 MB) | **Reclaims commit immediately** | `AppMemoryUsage` dropped `545.9 -> 33.9 MB` on the spot |
| **`MapViewOfFileFromApp` simultaneous views** | **Hard `1,024 MB` byte quota** | Verified identically at 64, 128, and 256 MB steps (`8` `ERROR_NOT_ENOUGH_MEMORY`). **Caps Dual-View RW/RX JIT arenas at `512 MiB` combined!** |
| `CreateFileMappingFromApp(INVALID_HANDLE_VALUE, SEC_RESERVE, 16 GB)` | **WORKS (`0`)** | Sparse 16 GB anonymous reservation succeeds with 0 commit |
| `CreateFileMappingFromApp(hFile)` + `MapViewOfFileFromApp` (simultaneous) | **`1,024 MB` mapped, `+1.9–2.0 MB` app usage** | **Does NOT count against 5,120 MB `AppMemoryUsageLimit`!** |
| `file_map` rolling 256 MB views (`TempState` NVMe) | **16,384 MB (16 GB) completed** | `AppMemoryUsage` flat at `28.59 MB` (`level=0`, `16.08 GB` free on `Q:\`) |
| **`VirtualAlloc2FromApp(MEM_RESERVE_PLACEHOLDER)` + `MapViewOfFile3FromApp`** | **WORKS (`0`, `readback=0xDEADBEEF`)** | Shatters historic PPSSPP `ERROR_INVALID_ADDRESS (487)` limit! |
| **`VirtualAllocFromApp(..., MEM_WRITE_WATCH)` + `GetWriteWatch`** | **WORKS (`0`, 4 KB granularity)** | Detected `5/5` dirty pages cleanly |
| `OfferVirtualMemory` / `ReclaimVirtualMemory` / `DiscardVirtualMemory` | **ALL WORK (`0`)** | Supported in UWP VM |
| `AddVectoredExceptionHandler` (`kernelbase.dll` via `GetProcAddress`) | **WORKS (`debugger: false`)** | `9.44–9.60 µs` per fault+decommit+commit across 8–16 GB flat VA |
| D3D12 `DEFAULT` & `UPLOAD` heaps (`SraKmd_arden`) | **`4,096 MB` reached** (`dxgi_budget = 4,147.2 MB`) | **Shares the same 5,120 MB Game Mode budget** (`NON_LOCAL = 0 MB`, `L1` heap `0x80070057`) |
| `MEM_LARGE_PAGES` / `AllocateUserPhysicalPages` (AWE) | **Blocked** | `1314` (`ERROR_PRIVILEGE_NOT_HELD`) |
| `GetPhysicallyInstalledSystemMemory` | **Blocked** | `5` (`ERROR_ACCESS_DENIED`) |
| VM census (`K32GetPerformanceInfo` + `SystemProcessInformation`) | **App is alone in the VM** (`processes: 2` = idle + app) | Kernel `~157 MB`; commit limit = physical = `5,120 MB` ([memx](experiments/2026-12-29-memx-exploration.md)) |
| Pagefile `SEC_COMMIT` section at private ceiling | **Fails** (`1455`) | Shares the same commit pool |
| **Dirty file-backed views at private ceiling** | **`3,072 MB` written, `714 MB/s`, readback OK** | Only backing that grows past 5 GB ([memx §2](experiments/2026-12-29-memx-exploration.md)) |
| `SEC_RESERVE` views simultaneous | **`8,192 MB` mapped (test cap), no failure** | 1,024 MB quota applies **only to file-backed views** (`SEC_COMMIT` also ≥ 8 GB) ([bench §4](experiments/2026-12-29-bench-stress-codec-zram.md)) |
| D3D12 `DEFAULT` 2 GB + CPU commit | **CPU stops at `3,008 MB`** | GPU and CPU share one commit pool |
| **End-to-end VEH + LZ4 + NVMe pager** | **12,288 MB guest data in ~3.9 GB app RAM, 0 bad chunks / 0 lost updates (4 threads)** | v2: pool fault 33 µs, cold 342 µs when evictors keep up ([bench §6](experiments/2026-12-29-bench-stress-codec-zram.md)) |
| Pagefile-backed committed sections (all together) | **~1 GB total**, then `8` / `1455` | Separate from the 5 GB private budget |
| `VirtualProtectFromApp` RO→RW on a `PAGE_READONLY` view | **Refused** | Remap RW with placeholders instead |
| CPU capacity available to the app | **~6 of 8 cores** | 8 threads scale only to 6.12× |
| 64 KB alias slots (dedup) | **`4,096 MB` VA over `64 MB`**, `1.8 µs` map, `8.8 µs` remap | `+72 MB` overhead ([memx §4](experiments/2026-12-29-memx-exploration.md)) |

---

## 3. Measured Bandwidth Hierarchy (GDDR6 vs. Cached `file_map` vs. NVMe)

| Tier | Workload | Write Speed | Read Speed | `AppMemoryUsage` Cost |
| --- | --- | --- | --- | --- |
| **Tier 1 — Private RAM** | `256 MB` `VirtualAllocFromApp` | **`14,607 MB/s`** | **`16,138 MB/s`** | 1:1 (out of 5,120 MB) |
| **Tier 2a — Hot `file_map` (solo)** | `256 MB` mapped in `TempState` | **`12,011 MB/s`** | **`14,058–14,700 MB/s`** | `~0.5 MB` (87–91% of RAM!) |
| **Tier 2b — Hot `file_map` (+4 GB private RAM held!)** | `128–1,024 MB` mapped (`4,202 MB` app usage) | — | **`9,823–11,694 MB/s`** | `+1.9 MB` for 1 GB! |
| **Tier 3 — Cold Rolling `file_map` (NVMe Spillover)** | `4,096 MB` across 32 × 128 MB windows | `283–375 MB/s` | **`186–513 MB/s`** | `~0.2 MB` (NVMe SSD speed) |

**Why Tier 2 drops to Tier 3 above ~1 GB:** While total resident data (Private RAM
+ `file_map` OS cache) fits inside the VM's 5,120 MB physical RAM, `file_map`
stays resident in GDDR6 at **10–14.7 GB/s** without tripping `AppMemoryUsageLimit`.
Once the working set exceeds the VM's free physical RAM (e.g., 4 GB rolling),
the Windows Cache Manager evicts older pages to the NVMe SSD (`186–513 MB/s`).

---

## 4. How Heavy Emulators (Eden / Kyty) Can Exceed 5 GB Without Manual Bank-Switching

### Why heavy emulators crash today on Xbox UWP
On desktop Windows with 5 GB of RAM, committing 7–8 GB of guest RAM still works
because Windows compresses cold pages (`MemCompression`) and pages overflow to
`pagefile.sys`. On Xbox UWP, `total_pagefile_mb == 5120` — so the **first**
`VirtualAlloc` byte above ~5.0 GB fails with `ERROR_COMMITMENT_LIMIT (1455)`,
even if half of the guest's 8 GB RAM is zeros, unused heaps, or 3–4× compressible
game data.

### Proven Solution: Transparent User-Mode VEH + ZRAM Pager (Zero Bank-Switching!)

Every single primitive required to build an in-process **Windows `MemCompression`
/ Linux ZRAM equivalent** was proven live on retail Xbox Series X (`0.1.0.6`,
`debugger: false`):

```mermaid
sequenceDiagram
    participant EMU as Emulator CPU / JIT / Fastmem<br/>(sees flat 8–16 GB pointer space!)
    participant VEH as User-Mode VEH Handler<br/>(kernelbase!AddVectoredExceptionHandler)
    participant RAM as Hot GDDR6 Window<br/>(~3.2–3.5 GB, 15 GB/s, MEM_WRITE_WATCH)
    participant ZRAM as In-RAM LZ4 ZRAM Pool<br/>(~1.0–1.2 GB -> holds ~3.5–4.5 GB guest!)
    participant SSD as Cold NVMe Overflow<br/>(file_map on Q:\TempState, up to 16 GB)

    EMU->>RAM: Read/write flat guest address (0x... + 7.2 GB)
    Note over EMU,RAM: Hit in Hot Window -> 0 ns overhead, 15 GB/s!
    EMU->>VEH: Miss on decommitted 64 KB chunk -> 0xC0000005 (~9.5 us)
    VEH->>RAM: Check LRU victim via GetWriteWatch (4 KB granularity)
    alt Victim was NEVER written (clean/zero)
        VEH->>RAM: VirtualFree(victim, 64 KB, MEM_DECOMMIT) — 0 ns, no compress!
    else Victim is dirty
        VEH->>ZRAM: LZ4 compress 64 KB (~10-12 us on Zen 2 AVX2) -> store in ZRAM
        Note over ZRAM,SSD: If ZRAM full -> spill oldest block to NVMe file_map
        VEH->>RAM: VirtualFree(victim, 64 KB, MEM_DECOMMIT) (reclaims commit immediately!)
    end
    VEH->>RAM: VirtualAllocFromApp(fault_chunk, 64 KB, MEM_COMMIT, PAGE_READWRITE)
    opt Faulting chunk exists in ZRAM or SSD
        ZRAM->>RAM: LZ4 decompress 64 KB (~10 us)
    end
    VEH-->>EMU: Return EXCEPTION_CONTINUE_EXECUTION (~22-30 us total!)
```

### Measured Retail Xbox Proof (`0.1.0.6`)

- **8 GB flat VA** (`4 MB` resident window, 512 faults, 448 `MEM_DECOMMIT`s):
  **`512/512` passed, `9.44 µs/fault`, `peak_mb = 43.0 MB`**.
- **16 GB flat VA** (`4 MB` resident window, 1,024 faults, 960 `MEM_DECOMMIT`s):
  **`1,024/1,024` passed, `9.60 µs/fault`, `peak_mb = 37.2 MB`**.
- **Combined latency budget with LZ4 on Zen 2 AVX2:** `9.6 µs` (VEH + decommit +
  commit) + `~12 µs` (64 KB LZ4 decompress at ~5 GB/s) ≈ **`22–30 µs` total**
  (`0.025 ms`, less than 0.2% of a 16.6 ms 60 fps frame!).
- **Effective WorkRAM capacity in pure GDDR6:**
  `~3.3 GB` hot uncompressed + `~1.2 GB` LZ4 ZRAM (holding `~3.6–4.8 GB` at
  3×–4× ratio) = **`~7–8 GB` of effective WorkRAM staying 100% in GDDR6**, backed
  by up to **16 GB** of NVMe `file_map` safety overflow so `ERROR_COMMITMENT_LIMIT`
  never crashes the emulator.

---

## 5. Critical Engineering Caveats & Implementation Rules

If you integrate the Transparent VEH + ZRAM Pager into an emulator:

1. **Load `AddVectoredExceptionHandler` & `GetWriteWatch` dynamically via
   `GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), ...)`** — both are
   missing from the strict UWP static `.lib` partition, so dynamic resolution
   keeps `dumpbin /imports` 100% AppContainer-clean while working at runtime on
   retail Xbox (`0.1.0.6` verified).
2. **Never allocate from the C/C++ heap inside the VEH handler:** pre-allocate
   the ZRAM slab pool, page metadata tables, and LRU ring upfront, and use a
   lightweight spinlock / `SRWLOCK` — calling `malloc` inside a VEH can deadlock
   if the faulting thread already held the heap lock!
3. **Never put the VEH stack or page-table metadata inside the paged arena**,
   and keep `<StackReserveSize>8388608</StackReserveSize>` (8 MiB).
4. **GPU-mapped / DMA buffers must stay pinned:** D3D12 / Mesa Dozen cannot take
   a user-mode CPU VEH fault on a GPU read/write. Pin active GPU upload/VRAM
   buffers in the non-paged hot region, and use the VEH ZRAM pager for guest CPU
   WorkRAM / large heap allocations.
5. **Choose 64 KB chunks (not 4 KB):** Windows `VirtualAllocFromApp` reservation
   granularity is 64 KB, and 64 KB chunks give 16× fewer VEH faults and far
   better LZ4 compression ratios than 4 KB pages.
6. **Hardware memory mirroring works too:** Now that
   `VirtualAlloc2FromApp(MEM_RESERVE_PLACEHOLDER)` + `MapViewOfFile3FromApp` is
   proven working on Xbox OS `26100.9691`, emulators that need aliased guest
   memory mirrors can combine placeholders with the 1,024 MB view budget.
