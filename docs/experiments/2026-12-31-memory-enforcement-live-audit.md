# 2026-12-31 — Live memory-enforcement audit on Xbox Series X

## Environment and scope

- Retail Xbox Series X; SystemOS `10.0.26100.9691` (`xb_flt_2610ge.261201-2200`).
- `xbox-probe 0.1.0.23`, package family `XboxUwpLab.Probe_z6wkybe4bv71c`.
- Tile launch; `debugger: false`.
- Game classification: `limit=5120 MB`, `expected_limit=5120 MB`, `HasExpandedResources=true`.
- Defensive UWP/API testing only; no sandbox-bypass, kernel modification, or signing-integrity experiment.
- The live route source is `harness/xbox-probe/src/probe_memory.cpp`; WinRT bridges are in `harness/xbox-probe/src/main.cpp`.

## Live results

| Probe | Result | Enforcement interpretation |
| --- | --- | --- |
| Baseline | usage `33.45 MB`; limit/expected limit `5120 MB`; level `0` | Effective Game profile on the tested console. |
| `TrySetAppMemoryUsageLimit(6144 MB)` | `accepted=false`; before/after `5120 MB` | A UWP application cannot self-negotiate above the effective ceiling. This does not identify the internal policy authority. |
| `GlobalMemoryStatusEx` | physical `5120 MB`; pagefile total `5120 MB`; virtual total `134218000 MB` | The process sees a guest partition with 5 GB physical-equivalent capacity and very large VA, but reserve is not commit. |
| `MEM_RESERVE` 32 GB | reached `32768 MB`; error `0`; usage changed `32.8438 -> 32.8867 MB` | VA architecture is much larger than the physical/commit budget. |
| Untouched private `MEM_COMMIT` | reached `4864 MB` at 256 MB steps; next `VirtualAllocFromApp` failed `1455 ERROR_COMMITMENT_LIMIT`; peak `4905.67 MB`; after `32.1562 MB` | No useful untouched-commit overcommit in this run. The 5 GB budget is commit-sensitive, not merely a working-set warning. |
| Deep commit test | committed `5056 MB`; peak app usage `5098.35 MB`; physical available `41.8203 MB`; stop `1455` | Near-exhaustion of the process-visible 5120 MB pool. |
| Pagefile-backed simultaneous views | reached `1024 MB`; next map failed `8 ERROR_NOT_ENOUGH_MEMORY`; peak usage `1058.43 MB` | Separate mapped-view/private-commit behavior; a committed backing shares the scarce pool. |
| File-backed simultaneous views | reached `1024 MB`; next map failed `8`; usage `32.332 -> 34.4922 MB` | File-backed dirty data is accounted differently by `AppMemoryUsage`; the simultaneous mapping boundary remains observable. |
| File-backed rolling view | completed `8192 MB`; error `0`; usage stayed about `31.88-32.95 MB` | Larger datasets can be addressed over time without 1:1 private commit. This is streaming, not a larger resident/committed pool. |
| Dirty file views at private commit ceiling | wrote and read back `2048 MB`; error `0`; app usage `5098.6 MB` peak | At commit exhaustion, file-backed I/O remained viable in this run. |
| `ApplicationResources.GetExtendedMemoryInfo` | activation/query succeeded; call returned `0x80070005 E_ACCESSDENIED` | The exact `Windows.Xbox...` interface exists on this build, but this package/runtime identity is not authorized to query it. |
| D3D12 adapter | `SraKmd_arden`, `dedicated=512 MB`, `shared=4096 MB`, UMA/coherent; a Basic Render adapter also appeared | Adapter-reported fields must not be summed as independent resident allocations; the real Xbox adapter has 0 MB non-local memory in prior same-build sweeps. |
| VEH pager | 8 GB VA, 4 MB resident window, 256 faults, 192 decommits, 0 commit failures, `8.83502 us/fault`, peak `36.5547 MB` | Effective addressable data can exceed 5 GB with decommit/paging; physical private commit did not rise to 8 GB. |
| Recovery | health after all tests: `32.5469 / 5120 MB`, level `0` | The probe released all test allocations and remained healthy. |

## Pressure and failure observables

- `MemoryManager.AppMemoryUsageLevel` remained `0` through the normal low-memory baseline and transitioned during the 256 MB commit sweep: it was still `0` at `3623.16 MB` and `1` at `3879.66 MB` in this run.
- Allocation failure was recoverable and explicit: `1455 ERROR_COMMITMENT_LIMIT` for private commit and `8 ERROR_NOT_ENOUGH_MEMORY` for the observed 1 GB simultaneous map boundary.
- Large-page allocation remained denied with `1314 ERROR_PRIVILEGE_NOT_HELD`.
- Placeholder reserve/split/alias and `OfferVirtualMemory`, `ReclaimVirtualMemory`, and `DiscardVirtualMemory` succeeded.
- The Device Portal `systemperf` route belongs to a different visibility boundary: it reported its own SystemOS totals (`CommitLimit=2121728` pages, `425984` total pages), while in-process UWP APIs reported 5120 MB. Do not merge those counters without a partition/provenance field.

## What this run did not establish

- It did not identify a specific service, RPC/COM interface, registry key, package database row, or ETW provider that selected the 1/3.25/5 GB profile.
- It did not test App mode or `hevcPlayback` today; those classifications require separately built/package-identified variants. Prior controlled runs in `docs/devmode-limitations.md:323-337` are retained as repository evidence, not silently treated as today's output.
- It did not establish the internal job/silo structure. `IsProcessInJob` being true would prove job membership only, not that the 5 GB limit is a job-object limit.
- It did not prove that Dev Mode and retail title execution share one topology or one profile registry. It proves behavior only for the reported retail Series X/Dev Mode build.
- ETW/WPR Device Portal routes returned 404 on the build documented in `docs/device-portal-api.md:90-93`; this run produced no quota-decision trace.

## Reproduction commands

```powershell
python harness/mcp/xbox_probe_mcp.py health
python harness/mcp/xbox_probe_mcp.py system
python harness/mcp/xbox_probe_mcp.py memory-info
python harness/mcp/xbox_probe_mcp.py memory-limit --mb 6144
python harness/mcp/xbox_probe_mcp.py memory-sweep --mode reserve --step 256 --max 32768
python harness/mcp/xbox_probe_mcp.py memory-sweep --mode commit_untouched --step 256 --max 6144
python harness/mcp/xbox_probe_mcp.py memory-sweep --mode pagefile_map --step 256 --max 2048
python harness/mcp/xbox_probe_mcp.py memory-sweep --mode file_map --step 256 --max 2048
python harness/mcp/xbox_probe_mcp.py memory-sweep --mode file_map --step 256 --max 8192 --rolling-view
python harness/mcp/xbox_probe_mcp.py memory-x --test commit --file-mb 2048
python harness/mcp/xbox_probe_mcp.py memory-pager --virtual-gb 8 --faults 256
python harness/mcp/xbox_probe_mcp.py health
```
