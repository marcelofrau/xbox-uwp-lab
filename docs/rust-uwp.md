# Rust on Xbox UWP — feasibility

The hardest item on the roadmap. This document separates what is verified, what is
inferred, and what must be proven by experiment.

## Verified on this machine

Checked 2026-09-08 against rustc 1.98.1 / rustup 1.29.1.

`rustc` **knows** the UWP targets. `rustc --print target-list` includes:

```
aarch64-uwp-windows-msvc
i686-uwp-windows-gnu
i686-uwp-windows-msvc
thumbv7a-uwp-windows-msvc
x86_64-uwp-windows-gnu
x86_64-uwp-windows-msvc
```

But `rustup target list | grep uwp` returns **nothing**. That gap is the whole
story: the target exists in the compiler, and no precompiled `std` is distributed
for it. These are **Tier 3** targets — built and shipped by nobody, guaranteed by
nobody.

Also verified: no `nightly` toolchain is installed, and the default toolchain is
`stable-x86_64-pc-windows-gnu`, which is the wrong ABI entirely.

## What that implies

1. **`rustup target add x86_64-uwp-windows-msvc` will not work.** There is nothing
   to download.
2. **`std` must be compiled from source**, via `cargo build -Z build-std=std,panic_abort`.
   That flag is nightly-only, so a `nightly` toolchain plus the `rust-src`
   component is mandatory.
3. **The MSVC toolchain is mandatory.** The `-msvc` targets need `link.exe` and the
   MSVC CRT. The `x86_64-uwp-windows-gnu` variant exists but is even less trodden,
   and would not link against `vccorlib` — which UWP requires. This routes Rust
   through the same blocking dependency as C++: see
   [environment.md](environment.md).

## The architectural constraint that decides the design

From `SDL3-uwp\docs\README-winrt.md`, listing what does not work on WinRT/UWP:

> "compilation with anything other than Visual C++"

and, on the entry point:

> "SDL_main. WinRT uses a different signature for each app's main() function and
> requires it to be implemented in C++, so SDL_main.h must be #include'd in a C++
> source file, that also must be compiled with /ZW."

Corroborated by every port in the reference set. The UWP entry point is a C++ class:

```cpp
struct App : implements<App, IFrameworkViewSource, IFrameworkView>
```

with `EntryPoint="<Namespace>.App"` in the manifest and **no `main` or `WinMain`**
(`dolphin\Source\DolphinWinRT\main.cpp`, and the shared-pattern summary in
[port-recipe.md](port-recipe.md)).

**Therefore Rust cannot be the application entry point.** Rust cannot emit a WinRT
`IFrameworkView` implementation with `/ZW` semantics and the required `.winmd`
metadata. This is not a tooling gap that better crates would close; it is what the
platform demands of the activation path.

## The viable architecture

The same "wrap, don't fork" shape the C++ ports use, with Rust in the core slot:

```mermaid
flowchart TD
    M["Package.appxmanifest
    EntryPoint=Shell.App"] --> S
    S["C++/WinRT shell — compiled /ZW
    implements IFrameworkViewSource / IFrameworkView
    owns activation, CoreWindow, swapchain, gamepad, file pickers
    reaches 'activated' fast to satisfy the startup watchdog"] --> R
    R["Rust core — staticlib or cdylib
    target x86_64-uwp-windows-msvc
    exposes a C ABI: init / tick / shutdown / input / framebuffer"] --> U
    U["uwp-dep — SDL3.dll, libuwp.dll
    packaged inside the appx"]

    style S fill:#1f6feb,color:#fff
    style R fill:#da3633,color:#fff
```

Rust cannot occupy the `M`→`S` slot — the platform requires the activation path to
be a WinRT class with `/ZW` semantics, which Rust cannot emit. It occupies `R`,
called from the C++ shell through a C ABI boundary.

Two linkage choices:

- **`staticlib`** — Rust compiles to a `.lib` and the C++ shell links it. Fewer
  moving parts, no `LoadPackagedLibrary` concerns, single binary. **Preferred.**
- **`cdylib`** — Rust produces a DLL packaged inside the appx and loaded via
  `LoadPackagedLibrary`. Necessary only if hot-reload or plugin separation matters.
  Remember that plain `LoadLibrary` is forbidden; see the dynamic-loading section of
  [devmode-limitations.md](devmode-limitations.md).

