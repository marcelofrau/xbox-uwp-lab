# Install guide — provisioning this workstation for UWP builds

Step-by-step reproduction of what was done on 2026-09-08 to make this machine able
to compile, package, sign, and deploy a UWP appx. Written so it can be repeated on
another Windows 11 machine with an existing Visual Studio Build Tools 2026
installation, or re-verified on this one after a future update.

Read [environment.md](environment.md) first for *why* each step is licensed and
*why* each component was chosen — this guide is the *how*, deliberately kept
separate so it stays short.

```mermaid
flowchart TD
    A["0. Check prerequisites"] --> B["1. Verify licensing basis"]
    B --> C["2. Locate vs_installer.exe
    and the existing instance"]
    C --> D["3. Run provision-uwp.cmd, elevated"]
    D --> E["4. Verify what landed"]
    E --> F["5. Smoke-test compile + link"]
    F --> G["6. Ready for Spike 1 (SDL3)"]

    style A fill:#1f6feb,color:#fff
    style G fill:#238636,color:#fff
```

## 0. Prerequisites

- Windows 11.
- Visual Studio Build Tools 2026 already installed (any workload). If nothing is
  installed yet, download `vs_BuildTools.exe` from Microsoft and run it once with
  no `--add` flags to create the instance, then continue from step 2.
- Administrator rights, at least for the duration of step 3. `gsudo` (from scoop or
  winget) works as a per-command elevation shim if you don't want to open an
  elevated shell for the whole session.
