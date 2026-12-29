# On-Xbox Web Portal, Homebrew Store & System Manager Blueprint

Architectural specification and empirically verified API map for building a
**self-hosted Web Portal, Homebrew Store, File Manager, Live Telemetry Dashboard,
and Probe Console running natively inside an Xbox Series X|S Dev Mode UWP app**
— unifying proven techniques from:

- **[`x-files-uwp`](https://github.com/marcelofrau/x-files-uwp)** (native C#/XAML
  Xbox file manager, `v1.8.0.1527`)
- **[`xb-homebrew-vault`](https://github.com/marcelofrau/xb-homebrew-vault)**
  (.NET 10 / Avalonia desktop catalog, installer & tool suite, `v2.3.0`)
- **[`harness/xbox-probe`](../harness/xbox-probe)** (live Series X probe
  harness, `v0.1.0.7`–`v0.1.0.9`)

Every native API claim below was **verified live on a retail Xbox Series X**
(`OS 10.0.26100.9691`, Game Mode, `debugger: false`) on 2026-12-29.

---

## 1. Architecture: One Xbox App, Two Frontends, Zero Loopback Friction

Unlike traditional Xbox homebrew stores that rely on the user running SSH +
`checknetisolation loopbackexempt` (which **does not survive console reboots**!)
to reach SystemOS Device Portal (`127.0.0.1:11443`), an **On-Xbox Portal** hosts
its own HTTP + WebSocket server directly inside the UWP app (`0.0.0.0:8080`)
and performs package management, telemetry, file I/O, and probes natively:

```mermaid
flowchart TB
    subgraph CLIENTS["Zero-Setup Clients (No TLS Warnings, No CSRF, No CheckNetIsolation)"]
        PC["PC / Phone / Tablet Browser on LAN
        http://&lt;xbox-ip&gt;:8080 (SPA + WebSocket Graphs)"]
        TV["Xbox TV Gamepad-First UI
        Native XAML / ImGui OR Intra-Process WebView
        (http://127.0.0.1:8080 works WITHOUT loopbackexempt!)"]
    end

    subgraph APP["On-Xbox Portal & Store App (UWP Game Mode, x64)"]
        SRV["Embedded HTTP/1.1 + WebSocket Server (:8080)
        internetClientServer + privateNetworkClientServer"]
        STORE["Store & Catalog Engine (from xb-homebrew-vault)
        catalog.json + URL Resolvers + Dep Filter + ZIP Extract"]
        PKG["Native Package Engine (rescap:packageManagement)
        PackageManager: List / Install / Uninstall + AppListEntry Launch"]
        FS["Multi-Backend File & Network Engine (from x-files-uwp)
        NativeFs (*FromAppW -> kernel32 -> Storage)
        D:\, E:\ USB, SMB2, FTP/FTPS, SFTP, WebDAV, SharpCompress"]
        TELEM["Native Telemetry & Probe Core (C++ DLL / P/Invoke)
        NtQuerySystemInformation (CPU/Perf/Procs)
        DXGI VRAM • iphlpapi GetIfTable2 • Phase 2 FFI/x64/DLL Runner"]
        OPT["Optional Bridge (Only if User Enables Companion/Loopback)
        SystemOS :11443 for Cross-App LocalState, Screenshots, Reboot"]
    end

    PC <-->|"LAN HTTP/WS :8080"| SRV
    TV <-->|"In-Process / 127.0.0.1:8080"| SRV
    SRV --> STORE --> PKG
    SRV --> FS
    SRV --> TELEM
    SRV -.->|"Optional"| OPT

    style SRV fill:#1f6feb,color:#fff
    style PKG fill:#238636,color:#fff
    style TELEM fill:#238636,color:#fff
    style FS fill:#238636,color:#fff
    style OPT fill:#9e6a03,color:#fff
```

### Why the Dual-Frontend Model Works Without Loopback Exemption
- **PC/Phone/Tablet browser (`http://<xbox-ip>:8080`):** Plain LAN HTTP/WS
  (`internetClientServer` + `privateNetworkClientServer`) — drag-and-drop
  `.msix` uploads, live CPU/RAM/GPU/Net/Disk charts, remote file browser, and
  interactive probe console from any device on the local network.
- **TV UI (Gamepad-First):** Either native C#/XAML (using `x-files-uwp`'s 125 Hz
  `GamepadInputService`) or an in-process UI hitting `127.0.0.1:8080`. As
  proven in [docs/native-package-management.md](native-package-management.md),
  **intra-process loopback (`127.0.0.1`, `::1`, and own LAN IP) works out of
  the box** with zero `CheckNetIsolation`!