Relevant to the deferred gopher64 dossier: it already declares
`crate-type = ["cdylib", "rlib"]`, so it is structurally closer to this shape than
a typical binary crate would be. See [targets/gopher64.md](targets/gopher64.md).

## The spike, and why it comes second

Sequenced after the SDL3 spike deliberately. The Rust path depends on the same MSVC
linker and the same appx packaging chain, so proving that chain with conventional
C++ first means a Rust failure can be attributed to Rust rather than to the
environment.

Detailed plan in [spikes/rust.md](spikes/rust.md).

## Expected difficulties, in rough order of likelihood

1. **`build-std` breakage.** Tier 3 targets are unmaintained by definition. `std`
   for `*-uwp-windows-msvc` may simply fail to compile on a current nightly. This
   is the single most likely blocker.
2. **Crates using forbidden APIs.** Anything reaching for `LoadLibrary`,
   DirectInput, GDI, console APIs, or `CreateFileW` will fail at link or runtime.
   Transitive dependencies make this hard to audit up front — `windows-sys` in
   particular gates on `WINAPI_FAMILY` in ways that may not match.
3. **CRT mismatch.** UWP requires linking `vccorlib.lib` + `msvcrt.lib` with
   `/nodefaultlib:` on the desktop equivalents, and dropping `kernel32`/`user32`/
   `gdi32` (see the CRT swap in [stack-inventory.md](stack-inventory.md)). Rust's
   default MSVC link arguments do not do this, so `-C link-arg=` overrides or a
   custom target JSON will be needed.
4. **Panic and unwinding.** `panic_abort` is the safer starting point; unwinding
   across the Rust/C++ boundary in an AppContainer is unproven here.
5. **Threading and TLS.** Several ports had to remove `SetWindowsHookEx` and
   Toolhelp32 usage. Rust's std threading should be fine, but has not been
   demonstrated on this target.

## Fallback if `build-std` cannot produce `std`

Two options, in order of preference:

1. **`#![no_std]` core with C ABI.** A pure computation core — an emulator's CPU and
   memory subsystem qualifies — can avoid `std` entirely, with the C++ shell
   providing filesystem, timing, and presentation. More work, but sidesteps the
   Tier 3 `std` problem completely.
2. **Target the desktop `x86_64-pc-windows-msvc` and link into the UWP shell.** This
   is ABI-compatible at the object-code level, and appears attractive because it
   uses a Tier 1 target. It is also **unproven and risky**: the desktop `std` links
   against APIs the AppContainer forbids, so anything in the Rust code touching
   files, processes, or the console would fail. Only viable for a genuinely
   self-contained computation core, and needs verification that the linker accepts
   the mixed CRT. Treat as an experiment, not a plan.

## Decision tree for the spike

```mermaid
flowchart TD
    A["cargo build -Z build-std=std,panic_abort
    --target x86_64-uwp-windows-msvc"] -->|succeeds| B["link against vccorlib
    via -C link-arg=, drop desktop kernel32/user32/gdi32"]
    A -->|fails| F1["Fallback 1: #![no_std] core, C ABI
    sidesteps Tier 3 std entirely — preferred fallback"]
    B -->|links| C["Rust core called from C++/WinRT shell
    over C ABI — see architecture above"]
    B -->|link errors on CRT| B
    F1 --> C
    F1 -.->|only if no_std is not viable| F2["Fallback 2: target desktop
    x86_64-pc-windows-msvc, link into UWP shell
    unproven — AppContainer forbids desktop std's file/process APIs"]

    style A fill:#1f6feb,color:#fff
    style C fill:#238636,color:#fff
    style F2 fill:#da3633,color:#fff
```

## Honest assessment

The architecture is sound and mirrors what already works in C++. The uncertainty is
concentrated entirely in one place: whether Tier 3 `std` still builds. That is
cheap to test — a few hours once MSVC is available — and it is the correct first
experiment, because a negative result reshapes the whole approach toward the
`no_std` fallback.

Nothing found in the reference set does this. gopher64 has no UWP path and
documents none; its only non-desktop conditional compilation is Android. There is
no prior art to copy here, which is why this is framed as a spike rather than a
port.
