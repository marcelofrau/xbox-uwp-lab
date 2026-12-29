# Dynamic Recompilation (Dynarec / JIT) on Xbox Dev Mode UWP

Field-tested engineering guide to building and shipping native x86-64 JIT
compilers inside an Xbox Series X|S Developer Mode UWP AppContainer.

Everything in this document is proven on retail Xbox Series hardware through
[`gopher64`](https://github.com/marcelofrau/gopher64) (`1.2.6.925`, custom
~12,154-LoC Rust VR4300 + RSP dynarec) and
[`dosbox-pure-uwp`](https://github.com/marcelofrau/dosbox-pure-uwp)
(`v1.1.0.265`, x86 dynarec enabled).

---

## 1. The W^X Reality on Retail Xbox Hardware

### Required capability and API surface

Dynamic code generation requires declaring the restricted capability in
`Package.appxmanifest` (`gopher64/uwp/Package.appxmanifest.in:37`):

```xml
<rescap:Capability Name="codeGeneration" />
```

The permitted Win32 memory APIs all forward through `windowsapp.lib`
(`api-ms-win-core-memory-l1-1-3.dll` and
`api-ms-win-core-processthreads-l1-1-1.dll`), passing AppContainer import audits
without pulling desktop DLLs (`gopher64/docs/xbox-port/26-dynarec-plan.md:37-40,56`):

- `VirtualAllocFromApp`
- `VirtualProtectFromApp`
- `CreateFileMappingFromApp`
- `MapViewOfFileFromApp`
- `FlushInstructionCache`

Plain `VirtualAlloc` / `VirtualProtect` with `PAGE_EXECUTE_READWRITE` fails in
AppContainer (`dosbox-pure-uwp/docs/DYNAREC_UWP.md:10-13`).
`VirtualProtectFromApp` also rejects `PAGE_EXECUTE_READWRITE` and
`PAGE_EXECUTE_WRITECOPY` (`gopher64/docs/xbox-port/26-dynarec-plan.md:38`).

### The critical Xbox discovery: `RW -> RX` works, `RX -> RW` fails

Desktop Windows 11 UWP and retail Xbox Series X|S **diverge** on page protection
flips:

| Operation | Desktop Win11 UWP | Retail Xbox Series X|S | Evidence |
| --- | --- | --- | --- |
| `VirtualAllocFromApp(PAGE_READWRITE)` | Works | Works | `gopher64/uwp/host/main.cpp:176-214` |
| `VirtualProtectFromApp(RW -> RX)` | Works | **Works** (`jit-smoke: PASS (ret=142)`) | `gopher64/docs/xbox-port/26-dynarec-checklist.md:22,31-32` |
| `VirtualProtectFromApp(RX -> RW)` | Works | **FAILS on retail Xbox** | `gopher64/docs/xbox-port/03-decisions.md:363`, `handoff-archive/2026-12-07-14.md:308` |
| Dual-view RW + RX `MapViewOfFileFromApp` | Works | **Works** (`jit-dualview: PASS (ret=242)`, `RX_TO_RW_STATE=3`) | `gopher64/src/ui/uwp/dynarec/arena.rs:133-185`, `memory-handoff.md:57` |

Because retail Xbox **rejects `RX -> RW`**, the classic single-view "flip the
frontier page writable, emit a block, flip back executable" design is broken on
console: once a 4 KiB page is marked `PAGE_EXECUTE_READ`, you can never append
another block to it or patch a jump target in place. Doing one block per 4 KiB
page wastes massive address space and trashes the L1 instruction cache.

---

## 2. The Winning Pattern: Dual-View RW/RX Section Mapping

Adopted from `dosbox-pure-uwp` (`a2fdf8d`) and production-hardened in
`gopher64/src/ui/uwp/dynarec/arena.rs:1-256`:

```mermaid
flowchart LR
    SEC["Pagefile-backed section
    CreateFileMappingFromApp(INVALID_HANDLE_VALUE,
    PAGE_EXECUTE_READWRITE | SEC_COMMIT)"]
    SEC --> RW["RW View (writable only)
    MapViewOfFileFromApp(FILE_MAP_ALL_ACCESS = 0x000F001F)
    Note: omits SECTION_MAP_EXECUTE_EXPLICIT (0x0020)"]
    SEC --> RX["RX View (executable + readable)
    MapViewOfFileFromApp(FILE_MAP_EXECUTE | FILE_MAP_READ = 0x0024)"]

    JIT["JIT Emitter / Linker"] -->|"1. write x64 bytes or
    patch E9 rel32"| RW
    JIT -->|"2. SeqCst fence +
    FlushInstructionCache(rx_ptr, len)"| RX
    CPU["CPU Execution"] -->|"3. jump to rx_base + offset"| RX

    style SEC fill:#1f6feb,color:#fff
    style RW fill:#9e6a03,color:#fff
    style RX fill:#238636,color:#fff
```

### Exact sequence (`gopher64/src/ui/uwp/dynarec/arena.rs:133-185`, `uwp/host/main.cpp:216-225`)

1. **Create a single anonymous pagefile-backed section:**
   ```c
   HANDLE mapping = CreateFileMappingFromApp(
       INVALID_HANDLE_VALUE, nullptr,
       PAGE_EXECUTE_READWRITE | SEC_COMMIT, capacity, nullptr);
   ```
2. **Map two non-overlapping views onto the same physical pages:**
   - **Writable view (`rw_base`):** `MapViewOfFileFromApp(mapping, FILE_MAP_ALL_ACCESS, 0, capacity)`.
     `FILE_MAP_ALL_ACCESS` (`0x000F_001F`) omits `SECTION_MAP_EXECUTE_EXPLICIT`
     (`0x0020`), so the view is strictly RW and satisfies W^X.
   - **Executable view (`rx_base`):** `MapViewOfFileFromApp(mapping, FILE_MAP_EXECUTE | FILE_MAP_READ, 0, capacity)` (`0x0024`).
3. **Publish a compiled block:**
   - Copy generated x86-64 bytes to `rw_base + offset` (16-byte aligned).
   - Issue a full memory fence (`atomic::fence(SeqCst)`).
   - Call `FlushInstructionCache(GetCurrentProcess(), rx_base + offset, len)`.
   - Hand out `rx_base + offset` as the callable function pointer.
4. **In-place direct block linking (`patch_rel32`, `arena.rs:306-326`):**
   - Patch a 4-byte `E9 <rel32>` jump displacement directly through
     `rw_base + patch_offset`, then call `FlushInstructionCache` on the 4-byte
     `rx_base + patch_offset` span.

### Why this dominates single-view W^X

- **Zero `VirtualProtectFromApp` calls** after startup — zero kernel
  transitions and zero TLB shootdowns during gameplay.
- **Dense 16-byte block packing** — maximizes L1I density instead of burning one
  4 KiB page per block.
- **Live direct block linking** works seamlessly even when `RX -> RW` is
  forbidden by the console OS.
- **Clean fallback** (`arena.rs:429-513`): if `CreateFileMappingFromApp` ever
  fails on a future OS revision, `CodeArena` automatically falls back to lazy
  64 KiB `VirtualAllocFromApp` chunks with **L1I cache-line coloring**
  (`(color_idx & 31) * 64` across 32 sets in the lower half-page when
  `rx_to_rw_ok == false`).

---

## 3. Arena Sizing, Epochs, and Memory Pressure

Real-world N64 workloads revealed that small arenas silently cause frame-time
spikes via mid-gameplay arena flushes (`gopher64/docs/xbox-port/26-dynarec-checklist.md:184,196-204`):

| Stage | Arena Size / Entry Cap | Observed Behavior on Retail Xbox |
| --- | --- | --- |
| Initial bring-up | 32 MiB | Wrapped mid-race on *Cruis'n USA* at frame 4354 |
| D-29 | 128 MiB / 65,536 blocks | *GoldenEye 007* reached `130,923 KiB` / `72,310` entries and *Perfect Dark* reached `126,985 KiB` / `76,020` entries, causing mid-gameplay flushes and `37.81 ms` stalls |
| **Final (D-37/D-38)** | **256 MiB VR4300** (128 MiB fallback) / **98,304 entries** + **32 MiB RSP** | **0 flushes** across extended gameplay; *Perfect Dark* peaked at `174 MiB` arena / `~1,100 MB` total process RAM (out of `5,120 MB` Game Mode budget) (`arena.rs:14,415-416`, `jit.rs:242`, `rsp_jit.rs:22`, `checklist.md:221`) |

> [!IMPORTANT]
> **Hard Dual-View Ceiling Discovered (`2026-12-29`, [Series X baseline](experiments/2026-12-29-series-x-baseline.md)):**
> Xbox Series X SystemOS (`10.0.26100.9691`) enforces a strict **`1,024 MB`
> simultaneous mapped-view quota** on `MapViewOfFileFromApp`
> (`ERROR_NOT_ENOUGH_MEMORY = 8`). Because a Dual-View RW/RX arena maps **two**
> simultaneous views of the same section, the theoretical upper bound across all
> Dual-View arenas combined is **`512 MiB` of code** (`2 × 512 MiB = 1,024 MiB`,
> minus any other active `MapViewOfFileFromApp` views). `gopher64`'s
> `256 MiB + 32 MiB = 288 MiB` (`576 MiB` of views) sits comfortably inside this
> ceiling.

### The arena-wrap dangling-pointer trap

On *Cruis'n USA* frame 4354, a `0xC0000005` crash occurred because
`lookup_or_compile` cached a pointer to an existing block *before* calling
`compile_raw`, which triggered an arena wrap/reset and invalidated the cached
pointer (`gopher64/src/ui/uwp/dynarec/jit.rs:716-720`,
`handoff-archive/2026-12-07-14.md:308`).

**Rule:** maintain a monotonically incrementing `arena.epoch` counter. Any
cached block pointer or edge-link target captured before an allocation must be
validated against `self.epoch` after compilation returns.

---

## 4. Emitter, ABI, and Emulator Integration Lessons

### Custom lightweight emitter vs. heavy JIT libraries

`gopher64` deliberately avoided `sljit`, Cranelift, and `iced-x86`, writing a
zero-dependency ~2,940-LoC pure-Rust x86-64 byte emitter
(`src/ui/uwp/dynarec/emit_x64.rs`) (`26-dynarec-plan.md:83-90`):

- Sub-microsecond per-block compilation (no IR allocation or register-allocator
  stalls on the 60 Hz frame thread).
- Zero `Cargo.lock` or third-party UWP compatibility risk.
- **Zero upstream struct churn:** uses `std::mem::offset_of!`
  (`emit_x64.rs:14-21,339-350`) to address fields inside upstream `Device`
  without adding `#[repr(C)]` or perturbing serialized savestates.

### Win64 ABI and `panic = "abort"`

- Save callee-saved registers (`r12–r15`, `rbx`) and reserve the mandatory
  32-byte Win64 shadow space (`sub rsp, 32`) with 16-byte stack alignment before
  any `extern "C"` helper call (`emit_x64.rs:598-615`).
- Pin hot pointers in non-volatile registers: `r12 = *mut Device`,
  `r15 = *mut JitRunCtx` (holding `end_block_pc`, `blocks_run`, I-cache line
  signatures, `jr_cache`, and `event_tick`) (`jit.rs:201-210`).
- Because UWP Rust builds use `-Z build-std=std,panic_abort`
  (`panic = "abort"`), **dynamic `.pdata` unwind table registration
  (`RtlAddFunctionTable`) is not needed** across JIT trampolines
  (`26-dynarec-plan.md:58`).

### Memory, caches, Soft-TLB, and self-modifying code (SMC)

1. **Respect the emulated data cache:** Never bypass an emulator's software
   `dcache` directly to guest RAM. `gopher64` inlines the 512-line direct-mapped
   write-back `dcache` tag-hit check (`DC_VALID_OFF`, `DC_DIRTY_OFF`,
   `DC_TAG_OFF`, `DC_WORDS_OFF`) so `CACHE` writebacks and DMA coherency remain
   exact (`26-dynarec-plan.md:72`).
2. **Flat Soft-TLB mirror (`tlb_flat.rs:1-126`, D-30):** Maintain two flat
   1M-entry `u32` lookup tables (`read` and `write`, storing
   `(phys_page & 0x1FFF_F000) | 1` for cached mapped pages, `0` otherwise)
   outside serialized state. Sync on `tlb_map`/`tlb_unmap` and rebuild lazily
   after savestate load.
3. **Virtual indirect-jump cache (`jr_cache`, `jit.rs:189-209,476-486`, D-38):**
   A KSEG0-only `jr_cache` kicks TLB-mapped games (*GoldenEye*, *Perfect Dark*)
   out of native code on every return. Indexing by virtual address (1,024
   entries; 4,096 showed no gain) works **only if mapped keys are invalidated on
   every TLB write**, because block line guards check physical tags.
4. **Multi-line blocks + SMC strike limit (`jit.rs:290-358,677-726`):** Keep
   both `single_handler` and `multi_handler` (1–4 I-cache lines, up to 32
   insns); if a spanned line is evicted, fall back to `single_handler` without
   recompiling. Track `smc_strikes` per block and permanently demote blocks at
   `>= 8` strikes to the interpreter instead of thrashing codegen.
5. **Co-processor / RSP JIT + spin-loop detection (`rsp_jit.rs`, D-29/D-40/D-43):**
   JITting only the main CPU left RSP taking `9.37 ms/frame` on *Cruis'n USA*;
   an x86-64 RSP block JIT (SSE2/SSSE3/SSE4.1 VU ops, `IMEM_WRITE_EPOCH`
   guarded) halved it to `4.64 ms`. For *Perfect Dark*'s ~39,000 RSP
   `SP_SEMAPHORE` polling bursts per field, computing spin loops directly
   (`semaphore_poll` / `spin_poll`) serviced ~90% of bursts without entering
   native code.

---

## 5. Performance Pitfalls & Differential Verification

### Bugs and anti-patterns caught on real workloads

| Pitfall | Symptom | Lesson |
| --- | --- | --- |
| Per-lookup heap allocation (D-27) | *Cruis'n USA* dropped from `34–37` to **`24.8 VI/s`** (slower than interpreter!) | Never allocate (`Vec`) in a block lookup path; per-instruction native dispatch alone gives zero speedup (`handoff-archive/2026-12-07-14.md:274-283`). |
| x64 `imm32` sign-extension on logical ops | *SM64* black screen (`andi`/`ori`/`xori`) | x64 `and/or/xor rax, imm32` sign-extends bit 15/31; zero-extend MIPS `u16` immediates via a register (`handoff-archive/2026-12-07-14.md:299-302`). |
| Wrong REX prefix (`0x49` vs `0x48`) | Diverged at *SM64* instruction **20,988,685** (`0x80279604`) | Manual emitters **must** ship with a lockstep differential oracle against the interpreter (`oracle.rs` ran 500M insns × 7 ROMs with 0 divergences, `checklist.md:187`). |
| Relinking edges after chained I-cache refills (D-39) | *Cruis'n USA* **regressed** `440 ms -> 568 ms` | Mutually evicting blocks thrash-relink; refill inside the superloop without relinking across refills (`checklist.md:216-219`). |
| Per-call timing probes (`diag.rs:11-15`) | Heavy QPC + `lock xadd` overhead at ~6,200 RSP syncs/frame | Sample hot-path telemetry at **1-in-64** (eliminates 98.4% of probe overhead). |
| Trusting PC boot traces for Xbox | Desktop Ryzen 9 5900X boot wins didn't map 1:1 to Xbox gameplay | Always validate optimization passes with **ABBA measurements on retail Xbox** (`memory-handoff.md:196`). |

### Measured retail Xbox progression (`gopher64`)

```mermaid
flowchart LR
    B0["Pure Interpreter
    Cruis'n USA: 32–40.5 VI/s
    RSP: 9.37 ms/frame"] --> B1["D-29: Dual-View RW/RX +
    VR4300 & RSP Block JIT
    48.5–55.1 VI/s (RSP: 4.64 ms)"]
    B1 --> B2["D-34: Scale target reuse +
    cond delay slot
    52.8 VI/s"]
    B2 --> B3["D-35: Mesa Dozen
    indirect dispatch fix
    59.81 VI/s (pool 1.086 -> 0.027 ms)"]
    B3 --> B4["D-36: Per-field pacing
    59.85 VI/s
    0.17% > 20 ms, 0 > 33 ms"]

    style B0 fill:#da3633,color:#fff
    style B1 fill:#9e6a03,color:#fff
    style B4 fill:#238636,color:#fff
```

Retail Xbox Series measurements across titles (`gopher64/docs/xbox-port/26-dynarec-checklist.md:40-42,161-221`):

| Title | Interpreter | Final Dynarec + Dozen | Notes |
| --- | --- | --- | --- |
| *Super Mario 64* | ~55 VI/s | **59.86–60.0 VI/s** | 0 frames > 20 ms (1×); 60.0 VI/s @ 2× Sharp Bilinear |
| *Mario Kart 64* | — | **59.90 VI/s** | 59.80 VI/s during compile bursts |
| *Cruis'n USA* (race) | 32–40.5 VI/s | **59.85 VI/s** | 0 frames > 33 ms |
| *Cruis'n World* | — | **59.45 VI/s** | 0 frames > 33 ms |
| *GoldenEye 007* | 43.2 VI/s | **58.05 VI/s** | Only ~22% of superloop time in generated code |
| *Perfect Dark* | ~35 VI/s | **52.8 VI/s** | 174 MiB arena peak, 0 flushes, ~1.1 GB RAM |

---

## 6. Startup Verification Smoke Test

Every JIT-enabled UWP port should run an always-on startup smoke test (as in
`gopher64/uwp/host/main.cpp:176-228`) before launching any guest code:

1. Allocate 4 KiB via `VirtualAllocFromApp(PAGE_READWRITE)`, emit
   `mov eax, ecx; add eax, 42; ret`, flip to `PAGE_EXECUTE_READ` via
   `VirtualProtectFromApp`, flush icache, verify `fn(100) == 142`.
2. Attempt `CreateFileMappingFromApp(PAGE_EXECUTE_READWRITE | SEC_COMMIT)` +
   dual `MapViewOfFileFromApp` (RW + RX), emit `add eax, 142`, flush RX view,
   verify `fn(100) == 242`.
3. Log both outcomes (`jit-smoke`, `jit-dualview`) so OS updates on Xbox never
   cause silent regressions.
