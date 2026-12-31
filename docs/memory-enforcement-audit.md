# Xbox Dev Mode Memory Enforcement Audit

**Status:** evidence-backed audit with live verification on a retail Xbox Series X on 2026-12-31.

## Evidence convention

- **(a) Documented/declared:** Microsoft-facing API/manifest/portal behavior represented in the repository's documentation. No claim here is converted into an official citation merely because the API exists.
- **(b) Observable:** directly measured in the console or inspectable in repository source. The principal run is [2026-12-31-memory-enforcement-live-audit.md](experiments/2026-12-31-memory-enforcement-live-audit.md).
- **(c) Inference/open:** a hypothesis requiring a named experiment or artifact. “Not confirmed” is intentional where the repository has no evidence for a service, GUID, flag, or database.

## Executive finding

The nominal 5 GB boundary is not one Windows primitive. On the tested console it is a **stacked policy/accounting/partition boundary**:

1. Package/Dev Home classification selects an effective application profile (1,024 MB App, 3,328 MB HEVC-only App, or 5,120 MB Game in the controlled repository runs).
2. `Windows.System.MemoryManager` exposes and enforces that effective application view, and refuses a request to raise it.
3. Private CPU commit and D3D12 allocations consume the same scarce pool; the process fails cleanly at commit exhaustion.
4. The process-visible guest reports exactly 5,120 MB physical/pagefile capacity in Game mode, while virtual address reservation is much larger.
5. File-backed data is accounted differently and can be streamed beyond the nominal resident capacity. This increases effective data footprint, not physical private commit.

**Central distinction:** the 5 GB *effective profile* and 1/3.25 GB profile selection are product-policy decisions; the inability of that UWP guest to obtain more private commit is an architectural resource-partition/commit reality on the tested build. No sanctioned API demonstrated a way to change the latter. The evidence does **not** yet prove which internal service/RPC applies the former.

---

# Axis A — Where the limit is actually applied

## A1. Mechanism map

| Layer | Component/module | Mechanism/API/flag/service | What it controls | Device verification | Category |
| --- | --- | --- | --- | --- | --- |
| Package declaration | MSIX `Package.appxmanifest.in` | Restricted capability `expandedResources` | Makes expanded-resource policy available to the app; it is not sufficient evidence of Game classification by itself | `harness/xbox-probe/Package.appxmanifest.in:33-44`; compare build variant with `HasExpandedResources` | (b) |
| Dev Mode classification | Device Portal `/ext/settings`, Dev Home App type | `[Preferences] DefaultUWPContentTypeToGame` and per-title override | Defaults newly installed UWP content to Game or App profile; the setting requires reboot | `docs/device-portal-api.md:100-109`; `devmode-limitations.md:302-337` | (b) |
| UWP runtime telemetry | `Windows.System.MemoryManager` / `memoryManager.dll` runtime activation | `AppMemoryUsage`, `AppMemoryUsageLimit`, `ExpectedAppMemoryUsageLimit`, `AppMemoryUsageLevel`, `TrySetAppMemoryUsageLimit` | Exposes effective application accounting and pressure; accepts no tested request above the profile | `memory-info`, `memory-limit`; source `harness/xbox-probe/src/main.cpp:87-99,136-145` | (b) |
| Expanded-resource check | `expandedresources.h` API | `HasExpandedResources(BOOL*)` | Reads whether this package has the restricted expanded-resources state | Source `main.cpp:95-98`; current live `hr=0`, value `true` | (b) |
| Xbox-specific telemetry | `Windows.Xbox.ApplicationModel.ApplicationResources` | private-ABI interface GUID `dd36a017-b640-45f7-a023-1615cf098923`, method `GetExtendedMemoryInfo` | Would expose app/extended usage/limit if authorized | Activation and QI succeeded; call returned `E_ACCESSDENIED` (`0x80070005`); `main.cpp:50-60,101-133` | (b) |
| Windows VM commit | `VirtualAllocFromApp`, `CreateFileMappingFromApp`, `MapViewOfFileFromApp` | `MEM_COMMIT`, pagefile-backed section, committed views | Refuses new backing when private commit is exhausted | Live failures `1455`; file mapping failure `8`; `memory_sweep` | (b) |
| Guest memory visibility | `kernelbase.dll!GlobalMemoryStatusEx`, `GetSystemInfo` | physical/pagefile/virtual totals | Reports 5120 MB physical/pagefile-equivalent capacity and 128 TB-class VA | Live `memory-info` | (b) |
| GPU resident accounting | `SraKmd_arden` via D3D12/DXGI | DEFAULT/UPLOAD heaps and UMA memory budgets | CPU and GPU allocations compete for application commit on this build; a separate non-local pool was not observed | `docs/experiments/2026-12-30-container-isolation-audit.md:14-35`; D3D12 live probe | (b) |
| SystemOS diagnostics | Device Portal `/api/resourcemanager/systemperf` and `/processes` | System totals and process PageFile/WorkingSet fields | Observability of the host/other boundary, not an in-process proof of the UWP quota assignment | `wdp-processes`, `docs/device-portal-api.md:62-64` | (b) |
| Application resource policy authority | Unknown service/policy broker | **No exact module, RPC interface, registry path, database, or GUID confirmed** | Candidate layer selecting package profile; not proven independently of runtime/activation policy | Search package databases, service imports/strings and traces; see A3 hypotheses | (c), not confirmed |
| Windows job object/silo | Process in a job/silo is plausible but not demonstrated as the memory cause | Job memory limits not measured; no exact flag/structure validated | A job membership result alone would not establish the 5 GB source | Inspect job-limit query, if sanctioned, and compare with independent profile toggles | (c), not confirmed |

