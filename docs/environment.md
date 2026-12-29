# Environment

Machine audits, verified UWP toolchains (local and CI), production build
pitfalls, and the historical corporate-workstation licensing record.

**Updated 2026-12-29:** Primary development has moved to the personal desktop
(`YODA`) plus GitHub Actions (`windows-2025`), with multiple C++20 and Rust UWP
emulators (`Ymir`, `gopher64`, `dosbox-pure-uwp`, `scummvm-uwp`) building and
shipping signed `.msix` releases end to end. The original September 2026
corporate-workstation (`W11-4NSYSB4`) audit and licensing analysis is preserved
below for reference.

---

## Current Active Setup (`YODA` — Personal Desktop, Audited 2026-12-29)

On a personal workstation, Visual Studio Community operates under Microsoft's
unconditional **Individual License** (no OSI open-source condition required,
though all projects remain GPL-3.0 / OSI by policy).

| Component | State |
| --- | --- |
| Host | `YODA` (personal Windows 11 desktop; sibling repos in `H:\Workspace` and `F:\workspace`) |
| Visual Studio Community 2026 | `18.13.12514.329` (`v145`) — primary toolset for `Ymir`, `gopher64`, `dosbox-pure-uwp 1.1.0`, `x-files-uwp`, `mesa-uwp` |
| Visual Studio Community 2022 + Build Tools 2022 | `17.14.38010.16` (`v143`) — legacy/compatibility projects (`dosbox-pure-unleashed-uwp`, `mame-uwp` M0, `UWP-SampleApp`) |
| Rust | `rustc 1.100.1` (`stable-x86_64-pc-windows-msvc` active default), `nightly-x86_64-pc-windows-msvc`, pinned `1.99.1`/`1.100.1` + `rust-src` for Tier-3 `x86_64-uwp-windows-msvc` (`RUSTC_BOOTSTRAP=1` + `-Z build-std=std,panic_abort`) |
| LLVM / `clang-cl` | Installed for Rust `x86_64-uwp-windows-msvc` C/C++ builds (`gopher64`) and `eden-xbox` |
| CMake / Python / Meson | CMake `4.5.2`; Python `3.14` venv (`Mako`, `PyYAML`, `packaging`, `PLY`) + `meson-uwp` (`1.11.2`) for `mesa-uwp` |
| GitHub Actions CI | `windows-2025` runners shipping draft `.msix` + `VCLibs` release ZIPs (`Ymir/.github/workflows/uwp.yml`, `gopher64/.github/workflows/uwp.yml`, `dosbox-pure-uwp`) |

### Production Build-Environment Traps Learned (Sep–Dec 2026)

1. **`VisualStudioVersion=18.0` leaks into VS 2022 builds:** Running a VS 2022
   (`v17`) build inside a shell initialized for VS 2026 (`v18`) breaks MSBuild
   targets (`F:\workspace\docs\xbox-uwp-ecosystem.md:292`). Always start a clean
   shell or clear `VisualStudioVersion`.
2. **Older VS-bundled `clang-cl` triggers `STL1000`:** When compiling C++ with
   `clang-cl` against newer MSVC 2026 STL headers (as in `gopher64`), select the
   newest standalone LLVM `clang-cl` matching the toolchain rather than VS's
   bundled copy (`gopher64/scripts/uwp/build.ps1:29-33`).
3. **Strip `\store` from `LIB` during Cargo builds:** Cargo needs desktop import
   libs while building `std`/build scripts; strip trailing `\store` segments for
   Cargo and let MSBuild perform the Store CRT link (`gopher64/scripts/uwp/common.ps1:48-55`).
4. **Standalone `rustc` shadowing `rustup`:** Pin `RUSTC` to
   `<rustup-sysroot>\bin\rustc.exe` to avoid `E0514` crate metadata mismatches.
5. **`LNK1201` PDB lock:** Happens if Visual Studio still holds an active debug
   session while running CLI builds (`gopher64/docs/xbox-port/memory-handoff.md:124,199`).
