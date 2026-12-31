# Agent-Driven Xbox Dev Mode Probe Harness

**Status: Phase 2 + ZRAM/Bench suite live & verified (`v0.1.0.9`) under [`harness/`](../harness/) on retail Xbox Series X (`OS 10.0.26100.9691`, Game Mode).**

## Motivation & What It Has Already Proven

Every major breakthrough documented in this lab (Dual-View RW/RX JIT,
`SraKmd_arden` SM 6.4 caps, physical optical SCSI limits, the libco/ODS
tile-launch kill) previously required slow build-deploy cycles inside full
emulators.

[`harness/xbox-probe`](../harness/xbox-probe) is a lightweight,
zero-external-dependency Xbox Dev Mode UWP AppContainer app exposing a Winsock2
HTTP/JSON probe server (`:8765`) plus a live on-TV Direct2D telemetry HUD,
paired with:

- A workspace **agent skill**
  ([`.agents/skills/xbox-probe/SKILL.md`](../.agents/skills/xbox-probe/SKILL.md))
  with structured playbooks ([`references/playbooks.md`](../.agents/skills/xbox-probe/references/playbooks.md)).
- A zero-dependency Python 3 stdlib CLI (with optional `--mcp` stdio mode)
  ([`harness/mcp/xbox_probe_mcp.py`](../harness/mcp/xbox_probe_mcp.py)) that
  controls both `:8765` probes **and** the `:11443` Xbox Device Portal API.
- Automated build/package/deploy scripts ([`harness/scripts/`](../harness/scripts/))
  that auto-bump `build_number.txt`, audit `dumpbin /imports` for Desktop CRT
  leaks, upload the `.msix`, and launch the newest installed version in ~30 s.

Live runs on retail Xbox Series X produced six primary research documents:

1. [**docs/memory-architecture.md**](memory-architecture.md) — Exact 5,120 MB
   GameOS hypervisor RAM partition proof, file-backed vs. pagefile `MapView`
   quotas, bandwidth hierarchy, and a **proven 12 GB transparent user-mode
   VEH + LZ4 ZRAM pager** (`3.9 GB` peak RAM, 4 threads, 0 lost updates).
2. [**docs/native-package-management.md**](native-package-management.md) —
   11-way loopback & local IPC matrix and the **native `PackageManager`
   breakthrough** (`rescap:packageManagement`): installing/uninstalling
   self-signed `.msix` packages directly from UWP with **zero loopback
   exemption and zero SSH**.
3. [**docs/xbox-web-portal-blueprint.md**](xbox-web-portal-blueprint.md) &
   [**docs/xb-vault-uwp-plan.md**](xb-vault-uwp-plan.md) — Live-verified native
   telemetry/graphing APIs (per-core CPU, VRAM, NVMe I/O, Network TX/RX) and
   the phased implementation plan for an on-Xbox `xb-homebrew-vault` + Web
   Portal unifying `x-files-uwp`, `xb-homebrew-vault`, and `xbox-probe`.
4. [**docs/device-portal-api.md**](device-portal-api.md) — Live-mapped 104-route
   Xbox Device Portal (`:11443`) REST reference.
5. [**docs/experiments/2026-12-29-series-x-baseline.md**](experiments/2026-12-29-series-x-baseline.md)
   — Raw, verbatim retail Xbox Series X (`26100.9691`) baseline + Phase 2 log.
6. [**docs/experiments/2026-12-29-memx-exploration.md**](experiments/2026-12-29-memx-exploration.md) &
   [**docs/experiments/2026-12-29-bench-stress-codec-zram.md**](experiments/2026-12-29-bench-stress-codec-zram.md)
   — Deep >5 GB memory exploration, vendored LZ4 `1.10.0` / zstd `1.5.7`
   benchmarks, `IoRing` 2.09 GB/s NVMe proof, 6-core CPU scaling, and
   multi-threaded 12 GB ZRAM v2 pager validation.

> [!IMPORTANT]
> **Sanctioned Dev Mode scope only.** This harness characterizes legitimate UWP
> APIs, manifest capabilities, memory management mechanisms, networking rules,
> and hardware/driver capabilities inside Xbox Developer Mode. It is not a
> sandbox bypass or exploit tool.

