# Spike 2 — Rust hello world on Xbox

The high-risk experiment. Runs only after [the SDL3 spike](sdl3.md) passes, so that
any failure is attributable to Rust rather than to the environment.

Background and architecture rationale in [rust-uwp.md](../rust-uwp.md). This document
is the execution plan.

## Phase A — does Tier 3 `std` still build?

The cheapest possible test of the single most likely blocker. Nothing about Xbox is
involved; this is a laptop-only experiment.

```bash
rustup toolchain install nightly-x86_64-pc-windows-msvc
rustup component add rust-src --toolchain nightly-x86_64-pc-windows-msvc

cargo new --lib rust-uwp-probe && cd rust-uwp-probe
cargo +nightly build -Z build-std=std,panic_abort \
  --target x86_64-uwp-windows-msvc --release
```

Requires MSVC to be installed, since `-msvc` targets need `link.exe`.

Three possible outcomes, each with a different next step:

| Outcome | Next step |
| --- | --- |
| `std` builds | Proceed to Phase B. Best case. |
| `std` fails to compile | Fall back to `#![no_std]` + `core`, exposing a pure C ABI. Phase B is otherwise unchanged. |
| Builds but link errors on CRT | Expected and fixable — add the CRT swap via `-C link-arg=`. See Phase B. |

Record the exact outcome and any error text here. Negative results are the point of
a spike.

## Phase B — Rust static library behind a C++/WinRT shell

The architecture from [rust-uwp.md](../rust-uwp.md), reduced to the smallest thing that
proves it:

```
spikes/rust-hello/
  shell/                        C++/WinRT UWP app, compiled /ZW
    App.cpp                     implements<App, IFrameworkViewSource, IFrameworkView>
    Package.appxmanifest         EntryPoint="RustHello.App"
    shell.vcxproj
  core/                         Rust
    Cargo.toml                  crate-type = ["staticlib"]
    src/lib.rs                  extern "C" fns
  scripts/
```

Rust side, deliberately minimal:

```rust
#[no_mangle]
pub extern "C" fn rust_core_init() -> i32 { 0 }

#[no_mangle]
pub extern "C" fn rust_core_tick(frame: u64) -> u32 {
    // return a colour that changes over time, so the screen proves Rust ran
    0xFF000000 | ((frame as u32 * 3) & 0x00FFFFFF)
}

#[no_mangle]
pub extern "C" fn rust_core_shutdown() {}
```

The C++ shell links `core.lib`, calls `rust_core_tick` each frame, and clears the
screen to the returned colour. If the colour animates on the television, Rust code
is executing inside an AppContainer on an Xbox — which is the whole question.

### Link arguments likely needed

Rust's default MSVC link line does not match UWP's. Expect to add, in
`.cargo/config.toml` or via `RUSTFLAGS`:

```toml
[target.x86_64-uwp-windows-msvc]
rustflags = [
  "-C", "link-arg=/nodefaultlib:msvcrt",
  "-C", "link-arg=/APPCONTAINER",
]
```

For a `staticlib` the final link is owned by the C++ project, which is a real
advantage — the MSBuild project already gets the CRT swap right, so most of this
class of problem is avoided. Prefer `staticlib` over `cdylib` for exactly this
reason.

If a custom target JSON becomes necessary, dump the built-in spec as a starting
point:

```bash
rustc +nightly -Z unstable-options --print target-spec-json \
  --target x86_64-uwp-windows-msvc
```

## Phase C — prove `std` behaviour, if `std` built

Only if Phase A succeeded with `std`. Establish which parts are actually usable
inside an AppContainer, since the desktop `std` assumes APIs UWP forbids:

- `std::fs` against `LocalFolder` — expected to work.
- `std::fs` against an arbitrary path such as `E:\` — expected to depend on
  `broadFileSystemAccess`; see [filesystem.md](../filesystem.md).
- `std::thread` — expected to work.
- `std::time::Instant` — verify, since several ports had to shim `clock_gettime`.
- `std::process` — expected to fail, and that is fine.
- `std::net` on localhost — expected to fail without the loopback exemption.

Record the results. This table becomes the reference for judging any Rust port.

## Success criteria

- [ ] Phase A outcome recorded, whichever way it went.
- [ ] Rust compiles to a `staticlib` for `x86_64-uwp-windows-msvc`.
- [ ] The C++/WinRT shell links it without CRT conflicts.
- [ ] The package installs and launches on the Series X.
- [ ] The screen colour animates, driven by `rust_core_tick`.
- [ ] `std` capability table filled in, or the `no_std` fallback documented as
      necessary.

## What this unblocks

A positive result makes gopher64 a genuine candidate rather than an aspiration — it
already builds as a `cdylib`, so the shape matches. See
[targets/gopher64.md](../targets/gopher64.md).

A negative result is still valuable: it tells us Rust ports need `no_std` cores,
which rules out most existing Rust emulators without significant upstream surgery,
and that is worth knowing before committing months to one.
