# Retail Xbox Series X — `PackageManager` `UserMgr2` vs `DefaultAccount` Audit & Companion Relay Proof (2026-12-31)

**Hardware:** Retail Xbox Series X (`10.0.0.98`, `OS 10.0.26100.9691`, Dev Mode, tile-launched, `debugger: false`)  
**Software under test:** `xb-homebrew-vault-uwp` (`0.9.3.26`–`0.9.3.30`, C++20/WinRT) + `xb-homebrew-vault` (`3.0.0`, .NET 10 `CompanionRelayService`)  
**Supersedes:** Standalone-store conclusion in [`2026-12-29-series-x-baseline.md`](2026-12-29-series-x-baseline.md) (§4) and [`docs/native-package-management.md`](../native-package-management.md)

---

## 1. Executive Summary

On 2026-12-29 (`xbox-probe 0.1.0.5`), `PackageManager::AddPackageAsync("file:///.../StoreTest.msix")` returned `0x00000000` (`S_OK`) from inside a UWP app with `<rescap:Capability Name="packageManagement" />`, leading to the initial conclusion that a 100% standalone on-console homebrew store could install, update, launch, and uninstall apps without Xbox Device Portal.

**2026-12-31 live hardware testing proved a critical Xbox Dev Mode OS limitation that invalidates standalone UWP `AddPackageAsync` installation:**

- Every in-app UWP `PackageManager` deployment API (`AddPackageAsync`, `AddPackageByUriAsync`, `RequestAddPackageAsync`, `RegisterPackageByFullNameAsync`, with or without `runFullTrust`) registers packages **exclusively for `XBOX\UserMgr2` (`S-1-5-21-...-1004`) — NEVER for `XBOX\DefaultAccount` (`S-1-5-21-...-503`)**.
- Packages lacking `XBOX\DefaultAccount` registration:
  1. **Do not appear** in Dev Home (or fail with `0x80070490` if invoked).
  2. **Cannot be launched** from inside UWP (`AppListEntry::LaunchAsync()` and `LaunchForUserAsync()` return `false`).
  3. **Cannot be launched** from Device Portal (`POST /api/taskmanager/app` returns HTTP `400`, code `-1927937760` / `0x8D160120`).
  4. **Are not promoted** to `DefaultAccount` after a full console reboot.
  5. **Cannot be uninstalled** cleanly via Device Portal (`-2147009295` / `0x80073CF1`: *"current user does not have this package installed"*).
- Conversely, packages installed via **Xbox Device Portal (`:11443`)** are registered for `XBOX\DefaultAccount`, and UWP `RemovePackageAsync` cannot remove `DefaultAccount`'s registration (returning `0x80070005` or silent `S_OK` while the package remains installed).

**Why `xbox-probe 0.1.0.5` missed this on 2026-12-29:**
1. It checked `AddPackageAsync` → `0x00000000` and immediately uninstalled `XboxUwpLab.StoreTest` without inspecting `RegisteredUsers` or trying to launch `StoreTest`.
2. Its `GetAppListEntriesAsync()` check ran on `Package::Current` (`xbox-probe` itself, which had been deployed by Device Portal for `DefaultAccount`), not on `StoreTest`.

**Proven Production Architecture (Verified Live 2026-12-31):**
- **Native `PackageManager`** remains valuable for **read-only listing** (`FindPackagesForUser`) and **fast native launching** (`AppListEntry::LaunchAsync()`) of apps already registered for `DefaultAccount`.
- **Installation, updates, self-updates, clean reinstalls, and uninstallation** (plus cross-app User Folders / `/api/filesystem/apps/*` for apps like `x-files-uwp`) are bridged over the LAN through **Companion Relay Mode** (`xb-homebrew-vault 3.0.0` on PC/Android → `https://<xbox-ip>:11443`), requiring **zero SSH, zero `CheckNetIsolation` loopback exemptions, zero admin privileges, and surviving console reboots**.

---

## 2. Complete Deployment API Matrix (Live Retail Series X, `26100.9691`)

Tested via `POST /api/probe/deploy-matrix` in `xb-homebrew-vault-uwp` (`0.9.3.26` without `runFullTrust`, and `0.9.3.27` with `<rescap:Capability Name="runFullTrust" />`, plus a full console reboot):

| API / Operation | Capability Variant | Result / HRESULT | `RegisteredUsers` Observed | Launchable? |
| --- | --- | --- | --- | --- |
| `AddPackageAsync(fileUri, deps, ForceTargetAppShutdown)` | `packageManagement` | `0x00000000` | `XBOX\UserMgr2` only | **No** (`LaunchAsync() -> false`, Dev Home `0x80070490`, WDP `0x8D160120`) |
| `AddPackageByUriAsync(fileUri, AddPackageOptions)` | `packageManagement` | `0x00000000` | `XBOX\UserMgr2` only | **No** |
| `RequestAddPackageAsync(fileUri, ...)` (6-arg SDK 26100) | `packageManagement` | `0x00000000` | `XBOX\UserMgr2` only | **No** |
| `RegisterPackageByFullNameAsync(fullName, ...)` | `packageManagement` | `0x00000000` | `XBOX\UserMgr2` only | **No** |
| `ProvisionPackageForAllUsersAsync(familyName)` | `packageManagement` | `0x80070005` (`E_ACCESSDENIED`) | Unchanged (`UserMgr2` only) | **No** |
| All of the above + `<rescap:Capability Name="runFullTrust" />` | `packageManagement` + `runFullTrust` | Identical (`0x80070005` / `UserMgr2` only); MSBuild emits `APPX0006` | `XBOX\UserMgr2` only | **No** |
| Full console reboot after `AddPackageAsync` | — | Package still `UserMgr2` only | `XBOX\UserMgr2` only | **No** |
| `FindPackages()` / `FindProvisionedPackages()` / `FindUsers()` | Both | `0x80070005` (`E_ACCESSDENIED`) | — | — |
| `FindPackagesForUser(<DefaultAccount SID>)` | `packageManagement` | `0x00000000` (95 packages) | Read-only visibility of `DefaultAccount` packages | N/A |
| `AppListEntry::LaunchAsync()` on Device Portal-installed app | `packageManagement` | `true` (`0x00000000`) | `XBOX\DefaultAccount` | **Yes** (works offline!) |
| **Xbox Device Portal** `POST /api/app/packagemanager/package` (direct or via **Companion Relay**) | LAN Companion | `200 OK`, `State: Success (0)` | **`XBOX\DefaultAccount`** | **Yes** (visible in Dev Home + launches cleanly!) |

