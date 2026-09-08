# Goals

## Context

The maintainer has a Xbox Series X in Developer Mode and a corporate Windows 11
workstation with no SDK and no C++ toolchain installed. A personal desktop has a
working SDK setup, but the corporate machine is where day-to-day work happens.

Two shipping projects already exist and work — `x-files-uwp` (a gamepad-first
file manager, C#/XAML UWP) and `xb-homebrew-vault` (an Avalonia/.NET 10 client
that manages the console over Device Portal). Both are in stabilization. Neither
is a goal here.

The real ambition is to move into C/C++ and Rust ports for Xbox Dev Mode UWP.
That ambition is currently blocked on two unknowns: whether this machine can be
made to build UWP at all under corporate licensing constraints, and whether Rust
can target UWP in a way that survives contact with the platform.

## Objectives

1. **Prove the environment.** Reach a state where a UWP appx can be compiled and
   packaged on this machine, or establish definitively that it cannot and record
   the fallback.
2. **Map the platform.** Produce a sourced, non-speculative reference for what
   Xbox Dev Mode UWP forbids — memory, dynamic code generation, filesystem,
   process lifecycle — so port feasibility can be judged from evidence rather
   than folklore.
3. **Map the ecosystem.** Document the SternXD/worleydl toolchain (`uwp-dep`,
   `SDL3-uwp`, `mesa-uwp`, `meson-uwp`) precisely enough to know what is already
   solved and reusable.
4. **Two spikes.** A C++/SDL3 hello world running on the console, and a Rust
   hello world running on the console. These are the acceptance tests for
   objectives 1 and 3.

## Non-goals

- Modifying, maintaining, or extending `x-files-uwp` or `xb-homebrew-vault`.
- Starting any of the three candidate ports. Research only.
- Shipping anything to a store. Dev Mode sideload is the only distribution path
  considered.
- ARM64 targets. Xbox Series consoles are x64; ARM64 is not relevant.

## Definition of done

The environment objective is done when all four hold:

- `cl.exe` compiles a UWP-targeted translation unit on this machine.
- `makeappx.exe` and `signtool.exe` produce a signed `.msix`/`.appxbundle`.
- That package installs on the Series X over Device Portal and launches.
- The licensing basis is recorded in writing. **Done** — see
  [environment.md](environment.md): Community on the open-source carve-out, valid
  for as long as the projects stay OSI-licensed.

The spikes are done when an SDL3 window and a Rust-authored process each render
or log from the console, with the exact reproduction steps committed here.

## Sequencing

Environment provisioning comes first, then the SDL3 spike (conventional, lowest
risk, validates the whole chain), then the Rust spike (highest risk, and only
meaningful once the C++ chain is known good — because the Rust path depends on
the same MSVC linker and the same appx packaging).

Port dossiers are written opportunistically as research surfaces, and no port
work begins until the spikes pass.