---

## 2. Live-Verified Native API Map (Retail Xbox Series X `26100.9691`)

All APIs below were probed directly inside `xbox-probe` (`debugger: false`,
Game Mode, `5,120 MB` ceiling) using the Phase 2 dynamic module runner:

### A. Real-Time Telemetry & Graphing APIs (CPU, RAM, GPU, Disk, Network)

| Dashboard Widget / Graph | Native API Inside UWP | Live Series X Result (`26100.9691`) | Notes for Graphing |
| --- | --- | --- | --- |
| **Per-Core CPU % (8 threads / ~6 real cores)** | `ntdll!NtQuerySystemInformation(SystemProcessorPerformanceInformation = 8)` | **`status = 0`, `cores = 8`** | Compute `100 * (dKernel + dUser - dIdle) / (dKernel + dUser)` every 500 ms. Remember UWP VM delivers ~6 cores of throughput across 8 logical CPUs ([bench §1](experiments/2026-12-29-bench-stress-codec-zram.md)). |
| **VM RAM, Commit, Page Faults, Syscalls, I/O MB/s** | `ntdll!NtQuerySystemInformation(SystemPerformanceInformation = 2)` | **`status = 0`, `344 B`**: `avail_mb = 5092.37`, `committed_mb = 31.69`, `commit_limit_mb = 5120`, `page_faults`, `ctx_switches`, `sys_calls`, `io_read_mb = 16541.4`, `io_write_mb = 18500.6` | Delta `io_read_mb` / `io_write_mb` per second gives real-time **NVMe I/O throughput graphs**! |
| **App RAM & Pressure Level** | `Windows.System.MemoryManager` (`AppMemoryUsage`, `AppMemoryUsageLimit`, `AppMemoryUsageLevel`) | **`32.05 / 5,120 MB`**, `level = 0..2` | Instant App Mode (`~1 GB`) vs Game Mode (`5,120 MB`) badge. |
| **GPU / VRAM Budget & Live Usage** | `IDXGIAdapter3::QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL)` | **`budget_mb = 4147.2`, `usage_mb = 20.72`, `avail_res_mb = 2188.8`** | Shares the same 5,120 MB commit pool with CPU RAM. |
| **Network TX/RX Throughput, Link Speed, Errors** | `iphlpapi.dll!GetIfTable2`, `GetIfTable`, `GetTcpTable2` (via `GetProcAddress`) | **`GetIfTable2 = true`, `status = 0`, `iface_count = 13`** | Delta `InOctets` / `OutOctets` gives real-time **LAN/Wi-Fi Mbps graphs**; `GetTcpTable2` lists active sockets! |
| **VM Process Census** | `ntdll!NtQuerySystemInformation(SystemProcessInformation = 5)` | **`status = 0`, `count = 2`** (`SystemIdle` + self PID, threads, handles, working set MB) | Confirms the UWP VM isolates each app (you see self + idle, not SystemOS processes). |
| **Storage Capacity (Internal & USB)** | `GetDiskFreeSpaceExW` | **`D:\` (`25 GB` / `14.0 GB` free), `E:\` (`2,794.5 GB` / `2,310.6 GB` free), `Q:\` (`30 GB` / `16.08 GB` free)** | Live storage bars for Dev storage, `LocalState`/`TempState`, and USB media drives. |
| **Display / HDMI Telemetry** | `HdmiDisplayInformation::GetForCurrentView()` | **Live** (`2160p`/`1080p`, refresh rate, color depth, HDR) | Plus `DisplayRequest::RequestActive()` keeps the TV awake while serving the portal. |

### B. WinRT System, Diagnostics & Package Management APIs

Verified via `RoGetActivationFactory` on retail Series X (`26100.9691`):

| WinRT Class | Activation Result | Portal / Store Use Case |
| --- | --- | --- |
| `Windows.Management.Deployment.PackageManager` | **`0x00000000`** (`rescap:packageManagement`) | Enumerate all 55+ packages, install local `file:///.../*.msix` + deps (`4.9 s`), uninstall (`3.7 s`). |
| `Windows.ApplicationModel.PackageCatalog` | **`0x00000000`** | Subscribe to live install/update/uninstall events to refresh the Web UI automatically. |
| `Windows.ApplicationModel.Core.AppListEntry` | **`0x00000000`** | Read `DisplayName`, `Logo`, and launch installed apps directly via `LaunchAsync()`. |
| `Windows.System.Launcher` | **`0x00000000`** | Protocol URI launching (`LaunchUriAsync`) & store/helper deep links. |
| `Windows.System.Diagnostics.SystemDiagnosticInfo` | **`0x00000000`** | High-level CPU/memory usage snapshot without P/Invoke. |
| `Windows.System.Diagnostics.ProcessDiagnosticInfo` | **`0x00000000`** | Current process CPU, disk I/O, and memory diagnostics. |
| `Windows.System.Diagnostics.AppDiagnosticInfo` | **`0x00000000`** | App resource group inspection & memory/energy state. |
| `Windows.System.Power.PowerManager` | **`0x00000000`** | Power state telemetry. |
| `Windows.System.User` | **`0x00000000`** | Signed-in user context (display name / picture). |
| `Windows.Devices.Enumeration.DeviceInformation` | **`0x00000000`** | Enumerate connected USB storage, audio devices, HID/optical devices. |
| `Windows.System.Profile.SystemIdentification` | **`0x00000000`** | Device identity / console metadata. |
| `Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation` | **`0x00000000`** | Friendly hostname, OS, SKU (`Xbox`). |
| `Windows.Management.Core.ApplicationDataManager` | **`0x80070005` (Access Denied)** | Cannot open other apps' `ApplicationData` folders natively (see §4). |

