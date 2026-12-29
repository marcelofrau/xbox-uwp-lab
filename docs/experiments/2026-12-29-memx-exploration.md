# 2026-12-29 — Beyond 5 GB: `memory-x` exploration battery

Retail Xbox Series X, `OS 10.0.26100.9691`, **Game Mode**, `debugger: false`,
`xbox-probe 0.1.0.8`. Route `/api/probe/memory/x`
([`harness/xbox-probe/src/probe_memx.cpp`](../../harness/xbox-probe/src/probe_memx.cpp)),
CLI `python harness/mcp/xbox_probe_mcp.py memory-x --test <name>`.

Goal: find out what can grow the **effective** working set past the hard
5,120 MB of physical pages the hypervisor gives the UWP VM.

## Summary

| # | Question | Answer (measured) |
| --- | --- | --- |
| 1 | Who else shares the 5,120 MB VM? | **Nobody.** `SystemProcessInformation` lists only `<idle>` + `xbox-probe.exe`. Kernel uses `~157–180 MB`. Commit limit = physical = `5,120 MB`. |
| 2 | Does the commit peak survive app restarts? | Yes: `commit_peak_mb = 5030.85` was still reported after redeploying, so the VM persists between launches. |
| 3 | Private commit ceiling | `5,056 MB` committed+touched, stop `1455`. `physical_available_mb = 41.4`. |
| 4 | Pagefile-backed `SEC_COMMIT` section at that ceiling | **Fails** (`1455` at map). Sections share the same commit pool. |
| 5 | **Dirty file-backed views at that ceiling** | **Works.** `3,072 MB` written through rolling 128 MB views at `714 MB/s`, readback OK, app usage flat (`5,098 MB`). |
| 6 | Is there a 1,024 MB view quota? | **Not for `SEC_RESERVE` sections:** `128 × 64 MB = 8,192 MB` of views mapped (the test cap, not a failure), with a second section and `MapViewOfFile3FromApp` still mapping after that. |
| 7 | Dedup by aliasing one chunk into many slots | **Works.** `64 MB` of real memory mapped into `65,536` 64 KB placeholder slots (`4,096 MB` VA), read-only, `verify_bad = 0`. |
| 8 | Built-in `RtlCompressBuffer` | Works, but slow (see table). Ship LZ4/zstd inside the app. |
| 9 | Unbuffered overlapped NVMe I/O | `~720 MB/s` at 64 KB random (QD ≥ 4), `~2.0 GB/s` at 256 KB random QD 32, `1.8 GB/s` sequential, `1.25 GB/s` writes. |
| 10 | IoRing | Present: `QueryIoRingCapabilities` → version `400`, SQ `65,536`, CQ `131,072`, features `0x2`. |

## 1. VM census (`--test vm`)

```json
"perf": {"commit_total_mb": 37.39, "commit_limit_mb": 5120, "commit_peak_mb": 5030.85,
         "physical_total_mb": 5120, "physical_available_mb": 5097.49, "system_cache_mb": 0,
         "kernel_total_mb": 156.81, "kernel_paged_mb": 63.50, "kernel_nonpaged_mb": 93.32,
         "processes": 2, "threads": 19},
"in_job": {"ok": true, "value": true},
"process_list": {"ntstatus": "0x00000000", "items": [
  {"pid": 0, "name": "<idle>"},
  {"pid": 4272, "name": "xbox-probe.exe", "ws_mb": 67.69, "private_mb": 22.94}]}
```

The app has the VM to itself. The only overhead left to reclaim is the app's own
fixed cost (DLLs, CRT, D3D/Dozen budgets). The kernel's ~160 MB is not
reachable.

## 2. Commit ceiling vs. other backing types (`--test commit --file-mb 3072`)

```json
"private": {"committed_mb": 5056, "stop_err": 1455, "app_usage_mb": 5097.9,
            "perf": {"commit_total_mb": 5097.5, "physical_available_mb": 41.40},
            "process_mem": {"private_commit_mb": 5079.03, "working_set_mb": 5118.17}},
"pagefile_section_at_ceiling": {"mapped_touched_mb": 0, "stop_err": 1455, "stop_stage": 2},
"dirty_file_views_at_ceiling": {"requested_mb": 3072, "written_mb": 3072, "err": 0,
            "write_mbs": 713.78, "peak_app_usage_mb": 5098.78, "readback_ok": true}
```

**Key result:** file-backed views do not use commit. The modified-page writer
flushes them to `TempState`, so they still work when everything else is out of
commit. This is the only backing that grows past 5 GB. It is the right place for
the pager's cold tier and for large guest-RAM regions that are written rarely.

## 3. View quota (`--test quota`)

```json
"section_a_views": 128, "section_a_mb": 8192, "section_a_err": 0,
"section_b_after_a_full": 4, "readonly_views_after_full": 4,
"section_b_after_refund": 4, "mapviewoffile3_after": 4
```

The earlier `1,024 MB` simultaneous-view limit
([memory-architecture.md §2](../memory-architecture.md)) does **not** reproduce
with `SEC_RESERVE` pagefile sections. **Open question:** does that limit depend
on committed or file-backed sections? Re-run `memory-sweep --mode file_map`
next to this test before changing the Dual-View JIT arena guidance.