### Policy versus architecture

- **Policy:** choosing 1,024 vs 3,328 vs 5,120 MB; `DefaultUWPContentTypeToGame`; `expandedResources`; `hevcPlayback`.
- **Architecture/commit:** on the tested Game profile, physical/pagefile visibility is 5,120 MB and private allocations fail at exhaustion. `TrySet...` cannot create backing unavailable to that guest.
- **Accounting boundary:** file-backed views are not equivalent to the private-commit quota.

## A2. Profile association and persistence

**Known (b):** the profile input is distributed across manifest capability and Dev Mode classification. A package without `expandedResources` can still report 5,120 MB when Dev Home defaults UWP content to Game; a package reidentity can require a fresh per-title classification (`docs/devmode-limitations.md:302-337`). `hevcPlayback` yielded 3,328 MB only in controlled App-mode conditions.

**Not confirmed (c):** the authoritative persistence path. There is no repository evidence for a named registry key, package database table, signed policy blob, or internal service endpoint storing that association. Dev Portal settings and package identity are observable inputs, not proof of storage.

### Risk of a misleading audit

Do not infer a job-object quota from `AppMemoryUsageLimit`, and do not infer a separate 5 GB process job from `GlobalMemoryStatusEx`. The first is application accounting; the second is process-visible guest capacity. Their correlated ceiling does not identify their implementation.

## A3. Testable hypotheses

| # | Assertion | Observable prediction | Minimum experiment | Refutation criterion |
| --- | --- | --- | --- | --- |
| A-H1 | Profile classification, not `expandedResources` alone, selects the nominal limit | Holding package/manifest constant while changing only App/Game classification changes limit 1024↔5120 | Fresh package family; record `Expected`, `AppMemoryUsageLimit`, `HasExpandedResources`; reboot and tile launch | Identical classification after a controlled relaunch leaves both limits unchanged while another input is shown to differ |
| A-H2 | A Windows job limit is the direct 5 GB allocator | Query job limits during each profile and see a process-job memory limit equal 5/1/3.25 GB | Add sanctioned query-only probe; compare App/Game/HEVC; record job handle and all limit flags | No matching job limit, or commit ceiling remains after job control is shown inactive |
| A-H3 | A policy broker assigns a profile at activation, not package install | Same installed package changes profile on the next launch without reinstalling when Dev Home classification changes | Toggle per-title classification, terminate, relaunch, capture limits | Only reinstall/package recataloging changes effective profile |
| A-H4 | Extended-memory call is blocked at capability/identity authorization | A legitimately entitled package identity gets nonzero extended limit while current package gets `E_ACCESSDENIED` | Controlled package matrix with documented Xbox entitlement; no identity spoofing bypass | Same HRESULT despite entitlement delta, with interface reachable |

## A4. Risks and limits

