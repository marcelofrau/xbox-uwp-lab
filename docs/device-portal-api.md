# Xbox Series X|S Device Portal REST API Map

Live-verified against retail **Xbox Series X** (`OsVersion: 26100.9691.amd64fre.xb_flt_2610ge.261201-2200`,
`OsEdition: SystemOS`, `DevMode: Universal Windows App Devkit`) on **2026-12-29**
by scanning 79 UI scripts served by `https://<xbox-ip>:11443/` (**104 unique
routes discovered**) and probing every safe read-only endpoint directly.

All endpoints below are callable via [`harness/mcp/xbox_probe_mcp.py`](../harness/mcp/xbox_probe_mcp.py)
(`wdp-*` subcommands) and [`harness/scripts/deploy-xbox.ps1`](../harness/scripts/deploy-xbox.ps1).

---

## 1. Authentication, CSRF & Multipart Upload Quirks

- **Base URL:** `https://<xbox-ip>:11443` (self-signed TLS).
- **Auth:** HTTP Basic (`Authorization: Basic <base64(user:pass)>`) when enabled
  in Dev Home.
- **CSRF Token:** `GET /api/os/info` returns `Set-Cookie: CSRF-Token=<token>`.
  Every mutating `POST` / `PUT` / `DELETE` must replay **both**
  `X-CSRF-Token: <token>` and `Cookie: CSRF-Token=<token>`.