### Split-Registration & Self-Update Trap

- Calling `AddPackageAsync` to self-update an app originally installed via Device Portal registers the new version under `UserMgr2` (or `NT AUTHORITY\SYSTEM` when `DeferRegistrationWhenPackagesAreInUse=true`) while leaving the old version pinned to `DefaultAccount`, causing Dev Home launch failures (`0x80070490` / `0x8D160120`) until removed and reinstalled via Device Portal.
- Updating via **Device Portal / Companion Relay** cleanly replaces the `DefaultAccount` registration with zero split-registration corruption.

---

## 3. Live-Verified Solution: Cross-Platform LAN Companion Relay (`v3.0.0`)

Because Xbox OS WFP firewall only blocks **cross-process loopback** (`127.0.0.1:11443` and `<xbox-lan-ip>:11443`), normal LAN traffic from UWP (`privateNetworkClientServer`) to a PC or Android phone on the same Wi-Fi/Ethernet works unconditionally and survives console reboots.

```mermaid
sequenceDiagram
    participant UWP as Xbox UWP App (XBVault :8765 / X-Files)
    participant LAN as LAN UDP :8767
    participant Comp as Companion Relay v3.0.0 (PC / Android :8766)
    participant WDP as Xbox Device Portal (:11443)

    Comp->>WDP: Connect (Basic Auth + CSRF)
    Comp->>UWP: POST /api/relay/register {relayUrl, token, fullWdp: true}
    UWP->>LAN: UDP broadcast {"type":"xbv-discover","xboxPort":8765 or 0}
    Comp-->>UWP: UDP unicast {"type":"xbv-relay-offer","relayUrl","token","capabilities":[...]}
    UWP->>Comp: POST /relay/wdp/api/app/packagemanager/package (X-Relay-Token + streaming multipart)
    Comp->>WDP: POST /api/app/packagemanager/package (Basic Auth + CSRF + streaming)
    WDP-->>Comp: 200 OK -> RegisteredUsers: XBOX\DefaultAccount
    Comp-->>UWP: 200 OK
```

### Live End-to-End Hardware Proof (`10.0.0.98`, 2026-12-31)

Executed with real compiled `xb-homebrew-vault` (`3.0.0` `CompanionRelayService` on `10.0.0.20:8766`, raw `TcpListener` + `UdpClient`, zero admin/`netsh`) against `xb-homebrew-vault-uwp` (`0.9.3.28`–`0.9.3.30`) on retail Xbox Series X (`10.0.0.98`):

1. **Zero-config auto-pairing:** Xbox flipped to `connected: true` (`Relay: YODA`, `http://10.0.0.20:8766`) within 500 ms of PC connect.
2. **Cross-app User Folders via Relay (X-Files compatibility):** `GET /relay/wdp/api/filesystem/apps/files?knownfolderid=LocalAppData&packagefullname=XBHomebrewVault.Uwp_0.9.3.28_x64__8yq0dn879wfzg` returned **`HTTP 200`** (`1,213 bytes`, listing `Q:\Users\UserMgr2\AppData\Local\Packages\...`) with verbatim `%5C` query-string preservation and `ResponseHeadersRead` streaming.
3. **Full on-console catalog install via Relay (`Snake`):** Xbox UWP downloaded `Snake-UWP-1.0.0.0.zip` → extracted `Snake_1.0.0.0_x64.appxbundle` → streamed multipart upload to Relay → Device Portal finished `Success (0)`.
4. **Device Portal verification:**
   - `PackageFullName = bd94ae2e-1dce-407b-8831-1dc6cf927edc_1.0.0.0_x64__bzrtsxre6fs9c`
   - `RegisteredUsers = [{"UserDisplayName": "XBOX\\DefaultAccount", "UserSID": "S-1-5-21-2702878673-795188819-444038987-503"}]`
5. **Clean uninstall via Relay:** `POST /api/uninstall` → `DELETE /relay/wdp/api/app/packagemanager/package` removed the package cleanly from Device Portal (`removed=True`).
6. **Automatic teardown:** Disconnecting Companion immediately pushed `/api/relay/unregister` and returned the Xbox UWP to `connected: false`.
7. **Multi-app support:** Secondary UWP apps (such as `x-files-uwp`) send `{"type":"xbv-discover","xboxPort":0}` on UDP `:8767` to avoid colliding with `:8765`, receive unicast `xbv-relay-offer` with `"fullWdp": true`, and share the exact same Companion Relay for full filesystem + package access.
