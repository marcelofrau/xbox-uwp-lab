# 2026-12-29 — Sustained load, real codecs, and an end-to-end 12 GB ZRAM pager

Retail Xbox Series X, `OS 10.0.26100.9691`, **Game Mode**, `debugger: false`,
`xbox-probe 0.1.0.9`. Route `/api/probe/bench`
([`harness/xbox-probe/src/probe_bench.cpp`](../../harness/xbox-probe/src/probe_bench.cpp)),
CLI `python harness/mcp/xbox_probe_mcp.py bench --test stress|codec|zram|ioring`.
Live progress is drawn on the TV HUD (right-hand panel).

Vendored codecs: LZ4 `1.10.0`, zstd `1.5.7` (`harness/third_party/`, BSD;
zstd built with `ZSTD_DISABLE_ASM`).

## 1. Sustained CPU + RAM (`--test stress --seconds 30 --mem-mb 4352`)

| Threads | Total Mops/s | Speedup | CPU share |
| ---: | ---: | ---: | ---: |
| 1 | 20.4 M | 1.00 | 1.00 |
| 4 | 82.6 M | 4.05 | 1.00 |
| 6 | 125.0 M | 6.12 | 1.00 |
| 8 | 125.0 M | **6.12** | **0.76** |

- `hardware_concurrency() = 8`, but **only about 6 cores of capacity reach the
  app**. With 8 threads, two of them run at half speed (`10.3` vs `20.7` Mops).
  `SetThreadAffinityMask` was not honoured (`pinned: false`). Size worker pools
  for 6, not 8.
- `4,352 MB` committed and touched at `10.2 GB/s`. Multi-thread streaming read:
  **`35.6 GB/s`**.
- 30 s of random 64 B read-modify-write over 4.3 GB on 8 threads: `2.69 → 2.75
  GB/s` (sustain ratio `1.02`). No thermal or throttling drop, `usage_level`
  stayed at `1`, and **0 corrupted pages**.

## 2. Codecs (`--test codec --mb 32`, 64 KB chunks, 1 thread, all verified)

`mixed` = ¼ sparse heap, ¼ text, ¼ float vertex data, ¼ x64 code.

| Codec | Ratio (mixed) | Compress MB/s | Decompress MB/s |
| --- | ---: | ---: | ---: |
| lz4 | 2.36 | 793 | 3,298 |
| lz4 fast8 | 2.13 | 1,072 | 3,481 |
| lz4hc 9 | 2.92 | 41 | 4,466 |
| zstd −3 | 2.85 | 500 | 1,233 |
| zstd 1 | 3.45 | 419 | 1,048 |
| zstd 3 | 3.58 | 358 | 1,115 |
| zstd 9 | 3.75 | 58 | 1,056 |
| ntdll XPRESS_HUFF | 3.30 | 234 | 544 |

Multi-thread decompression: LZ4 `3.4 → 14.2 GB/s` (8 thr), zstd‑1
`1.1 → 4.1 GB/s`. On random data every codec correctly stores raw chunks.

**Recommendation:** use LZ4 for the hot path. LZ4HC 9 is worth using only for
data compressed once and read many times, since it decodes the fastest. Use
zstd 1–3 as a second-tier recompressor; it holds about 45 % more data in the
same pool.

## 3. End-to-end ZRAM pager (`--test zram`)

A real VEH pager with a FIFO hot ring, an LZ4 pool in 4 KB granules, all-zero
chunk detection, and a cold tier in an unbuffered `TempState` file. A single
thread fills every 64 KB chunk with `mixed` data plus a per-chunk header, then
runs random RMW (about 90 % inside a drifting 1.5 GB window), then verifies
every chunk.

**12 GB run** (`--virtual-mb 12288 --hot-mb 2048 --pool-mb 1536 --ops 1000000`):