- Legitimate: manifest capabilities, Dev Home/Device Portal classification, Win32/WinRT diagnostics, package install through supported Dev Mode flows.
- Integrity/ToS risk: editing policy databases, patching enforcement services/binaries, forging entitlements/signatures, or attaching to protected system components to force a profile.
- Gray area: dynamically calling exported-but-undocumented user-mode APIs is engineering-relevant, but it is not evidence of a supported contract and can break across OS builds.

## A5. Open questions

1. Which package/application state field distinguishes “App” from “Game”? Capture an install delta and activation trace across one controlled classification toggle.
2. Is that state signed with the package, or is it host/catalog metadata? Compare package hash/manifest to profile before/after toggle.
3. Which process/service calls the activation interfaces? A sanctioned process trace and ETW session, if available, is required; the public Device Portal ETW routes returned 404 on this build.

---

# Axis B — Policy versus architecture

## B1. Mechanism map

| Layer | Component/module | Mechanism | Controls | Device verification | Category |
| --- | --- | --- | --- | --- | --- |
| Retail/Creators/Game labeling | Xbox/Dev Mode profile selection | App/Game classification, `expandedResources` | 1 GB/5 GB effective resource budget in Dev Mode tests | Controlled matrix `docs/devmode-limitations.md:323-337` | (b) |
| Foreground media profile | `hevcPlayback` restricted capability | HEVC App-mode profile | `3328 MB` in controlled App-mode test, not additive in Game mode | `devmode-limitations.md:323-337`; rebuild matrix required | (b) |
| Hypervisor/guest | Process-visible UWP VM | `GlobalMemoryStatusEx` physical/pagefile totals; `NumberOfPhysicalPages` prior deep probe | Physical-equivalent memory exposed to the guest | Live total `5120 MB`; prior `1310720×4096`, `memory-architecture.md:52-74` | (b) |
| Per-process commit | Windows memory manager | `VirtualAllocFromApp(MEM_COMMIT)`, backing sections, `1455` | Private committed bytes | 2026-12-31 live audit | (b) |
| VM system versus system store | SystemOS/Device Portal | `systemperf` counters | Host diagnostics | Current output differs from in-process UWP totals; provenance must be retained | (b) |
| Full-title/System-app profile | **No name/ID exposed in this repository** | — | Whether Dev Mode can obtain a retail/full-resource guest | Not proven; requires authorized entitlement or API publication | (c) |
| Dev Mode separate VM | Plausible partition distinction | — | Retail vs Dev Mode placement and independent budgets | No direct hypervisor partition topology exposed | (c) |

## B2. Testable hypotheses

| # | Assertion | Prediction | Minimum experiment | Refutation criterion |
| --- | --- | --- | --- | --- |
| B-H1 | Game/App is policy layered over a 5 GB-capable UWP guest | Game sees 5 GB; App sees 1 GB despite the same build/hardware; host physical total remains constant | Same console, same binary family, classification-only variants; record guest physical/commit totals | App/HEVC also reduce process-visible physical pages, suggesting partition re-provisioning rather than only per-app policy |
| B-H2 | HEVC profile is not additive | Adding HEVC in Game mode remains 5,120 MB; in App mode it is 3,328 MB | Four clean variants: App, App+HEVC, Game, Game+HEVC | Game+HEVC exceeds 5,120 MB or changes `Expected` additively |
| B-H3 | Debugger mask is activation-context policy, not extra physical RAM | F5 exposes higher App-mode usable/kill threshold but not a larger guest physical count | Matrix under VS debugger and tile launch; capture `IsDebuggerPresent`, physical, commit, usage and outcome | Debugger launch changes physical pages or exposes a genuinely different commit backing |
| B-H4 | Dev Mode cannot select full retail-title budget through ordinary UWP packaging | Every allowed capability/identity combination remains among known App/HEVC/Game profiles | Capability matrix with valid package signing and no spoofing | Documented Dev Mode packaging path produces a distinct stable profile above 5 GB |

## B3. Risks and limits

- Legitimate policy selection: use the Dev Home App-type control and documented package capabilities.
- Not established/likely prohibited: representing a UWP as a retail title by forging identity/signature or editing platform policy storage.
- A debugger difference must be treated as a test-environment mask until both tile and debug launches are checked.

## B4. Open questions

