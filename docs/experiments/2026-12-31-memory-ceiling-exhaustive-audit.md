# 2026-12-31 — Empirical audit of the Xbox Dev Mode memory ceiling

## Scope and provenance

- Retail Xbox Series X, SystemOS `10.0.26100.9691` (`xb_flt_2610ge.261201-2200`).
- T3 evidence package: `XboxUwpLab.Probe_0.1.0.32_x64__z6wkybe4bv71c`; current reproducibility build `0.1.0.33`.
- Tile-launched, `IsDebuggerPresent=false` unless explicitly stated.
- Game classification: `HasExpandedResources=true`, `ExpectedAppMemoryUsageLimit=5,368,709,120`, `AppMemoryUsageLimit=5,368,709,120` bytes.
- All values below are live measurements from this device/session unless marked **blind spot**. No OS binary, entitlement, signature, policy store, or protected service was modified.

## Required matrix

The rows are grouped by test cell. “Requested” means bytes requested or held by the probe; where a route reports MiB, bytes shown below are the exact multiplication by 1,048,576 used by that route.

| Teste | Configuração | Alocação pedida | Resultado | HRESULT/NTSTATUS | AppMemoryUsage antes/depois | Limit antes/depois | Delta não contabilizado | Processo sobreviveu? | Camada do bloqueio (app/CLR/OS/hypervisor) |
| --- | --- | ---: | --- | --- | --- | --- | ---: | --- | --- |
| T0 | Game, tile, debugger false, OS 26100.9691 | 0 | Baseline: usage 34,222,080 bytes; expected 5,368,709,120; level 0; package 0.1.0.30 | `0x00000000` for expanded-resources query | 34,222,080 / 34,222,080 | 5,368,709,120 / 5,368,709,120 | 0 | Sim | Sem bloqueio; baseline válido |
| T1 | Private `VirtualAllocFromApp`, 256 MiB chunks, touched | 256 MiB × 24; next 256 MiB attempted | Held 5,100,273,664; next request failed; released 536,870,912 and immediately retried/touched 536,870,912 successfully | `ERROR_COMMITMENT_LIMIT` 1455 / `0x800705AF` | baseline 34,123,776; failure 5,144,530,944; after release 4,606,607,360; after retry 5,144,530,944; final 34,283,520 | 5,368,709,120 / 5,368,709,120 | 0 | Sim | OS VM commit/accounting; no limit-change event and no kill |
| T2-private | `VirtualAllocFromApp`, 256 MiB chunks | Up to 6,442,450,944 | Held 5,100,273,664, then failed; held bytes matched usage growth | 1455 / `0x800705AF` | 34,050,048 / 5,144,379,392 peak / 33,976,320 final | 5,368,709,120 / 5,368,709,120 | 0 | Sim | OS VM commit |
| T2-heap | Process heap `HeapAlloc`, 256 MiB chunks | Up to 6,442,450,944 | Held 5,100,273,664, then failed; same accounting ceiling | 8 / `0x80070008` | 34,095,104 / 5,144,391,680 peak / 34,119,680 final | 5,368,709,120 / 5,368,709,120 | 0 | Sim | Native heap/OS VM; same underlying limit, different error translation |
| T2-file-fixed | File-backed fixed simultaneous views, 256 MiB | 8,589,934,592 requested | Reached 1,073,741,824 bytes held; next map failed | 8 / `0x80070008` | historical route reported 31.8281 / 33.5898 / 31.7812 MiB; byte-exact fields were not emitted by that deployed route | 5,368,709,120 / 5,368,709,120 | Mapping size is 1,073,741,824; exact unaccounted-byte delta is a byte-precision blind spot | Sim | App/OS mapped-view boundary; not private commit |
| T2-file-rolling | File-backed rolling view, 256 MiB window | 8,589,934,592 streamed | Completed 8,589,934,592-byte dataset; no 1:1 usage growth | `0x00000000` | historical route reported 32.4414 MiB before / 32.8633 MiB at 8 GiB / 31.8711 MiB after; byte-exact fields not emitted | 5,368,709,120 / 5,368,709,120 | 8,589,934,592 addressed over time, not resident simultaneously | Sim | No block; streaming, not a >5 GiB resident pool |
| T2-file-ceiling | 4,864 MiB private plus dirty file views | 2,147,483,648 | Wrote/read all requested bytes at private ceiling | `0x00000000` | byte-exact before/peak not emitted by this historical route; no 1:1 rise was observed | 5,368,709,120 / 5,368,709,120 | 2,147,483,648 addressed file-backed bytes, not counted private commit | Sim | OS file-cache/accounting boundary; byte-precision telemetry is a blind spot for this route |
| T2-GPU-default | D3D12 DEFAULT, 64 MiB resources | Up to 6,442,450,944 | 4,294,967,296 allocated; then OOM | `0x8007000E` | historical route reported peak AppMemoryUsage 4,209 MiB; byte-exact peak field not emitted | 5,368,709,120 / 5,368,709,120 | 0 inferred; DXGI and AppMemoryUsage both show consumption | Sim | GPU driver/UMA OS pool |
| T2-GPU-upload | D3D12 UPLOAD, 64 MiB resources | Up to 6,442,450,944 | 4,362,076,160 allocated; then OOM; DXGI budget 4,348,575,744 bytes (4,147 MiB × 1,048,576) | `0x8007000E` | historical route reported peak AppMemoryUsage 4,528.57 MiB; byte-exact peak field not emitted | 5,368,709,120 / 5,368,709,120 | 0 inferred | Sim | GPU driver/UMA OS pool |
| T2-large-pages | `MEM_LARGE_PAGES` | 2,097,152 minimum attempted | Denied before allocation | Win32 1314 / `0x80070522` | unchanged | 5,368,709,120 / unchanged | 0 | Sim | OS privilege/token |
| T3 | Main foreground process plus package-owned OOP `ApplicationTrigger` background task | Main attempted up to 6,442,450,944 bytes; OOP attempted 117,440,512 bytes | Real `backgroundTaskHost.exe` PID 7,140 ran concurrently. OOP limit=134,217,728 bytes, usage=121,782,272, held=117,440,512. Main recovery peak usage=5,144,588,288. Simultaneous measured sum=5,266,370,560 bytes. | OOP allocation 0; main next 256 MiB failed 1455 / `0x800705AF` | main 34,328,576 -> 5,144,588,288; OOP usage 121,782,272 | main 5,368,709,120; OOP 134,217,728 | 0 within each ledger; aggregate exceeded 5 GiB because two ledgers existed | Sim | OS background-task host; independent 128 MiB OOP ledger, not a single-process >5 GiB quota |
| T4 | Foreground → Dev Home → foreground; limit/lifecycle handlers installed | 0 (transition-only first pass) | Probe became unresponsive while background; resumed as same process; `LeavingBackground=1`; no `AppMemoryUsageLimitChanging`; quota unchanged | no error | 33,861,632 before; 33,910,784 after resume | 5,368,709,120 / 5,368,709,120 | 0 | Sim | No observed limit drop; transition did not enter a lower-limit window |
| T5 | CLR unavailable as executable package-owned process; .NET host installed but no UWP workload/helper activation | N/A | **Blind spot:** no CLR workload executed on target; cannot measure server GC, hard limit, RetainVM, GCLargePages or gen0 size | no OS denial measured | N/A | 5,368,709,120 baseline | N/A | N/A | Instrumentation blind spot, not OS block |
| T6 | Visual Studio 2026 external UWP remote debugger, `debugger=true` | Recovery up to 8,589,934,592 requested; HeapAlloc up to 8,589,934,592 | Both paths held 5,100,273,664 bytes; next 256 MiB failed. Limit/expected remained 5,368,709,120. `AppMemoryUsageLevel` stayed 0 at peak, unlike tile-launch level 1/2. Release/retry of 536,870,912 succeeded. | Virtual 1455 / `0x800705AF`; heap 8 / `0x80070008` | recovery 34,549,760 -> 5,144,776,704; heap 34,258,944 -> 5,144,621,056; final ~34 MiB | 5,368,709,120 / 5,368,709,120 | 0 | Sim | External debugger masks pressure-level reporting, but did not raise the commit ceiling on this build |
| T7 | `IsProcessInJob`, multi-module job export discovery, `GlobalMemoryStatusEx`, ETW exports, Device Portal traces | 0 | `IsProcessInJob=true`; `QueryInformationJobObject` is exported by `kernel32.dll` and `api-ms-win-core-job-l2-1-0.dll`, but the process has no current-job handle; ETW start export absent; Portal ETW/WPR routes 404 | job handle unavailable; `job_query_error=6` `ERROR_INVALID_HANDLE`; StartTrace export 127; HTTP 404 | guest totals exact 5,368,709,120 physical/pagefile | 5,368,709,120 / unchanged | N/A | Sim | Job, Resource Manager and hypervisor remain compatible candidates; export discovery eliminated “API absent” but not the missing-handle blind spot |

