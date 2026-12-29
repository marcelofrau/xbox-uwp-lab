# Agent-Driven Xbox Dev Mode Probe Harness

**Status: Phase 1 implemented under [`harness/`](../harness/).**

## Motivation & Top Priorities

Every major breakthrough documented in this lab (retail `RX -> RW` failure →
Dual-View RW/RX, `SraKmd_arden` SM 6.4 caps, physical optical SCSI limits, the
libco/ODS tile-launch kill) previously required slow build-deploy cycles inside
full emulators.

[`harness/xbox-probe`](../harness/xbox-probe) is a tiny, zero-external-dependency
Xbox Dev Mode UWP AppContainer app exposing a Winsock2 HTTP/JSON probe server
(`:8765`), paired with a workspace **agent skill**
([`.agents/skills/xbox-probe/SKILL.md`](../.agents/skills/xbox-probe/SKILL.md))
and a zero-dep Python CLI (with optional `--mcp` stdio mode)
([`harness/mcp/xbox_probe_mcp.py`](../harness/mcp/xbox_probe_mcp.py)), focused
first on the two highest-priority open questions on retail Xbox Series X|S:

1. **Memory & Allocation Ceilings (>5 GB exploration):**
   - `MemoryManager::AppMemoryUsage()`, `AppMemoryUsageLimit()`, and
     `TrySetAppMemoryUsageLimit(requested)` (testing 6–12 GB requests).
   - Incremental sweeps (`reserve`, `commit_untouched`, `commit_touched`,
     `pagefile_map`, and **disk-backed `file_map`** via `CreateFile2FromAppW` +
     `CreateFileMappingFromApp` + `MapViewOfFileFromApp`) to see exact ceilings
     and whether disk-backed mappings count against the 5,120 MB Game Mode cap.
   - `VirtualAlloc2FromApp(MEM_RESERVE_PLACEHOLDER)` + `MapViewOfFile3FromApp`
     (resolving the historic PPSSPP `ERROR_INVALID_ADDRESS` 487 vs. Xenia
     contradiction), `MEM_LARGE_PAGES`, `OfferVirtualMemory`,
     `DiscardVirtualMemory`, and Dual-View RW/RX verification.
2. **Network & Loopback Access:**
   - Full **9-way loopback & local IPC matrix**: Winsock2 TCP/UDP on
     `127.0.0.1` and `::1`, **self-connect on the console's own LAN IP**,
     **`AF_UNIX` domain sockets** in `LocalFolder`, **AppContainer local Named
     Pipes (`\\.\pipe\LOCAL\...`)**, and **WinRT `StreamSocketListener` +
     `StreamSocket`** (`127.0.0.1`, `localhost`, LAN IP) — returning exact
     `WSAError` / `GetLastError()` / `HRESULT` codes and RTT.
   - Arbitrary `POST /api/probe/network/connect` (`host`, `port`, `tcp`/`udp`)
     so an agent can probe Device Portal (`127.0.0.1:11443` vs `<lan-ip>:11443`)
     or local services and measure exact policy boundaries.
3. **Low-Level API, PE Export, WinRT & D3D12 Discovery:**
   - In-memory **PE Export Table walker** (`dump_exports` + filter) on any
     loaded DLL, dynamic `GetProcAddress` / `LoadPackagedLibrary` checks, and
     `RoGetActivationFactory` WinRT class probing.
   - Hardware `CPUID` (Zen 2), `HdmiDisplayInformation`, and full D3D12
     `CheckFeatureSupport` (`OPTIONS`..`OPTIONS12`, shader model, wave size).

> [!IMPORTANT]
> **Sanctioned Dev Mode scope only.** This harness characterizes legitimate UWP
> APIs, manifest capabilities, memory management mechanisms, networking rules,
> and hardware/driver capabilities inside Xbox Developer Mode. It is not a
> sandbox bypass or exploit tool.

---

## Architecture

```mermaid
flowchart LR
    subgraph PC["Developer PC"]
        AGENT["AI Agent
        (Antigravity / Claude / Codex)"]
        MCP["harness/mcp/xbox_probe_mcp.py
        (Stdio MCP Server + CLI, stdlib only)"]
        SCRIPTS["harness/scripts/
        build.ps1 -> package.ps1 -> deploy-xbox.ps1"]

        AGENT <-->|"MCP tools / CLI"| MCP
        SCRIPTS -->|"MSIX install + launch (:11443)"| HOST
    end

    subgraph XBOX["Xbox Series X|S (Developer Mode UWP)"]
        HOST["xbox-probe.exe (AppContainer x64, v145)
        Early Activate + 8 MiB stack + D3D11 status screen"]
        HTTP["Winsock2 HTTP/1.1 JSON Server
        (:8765, X-Probe-Control: 1 gate)"]
        SEH["Isolated Worker + __try/__except SEH"]
        MEM["probe_memory.cpp
        TrySetLimit, Sweeps, FileMmap, VirtualAlloc2"]
        NET["probe_network.cpp
        127.0.0.1/::1, LAN self, AF_UNIX, Pipes, WinRT"]
        API["probe_api.cpp & probe_d3d12.cpp
        PE Exports, RoGetActivationFactory, D3D12 Caps"]

        HOST --> HTTP --> SEH
        SEH --> MEM
        SEH --> NET
        SEH --> API
    end

    MCP <-->|"HTTP/JSON over LAN (:8765)"| HTTP

    style AGENT fill:#1f6feb,color:#fff
    style HTTP fill:#9e6a03,color:#fff
    style MEM fill:#238636,color:#fff
    style NET fill:#238636,color:#fff
```