- Series S comparison is absent. Repeat the identical `memory-info`, commit, D3D12, map-view and pager matrix.
- Retail-era/full-title profiles require an authorized development title or Microsoft evidence; the public Dev Mode package alone cannot answer this.
- Hypervisor topology needs either official architecture documentation or trusted system telemetry with partition identifiers. Process-visible 5 GB alone is insufficient to name “SystemOS” and “EraOS” partitions definitively.

---

# Axis C — Observability and instrumentation

## C1. Mechanism map

| Layer | Component/module | Mechanism/API | What is observable | Verification | Category |
| --- | --- | --- | --- | --- | --- |
| App accounting | `Windows.System.MemoryManager` | `AppMemoryUsage`, `AppMemoryUsageLimit`, `ExpectedAppMemoryUsageLimit`, `AppMemoryUsageLevel` | Effective app usage/profile/pressure | Harness `/api/probe/memory/info` | (b) |
| Extended Xbox accounting | `Windows.Xbox.ApplicationModel.ApplicationResources` | IID `dd36a017-b640-45f7-a023-1615cf098923`, `GetExtendedMemoryInfo` | Four fields: app usage/limit and extended usage/limit | Current package denied with `0x80070005`; interface names alone do not grant use | (b) |
| Kernel memory | `GlobalMemoryStatusEx`, performance info | Commit/physical/virtual totals and process info | Failure precursor and guest capacity | `memory-info`, `memory-x --test vm/commit` | (b) |
| Package input | `HasExpandedResources` | `expandedresources.h` | Restricted capability state only, not classification alone | Live value `true` | (b) |
| Device Portal | `/api/resourcemanager/processes`, `/systemperf` | Process and system counters | Host-side working set, pagefile, commit, GPU engines | `wdp-processes`; cite endpoint origin in every report | (b) |
| Win32 failure status | `GetLastError` | `1455`, `8`, `1314` | Commit exhaustion, map-memory failure, privilege denial | Live controlled sweeps with SEH/recovery | (b) |
| D3D12 | `IDXGIAdapter3::QueryVideoMemoryInfo` | local/non-local budget/current usage/residency | GPU-side view, but not the sole accounting source | `docs/experiments/2026-12-30-container-isolation-audit.md:24-35` | (b) |
| ETW quota audit | Unknown/not exposed | — | No decision reason, actor or profile-selection trace was captured | ETW/WPR Device Portal routes 404 on tested build; `device-portal-api.md:90-93` | (c), open |
| WPA/xperf | Tooling outside AppContainer or on a development PC | Potential trace consumer if a provider/collection path is available | No verified provider or GUID | Do not claim a provider name without collection proof | (c), open |

## C2. Testable hypotheses

| # | Assertion | Prediction | Minimum experiment | Refutation criterion |
| --- | --- | --- | --- | --- |
| C-H1 | `AppMemoryUsageLevel=0/1/2` is an early pressure indicator, not a detailed quota cause | Levels correlate with usage thresholds but do not distinguish commit, GPU or file-cache source | Timestamp synchronized allocator/GPU/map phases; sample each API every 16-64 MB | A deterministic distinct event identifies the exact component/reason |
| C-H2 | A quota-decision trace exists but is not exposed by Device Portal | Offline ETW/WPR provider discovery or sanctioned debugger trace contains profile names and deny reason | Enumerate providers/strings, start a focused session through an authorized desktop tool | No provider; or events only report allocations after failure, not decision cause |
| C-H3 | `GetExtendedMemoryInfo` is identity/capability gated | Access result changes under a valid extension/memory entitlement | Authorized package matrix; no entitlement forgery | Same access denial and null limit across a Microsoft-validated entitled package |

## C3. Risks and limits

- Reading logs, counters, APIs, exports and traces is legitimate defensive observability.
- Dumping or modifying protected system processes and disabling signing/attestation is not required and crosses the scope.
- ETW provider names/GUIDs must not be invented. Collect them from the target build or official symbols/manifests.

## C4. Open questions

- Does allocation failure have an event/log beyond Win32 `GetLastError`? Required artifact: focused kernel/user ETW trace correlated with `1455` and `8`.
- Can `Windows.System.Diagnostics` or Device Portal WER expose quota termination reason? A controlled forced-OOM crash capture is needed, but avoid making the console unrecoverable.
- Which system counters explain modified file cache pressure while `AppMemoryUsage` remains flat?

---

# Axis D — Legitimate paths above the nominal ceiling

## D1. Mechanism map