---

## Architecture

```mermaid
flowchart LR
    subgraph PC["Developer PC (YODA)"]
        AGENT["AI Agent
        (Antigravity / Claude / Codex)"]
        CLI["harness/mcp/xbox_probe_mcp.py
        (CLI + optional --mcp stdio, stdlib only)"]
        SCRIPTS["harness/scripts/
        build.ps1 -> package.ps1 -> deploy-xbox.ps1"]
        ENV[".env (gitignored)
        XBOX_IP, XBOX_PORT, XBOX_USER/PASS"]

        AGENT <-->|"CLI / MCP"| CLI
        ENV -.-> CLI
        ENV -.-> SCRIPTS
    end

    subgraph XBOX["Xbox Series X|S (Developer Mode UWP)"]
        WDP["Xbox Device Portal (:11443)
        MSIX Deploy, Processes, Registry, HDMI Screenshot"]
        HOST["xbox-probe.exe (AppContainer x64, v145)
        Early Activate + DisplayRequest Keep-Awake
        + Live Direct2D/DirectWrite On-TV HUD"]
        HTTP["Winsock2 HTTP/1.1 JSON Server
        (:8765, X-Probe-Control: 1 gate)"]
        SEH["Isolated Worker + __try/__except SEH"]
        MEM["probe_memory.cpp
        Limits, 5 Sweeps, D3D12+FileMap,
        NtQuerySystemInformation, VEH 16 GB Pager"]
        NET["probe_network.cpp
        11-Way Loopback/IPC Matrix & Outbound Connect"]
        API["probe_api.cpp, probe_d3d12.cpp & main.cpp
        PE Exports, WinRT, PackageManager, D3D12 Caps"]

        HOST --> HTTP --> SEH
        SEH --> MEM
        SEH --> NET
        SEH --> API
    end

    SCRIPTS -->|"HTTPS :11443 multipart MSIX + launch"| WDP
    CLI <-->|"HTTPS :11443 (wdp-*)"| WDP
    CLI <-->|"HTTP/JSON :8765"| HTTP

    style AGENT fill:#1f6feb,color:#fff
    style HTTP fill:#9e6a03,color:#fff
    style MEM fill:#238636,color:#fff
    style NET fill:#238636,color:#fff
    style API fill:#238636,color:#fff
```

---

## Live On-TV Telemetry HUD & Display Keep-Awake

Introduced in `v0.1.0.6` (`harness/xbox-probe/src/main.cpp`):

- **Keep-Awake (`DisplayRequest::RequestActive()`):** Acquired immediately on
  startup (and released cleanly on suspend) so the Xbox never dims the TV or
  enters idle sleep during multi-minute memory sweeps or disk benchmarks.
- **Direct2D + DirectWrite Live HUD:** Renders directly on the DXGI swapchain
  (`ID2D1DeviceContext` + `IDWriteTextFormat`, Consolas monospace) at 4 Hz:
  - **Header bar:** build version, `App` vs `Game` mode, live
    `MemoryManager::AppMemoryUsage()` / `AppMemoryUsageLimit()`, detected LAN
    IP + `:8765` endpoint, and `KEEP-AWAKE: ON`.
  - **Scrolling log tail:** live last 28 lines of the harness ring log so the
    developer can watch every incoming HTTP request, memory sweep step, fault
    count, and PackageManager result in real time on the TV (or capture it from
    PC via `python harness/mcp/xbox_probe_mcp.py wdp-screenshot`).

---

## HTTP/JSON Endpoints (`http://<xbox-ip>:8765`)

Mutating/probe `POST` endpoints require header `X-Probe-Control: 1`.

