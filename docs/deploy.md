# Signing, Packaging, and Deploying to Xbox Dev Mode

Visual Studio's remote debugger disconnects frequently and masks tile-launch
bugs (1 GB App Mode cap, unhandled `OutputDebugString` exceptions), so
**Device Portal REST (`:11443`) + built-in HTTP diagnostic probes (`:8765`)** is
the proven primary development and release loop across `Ymir`, `gopher64`,
`dosbox-pure-uwp`, `scummvm-uwp`, and `x-files-uwp`.

---

## 1. Signing & Certificates

- **Generate and gitignore the `.pfx`** (never commit private keys). Both
  `x-files-uwp`, `Ymir`, and `gopher64` generate a self-signed cert (or accept
  `PUBLISHER` / `CERTIFICATE` overrides) and `.gitignore` `*.pfx`, `*.cer`, and
  `certs/`.
- The certificate subject **must match `Identity Publisher` in
  `Package.appxmanifest` verbatim**, or signing/install fails.
- **Exact RDN order trap (critical for identity spoofing, e.g. Edge mouse
  allowlist):** OpenSSL drops `S=` and MSIX reverses RDNs — pass
  `/C=US/ST=Washington/L=Redmond/O=Microsoft Corporation/CN=Microsoft Corporation`
  and verify the unpacked `AppxManifest.xml` matches, else install fails with
  `0x8007000B` (`dosbox-pure-uwp/docs/mouse-xsupport/04-xbox-identity-and-mouse.md`).
- **PC sideloading trust:** Import the `.cer` elevated into both
  `LocalMachine\Root` and `LocalMachine\TrustedPeople`, else `0x800B0109`.
- **Xbox trust:** Install the `.cer` via Device Portal → Certificates (or
  `xb-homebrew-vault`) if an installed package does not appear on Dev Home.

---

## 2. Build Numbering & WFP Firewall Refresh Trap

Track the 4th MSIX version component in a dedicated `build_number.txt` (as in
`Ymir/apps/ymir-sdl3/uwp/build_number.txt` and `gopher64/uwp/build_number.txt`):

- **Auto-increment on every build** (reverted on failure; `-NoBump` for quick
  A/B runs), pruning old packages to keep only the last two.
- **Why this matters on Xbox (`Ymir` D29):** When adding network capabilities
  (`privateNetworkClientServer` / `internetClientServer`) to an existing package
  identity, Xbox may **not refresh AppContainer WFP firewall rules** unless the
  package version number increments!
- **Identity rename warning:** Changing `Identity Name` resets the Dev Home
  `App type: Game` toggle back to `App` (1 GB cap) and isolates `LocalState`
  (`scummvm-uwp/docs/XBOX-TILE-LAUNCH-KILL.md`).

---

## 3. Standard Release Packaging & CI (`windows-2025`)

Both `Ymir/.github/workflows/uwp.yml` and `gopher64/.github/workflows/uwp.yml`
converged on the same unattended release pipeline:

1. **Tag convention:** `uwp-vX.Y.Z.R` (avoids colliding with upstream `v*`
   workflows; validates `X.Y.Z` matches `CMakeLists.txt` / `Cargo.toml`).
2. **Pre-package gate:** Run `audit-imports.ps1` (`dumpbin /imports`) to reject
   forbidden desktop DLLs or Debug CRTs.
3. **Self-contained release ZIP (published as a GitHub Draft Release):**
   - `<app>_<version>_x64.msix` (signed)
   - `<app>.cer`
   - `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` (required on PC; Xbox
     Dev Mode usually does not need VCLibs uploaded separately,
     `docs/xbox-uwp-ecosystem.md:14`)
   - `Install.ps1` & `INSTALL.md`
   - `LICENSE` / third-party notices
   - Separate `_symbols.zip` containing PDBs (including `vulkan_dzn.pdb` if
     shipping Mesa Dozen).

---

## 4. Device Portal REST Protocol (`https://<xbox-ip>:11443`)

| Detail | Verified Behavior |
| --- | --- |
| Port & TLS | `https://<xbox-ip>:11443` (**not** 10343); self-signed TLS (skip cert verify deliberately). |
| CSRF | First `GET /api/os/info` returns the `CSRF-Token` cookie; replay as `X-CSRF-Token` header on all `POST`/`DELETE` calls. |
| List packages | `GET /api/app/packagemanager/packages` — array field is `InstalledPackages`, **not** `Packages`. |
| Install / Uninstall | `POST /api/app/packagemanager/package?package=<file>` (multipart) / `DELETE .../package?package=<fullName>`. |
| Poll install state | `GET /api/app/packagemanager/state`. |
| Launch app | `POST /api/taskmanager/app`. |
| Common error codes | `0x80073D02` / `0x80073CF3` (dependency in use or duplicate PFN); `0x8007000B` (publisher/cert RDN mismatch); `0x800B0109` (untrusted cert on PC). |

---

## 5. Recommended Iteration & Observability Loop

1. **Build locally (VS 2026 `v145`) or via GitHub Actions (`windows-2025`).**
2. **Deploy** via `scripts/deploy-xbox.ps1` (`.env` with `XBOX_IP` / `XBOX_USER`
   / `XBOX_PASS`) or [**`xb-homebrew-vault`**](https://github.com/marcelofrau/xb-homebrew-vault)
   (GUI for install/uninstall, App/Game mode, SSH/SFTP, loopback exemption).
3. **Always verify cold launch from the Xbox Dev Home tile** (`debugger: absent`)
   after any startup, memory, or threading change.
4. **Observe over LAN via the built-in Winsock2 HTTP/JSON probe** (port `8765`
   in `Ymir` and `gopher64`; `9090–9099` in `dosbox-pure-uwp 1.1.0`), or use
   `uwp-xray-depot` (`9000–9009`, TCP + Lua 5.4 REPL) / the planned
   [Xbox Probe Harness](probe-harness.md) for interactive dynamic experiments.
5. **Loopback exemption** (`CheckNetIsolation` via `loopback-exempt.ps1` or
   `xb-homebrew-vault`) is only required for localhost-to-localhost connections on
   the same machine.