- **Multipart Upload Trap (PowerShell vs. `curl.exe`):**
  PowerShell 7's `Invoke-RestMethod -Form` formats multipart filenames in a way
  that Xbox `Microsoft-HTTPAPI/2.0` rejects with
  `Missing .msix (or .emsix) or .appx ... file in uploaded files`. Use
  `curl.exe` with explicit `;filename=...` (`harness/scripts/deploy-xbox.ps1`):
  ```powershell
  curl.exe -s -k -u "${u}:${p}" -H "X-CSRF-Token: $csrf" -H "Cookie: CSRF-Token=$csrf" `
    -X POST "https://${ip}:11443/api/app/packagemanager/package?package=$fn" `
    -F "file=@$msix;filename=$msixName" `
    -F "dep0=@$vclibs;filename=Microsoft.VCLibs.x64.14.00.appx"
  ```
  Returns HTTP `202` (`Deploy request accepted and being processed`).
- **Install State Response (`GET /api/app/packagemanager/state`):** Returns
  `{"Code": 0, "Reason": "Success", "Success": true}` when complete (or `404`
  when idle). Note `Reason` is a **string** `"Success"`, not integer `0`.

---

## 2. Verified Live Endpoints (`26100.9691`)

### System, Hardware & Power
| Status (GET) | Endpoint | Notes / Live Behavior |
| --- | --- | --- |
| `200` | `/api/os/info` | `ComputerName`, `OsEdition` (`SystemOS`), `OsVersion`, `Platform` (`Xbox Series X`) |
| `200` | `/api/os/machinename` | Console hostname |
| `200` | `/api/os/devicefamily` | `{"DeviceType": "Windows.Xbox"}` |
| `200` | `/ext/xbox/info` | `OsVersion`, `DevMode` (`Universal Windows App Devkit`), `OsEdition` |
| `200` | `/ext/status` | `SystemIp`, `Hostname`, `SandboxId`, `OsFriendlyEdition` |
| `200` | `/ext/xboxlive/sandbox` | Current sandbox ID (e.g., `XDKS.1`) |
| `200` | `/api/devicemanager/devices` | Full PnP hardware/volume device list (`DeviceList`) |
| `200` | `/api/power/state`, `/api/power/activecfg`, `/api/power/battery` | Power scheme GUID & state |
| `POST` | `/api/control/restart`, `/api/control/shutdown` | Reboot / power off console |

### Packages, Launching & Processes
| Status (GET) | Endpoint | Notes / Live Behavior |
| --- | --- | --- |
| `200` | `/api/app/packagemanager/packages` | `InstalledPackages` array (with `PackageRelativeId`, `PackageFullName`, `PackageFamilyName`, `PackageOrigin`) |
| `POST`/`DELETE` | `/api/app/packagemanager/package?package=<name>` | Multipart MSIX/APPX install (`202`) / uninstall |
| `200`/`404` | `/api/app/packagemanager/state` | Poll active install progress (`Success: true`) |
| `POST`/`DELETE` | `/api/taskmanager/app?appid=<b64>&package=<b64>` | Launch (`POST`) or terminate (`DELETE`) an installed app (base64-encoded `PackageRelativeId` & `PackageFullName`) |
| `200` | `/ext/app/runningtitle` | Currently active foreground `PackageFullName` |
| `200` | `/api/resourcemanager/processes` | Live process list with `CPUUsage`, `PageFileUsage`, `PrivateWorkingSet` |
| `200` | `/api/resourcemanager/systemperf` | `AvailablePages`, `CommitLimit`, `CommittedPages`, `CpuLoad`, I/O throughput |
| `200` | `/ext/app/packagemanager/era/available` | Available ERA folders |
| `400` | `/ext/app/move` | Requires `installId` parameter |
| `500` | `/api/app/packagemanager/contentgroups` | Requires `package` query parameter |

### Filesystem, Registry, Settings & Diagnostics
| Status (GET) | Endpoint | Notes / Live Behavior |
| --- | --- | --- |
| `200` | `/api/filesystem/apps/knownfolders` | Returns `["DevelopmentFiles", "LocalAppData"]` |
| `400` | `/api/filesystem/apps/files`, `.../file`, `.../folder` | Browse/download/upload app `LocalState` (requires `knownfolderid`, `packagefullname`, `path`) |
| `200` | `/ext/smb/developerfolder` | Returns Dev Mode SMB path (`D:\DevelopmentFiles`) and credentials (**treat as secret; never commit**) |
| **`200`** | **`/api/registryeditor/rootkeys`** | **LIVE on Xbox!** Lists `HKEY_CLASSES_ROOT`, `HKEY_LOCAL_MACHINE`, etc. |
| `400` | `/api/registryeditor/subkeys`, `.../values` | Read registry subkeys & values (`?rootkey=...&subkey=...`) |
| `200` | `/ext/settings` | Full console Dev Mode settings list (see §3 — includes `DefaultUWPContentTypeToGame`!) |
| `200` | `/ext/settings/alwayson`, `/ext/settings/export` | Export all settings as key-value pairs |
| **`200`** | **`/ext/screenshot`** | **Returns live PNG screenshot of Xbox HDMI output!** |
| `200` | `/api/debug/dump/usermode/dumps` | List user-mode crash dumps |
| `400` | `/api/debug/dump/usermode/crashcontrol`, `.../crashdump` | Requires `packageFullName` |
| `200` | `/api/debug/dump/kernel/crashcontrol`, `.../dumplist` | Kernel dump configuration & list |
| `200` | `/api/wer/reports` | Windows Error Reporting reports (`Default`, `Public`, user) |
| `200` | `/api/networking/ipconfig`, `/api/wifi/interfaces` | `Durango Virtual Network Miniport Adapter` & Wi-Fi adapter info |
| `200` | `/ext/fiddler` | `{"IsProxyEnabled": false}` |
| `200` | `/ext/httpmonitor/sessions` | `{"Enabled": true}` |
| `200` | `/ext/networkcredential` | Saved SMB/network credentials |
| `200` | `/ext/user` | Signed-in Dev Mode user list (**contains email; redact before logging**) |
| `426` | `/ext/frontpanel`, `/ext/gameeventdata` | WebSocket endpoints (`426 Upgrade Required` on plain HTTP GET) |

### Endpoints Returning `404` or Unsupported on Xbox `26100.9691`
- ETW / WPR (`/api/etw/*`, `/api/wpr/*`) → `404`
- Containers (`/api/containermanager/containers`) → `200 {"Supported": false}`
- Bluetooth (`/api/bt/*`) → `404`
- Window Manager (`/api/windowmanager/windows`) → `500` (RPC endpoint mapper unavailable)
- Active user (`/api/users/activeuser`) → `500`
- Feature manager (`/api/featuremanager/features`) → `200 {"FeatureCategories": []}`

---

## 3. High-Value Settings in `/ext/settings`

Notable Dev Mode settings discovered via `GET /ext/settings`:

- **`[Preferences] DefaultUWPContentTypeToGame`** (`Bool`, `RequiresReboot=Yes`):
  When `true`, every newly sideloaded UWP app defaults directly to **Game Mode
  (5,120 MB RAM)** instead of App Mode (~1 GB), eliminating the manual Dev Home
  *View details -> App type: Game* step during automated CI/agent deploys!
- `[Video]`: `Allow4K`, `AllowHDR`, `AllowVRR`, `AllowALLM`, `AllowDolbyVision`,
  `TVResolution`, `ColorDepth`, `ColorSpace`, `DisplayConnection`.
- `[Audio]`: `HDMIAudio`, `HeadsetFormat`, `AllowPassthrough`, `MonoOutput`.
- `[Network]`: `DesiredPreferredLocalUDPMultiplayerPort`,
  `CurrentPreferredLocalUDPMultiplayerPortState`, `WirelessRadioSettings`.
- `[Preferences]`: `DefaultApp`, `AutoAcceptConsentPrompts`,
  `AllowXboxAppConnections`, `HeadlessXUser`.
- `[Identity]`: `Hostname`, `SandboxId`.
