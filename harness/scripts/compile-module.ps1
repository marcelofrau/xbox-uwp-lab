<#
.SYNOPSIS
    Compiles a C or C++ source file into an Xbox UWP AppContainer-clean x64 DLL
    ready to upload and execute on xbox-probe (:8765) without rebuilding the MSIX.
.EXAMPLE
    pwsh -NoProfile -File harness/scripts/compile-module.ps1 -Source harness/examples/hello_probe.cpp
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Source,
    [string]$Name = '',
    [string]$OutDir = '',
    [switch]$NoCrt,
    [string[]]$ExtraLibs = @()
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$labRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$srcPath = (Resolve-Path $Source).Path
if (-not $Name) { $Name = [IO.Path]::GetFileNameWithoutExtension($srcPath) }
if (-not $OutDir) { $OutDir = Join-Path $labRoot 'out\modules' }
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

# Locate MSVC v145 (or newest installed) + Windows 10/11 SDK via vswhere.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found at $vswhere" }
$vsJson = & $vswhere -all -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json
$vs = $vsJson | Sort-Object { [version]$_.installationVersion } -Descending | Select-Object -First 1
if (-not $vs) { throw "No Visual Studio installation with MSVC x64 tools found." }

$msvcRoot = Join-Path $vs.installationPath 'VC\Tools\MSVC'
$toolset = Get-ChildItem -LiteralPath $msvcRoot -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
$vcBin = Join-Path $toolset.FullName 'bin\Hostx64\x64'
$vcInc = Join-Path $toolset.FullName 'include'
$vcLibStore = Join-Path $toolset.FullName 'lib\x64\store'
$vcLib = Join-Path $toolset.FullName 'lib\x64'

$sdkRoot = "${env:ProgramFiles(x86)}\Windows Kits\10"
$sdkVer = (Get-ChildItem -LiteralPath (Join-Path $sdkRoot 'Include') -Directory |
    Where-Object { $_.Name -match '^10\.' } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
if (-not $sdkVer) { throw "Windows 10/11 SDK not found under $sdkRoot" }

$sdkInc = Join-Path $sdkRoot "Include\$sdkVer"
$sdkLib = Join-Path $sdkRoot "Lib\$sdkVer"

$probeInc = Join-Path $labRoot 'harness\xbox-probe\include'
$dllOut = Join-Path $OutDir "$Name.dll"
$objOut = Join-Path $OutDir "$Name.obj"
$expOut = Join-Path $OutDir "$Name.exp"
$libOut = Join-Path $OutDir "$Name.lib"

$cl = Join-Path $vcBin 'cl.exe'
$dumpbin = Join-Path $vcBin 'dumpbin.exe'

$env:INCLUDE = "$probeInc;$vcInc;$sdkInc\ucrt;$sdkInc\um;$sdkInc\shared;$sdkInc\winrt"
$env:LIB = "$vcLibStore;$vcLib;$sdkLib\ucrt\x64;$sdkLib\um\x64"
$env:PATH = "$vcBin;$env:PATH"

$clArgs = @(
    '/nologo', '/LD', '/O2', '/arch:AVX2', '/W3', '/EHsc',
    '/DWIN32', '/D_WINDOWS', '/DUNICODE', '/D_UNICODE', '/DNOMINMAX',
    '/DWINAPI_FAMILY=WINAPI_FAMILY_APP', '/D_WIN32_WINNT=0x0A00',
    "/Fo$objOut", "/Fe$dllOut"
)
if ($srcPath -match '\.(cpp|cc|cxx)$') {
    $clArgs += '/std:c++17'
}
if ($NoCrt) {
    $clArgs += @('/GS-', '/Oi')
} else {
    $clArgs += '/MD'
}
$clArgs += $srcPath
$clArgs += '/link'
$clArgs += @('/NOLOGO', '/APPCONTAINER', '/DYNAMICBASE', '/NXCOMPAT', "/IMPLIB:$libOut")
if ($NoCrt) {
    $clArgs += @('/NODEFAULTLIB', '/NOENTRY')
} else {
    $clArgs += @('windowsapp.lib', 'vcruntime.lib', 'ucrt.lib')
}
foreach ($l in $ExtraLibs) { $clArgs += $l }

$sw = [Diagnostics.Stopwatch]::StartNew()
& $cl @clArgs
$code = $LASTEXITCODE
$sw.Stop()
if ($code -ne 0) { throw "cl.exe failed with exit code $code" }

# Audit imports so Desktop-only DLLs are caught immediately on PC.
$importsOut = & $dumpbin /imports $dllOut
$modules = @($importsOut | ForEach-Object { if ($_ -match '^\s{4}([A-Za-z0-9_.-]+\.dll)\s*$') { $Matches[1].ToLowerInvariant() } } | Sort-Object -Unique)

$blocked = @('winmm.dll', 'user32.dll', 'gdi32.dll', 'shell32.dll', 'dwmapi.dll', 'uxtheme.dll',
             'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll', 'vccorlib140.dll')
$bad = @($modules | Where-Object { $_ -in $blocked })
if ($bad.Count -gt 0) {
    Write-Warning "Module imports non-AppContainer DLL(s): $($bad -join ', ')"
}

$size = (Get-Item -LiteralPath $dllOut).Length
Write-Host ("Compiled {0} ({1} bytes, {2} ms) | imports: {3}" -f $dllOut, $size, $sw.ElapsedMilliseconds, ($modules -join ', ')) -ForegroundColor Green
Write-Output $dllOut