---

## HTTP/JSON Endpoints (`http://<xbox-ip>:8765`)

Mutating/probe `POST` endpoints require header `X-Probe-Control: 1`.

| Endpoint | Method | Purpose |
| --- | --- | --- |
| `/api/health` | `GET` | Liveness, build version, uptime, `MemoryManager` usage/limit, debugger flag, detected LAN IPs. |
| `/api/system` | `GET` | `GamingDeviceModelInformation`, `AnalyticsInfo`, `CPUID`, core count, HDMI display modes, `LocalFolder`/`TempFolder`. |
| `/api/logs` | `GET` | Structured in-memory ring log (`?since=<seq>`). |
| `/api/probe/memory/info` | `GET` | `MemoryManager`, `GlobalMemoryStatusEx`, `GetSystemInfo`. |
| `/api/probe/memory/limit` | `POST` | `TrySetAppMemoryUsageLimit` (`{"request_mb": 8192}`). |
| `/api/probe/memory/sweep` | `POST` | Allocation sweep (`{"mode": "reserve\|commit_untouched\|commit_touched\|pagefile_map\|file_map", "step_mb": 64, "max_mb": 8192, "path": "..."}`). |
| `/api/probe/memory/apis` | `POST` | `VirtualAlloc2FromApp` placeholder test, `MEM_LARGE_PAGES`, `Offer`/`DiscardVirtualMemory`, Dual-View RW/RX & `RX->RW` test. |
| `/api/probe/network/adapters` | `GET` | WinRT `NetworkInformation::GetHostNames()` + `GetAdaptersAddresses` IPv4/IPv6 table. |
| `/api/probe/network/loopback` | `POST` | Full 9-way loopback & local IPC matrix (TCP/UDP `127.0.0.1`/`::1`, own LAN IP self-connect, `AF_UNIX`, Named Pipe, WinRT `StreamSocket`). |
| `/api/probe/network/connect` | `POST` | Outbound TCP/UDP probe (`{"host": "127.0.0.1", "port": 11443, "proto": "tcp", "timeout_ms": 2000}`). |
| `/api/probe/api` | `POST` | DLL/export lookup, in-memory PE Export Table walker (`{"dump_exports": "kernelbase.dll", "filter": "Alloc"}`), and WinRT `RoGetActivationFactory` sweep. |
| `/api/probe/d3d12` | `POST` | DXGI adapters + D3D12 `CheckFeatureSupport` (`OPTIONS`..`OPTIONS12`, shader model, wave size, UMA). |

---

## Quick Start (Build, Package, Deploy, Connect)

```powershell
# 1. Build x64 Release + auto-increment build_number.txt + dumpbin import audit
pwsh harness/scripts/build.ps1

# 2. Package & sign self-contained .msix (with temporary self-signed cert)
pwsh harness/scripts/package.ps1

# 3. Deploy & launch on Xbox Series X|S via Device Portal (:11443)
pwsh harness/scripts/deploy-xbox.ps1 -XboxIp 192.168.1.50

# 4. Run probes directly from CLI (or register xbox_probe_mcp.py as an MCP server)
python harness/mcp/xbox_probe_mcp.py --host 192.168.1.50 health
python harness/mcp/xbox_probe_mcp.py --host 192.168.1.50 loopback
python harness/mcp/xbox_probe_mcp.py --host 192.168.1.50 memory-limit --mb 8192
python harness/mcp/xbox_probe_mcp.py --host 192.168.1.50 memory-sweep --mode file_map --step 128 --max 8192
```

### Phase 2 Roadmap (Optional, After Phase 1 Hardware Baseline)
- Add **LuaJIT FFI** (reusing `love-xbox-uwp`'s UWP build) or **Win64 dynamic
  FFI trampoline** for ad-hoc struct/COM calls without rebuilding the MSIX.
- Add a second manifest profile (`Profile-StrictApp` without `runFullTrust` or
  `expandedResources`) for clean App-vs-Game A/B comparisons.