## Verdict

**Teto não excedido no estado deployable medido.** No Xbox Dev Mode Game state measured — tile-launched, debugger false, OS `10.0.26100.9691` — did any legitimate route sustain more than `5,368,709,120` bytes of private commit. The last private success was 5,100,273,664 bytes and the next 256 MiB request failed with 1455; freeing 536,870,912 bytes allowed exact reallocation.

This value is the **effective foreground-process ceiling observed for that state**. A real OOP `backgroundTaskHost.exe` held 121,782,272 bytes under a distinct 134,217,728-byte limit, producing 5,266,370,560 bytes across two simultaneous processes. That is an aggregate result, not a single-process quota exception. Exact internal attribution — job object, Resource Manager, or hypervisor partition — remains unobserved. All three candidates are compatible with the current data and none was eliminated. This result does not establish architecture-wide impossibility for unmeasured CLR variants, other OOP host classes, or privileged platform states. The external-debugger state was separately measured and did not raise the ceiling.

The audit did observe legitimate **above-limit addressable/streamed file-backed datasets**: 8,589,934,592 bytes could be mapped through a rolling 256 MiB window, and 2,147,483,648 bytes of dirty file data could be written/read while private commit was exhausted. This is evidence about accounting and working-set composition, not refutation of the private committed-memory ceiling.

