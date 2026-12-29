# Agent-Driven Xbox Dev Mode Probe Harness

**Status: Live & verified (`v0.1.0.6`) under [`harness/`](../harness/) on retail Xbox Series X (`OS 10.0.26100.9691`, Game Mode).**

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

Live runs on retail Xbox Series X produced four primary research documents:

1. [**docs/memory-architecture.md**](memory-architecture.md) — Exact 5,120 MB
   GameOS hypervisor RAM partition proof, the `1,024 MB` simultaneous
   `MapViewOfFileFromApp` quota, bandwidth hierarchy (16.1 GB/s GDDR6 -> 513 MB/s
   NVMe), and a **proven transparent user-mode 8–16 GB VEH demand pager**
   (`9.44–9.60 µs/fault`, 37 MB RAM peak) for ZRAM + NVMe WorkRAM expansion.
2. [**docs/native-package-management.md**](native-package-management.md) —
   11-way loopback & local IPC matrix and the **native `PackageManager`
   breakthrough** (`rescap:packageManagement`): installing/uninstalling
   self-signed `.msix` packages directly from UWP with **zero loopback
   exemption and zero SSH**.
3. [**docs/device-portal-api.md**](device-portal-api.md) — Live-mapped 104-route
   Xbox Device Portal (`:11443`) REST reference.
4. [**docs/experiments/2026-12-29-series-x-baseline.md**](experiments/2026-12-29-series-x-baseline.md)
   — Raw, verbatim retail Xbox Series X (`26100.9691`) measurement log.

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
| `/api/probe/memory/info` | `GET` | `MemoryManager`, `GlobalMemoryStatusEx`, `GetSystemInfo`, large-page minimum. |
| `/api/probe/memory/limit` | `POST` | `TrySetAppMemoryUsageLimit` (`{"request_mb": 8192}`). |
| `/api/probe/memory/sweep` | `POST` | Allocation sweep across `reserve`, `commit_untouched`, `commit_touched`, `pagefile_map`, and `file_map` (with `rolling_view` and custom `path`). |
| `/api/probe/memory/apis` | `POST` | `VirtualAlloc2FromApp` placeholder aliasing, `MEM_LARGE_PAGES`, `Offer`/`Reclaim`/`DiscardVirtualMemory`, W^X `RX->RW` & Dual-View RW/RX. |
| `/api/probe/memory/combined` | `POST` | Simultaneous Private RAM + `file_map` + D3D12 `DEFAULT`/`UPLOAD`/`CUSTOM` heaps + DXGI `QueryVideoMemoryInfo` + read/write bandwidth benchmarks. |
| `/api/probe/memory/cachesize` | `POST` | Measures the OS file-cache knee (`file_map` throughput from 128 MB to 4 GB with configurable private RAM pressure). |
| `/api/probe/memory/deep` | `POST` | `ntdll!NtQuerySystemInformation(SystemBasicInformation)`, AWE, `SEC_RESERVE` 16 GB, `MEM_WRITE_WATCH`/`GetWriteWatch`, `MEM_DECOMMIT` reclamation, D3D12 heap limits. |
| `/api/probe/memory/pager` | `POST` | Live **transparent user-mode VEH demand pager** across 8–16 GB flat VA (`AddVectoredExceptionHandler` + `MEM_COMMIT`/`MEM_DECOMMIT` LRU pool), measuring µs/fault and peak RAM. |
| `/api/probe/network/adapters` | `GET` | WinRT `NetworkInformation::GetHostNames()` + `GetAdaptersAddresses` IPv4/IPv6 table. |
| `/api/probe/network/loopback` | `POST` | Full 11-way loopback & local IPC matrix (TCP/UDP `127.0.0.1`/`::1`/own LAN IP, `AF_UNIX`, local Named Pipe, WinRT `StreamSocket`). |
| `/api/probe/network/connect` | `POST` | Outbound TCP/UDP probe (`{"host": "...", "port": 11443, "proto": "tcp", "timeout_ms": 2000}`). |
| `/api/probe/api` | `POST` | DLL/export lookup, in-memory PE Export Table walker (`{"dump_exports": "kernelbase.dll", "filter": "Alloc"}`), and WinRT `RoGetActivationFactory` sweep. |
| `/api/probe/packagemanager` | `POST` | Enumerates packages via `Windows::Management::Deployment::PackageManager::FindPackagesForUser("")`. |
| `/api/probe/packagemanager/ops` | `POST` | Probes `AddPackageAsync` (dry), `GetAppListEntriesAsync`, `PackageCatalog`, and deployment capabilities. |
| `/api/probe/packagemanager/install` | `POST` | Installs a local `file:///.../*.msix` package natively via `PackageManager::AddPackageAsync`. |
| `/api/probe/packagemanager/remove` | `POST` | Uninstalls a package by `PackageFullName` via `PackageManager::RemovePackageAsync`. |
| `/api/probe/d3d12` | `POST` | DXGI adapters + D3D12 `CheckFeatureSupport` (`OPTIONS`..`OPTIONS12`, shader model, wave size, UMA). |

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