| Path/layer | Component/API | Effect above nominal | Accounting caveat | Device verification | Category |
| --- | --- | --- | --- | --- | --- |
| Reclassification | Dev Home App type / `DefaultUWPContentTypeToGame`, manifest capabilities | Moves 1 GB App to 5 GB Game; HEVC App to 3.25 GB | Policy profile, not extra private commit above its selected ceiling | Controlled repository matrix | (b) |
| Runtime limit increase | `TrySetAppMemoryUsageLimit` | No rise demonstrated | 6 GB request rejected at 5,120 MB live | `memory-limit` | (b) |
| Large virtual address space | `VirtualAllocFromApp(MEM_RESERVE)` | 32 GB live; useful for pagers/guest address spaces | Reservation consumes VA, not physical commit | Live reserve sweep | (b) |
| Demand paging/pager | `VirtualFree(MEM_DECOMMIT)`, write-watch/VEH | 8 GB flat VA serviced with a 4 MB resident window in live test | Application owns durability/compression/pinning design; resident commit remains bounded | `memory-pager` live | (b) |
| Rolling disk mapping | file-backed `CreateFileMappingFromApp` + `MapViewOfFileFromApp` | 8 GB streamed live with flat `AppMemoryUsage` | One mapped dataset window at a time; throughput and cache eviction apply | Live rolling file map | (b) |
| Dirty file page backing | modified file-backed views | 2 GB written/read at private commit ceiling | Not “free RAM”; storage, cache and writeback constraints remain | `memory-x commit` live | (b) |
| Placeholders/aliasing | `VirtualAlloc2FromApp`, `MapViewOfFile3FromApp`, `MEM_REPLACE_PLACEHOLDER` | Allows dedup/mirrors across VA | Mapping metadata and mapping constraints still cost resources | Live alias `0xDEADBEEF`; 4 GB alias test in prior log | (b) |
| D3D12 memory | DEFAULT/UPLOAD resources | GPU workloads are possible up to driver/app allocation failures | Counts against the same scarce pool in measured same-build tests; not independent “VRAM” | Container audit and baseline | (b) |
| Multi-process/package components | Potential background/OOP process | Could have separate process accounting if platform permits it | Shared package/VM system totals and activation policy not established; do not assume additive quotas | Requires package/process matrix | (c), not confirmed |
| Named sections/shared mappings | Win32 section APIs | Can share backing across processes conceptually | Cross-process UWP access, copy-on-write, and quota charging were not tested | Requires two-process sanctioned package | (c) |
| CLR/GC tuning | `GCHeapHardLimit`, `RetainVM`, server GC, `GCLargePages` | Can change CLR allocation pattern and fragmentation, not the Xbox guest ceiling | No .NET workload in this harness; Xbox applicability is unknown | Requires a controlled .NET UWP package and runtimeconfig matrix | (c) |

### Key interpretation

An application can represent or stream data beyond 5 GB. It cannot thereby claim more than 5 GB of independently resident private backing. Distinguish:

- **Addressable bytes:** reserve, placeholders and mapped files.
- **Committed bytes:** private commit and pagefile-backed sections; measured as scarce.
- **Resident bytes:** OS-visible working set can fluctuate, and `AppMemoryUsage` alone is incomplete.
- **File-backed bytes:** storage capacity accessed through a limited set of active views/cache.

## D2. Runtime negotiation and pressure

`TrySetAppMemoryUsageLimit` rejected 6 GB. No live `AppMemoryUsageLimitChanging` event was implemented in the probe, so the audit cannot claim negotiation behavior. The documented WinRT `MemoryManager` pressure state exists; `AppMemoryUsageLevel` is observable, but there is no measured API path that raises Game mode above 5,120 MB.

For extended-memory access, `ApplicationResources.GetExtendedMemoryInfo` is present but denied. Presence proves only that the system class/interface exists; it does not prove a Dev Mode package can reserve it.

## D3. Testable hypotheses

