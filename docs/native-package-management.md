# Native Xbox Dev Mode App Management (`PackageManager`), `DefaultAccount` Trap & Loopback Isolation

> [!IMPORTANT]
> **2026-12-31 Hardware Erratum (Retail Xbox Series X, `OS 10.0.26100.9691`):**
> Live follow-up testing in `xb-homebrew-vault-uwp` (`0.9.3.26`–`0.9.3.30`) proved
> that while in-app `PackageManager::AddPackageAsync` returns `0x00000000`, it
> registers packages **only for `XBOX\UserMgr2` (SID `-1004`), never for
> `XBOX\DefaultAccount` (SID `-503`)** — even with `runFullTrust` or after a
> console reboot. `UserMgr2`-only packages **do not appear in Dev Home and cannot
> be launched** (`LaunchAsync() -> false`, Dev Home `0x80070490`, WDP `0x8D160120`).
>
> **Updated takeaway:** Use native `PackageManager` for **read-only listing**
> (`FindPackagesForUser`) and **offline launching** (`AppListEntry::LaunchAsync()`)
> of already-installed apps. For **installing, updating, self-updating, and
> uninstalling launchable Dev Home apps** (without SSH or loopback exemptions),
> use a **LAN Companion Relay** (proven live end-to-end with `xb-homebrew-vault 3.0.0`).
> Full measurements: [2026-12-31 `DefaultAccount` audit](experiments/2026-12-31-package-manager-defaultaccount-audit.md).

Complete engineering reference for how Xbox Series X|S Dev Mode UWP handles
**loopback networking**, **local IPC**, native **`PackageManager` user-SID
isolation**, and the **LAN Companion Relay** pattern.

All results below were verified live on a retail **Xbox Series X**
(`OS 10.0.26100.9691`, `debugger: false`) via
[`harness/xbox-probe`](../harness/xbox-probe) (`0.1.0.1`–`0.1.0.5`) and
`xb-homebrew-vault-uwp` (`0.9.3.26`–`0.9.3.30`).

---

## 1. Three Architectures Compared (Loopback vs. Native `PackageManager` vs. LAN Companion Relay)