| Endpoint | Method | Purpose |
| --- | --- | --- |
| `/api/health` | `GET` | Liveness, build version, uptime, `MemoryManager` usage/limit, debugger flag, detected LAN IPs. |
| `/api/system` | `GET` | `GamingDeviceModelInformation`, `AnalyticsInfo`, Zen 2 `CPUID`, core count, HDMI modes, `LocalFolder`/`TempFolder`. |
| `/api/logs` | `GET` | Structured in-memory ring log (`?since=<seq>`). |
| `/api/probe/memory/info` | `GET` | `MemoryManager`, `ExpectedAppMemoryUsageLimit`, `HasExpandedResources`, HEVC extended-memory fields, `GlobalMemoryStatusEx`, `GetSystemInfo`, and large-page minimum. |
| `/api/probe/memory/limit` | `POST` | `TrySetAppMemoryUsageLimit` (`{"request_mb": 8192}`). |
| `/api/probe/memory/sweep` | `POST` | Allocation sweep across `reserve`, `commit_untouched`, `commit_touched`, `pagefile_map`, and `file_map` (with `rolling_view` and custom `path`). |
| `/api/probe/memory/apis` | `POST` | `VirtualAlloc2FromApp` placeholder aliasing, `MEM_LARGE_PAGES`, `Offer`/`Reclaim`/`DiscardVirtualMemory`, W^X `RX->RW` & Dual-View RW/RX. |
| `/api/probe/memory/combined` | `POST` | Simultaneous Private RAM + `file_map` + D3D12 `DEFAULT`/`UPLOAD`/`CUSTOM` heaps + DXGI `QueryVideoMemoryInfo` + read/write bandwidth benchmarks. |
| `/api/probe/memory/cachesize` | `POST` | Measures the OS file-cache knee (`file_map` throughput from 128 MB to 4 GB with configurable private RAM pressure). |
| `/api/probe/memory/deep` | `POST` | `ntdll!NtQuerySystemInformation(SystemBasicInformation)`, AWE, `SEC_RESERVE` 16 GB, `MEM_WRITE_WATCH`/`GetWriteWatch`, `MEM_DECOMMIT` reclamation, D3D12 heap limits. |
| `/api/probe/memory/pager` | `POST` | Live **transparent user-mode VEH demand pager** across 8–16 GB flat VA (`AddVectoredExceptionHandler` + `MEM_COMMIT`/`MEM_DECOMMIT` LRU pool), measuring µs/fault and peak RAM. |
| `/api/probe/memory/x` | `POST` | **v0.1.0.8+ (`probe_memx.cpp`):** Deep >5 GB probes (`vm` census, `commit` vs dirty file views & D3D12, `quota` by backing, `alias` 64 KB dedup, `compress` Rtl XPRESS, `io` unbuffered overlapped NVMe + IoRing caps). |
| `/api/probe/bench` | `POST` | **v0.1.0.9 (`probe_bench.cpp` + vendored LZ4 1.10.0 / zstd 1.5.7):** Sustained 6-core CPU+RAM `stress`, `codec` benchmarks, `ioring` 2 GB/s reads, and end-to-end 12 GB `zram` / `zram2` (multi-thread placeholder pager) with live right-hand TV HUD progress. |
| `/api/probe/network/adapters` | `GET` | WinRT `NetworkInformation::GetHostNames()` + `GetAdaptersAddresses` IPv4/IPv6 table. |
| `/api/probe/network/loopback` | `POST` | Full 11-way loopback & local IPC matrix (TCP/UDP `127.0.0.1`/`::1`/own LAN IP, `AF_UNIX`, local Named Pipe, WinRT `StreamSocket`). |
| `/api/probe/network/connect` | `POST` | Outbound TCP/UDP probe (`{"host": "...", "port": 11443, "proto": "tcp", "timeout_ms": 2000}`). |
| `/api/probe/api` | `POST` | DLL/export lookup, in-memory PE Export Table walker (`{"dump_exports": "kernelbase.dll", "filter": "Alloc"}`), and WinRT `RoGetActivationFactory` sweep. |
| `/api/probe/packagemanager` | `POST` | Enumerates packages via `Windows::Management::Deployment::PackageManager::FindPackagesForUser("")`. |
| `/api/probe/packagemanager/ops` | `POST` | Probes `AddPackageAsync` (dry), `GetAppListEntriesAsync`, `PackageCatalog`, and deployment capabilities. |
| `/api/probe/packagemanager/install` | `POST` | Installs a local `file:///.../*.msix` package natively via `PackageManager::AddPackageAsync`. |
| `/api/probe/packagemanager/remove` | `POST` | Uninstalls a package by `PackageFullName` via `PackageManager::RemovePackageAsync`. |
| `/api/probe/d3d12` | `POST` | DXGI adapters + D3D12 `CheckFeatureSupport` (`OPTIONS`..`OPTIONS12`, shader model, wave size, UMA). |
| `/api/probe/call` | `POST` | **Phase 2:** SEH-guarded Generic Win64 FFI caller (`dll!export` with up to 8 `u64:`/`buf:`/`utf8:`/`utf16:`/`null` args). |
| `/api/probe/exec_x64` | `POST` | **Phase 2:** Dual-View RW/RX native x64 micro-runner (`code_b64`, scratch buffer in `rcx`, `XboxProbeHostApi*` in `r9`, SEH-guarded). |
| `/api/probe/module/upload` | `POST` | **Phase 2:** Upload compiled x64 `.dll` (raw binary up to 16 MB or JSON `dll_b64`), loaded via **`memory_pe64`** (`VirtualAllocFromApp` + `RW->RX` + `RtlAddFunctionTable`) or **`native_loadlibrary`** (`TempState` + `LoadLibraryExW`). |
| `/api/probe/module/run` | `POST` | **Phase 2:** Invoke exported `ProbeEntry(host, input, out_buf, out_cap)` on any uploaded module inside `RunSehed(...)`. |
| `/api/probe/module/list` | `GET` | **Phase 2:** List currently loaded dynamic modules, loader type, base address, size, and exported symbols. |
| `/api/probe/module/unload` | `POST` | **Phase 2:** Cleanly detach (`DllMain(DLL_PROCESS_DETACH)` / `RtlDeleteFunctionTable` / `VirtualFree` or `FreeLibrary`) one module or `"all"`. |

