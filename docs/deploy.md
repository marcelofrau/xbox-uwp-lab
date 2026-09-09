# Signing and deploying to the console

Visual Studio's remote debugger is documented as unreliable for Xbox UWP
(`dosbox-pure-uwp\README.md:373`), so the appx-over-Device-Portal path is the
primary one. Fortunately this is well trodden and scripted in several reference
projects.

## Signing

Every project in the reference set uses a self-signed certificate. Two practices,
one better than the other:

- **Committed `.pfx`** — `XBSX2\pcsx2-uwp\pcsx2-uwp_TemporaryKey.pfx`. Convenient,
  poor hygiene.
- **Generated and gitignored** — `x-files-uwp\scripts\package.ps1` creates
  `certs\xfiles.pfx` with password `dev` and `.gitignore`s `*.pfx`, `*.cer`, and
  `certs/`. `scummvm-uwp` does the same with `certs\dosbox-uwp.pfx`
  (`docs\DISCOVERIES.md:194-197`). **Adopt this.**

The certificate's subject must match the manifest `Publisher` exactly, or signing
fails. Note that `x-files-uwp` ships `Publisher="CN=ChangeMe"` — a placeholder that
must agree with whatever the generated cert uses.

### PC-side trust

Only needed if installing on a Windows PC as well as the console. From
`Mega-Man-X8-16-bit-uwp-edition\docs\Licoes_do_Port_Godot3_para_UWP_Xbox.md:74`:

> `O erro 0x800B0109 no PC indica que o certificado autoassinado não foi confiado… foi necessário importá-lo, com elevação, em LocalMachine\Root e LocalMachine\TrustedPeople.`
>
> ("Error 0x800B0109 on PC means the self-signed certificate wasn't trusted…
> it had to be imported, elevated, into LocalMachine\Root and
> LocalMachine\TrustedPeople.")

### Console-side trust

Install the `.cer` through Device Portal → Certificates. `x-files-uwp\docs\DEPLOY-XBOX.md`
notes this is what to do when a package installs but the app does not appear.

## Device Portal protocol

The most precisely documented account is `scummvm-uwp\docs\DISCOVERIES.md:198-214`.
Details that cost someone time:

- Endpoint is `https://<xbox-ip>:11443` — **not** 10343. Confirmed by
  `xb-homebrew-vault\XBVault\Models\XboxConnection.cs:9`, which defaults to 11443.
- A CSRF token must be obtained from a first `GET /api/os/info` and replayed on
  subsequent requests.
- Install is `POST /api/app/packagemanager/package?package=<file>`, multipart.
- Launch is `POST /api/taskmanager/app`.
- The package-list response field is `InstalledPackages`, **not** `Packages`.
- Self-signed TLS means certificate validation must be bypassed deliberately.

Additional endpoints, from `xb-homebrew-vault\XBVault\Services\XboxPackageService.cs`:

| Endpoint | Purpose |
| --- | --- |
| `GET /api/app/packagemanager/packages` | list installed (`:43-45`) |
| `POST|DELETE /api/app/packagemanager/package?package=…` | install / uninstall (`:92`, `:478`) |
| `GET /api/app/packagemanager/state` | poll install progress (`:586-626`) |
| WebSocket, `https://`→`wss://` | performance telemetry (`XboxAuthService.cs:295`) |

Error codes worth pre-handling, from the same file: `0x80073D02` and `0x80073CF3`
indicate a dependency is in use. The service tracks a "dependency settle" state and
gives up on never-resolving `0x80073D02` cases. It also takes care never to kill the
Dev Mode shell, IdleScreen, dashboard, or a running game (`:313, 645, 669, 721`).

Accepted package extensions: `.appx`, `.msix`, `.zip`, `.msixbundle`, `.appxbundle`.
Bundles have no root `AppxManifest.xml`, so identity comes from
`AppxMetadata/AppxBundleManifest.xml` — see
`xb-homebrew-vault\XBVault\Services\XboxResponseParser.cs:35-38`.

## Existing tooling to reuse rather than rewrite

- `dosbox-pure-uwp\scripts\deploy-xbox.ps1` — reads `XBOX_IP` / `XBOX_USER` /
  `XBOX_PASS` from `.env` and does the whole upload-and-launch. The most directly
  copyable script.
- `x-files-uwp\scripts\package.ps1` — cert generation plus MSIX location under
  `AppPackages/<name>_<version>_x64_<Config>_Test`.
- `x-files-uwp\.github\workflows\ci.yml` — a working end-to-end CI that restores,
  builds native code, runs MSBuild, packages, and publishes on tags. The reference
  for the CI-first fallback described in [environment.md](environment.md).
- **`xb-homebrew-vault` itself** — a GUI that already does install, uninstall,
  process management, SSH/SFTP browsing, and loopback exemption. For manual
  iteration this is likely faster than any script, and it is already the
  maintainer's own tool.

## Loopback exemption

AppContainer blocks localhost. Needed if the app talks to a local sidecar — which
the log sidecar in [devmode-limitations.md](devmode-limitations.md) does.

Helpers: `dosbox-pure-uwp\scripts\loopback-exempt.ps1`,
`x-files-uwp\tools\liberate-loopback.ps1` / `.sh`, and the GUI equivalent in
`xb-homebrew-vault` (`LoopbackExemptViewModel`).

## Suggested loop for this project

1. Build and package locally, or in CI if licensing blocks local MSVC.
2. Deploy with `xb-homebrew-vault` for manual runs, and a copied
   `deploy-xbox.ps1` for scripted runs.
3. Observe through a TCP log sidecar, not the debugger. `xb-homebrew-vault` already
   discovers agents on ports 9000-9009.
4. Add the loopback exemption once, per package family.