## Block map by layer

| Layer | Mechanism observed | Last success before block | Block evidence | Attribution confidence |
| --- | --- | --- | --- | --- |
| Native allocator | process heap returns failure at same usage ceiling as direct VM | 5,100,273,664 private bytes | `HeapAlloc` 8; `VirtualAllocFromApp` 1455 | High for shared enforcement; low for named internal service |
| OS VM/accounting | commit/pagefile and GPU resources consume scarce guest capacity | 5,100,273,664 private; 4,362,076,160 GPU upload | 1455 / `0x8007000E`; guest 5,368,709,120 physical/pagefile | High |
| File-backed VM | fixed simultaneous view stopped earlier; rolling access streamed 8 GiB | 1,048,576,000 simultaneous; 8,589,934,592 over time | fixed view error 8; rolling complete, flat usage | High for measured route, no internal cache policy attribution |
| Process activation / OOP task | package-declared OOP background task ran in `backgroundTaskHost.exe` with its own 134,217,728-byte ledger | 121,782,272 OOP usage plus 5,144,588,288 main usage | both processes healthy; main next 256 MiB failed 1455 | High: the aggregate exceeded 5 GiB, but each process remained within a distinct observed limit |
| External debugger | Visual Studio attached to foreground process | 5,100,273,664 private bytes | same VirtualAlloc 1455 and HeapAlloc 8; limit unchanged | High for this build/state; debugger masked usage-level reporting but did not lift commit ceiling |
| Hypervisor/Resource Manager | no decision event exposed | guest totals visible | ETW/WPR 404; `StartTraceW` absent; job query 127 | No internal layer attribution |

## Iterations that changed the instrument

| Iteration | Harness change | Cell enabled | Measurement result |
| --- | --- | --- | --- |
| 1, 0.1.0.24 | Added exact-byte commit recovery route and release/retry | T1 | 5,100,273,664 held; release/retry 536,870,912 succeeded; limit unchanged; process survived |
| 2, 0.1.0.25 | Added VirtualAlloc/HeapAlloc allocator matrix | T2 | same ceiling; no unaccounted delta; error 1455 versus 8 |
| 3, 0.1.0.26 | Added lifecycle and limit-change counters | T4 | resume observed, no limit event, limit unchanged |
| 4, 0.1.0.27 | Added package-child DEBUG_ONLY_THIS_PROCESS probe | T6 | process creation API unavailable, 127 |
| 5a, 0.1.0.28 | Added full-trust helper executable/extension and ABI launcher | T3 activation control | launcher completed S_OK, no helper PID/marker; this path did not execute a process |
| 5b, 0.1.0.29 | Added second Application path and explicit AUMID launch | T3 activation control | explicit `!Helper` launch returned Device Portal `0x8D160120`; not evidence about multi-process quota |
| 5c, 0.1.0.31–0.1.0.32 | Added real OOP WinRT background task via `ApplicationTrigger` | T3 quota/accounting | `backgroundTaskHost.exe` PID 7,140; limit 134,217,728, usage 121,782,272. Main usage 5,144,588,288 concurrently; aggregate 5,266,370,560. Both limits remained unchanged and each process survived. |
| 6, 0.1.0.29 | Inventoried local .NET/UWP toolchain; attempted only paths package-executable | T5 | no CLR workload available on target; blind spot |
| 7, 0.1.0.30 | Added job/global-memory/ETW export observability and queried Portal traces | T7 | in-job=true; ETW/WPR Portal routes 404; guest total exact 5,368,709,120 |
| 8, 0.1.0.34 | Resolved job APIs across `kernelbase`, `kernel32`, and job API sets; marked missing job handle explicitly | T7 attribution | `QueryInformationJobObject` exists in `kernel32.dll` and job-l2 API set. Current job handle is unavailable, so limits remain unmeasured rather than falsely zero. `NtQueryInformationProcess` export is present, but its public SDK surface does not name a job-object class. |

