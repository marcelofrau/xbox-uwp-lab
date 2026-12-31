# Plan: Empirical Xbox Dev Mode memory-limit audit

## Overview
Extend the operator-controlled `xbox-probe` instrument in small, deployable slices to execute T0–T7 against the current retail Xbox Dev Mode package. Every slice records exact bytes, monotonic timing, allocation API, HRESULT/Win32 status, memory telemetry, and process survival. Existing uncommitted work is treated as user-owned and preserved.

## Architecture decisions
- Preserve the current C++/CX UWP application and add narrowly scoped HTTP probe routes before introducing additional executables.
- Native C++ probes cover T1, T2, T4, T6 and T7 where supported by the current package.
- CLR/GC (T5) and true multi-process behavior (T3) require separate package components; build them only after the existing native route infrastructure is verified.
- A platform denial is evidence only after the route executes on Xbox. Missing APIs, package activation restrictions, or toolchain limits remain explicitly classified as instrumentation blind spots.

## Iteration log
| Iteration | Harness change | Matrix cell enabled | Measurement result |
| --- | --- | --- | --- |
| 1 (`0.1.0.24`) | Added `/api/probe/memory/recovery`, exact-byte T1 sweep, 512 MiB release/retry, monotonic timing, and CLI command. | T1 pressure failure and recovery | Failed at 5,100,273,664 private bytes with Win32 1455 / `0x800705AF`; released 536,870,912 bytes; retry/touch succeeded; usage returned from 4,606,607,360 to 5,144,530,944 bytes; limit stayed 5,368,709,120; process survived. |
| 2 (`0.1.0.25`) | Added `/api/probe/memory/allocator-matrix` for native heap versus direct virtual commit. Re-ran existing D3D12 and combined routes on the current build. | T2 native heap, private commit, GPU, accounting | VirtualAlloc and HeapAlloc each held 5,100,273,664 bytes and peaked at ~5,144,400,000 usage bytes, delta unaccounted 0; VirtualAlloc failed 1455 / `0x800705AF`, HeapAlloc 8 / `0x80070008`. D3D12 DEFAULT reached 4,294,967,296 bytes and UPLOAD 4,362,076,160 before `0x8007000E`; DXGI budget 4,348,? bytes. Combined run held 4 GiB private + 1 GiB file map; GPU device creation failed `0x80004005`; all survived cleanup. |

## Remaining iterations
1. **T1 recovery route:** complete as Iteration 1 above.
2. **T2 native allocation matrix:** compare `VirtualAllocFromApp`, process heap allocation, pagefile-backed mapping, file-backed mapping, and D3D12 at near-ceiling telemetry. Build/deploy/run.
3. **T4 lifecycle telemetry:** subscribe to `AppMemoryUsageLimitChanging`, package visibility/activation transitions, and provide trigger/status endpoints where Xbox permits it. Measure limit transitions and process survival.
4. **T6 debugger boundary:** record `IsDebuggerPresent`, parent attachment/debug launch metadata, and test only package-owned process creation/debug attachment calls exposed by sanctioned APIs.
5. **T3 out-of-process helper:** add a package-owned helper/background component, IPC, independent counters, and simultaneous pressure tests.
6. **T5 CLR GC matrix:** add a separate .NET UWP/self-contained component only if the installed Xbox/UWP toolchain supports deployment; vary supported runtimeconfig flags and isolate CLR behavior from platform limits.
7. **T7 traces and block attribution:** add process/job/performance counters and focused ETW collection; query Device Portal routes available on the tested build. A denial remains a blind spot without an observable provider/event.
8. **Evidence report:** record each iteration, raw JSON, exact device/package metadata, T0–T7 table, verdict, block map, blind spots, and unexpected findings.

## Checkpoints
- After Iteration 1: build succeeds, package deploys, process survives the controlled failure, release/retry values are exact and reproducible.
- After Iterations 2–4: each executed axis has a route, raw output, and explicit platform/system vs instrumentation classification.
- After Iterations 5–7: package-component and trace capabilities are tested on target; unsupported components are documented as blind spots, not claimed system blocks.
- Final: no documentation-only claim is used as a measurement; report contains raw command reproductions and exact byte fields.

## Risks and mitigations
| Risk | Impact | Mitigation |
| --- | --- | --- |
| Repeated near-OOM tests terminate the foreground package | High | SEH-wrap native faults, release in reverse order, recover health after every run, stop/relaunch between destructive cells. |
| Existing local modifications are unrelated/user-owned | High | Preserve diffs, make targeted edits, review `git diff`, never reset or overwrite. |
| D3D12/file cache pressure is asynchronous | Medium | Hold allocations, sample multiple counters, flush only supported paths, record observation duration. |
| Debugger/background/OOP activation is platform-gated | High | Instrument attempted supported calls and classify exact HRESULT/activation denial; do not modify OS policy. |
| ETW/internal decision attribution is unavailable | Medium | Report provider/route absence as blind spot; do not infer a named broker/job mechanism. |
