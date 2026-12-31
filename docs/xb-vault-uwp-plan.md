# Draft Plan: `xb-vault-uwp` — On-Xbox Homebrew Store, Web Portal & Dev Manager

**Status:** Historical architectural draft (superseded in implementation by
[`xb-homebrew-vault-uwp`](https://github.com/marcelofrau/xb-homebrew-vault-uwp)
in C++20/D3D11/ImGui + LAN **Companion Relay v3.0.0**).

> [!IMPORTANT]
> **2026-12-31 Hardware Update:** Live Series X (`26100.9691`) testing proved
> that in-app `PackageManager.AddPackageAsync` registers packages only for
> `XBOX\UserMgr2` (invisible in Dev Home, fails to launch with `0x80070490` /
> `LaunchAsync() -> false`). See
> [2026-12-31 `DefaultAccount` audit](experiments/2026-12-31-package-manager-defaultaccount-audit.md)
> and [docs/native-package-management.md](native-package-management.md) for the
> proven **LAN Companion Relay** pattern used in production.

> **Goal:** Bring the full power of [`xb-homebrew-vault`](https://github.com/marcelofrau/xb-homebrew-vault),
> [`x-files-uwp`](https://github.com/marcelofrau/x-files-uwp), and
> [`xbox-probe`](../harness/xbox-probe) **directly inside a single Xbox Dev Mode
> UWP app** — so users can browse the homebrew catalog, install/update/launch
> apps, manage USB/NAS files, view live CPU/RAM/VRAM/NVMe/Network graphs, and
> run hardware probes **from the TV or from any LAN browser (`http://<xbox-ip>:8080`)
> with zero PC setup, zero SSH, and zero `CheckNetIsolation` loopback hacks.**

For the full verified API inventory and live hardware measurements behind this
plan, see:
- [docs/xbox-web-portal-blueprint.md](xbox-web-portal-blueprint.md)
- [docs/native-package-management.md](native-package-management.md)
- [docs/memory-architecture.md](memory-architecture.md)
- [docs/device-portal-api.md](device-portal-api.md)

---

## 1. Donor Projects: ~80% of the Code Already Exists

Rather than writing from scratch, `xb-vault-uwp` assembles battle-tested
subsystems from existing repositories (both your own ports and community
references):

### A. Your Own Donor Repositories (Direct Code Reuse)

| Donor Repo | Version / State | Ready-to-Reuse Subsystems (Exact Citations) | Role in `xb-vault-uwp` |
| --- | --- | --- | --- |
| [**`marcelofrau/xb-homebrew-vault`**](https://github.com/marcelofrau/xb-homebrew-vault) | `v2.3.0` (.NET 10 / Avalonia) | `CatalogApiService.cs:20-122`, `CatalogApi.cs:12-95`, `AppUrls.cs:10-20`, `UrlResolverService.cs:15-100`, `PackageInstallService.cs:34-43`, `UpdateAllWizardViewModel.cs`, `PackageMigrationService.cs:1-100`, `package-overrides.json` | **Store Brain:** catalog fetching & 6 h caching (`emulationrevival.github.io/api/catalog.json`), GitHub/GoFile/GDrive/OneDrive direct URL resolution, arch (`x64`/`neutral`) + dependency (`VCLibs`/`UI.Xaml`/`.NET`) classification, Update-All state machine. |
| [**`marcelofrau/x-files-uwp`**](https://github.com/marcelofrau/x-files-uwp) | `v1.8.0.1527` (C#/XAML UWP) | `NativeFs.cs:11-26, 200-289`, `DirectoryScanner.cs:96-235` (`WarmDriveProbesAsync`), `FileOperations.cs:25-115`, `ArchiveBrowser.cs:29-75` (`SharpCompress`), `NetworkProviderFactory.cs:1-65` (SMB2/FTP/SFTP/WebDAV), `GamepadInputService.cs:18-165` (125 Hz), `BladeTheme.xaml`, `DownloadService.cs`, `FileShareService.cs` (`ZXing.Net` QR), `DevicePortalService.cs` | **Xbox UWP Shell & File/Network Engine:** TV gamepad navigation, Blade XAML UI, multi-backend `*FromAppW -> kernel32 -> Storage` USB/Dev-drive I/O, parallel drive scan, `.zip`/`.7z`/`.rar` extraction, NAS/SMB2/FTP/SFTP mounting, QR code generator for instant phone browser pairing. |
| [**`marcelofrau/xbox-uwp-lab`** (`harness/xbox-probe`)](../harness/xbox-probe) | `v0.1.0.9` (C++17 / MSVC `v145`) | `main.cpp` (`PackageManager` + `DisplayRequest` keep-awake + Direct2D HUD), `http_server.cpp`, `probe_memory.cpp`, `probe_memx.cpp`, `probe_bench.cpp` (`LZ4 1.10.0` + `zstd 1.5.7` + ZRAM v2 + IoRing), `probe_exec.cpp` (Phase 2 Win64 FFI + Dual-View x64 + compiled DLL upload), `probe_d3d12.cpp`, `probe_api.cpp`, `probe_network.cpp` | **Native Companion DLL (`xbvault_native.dll`):** per-core CPU (`NtQuerySystemInformation(8)`), SystemPerf (`(2)`), DXGI VRAM, `iphlpapi!GetIfTable2`, native `PackageManager` proof, Dev Lab probes/benchmarks, and Phase 2 dynamic DLL runner. |
| [**`marcelofrau/uwp-xray-depot`**](https://github.com/marcelofrau/uwp-xray-depot) | Active (C++17 + Lua 5.4) | TCP REPL (`:9000–9009`) + embedded Lua 5.4 engine | Optional interactive Lua scripting console inside the Dev Lab tab. |
| [**`marcelofrau/UWP-ImGui-Frontend`**](https://github.com/marcelofrau/UWP-ImGui-Frontend) | Active (C++ / D3D11 / ImGui) | Gamepad-navigable ImGui overlay for UWP | Alternative lightweight C++ TV UI if a pure-C++ build is ever preferred over C#/XAML. |

### B. Community & Ecosystem Reference Projects

| Project | What to Reference / Learn From |
| --- | --- |
| [**EmulationRevival Catalog**](https://emulationrevival.github.io/api/catalog.json) | Live community JSON catalog (`schemaVersion: 1`) already consumed by `xb-homebrew-vault` (with `package-overrides.json` for PFN mapping). |
| [**Xbox Dev Store (`xbdev.store`)**](https://xbdev.store) | UX patterns for storefront categories, badges, setup guides, and dependency bundling. |
| [**Game Vault (`skitzellez/xbox-game-vault`)**](https://github.com/skitzellez/xbox-game-vault) | Field-proven Xbox UX (USB plug-and-play save folders + silent console backup) and important `PackageManager` edge cases (`0x80070070` low Dev storage, single-user registration, loopback exemption reset on reboot). |
| [**RetroPass / LaunchPass (`Misunderstood-Wookiee`)**](https://github.com/Misunderstood-Wookiee/LaunchPass) | Clean Xbox-native XAML shelf layout, box-art caching, and `AppListEntry` / protocol app launching patterns. |
| [**XboxEmulationHub (`devmodewiki`)**](https://github.com/XboxEmulationHub) | Community troubleshooting reference for Dev Mode storage quotas and USB NTFS formatting. |

---

## 2. Target Architecture & Project Layout

The cleanest design splits logic into **three decoupled layers** so desktop
`xb-homebrew-vault` and on-Xbox `xb-vault-uwp` share the exact same catalog and
resolver engine:

```mermaid
flowchart TB
    subgraph SHARED["Shared .NET Core Library (Zero UI / Zero Platform Deps)"]
        CORE["XBVault.Core (netstandard2.0 / net8+)
        • CatalogApiService + CatalogApi models
        • UrlResolverService (GitHub / GoFile / GDrive / OneDrive)
        • PackageClassifier (x64 filter, VCLibs/UI.Xaml dep regex)
        • UpdatePlanner (Installed vs Catalog version diff)
        • JobQueue + Progress events"]
    end

    subgraph XBOXAPP["XBVault.Xbox.Uwp (C#/XAML UWP x64, UseDotNetNativeToolchain=false)"]
        TVUI["TV 10-Foot UI (XAML BladeTheme + 125 Hz GamepadInputService)
        Store Shelf • Installed Apps • File Explorer • TV Status & QR"]
        WEB["Embedded HTTP/1.1 + WebSocket Server (:8080)
        Serves wwwroot/ SPA (Prebuilt Vanilla/Preact/Chart.js)
        WS /ws/telemetry (2 Hz) + WS /ws/jobs + REST /api/*"]
        PKG["NativePackageService (rescap:packageManagement)
        PackageManager: FindPackagesForUser / AddPackageAsync / RemovePackageAsync
        AppListEntry.LaunchAsync() + PackageCatalog events"]
        FS["UnifiedFsService (ported from x-files-uwp)
        NativeFs (*FromAppW -> kernel32 -> Storage) + WarmDriveProbesAsync
        SharpCompress + SMB2 / FTP / SFTP / WebDAV"]
        OPTWDP["OptionalDevicePortalBridge (:11443)
        Disabled by default; unlocks cross-app LocalState, screenshots, reboot"]
    end

    subgraph NATIVE["XBVault.Xbox.Native (C++17 MSVC v145 -> xbvault_native.dll)"]
        TELEM["Telemetry Engine
        NtQuerySystemInformation (8-core CPU, SystemPerf, Procs)
        DXGI VRAM • iphlpapi GetIfTable2 • GetDiskFreeSpaceExW"]
        LAB["Dev Lab Engine (ported from xbox-probe v0.1.0.9)
        Memory / ZRAM v2 / IoRing / CPU Stress / D3D12 / PE Exports
        Phase 2: Win64 FFI, Dual-View x64, Live Compiled DLL Runner"]
    end

    CORE --> XBOXAPP
    TVUI <--> PKG
    TVUI <--> FS
    WEB <--> PKG
    WEB <--> FS
    WEB <--> TELEM
    WEB <--> LAB
    WEB -.-> OPTWDP

    style CORE fill:#1f6feb,color:#fff
    style PKG fill:#238636,color:#fff
    style TELEM fill:#238636,color:#fff
    style LAB fill:#9e6a03,color:#fff
```

### Proposed Repository Layout (`xb-vault-uwp`)

```text
xb-vault-uwp/
├── src/
│   ├── XBVault.Core/                 # Extracted from xb-homebrew-vault (shared catalog/resolvers/planner)
│   ├── XBVault.Xbox.Uwp/             # C#/XAML UWP app (x64, Game Mode, UseDotNetNativeToolchain=false)
│   │   ├── Package.appxmanifest      # 9 capabilities (incl. packageManagement, codeGeneration, broadFileSystemAccess)
│   │   ├── Services/
│   │   │   ├── NativePackageService.cs   # WinRT PackageManager + AppListEntry + PackageCatalog
│   │   │   ├── PortalHttpServer.cs       # Embedded HTTP/1.1 + WebSocket server (:8080)
│   │   │   ├── TelemetrySampler.cs       # 500 ms P/Invoke loop -> WS /ws/telemetry
│   │   │   ├── NativeFsService.cs        # Ported from x-files-uwp NativeFs + WarmDriveProbesAsync
│   │   │   ├── NetworkSharesService.cs   # Ported from x-files-uwp (SMB2/FTP/SFTP/WebDAV)
│   │   │   └── OptionalWdpService.cs     # Optional :11443 bridge (cross-app saves, screenshots)
│   │   ├── Navigation/
│   │   │   └── GamepadInputService.cs    # Ported from x-files-uwp (125 Hz background thread)
│   │   ├── Views/                        # TV 10-foot Blade pages (Store, Apps, Files, Web Portal QR, Lab)
│   │   └── wwwroot/                      # Embedded Web Portal SPA (HTML/JS/CSS + lightweight Canvas charts)
│   └── XBVault.Xbox.Native/          # C++17 DLL (MSVC v145) exporting C ABI for P/Invoke
│       ├── telemetry.cpp                 # NtQuerySystemInformation, DXGI VRAM, iphlpapi GetIfTable2
│       └── lab_probes.cpp                # Ported from harness/xbox-probe/src/probe_*.cpp
├── scripts/
│   ├── build.ps1                     # Build Native DLL -> C# UWP MSIX -> dumpbin /imports audit
│   └── deploy-xbox.ps1               # Reused from xbox-uwp-lab/harness/scripts/deploy-xbox.ps1
└── .github/workflows/release.yml     # windows-2025 CI build + release ZIP
```

---

## 3. Phased Execution Plan (M0 → M6)

Each milestone ends with a **verifiable retail Xbox Series X acceptance test**
(tile-launched, `debugger: false`, Game Mode, zero SSH/loopback required).

### Milestone M0 — Project Skeleton & Shared Core (~1–2 days)
- [ ] Extract pure-.NET `XBVault.Core` from `xb-homebrew-vault` (`CatalogApiService`, `UrlResolverService`, `PackageInstallService` classifier, `package-overrides.json`).
- [ ] Create `XBVault.Xbox.Uwp` (mirroring `x-files-uwp/XFiles/XFiles.csproj`: `x64`, `TargetPlatformVersion=10.0.19041.0` or `26100`, `UseDotNetNativeToolchain=false`) + `XBVault.Xbox.Native` (`v145` C++17 DLL).
- [ ] Configure `Package.appxmanifest` with all 9 required capabilities (`internetClient`, `internetClientServer`, `privateNetworkClientServer`, `uap:removableStorage`, `rescap:broadFileSystemAccess`, `rescap:runFullTrust`, `rescap:expandedResources`, `rescap:packageManagement`, `rescap:codeGeneration`).
- [ ] Acquire `DisplayRequest.RequestActive()` on launch, activate `CoreWindow` immediately, never call `OutputDebugString` when `!IsDebuggerPresent()`, and wire `build_number.txt` 4th-component auto-bump.
- **Done when:** App installs cleanly via `deploy-xbox.ps1`, launches from Dev Home tile without crash, passes `dumpbin /imports` audit, and displays `5,120 MB` Game Mode telemetry + LAN IP on TV.

### Milestone M1 — Standalone Native Homebrew Store MVP (~2–3 days)
- [ ] Implement `NativePackageService` over `Windows.Management.Deployment.PackageManager`:
  - `FindPackagesForUser("")` → populate installed list with `DisplayName`, `Version`, `PackageFullName`, `PackageFamilyName`, `Logo` bitmap, `InstalledLocation`.
  - Pre-flight disk check (`GetDiskFreeSpaceExW(L"Q:\\")` and `D:\`) to warn cleanly before hitting `0x80070070` (`ERROR_DISK_FULL`).
  - Download `.msix`/`.appx`/`.zip` + dependencies (`VCLibs`, `UI.Xaml`) to `TempState\staging\<job-id>\` using `XBVault.Core`'s URL resolvers (`GitHub`, `GoFile`, `GDrive`, `OneDrive`).
  - Extract `.zip` with `SharpCompress`, filter `x64`/`neutral`, strip `.cer`/`.pfx`/`.appxsym`.
  - Install natively via `AddPackageAsync(new Uri("file:///" + mainPath), depUris, DeploymentOptions.ForceTargetApplicationShutdown)` and immediately delete staging files on completion.
  - Launch installed apps via `AppListEntry.LaunchAsync()`; uninstall via `RemovePackageAsync(fullName)`.
  - Subscribe to `PackageCatalog` events for live UI refresh.
- [ ] Wire `GamepadInputService` (125 Hz) + minimal TV Store & Installed Apps Blade views.
- **Done when:** On a freshly rebooted Xbox (zero SSH, zero `CheckNetIsolation`), you can browse the EmulationRevival catalog on the TV, download & install a real emulator (e.g., `Ymir` or `gopher64`) with dependencies, launch it directly from the Store, and uninstall it cleanly.

### Milestone M2 — Embedded Web Portal (`:8080`) + Real-Time Telemetry Graphs (~2–3 days)
- [ ] Build `XBVault.Xbox.Native` (`telemetry.cpp`) exporting a clean JSON/struct C ABI:
  - Per-core CPU % (`NtQuerySystemInformation(8)` delta over 500 ms)
  - VM RAM / Commit / Page Faults / NVMe Read+Write MB/s (`NtQuerySystemInformation(2)`)
  - DXGI VRAM budget & live usage (`IDXGIAdapter3::QueryVideoMemoryInfo`)
  - Network TX/RX Mbps & active sockets (`iphlpapi!GetIfTable2`, `GetTcpTable2`)
  - Parallel drive free/total space (`D:\`, `E:\`, `Q:\`)
- [ ] Build `PortalHttpServer` (`:8080`) inside `XBVault.Xbox.Uwp`:
  - Serves static SPA from `ms-appx:///wwwroot/` (no external CDN dependencies so it works offline on LAN!).
  - Streams `WS /ws/telemetry` @ 2 Hz and `WS /ws/jobs` (install/download/copy progress).
  - Exposes `/api/store/*`, `/api/apps/*`, `/api/system/overview`, and streaming multipart `.msix`/`.zip` drag-and-drop install (`POST /api/store/upload-install`).
  - Protects mutating routes with `X-Portal-Control: 1` (+ optional 4-digit TV PIN).
- [ ] Render a scannable **QR code on the TV** (`ZXing.Net`) pointing to `http://<xbox-ip>:8080`.
- **Done when:** Scanning the TV QR code on a phone/PC opens the full Web Portal with smooth live 2 Hz graphs (8-core CPU, 5 GB RAM, 4.1 GB VRAM, NVMe I/O, LAN Mbps) and lets you drag-and-drop an `.msix` from the browser to install natively on Xbox.

### Milestone M3 — Unified File Manager & NAS/USB Installer (~2 days)
- [ ] Port `NativeFs`, `WarmDriveProbesAsync`, `FileOperations`, `ArchiveBrowser`, and `NetworkProviderFactory` (SMB2/FTP/SFTP/WebDAV) from `x-files-uwp`.
- [ ] Expose `/api/fs/{drives,list,download,upload,mkdir,rename,copy,move,delete,extract}` with true streaming upload/download (handles multi-GB ROM/ISO files without buffering in RAM!).
- [ ] Add **"Install from USB / NAS"** action: select any `.msix`/`.zip` on `E:\` or an SMB2 share → stage to `TempState` → install via `PackageManager`.
- **Done when:** You can upload a 2 GB ISO from a browser straight to `E:\ROMs` and install an `.msix` directly from a USB stick or LAN SMB share.

### Milestone M4 — Integrated Dev Lab, Probes & Dynamic Runner (~1–2 days)
- [ ] Link `harness/xbox-probe/src/probe_{memory,memx,bench,d3d12,api,network,exec}.cpp` into `XBVault.Xbox.Native`.
- [ ] Add a **"Dev Lab"** tab to the Web Portal SPA:
  - One-click hardware benchmarks (CPU 6-core stress, LZ4/zstd codec matrix, IoRing NVMe 2 GB/s, ZRAM v2 12 GB pager) plotted directly into charts.
  - Interactive PE Export explorer, WinRT class tester, and D3D12 `OPTIONS..OPTIONS12` inspector.
  - Phase 2 dynamic execution panel: Win64 FFI caller, Dual-View x64 micro-runner, and <1 s compiled `.dll` upload/run console + live log tail.
- **Done when:** All `xbox_probe_mcp.py` probes work against `xb-vault-uwp` directly, and the browser UI renders live benchmark results without needing CLI scripts.

### Milestone M5 — Smart Save Management & Optional `:11443` Bridge (~2 days)
- [ ] **Native zero-loopback save hub:** Support backing up/restoring shared USB (`E:\Saves` / `E:\Game Vault`) and `D:\DevelopmentFiles` folders to `.zip` or SMB/SFTP/GoFile.
- [ ] **Optional Device Portal (`:11443`) plugin** (ported from `x-files-uwp/DevicePortalService.cs` + `xb-homebrew-vault/PortalAppFilesService.cs` + `PackageMigrationService.cs`):
  - Clearly marked *"Optional Power-User Mode (requires PC companion or temporary loopback exemption)"*.
  - When connected, unlocks cross-app `LocalState` Coexist/Swap save migration, HDMI screenshots (`/ext/screenshot`), console reboot/shutdown, crash dumps, and `DefaultUWPContentTypeToGame` status.
- **Done when:** Core app works 100% standalone without `:11443`, and enabling the optional bridge seamlessly unlocks cross-app `LocalState` backup/restore.

### Milestone M6 — Release Pipeline & Polish (~1 day)
- [ ] GitHub Actions `windows-2025` workflow building `XBVault.Xbox.Native` + `XBVault.Xbox.Uwp` `.msix` + release ZIP with `Microsoft.VCLibs.x64.14.00.appx`.
- [ ] Self-update check against GitHub Releases (note: UWP cannot overwrite its own running binary silently while active without OS restart — document/test `AddPackageAsync` self-update restart flow explicitly on retail Xbox!).
- **Done when:** Clean CI artifact installs on a second console with zero manual steps beyond standard sideloading.

---

## 4. Verified Platform Risks & Mandatory Mitigations

Every risk below was observed live on retail Xbox Series X (`26100.9691`) or
confirmed in shipping ports:

| Risk / Trap | Evidence | Mandatory Mitigation in `xb-vault-uwp` |
| --- | --- | --- |
| `PackageManager.AddPackageAsync("http://...")` fails `0x80073CF0` | Live Series X (`0.1.0.5`) | Always download `.msix` + deps to `TempState` first and pass `file:///Q:/...` URIs. |
| Dev storage full aborts updates with `0x80070070` | Field report ("Game Vault") + Series X `Q:\` = `30 GB` | Check `GetDiskFreeSpaceExW` before staging; always delete `TempState\staging\` in `finally` blocks; offer a 1-click "Clean Staging Cache" button. |
| `PackageManager` registers for active user SID only (`UserMgr2` vs `DefaultAccount`) | Field report + `deploy-xbox.ps1` | Document single-user behavior; sort/dedupe by highest version if duplicate entries appear. |
| Serial drive scan `A:\..Z:\` stalls **21.5 s** | Live `portal_apis_probe` + `x-files-uwp` (`~210 ms/denied drive`) | Port `WarmDriveProbesAsync()` (`Parallel.ForEach` over candidate drives at startup) and cache results. |
| Cross-app `LocalState` returns `ERROR_ACCESS_DENIED (5)` / `0x80070005` | Live Series X (`Q:\...\Packages\*` + `ApplicationDataManager`) | Never block core Store on cross-app `LocalState`; put cross-app save migration under optional `:11443` / PC Companion mode. |
| STA WinRT UI classes (`FolderPicker`, `MediaCapture`) hang HTTP worker threads | Live Series X (`task-516` hang) | Marshal all UI-bound WinRT activations to `CoreDispatcher`; never call them from background HTTP threads. |
| `checknetisolation loopbackexempt` resets on console reboot | Field report ("Game Vault") | Zero dependency on loopback for Store, File Manager, Web Portal, Telemetry, or Dev Lab. |
| Only ~6 real cores of CPU capacity across 8 logical threads | Live Series X (`probe_bench` `6.12×` cap) | Cap concurrent download/extract/hash worker pools to ≤ 4 threads so TV UI & WebSocket graphs stay at 60 fps. |
| Tile-launch crash if `OutputDebugString` runs or `Activate()` is delayed | `scummvm-uwp 58a476e` + `xbox-probe` | Gate all debug output behind `IsDebuggerPresent()` and call `Window.Current.Activate()` before starting `:8080`. |
