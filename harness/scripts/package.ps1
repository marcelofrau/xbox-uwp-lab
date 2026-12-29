<#
.SYNOPSIS
    Stages the newest built xbox-probe MSIX + cert + VCLibs into out/dist/.
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$labRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$pkgRoot = Join-Path $labRoot 'out\xbox-probe\AppPackages'
$suffix = if ($Configuration -eq 'Debug') { '_Debug' } else { '' }

$msix = Get-ChildItem -Path $pkgRoot -Recurse -Filter "xbox-probe_*_x64${suffix}.msix" -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $msix) {
    $msix = Get-ChildItem -Path $pkgRoot -Recurse -Filter "xbox-probe_*_x64${suffix}.appx" -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
}
if (-not $msix) { throw "No $Configuration package found under $pkgRoot. Run harness/scripts/build.ps1 first." }

$pkgDir = $msix.Directory.FullName
$distRoot = Join-Path $labRoot 'out\dist'
$baseName = [IO.Path]::GetFileNameWithoutExtension($msix.Name)
$staging = Join-Path $distRoot $baseName
$zipPath = Join-Path $distRoot "$baseName.zip"

New-Item -ItemType Directory -Path $distRoot -Force | Out-Null
if (Test-Path $staging) { Remove-Item $staging -Recurse -Force }
New-Item -ItemType Directory -Path (Join-Path $staging 'Dependencies\x64') -Force | Out-Null

Copy-Item $msix.FullName -Destination $staging
$cer = Get-ChildItem -Path $pkgDir -Filter '*.cer' | Select-Object -First 1
if ($cer) { Copy-Item $cer.FullName -Destination $staging }
$depsDir = Join-Path $pkgDir 'Dependencies\x64'
if (Test-Path $depsDir) {
    Get-ChildItem -Path $depsDir -Filter '*.appx' | ForEach-Object {
        Copy-Item $_.FullName -Destination (Join-Path $staging 'Dependencies\x64')
    }
}
foreach ($extra in 'Install.ps1', 'Add-AppDevPackage.ps1', 'Add-AppDevPackage.resources') {
    $p = Join-Path $pkgDir $extra
    if (Test-Path $p) { Copy-Item $p -Destination $staging -Recurse }
}

Compress-Archive -Path (Join-Path $staging '*') -DestinationPath $zipPath -Force
Remove-Item $staging -Recurse -Force
Write-Host "Packaged: $zipPath" -ForegroundColor Green
Write-Host "MSIX:     $($msix.FullName)" -ForegroundColor Green