| Phase | Faults | Pool hits | Cold hits | Pool fault avg / p99 | Cold fault avg / p99 | App RAM |
| --- | ---: | ---: | ---: | --- | --- | ---: |
| fill 12 GB | 196,608 | — | — | — | — | 3,702 MB |
| access 1 M ops | 233,661 | 104,612 | 129,049 | 232 µs / ≤1 ms | 729 µs / ≤4 ms | 3,719 MB |
| verify all | 177,462 | 67,049 | 110,413 | 228 µs / ≤4 ms | 788 µs / ≤4 ms | 3,702 MB |

- **12,288 MB of guest data held with a 3,720 MB peak app usage (3.3×), with 0
  corrupted chunks** in either the access or the final verify pass.
- The 1.5 GB LZ4 pool held up to 3.8 GB (×2.47). About 6.4–6.9 GB stayed on
  NVMe.
- A 1 GB / 256 MB-hot run gave the same result (0 bad, ×2.1).
- **The fault cost is about 25–80× the earlier `9.6 µs` figure.** That number
  ([memory-architecture.md §4](../memory-architecture.md)) only covered
  decommit + commit of untouched chunks. In this design the eviction runs inside
  the fault (LZ4 compress or synchronous 64 KB write) and adds 200–800 µs. A
  production pager must:
  1. evict and compress **ahead of time** on a background thread, keeping a
     free-chunk reserve so a fault only decompresses or reads;
  2. pick victims with `GetWriteWatch` and re-decommit clean chunks without
     writing them again;
  3. replace FIFO with CLOCK/LRU, because the hot ring evicted chunks that were
     still in the working window;
  4. write the cold tier in 256 KB batches or with IoRing (see the `memx` I/O
     numbers).
- An earlier 12 GB attempt reset the app (`10054`, no WER dump). It coincided
  with another agent driving the console at the same time and did not happen
  again on the rerun. Treat it as unconfirmed.

## 4. Follow-ups from the `memx` report

**IoRing** (`--test ioring`, unbuffered random reads):

| QD | Block | MB/s | IOPS |
| ---: | ---: | ---: | ---: |
| 1 | 64 KB | 198 | 3,163 |
| 8–128 | 64 KB | ~725 | ~11,600 |
| 8 | 256 KB | **2,092** | 8,367 |
| 32–128 | 256 KB | ~2,010 | ~8,050 |
| 32 | 1 MB | 1,837 | 1,837 |

IoRing (v3 API) works from the AppContainer. It is no faster than overlapped
`ReadFile`: both hit the same ~11.6k IOPS / ~2 GB/s ceiling, so the limit is in
the device or hypervisor path. Use 256 KB blocks with QD ≥ 8.

**View quota by backing** (`memory-x --test quota --backing …`):

| Backing | Simultaneous views | Notes |
| --- | --- | --- |
| `SEC_RESERVE` pagefile section | ≥ 8,192 MB | test cap |
| `SEC_COMMIT` pagefile section (256 MB, re-mapped) | ≥ 8,192 MB | test cap |
| **File-backed (`TempState`)** | **1,024 MB**, then `8` | blocks other file sections too; no refund within the same run |

The 1,024 MB quota in [memory-architecture.md](../memory-architecture.md)
applies **only to file-backed views**. Dual-View RW/RX JIT arenas built on
pagefile sections are not limited to 512 MiB.

**GPU and CPU share one commit pool** (`memory-x --test commit --d3d-mb 2048`):
2,048 MB of D3D12 `DEFAULT` buffers raised commit to 2,087 MB. Private CPU commit
then stopped at **3,008 MB** (`1455`), so GPU + CPU ≈ 5,056 MB, the same ceiling.
File-backed dirty views (1,024 MB) still worked on top of that.

## 6. Pager v2 (`--test zram2`) — 12 GB confirmed

Production-shaped redesign of §3 (`probe_bench.cpp`, `TestZram2`):

