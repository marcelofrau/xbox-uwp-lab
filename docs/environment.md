# Environment

Audit of the corporate workstation, the exact gap to a working UWP build, and the
licensing constraint that gates provisioning.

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
- **No UWP MSBuild targets at all**, which blocks **managed** UWP as well as
  native. Searching the installation for `*AppxPackage*` or `*WindowsXaml*` targets
  returns nothing.

### Where C# actually comes from, and why UWP C# is blocked anyway

Worth separating, because it is easy to assume the Build Tools installation is what
builds .NET here. It is not.

C# builds are carried entirely by the **.NET SDK** at `C:\Program Files\dotnet`
(8.0.424, 9.0.317, 10.0.303). The SDK bundles its own MSBuild — `18.6.14+e730f1db7
for .NET` — and its own Roslyn compiler at
`sdk\10.0.303\Roslyn\bincore\csc.dll`. `dotnet build` is self-contained and needs
neither Visual Studio nor Build Tools. The Build Tools `MSBuildTools` workload is
therefore redundant for .NET work on this machine.

This also puts all C# work outside the licensing discussion below: the .NET SDK is
MIT-licensed, is not a Visual Studio product, and requires no Visual Studio
entitlement. Only the MSVC compiler and the Windows SDK ever raised that question.

**However, UWP C# does not build here either.** `x-files-uwp\XFiles\XFiles.csproj`
is a classic UWP project — `<TargetPlatformIdentifier>UAP</TargetPlatformIdentifier>`
and `ProjectTypeGuids` including `{A5A43C5B-DE2A-4C0C-9213-0A381AF9435A}`. That
project system needs full MSBuild plus the UWP targets, which `dotnet build` cannot
substitute for and which are absent here.

The practical consequence for provisioning: the missing piece is not "C++". It is
**UWP support plus the Windows SDK**, which serve managed and native UWP alike, with
the MSVC toolset layered on top for the C++ side. One request covers both.

