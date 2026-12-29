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
$curlAuth = if ($User) { @('-u', "${User}:${Pass}") } else { @() }
$hdrOut = & curl.exe -s -k @curlAuth -D - -o NUL "$baseUrl/api/os/info"
$csrf = ''
if ($hdrOut -match 'CSRF-Token=([^;\r\n]+)') { $csrf = $Matches[1] }
if ($csrf) {
    $headers['X-CSRF-Token'] = $csrf
    $headers['Cookie'] = "CSRF-Token=$csrf"
}

Write-Host "Uploading $($msix.Name) ..."
$fileName = [Uri]::EscapeDataString($msix.Name)
$curlForm = @('-F', "file=@$($msix.FullName);filename=$($msix.Name)")
$vclibs = Join-Path $msix.Directory.FullName 'Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx'
if (Test-Path $vclibs) {
    $curlForm += @('-F', "dep0=@$vclibs;filename=Microsoft.VCLibs.x64.14.00.appx")
}
$curlHdrs = if ($csrf) { @('-H', "X-CSRF-Token: $csrf", '-H', "Cookie: CSRF-Token=$csrf") } else { @() }
$uploadOut = (& curl.exe -s -k -w "`nHTTP_CODE:%{http_code}" @curlAuth @curlHdrs -X POST "$baseUrl/api/app/packagemanager/package?package=$fileName" @curlForm) -join "`n"
if ($uploadOut -notmatch 'HTTP_CODE:20[02]') {
    throw "Package upload failed: $uploadOut"
}

Write-Host "Waiting for install to complete ..."
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Seconds 1
    try {
        $st = Invoke-RestMethod -Uri "$baseUrl/api/app/packagemanager/state" -Headers $headers -SkipCertificateCheck
        if ($st.PSObject.Properties['Success'] -and $st.Success -eq $true) { break }
        if ($st.PSObject.Properties['Code'] -and $st.Code -ne 0) { throw "Install failed: Code=$($st.Code) Reason=$($st.Reason)" }
    } catch {
        if ($_.Exception.Message -match '404') { break }
        throw
    }
}

$pkgs = Invoke-RestMethod -Uri "$baseUrl/api/app/packagemanager/packages" -Headers $headers -SkipCertificateCheck
$pkg = $pkgs.InstalledPackages | Where-Object { $_.PackageFamilyName -like 'XboxUwpLab.Probe*' } | Select-Object -First 1
if (-not $pkg) { throw "XboxUwpLab.Probe not found in InstalledPackages after install." }

$aumidB64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageRelativeId))
$pfnB64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($pkg.PackageFullName))
Write-Host "Launching $($pkg.PackageRelativeId) (FullName=$($pkg.PackageFullName)) ..."
Invoke-RestMethod -Method Post -Uri "$baseUrl/api/taskmanager/app?appid=$([Uri]::EscapeDataString($aumidB64))&package=$([Uri]::EscapeDataString($pfnB64))" `
    -Headers $headers -SkipCertificateCheck | Out-Null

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