- Hot RAM is a committed pagefile section. A permanent RW "staging" view fills
  and drains slots, and guest chunks get per-slot views mapped into
  placeholders, so data appears atomically.
- Eviction unmaps the guest view **first** and then compresses from the staging
  view, so guest threads can never see a chunk that is being evicted.
- Background evictor threads use CLOCK and keep a free reserve.
- Restored chunks are mapped read-only. The first write remaps them RW and marks
  them dirty, so clean chunks are evicted with no I/O.
- Faults from several guest threads load in parallel. A per-chunk atomic counter
  checks for lost updates.

**Run:** `--virtual-mb 12288 --hot-mb 960 --pool-mb 2816 --reserve-mb 128
--window-mb 768 --ops 1000000 --threads 4 --evictors 2`

| Phase | Pool fault avg / p50 / p99 | Cold fault avg / p99 | Write-upgrade | Clean evictions | App RAM |
| --- | --- | --- | --- | ---: | ---: |
| fill 12 GB (4 thr) | — | — | — | 0 | 3,902 MB |
| access 1 M ops (4 thr, 50 % writes) | 455 / ≤256 / ≤4,096 µs | 1,999 / ≤8,192 µs | 14.4 µs | 52,850 | 3,915 MB |
| verify (1 thr) | **33 / ≤32 / ≤256 µs** | **342 / ≤1,024 µs** | — | 180,672 | 3,901 MB |

- **12,288 MB of guest data in a 3,917 MB peak (3.14×). Access errors 0,
  header errors 0, lost updates 0**, with 4 threads faulting and writing at the
  same time.
- The LZ4 pool held 6.2 GB in 2.8 GB (×2.2). About 5.3–6.1 GB stayed on NVMe.
- When the evictors keep up (verify phase), a pool fault costs **33 µs**, down
  from 228 µs in v1, and a cold fault costs 342 µs.
- With 4 guest threads, 2 evictors are not enough: hundreds of millions of
  stall spins inflate the averages. Next step: more evictors (up to the ~6 real
  cores, §1), inline eviction when the reserve is empty, and 256 KB / IoRing
  batching for cold writes.

### New platform limits found while building v2

| Finding | Evidence |
| --- | --- |
| `VirtualProtectFromApp` RO→RW on a view mapped `PAGE_READONLY` is **refused** | `protect_fail = 18191 / 18191` write upgrades. Remap `UnmapViewOfFile2(MEM_PRESERVE_PLACEHOLDER)` + `MapViewOfFile3FromApp(PAGE_READWRITE)` instead (8.6–14.4 µs). The first build looped forever in the VEH because of this. |
| **Pagefile-backed committed sections share a ~1 GB total budget** | One 1,024 MB `SEC_COMMIT` section worked. A 1,536 MB section failed with `8`. A second 1 GB section after the first failed with `1455`. Per-chunk 64 KB sections failed at ~1,074 MB. Private commit is unaffected. Matches the field report in §5. |

So shared memory (sections) is limited to ~1 GB on top of the 5 GB private
budget. Keep the hot window ≤ ~1 GB if it is section-backed, and put the rest in
private memory (the LZ4 pool).

## 5. Field report (third party, partly verified)

From another developer ("Game Vault"), 2026-12-29:

- Pagefile-backed sections (`CreateFileMappingFromApp(INVALID_HANDLE_VALUE)`)
  were not counted in the app's 5 GB usage figure, but they used a console-wide
  commit limit. That gave `1455` at about 2 GB app usage. The behaviour differed
  between consoles. **Consistent with our data:** the VM commit limit equals the
  5,120 MB physical size, and a `SEC_COMMIT` section failed with `1455` at the
  private ceiling ([memx §2](2026-12-29-memx-exploration.md)). The
  "differs between consoles" part is still unmeasured.
- `PackageManager` installs registered the app for only one of two console
  users. Updates failed with `0x80070070` when Dev storage was nearly full.
- The loopback exemption for Device Portal did not survive a reboot.
