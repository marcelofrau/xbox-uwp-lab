<#
.SYNOPSIS
    Builds xbox-probe (x64 UWP MSIX) with MSVC v145, auto-bumps build_number.txt,
    and verifies AppContainer import hygiene via dumpbin /imports.
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [ValidateSet('Default', 'Game', 'App', 'GameHevc', 'AppHevc')][string]$Profile = 'Default',
    [string]$IdentityName = 'XboxUwpLab.Probe',
    [string]$Publisher = 'CN=XboxUwpLab Dev',
    [string]$CertificateSubject = '',
    [string]$CertificateStem = 'xbox-probe',
    [switch]$HevcPlayback,
    [switch]$WithoutExpandedResources,
    [switch]$NoBump,
    [switch]$SkipPackage
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

switch ($Profile) {
    'Game' { $WithoutExpandedResources = $false; $HevcPlayback = $false }
    'App' { $WithoutExpandedResources = $true; $HevcPlayback = $false }
    'GameHevc' { $WithoutExpandedResources = $false; $HevcPlayback = $true }
    'AppHevc' { $WithoutExpandedResources = $true; $HevcPlayback = $true }
}

$labRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$projDir = Join-Path $labRoot 'harness\xbox-probe'
$projFile = Join-Path $projDir 'xbox-probe.vcxproj'
$assetsDir = Join-Path $projDir 'Assets'
$certsDir = Join-Path $labRoot 'certs'
if (-not $CertificateSubject) { $CertificateSubject = $Publisher }
$pfxPath = Join-Path $certsDir "$CertificateStem.pfx"
$cerPath = Join-Path $certsDir "$CertificateStem.cer"
$buildNumFile = Join-Path $projDir 'build_number.txt'
$outObjDir = Join-Path $labRoot "out\xbox-probe\obj\$Configuration"

# 1. Generate minimal exact-size UWP tile assets if missing (prevents APPX1619).
New-Item -ItemType Directory -Path $assetsDir -Force | Out-Null
$tileSpecs = @{
    'StoreLogo.png'          = @(50, 50)
    'LockScreenLogo.png'     = @(24, 24)
    'Square44x44Logo.png'    = @(44, 44)
    'Square71x71Logo.png'    = @(71, 71)
    'Square150x150Logo.png'  = @(150, 150)
    'Square310x310Logo.png'  = @(310, 310)
    'Wide310x150Logo.png'    = @(310, 150)
    'SplashScreen.png'       = @(620, 300)
}
$needAssets = @($tileSpecs.Keys | Where-Object { -not (Test-Path (Join-Path $assetsDir $_)) })
if ($needAssets.Count -gt 0) {
    Add-Type -AssemblyName System.Drawing
    foreach ($name in $needAssets) {
        $w, $h = $tileSpecs[$name]
        $bmp = New-Object System.Drawing.Bitmap($w, $h)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.Clear([System.Drawing.Color]::FromArgb(255, 9, 21, 32))
        $pen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(255, 61, 220, 132), [Math]::Max(2, [int]($h / 24)))
        $pad = [Math]::Max(3, [int]([Math]::Min($w, $h) / 6))
        $g.DrawRectangle($pen, $pad, $pad, $w - 2 * $pad, $h - 2 * $pad)
        $midY = [int]($h / 2)
        $g.DrawLine($pen, $pad, $midY, [int]($w * 0.35), $midY)
        $g.DrawLine($pen, [int]($w * 0.35), $midY, [int]($w * 0.45), [int]($h * 0.28))
        $g.DrawLine($pen, [int]($w * 0.45), [int]($h * 0.28), [int]($w * 0.55), [int]($h * 0.72))
        $g.DrawLine($pen, [int]($w * 0.55), [int]($h * 0.72), [int]($w * 0.65), $midY)
        $g.DrawLine($pen, [int]($w * 0.65), $midY, $w - $pad, $midY)
        $bmp.Save((Join-Path $assetsDir $name), [System.Drawing.Imaging.ImageFormat]::Png)
        $pen.Dispose(); $g.Dispose(); $bmp.Dispose()
    }
    Write-Host "Generated $($needAssets.Count) UWP tile assets in $assetsDir"
}

