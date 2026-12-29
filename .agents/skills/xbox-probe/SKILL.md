---
name: xbox-probe
description: >-
  Operate the Xbox Series X|S Dev Mode UWP probe harness (harness/xbox-probe)
  over LAN to empirically measure memory ceilings (>5 GB), loopback and local
  IPC networking, PE exports, WinRT APIs, and D3D12 capabilities, iterate on
  new C++ micro-probes (build -> deploy -> run), and record verified results
  into xbox-uwp-lab/docs/. Use when probing a live Xbox console, diagnosing UWP
  limits, or extending harness/xbox-probe.
---

# Xbox Dev Mode Probe Skill

Run live capability, memory, loopback, API, and D3D12 experiments against an
Xbox Series X|S running `harness/xbox-probe` (HTTP/JSON on port `:8765`, Device
Portal on `:11443`).

> **Scope rule:** Strictly sanctioned Xbox Developer Mode UWP APIs, capabilities,
> memory mechanisms, networking policies, and hardware telemetry. Never build
> sandbox escapes or security-control bypasses.

## Prerequisites & Connection

1. Confirm `.env` at the repo root has `XBOX_IP` (plus `XBOX_USER` / `XBOX_PASS`
   if Device Portal authentication is enabled). Both `deploy-xbox.ps1` and
   `xbox_probe_mcp.py` read `.env` automatically.
2. Verify the console is reachable and inspect its current mode:

```powershell
python harness/mcp/xbox_probe_mcp.py health
python harness/mcp/xbox_probe_mcp.py system
```

3. **Check App Mode vs. Game Mode before trusting memory or D3D12 numbers:**
   - `memory.limit_mb` ≈ `1024` → **App Mode** (default after first install).
   - `memory.limit_mb` ≈ `5120` → **Game Mode** (`expandedResources` + Dev Home
     *View details -> App type: Game*).
   - Always note `debugger: false` (tile launch) vs `true` in every recorded
     measurement.

## Core CLI Commands

All commands auto-load `XBOX_IP` and `XBOX_PROBE_PORT` from `.env` (override
with `--host` / `--port`):