## Blind spots and capability needed to resolve them

1. **Other OOP architectures:** the supported `ApplicationTrigger` background-task host was measured and had a 134,217,728-byte limit. Other OOP activation classes, broker/app-service hosts, and authorized entitlement variants remain untested; they must not be assumed to inherit or add the same ledger.
2. **External debugger resolved for this build/state:** Visual Studio 2026 attached to PID 6,352 and `/api/health` reported `debugger=true`. `AppMemoryUsageLimit` and `ExpectedAppMemoryUsageLimit` remained 5,368,709,120 bytes; VirtualAlloc and HeapAlloc both held 5,100,273,664 bytes and then failed at 1455/8. The observed debugger effect was that `AppMemoryUsageLevel` stayed 0 at peak. No higher deployable or debugger-attached commit ceiling was found.
3. **CLR/GC:** no package-owned CLR process was executable through the tested activation path and no UWP workload was installed. A tested .NET UWP/self-contained component that Xbox accepts and exposes via HTTP/IPC would resolve T5.
4. **Quota decision trace:** ETW/WPR endpoints returned 404 and user-mode trace exports were absent. A sanctioned kernel/user trace provider collection mechanism or official event provider manifest is needed to name the denying service/job/Resource Manager event.
5. **Job-limit query:** `IsProcessInJob` succeeded and returned true. The 0.1.0.34 resolver found `QueryInformationJobObject` in `kernel32.dll` and `api-ms-win-core-job-l2-1-0.dll`, so the API itself is not absent. The remaining blocker is observability: the current process does not expose a handle to its containing job (`job_handle_available=false`), and the route therefore classifies an attempted query as `ERROR_INVALID_HANDLE=6` rather than treating zero-initialized limits as “no limit.” A supported job-query broker, more privileged diagnostic process, or official dump/trace of the effective job limits would eliminate or confirm `ProcessMemoryLimit` / `JobMemoryLimit`.
6. **Hypervisor topology:** `GlobalMemoryStatusEx` establishes the 5,368,709,120-byte guest-visible pool, not the internal partition name or reservation graph. Trusted partition telemetry/kernel debug would be required for that attribution.
7. **GPU physical provenance:** DXGI/usage and allocation failure were observed, but exact GPU residency attribution and file-cache pages are not exposed per allocation. DXGI residency counters synchronized to `GetProcessMemoryInfo` plus driver/provider traces would improve attribution.

## Collateral findings

- `HeapAlloc` and direct `VirtualAllocFromApp` reached the same exact ceiling but translated failure differently (8 versus 1455).
- A 512 MiB release immediately restored enough capacity for an exact 512 MiB touched reallocation; the limit did not move and `AppMemoryUsageLimitChanging` did not fire during commit pressure.
- `MEM_LARGE_PAGES` failed with privilege-not-held (1314).
- In the external-debugger state, `AppMemoryUsageLevel` remained 0 at approximately 5.144 GiB usage; the debugger changed pressure-level reporting but not allocation capacity or the reported limit.
- The app can represent/stream file data larger than 5 GiB without claiming equivalent private resident commit.
- A normal Game-mode foreground/background transition on this Xbox did not lower the reported limit, produce a limit-changing event, or enter the requested temporary-higher/lower window.
- The process is in a Windows job, but membership alone did not reveal or prove a job memory limit; the job query API was unavailable.

## Reproduction (current instrument)

```powershell
python harness/mcp/xbox_probe_mcp.py health
python harness/mcp/xbox_probe_mcp.py memory-info
python harness/mcp/xbox_probe_mcp.py memory-recovery --step 256 --max 6144 --release 512
python harness/mcp/xbox_probe_mcp.py memory-allocator-matrix --allocator virtualalloc --step 256 --max 6144
python harness/mcp/xbox_probe_mcp.py memory-allocator-matrix --allocator heapalloc --step 256 --max 6144
python harness/mcp/xbox_probe_mcp.py memory-combined --d3d-solo --private-mb 4096 --file-mb 1024 --d3d-max-mb 6144 --d3d-step-mb 64
python harness/mcp/xbox_probe_mcp.py memory-x --test commit --file-mb 2048
python harness/mcp/xbox_probe_mcp.py lifecycle
python harness/mcp/xbox_probe_mcp.py debugger-boundary
python harness/mcp/xbox_probe_mcp.py helper-launch --group-id XboxProbeHelper
python harness/mcp/xbox_probe_mcp.py oop-background
python harness/mcp/xbox_probe_mcp.py system-observability
```