| # | Assertion | Prediction | Minimum experiment | Refutation criterion |
| --- | --- | --- | --- | --- |
| D-H1 | OOP child processes receive additive quotas | Two helpers each commit near their own limit while aggregate guest commit exceeds 5,120 MB | Supported two-process package with a tiny broker and separate allocation sweeps | Second process competes for the same 5,120 MB and aggregate stops near the ceiling |
| D-H2 | Background task uses a separate quota | Same package can hold foreground 5 GB plus background 1 GB | Supported activation type and synchronized counters; no undocumented service | Child/background is suspended or aggregate commit remains bounded |
| D-H3 | Shared section backing is charged once, while each process mapping retains metadata | Two processes sharing one committed section report lower aggregate private commit than two copies | Two-process matrix using AppContainer-safe section ACLs | Sharing fails or aggregate commit is charged twice |
| D-H4 | GC hard limits only cap managed allocation and cannot increase platform limit | CLR variants differ in peak/fragmentation but all fail at the same platform commit ceiling | Four runtimeconfig builds with 1-5 GB heap workload | A documented setting changes `MemoryManager`/guest ceiling to a larger value |
| D-H5 | `RetainVM`/large-page settings are ignored on Xbox | VA reservation after GC differs little/no host-specific behavior; large pages remain privilege-blocked | .NET runtimeconfig A/B; collect `/proc` equivalent and `GetProcessMemoryInfo` | Reproducible platform-specific reservation/large-page behavior appears |

## D4. Risks and limits

- Legitimate: compression/paging in package code, file mapping, placeholder aliases, decommit, supported package reclassification, documented restricted capabilities.
- ToS/integrity risk: forging a full-game identity, patching the resource policy broker, manipulating system policy storage, or bypassing entitlement checks.
- Engineering risk: pagers handling D3D DMA/pinned buffers, exception-handler reentrancy, page-fault latency, storage write endurance and dirty-data durability. A paged CPU guest arena is not equivalent to GPU-accessible resident memory.

## D5. Open questions

- Is a background task or OOP broker permitted for a Dev Mode Game package, and what is the aggregate package/VM budget?
- Is the 1,024 MB simultaneous view failure specific to the current mapping route, or a bytes-of-mapped-views counter? The prior `SEC_RESERVE` test mapped 8 GB without failure, so the binding condition needs a backing/commit matrix.
- Can authorized extended-memory information be obtained by an eligible Dev Mode title, and what signing/entitlement check occurs?

---

# Axis E — Failure points and documentation gaps

## E1. Mechanism/failure map

| Failure/omission | Mechanism or observable | Distinguish it from | Device verification | Category |
| --- | --- | --- | --- | --- |
| Private commit denial | `VirtualAllocFromApp` + `1455 ERROR_COMMITMENT_LIMIT` | Classic code path OOM inside heap; `malloc` may translate it to null | Live 4,864 MB at 256 MB steps; deep test 5,056 MB | (b) |
| View/mapping denial | `MapViewOfFileFromApp` + `8 ERROR_NOT_ENOUGH_MEMORY` | Commit denial `1455`, invalid address `487` | Live at 1,024 MB simultaneous committed/file-backed views | (b) |
| Privilege denial | MEM_LARGE_PAGES + `1314 ERROR_PRIVILEGE_NOT_HELD` | Architecture unsupported vs entitlement unavailable | Live large-page failure | (b) |
| Extended-memory access denial | `GetExtendedMemoryInfo` + `0x80070005` | Interface absent (`0x80040154`) or method failure | Activation/QI succeeded; method denied | (b) |
| Limit request rejected | `TrySet...` returns false, limit unchanged | Allocation failure or transient pressure | Live 6 GB request, 5,120 unchanged | (b) |
| GPU allocation failure | D3D12/HRESULT, DXGI memory info, shared pool | Host-system GPU memory or CPU commit failure | Prior combined 6,080 MB peak and `0x8007000E` after GPU phase | (b) |
| “1.3 GB reported” | Not reproduced in this live 2026-12-31 run | True profile vs transient `AppMemoryUsage` vs debugger classification | Current baseline 5,120; HEVC controlled 3,328; do not use unsourced 1.3 GB as a hard limit | (b)/(c) |
| GPU/driver/broker blind spots | Device Portal metrics do not explain all private policy/accounting | Process working set and API usage | Synchronized SystemOS + in-app sampling required | (c), open |
| No quota-decision log | Device Portal ETW/WPR unavailable on tested build | No log exposed vs no event generated | `/api/etw/*` and `/api/wpr/*` returned 404 previously | (b)/(c) |

## E2. Contradictions and reconciliation

