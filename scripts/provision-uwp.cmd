@echo off
REM Adds UWP build support to the existing Visual Studio Build Tools 2026 instance.
REM
REM Must be run elevated. Modifies the instance in place: no new product is
REM registered, the Add/Remove Programs entry stays "Visual Studio Build Tools 2026".
REM
REM Component IDs verified against the local catalog at
REM   C:\ProgramData\Microsoft\VisualStudio\Packages\_Instances\1cc6e02c\catalog.json
REM on 2026-09-08. Note that Windows10SDK.19041 does NOT exist in the 18.x channel;
REM the available SDKs are Windows11SDK.22621 / .26100 / .28000.
REM
REM Deliberately omits --includeRecommended to keep the footprint small. The only
REM recommendation for UniversalBuildTools is Windows11SDK.26100, added explicitly.
REM
REM Also deliberately omits ComponentGroup.UWP.VC.v143.BuildTools. The 18.x channel
REM ships MSVC v145; reference ports pin PlatformToolset=v143. Add v143 only if a
REM project refuses to retarget.
REM
REM Ran successfully on 2026-09-08: 5 selected packages before, 20 after. The extra
REM eleven are forced dependencies (ARM64/ARM64EC toolsets, NetFX.Native, .NET SDK
REM components). See docs/environment.md, "Provisioning, as executed".

setlocal

set "INSTALLER=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vs_installer.exe"
set "INSTANCE=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"

if not exist "%INSTALLER%" (
  echo ERROR: vs_installer.exe not found at "%INSTALLER%"
  exit /b 1
)
if not exist "%INSTANCE%" (
  echo ERROR: Build Tools instance not found at "%INSTANCE%"
  exit /b 1
)

echo Modifying: %INSTANCE%
echo.

"%INSTALLER%" modify ^
  --installPath "%INSTANCE%" ^
  --add Microsoft.VisualStudio.Workload.UniversalBuildTools ^
  --add Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools ^
  --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
  --add Microsoft.VisualStudio.Component.Windows11SDK.26100 ^
  --passive ^
  --norestart

echo.
echo vs_installer launched. It detaches, so this window returning does not mean
echo the install finished. Watch the installer progress window.
endlocal