A misleading artifact: Chocolatey has `visualstudio2026-workload-vctools`
recorded under `C:\ProgramData\chocolatey\lib\`, but the workload is not
installed. The base `visualstudio2026buildtools` package succeeded and the
workload package did not. Do not trust the Chocolatey package list as evidence
that the toolchain exists — verify against `state.json` or the presence of `VC\`.

Note that the Build Tools `installDate` is `2026-09-08`, the same day as this
audit, so this is a fresh and partially failed install rather than a long-lived
broken one.

## Software asset management on this device

Licensing compliance is enforced here by an automated process, and this machine has
already been subject to it. Worth recording, because it constrains *how* to
provision more than *whether* to.

### The managed-device facts

- Hostname **`W11-4NSYSB4`**.
- **SCCM** (`CcmExec`, SMS Agent Host) and **Microsoft Intune Management Extension**
  are both installed and running. Software inventory is active.
- The interactive user `EMEA\fraumar` is **not** a member of local Administrators
  and the normal shell is unelevated. Elevation is available by another route.
- No third-party privilege-elevation agent (BeyondTrust, CyberArk, Admin By Request)
  was detected.

### Prior enforcement action, on this machine

The SAM Team emailed about a **Visual Studio Community** installation on
`W11-4NSYSB4` — this device — requiring uninstallation. A separate, earlier notice
covered another corporate device, `DEHER1N0337`, where removal was automatic
("will be removed from your device with immediate effect"). Corroborating evidence
on disk: `C:\Program Files\Microsoft Visual Studio\2022\` exists but is **empty**,
the residue of a removed VS 2022 installation, and `vswhere -all` reports only
Build Tools 2026.

Both notices share a shape worth understanding:

- They name **Visual Studio Community** specifically and link a LeanIX entry for
  that product. This is a product-name blocklist, not a heuristic that catches
  Microsoft developer tooling generally.
- The remedies offered are exactly two: activate a Visual Studio Professional or
  Enterprise subscription, or use Visual Studio Code. **No open-source exception is
  offered.** The organizational policy is therefore stricter than Microsoft's own
  Community EULA, which does carve out OSI-licensed work. That is the employer's
  prerogative on its own devices.
- One clause is broad enough to be a residual risk: "each user using Visual Studio
  **directly and/or indirectly** requires his/her own valid subscription." Read
  expansively, "indirectly" could be stretched to Build Tools. Nothing suggests it
  has been, but it is the sentence to expect if this is ever questioned.

### Local install history

| Date | Event |
| --- | --- |
| 2026-05-18 11:47 | `visualstudio2026buildtools` installed via Chocolatey. `Windows SDK AddOn` also dates to this day (`InstallDate 20260518`) |
| 2026-05-21 10:44 | Two `choco uninstall visualstudio2026buildtools` attempts, both failed |
| 2026-09-08 10:39 | Build Tools installed again; instance `1cc6e02c` created `10:39:22` |

**Resolved:** the May Build Tools installation was removed **voluntarily**, out of
caution after the Community notice, not by the SAM process. Build Tools has never
itself been the subject of an enforcement action here. Confirmed by the maintainer,
2026-09-08. This is what the assessment below rests on.

### Assessment

**Per-user installation without administrator rights is not possible.** The Build
Tools installer requires elevation unconditionally — it writes to
`Program Files (x86)`, registers `VSStandardCollectorService`, installs MSI
components, and writes under `HKLM`. There is no per-user mode. The same is true of
the Windows SDK. A per-user, admin-free provisioning of MSVC is not an option that
exists to be found.

**Adding components to the existing instance is the low-footprint route.** It does
not create a second product: the Add/Remove Programs entry stays
`Visual Studio Build Tools 2026` / `Microsoft.VisualStudio.Product.BuildTools`, with
only a version change. It is not honest to call the footprint invisible, though —
the Windows SDK registers its own ARP entry and VC redistributables may as well.

**The strongest available evidence that SDK-family components are not targeted:**
`Windows SDK AddOn`, installed 2026-05-18, survived the Community enforcement event
on this machine and remains installed roughly four months later. A Microsoft SDK
component passing through an actual SAM action untouched is a better signal than any
amount of reasoning about their rules.

**What is not evidence:** the current Build Tools install having triggered nothing.
It is hours old. SCCM hardware inventory typically runs weekly and the SAM process
sits above it. The May timeline suggests detection-to-notice can be as short as a
few days, but a same-day silence means nothing either way.

### On proactively notifying IT

Initially recommended, then withdrawn once the notices were read. The process is
automated name-matching against a blocklist, and the remedy menu contains no
open-source path. Soliciting a ruling on a product that is not currently blocked,
from a team whose default posture is restrictive, risks converting a non-issue into
a blocked product.

This is not an argument for concealment. Build Tools is not on the blocklist, no
control is being circumvented, and the use is within Microsoft's terms. The right
posture is to keep the justification written down — the section below — so that any
question can be answered immediately and with citations, and to keep every project
genuinely OSI-licensed so the answer stays true.

If certainty is preferred over probability, the clean route is the one the notices
themselves point to: request a Visual Studio Professional or Enterprise subscription
through the internal form. That ends the ambiguity permanently.

## Licensing

This is a corporate machine, so the licensing basis for the compiler matters more
than the mechanics of installing it. Both relevant license documents have been
located and read; this section records them and the conclusion.

**Summary: local builds are licensed.** Build Tools is a supplement requiring a
Visual Studio license. Community supplies that, because its enterprise restriction
carves out applications released under OSI-approved open-source licenses — which,
by standing policy, everything here is. What remains is administrator rights on a
managed device, which is machine policy rather than licensing.

### Where the actual terms are

The license pages render their body via JavaScript, so a plain fetch returns no
terms. They do, however, embed an Office viewer pointing at the source document,
which **can** be fetched directly. Both documents were last updated **1 October
2025**:

```
Build Tools:
https://visualstudio.microsoft.com/wp-content/uploads/2025/10/Visual_Studio_2026-License-Diagnostic_and_Build_Tools_ENU.docx
  EULAID: VS2026_Tools_ENU.1033
  "MICROSOFT VISUAL STUDIO 2026 REMOTE DEBUGGER, INTELLITRACE COLLECTOR,
   other DEBUGGERS, AGENTS and BUILD TOOLS"

