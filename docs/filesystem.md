# Filesystem access on Xbox Dev Mode UWP

UWP file access is the constraint most likely to be misunderstood, because the
naive assumption — "it's a sandbox, use `StorageFolder`" — is both wrong and
actively harmful on Xbox. This document records what the reference ports actually
do, including the maintainer's own `x-files-uwp`, which is a file manager and
therefore the most demanding case in the set.

Paths are relative to `D:\workspace\_non_work_\`.

## Manifest capabilities

The recurring trio, verbatim from `dosbox-pure-uwp\dosbox-uwp\Package.appxmanifest:54-56`:

```xml
<rescap:Capability Name="broadFileSystemAccess" />
<rescap:Capability Name="runFullTrust" />
<rescap:Capability Name="expandedResources" />
```

The identical trio appears at
`scummvm-uwp\launcher\ScummVMFrontend\Package.appxmanifest:51-53`,
`RetroArch\pkg\msvc-uwp\RetroArch-msvcUWP\Package.appxmanifest:36-38`,
`XBSX2\pcsx2-uwp\Package.appxmanifest:64-66`, and
`Starfox64Recomp-uwp\uwp\Package.appxmanifest:48-50`.

Frequently added alongside:

```xml
<uap:Capability Name="removableStorage" />
<Capability Name="codeGeneration" />
```

`removableStorage` in `sm64ex-uwp\ports\uwp\Package.appxmanifest:51`,
`XBSX2\pcsx2-uwp\Package.appxmanifest:63`,
`Starfox64Recomp-uwp\uwp\Package.appxmanifest:52`.

`x-files-uwp` declares a narrower set — `internetClient`,
`internetClientServer`, `privateNetworkClientServer`, plus
`rescap:broadFileSystemAccess` and `rescap:runFullTrust`. Its manifest carries a
comment stating these are required for `FindFirstFileExFromAppW` and
`GetLogicalDrives` to work outside the sandbox on Xbox Dev Mode. It does **not**
declare `expandedResources`, which is consistent with it being an app rather than
a game.

`broadFileSystemAccess` requires `MinVersion >= 10.0.17763.0`
(`scummvm-uwp\docs\FILESYSTEM.md:96`), which is exactly why every manifest in the
set pins `MinVersion="10.0.17763.0"` or higher — including `x-files-uwp`.

It also normally requires a **manual user toggle** in privacy settings, so
RetroArch ships a shortcut straight to it
(`RetroArch\uwp\uwp_main.cpp:1129-1131`):

```cpp
Launcher::LaunchUriAsync(Uri(L"ms-settings:privacy-broadfilesystemaccess"));
```

## The three strategies

### 1. `runFullTrust` — plain Win32 works

The blunt route. From `scummvm-uwp\docs\FILESYSTEM.md:11-19`:

> "The app manifest declares `<rescap:Capability Name="runFullTrust"/>`. The
> process runs full-trust, so **plain Win32/CRT file APIs work** — `fopen`,
> `_wfopen`, `GetFileAttributes`, `FindFirstFile`, `CreateFile`,
> `GetLogicalDrives`, etc."

Simplest to adopt when porting existing code, because unmodified upstream file
I/O compiles and runs. This is why it appears in nearly every manifest in the set.

### 2. The `...FromApp` API family — sandbox-correct

The disciplined route: `CreateFile2FromAppW`, `GetFileAttributesExFromAppW`,
`FindFirstFileExFromAppW`, `CreateDirectoryFromAppW`, `DeleteFileFromAppW`, via
`<fileapifromapp.h>` / `api-ms-win-core-file-fromapp-l1-1-0.dll`. Full mapping
table at `scummvm-uwp\docs\FILESYSTEM.md:28-40`.

Not every call needs replacing —
`scummvm-uwp\docs\FILESYSTEM.md:42-45`:

> "`FindNextFileW`, `FindClose`, `GetLogicalDrives`, `CloseHandle` remain plain
> `kernel32.dll` calls and are allowed."

The canonical implementation is RetroArch's
`RetroArch\libretro-common\vfs\vfs_implementation_uwp.cpp` (includes
`<fileapifromapp.h>` at line 30), handed to libretro cores through
`RETRO_ENVIRONMENT_GET_VFS_INTERFACE`
(`dosbox-pure-uwp\docs\ARCHITECTURE.md:97,110-114`).

The bridge trick that makes this usable with `FILE*`-based upstream code, from
`scummvm-uwp\docs\FILESYSTEM.md:83-87`: `CreateFile2FromAppW` →
`_open_osfhandle` → `_fdopen`.

**This is the strategy `x-files-uwp` uses**, and it is the strongest evidence in
the set because `x-files-uwp` is a shipping file manager that has to browse
arbitrary paths. `XFiles\FileSystem\DirectoryScanner.cs` calls
`FindFirstFileExFromAppW` and `GetLogicalDrives` by P/Invoke, with
`Win32FileStream.cs` and `Win32FileWriteStream.cs` as stream shims over Win32
handles.

Critically, `x-files-uwp\AGENTS.md:110-113` records **why** it does not use WinRT
storage:

> `StorageFolder` APIs silently fail or return AccessDenied for arbitrary drive
> paths on Xbox.

`dosbox-pure-uwp\docs\filebrowser\README.md:302-305` independently reaches the
same conclusion:

> "On Xbox with `broadFileSystemAccess`, `GetLogicalDrives()` returns real drive
> letters (confirmed by user testing RetroArch on Xbox)" … "The browser does NOT
> use WinRT Storage APIs — pure Win32 FindFirstFile matching the RetroArch VFS
> approach"

**Conclusion: do not use `StorageFolder` for path-based traversal on Xbox.** Two
independent projects converged on rejecting it. This is the single most valuable
finding in this document.

### 3. Pickers — only for genuine dialogs

Used where the platform actually wants a user gesture.
`Starfox64Recomp-uwp` replaces `nativefiledialog` with a WinRT picker exported
from `libuwp.dll` (`Starfox64Recomp-uwp\src\main\support.cpp:6-8`):

```cpp
extern "C" __declspec(dllimport) void uwp_PickAFile(char* path);
```

xenia's UWP branch instead registers a manifest extension,
`<uap:Extension Category="windows.fileOpenPicker">` with
`<uap:SupportsAnyFileType/>`.

## Writable-root probing

The recurring runtime pattern: try the user-visible Dev Mode drive first, verify
by actually writing, and fall back to `LocalFolder`.

`sm64ex-uwp\ports\uwp\uwp\compat\uwp_storage_root.c:44` hardcodes the external
root:

```c
const char* external_root = "E:\\sm64ex";
```

then tests it with a real write via `is_writable()` (`:24-40`), falling back to
`ApplicationData::Current().LocalFolder().Path()`
(`uwp_local_folder.cpp:71`). The rule is stated plainly in
`sm64ex-uwp\ports\uwp\BUILD.md:162-170`.

The libretro frontends point `GET_SYSTEM_DIRECTORY` and `GET_SAVE_DIRECTORY` at
`ApplicationData.Current.LocalFolder`
(`dosbox-pure-uwp\docs\ARCHITECTURE.md:101-102`).

Do not assume a drive letter is writable because it enumerates. Probe with a
write.

## Recommendation for this project

For the spikes and any future port:

1. Declare `broadFileSystemAccess` + `runFullTrust`, and `expandedResources` only
   if game-mode resources are needed. Pin `MinVersion="10.0.17763.0"`.
2. Prefer the `...FromApp` family for anything doing path traversal, following
   `x-files-uwp\XFiles\FileSystem\DirectoryScanner.cs` as the reference. Use the
   `_open_osfhandle`/`_fdopen` bridge to keep upstream `FILE*` code intact.
3. Never call `StorageFolder` for arbitrary paths.
4. Probe the writable root at startup; fall back to `LocalFolder`.
5. Keep `runFullTrust` as the pragmatic escape hatch when porting large upstream
   codebases whose I/O is too diffuse to shim — but know it is the blunter tool.
