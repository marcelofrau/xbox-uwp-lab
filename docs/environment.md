# Environment

Audit of the corporate workstation, the exact gap to a working UWP build, and the
unresolved licensing question that gates provisioning.

Audited 2026-09-08.

## What is present

| Component | State |
| --- | --- |
| Visual Studio Build Tools 2026 | Installed, `18.9.12120.119`, at `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools` |
| MSBuild | `MSBuild\Current\Bin\MSBuild.exe` — present and functional |
| .NET SDK | 8.0.424, 9.0.317, 10.0.303 |
| Rust | rustup 1.29.1, rustc 1.98.1; toolchains `stable-x86_64-pc-windows-gnu` (default) and `stable-x86_64-pc-windows-msvc` |
| CMake / Ninja | Present via mingw64 and scoop |
| Python | 3.14 |
| Package managers | scoop (~90 apps, no admin), winget 1.29.290, Chocolatey, `gsudo` |
| Hardware | AMD64, 22 cores, C: 147 GB free, D: 36 GB free |

## What is missing

The Build Tools installation is **MSBuild-only**. The instance state file at
`C:\ProgramData\Microsoft\VisualStudio\Packages\_Instances\1cc6e02c\state.json`
lists exactly four selected packages:

```
Microsoft.VisualStudio.Workload.MSBuildTools      (Workload)
Microsoft.Component.MSBuild
Microsoft.VisualStudio.Component.Roslyn.Compiler
Microsoft.VisualStudio.Component.CoreBuildTools
```

Consequences:

- **No MSVC C++ compiler.** There is no `VC\` directory under the installation
  root; `cl.exe` does not exist anywhere on the machine.
- **No Windows SDK.** `C:\Program Files (x86)\Windows Kits\10\` contains only a
  leftover `UnionMetadata\Facade`. No `Include\`, no `Lib\`, no `bin\`.
- **No packaging tools.** `makeappx.exe`, `signtool.exe`, `makepri.exe`,
  `pvk2pfx.exe` are all absent.
- **No C++ UWP support.** This is a component distinct from the desktop C++
  toolset, and is what supplies `vccorlib.lib`, the `/ZW` WinRT language
  extensions, `platform.winmd`, and the `Microsoft.AppXPackage.targets` MSBuild
  targets. Without it, C++ compiles for desktop but not for UWP.

A misleading artifact: Chocolatey has `visualstudio2026-workload-vctools`
recorded under `C:\ProgramData\chocolatey\lib\`, but the workload is not
installed. The base `visualstudio2026buildtools` package succeeded and the
workload package did not. Do not trust the Chocolatey package list as evidence
that the toolchain exists — verify against `state.json` or the presence of `VC\`.

Note that the Build Tools `installDate` is `2026-09-08`, the same day as this
audit, so this is a fresh and partially failed install rather than a long-lived
broken one.

## The licensing question — unresolved and blocking

This is a corporate machine, so the licensing basis for the compiler matters more
than the mechanics of installing it.

**Established:**

- The **Visual Studio Community** license restricts organizational use.
  Organizations exceeding 250 PCs *or* US$1M annual revenue may not use it,
  subject to narrow exceptions (open source contribution, academic research,
  classroom). Avoiding Community on this machine is the correct instinct.
- The **Windows SDK** carries its own permissive license for developing
  applications, with no revenue or organization-size restriction.
- The installed Build Tools product declares its license as
  `https://go.microsoft.com/fwlink/?LinkId=2327714`, taken verbatim from
  `state.json`. That link resolves (HTTP 302) to
  `https://visualstudio.microsoft.com/license-terms/vs2026-ga-diagnostic-buildtools/`
  — the *"Microsoft Diagnostic and Build Tools for Visual Studio 2026"* terms.
  This is a **separate license document from Community**, so Community's
  250-PC/US$1M clause does not automatically apply to Build Tools.

**Not established:** the actual clause text. The license page renders its body
via JavaScript and returns no terms to a plain fetch, and the local installation
ships only `Licenses\BuildTools\1033\ThirdPartyNotices.txt` — no EULA on disk.
Historically these Build Tools terms have conditioned use on the user being
licensed for some Visual Studio edition; whether that still holds for 2026 could
not be confirmed here.

**Therefore this is not a green light.** Directionally favourable, unverified in
substance.

### How to resolve it

The Build Tools installer displays the EULA before the accept step. Read it
there, or have IT/legal review the link above. The specific questions to answer:

1. Does use require the user to hold a Visual Studio license or subscription?
2. Is there any organization-size or revenue restriction?
3. Is use permitted on a corporate developer workstation, as opposed to only on
   a build server?

Record the answer in this document before provisioning.

### Why the portable-MSVC route was rejected

Extracting MSVC from Microsoft's installer manifests — the `portable-msvc.py`
family of scripts — was considered and rejected. Those scripts download genuine
Microsoft MSVC payloads while bypassing EULA presentation and acceptance. The
binaries remain Microsoft's and remain governed by the Visual Studio terms; the
only thing portability removes is the need for administrator rights.

It solves the *technical* obstacle and worsens the *legal* one. Since avoiding
legal exposure was the entire motivation, it fails on its own terms and is not
pursued.

## Provisioning plan

Contingent on the licensing question resolving favourably. Requires
administrator rights once; `gsudo` is available.

Add to the existing Build Tools 18 instance rather than installing a second
product:

```
vs_BuildTools.exe --productId Microsoft.VisualStudio.Product.BuildTools ^
  --channelId VisualStudio.18.Release ^
  --add Microsoft.VisualStudio.Workload.VCTools ^
  --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
  --add Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools ^
  --add Microsoft.VisualStudio.Component.Windows10SDK.19041 ^
  --add Microsoft.VisualStudio.Component.Windows11SDK.26100 ^
  --includeRecommended --passive --norestart
```

Component rationale:

- `Workload.VCTools` — the C++ build tools workload, MSBuild plus C++ core.
- `Component.VC.Tools.x86.x64` — the MSVC x64 compiler itself. This exact ID also
  happens to be what `x-files-uwp\XFiles\Native\build-native.ps1` probes for via
  `vswhere`, so installing it makes that script self-configure.
- `ComponentGroup.UWP.VC.BuildTools` — **the critical piece.** C++ Universal
  Windows Platform tools. Everything else is useless for UWP without it.
- `Windows10SDK.19041` — matches the SDK version pinned by the reference ports
  (`CMAKE_SYSTEM_VERSION 10.0.19041.0` in `sm64ex-uwp` and
  `Starfox64Recomp-uwp`) and by `x-files-uwp`'s `TargetPlatformVersion`.
- `Windows11SDK.26100` — current SDK, supplies up-to-date `makeappx`/`signtool`.

Component IDs above are documented for the VS 2022 moniker; Microsoft's docs
currently serve 2022 content for the 2026 view. Verify each ID is accepted by the
VS 18 installer and adjust against the channel manifest at
`https://aka.ms/vs/18/stable/channel` if any is rejected.

### Verification after provisioning

```bash
# Compiler exists and reports a version
"$BT/VC/Auxiliary/Build/vcvars64.bat" && cl.exe

# UWP support present — these must exist
ls "$BT/VC/Tools/MSVC"/*/lib/x64/vccorlib.lib
ls "$BT/MSBuild/Microsoft/VisualStudio/v18.0/AppxPackage/"

# Packaging tools on PATH after vcvars
where makeappx.exe signtool.exe makepri.exe
```

## Environment split

Regardless of how licensing resolves, work divides across three machines. This
split is worth preserving because it isolates the licensing-sensitive step.

| Machine | Role |
| --- | --- |
| Corporate workstation | Authoring, .NET/Avalonia, Rust with the `gnu` toolchain, research, docs. All permissively licensed. |
| GitHub Actions | MSVC/UWP compilation and appx packaging. Runner images ship Visual Studio licensed by Microsoft/GitHub for use on the runner — the sanctioned path, no local install, no admin. `x-files-uwp\.github\workflows\ci.yml` already does exactly this. |
| Personal desktop | Deploy and test against the Series X, where an SDK setup already works. |

If local provisioning is blocked for any reason, CI-first remains a complete
fallback: it costs fast local C++ iteration and nothing else. Rust-on-UWP also
requires the MSVC linker, so it follows the same routing.

## Rust-specific environment gaps

- The **default toolchain is `x86_64-pc-windows-gnu`**. UWP targets require MSVC.
  The `stable-x86_64-pc-windows-msvc` toolchain is installed but currently has no
  linker to call.
- `rustup target list | grep uwp` returns **nothing**. The UWP targets are Tier 3
  and ship no precompiled `std`, so they cannot be added with `rustup target add`.
  See [rust-uwp.md](rust-uwp.md) for what this actually requires.
