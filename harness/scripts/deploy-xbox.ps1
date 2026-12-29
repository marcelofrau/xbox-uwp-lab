<#
.SYNOPSIS
    Deploys xbox-probe .msix to Xbox Dev Mode over Device Portal (:11443),
    launches the app, and waits for http://<XboxIp>:8765/api/health.
#>
[CmdletBinding()]
param(
    [string]$XboxIp = $env:XBOX_IP,
    [int]$PortalPort = 11443,
    [int]$ProbePort = 8765,
    [string]$User = $env:XBOX_USER,
    [string]$Pass = $env:XBOX_PASS,
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [switch]$SkipWaitHealth
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$labRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$envFile = Join-Path $labRoot '.env'
if (Test-Path $envFile) {
    foreach ($line in Get-Content $envFile) {
        if ($line -match '^\s*([^#=]+?)\s*=\s*(.*)\s*$') {
            $k = $Matches[1].Trim(); $v = $Matches[2].Trim().Trim('"')
            if ($k -eq 'XBOX_IP' -and -not $XboxIp) { $XboxIp = $v }
            if ($k -eq 'XBOX_PORT' -and $v -and -not $PSBoundParameters.ContainsKey('PortalPort')) { $PortalPort = [int]$v }
            if ($k -eq 'XBOX_PROBE_PORT' -and $v -and -not $PSBoundParameters.ContainsKey('ProbePort')) { $ProbePort = [int]$v }
            if ($k -eq 'XBOX_USER' -and -not $User) { $User = $v }
            if ($k -eq 'XBOX_PASS' -and -not $Pass) { $Pass = $v }
        }
    }
}
if (-not $XboxIp) { throw "Provide -XboxIp or set XBOX_IP in .env" }

$pkgRoot = Join-Path $labRoot 'out\xbox-probe\AppPackages'
$suffix = if ($Configuration -eq 'Debug') { '_Debug' } else { '' }
$msix = Get-ChildItem -Path $pkgRoot -Recurse -Filter "xbox-probe_*_x64${suffix}.msix" |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $msix) { throw "No MSIX found under $pkgRoot; run harness/scripts/build.ps1 first." }

$baseUrl = "https://${XboxIp}:${PortalPort}"
$headers = @{}
if ($User) {
    $pair = [Convert]::ToBase64String([Text.Encoding]::ASCII.GetBytes("${User}:${Pass}"))
    $headers['Authorization'] = "Basic $pair"
}

Write-Host "Connecting to Device Portal at $baseUrl ..."
$infoResp = Invoke-WebRequest -Uri "$baseUrl/api/os/info" -Headers $headers -SkipCertificateCheck -SessionVariable sess
$csrf = ($sess.Cookies.GetCookies($baseUrl) | Where-Object { $_.Name -eq 'CSRF-Token' } | Select-Object -First 1).Value
if ($csrf) { $headers['X-CSRF-Token'] = $csrf }

Write-Host "Uploading $($msix.Name) ..."
$fileName = [Uri]::EscapeDataString($msix.Name)
$form = @{ file = Get-Item -LiteralPath $msix.FullName }
Invoke-RestMethod -Method Post -Uri "$baseUrl/api/app/packagemanager/package?package=$fileName" `
    -Headers $headers -Form $form -WebSession $sess -SkipCertificateCheck | Out-Null

Write-Host "Waiting for install to complete ..."
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Seconds 1
    $st = Invoke-RestMethod -Uri "$baseUrl/api/app/packagemanager/state" -Headers $headers -WebSession $sess -SkipCertificateCheck
    if ($st.Reason -eq 0 -and -not $st.IsInstalling) { break }
    if ($st.Code -and $st.Code -ne 0) { throw "Install failed: Code=$($st.Code) Reason=$($st.ReasonText)" }
}

$pkgs = Invoke-RestMethod -Uri "$baseUrl/api/app/packagemanager/packages" -Headers $headers -WebSession $sess -SkipCertificateCheck
$pkg = $pkgs.InstalledPackages | Where-Object { $_.PackageFamilyName -like 'XboxUwpLab.Probe*' } | Select-Object -First 1
if (-not $pkg) { throw "XboxUwpLab.Probe not found in InstalledPackages after install." }

$aumidB64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageRelativeId))
$pfnB64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageFullName))
Write-Host "Launching $($pkg.PackageRelativeId) ..."
Invoke-RestMethod -Method Post -Uri "$baseUrl/api/taskmanager/app?appid=$aumidB64&package=$pfnB64" `
    -Headers $headers -WebSession $sess -SkipCertificateCheck | Out-Null

if (-not $SkipWaitHealth) {
    Write-Host "Waiting for http://${XboxIp}:${ProbePort}/api/health ..."
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Milliseconds 500
        try {
            $h = Invoke-RestMethod -Uri "http://${XboxIp}:${ProbePort}/api/health" -TimeoutSec 2
            Write-Host "LIVE! Version=$($h.version) RAM=$([Math]::Round($h.memory.usage_mb,1))/$([Math]::Round($h.memory.limit_mb,0)) MB" -ForegroundColor Green
            return
        } catch {}
    }
    Write-Warning "App launched, but :${ProbePort} did not respond within 10s (check Game Mode / firewall / tile launch)."
}