### 2. Phase 2 Optional Zero-Rebuild Dynamic Execution (<10 ms per run)

Because `xbox-probe` already proved both `VirtualAllocFromApp` / Dual-View
RW/RX code generation (`codeGeneration` capability) and dynamic
`GetProcAddress` on Xbox OS `26100.9691`, the harness can optionally be
extended with zero-rebuild dynamic execution endpoints (strictly gated by
`X-Probe-Control: 1` for LAN Dev Mode):

| Phase 2 Extension | Mechanism | Best For |
| --- | --- | --- |
| **Generic Win64 FFI Caller** (`/api/probe/call`) | Dynamic `LoadPackagedLibrary`/`GetModuleHandleW` + `GetProcAddress` + small Win64 ABI trampoline inside `RunSehed(...)` (`rcx, rdx, r8, r9`, stack args, `rax` + `GetLastError()`) | Calling arbitrary Win32/ntdll/kernelbase APIs immediately without rebuilding the MSIX |
| **Dual-View x64 Micro-Runner** (`/api/probe/exec_x64`) | Writes assembled x64 machine code into the RW view of a `CreateFileMappingFromApp(PAGE_EXECUTE_READWRITE)` section, `FlushInstructionCache`, executes via the RX view inside `RunSehed(...)` with a scratch buffer pointer in `rcx` | Instant CPUID/SIMD/cache-line micro-benchmarks and instruction-level experiments (<10 ms) |
| **Embedded Script Engine** (Lua 5.4 / LuaJIT FFI) | Stateful REPL / multi-step scripts on-console | Interactive struct/COM exploration without round-tripping every step over HTTP |

---

## Quick Start (Build, Package, Deploy, Connect)

Copy `.env.template` to `.env` (gitignored) and set `XBOX_IP`, `XBOX_PORT`
(`11443`), `XBOX_USER`, and `XBOX_PASS`. Both the PowerShell scripts and
`xbox_probe_mcp.py` load `.env` automatically.

```powershell
# 1. Build x64 Release + auto-increment build_number.txt + dumpbin import audit
pwsh -NoProfile -File harness/scripts/build.ps1

# 2. Deploy, install & launch newest version on Xbox via Device Portal (:11443)
pwsh -NoProfile -File harness/scripts/deploy-xbox.ps1

# 3. Run probes directly from CLI (auto-reads .env)
python harness/mcp/xbox_probe_mcp.py health
python harness/mcp/xbox_probe_mcp.py loopback
python harness/mcp/xbox_probe_mcp.py memory-deep
python harness/mcp/xbox_probe_mcp.py memory-pager --virtual-gb 16 --faults 1024
python harness/mcp/xbox_probe_mcp.py packagemanager

# 4. Control Device Portal (:11443) from the same CLI
python harness/mcp/xbox_probe_mcp.py wdp-info
python harness/mcp/xbox_probe_mcp.py wdp-screenshot --out out/xbox-hud.png
python harness/mcp/xbox_probe_mcp.py wdp-processes
```