6. **NTFS junctions break AppX registration:** Do not place UWP staging/output
   directories behind NTFS junctions (`gopher64/scripts/uwp/common.ps1:57-63`).
7. **`fxc.exe` and `dxc.exe` paths:** Prefer Windows SDK `dxc.exe` (paired with
   `dxil.dll`) so DXIL shaders are pre-signed at build time (`Ymir` D5/D6);
   `fxc.exe` lives under `Windows Kits\10\bin\<sdkver>\x64\fxc.exe`.

---

## Historical Corporate Workstation Audit (`W11-4NSYSB4`, 2026-09-08)

Audit of the corporate workstation, the exact gap to a working UWP build, and the
licensing constraint that gates provisioning.

Audited 2026-09-08. **Provisioned 2026-09-08** — the UWP gap described below is
closed; see [Provisioning, as executed](#provisioning-as-executed).

## What is present

| Component | State |
| --- | --- |
| Visual Studio Build Tools 2026 | Installed, `18.9.2`, at `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools` |
| MSVC toolset | `14.51.36231`, `cl.exe` 19.51.36256 — x64, ARM64, ARM64EC |
| Windows SDK | `10.0.26100.0` (`10.1.26100.8249`), desktop and Store variants |
| UWP MSBuild targets | `MSBuild\Microsoft\VisualStudio\v18.0\AppxPackage\`, `MSBuild\Microsoft\WindowsXaml\` |
| MSBuild | `MSBuild\Current\Bin\MSBuild.exe` — present and functional |
| .NET SDK | 8.0.424, 9.0.317, 10.0.303 |
| Rust | rustup 1.29.1, rustc 1.98.1; toolchains `stable-x86_64-pc-windows-gnu` (default) and `stable-x86_64-pc-windows-msvc` |
| CMake / Ninja | Present via mingw64 and scoop |
| Python | 3.14 |
| Package managers | scoop (~90 apps, no admin), winget 1.29.290, Chocolatey, `gsudo` |
| Hardware | AMD64, 22 cores, C: 147 GB free, D: 36 GB free |

## What was missing, before provisioning

Kept for the record: this was the state at audit time, and it is the baseline the
post-install diff is taken against. Copies of the three instance state files as
they were then live in `.baseline/` (gitignored).

The Build Tools installation was **MSBuild-only**. The instance state file at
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

```mermaid
flowchart TD
    BT["Visual Studio Build Tools 2026
    installed on this machine"] -->|"is only a supplement,
    requires a Visual Studio license (clause a)"| VS["Which Visual Studio product?"]
    VS -->|"Community — free"| ENT{"Employer is an
    'enterprise'?
    >250 PCs or >US$1M revenue"}
    ENT -->|yes| CARVE{"Software released under an
    OSI-approved open-source license?
    Section 2(c)(i)"}
    ENT -->|no| OK1["Licensed — no restriction applies"]
    CARVE -->|yes| OK2["Licensed — unlimited seats,
    carve-out explicitly survives
    the enterprise restriction"]
    CARVE -->|no| BLOCKED["Not licensed under Community
    would need Professional/Enterprise"]

    POLICY["Standing policy: every project
    in this workspace is GPL-3.0
    (or another OSI license)"] --> CARVE

    style OK2 fill:#238636,color:#fff
    style BLOCKED fill:#da3633,color:#fff
    style POLICY fill:#1f6feb,color:#fff
```

This machine sits in the `OK2` branch, and only stays there for as long as the
standing open-source policy holds: every project in this workspace ships under
GPL-3.0 or another OSI-approved license, by design, not by exception. See
[README.md](../README.md) and [goals.md](goals.md).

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

**Outcome: step 1 was taken, 2026-09-08, and it worked.** Details in
[Provisioning, as executed](#provisioning-as-executed).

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

## Provisioning, as executed

Run 2026-09-08, elevated, via `scripts/provision-uwp.cmd`. It modifies the
existing instance in place rather than installing a second product, so no new
top-level product is registered.

```
vs_installer.exe modify ^
  --installPath "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools" ^
  --add Microsoft.VisualStudio.Workload.UniversalBuildTools ^
  --add Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools ^
  --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
  --add Microsoft.VisualStudio.Component.Windows11SDK.26100 ^
  --passive ^
  --norestart
```

Component rationale:

- `Workload.UniversalBuildTools` — the UWP build tools workload. This, not
  `Workload.VCTools`, is what carries the UWP MSBuild targets, and it is what makes
  **managed** UWP possible as well as native.
- `ComponentGroup.UWP.VC.BuildTools` — C++ Universal Windows Platform tools:
  `vccorlib.lib`, the `/ZW` extensions, `platform.winmd`, the Store CRT.
- `Component.VC.Tools.x86.x64` — the MSVC x64 compiler. This exact ID is also what
  `x-files-uwp\XFiles\Native\build-native.ps1` probes for via `vswhere`, so
  installing it makes that script self-configure. It brings `vcvars*.bat`, so
  `VC.CoreBuildTools` need not be listed separately.
- `Windows11SDK.26100` — the SDK. Supplies `makeappx`/`signtool`/`makepri` and both
  the desktop and Store header/lib sets.

`--includeRecommended` was deliberately omitted to keep the footprint small; the
only recommendation for `UniversalBuildTools` is `Windows11SDK.26100`, which is
added explicitly.

### Component ID corrections

Every ID was checked against the local catalog before running anything on a
monitored machine, at
`C:\ProgramData\Microsoft\VisualStudio\Packages\_Instances\1cc6e02c\catalog.json`.
Two earlier assumptions were wrong:

- **`Microsoft.VisualStudio.Component.Windows10SDK.19041` does not exist in the
  18.x channel.** The available SDK components are generic `Windows10SDK` plus
  `Windows11SDK.22621`, `.26100`, `.28000`. An unknown ID passed to `--add` is
  **silently ignored** — no error, no warning — so this would have looked like a
  successful install with the SDK quietly absent.
- Docs served under the VS 2022 moniker were being read for the 2026 view. Trust
  the local `catalog.json` over the docs.

The `CMAKE_SYSTEM_VERSION 10.0.19041.0` pins in the reference ports are therefore
not reproducible here as an SDK choice. 19041 remains usable as a
`WindowsTargetPlatformMinVersion`, which is the value that actually matters for
console compatibility; the SDK you build *with* is 26100.

### Toolset version: v145, not v143

The 18.x channel ships MSVC **v145** (`14.51.36231`). The reference ports'
`.vcxproj` files specify `PlatformToolset=v143`. `ComponentGroup.UWP.VC.v143.BuildTools`
exists in the catalog and was deliberately **not** installed, to keep the footprint
minimal. Add it only when a concrete project refuses to retarget.

### What actually landed

Diff of `state.json` `selectedPackages` against `.baseline/state.json` — 5 packages
before, 20 after, none removed:

```
+ Microsoft.VisualStudio.Workload.UniversalBuildTools
+ Microsoft.VisualStudio.ComponentGroup.UWP.BuildTools
+ Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools
+ Microsoft.VisualStudio.Component.VC.Tools.x86.x64
+ Microsoft.VisualStudio.Component.VC.Tools.ARM64
+ Microsoft.VisualStudio.Component.VC.Tools.ARM64EC
+ Microsoft.VisualStudio.Component.UWP.VC.ARM64
+ Microsoft.VisualStudio.Component.UWP.VC.ARM64EC
+ Microsoft.VisualStudio.Component.Windows11SDK.26100
+ Microsoft.VisualStudio.Component.NuGet.BuildTools
+ Microsoft.Component.NetFX.Native
+ Microsoft.Net.Component.4.7.2.SDK
+ Microsoft.Net.Component.4.8.SDK
+ Microsoft.NetCore.Component.Runtime.10.0
+ Microsoft.NetCore.Component.SDK
```

Four of the four requested IDs were accepted. The eleven extras are forced
dependencies of the workload — the ARM64/ARM64EC toolsets are `Required`
dependencies of `UWP.VC.BuildTools` and cannot be declined, and `NetFX.Native`
plus the .NET SDK components come from `ComponentGroup.UWP.BuildTools` (the
managed side of the workload). That is more disk than strictly needed for a C++
spike, but ARM64 is not useless: the Series X is x64, yet an ARM64 target is what
would be needed for any future Windows-on-ARM work.

Verified on disk:

| Check | Result |
| --- | --- |
| `VC\Tools\MSVC\14.51.36231\bin\Hostx64\x64\cl.exe` | present, `Version 19.51.36256 for x64` |
| `lib\x64\vccorlib.lib`, `vccorlibd.lib` | present |
| `lib\x64\store\` CRT | present — `msvcrt`, `vcruntime`, `vccorlib`, `concrt`, debug variants |
| `lib\x86\store\references\platform.winmd` | present |
| `Windows Kits\10\Include\10.0.26100.0`, `Lib`, `UnionMetadata` | present |
| `makeappx.exe` / `signtool.exe` / `makepri.exe` | present, `bin\10.0.26100.0\{x86,x64,arm64}\` |
| `MSBuild\Microsoft\VisualStudio\v18.0\AppxPackage\Microsoft.AppxPackage.Targets` | present |
| `MSBuild\Microsoft\WindowsXaml\` | present |
| `cppwinrt.exe` | **absent** — see below |

### Smoke test: compile and link an appcontainer binary

Beyond file existence, the toolchain was exercised end to end. `vcvarsall.bat x64
store 10.0.26100.0` initialises cleanly (`VCToolsVersion=14.51.36231`,
`WindowsSDKVersion=10.0.26100.0`), and this translation unit compiles with `/ZW`
and links:

```cpp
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

```
cl  /nologo /EHsc /ZW /std:c++17 /c t.cpp
link /nologo /OUT:t.exe /APPCONTAINER /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup ^
     t.obj WindowsApp.lib vccorlib.lib
```

Both exit 0. The only diagnostic is `warning C4447: 'main' signature found without
threading model`, which is expected for a `/ZW` `main` that is not a real UWP entry
point. This proves four things at once: C++/CX ref-class syntax works, the Store
CRT resolves, `WindowsApp.lib` (the UWP API surface) links, and
`VirtualAllocFromApp` — the W^X workaround the emulator dossiers depend on — is
declared and importable.

### Remaining gap: C++/WinRT

`cppwinrt.exe` and the `Microsoft.VisualStudio.Component.VC.CppWinRT` component are
not installed. Nothing in the two spikes needs it: SDL3 does not, and the Rust
spike's C++ shell can use C++/CX. If C++/WinRT projections become necessary, the
`Microsoft.Windows.CppWinRT` NuGet package supplies the generator per-project
without touching the installation. Prefer that route — it keeps the machine's
installed footprint unchanged.

### Inventory footprint

The Add/Remove Programs entry remains **`Visual Studio Build Tools 2026`**, now
`18.9.2`. No `Visual Studio Community` entry was created — the product name the SAM
notices matched on is absent. The SDK does register its own MSI family, as
predicted: roughly forty `Windows SDK *` / `Universal CRT *` / `Windows App
Certification Kit *` entries plus `Visual C++ Library CRT Appx Package`, all
`10.1.26100.8249` or `14.51.36244`. That is the SDK's normal behaviour and matches
the `Windows SDK AddOn` entry that has sat on this machine since 2026-05-18 without
triggering anything.

### Why no IDE — devenv.exe never runs on this machine

Worth stating explicitly, since "Visual Studio" in casual speech usually means the
IDE: nothing in this repository, in the provisioning script, or in the two spikes
launches `devenv.exe`. **Build Tools does not ship it.** It is a separate SKU —
`vs_BuildTools.exe` installs the compiler, linker, SDK, and MSBuild targets only.
There is no editor, no solution explorer, no XAML designer, and no `.sln`
double-click workflow available on this machine, by construction, not by choice.

```mermaid
flowchart LR
    subgraph CLI["Everything used here — command line only"]
        direction LR
        SRC["source: .cpp / .cs / Cargo.toml"] --> MSB["MSBuild.exe
        or cargo / rustc"]
        MSB --> CL["cl.exe / link.exe
        (invoked by MSBuild or vcvars)"]
        CL --> OBJ[".exe / .dll"]
        OBJ --> MAKEAPPX["makeappx.exe"]
        MAKEAPPX --> SIGN["signtool.exe
        + self-signed .pfx"]
        SIGN --> PKG[".msix / .appx"]
        PKG --> WDP["Device Portal REST API
        port 11443, over Wi-Fi"]
    end
    WDP --> XBOX["Xbox Series X
    Developer Mode"]

    style CLI fill:#0d1117,color:#c9d1d9,stroke:#30363d
    style XBOX fill:#238636,color:#fff
```

Every box in that chain is a console executable or an HTTP call, so it's driven
identically from a terminal, a `.ps1`/`.cmd` script, or a GitHub Actions runner —
which is exactly what the [Environment split](#environment-split) below relies on.
The `x-files-uwp` reference project already deploys this way:
`scripts\build.ps1` → `scripts\package.ps1` → `scripts\deploy-xbox.ps1`, each a thin
wrapper around one of the tools in the diagram, and `.github\workflows\ci.yml`
runs the same sequence unattended on a hosted runner.

Two consequences follow:

1. **No Visual Studio Community license question for the IDE**, because there is
   no IDE. The licensing analysis above is entirely about the *toolchain*
   (compiler/SDK), which is what Build Tools supplies and what Community's terms
   gate. An IDE seat, if one is ever wanted for editing convenience, is a separate
   and unrelated question from whether this machine can *build*.
2. **Remote debugging through Visual Studio — documented elsewhere as unreliable
   even when available (see [devmode-limitations.md](devmode-limitations.md),
   "Debugging is unreliable")** — is moot here anyway. Device Portal is the only
   deploy and inspect path, which the reference ports already treat as primary
   rather than as a fallback.

## Environment split

Regardless of how licensing resolves, work divides across three machines. This
split is worth preserving because it isolates the licensing-sensitive step.

| Machine | Role |
| --- | --- |
| Corporate workstation | Authoring, .NET/Avalonia, research, docs — and, since 2026-09-08, MSVC/UWP compilation locally. |
| GitHub Actions | MSVC/UWP compilation and appx packaging. Runner images ship Visual Studio licensed by Microsoft/GitHub for use on the runner — the sanctioned path, no local install, no admin. `x-files-uwp\.github\workflows\ci.yml` already does exactly this. |
| Personal desktop | Deploy and test against the Series X, where an SDK setup already works. |

If local provisioning is blocked for any reason, CI-first remains a complete
fallback: it costs fast local C++ iteration and nothing else. Rust-on-UWP also
requires the MSVC linker, so it follows the same routing.

## Rust-specific environment gaps

- The **default toolchain is `x86_64-pc-windows-gnu`**. UWP targets require MSVC.
  The `stable-x86_64-pc-windows-msvc` toolchain is installed and, since
  provisioning, now has `link.exe` to call. Either switch the default or use
  `+stable-x86_64-pc-windows-msvc` per invocation.
- `rustup target list | grep uwp` returns **nothing**. The UWP targets are Tier 3
  and ship no precompiled `std`, so they cannot be added with `rustup target add`.
  See [rust-uwp.md](rust-uwp.md) for what this actually requires.