---

## Running Arbitrary Code on Xbox

There are two ways to execute arbitrary native research code on the console
with this harness:

### 1. Full Native C++17 / WinRT Iteration Loop (Available Today, ~30 s)

Every probe in `harness/xbox-probe/src/probe_*.cpp` is compiled with MSVC
`v145` x64 `/O2`, audited with `dumpbin /imports`, packaged into a signed
`.msix`, uploaded over LAN to `:11443`, and launched automatically:

- **What you can run:** Any sanctioned C++17, Win32 `*FromApp`, WinRT, D3D12,
  Winsock2, x64 intrinsics (AVX2, `CPUID`, `RDTSC`, `CLFLUSH`), VEH handlers,
  or custom micro-benchmarks — at full native Zen 2 speed, protected by
  `RunSehed(...)` so crashes return structured JSON (`exception_code`,
  `exception_address`) instead of killing the probe host.
- **Turnaround:** ~8 s incremental build + ~20 s MSIX deploy & auto-launch.

### 2. Zero-Rebuild Dynamic Execution & Compiled Module Upload (Live in `v0.1.0.7`, <1 s)

Phase 2 eliminates the ~30 s MSIX build/deploy loop completely for research
code. All three mechanisms are live and verified on retail Xbox Series X
(`OS 10.0.26100.9691`), strictly gated by `X-Probe-Control: 1` for LAN Dev Mode:

| Phase 2 Capability | Endpoint / CLI | Verified Retail Series X Timing | Best For |
| --- | --- | --- | --- |
| **Generic Win64 FFI Caller** | `POST /api/probe/call` (`xbox_probe_mcp.py call`) | **`0.31–5.61 µs`** (`GetTickCount64`, `GetSystemInfo(buf:64)`) | Instant Win32 / `ntdll` / `kernelbase` probing with typed `buf:`/`utf8:`/`utf16:`/`u64:` args |
| **Dual-View x64 Micro-Runner** | `POST /api/probe/exec_x64` (`xbox_probe_mcp.py exec-x64`) | **`6.33 µs`** (25 B x64 snippet -> `0x1337`; NULL deref cleanly caught as `0xC0000005`) | Instruction-level x64/SIMD/`CPUID`/`RDTSC` snippets with zero rebuild |
| **Compiled C/C++/Rust DLL Upload** | `POST /api/probe/module/{upload,run,unload}` (`compile-run`) | **`404 ms` PC compile + `0.31 ms` (`memory_pe64`) or `1.62 ms` (`native_loadlibrary`) load + `1.48 ms` run** | Full native C++17/C/Rust experiments sharing [`xbox_probe_abi.h`](../harness/xbox-probe/include/xbox_probe_abi.h) (live TV HUD logging, `MemoryManager`, QPC, UWP paths) |