## 4. Aliasing / dedup (`--test alias --unique-mb 64 --virtual-mb 4096`)

```json
"slots": 65536, "split_us": 2.00, "mapped_slots": 65536, "mapped_mb": 4096,
"map_err": 0, "map_us": 1.82, "verify_bad": 0, "touch_us_per_slot": 16.10,
"app_usage_before_mb": 32.21, "app_usage_mapped_mb": 104.38,
"churn_ok": 2000, "churn_us": 8.79, "hash_scan_gbs": 6.81
```

- `4 GB` of guest-visible VA backed by `64 MB` of real memory costs `+72 MB` of
  app usage (VAD and page-table overhead, about `1.1 KB` per 64 KB slot).
- Retargeting a slot (`UnmapViewOfFile2(MEM_PRESERVE_PLACEHOLDER)` + remap) takes
  `8.8 µs`. That is cheap enough for copy-on-write when a deduped chunk is
  written.
- A 64 KB FNV-style hash scan runs at `6.8 GB/s` on one core. Scanning 4 GB takes
  about 0.6 s, so it fits as a background job.
- `zero_scan_gbs` (`547`) is **not valid**. `memcmp` exits on the first byte of
  random data. Measure again with real zero pages.

## 5. `ntdll!RtlCompressBuffer` (`--test compress --mb 32`, 64 KB chunks, 1 core)

| Data | Format | Ratio | Compress MB/s | Decompress MB/s |
| --- | --- | ---: | ---: | ---: |
| sparse (85 % zero pages) | xpress | 5.51 | 1,954 | 1,162 |
| sparse | xpress_huff | 6.04 | 1,244 | 1,239 |
| text | xpress_huff | 3.70 | 191 | 636 |
| vertex (float mesh) | xpress | 2.39 | 434 | 1,112 |
| vertex | xpress_huff | 3.39 | 245 | 504 |
| x64 code (system DLL images) | xpress | 1.84 | 236 | 818 |
| x64 code | xpress_huff | 2.16 | 149 | 352 |
| random | xpress_huff | 1.00 | 267 | 290 |

- Real data compresses about **1.8–3.7×**. Mostly-zero heaps reach about 6×.
- XPRESS decompresses at only **0.35–1.4 GB/s**, well below the ~5 GB/s assumed
  for LZ4 in the pager design. Bundle LZ4 for the hot path and zstd for the cold
  tier. Use the Rtl codecs only as a dependency-free fallback.
- Notes: LZNT1 returns `STATUS_BUFFER_ALL_ZEROS (0x117)` on zero input. XPRESS
  returns `0xC0000023` on random input because the 64 KB+4 KB output buffer is
  too small; treat that as "store raw".
- All-zero chunks should never reach the compressor. Map them to a shared zero
  chunk through the alias mechanism in §4.

## 6. NVMe I/O (`--test io --mb 1024`), `FILE_FLAG_NO_BUFFERING | OVERLAPPED`

| Pattern | QD | MB/s | IOPS |
| --- | ---: | ---: | ---: |
| 64 KB random | 1 | 213 | 3,409 |
| 64 KB random | 4 | 695 | 11,128 |
| 64 KB random | 8–32 | 712–722 | ~11,500 |
| 256 KB random | 32 | **1,994** | 7,975 |
| 1 MB sequential | 1 / 8 / 32 | 1,140 / 1,704 / 1,791 | — |
| 1 MB sequential write | 8 | 1,247 | — |

The plateau of about 11.5k IOPS at 64 KB is per-request overhead, not
bandwidth. **Use 256 KB cold-tier blocks**, or batch through IoRing (present,
v4). That reaches about 2 GB/s versus 186–513 MB/s for `file_map` page faults.

## Revised effective-RAM model

```mermaid
flowchart LR
    G["Guest flat VA (8-16 GB+)"] --> H["Hot private RAM<br/>~3.3 GB @ 15 GB/s"]
    G --> D["Dedup / zero alias slots<br/>1 physical chunk -> N slots<br/>~1.1 KB overhead / 64 KB"]
    G --> Z["In-RAM compressed pool<br/>~1.2 GB x 2-3.5x (LZ4/zstd)"]
    G --> F["File-backed cold tier (TempState)<br/>commit-free, 256 KB async<br/>~2 GB/s read, 0.7-1.2 GB/s write"]
```

## Next probes

1. Re-test the 1,024 MB view limit with `SEC_COMMIT` and file-backed sections
   (`quota` with a `backing` parameter).
2. IoRing read benchmark with 256 KB blocks (`BuildIoRingReadFile` +
   `SubmitIoRing`).
3. Repeat `commit` with the D3D12 heaps allocated first, to measure the GPU
   share of the same pool.
4. LZ4/zstd vendored as a module (`compile-run`) to replace §5 numbers.
5. Hash/zero census on a real emulator guest-RAM dump (Ymir/gopher64 save
   states) to measure the dedup ratio on real data.
