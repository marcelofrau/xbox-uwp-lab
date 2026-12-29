# Native Xbox Dev Mode App Management (`PackageManager`) & Loopback Isolation

Complete engineering reference for how Xbox Series X|S Dev Mode UWP handles
**loopback networking**, **local IPC**, and **self-contained app installation /
uninstallation / launching** — including the 2026-12-29 breakthrough proving a
**100% standalone Xbox Homebrew App Store requires ZERO loopback, ZERO SSH, and
ZERO `checknetisolation`**.

All results below were verified live on a retail **Xbox Series X**
(`OS 10.0.26100.9691`, `debugger: false`) via
[`harness/xbox-probe`](../harness/xbox-probe) (`0.1.0.1`–`0.1.0.5`).

---

## 1. Old Way (Loopback + SSH) vs. New Way (Native `PackageManager`)

```mermaid
flowchart TD
    subgraph OLD["Old Architecture (Requires External PC / Phone on Every Reboot)"]
        direction LR
        U1["User runs SSH / Vault on PC
        checknetisolation loopbackexempt -a"] -->|"lost on reboot
        or reinstall!"| APP1["UWP App on Xbox"]
        APP1 -->|"HTTPS :11443 + Basic Auth
        + CSRF + multipart"| WDP["Xbox Device Portal
        (SystemOS)"]
        WDP --> INST1["Install / List / Uninstall"]
    end

    subgraph NEW["NEW Proven Architecture (100% Standalone on Xbox — Zero SSH!)"]
        direction LR
        APP2["UWP Store App on Xbox
        <rescap:Capability Name='packageManagement'/>
        <Capability Name='internetClient'/>"] -->|"1. Normal HTTPS download
        (.msix + VCLibs.appx)"| LS["LocalState / TempState
        (Q:\...\LocalState\)"]
        LS -->|"2. PackageManager::AddPackageAsync
        (file:///.../app.msix)"| APPX["Windows Appx Deployment Engine
        (Built into Xbox Dev Mode OS!)"]
        APP2 -->|"FindPackagesForUser('')
        RemovePackageAsync(fullName)
        AppListEntry::LaunchAsync()"| APPX
    end

    style OLD fill:#30363d,color:#c9d1d9
    style NEW fill:#132a1b,color:#fff,stroke:#238636
    style APPX fill:#238636,color:#fff
```

---

## 2. Live-Verified Native `PackageManager` Results (`26100.9691`)

With the official Microsoft UWP restricted capability declared in
`Package.appxmanifest`:

```xml
<rescap:Capability Name="packageManagement" />
```

Every single store operation was tested end-to-end on retail Xbox Series X
(`0.1.0.2`–`0.1.0.5`, **zero loopback exemption, zero SSH, zero prior certificate
trust**):

| Operation | Exact Call | Measured Result | Latency | Notes |
| --- | --- | --- | --- | --- |
| **List user apps** | `PackageManager::FindPackagesForUser(L"")` | **`0x00000000` (55 packages)** | <50 ms | Returns full `Package` objects (`Id->FamilyName`, `Id->FullName`, `DisplayName`, `Version`). |
| List all-user apps | `PackageManager::FindPackages()` | `0x80070005` (`E_ACCESSDENIED`) | — | Admin-only; always use `FindPackagesForUser(L"")`. |
| Install from `http://` URI | `AddPackageAsync("http://.../app.msix", ...)` | `0x80073CF0` (Open package failed) | `481 ms` | **Trap:** Appx service refuses plain `http://` URIs directly — download to `LocalState` first! |
| **Install real self-signed `.msix`** | `AddPackageAsync("file:///Q:/.../LocalState/XboxUwpLab.StoreTest_0.1.0.1_x64.msix", nullptr, ForceApplicationShutdown)` | **`0x00000000` (`ok: true`, `ext_hr: 0`)** | **`4,897 ms`** | Installed real dev-signed `.msix` (`PackageOrigin: 5`) with **no pre-installed cert**! Appeared immediately in `InstalledPackages`. |
| **Uninstall app** | `RemovePackageAsync(L"XboxUwpLab.StoreTest_0.1.0.1_x64__z6wkybe4bv71c")` | **`0x00000000` (`ok: true`, `ext_hr: 0`)** | **`3,740 ms`** | Cleanly uninstalled the package! |
| **Launch app** | `Package::GetAppListEntriesAsync()` → `entry->LaunchAsync()` | **`0x00000000` (`count: 1`)** | — | Direct native app launch without Device Portal `/api/taskmanager/app`. |

### Standalone On-Console Store Blueprint (e.g., `xb-homebrew-vault` UWP)

1. **Manifest capabilities:**
   - `<Capability Name="internetClient" />` (download catalog & release ZIPs/MSIXs from GitHub/CDN)
   - `<rescap:Capability Name="packageManagement" />` (list/install/remove packages)
   - Optional: `<rescap:Capability Name="broadFileSystemAccess" />` + `<uap:Capability Name="removableStorage" />` (install `.msix` directly from a USB stick!)