| Goal | Command |
| --- | --- |
| Liveness & RAM ceiling | `python harness/mcp/xbox_probe_mcp.py health` |
| OS build, Zen 2 CPUID, HDMI, paths | `python harness/mcp/xbox_probe_mcp.py system` |
| MemoryManager + GlobalMemoryStatusEx | `python harness/mcp/xbox_probe_mcp.py memory-info` |
| Test `TrySetAppMemoryUsageLimit` | `python harness/mcp/xbox_probe_mcp.py memory-limit --mb 8192` |
| Memory allocation sweep | `python harness/mcp/xbox_probe_mcp.py memory-sweep --mode <mode> --step 128 --max 8192` |
| Placeholders / LargePages / W^X | `python harness/mcp/xbox_probe_mcp.py memory-apis` |
| Private RAM + FileMap + D3D12 + BW | `python harness/mcp/xbox_probe_mcp.py memory-combined --private-mb 4096 --file-mb 1024` |
| OS file-cache knee benchmark | `python harness/mcp/xbox_probe_mcp.py memory-cachesize --private-mb 2048 --total-mb 4096` |
| Kernel RAM / AWE / WriteWatch / Decommit | `python harness/mcp/xbox_probe_mcp.py memory-deep` |
| Transparent 8–16 GB VEH demand pager | `python harness/mcp/xbox_probe_mcp.py memory-pager --virtual-gb 16 --faults 1024` |
| Sustained CPU/RAM burst, LZ4/zstd codecs, end-to-end ZRAM pager, IoRing (live on TV HUD) | `python harness/mcp/xbox_probe_mcp.py bench --test stress\|codec\|zram\|ioring` |
| >5 GB exploration battery (VM census, commit ceiling, alias/dedup, view quota, Rtl compression, async NVMe/IoRing) | `python harness/mcp/xbox_probe_mcp.py memory-x --test vm\|commit\|alias\|quota\|compress\|io` |
| Native `PackageManager` enumerate | `python harness/mcp/xbox_probe_mcp.py packagemanager` |
| `PackageManager` dry ops & catalog | `python harness/mcp/xbox_probe_mcp.py packagemanager-ops` |
| Install local `.msix` natively | `python harness/mcp/xbox_probe_mcp.py package-install --uri "file:///Q:/.../app.msix"` |
| Remove package natively | `python harness/mcp/xbox_probe_mcp.py package-remove --full-name "<PackageFullName>"` |
| Network adapters & hostnames | `python harness/mcp/xbox_probe_mcp.py adapters` |
| 9–11 way Loopback & local IPC matrix | `python harness/mcp/xbox_probe_mcp.py loopback` |
| Outbound host:port probe | `python harness/mcp/xbox_probe_mcp.py connect --target-host 127.0.0.1 --target-port 11443` |
| Walk PE exports / WinRT classes | `python harness/mcp/xbox_probe_mcp.py api --dump-exports kernelbase.dll --filter Alloc` |
| D3D12 `CheckFeatureSupport` | `python harness/mcp/xbox_probe_mcp.py d3d12` |
| Generic Win64 FFI call (no rebuild) | `python harness/mcp/xbox_probe_mcp.py call --dll kernelbase.dll --export GetSystemInfo --args buf:64` |
| Dual-View RW/RX raw x64 micro-runner | `python harness/mcp/xbox_probe_mcp.py exec-x64 --hex "<hex>" --u64-arg 0x1000` |
| Compile C/C++ + upload + run (<1 s) | `python harness/mcp/xbox_probe_mcp.py compile-run --src harness/examples/hello_probe.cpp --input "test"` |
| Upload / run / list / unload DLL | `python harness/mcp/xbox_probe_mcp.py module-upload --name foo --dll foo.dll [--mode memory\|native]` / `module-run` / `module-list` / `module-unload` |
| Console probe logs | `python harness/mcp/xbox_probe_mcp.py logs --since 0` |
| Device Portal OS & Xbox info | `python harness/mcp/xbox_probe_mcp.py wdp-info` |
| Installed packages (filtered) | `python harness/mcp/xbox_probe_mcp.py wdp-packages --filter Probe` |
| Running processes & systemperf | `python harness/mcp/xbox_probe_mcp.py wdp-processes` |
| Launch / Stop any app | `python harness/mcp/xbox_probe_mcp.py wdp-launch --pfn XboxUwpLab.Probe` / `wdp-stop` |
| Live HDMI screenshot (PNG) | `python harness/mcp/xbox_probe_mcp.py wdp-screenshot --out out/shot.png` |
| Console settings & crash dumps | `python harness/mcp/xbox_probe_mcp.py wdp-settings` / `wdp-dumps` |
| Registry & hardware devices | `python harness/mcp/xbox_probe_mcp.py wdp-reg --root HKEY_LOCAL_MACHINE --subkey SYSTEM` / `wdp-devices` |
| App LocalState browser | `python harness/mcp/xbox_probe_mcp.py wdp-fs --folder LocalAppData --package <FullName>` |

Valid `--mode` values for `memory-sweep`:
`reserve`, `commit_untouched`, `commit_touched`, `pagefile_map`, `file_map`
(add `--rolling-view` and/or `--path "E:\probe.bin"` for disk-backed mapping tests).

## Structured Investigation Playbooks

Read [references/playbooks.md](./references/playbooks.md) before running a full
experiment battery. It contains step-by-step sequences for:

1. **Playbook A — Memory & >5 GB Allocation Exploration**
2. **Playbook B — Loopback & Local IPC Exploration**
3. **Playbook C — PE Export, WinRT & D3D12 Discovery**

## Fast Iterate Loop (Add New Micro-Probes)

When an experiment uncovers a promising API or needs a deeper native check:

1. Add or extend a route in `harness/xbox-probe/src/probe_*.cpp` (keep `/ZW`
   isolated to `src/main.cpp` and wrap risky calls with `RunSehed(...)`).
2. Build + auto-bump `build_number.txt` + `dumpbin /imports` audit (~8 s):
   ```powershell
   pwsh -NoProfile -File harness/scripts/build.ps1
   ```
3. Deploy + launch + wait for `/api/health`:
   ```powershell
   pwsh -NoProfile -File harness/scripts/deploy-xbox.ps1
   ```
4. Re-run the probe command and inspect `/api/logs` if anything fails or traps
   under SEH.

## Recording Verified Findings

Never leave console measurements only in chat output. After a confirmed run:

1. Capture exact metadata: console model (`gaming_device`), `os_version`,
   `App` vs `Game` mode, `debugger` flag, and timestamp.
2. Record trimmed verbatim JSON outcomes in the relevant doc
   (`docs/memory-architecture.md`, `docs/native-package-management.md`,
   `docs/devmode-limitations.md`, `docs/dynarec-jit.md`,
   `docs/vulkan-dozen.md`) or a dedicated report under `docs/experiments/`.
3. Clearly separate **measured on retail Xbox** from **desktop Win11 UWP**.