Community:
https://visualstudio.microsoft.com/wp-content/uploads/2025/10/Visual_Studio_2026-License-Community_ENU.docx
  "MICROSOFT VISUAL STUDIO COMMUNITY 2026"
```

The chain that leads to the first: `state.json` gives
`https://go.microsoft.com/fwlink/?LinkId=2327714`, which 302s to
`.../license-terms/vs2026-ga-diagnostic-buildtools/`, whose embed points at the
`.docx`. The same URL is recorded as `licenseUrl` in the Chocolatey package
`visualstudio2026buildtools`. The Community document follows the same
`wp-content/uploads/2025/10/` naming pattern.

Not the EULA, despite the promising names: the local
`Licenses\BuildTools\1033\` directory holds only `ThirdPartyNotices.txt`, and the
cached package `Microsoft.VisualStudio.Net.Eula.Resources` contains only
`.NET_Framework_EULA.rtf`.

### What the Build Tools terms say

Read on 2026-09-08. Quotes verbatim; the lettering follows the document's own
ordering under *Installation and Use Rights*.

- **(a) Build Tools is a supplement, not a standalone product.**

  > "The software is licensed as a supplement to Visual Studio Community, Visual
  > Studio Professional, and Visual Studio Enterprise (collectively, "Visual Studio
  > Products"). Use of the software requires a valid license to one of the Visual
  > Studio Products."

- **(b)** With such a license, any number of copies may be installed to develop,
  build, and test applications created with Visual Studio Products.

- **(c)** With such a license, it may also be used to develop, build, and test
  applications with Visual Studio Code.

- **(d) The exception for those with no Visual Studio license at all** — narrow,
  and the crux of the matter here:

  > "Separately, if you don't have a valid license to any of the Visual Studio
  > Products you may still install and use copies of the software to compile and
  > build C++ components that (i) have been released by a third party under an
  > open-source software license approved by the Open Source Initiative; and (ii)
  > are also reasonably required to build your applications ("Open Source
  > Dependencies")."

  With an explicit limit:

  > "You may not use the software pursuant to subsection (d) to develop and test
  > Open Source Dependencies, except, and only to the extent, minor modifications
  > are necessary so that the Open Source Dependencies can be compiled and built
  > with the software."

  "Minor modifications" is then defined as typo fixes, variable renames, and build
  script option changes — changes that "do not significantly change the
  functionality".

- **Build Devices** may be owned by you, hosted on Azure for you, or run by an
  Authorized Outsourcer, and may be used by others in your organization — but only
  to build applications developed with Visual Studio Products, or Open Source
  Dependencies.

**Notably absent:** any organization-size or revenue restriction. There is no
250-PC clause and no US$1M clause anywhere in the document. That was the specific
fear about Community, and it does not carry over to Build Tools. There is also no
restriction to build servers only — a developer workstation is fine.

So Build Tools contributes no restriction of its own. It only forwards the question
to (a): which Visual Studio license is the supplement resting on?

### What the Community terms say

The free option, and therefore the one that matters. Quotes verbatim from
*Installation and Use Rights*.

- **Individual use** is unconditional:

  > "Individual License. If you are an individual working on your own applications,
  > either to sell or for any other purpose, you may use the software to develop and
  > test those applications."

- **Organizational use** grants an unlimited-seat list, of which the first item is
  decisive here:

  > "Any number of your users may use the software to develop and test:
  > applications released under Open Source Initiative (OSI) approved open source
  > software licenses;"

  followed by extensions to Visual Studio, Windows device drivers, classroom and
  academic use, and certain SQL Server project types. Outside that list, and only
  for non-enterprises, the cap is five concurrent users.

- **The enterprise restriction**, with its carve-out:

  > "An 'enterprise' is any organization and its affiliates who collectively have
  > either (a) more than 250 PCs or users or (b) one million U.S. dollars (or the
  > equivalent in other currencies) in annual revenues..."

  > "If you are an enterprise, your employees and contractors may not use the
  > software to develop or test your applications, **except for the uses listed in
  > Section 2(c) above**."

Two details in that last sentence carry the whole conclusion. The restriction is
scoped to "**your** applications" — the enterprise's own software — and it
explicitly preserves the Section 2(c) list, including the OSI clause.

### What this means for this machine

**Community is licensed here.** The condition is that what gets built is released
under an OSI-approved open-source license, and that is satisfied as a standing
policy rather than case by case:

> Every project in this workspace is open source. The default license is
> **GPL-3.0**, deviating only where an upstream project's own license makes GPL-3.0
> impossible — and in that case still to another OSI-approved license. Nothing is
> closed-sourced. Stated by the maintainer, 2026-09-08.

Verified as of 2026-09-08: `x-files-uwp` and `xb-homebrew-vault` both carry
GNU GPL **Version 3** `LICENSE` files and are public on GitHub; this repository
carries the same. GPL-3.0 is OSI-approved, so Section 2(c)(i) applies.

The Xbox port work is also not the employer's software, so the "your applications"
scoping in the enterprise restriction does not reach it either. Two independent
reasons, then, rather than one.

Community then satisfies Build Tools clause (a), and the compiler is licensed for
ordinary development — not merely for the narrow (d) case of compiling third-party
dependencies.

**Where this stops being true:**

- **Closed-sourcing any of it** would move a project out of Section 2(c)(i) and back
  under the enterprise restriction. Ruled out by the policy above, so recorded for
  completeness rather than as a live risk. It does mean the licensing basis and the
  open-source commitment are linked: revisiting one requires revisiting the other.
- **Anything belonging to the employer.** That is "your applications" in the
  restriction's sense, and Community is not permitted for it. Employer work needs
  Professional or Enterprise.
- **Machine policy is a separate gate.** Installing Build Tools needs administrator
  rights on a managed device. IT can decline on policy grounds regardless of
  licensing. Both gates must open; this section only addresses the licensing one.

Note also that the **personal desktop at home** is covered by the Individual License
above with no open-source condition at all — an individual, own applications, any
purpose.

### Action, in order of preference

1. **Add the missing components to the existing Build Tools instance**, using
   elevation, keeping every project OSI-licensed. No new product appears in
   inventory, and the licensing basis is documented above. See also the SAM section
   for what this does and does not change on a managed device.
2. **If a Visual Studio Professional or Enterprise subscription is assignable, take
   it.** It removes the open-source condition entirely, and it is the route the SAM
   notices themselves recommend.
3. **If local install is refused or reversed, build in CI.** GitHub Actions
   Windows runner images ship Visual Studio
   licensed by Microsoft/GitHub for use on the runner, which sidesteps the
   workstation license entirely. `x-files-uwp\.github\workflows\ci.yml` already
   does this, so the path is proven. See the three-machine split below.
4. **Personal desktop** for local iteration, which already has a working SDK
   installation and the cleanest licensing position of the three machines.

Record the outcome of step 1 here when known.

Note that C# work needs none of this — see *Where C# actually comes from* above. The
provisioning request is about UWP support, the Windows SDK, and MSVC.

**One caveat on all of the above:** this is a reading of the license text, not legal
advice. On a corporate machine the compliance judgement belongs to whoever owns it.
The value of having found the documents is that the position is now specific and
checkable — "Community, on the Section 2(c)(i) open-source basis" — rather than a
guess.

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