1. **5 GB nominal vs lower app reports:** `AppMemoryUsage` is current accounting, not a ceiling. Profile can be 5,120 while current usage is 32 MB. A debugger or App/HEVC classification can yield a different effective limit. Always capture `limit`, `expected_limit`, `HasExpandedResources`, classification, debugger state and OS build together.
2. **5 GB limit vs >5 GB live dataset:** a rolling file view or pager preserves a small resident window, so addressable/streamed bytes can exceed 5 GB. This is not a contradiction if commit, resident, mapped and file-backed storage are separated.
3. **5 GB vs 1,024 MB mapped views:** separate simultaneous-view accounting can fail earlier than the total address space permits; `SEC_RESERVE` observations require distinguishing committed, file-backed, and placeholder view types.
4. **UMA/GPU “512 MB dedicated”:** DXGI labels are not independent additive VRAM proof on a unified-memory console. The tested CPU/GPU competition is the stronger allocator evidence.

## E3. Hypotheses testable by future runs

| # | Assertion | Prediction | Minimum experiment | Refutation criterion |
| --- | --- | --- | --- | --- |
| E-H1 | `1455` identifies system/private commit exhaustion reliably | Fails at a global in-app commit threshold; freeing private pages permits immediate retry | Commit to failure, decommit 256 MB, retry one step | Failure remains after measurable commit is reclaimed |
| E-H2 | `8` on map is a view policy limit, not physical fragmentation | Same byte count fails with different step/address layout while VA remains abundant | 4/64/128/256 MB steps, committed vs file-backed vs SEC_RESERVE, fresh/reused addresses | Failure position tracks VA fragmentation rather than bytes/type |
| E-H3 | WER records no useful quota reason | Dumps/logs identify allocator exception/status but no Resource Manager policy event | Controlled OOM and immediate WER collection | Event/report names a profile service, reason and policy input |

## E4. Risks and limits

- Repeated intentional OOM can terminate the app and, under poor recovery, the test session. The harness handles `1455` and releases allocations; each run ended healthy at level 0.
- Avoid using a memory failure as proof of a security bypass. It characterizes accounting and the failure path.
- Do not publish device identifiers/serials from Device Portal; the live audit intentionally omits those fields.

## E5. Open questions

- What exact event/HRESULT accompanies an OS-initiated kill rather than a checked allocation failure?
- Is quota selection auditable in package registration, activation, or kernel memory-management events?
- How much host/driver/broker memory is hidden from `AppMemoryUsage`, and which of it shares the 5 GB guest physical pool?
- Do file-cache pages outside `AppMemoryUsage` eventually cause eviction/trim events, and where are they observable?

---

# Prioritized follow-up plan

1. **Profile matrix:** clean package families for App, App+HEVC, Game, Game+HEVC; tile and debugger; expected/actual/HasExpandedResources; no identity spoofing.
2. **Commit attribution:** sample `MemoryManager`, commit, process memory, DXGI and Device Portal `systemperf` in one timeline during private/GPU/file phases.
3. **Two-process package:** foreground + broker/background; prove aggregate quota behavior rather than assuming additive budgets.
4. **Mapping matrix:** committed pagefile section, file-backed section, `SEC_RESERVE`, anonymous reserve, multiple single sections; determine the exact condition behind observed 1,024 MB simultaneous maps.
5. **Authorized extended memory:** use valid Microsoft development entitlement/documentation if available; otherwise close the question as access denied, not as “no extended memory.”
6. **Trace discovery:** enumerate target-build ETW metadata and service binaries through authorized diagnostics; name providers/GUIDs only after extraction.
7. **Series S:** rerun without carrying Series X numbers forward by assumption.
8. **CLR package:** measure runtimeconfig hard-limit settings and fragmentation; explicitly separate GC tuning from platform accounting.

# Bottom line

A normal Dev Mode UWP cannot legitimately self-upgrade its selected Game-mode 5,120 MB commit budget. On this build, that boundary is correlated with a process-visible 5,120 MB guest capacity and is enforced by runtime/platform allocation decisions, not by a public registry flag that can safely be changed. App/Game/HEVC selection is policy; the scarce private commit/partition is architecture on this build. Above-nominal **effective working datasets** are legitimate through reserve/paging, decommit, compression, and file-backed streaming, but above-nominal resident private memory is not demonstrated and should not be claimed. The internal Resource Manager service, profile store, RPC interface and ETW decision trace remain open because the current evidence does not name them.