# 2. Ensure gitignored self-signed dev certificate matches manifest Publisher.
New-Item -ItemType Directory -Path $certsDir -Force | Out-Null
if (-not (Test-Path $pfxPath)) {
    $cert = New-SelfSignedCertificate -Type Custom -Subject $CertificateSubject `
        -KeyUsage DigitalSignature -FriendlyName 'XboxUwpLab Probe Dev' `
        -CertStoreLocation 'Cert:\CurrentUser\My' `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    $pwd = ConvertTo-SecureString -String 'dev' -Force -AsPlainText
    Export-PfxCertificate -Cert $cert -FilePath $pfxPath -Password $pwd | Out-Null
    Export-Certificate -Cert $cert -FilePath $cerPath | Out-Null
    Remove-Item -Path $cert.PSPath -Force
    Write-Host "Created self-signed dev certificate: $pfxPath"
}

# 3. Locate Visual Studio MSBuild + MSVC dumpbin.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found at $vswhere" }
$vsJson = & $vswhere -all -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json
$vs = $vsJson | Sort-Object { [version]$_.installationVersion } -Descending | Select-Object -First 1
if (-not $vs) { throw "No Visual Studio installation with MSVC x64 tools found." }
$msbuild = Join-Path $vs.installationPath 'MSBuild\Current\Bin\amd64\MSBuild.exe'
if (-not (Test-Path $msbuild)) { $msbuild = Join-Path $vs.installationPath 'MSBuild\Current\Bin\MSBuild.exe' }
Write-Host "Using MSBuild: $msbuild ($($vs.displayName) $($vs.installationVersion))"

# 4. Version bump (4th component refreshes Xbox AppContainer WFP firewall rules).
$oldNum = [int]((Get-Content -Raw $buildNumFile).Trim())
$newNum = if ($NoBump) { $oldNum } else { $oldNum + 1 }
$version = "0.1.0.$newNum"

$prevNumWritten = $false
try {
    if (-not $NoBump) {
        Set-Content -LiteralPath $buildNumFile -Value "$newNum" -NoNewline
        $prevNumWritten = $true
    }

    New-Item -ItemType Directory -Path $outObjDir -Force | Out-Null
    $manifestIn = Get-Content -Raw (Join-Path $projDir 'Package.appxmanifest.in')
    $manifestOut = $manifestIn.
        Replace('@XBPROBE_PACKAGE_VERSION@', $version).
        Replace('@XBPROBE_IDENTITY_NAME@', $IdentityName).
        Replace('@XBPROBE_PUBLISHER@', $Publisher).
        Replace('@XBPROBE_EXPANDED_RESOURCES@', $(if ($WithoutExpandedResources) { '' } else { '<rescap:Capability Name="expandedResources" />' })).
        Replace('@XBPROBE_HEVC_PLAYBACK@', $(if ($HevcPlayback) { '<rescap:Capability Name="hevcPlayback" />' } else { '' }))
    Set-Content -LiteralPath (Join-Path $outObjDir 'Package.appxmanifest') -Value $manifestOut -Encoding utf8NoBOM

    # Build the package-owned out-of-process WinRT background task before packaging it.
    $backgroundProject = Join-Path $labRoot 'harness\xbox-probe-background\xbox-probe-background.vcxproj'
    & $msbuild $backgroundProject '/t:Build' "/p:Configuration=$Configuration" '/p:Platform=x64' '/m' '/nologo' '/verbosity:minimal'
    $backgroundExitCode = $LASTEXITCODE
    if ($backgroundExitCode -ne 0) { throw "Background task MSBuild failed with exit code $backgroundExitCode" }

    # Build the package-owned full-trust helper before packaging it as deployment content.
    $helperProject = Join-Path $projDir 'helper\xbox-probe-helper.vcxproj'
    & $msbuild $helperProject '/t:Build' "/p:Configuration=$Configuration" '/p:Platform=x64' '/m' '/nologo' '/verbosity:minimal'
    $helperExitCode = $LASTEXITCODE
    if ($helperExitCode -ne 0) { throw "Helper MSBuild failed with exit code $helperExitCode" }

    # Clear VisualStudioVersion if mismatched across VS2022/VS2026 shells.
    $savedVsVer = $env:VisualStudioVersion
    $env:VisualStudioVersion = $null

    $msArgs = @(
        $projFile,
        '/t:Build',
        "/p:Configuration=$Configuration",
        '/p:Platform=x64',
        '/p:AppxBundle=Never',
        '/p:UapAppxPackageBuildMode=SideloadOnly',
        "/p:GenerateAppxPackageOnBuild=$(if ($SkipPackage) { 'false' } else { 'true' })",
        "/p:PackageCertificateKeyFile=$pfxPath",
        '/p:PackageCertificatePassword=dev',
        '/m',
        '/nologo',
        '/verbosity:minimal'
    )
    & $msbuild @msArgs
    $exitCode = $LASTEXITCODE
    $env:VisualStudioVersion = $savedVsVer
    if ($exitCode -ne 0) { throw "MSBuild failed with exit code $exitCode" }

    # 5. Import audit via dumpbin /imports (reject forbidden desktop DLLs / Debug CRTs in Release).
    $exePath = Join-Path $labRoot "out\xbox-probe\$Configuration\xbox-probe.exe"
    if (-not (Test-Path $exePath)) { throw "Expected binary missing: $exePath" }
    $msvcRoot = Join-Path $vs.installationPath 'VC\Tools\MSVC'
    $toolset = Get-ChildItem -LiteralPath $msvcRoot -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    $dumpbin = Join-Path $toolset.FullName 'bin\Hostx64\x64\dumpbin.exe'
    $importsOut = & $dumpbin /imports $exePath
    if ($LASTEXITCODE -ne 0) { throw "dumpbin /imports failed" }
    $modules = @($importsOut | ForEach-Object { if ($_ -match '^\s{4}([A-Za-z0-9_.-]+\.dll)\s*$') { $Matches[1].ToLowerInvariant() } } | Sort-Object -Unique)
    Write-Host "xbox-probe.exe imports: $($modules -join ', ')"

    $blocked = @('winmm.dll', 'user32.dll', 'gdi32.dll', 'shell32.dll', 'dwmapi.dll', 'uxtheme.dll',
                 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll', 'vccorlib140.dll')
    $bad = @($modules | Where-Object { $_ -in $blocked -or ($Configuration -eq 'Release' -and $_ -match '140d\.dll$|ucrtbased\.dll$') })
    if ($bad.Count -gt 0) { throw "Import audit FAILED — forbidden DLL(s): $($bad -join ', ')" }

    Write-Host "Build + import audit PASSED: xbox-probe $version ($Configuration)" -ForegroundColor Green
} catch {
    if ($prevNumWritten) {
        Set-Content -LiteralPath $buildNumFile -Value "$oldNum" -NoNewline
    }
    throw
}