2. **Install flow:**
   - Download the `.msix` (and any `Dependencies\x64\Microsoft.VCLibs.*.appx`) into
     `ApplicationData::Current->LocalFolder` (or `TemporaryFolder`).
   - Convert local paths to `file:///Q:/...` URIs (forward slashes!).
   - Call `PackageManager::AddPackageAsync(pkgUri, depUris, DeploymentOptions::ForceApplicationShutdown)`
     with an `IAsyncOperationWithProgress` progress bar for the TV UI!
   - Delete the downloaded `.msix` from `TempState` after install (`Q:\` has
     `~16 GB` free).
3. **Update / Uninstall / Launch flow:**
   - Enumerate installed homebrew via `FindPackagesForUser(L"")`, match by
     `PackageFamilyName`, compare `PackageVersion` against the catalog.
   - Uninstall via `RemovePackageAsync(pkg->Id->FullName)`.
   - Launch via `pkg->GetAppListEntriesAsync()` → `entry->LaunchAsync()`.
4. **Game Mode tip:** When the user enables `DefaultUWPContentTypeToGame = true`
   once in Dev Home / Settings, every app installed by the store automatically
   launches in **Game Mode (5,120 MB)**!

---

## 3. Loopback & Local IPC Internals (Complete 11-Way Matrix)

When an app **does** need local networking or SystemOS Device Portal access
(for example, browsing *other* apps' `LocalState` files like `x-files-uwp`,
taking HDMI screenshots, or toggling Dev Mode settings), here is the exact
network isolation boundary measured on retail Xbox Series X (`26100.9691`):

| Channel | Scope | Result (No Exemption) | Error / RTT |
| --- | --- | --- | --- |
| Winsock2 TCP `127.0.0.1` | **Intra-process** | **PASS** | `0` / `1.33 ms` |
| Winsock2 TCP `::1` | **Intra-process** | **PASS** | `0` / `1.24 ms` |
| Winsock2 UDP `127.0.0.1` & `::1` | **Intra-process** | **PASS** | `0` / `0.85 ms` |
| Winsock2 TCP & UDP own LAN IP (`10.0.0.98`) | **Intra-process** | **PASS** | `0` / `0.81–1.06 ms` |
| **Named Pipe (`\\.\pipe\LOCAL\...`)** | **Intra-process / AppContainer** | **PASS** | **`0` / `0.31 ms` (310 µs!)** |
| WinRT `StreamSocketListener` + `StreamSocket` (`localhost`, `127.0.0.1`, LAN IP) | **Intra-process** | **PASS** | `0x00000000` / `3.9 ms` (`localhost`) |
| `AF_UNIX` domain socket | Any | **UNSUPPORTED** | `10047` (`WSAEAFNOSUPPORT`) |
| Outbound to own HTTP server (`127.0.0.1:8765`, `10.0.0.98:8765`) | **Intra-process** | **PASS** | `0` / `1.04–10.86 ms` |
| Outbound to Device Portal (`127.0.0.1:11443`, `::1:11443`, `10.0.0.98:11443`, global IPv6 `:11443`) | **Cross-process (SystemOS)** | **BLOCKED (WFP drop)** | **`10060` (`WSAETIMEDOUT`)** |
| Outbound to Xbox SSH (`127.0.0.1:22`, `10.0.0.98:22`) | **Cross-process (SystemOS)** | **BLOCKED (WFP drop)** | **`10060` (`WSAETIMEDOUT`)** |

### Practical Consequences

- **Intra-process loopback works out of the box** (no `CheckNetIsolation` needed
  for an app talking to its own local HTTP/TCP server or using local Named Pipes
  at `310 µs` RTT!).
- **Cross-process loopback to SystemOS (`:11443`, `:22`) is silently dropped by
  WFP on every local interface** (IPv4 loopback, IPv6 loopback, RFC1918 LAN IP,
  and global IPv6!).
- **When you truly need Device Portal from inside an Xbox app** (e.g., cross-app
  `LocalAppData` file browsing in `x-files-uwp`):
  - Option A: Official `checknetisolation loopbackexempt -a -n=<PFN>` via SSH
    (`DevToolsUser@<xbox-ip>`, password from `GET /ext/smb/developerfolder`),
    automated by `xb-homebrew-vault` / `liberate-loopback.ps1` (must re-apply
    after console reboot or package reinstall).
  - Option B: A lightweight **LAN companion relay** on another LAN host
    forwarding normal LAN requests (`privateNetworkClientServer`) to
    `https://<xbox-ip>:11443` — survives Xbox reboots and reinstalls with zero
    SSH.
- **When you only need an App Store (list / install / update / uninstall /
  launch):** skip Device Portal and loopback entirely — use native
  **`Windows.Management.Deployment.PackageManager` + `rescap:packageManagement`**!
  For the complete architecture combining this with live CPU/RAM/VRAM/IO/Net
  telemetry graphs, `x-files-uwp` file management, `xb-homebrew-vault` catalog
  resolution, and `xbox-probe` tooling, see
  [docs/xbox-web-portal-blueprint.md](xbox-web-portal-blueprint.md).
