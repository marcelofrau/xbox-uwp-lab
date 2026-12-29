# Filesystem & Storage Access on Xbox Dev Mode UWP

UWP file access is the constraint most likely to be misunderstood, because the
naive assumption — "it's a sandbox, use `StorageFolder`" — is both wrong and
actively harmful on Xbox. This document records what shipping ports (`x-files-uwp`,
`Ymir`, `gopher64`, `dosbox-pure-uwp`, `scummvm-uwp`, `UWP-ImGui-Frontend`,
`RetroArch`, `sm64ex-uwp`) actually do on retail Series X|S.

---

## 1. Manifest Capabilities

Standard capability set across shipping emulators (`dosbox-pure-uwp`, `Ymir`,
`gopher64`, `scummvm-uwp`, `RetroArch`, `XBSX2`, `Starfox64Recomp-uwp`):

```xml
<rescap:Capability Name="broadFileSystemAccess" />
<rescap:Capability Name="runFullTrust" />
<rescap:Capability Name="expandedResources" />
<uap:Capability Name="removableStorage" />
```

Optional capabilities by app type:
- **JIT / Dynarec:** `<rescap:Capability Name="codeGeneration" />` (`gopher64`,
  `dosbox-pure-uwp`; omitted in pure-interpreter `Ymir`).
- **Physical optical discs:** `<DeviceCapability Name="optical" />` plus the
  CD-ROM device interface GUID `53f56308-b6bf-11d0-94f2-00a0c91efb8b` (`Ymir`).
- **Utility apps (non-game):** `x-files-uwp` declares `broadFileSystemAccess` +
  `runFullTrust` + network capabilities and omits `expandedResources`.

`broadFileSystemAccess` requires `MinVersion >= 10.0.17763.0`
(`scummvm-uwp/docs/FILESYSTEM.md:96`). On desktop Windows it also requires a
privacy toggle (`ms-settings:privacy-broadfilesystemaccess`,
`RetroArch/uwp/uwp_main.cpp:1129-1131`).

---

## 2. The Four Viable Storage & I/O Strategies

### Strategy A — `*FromAppW` Win32 APIs (Recommended for Traversal & Core I/O)

Include `<fileapifromapp.h>` (`api-ms-win-core-file-fromapp-l1-1-0.dll`):
`CreateFile2FromAppW`, `GetFileAttributesExFromAppW`,
`FindFirstFileExFromAppW`, `CreateDirectoryFromAppW`, `DeleteFileFromAppW`.
Plain `FindNextFileW`, `FindClose`, `GetLogicalDrives`, and `CloseHandle` remain
allowed (`scummvm-uwp/docs/FILESYSTEM.md:28-45`).

- **Bridge to `FILE*` upstream code:** `CreateFile2FromAppW` → `_open_osfhandle`
  → `_fdopen` (`scummvm-uwp/docs/FILESYSTEM.md:83-87`).
- **Memory-mapped files (`mio`):** `Ymir` forked `vendor/mio` (`marcelofrau/mio`,
  branch `uwp`, ~40-line patch under `MIO_WINAPI_APP=1`) using `*FromApp` APIs
  to memory-map Saturn disc images and backup RAM (`Ymir/docs/uwp/README.md`).
- **Proven in:** `x-files-uwp` (`DirectoryScanner.cs`), `Ymir`
  (`file_system.{hpp,cpp}`), `RetroArch` (`vfs_implementation_uwp.cpp`).

**Hard rule: never use WinRT `StorageFolder` for path-based traversal on Xbox.**
Both `x-files-uwp` (`AGENTS.md:110-113`) and `dosbox-pure-uwp`
(`docs/filebrowser/README.md:302-305`) independently proved `StorageFolder`
silently fails or returns `AccessDenied` for arbitrary drive paths on Xbox.

### Strategy B — `runFullTrust` + Standard CRT / Rust `std::fs`

Declaring `<rescap:Capability Name="runFullTrust" />` lets unmodified C/C++
(`fopen`, `_wfopen`, `std::filesystem`) and Rust (`std::fs`, `tokio::fs`) read
and write across accessible paths (`scummvm-uwp/docs/FILESYSTEM.md:11-19`,
`gopher64` `1.2.6.925`). Pragmatic for large upstream engines whose I/O is too
diffuse to shim, while keeping `*FromAppW` for directory scanning and stdout
redirection.

### Strategy C — `FileOpenPicker` + `LocalFolder` Staging / `FutureAccessList`

Used when you want a native OS folder/ROM picker without relying on drive
permissions:

- **`gopher64` (`uwp/host/main.cpp:97-130`):** Opens WinRT `FileOpenPicker` on
  the UI thread and stages picked ROMs into `LocalFolder\gopher64-staging`.
- **`UWP-ImGui-Frontend` (`README.md`):** Uses WinRT `FolderPicker` persisted
  across launches via `StorageApplicationPermissions::FutureAccessList`.
- **`Starfox64Recomp-uwp`:** Calls `uwp_PickAFile()` exported from `libuwp.dll`.

### Strategy D — Physical Optical CD-ROM (`CustomDevice` + SCSI Pass-Through)

Proven on retail Xbox Series X in `Ymir` (`uwp-v0.4.4.1440`,
`libs/ymir-core/src/ymir/media/host_cd_uwp.cpp`):

- Open the drive via `Windows.Devices.Custom::CustomDevice` (requires `optical`
  capability + CD-ROM interface GUID `53f56308-b6bf-11d0-94f2-00a0c91efb8b`).
- Issue `IOCTL_SCSI_PASS_THROUGH` (`IOControlCode(0x04, 0x401, ...)`) using
  `READ CD` (not `READ(10)`, which fails `5/20/00`) in **24-sector × 2352-byte
  batches** (`56,448 B < 64 KB` Xbox SCSI cap). See
  [devmode-limitations.md](devmode-limitations.md#8-physical-optical-cd-rom-access).

---

## 3. External NTFS USB Drives — Mandatory ACL Grant

Even with `broadFileSystemAccess` and `removableStorage`, an external NTFS USB
drive formatted on Windows often rejects AppContainer reads/writes unless the
`ALL APPLICATION PACKAGES` SID (`S-1-15-2-1`) is granted full control from an
elevated PowerShell on PC (`gopher64/README.md:148-151`):

```powershell
icacls E:\ /grant "*S-1-15-2-1:(OI)(CI)F" /T
```

Always document this one-liner in every port's user-facing README.

---

## 4. Writable-Root Probing & `LocalFolder`

- `ApplicationData::Current().LocalFolder().Path()` is always writable and is
  the canonical home for saves, configs (`shell.toml`), shader caches
  (`driver.vkcache`), and logs.
- `InstalledLocation` is read-only; `TempFolder` may be purged at any time.
- **Never assume an enumerated drive letter is writable — probe with a real
  test write** and fall back to `LocalFolder`
  (`sm64ex-uwp/ports/uwp/uwp/compat/uwp_storage_root.c:24-44`).
- **Avoid NTFS junctions** in staging or package layouts — AppX registration
  refuses them (`gopher64/scripts/uwp/common.ps1:57-63`).