#### Dual Module Loaders (`--mode memory` vs. `--mode native`)

- **`memory` (`memory_pe64`, default):** Zero disk touch. Maps the PE64 sections
  into `VirtualAllocFromApp`, applies `DIR64`/`HIGHLOW` relocations, resolves
  the IAT against loaded UWP/App-CRT modules (`vcruntime140_app.dll`,
  `api-ms-win-crt-*`, `kernelbase.dll`, etc.), transitions `.text` to
  `PAGE_EXECUTE_READ` via `VirtualProtectFromApp`, registers `.pdata` unwind
  info via `RtlAddFunctionTable`, and executes `DllMain(DLL_PROCESS_ATTACH)`
  inside SEH. Loads an 11 KB C++17 DLL in **`312 µs`**.
- **`native` (`native_loadlibrary`):** Writes the `.dll` to
  `TempState\modules\<name>.dll` and invokes `kernelbase.dll!LoadLibraryExW`
  directly. Empirically verified working on retail Xbox Series X (`26100.9691`,
  Dev Mode with `codeGeneration` + `runFullTrust`) in **`1.62 ms`**, giving full
  OS loader support (TLS, native C++ EH, large Rust `cdylib` or STL binaries).

See [`harness/examples/hello_probe.cpp`](../harness/examples/hello_probe.cpp)
and [`harness/scripts/compile-module.ps1`](../harness/scripts/compile-module.ps1)
for the 1-second compile-upload-run workflow.

---

## Quick Start (Build, Package, Deploy, Connect)

Copy `.env.template` to `.env` (gitignored) and set `XBOX_IP`, `XBOX_PORT`
(`11443`), `XBOX_USER`, and `XBOX_PASS`. Both the PowerShell scripts and
`xbox_probe_mcp.py` load `.env` automatically.

```powershell
# 1. Build x64 Release + auto-increment build_number.txt + dumpbin import audit
pwsh -NoProfile -File harness/scripts/build.ps1

# Optional resource-policy profiles (manifest/capability A/B matrix)
pwsh -NoProfile -File harness/scripts/build.ps1 -Profile Game
pwsh -NoProfile -File harness/scripts/build.ps1 -Profile App
pwsh -NoProfile -File harness/scripts/build.ps1 -Profile GameHevc
pwsh -NoProfile -File harness/scripts/build.ps1 -Profile AppHevc

# Inspect the console-wide default before interpreting App/Game results
python harness/mcp/xbox_probe_mcp.py wdp-settings

# 2. Deploy, install & launch newest version on Xbox via Device Portal (:11443)
pwsh -NoProfile -File harness/scripts/deploy-xbox.ps1

# 3. Run probes directly from CLI (auto-reads .env)
python harness/mcp/xbox_probe_mcp.py health
python harness/mcp/xbox_probe_mcp.py loopback
python harness/mcp/xbox_probe_mcp.py memory-deep
python harness/mcp/xbox_probe_mcp.py memory-pager --virtual-gb 16 --faults 1024
python harness/mcp/xbox_probe_mcp.py packagemanager

# 4. Run zero-rebuild Phase 2 dynamic execution (FFI, raw x64, compiled C++17 DLL)
python harness/mcp/xbox_probe_mcp.py call --dll kernelbase.dll --export GetSystemInfo --args buf:64
python harness/mcp/xbox_probe_mcp.py exec-x64 --hex "48b858424f582d583634488901c6410800498d8037030000c3" --u64-arg 0x1000
python harness/mcp/xbox_probe_mcp.py compile-run --src harness/examples/hello_probe.cpp --input "series-x"
python harness/mcp/xbox_probe_mcp.py compile-run --src harness/examples/hello_probe.cpp --mode native --input "native-loader"

# 5. Control Device Portal (:11443) from the same CLI
python harness/mcp/xbox_probe_mcp.py wdp-info
python harness/mcp/xbox_probe_mcp.py wdp-screenshot --out out/xbox-hud.png
python harness/mcp/xbox_probe_mcp.py wdp-processes
```