> [!WARNING]
> **Avoid calling `RoGetActivationFactory` for UI-only STA classes (`FolderPicker`,
> `MediaCapture`) from a non-UI background HTTP thread.** In live testing on
> Series X `26100.9691`, probing STA UI classes on the HTTP worker thread caused
> a thread hang; always marshal picker/UI WinRT activations to the `CoreDispatcher`.

### C. Filesystem Visibility Inside UWP (`broadFileSystemAccess` + `runFullTrust` + `removableStorage`)

Measured live on retail Series X (`26100.9691`) comparing `*FromAppW` vs. plain
`kernel32.dll!FindFirstFileW`:

| Path / Volume | `*FromAppW` | `kernel32.dll` | Meaning for Web File Manager |
| --- | --- | --- | --- |
| `D:\` (`25 GB` Dev drive) | **OK** (`23` items in `D:\DevelopmentFiles`) | **OK** | Browse Dev storage, loose apps (`D:\DevelopmentFiles`), and `D:\DevelopmentFiles\WindowsApps` (`131` dirs). |
| `E:\` (External USB, `2.79 TB`) | **OK** | **OK** | Full read/write for ROMs, ISOs, `.msix` installers, save backups. Always keep `x-files-uwp`'s `kernel32.dll` fallback for drives without `ALL APPLICATION PACKAGES` ACLs! |
| `Q:\Users\UserMgr2\...\<Self>\` (`LocalState`, `TempState`) | **OK** (`16.08 GB` free / `30 GB`) | **OK** | Stage downloaded `.msix`/deps for `PackageManager`, store SQLite DB, catalog cache, ZRAM cold files. |
| `Q:\Users\UserMgr2\AppData\Local\Packages\*` (other apps) | **Denied (`err = 5`)** | **Denied (`err = 5`)** | Cross-app `LocalState` is strictly sandboxed by the OS (see §4). |

> [!IMPORTANT]
> **Critical performance trap verified on Series X:** Probing non-existent or
> access-denied drive letters (`A:\`..`Z:\`) costs **~210–400 ms per denied
> letter**. Scanning `A:\`..`Z:\` serially took **21.5 seconds** in our live
> probe! Always copy `x-files-uwp`'s `WarmDriveProbesAsync()` pattern
> (`DirectoryScanner.cs:155-235`): probe candidate Xbox drives (`C, D, E, G, J,
> L, M, N, O, Q, S, T, U, V, X, Y`) **in parallel on a background thread pool
> at startup** and cache accessibility for the session.

---

## 3. Feature Synthesis: What to Pull From `x-files-uwp`, `xb-homebrew-vault` & `xbox-probe`

Almost every subsystem needed for a production **On-Xbox Web Portal + Store +
Manager** already exists in battle-tested code across your three repositories:

| Subsystem | Proven Source (`repo/path:line`) | Reuse Strategy Inside On-Xbox Portal |
| --- | --- | --- |
| **Multi-Backend Filesystem (`NativeFs`)** | `x-files-uwp/XFiles/FileSystem/NativeFs.cs:11-26, 200-289`, `FileOperations.cs:25-115` | Port directly! Probes `*FromAppW` -> plain `kernel32.dll` -> `Windows.Storage` and caches the winning backend per volume root (`E:\`, `D:\`, `\\smb\share`). Prevents `ERROR_ACCESS_DENIED (5)` on external USB drives. |
| **Parallel Drive Discovery** | `x-files-uwp/XFiles/FileSystem/DirectoryScanner.cs:96-235` | Port `WarmDriveProbesAsync()` (`Parallel.ForEach` over `GetLogicalDrives()` + Xbox XVD letters). Cuts startup drive scan from ~3.4–21 s to <400 ms. |
| **Archive Browsing & Extraction** | `x-files-uwp/XFiles/FileSystem/ArchiveBrowser.cs:29-75` (`SharpCompress 0.34.2`) | Virtual folder browsing & extraction of `.zip`/`.7z`/`.rar` (ROM packs AND `.zip`-wrapped homebrew releases containing `.msix` + `Dependencies/`). |
| **Network Share Clients (SMB2 / FTP / SFTP / WebDAV)** | `x-files-uwp/XFiles/Network/NetworkProviderFactory.cs:1-65` (`SMBLibrary`, `FluentFTP`, `SSH.NET`) | Lets the Xbox Portal mount a NAS/PC share directly to install `.msix` packages or copy ROMs/saves straight from LAN without a browser upload! |
| **125 Hz Gamepad Input + Blade XYFocus** | `x-files-uwp/XFiles/Navigation/GamepadInputService.cs:18-165` | Background 8 ms `Gamepad.GetCurrentReading()` thread (bypasses Xbox Dev Mode's ~50 ms `DispatcherTimer` floor) + enumerate `Gamepad.Gamepads` on startup. |
| **File Previews, QR Share & URL Downloads** | `x-files-uwp/XFiles/Services/{FilePreviewService,PdfPreviewService,FileShareService,DownloadService}.cs` | Reuse `DownloadService` direct-link resolvers, `ZXing.Net` QR code generator (display QR on TV pointing straight to `http://<xbox-ip>:8080` so a phone scans and opens the Web Portal in 1 second!), and text/image/ROM previews. |
| **Homebrew Catalog & Auto-Updates** | `xb-homebrew-vault/XBVault/Services/CatalogApiService.cs:20-122`, `Models/CatalogApi.cs:12-95`, `Configuration/AppUrls.cs:10-20` | 100% pure .NET `HttpClient` + JSON! Fetches `emulationrevival.github.io/api/catalog.json` (`schemaVersion: 1`, 6 h cache + stale fallback) + `package-overrides.json` identity map. |
| **Release URL Resolver & Dep Classifier** | `xb-homebrew-vault/XBVault/Services/UrlResolverService.cs:15-100`, `PackageInstallService.cs:34-43` | Resolves GitHub Releases (`expanded_assets` fallback), GoFile, Google Drive, OneDrive -> filters `x64`/`neutral` packages -> auto-classifies dependencies (`microsoft.|vclibs|.net.core|ui.xaml|windowsappsdk|directx|webview2`) and strips `.cer`/`.pfx`/`.appxsym`. |
| **Update-All Multi-Step Pipeline** | `xb-homebrew-vault/XBVault/ViewModels/UpdateAllWizardViewModel.cs` | Compare catalog versions against `PackageManager.FindPackagesForUser("")`, download `.msix` + deps to `TempState`, and install sequentially via `PackageManager.AddPackageAsync`! |
| **Native PackageManager Install/Uninstall** | `harness/xbox-probe/src/main.cpp` (`rescap:packageManagement`) | Replaces Device Portal `:11443` `POST/DELETE /api/app/packagemanager/package` completely — zero loopback, zero SSH, installs self-signed `.msix` in ~4.9 s! |
| **Live Probes, Benchmarks & Phase 2 Dynamic Runner** | `harness/xbox-probe/src/{probe_memory,probe_network,probe_api,probe_d3d12,probe_exec,probe_memx,probe_bench}.cpp` | Expose all memory, ZRAM pager, IoRing NVMe, CPU stress, D3D12 caps, PE export walker, Win64 FFI (`call`), Dual-View x64 (`exec_x64`), and <1 s compiled `.dll` upload directly inside the Web Portal's **Dev Lab / Probes** tab! |
| **Keep-Awake & Direct2D Status Telemetry** | `harness/xbox-probe/src/main.cpp` (`DisplayRequest::RequestActive()`) | Prevents TV dimming/idle suspension during long downloads, archive extractions, or remote web portal sessions. |