- Every project you intend to build must be released under an OSI-approved
  open-source license (GPL-3.0 by default in this workspace). This is not a
  suggestion — it is the licensing condition under which Community-derived Build
  Tools is usable here at all. See [environment.md](environment.md#licensing).

## 1. Verify the licensing basis before installing anything

Don't skip this — it is the difference between "compliant" and "hoping nobody
asks". Confirm, in order:

1. The Build Tools EULA's clause (d) — usable without any Visual Studio license,
   to build Open Source Dependencies, with no organization-size restriction.
2. The Community EULA's Section 2(c)(i) — the enterprise restriction is scoped to
   "**your** applications" and explicitly preserves the OSI carve-out.
3. That what you're about to build genuinely ships under an OSI-approved license.

Full verbatim quotes and source URLs are in
[environment.md — Licensing](environment.md#licensing). If your situation differs
— closed-source work, no OSI license, a different employer's policy — stop here
and get an actual Visual Studio Professional/Enterprise seat instead.

## 2. Locate the installer and the existing instance

```bash
# Installer (always at this path once any VS product is installed)
ls "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vs_installer.exe"

# Existing Build Tools instance
ls "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"

# What's currently selected — the baseline you're adding to
type "C:\ProgramData\Microsoft\VisualStudio\Packages\_Instances\<instance-id>\state.json"
```

The `<instance-id>` is an 8-character hex folder name; there's normally exactly
one under `_Instances`. Save a copy of `state.json` somewhere outside the repo
(`.baseline/` here, gitignored) before modifying anything — it's the only way to
get a clean diff of what an install actually changed later.

**Before running anything with `--add`, verify every component ID exists** by
grepping the local catalog:

```bash
grep -o '"id"[[:space:]]*:[[:space:]]*"[^"]*UWP[^"]*"' \
  "C:\ProgramData\Microsoft\VisualStudio\Packages\_Instances\<instance-id>\catalog.json" \
  | sort -u
```

`vs_installer.exe modify --add <unknown-id>` **fails silently** — no error, no
warning, the flag is just dropped. This is how the first draft of this guide
carried a nonexistent `Windows10SDK.19041` ID for a while without anyone noticing.
Trust the local catalog, not documentation that may describe an older channel.

## 3. Run the provisioning script, elevated

The script used here, [`scripts/provision-uwp.cmd`](../scripts/provision-uwp.cmd):

```bat
@echo off
setlocal

set "INSTALLER=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vs_installer.exe"
set "INSTANCE=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"

"%INSTALLER%" modify ^
  --installPath "%INSTANCE%" ^
  --add Microsoft.VisualStudio.Workload.UniversalBuildTools ^
  --add Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools ^
  --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
  --add Microsoft.VisualStudio.Component.Windows11SDK.26100 ^
  --passive ^
  --norestart

endlocal
```

Run it from an elevated prompt (`gsudo cmd /c scripts\provision-uwp.cmd`, or right-
click → Run as administrator). `--passive` shows a progress UI but asks no
questions; `--norestart` avoids an unexpected reboot. The window that launches the
process returns almost immediately — `vs_installer.exe` detaches and installs in
the background, so **the script exiting is not the install finishing.** Watch the
separate installer progress window, or poll `state.json`'s `LastWriteTime` until
it stops changing.

What each `--add` buys, and why these four and no more, is explained in
[environment.md — Provisioning, as executed](environment.md#provisioning-as-executed).
Short version: `UniversalBuildTools` carries the UWP MSBuild targets (managed
side), `UWP.VC.BuildTools` carries the C++ UWP toolset (`vccorlib`, `/ZW`,
`platform.winmd`), `VC.Tools.x86.x64` is the MSVC compiler itself, and
`Windows11SDK.26100` is the SDK. `--includeRecommended` is deliberately omitted to
keep the footprint minimal.

## 4. Verify what landed

Re-read `state.json` and diff its `selectedPackages` against the baseline saved in
step 2. Expect the four requested IDs plus their forced dependencies (ARM64/
ARM64EC toolsets, a handful of .NET SDK components pulled in by the managed side
of the workload) — full expected diff in environment.md.

Then confirm on disk, from an ordinary (non-elevated) prompt:

```bash
BT="C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools"
KIT="C:/Program Files (x86)/Windows Kits/10"

# Compiler
find "$BT/VC/Tools/MSVC" -path "*Hostx64/x64/cl.exe"

# UWP C++ support
find "$BT/VC/Tools/MSVC" -name "vccorlib.lib"
find "$BT/VC/Tools/MSVC" -iname "platform.winmd"

# Windows SDK
ls "$KIT/Include" "$KIT/Lib" "$KIT/bin"

# Packaging tools
find "$KIT/bin" -iname "makeappx.exe" -o -iname "signtool.exe" -o -iname "makepri.exe"

# UWP MSBuild targets — the managed-UWP gap
find "$BT/MSBuild" -iname "*AppxPackage*"
find "$BT/MSBuild" -iname "*WindowsXaml*"
```

Every one of these should return at least one hit. If any is empty, the
corresponding `--add` was rejected — check the exact ID against the catalog again.

## 5. Smoke-test: compile and link an appcontainer binary

File existence isn't proof the toolchain actually works end to end. This is the
minimal test that is: it exercises the Store CRT, C++/CX ref-class syntax, the
UWP API surface (`WindowsApp.lib`), and the `VirtualAllocFromApp` API that the
emulator dossiers in this repo depend on for JIT.

```cpp
// t.cpp
#include <windows.h>

ref class Dummy sealed { public: Dummy() {} };

int main() {
    Platform::String^ s = L"hello uwp";
    (void)s;
    void* p = VirtualAllocFromApp(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    (void)p;
    return 0;
}
```

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 store 10.0.26100.0

cl  /nologo /EHsc /ZW /std:c++17 /c t.cpp
link /nologo /OUT:t.exe /APPCONTAINER /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup ^
     t.obj WindowsApp.lib vccorlib.lib
```

Expect both commands to exit `0`. The only diagnostic should be
`warning C4447: 'main' signature found without threading model` — expected, since
a `/ZW` `main()` is not a real UWP activation entry point; it exists only to prove
the toolchain, not to run on the console. Full output and rationale in
[environment.md — Smoke test](environment.md#smoke-test-compile-and-link-an-appcontainer-binary).

## 6. Ready to build

At this point the Build Tools UWP toolchain is verified end to end. Next:

- Follow [port-recipe.md](port-recipe.md) for the current C++20 / Rust / Vulkan
  Dozen / XAudio2 UWP project blueprint.
- For Rust (`x86_64-uwp-windows-msvc` `staticlib` via `RUSTC_BOOTSTRAP=1` +
  `-Z build-std=std,panic_abort`), see [rust-uwp.md](rust-uwp.md).
- For historical spike verification records (both passed and superseded by
  shipping `Ymir` and `gopher64`), see [spikes/sdl3.md](spikes/sdl3.md) and
  [spikes/rust.md](spikes/rust.md).

## Rolling back

To remove exactly what this guide added and nothing else:

```bat
"%INSTALLER%" modify ^
  --installPath "%INSTANCE%" ^
  --remove Microsoft.VisualStudio.Workload.UniversalBuildTools ^
  --remove Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools ^
  --remove Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
  --remove Microsoft.VisualStudio.Component.Windows11SDK.26100 ^
  --passive --norestart
```

This does not remove the Build Tools instance itself, only the components added in
step 3. Some forced dependencies (ARM64 toolsets, .NET SDK components) may remain
if the installer decides other selected components still need them — check
`state.json` afterward, the same way step 4 does.
