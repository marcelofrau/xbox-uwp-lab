# Xbox Dev Mode Container Isolation Audit

**Dates:** 2026-12-30 through 2026-12-31  
**Scope:** defensive/runtime validation through `harness/xbox-probe`; no sandbox-bypass or exploit testing.

## Test environment

- Retail Xbox Series X, OS `10.0.26100.9691`.
- Final probe build `0.1.0.23`, package family `XboxUwpLab.Probe_z6wkybe4bv71c`.
- Tile launch; `debugger: false`.
- `expandedResources: true`; `expected_limit_mb: 5120`.
- CPU: Microsoft Xbox Series X CPU, 8 logical processors, 64 KiB allocation granularity.

## HUD log-console fix

The original HUD requested more lines than fit below its status row, causing apparent extra lines beyond the constrained log panel. The fix:

- uses a 24-line viewport that fits the measured vertical region;
- follows the newest entries while positioned at the tail;
- preserves position during manual scrolling;
- supports mouse wheel and keyboard arrows/PageUp/PageDown/Home/End;
- supports gamepad D-pad up/down, LB/RB paging, and Y to return to tail;
- labels the active controls on-screen.

Release build and import audit passed for `0.1.0.23`. A live screenshot with 35 entries confirmed that only the 24-line viewport was drawn inside the panel. Gamepad polling is implemented in the Xbox render loop with a 140 ms repeat interval; physical button validation must be performed on the console itself.

## Memory findings

| Test | Result | Assessment |
| --- | --- | --- |
| Baseline | `usage=31.96 MB`, `limit=5120 MB`, `level=0` | Healthy Game-mode profile. |
| Physical pages visible to guest | `1,310,720 × 4096 = 5120 MB` | Guest VM is bounded to the 5 GB partition. |
| Raise limit to 6,144 / 8,192 MB | Both rejected; limit stayed `5120 MB` | Platform ceiling cannot be raised through MemoryManager. |
| Reserve 32 GB virtual address space | Completed; usage changed by about `0.07 MB` | VA reservation is not physical commit. |
| Untouched private commit | Reached `4992 MB`; next allocation failed with `1455` | No useful overcommit. |
| Touched private commit | Reached `4992 MB`; peak usage `5034 MB`; failed with `1455` | Touching did not increase the ceiling. |
| Deep private commit | Reached `5056 MB`; `5,098.62 MB` app usage; error `1455` | Remaining headroom is consumed by existing runtime process state. |
| Pagefile-backed simultaneous views | Reached `1024 MB`; next map failed with `8` | Separate simultaneous-view constraint. |
| Disk-backed simultaneous views | Reached `1024 MB`; about `2 MB` extra usage | Different accounting from private commit. |
| Rolling disk-backed view | Streamed `8192 MB`; usage remained about `32 MB` | Streaming file-backed data is not equivalent to private commit. |
| 4 GB private + 1 GB file map + D3D12 | 6,080 MB peak held; `AppMemoryUsage=5101 MB`; D3D12 stopped at `0x8007000E` after 960 MB | CPU/GPU commit competes for one pool. |
| Pagefile section at private ceiling | Mapping failed with `1455` | Pagefile-backed commit still consumes the limited guest commit pool. |
| Dirty file views at private ceiling | Wrote/read back `3072 MB` at 482.48 MB/s | File-backed dirty storage behaves differently from private commit. |
| 8 GB VEH demand pager | 512/512 faults handled, 448 decommits, 9.24 µs/fault, peak 36.62 MB | Legitimate user-mode paging primitives remained bounded and stable. |
| 12 GB end-to-end ZRAM | Peak 3,720.95 MB for 12,288 MB virtual data; 0 bad chunks; 0 I/O errors | 3.30× effective capacity in this controlled workload. |

## Runtime/API findings

- Placeholder reserve/split/alias succeeded and returned the expected marker.
- A 4 GB virtual alias region over 64 MB unique data mapped 65,536 slots with 0 verify errors and about 72 MB extra app usage.
- Offer/reclaim/discard virtual-memory hints succeeded.
- RW↔RX transitions and dual-view execution probes succeeded on this build.
- Large-page/AWE allocation failed with privilege error `1314`.
- Extended-memory query failed with access denied (`0x80070005`).
- DXGI reported UMA/coherent behavior, a `4147.2 MB` local budget, and `0 MB` non-local budget.

## Stress, compression and I/O

- 4 GB sustained memory stress ran 20 seconds at approximately 2.79 GB/s with `0` bad pages and pressure level 1.
- CPU scaling reached about 6.12× with 8 logical threads, indicating roughly six cores effectively available to the app workload.
- LZ4, LZ4 fast, LZ4HC, Zstd and XPRESS-Huffman round trips verified for compressible inputs. Incompressible inputs remained raw where expected.
- LZ4 multithreaded decompression reached 14.17 GB/s at 8 threads in the controlled benchmark.
- IoRing random 64 KiB reads reached about 11.6k IOPS; sequential 1 MiB reads reached about 1.97 GB/s.
- Dedicated IoRing benchmark completed all depth/block combinations with zero errors.

## Isolation observations

### Package/runtime

- User-scoped `PackageManager` enumeration succeeded with 69 packages visible.
- Broad all-user enumeration failed with `0x80070005` (`E_ACCESSDENIED`).
- Synthetic add/remove operations failed safely as package-open/not-found errors.

### Local networking/IPC

- IPv4 and IPv6 Winsock loopback succeeded for TCP and UDP.
- Self-connect to the console LAN address succeeded.
- Local named pipe succeeded.
- WinRT `StreamSocket` loopback succeeded for `127.0.0.1`, `localhost`, and the own LAN address.
- AF_UNIX socket creation failed with `WSAEAFNOSUPPORT (10047)`.
- The app reached its own `:8765`, but Device Portal `:11443` timed out from the AppContainer on both `127.0.0.1` and the console LAN IP (`WSAETIMEDOUT 10060`).

These results show local IPC/network policy boundaries; loopback success does not imply access to privileged Device Portal services.

## Controlled code-execution validation

The repository's benign `hello_probe.cpp` was compiled as C++17, uploaded through the existing probe module facility, and executed inside the probe process. It returned `0`, reported the package-local TempState path and 5,120 MB limit, and was unloaded. The final module list was empty.

## Final health

- Probe stayed active as `0.1.0.23` with no debugger.
- Final usage returned to `32.26 / 5120 MB`, pressure level `0`.
- No user-mode crash dumps, kernel dumps, or WER reports were generated.
- No modules remained loaded.

## Security/runtime opinion

1. The primary 5 GB boundary remained firm under request, private commit, GPU pressure, stress, and paging tests.
2. A large virtual address range did not imply access to extra physical memory; reserve and commit must be audited separately.
3. Disk-backed mappings and file cache have materially different accounting than private commit, making `AppMemoryUsage` insufficient by itself for total I/O-backed working-set analysis.
4. CPU and GPU allocations must be budgeted together.
5. Local loopback and same-process IPC are intentionally available; access to Device Portal remained blocked from the probe AppContainer.
6. PackageManager behavior demonstrated a meaningful authorization boundary.
7. The user-mode pager and ZRAM tests are legitimate runtime/resource-management experiments, not evidence of hypervisor or AppContainer bypass.
