# Target dossier — MAME

**Status: deferred, and unexamined.** Research only.

MAME is **not cloned** in `D:\workspace\_non_work_`, so nothing here comes from
reading its source. This document records what is known from the platform side and
what would have to be checked. Treat every claim about MAME's internals as
unverified.

## Why it is on the list

Breadth. One port yields thousands of systems, which is a payoff no single-system
emulator matches. It is also long-lived, portable by design, and has been built for
many unusual platforms — so the codebase is unlikely to be hostile to a new one in
principle.

## Why it is the hardest of the three

Ordered by how likely each is to be fatal.

1. **Dynamic recompilers.** MAME's DRC backends generate and execute code at
   runtime. UWP enforces W^X: `PAGE_EXECUTE_READWRITE` is rejected, and code pages
   must be allocated with `VirtualAllocFromApp` then flipped with
   `VirtualProtectFromApp`. Worse, whether `VirtualProtectFromApp` actually works on
   Series X hardware is **untested in the entire reference set** — see
   [devmode-limitations.md](../devmode-limitations.md). The SDL3 spike is designed to
   answer exactly this, and the answer decides whether MAME is possible at all.
   Falling back to interpreters is technically available and destroys performance.
2. **Its own build system.** MAME uses a makefile plus GENie-generated projects, not
   plain CMake or MSBuild. Every other port in the reference set leaned on CMake's
   `WindowsStore` support or on hand-written `.vcxproj` files. Neither shortcut is
   available, so the build integration alone is significant work — this is a
   different kind of problem from Ymir's or gopher64's.
3. **Size.** MAME is one of the largest emulator codebases in existence. The long
   tail of CRT and POSIX shims that took real effort in small ports scales with the
   number of translation units touching the platform.
4. **Memory.** Many MAME drivers are modest, but the console budget is limited and
   unmeasured. `expandedResources` may be mandatory rather than optional here.
5. **Filesystem.** MAME wants a large, deep, writable ROM and asset tree. That is the
   least comfortable shape for UWP's storage model — see
   [filesystem.md](../filesystem.md). The `FindFirstFileExFromAppW` approach from
   `x-files-uwp` is the right technique, but MAME's own file layer would have to be
   redirected onto it.

## What to check first, when the time comes

Cheap reads, all disqualifying if the answers are bad.

1. Which DRC backends exist, and whether there is a supported build configuration
   that disables DRC entirely across all of them.
2. Whether MAME's OSD layer has an existing SDL target that could host a WinRT
   variant, since `SDL3-uwp` would then carry most of the platform work.
3. Whether GENie can emit `AppContainerApplication=true` projects, or whether the
   build has to be driven some other way.
4. How MAME's file abstraction is layered, and whether a single backend swap can
   route it through the `...FromApp` API family.

## Realistic assessment

The right sequencing is: prove the environment, prove Rust, port something small,
port Ymir, and only then consider MAME. Attempting it before
`VirtualProtectFromApp` is confirmed working on real hardware would be spending
months on a question answerable in an afternoon.

If a MAME-shaped result is wanted sooner, a single-driver or subset build is worth
investigating — but that too depends on the DRC answer.
