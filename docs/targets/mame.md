# Target Dossier — MAME (IN PROGRESS — Paused at `0.237` Bring-Up)

**Status: in progress (paused during M0 `0.237` compile bring-up, 8 errors left).**

- Local clones: `H:\Workspace\mame-uwp` (detached shallow `depth 1` snapshot at
  `34d83574`, tag `mame0237`), restore plan at
  `F:\workspace\docs\mame-uwp-restore-plan.md`, bring-up status at
  `H:\Workspace\mame-uwp\docs\uwp\{PLAN,STATUS}.md` (dated `2026-10-08`).
- Goal: revive MAME's official UWP OSD (last shipped in MAME `0.237`, removed
  upstream `2021-10-26`) and bring it forward to **`0.289`**, targeting
  **`SUBTARGET=arcade` first**.

---

## Major De-Risking Since September 2026

The #1 historical blocker in this dossier — *"whether `VirtualProtectFromApp`
even works on retail Series X for MAME's dynamic recompilers (DRC)"* — is now
**completely solved** by [`gopher64`](gopher64.md) and
[`dosbox-pure-uwp`](../dynarec-jit.md):

- Retail Xbox supports `codeGeneration` + **Dual-View RW/RX section mapping**
  (`CreateFileMappingFromApp` + two `MapViewOfFileFromApp` views +
  `FlushInstructionCache`), eliminating `VirtualProtectFromApp` flips entirely
  and bypassing retail Xbox's `RX -> RW` failure.
- MAME's DRC backends (`osd_alloc_executable` / `osdlib_uwp.cpp`) can adopt the
  exact Dual-View pattern proven in [dynarec-jit.md](../dynarec-jit.md) instead
  of fighting per-page protection toggles or falling back to slow interpreters.

---

## Restore Roadmap (`F:\workspace\docs\mame-uwp-restore-plan.md`)

```mermaid
flowchart LR
    M0["M0: Reproduce MAME 0.237
    GENie + uwp_nozw.ps1 -> .appx
    (1876 -> 8 errors so far)"] --> M1["M1: Unshallow & create uwp-0.289
    Restore ~14 deleted UWP OSD files"]
    M1 --> M2["M2: Port API drift
    0.238 -> 0.289 (SUBTARGET=arcade)"]
    M2 --> M3["M3: Xbox Series X|S validation
    DRC Dual-View, XAudio2, *FromApp FS"]
    M3 --> M4["M4: CI & release hygiene
    windows-2025, audit-imports, MSIX ZIP"]

    M0 -.->|"Plan B if GENie/OSD
    proves unrecoverable"| PB["Plan B: MAME libretro core
    inside RetroArch/custom UWP shell"]

    style M0 fill:#9e6a03,color:#fff
    style M3 fill:#1f6feb,color:#fff
    style M4 fill:#238636,color:#fff
```

---

## Current M0 Bring-Up Progress (`H:\Workspace\mame-uwp/docs/uwp/STATUS.md`)

### What already works
- Generated project files via:
  `genie --vs=winstore82 --osd=uwp --NO_USE_MIDI=1 --NO_OPENGL=1`
- Created `scripts/build/uwp_nozw.ps1` post-generation transform: strips `/ZW`
  from core targets, retargets `v142 -> v143` (next: `v145`) and SDK
  `10.0.14393 -> 10.0.28000`, swaps `winrtfile.cpp -> winfile.cpp`.
- Fixed 3 core files (`infoxml.cpp:432` move-assign for `std::future`,
  `ui/submenu.cpp:14,114` `&& !defined(OSD_UWP)` guards, `uwpcompat.h:12`
  `#define OSD_UWP 1`).
- **Compile errors dropped from `1,876` down to `8` (4 unique errors)** on the
  `mamearcade` build (`134` generated `.vcxproj` files). No `.exe`/`.appx`
  linked yet.

### The 3 remaining compile blockers to finish M0

1. **`ocore_uwp` (4 errors):**
   - `winfile.cpp:13`: `C1083` missing `winutil.h` include path.
   - `osdcore.cpp:197`: `CommandLineToArgvW` unavailable in UWP API partition.
   - `osdlib_uwp.cpp:183,204`: `VirtualAllocFromApp` / `VirtualProtectFromApp`
     migration (replace with Dual-View RW/RX or `VirtualAllocFromApp` +
     `windowsapp.lib`).
2. **`osd_uwp` (structural `/ZW` clash + `0.237` drift):**
   - C++/CX `/ZW` keyword `delegate` collides with MAME's `util::delegate`
     (`src/emu/sound.h:581,613,707,768`). **Proven fix from `Ymir` & `gopher64`:**
     isolate `/ZW` strictly to the thin WinRT entry-point TU(s) (`CompileAsWinRT=true`
     only there, `false` everywhere else) rather than compiling shared headers
     with `/ZW`.
   - `src/osd/windows/winmain.cpp:96,116,119,416,465`: `winuniversal_output_error`
     still uses old `va_list` signature instead of `format_argument_pack`, and
     `OPTION_HOMEPATH` is undeclared.
3. **`frontend` (22 errors):**
   - C++/CX types from `winmain.h` included by translation units compiled with
     `/ZW` off — solved by decoupling the WinRT shell header from `frontend`.

### Housekeeping notes before resuming
- Update stale `$ProjectsRoot` (`F:\` → `H:\Workspace\mame-uwp`) in
  `scripts/build/uwp_nozw.ps1`, stop leaking `/wd4701 /wd4703` into linker flags
  (`LNK4044`), and keep `mamearcade` (134 projects) as the sole active generated
  tree.
- Once M0 links and boots on Xbox, add the standard lab stack: native XAudio2 +
  DRC, Dual-View RW/RX DRC allocator, `*FromAppW` ROM tree traversal,
  `<StackReserveSize>8388608</StackReserveSize>`, and a `:8765` HTTP probe.