```mermaid
flowchart TD
    subgraph OLD["Option A: Loopback Exemption + SSH (Lost on Reboot)"]
        direction LR
        U1["User runs SSH
        checknetisolation loopbackexempt -a"] -->|"lost on reboot
        or reinstall!"| APP1["UWP App on Xbox"]
        APP1 -->|"HTTPS :11443"| WDP1["Xbox Device Portal"]
    end

    subgraph NATIVE["Native PackageManager (Read-Only + Launch Only — UserMgr2 Trap!)"]
        direction LR
        APP2["UWP App on Xbox
        rescap:packageManagement"] -->|"FindPackagesForUser()
        AppListEntry::LaunchAsync()"| OK2["WORKS offline for
        DefaultAccount apps"]
        APP2 -->|"AddPackageAsync /
        RemovePackageAsync"| TRAP["Registers UserMgr2 ONLY!
        Hidden in Dev Home,
        cannot launch (0x80070490)"]
    end

    subgraph RELAY["PROVEN Production Architecture: LAN Companion Relay (Zero SSH, Survives Reboots)"]
        direction LR
        APP3["Xbox UWP App
        (XBVault UWP / X-Files)
        privateNetworkClientServer"] -->|"LAN HTTP :8766 + X-Relay-Token
        (auto-paired via UDP :8767 / push)"| COMP["Companion App v3.0.0
        (PC / Android on same LAN)"]
        COMP -->|"HTTPS :11443
        Basic Auth + CSRF + streaming"| WDP3["Xbox Device Portal
        Registers XBOX\DefaultAccount!"]
    end

    style OLD fill:#30363d,color:#c9d1d9
    style TRAP fill:#da3633,color:#fff
    style RELAY fill:#132a1b,color:#fff,stroke:#238636
    style WDP3 fill:#238636,color:#fff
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
| **Install real self-signed `.msix`** | `AddPackageAsync("file:///Q:/.../LocalState/XboxUwpLab.StoreTest_0.1.0.1_x64.msix", nullptr, ForceApplicationShutdown)` | `0x00000000` (`ok: true`, `ext_hr: 0`) — **BUT `UserMgr2`-only!** | **`4,897 ms`** | **2026-12-31 Erratum:** Registers for `XBOX\UserMgr2` (`-1004`) only, never `XBOX\DefaultAccount` (`-503`). Does **not** appear in Dev Home and fails to launch (`LaunchAsync() -> false`, `0x80070490`, WDP `0x8D160120`) even with `runFullTrust` or after reboot! |
| **Provision for all users** | `ProvisionPackageForAllUsersAsync(familyName)` | **`0x80070005` (`E_ACCESSDENIED`)** | — | Blocked even with `packageManagement` + `runFullTrust`. |
| **Uninstall app** | `RemovePackageAsync(fullName)` | `0x00000000` for `UserMgr2`-installed apps; **fails / no-op on Device Portal (`DefaultAccount`) apps** | **`3,740 ms`** | Cannot remove `XBOX\DefaultAccount` registrations; use Device Portal / Companion Relay. |
| **Launch app** | `Package::GetAppListEntriesAsync()` → `entry->LaunchAsync()` | **`true` (`0x00000000`) for `DefaultAccount` apps; `false` for `UserMgr2`-only apps** | — | Native offline launch works cleanly **only** when the target app is registered for `DefaultAccount` (i.e. installed via Device Portal / Companion Relay). |

### Proven Production Store & Multi-App Blueprint (`xb-homebrew-vault-uwp` + `xb-homebrew-vault 3.0.0`)

1. **Offline / Standalone capabilities on Xbox UWP:**
   - Browse/search catalog (`internetClient`), list installed apps (`FindPackagesForUser`), and launch already-installed `DefaultAccount` apps (`AppListEntry::LaunchAsync()`).
2. **Full Install / Update / Self-Update / Clean Reinstall / Uninstall (and X-Files User Folders) via Companion Relay:**
   - `xb-homebrew-vault 3.0.0` (Windows / macOS / Linux / Android) auto-starts a raw `TcpListener` (`:8766`) + `UdpClient` (`:8767`) Relay whenever connected to the console's Device Portal (`zero admin/netsh`).
   - Auto-pairs with `xb-homebrew-vault-uwp` (push `POST :8765/api/relay/register` + UDP `xbv-discover`) and with secondary apps like `x-files-uwp` (UDP `xbv-discover` with `"xboxPort": 0`), using a per-session 128-bit `X-Relay-Token`.
   - Streams multipart `.msix`/`.appx` uploads and large file downloads end-to-end (`HttpCompletionOption.ResponseHeadersRead`) with verbatim query strings (`%5C` preserved) and automatic `X-CSRF-Token` injection on all mutating calls.
   - Live-verified on Series X (`2026-12-31`): installs produce `RegisteredUsers: [XBOX\DefaultAccount]`, appear in Dev Home, launch cleanly, and uninstall cleanly. See [2026-12-31 audit](experiments/2026-12-31-package-manager-defaultaccount-audit.md).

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
- **When you need Device Portal capabilities from inside an Xbox app** (installing/updating/uninstalling launchable `DefaultAccount` apps in `xb-homebrew-vault-uwp`, or browsing cross-app `LocalAppData` User Folders in `x-files-uwp`):
  - **Recommended (Proven Live 2026-12-31):** **LAN Companion Relay** (`xb-homebrew-vault 3.0.0` on PC or Android forwarding normal LAN `privateNetworkClientServer` requests on `:8766` + UDP `:8767` auto-discovery to `https://<xbox-ip>:11443`) — survives Xbox reboots and reinstalls with zero SSH and zero admin rights.
  - Fallback: Official `checknetisolation loopbackexempt -a -n=<PFN>` via SSH (`DevToolsUser@<xbox-ip>`, password from `GET /ext/smb/developerfolder`), which resets on console reboot or package reinstall.
  See [experiments/2026-12-31-package-manager-defaultaccount-audit.md](experiments/2026-12-31-package-manager-defaultaccount-audit.md) and [docs/xbox-web-portal-blueprint.md](xbox-web-portal-blueprint.md).