---

## 4. Hard Sandbox Boundaries & Production Traps (Complete Transparency)

Knowing **exactly** where the UWP sandbox stops prevents wasted engineering
effort and lets you design clean fallbacks:

### What Works 100% Natively vs. What Still Needs Device Portal (`:11443`) / PC

| Capability | 100% Native On-Xbox? | Fallback / Workaround |
| --- | :---: | --- |
| Browse catalog, resolve GitHub/GoFile/GDrive URLs, download `.msix` + deps | **YES** | — |
| List installed apps, install/update/uninstall `.msix` + deps | **YES** (`rescap:packageManagement`) | Always download to `TempState`/`LocalState` first (`file:///...`); `http://` URIs fail `0x80073CF0`. |
| Launch installed apps | **YES** (`AppListEntry.LaunchAsync()`) | — |
| Live graphs: Per-Core CPU %, VM Commit/RAM, GPU VRAM, NVMe I/O MB/s, Network TX/RX Mbps, Drive Space | **YES** (`NtQuerySystemInformation`, `DXGI`, `GetIfTable2`, `GetDiskFreeSpaceExW`) | Stream over WebSocket `/ws/telemetry` @ 2 Hz to the Web Portal SPA. |
| Full File Manager (Internal `D:\`, USB `E:\`, Archives, SMB2/FTP/SFTP/WebDAV, HTTP drag-and-drop upload/download) | **YES** (`NativeFs` + `SharpCompress` + embedded HTTP) | — |
| Full Hardware/API Probes, Benchmarks, Win64 FFI, Dual-View x64 & Compiled DLL Upload | **YES** (`xbox-probe` core) | — |
| **Backup/Restore OTHER apps' `LocalState` saves** (`Q:\...\Packages\<other>\LocalState`) | **NO** (`err=5` / `0x80070005`) | 1) Prefer USB `E:\` / `D:\DevelopmentFiles` shared save dirs in your own ports; 2) Optional **PC Companion** (`xb-homebrew-vault`) or optional `127.0.0.1:11443` bridge when user ran `checknetisolation`. |
| **HDMI Screenshot of other apps** (`/ext/screenshot`), **Reboot/Shutdown** (`/api/control/*`), **Terminate/Suspend other apps**, **Crash Dumps of other apps**, **Toggle `DefaultUWPContentTypeToGame`** | **NO** (SystemOS Device Portal only) | Expose an optional "Connect Device Portal (Optional)" setting (works automatically from PC browser via proxy or via `127.0.0.1:11443` if loopback-exempted). |
| **Self-exempt loopback** (`checknetisolation loopbackexempt -a`) | **NO** (and **resets on reboot!**) | Do **not** depend on loopback for core Store/Portal features — treat it strictly as an optional power-user toggle. |
| **USB NTFS `icacls` repair** | **NO** (Windows PC admin tool) | Keep in `xb-homebrew-vault` desktop companion (and mitigate on Xbox by declaring `removableStorage` + `expandedResources` + `NativeFs` `kernel32.dll` fallback). |

### Production Field Traps Discovered on Retail Xbox Series X

1. **`PackageManager` multi-user registration caveat:** Third-party field reports
   ("Game Vault", [bench §5](experiments/2026-12-29-bench-stress-codec-zram.md))
   and our own `deploy-xbox.ps1` testing show Xbox Dev Mode maintains multiple
   user SIDs (`UserMgr2` vs `DefaultAccount`). `AddPackageAsync` registers for
   the current user; `FindPackagesForUser("")` lists current user packages.
   Always handle `ERROR_DISK_FULL (0x80070070)` explicitly by checking
   `GetDiskFreeSpaceExW(L"Q:\\")` and `D:\` before staging large `.msix` files,
   and clean up `TempState` staging zips immediately after install!
2. **`0x80073CF0` on remote URIs:** `PackageManager::AddPackageAsync("http://...")`
   fails immediately on Xbox (`0x80073CF0`). Always download the `.msix` (and
   all dependency `.appx`/`.msix` files) to `TempState` first, then pass
   `file:///Q:/...` URIs (plus `dependencyPackageUris` vector!).
3. **Always bump the 4th version component** when shipping updates to the Portal
   app itself (`0.1.0.N`) so Xbox refreshes AppContainer WFP inbound firewall
   rules for `:8080`.
4. **Never call `OutputDebugString` when `!IsDebuggerPresent()`** and call
   `CoreWindow::Activate()` before starting background servers (prevents the
   retail tile-launch kill).
5. **Size background worker pools to ≤ 6 threads** (measured Zen 2 UWP VM
   throughput ceiling is `6.12×` even though `hardware_concurrency() == 8`).

---

## 5. On-Xbox Web Portal REST + WebSocket API Specification

Recommended unified API surface served by the Xbox app on `:8080` (with
`X-Portal-Control: 1` or optional PIN/session token on mutating endpoints):

```mermaid
sequenceDiagram
    participant UI as Browser SPA (PC/Phone) or TV WebView
    participant HTTP as Xbox Portal HTTP/WS Server (:8080)
    participant TELEM as Telemetry Sampler (500 ms loop)
    participant STORE as Store / PackageManager
    participant FS as NativeFs / Network Shares

    UI->>HTTP: GET / (serves embedded React/Prettier/Vanilla SPA from app package)
    UI->>HTTP: WS /ws/telemetry (2 Hz stream)
    loop Every 500 ms
        TELEM-->>UI: {cpu_8core[], ram_mb, vram_mb, io_r_mbs, io_w_mbs, net_rx_mbps, net_tx_mbps, drives[]}
    end
    UI->>HTTP: GET /api/store/catalog (cached catalog.json + installed diff)
    UI->>HTTP: POST /api/store/install {id, download_url, deps[]}
    HTTP->>STORE: Download -> Extract -> Stage to TempState -> AddPackageAsync(file:///, deps)
    STORE-->>UI: WS /ws/jobs progress (downloading -> extracting -> installing -> done)
    UI->>HTTP: POST /api/apps/launch {pfn}
    STORE->>STORE: AppListEntry::LaunchAsync()
    UI->>HTTP: GET /api/fs/list?path=E:\ROMs (or POST /api/fs/upload streaming)
    HTTP->>FS: NativeFs (*FromAppW -> kernel32 fallback)
    FS-->>UI: Directory listing / streamed file
```

### Complete Endpoint Map

| Group | Method & Path | Function |
| --- | --- | --- |
| **Dashboard & Live Graphs** | `WS /ws/telemetry` | 2 Hz JSON stream: per-core CPU (8 cores), VM commit/avail/page-faults, App RAM usage/limit/level, DXGI VRAM usage/budget, NVMe Read/Write MB/s, Net TX/RX Mbps, drive free space, active job progress. |
| | `GET /api/system/overview` | Console model, OS build, Zen 2 CPUID, HDMI mode, LAN IPs, uptime, QR URL, Game vs App mode. |
| **Store & App Lifecycle** | `GET /api/store/catalog` | Fetches/caches `catalog.json` + `package-overrides.json` + computes `installed` / `update_available` badges against `PackageManager`. |
| | `POST /api/store/install` | Downloads URL (GitHub/GoFile/GDrive/direct) or accepts multipart `.msix`/`.zip` drag-and-drop -> extracts -> resolves `VCLibs`/deps -> installs natively via `PackageManager::AddPackageAsync`. |
| | `GET /api/apps` | Lists installed packages (`PackageFullName`, `FamilyName`, `Version`, `DisplayName`, `Logo` URL, `InstalledLocation`, `CanLaunch`). |
| | `POST /api/apps/launch` | Launches app natively via `AppListEntry::LaunchAsync()`. |
| | `DELETE /api/apps/{fullName}` | Uninstalls package natively via `PackageManager::RemovePackageAsync()`. |
| | `WS /ws/jobs` | Real-time download/extract/install/copy progress & cancellation. |
| **File Manager & Shares** | `GET /api/fs/drives` | Cached parallel drive census (`D:\`, `E:\` USB, `Q:\`, configured SMB2/FTP/SFTP/WebDAV mounts). |
| | `GET /api/fs/list?path=...` | Directory or archive (`.zip`/`.7z`/`.rar`) listing via `NativeFs` + `SharpCompress`. |
| | `GET /api/fs/download?path=...` | Range-capable file streaming download (`Content-Disposition`). |
| | `POST /api/fs/upload?path=...` | Chunked/streaming upload directly to `E:\`, `D:\`, `LocalState`, or mounted SMB/SFTP share (up to multi-GB ROM/ISO files!). |
| | `POST /api/fs/{mkdir,rename,copy,move,delete,extract}` | Background file operations with live progress on `/ws/jobs`. |
| **Probes, Benchmarks & Dev Lab** | `POST /api/probe/memory/{info,limit,sweep,apis,combined,deep,pager,x}` | Full `xbox-probe` memory & ZRAM exploration suite. |
| | `POST /api/probe/bench` | Live CPU stress, LZ4/zstd codec, IoRing NVMe, and ZRAM v2 benchmarks. |
| | `POST /api/probe/network/{adapters,loopback,connect}` | Network & IPC diagnostics. |
| | `POST /api/probe/{api,d3d12}` | PE export walker, WinRT class prober, full D3D12 feature matrix. |
| | `POST /api/probe/{call,exec_x64}` | Phase 2 Win64 FFI caller & Dual-View RW/RX x64 micro-runner. |
| | `POST /api/probe/module/{upload,run,list,unload}` | Phase 2 <1 s compiled C++/Rust `.dll` loader (`memory_pe64` & `native_loadlibrary`). |
| | `GET /api/logs?since=<seq>` | Ring-buffered live console logs (mirrored on the TV HUD). |

---

## 6. Recommended Tech Stack & Phased Implementation Roadmap

### Best Stack Choice: Hybrid C#/XAML UWP + Native C++17 Companion DLL
Rather than rewriting `x-files-uwp` and `xb-homebrew-vault` from scratch in raw
C++ Win32, the highest-leverage architecture is a **hybrid UWP app**:

1. **C#/XAML UWP Host (`.NET` / `x64`, `UseDotNetNativeToolchain=false`):**
   - Directly reuses **~80% of `x-files-uwp`** (`NativeFs`, `DirectoryScanner`,
     `ArchiveBrowser`, `SMBLibrary`/`FluentFTP`/`SSH.NET`/WebDAV, `125 Hz
     GamepadInputService`, `ZXing.Net` QR code, `BladeTheme` TV UI) **and
     ~80% of `xb-homebrew-vault`** (`CatalogApiService`, `UrlResolverService`,
     `PackageInstallService`, dependency regexes, `UpdateAllWizard`).
   - Calls `Windows.Management.Deployment.PackageManager` directly in C# `async/await`
     (much cleaner than C++/CX!).
   - Serves the embedded Web Portal SPA (`wwwroot/` packaged in the `.msix`) +
     WebSocket telemetry using a lightweight `TcpListener` / Kestrel-free HTTP/WS
     server (zero external runtime issues on UWP).
2. **Native C++17 Companion DLL (`xbox_portal_native.dll`, compiled with MSVC `v145`):**
   - P/Invoked from C# for the low-level telemetry and probe endpoints:
     - `NtQuerySystemInformation` (per-core CPU, SystemPerf, VM process list)
     - `IDXGIAdapter3::QueryVideoMemoryInfo` (GPU VRAM)
     - `iphlpapi!GetIfTable2` / `GetTcpTable2` (Network TX/RX)
     - All `xbox-probe` memory/D3D12/PE/bench/ZRAM/Phase 2 dynamic module endpoints.
3. **Manifest Capabilities Required:**
   ```xml
   <Capabilities>
     <Capability Name="internetClient" />
     <Capability Name="internetClientServer" />
     <Capability Name="privateNetworkClientServer" />
     <uap:Capability Name="removableStorage" />
     <rescap:Capability Name="broadFileSystemAccess" />
     <rescap:Capability Name="runFullTrust" />
     <rescap:Capability Name="expandedResources" />
     <rescap:Capability Name="packageManagement" />
     <rescap:Capability Name="codeGeneration" />
   </Capabilities>
   ```

### Phased Build Plan

| Phase | Deliverable | Key Proof / Milestone |
| --- | --- | --- |
| **M1 — Core Portal + Telemetry** | C# UWP host + `xbox_portal_native.dll` + HTTP/WS `:8080` + TV QR screen (`DisplayRequest` keep-awake) | Open `http://<xbox-ip>:8080` from PC/phone and watch live 2 Hz graphs for 8-core CPU, 5 GB RAM, 4.1 GB VRAM, NVMe I/O, and LAN Mbps. |
| **M2 — Native Homebrew Store** | Port `CatalogApiService` + `UrlResolverService` + `PackageManager` install/uninstall/launch + drag-and-drop `.msix` upload | Install, update, launch, and uninstall `Ymir` / `gopher64` / `xbox-probe` from TV or browser with **zero PC tools, zero SSH, zero loopback**. |
| **M3 — Unified File & Share Manager** | Port `NativeFs` + `WarmDriveProbesAsync` + `SharpCompress` + SMB2/FTP/SFTP/WebDAV + chunked browser upload | Browse `D:\`, `E:\` USB (2 TB+), archives, and NAS shares from both TV and browser. |
| **M4 — Integrated Dev Lab & Probes** | Wire `xbox-probe` memory/ZRAM/IoRing/D3D12/PE/FFI/x64/DLL-runner endpoints into the Web Portal "Dev Lab" tab | Full browser-based Xbox hardware lab + one-click benchmark charts + live DLL runner. |
| **M5 — Optional Device Portal Bridge** | Optional user-configured `:11443` connector (or PC companion link) | Unlocks cross-app `LocalState` save backup/restore, HDMI screenshots, reboot, and crash dumps when desired. |
