# Target dossier — gopher64

**Status: deferred.** Research only. Blocked behind [the Rust spike](../spikes/rust.md).

Nintendo 64 emulator written in Rust. Local clone at
`D:\workspace\_non_work_\gopher64`, upstream `gopher64/gopher64`.

## Current state

- Rust, `Cargo.toml` edition 2024, pinned by `rust-toolchain.toml`, with a `build.rs`.
- `crate-type = ["cdylib", "rlib"]`.
- SDL3 for windowing, input, and audio.
- `parallel-rdp` for graphics — **Vulkan**.
- slint for the GUI.
- **No UWP support, and none documented.** The only non-desktop conditional
  compilation is `cfg(target_os = "android")` at `Cargo.toml:43,51`.

## Why it is interesting

1. **It is the Rust test case.** Everything in [rust-uwp.md](../rust-uwp.md) exists
   because of this target. Porting it would prove the Rust-on-UWP architecture
   end to end.
2. **`crate-type` already includes `cdylib`.** The crate is structured to be
   consumed as a library rather than only as a binary, which is the shape the
   C++/WinRT-shell architecture needs. Switching to or adding `staticlib` should be
   mechanical.
3. **SDL3 again**, so `uwp-dep` and `SDL3-uwp` apply — though from Rust rather than
   C++, which means an FFI layer instead of direct linkage.

## Why it is the hardest of the three, despite being the most wanted

Three independent blockers, any one of which is sufficient to stop the port.

1. **Tier 3 `std`.** `x86_64-uwp-windows-msvc` has no precompiled `std`; it must be
   built with `-Z build-std` on nightly. Whether that still compiles is unknown, and
   it is the first thing the Rust spike measures.
2. **Vulkan.** `parallel-rdp` is a Vulkan renderer. `mesa-uwp` provides gallium
   **d3d12** and no llvmpipe; its Vulkan story is the experimental dozen layer. Both
   Dolphin and PPSSPP compiled Vulkan out of their UWP builds rather than fight it —
   see [stack-inventory.md](../stack-inventory.md). Replacing `parallel-rdp` means
   giving up gopher64's defining feature, and keeping it means betting on dozen.
3. **The dependency tree.** Every transitive crate must compile for a Tier 3 UWP
   target and avoid APIs the AppContainer forbids. slint in particular is a whole
   GUI toolkit and would have to be cut entirely — the UWP frontend has to be the
   C++/WinRT shell, not slint.

There is also a **JIT question**: N64 emulation at playable speed generally implies
dynamic recompilation, which runs into W^X. See
[devmode-limitations.md](../devmode-limitations.md). Whether gopher64 interprets or
recompiles has not been checked and should be, since it changes the difficulty
substantially.

## Realistic shape, if attempted

Not a port of gopher64 so much as a re-hosting of its core:

```
C++/WinRT shell          activation, CoreWindow, D3D12 swapchain, gamepad
      │  C ABI
      ▼
gopher64 core as staticlib   CPU, RCP, memory, no slint, no SDL3 main loop
      │
      ▼
graphics: replaced or routed through the shell's D3D12
```

That is upstream surgery, not a wrapper. The "wrap, don't fork" principle from
[port-recipe.md](../port-recipe.md) does not apply cleanly here because the parts
that need removing (slint, the SDL3 main loop, Vulkan) are load-bearing.

## Order of investigation

Cheapest disqualifying question first.

1. Run the Rust spike. If Tier 3 `std` does not build and a `no_std` core is
   required, gopher64 is effectively out — an emulator of this size will not be
   `no_std` without enormous work.
2. Determine whether gopher64 has a non-`parallel-rdp` software or simpler renderer
   path. If not, the graphics problem is unsolved and there is no plan.
3. Determine interpreter versus dynarec, and cross-reference the W^X measurement
   from [the SDL3 spike](../spikes/sdl3.md).
4. Only then estimate.

## Honest assessment

The most attractive target and the least likely to succeed soon. It should stay on
the list as the thing the Rust work is aimed at, but any Rust-on-UWP proof should be
demonstrated on the hello-world spike first. A smaller Rust emulator — Game Boy, NES,
CHIP-8 — would be a far better second step than jumping to N64.
