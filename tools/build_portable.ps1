# SPDX-License-Identifier: Apache-2.0
<#
.SYNOPSIS
  Builds the portable Windows version: installer\out\lvdharness-<version>-portable-x64.zip.

.DESCRIPTION
  1. Clean Release build and staging through tools\build_installer.ps1 -StageOnly (same content as the installer:
     executables, Qt, VC++ runtime, built-in library, sample project, licences). -BuildDir reuses an existing Release
     build instead.
  2. Adds portable.txt: with it next to lvdharness.exe the application keeps its settings and a log file in the
     settings\ folder beside it, not in the registry.
  3. Zips the folder as lvdHarness-<version>\ and smoke-tests the unzipped copy: CLI version, library self test, the
     sample project check, the application starting with the sample, settings and log written inside the folder
     (-SkipTest to skip).
#>
[CmdletBinding()]
param(
    [string]$BuildDir = '',
    # Address named in the written source offer (passed to build_installer.ps1).
    [string]$SourceOfferContact = '',
    [switch]$SkipTest
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

$cml = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw
$m = [regex]::Match($cml, 'project\(\s*lvdharness\s+VERSION\s+([0-9]+(\.[0-9]+){0,3})')
if (-not $m.Success) { throw 'Cannot read the project version from CMakeLists.txt' }
$Version = $m.Groups[1].Value
$m = [regex]::Match($cml, 'set\(\s*LVD_VERSION_LABEL\s+"([^"]*)"')
$VersionFull = if ($m.Success -and $m.Groups[1].Value) { "$Version-$($m.Groups[1].Value)" } else { $Version }

# --- build and stage (shared with the installer)
$stage = Join-Path $root 'scratch\stage'
$stageArgs = @{ StageDir = $stage; StageOnly = $true }
if ($BuildDir) { $stageArgs.BuildDir = $BuildDir }
if ($SourceOfferContact) { $stageArgs.SourceOfferContact = $SourceOfferContact }
& (Join-Path $PSScriptRoot 'build_installer.ps1') @stageArgs
if (-not (Test-Path (Join-Path $stage 'lvdharness.exe'))) { throw 'Staging failed' }

# --- portable folder
$name = "lvdHarness-$VersionFull"
$work = Join-Path $root 'scratch\portable'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
$dir = Join-Path $work $name
New-Item -ItemType Directory -Force $dir | Out-Null
Copy-Item (Join-Path $stage '*') $dir -Recurse
Set-Content -Path (Join-Path $dir 'portable.txt') -Encoding ascii -Value @"
lvdHarness $VersionFull - portable version

This file makes lvdHarness portable: settings and the log file (settings\lvdharness.log) are kept in the
settings folder next to lvdharness.exe instead of the Windows registry. Delete the whole folder to remove it.

Start:        lvdharness.exe
Sample:       samples\demo\demo.lvdhp (File > Open)
Command line: lvdharness-cli.exe --help
Licences:     LICENSE, LICENSES\, THIRD-PARTY-NOTICES.txt
"@

# --- zip
$outDir = Join-Path $root 'installer\out'
New-Item -ItemType Directory -Force $outDir | Out-Null
$zip = Join-Path $outDir "lvdharness-$VersionFull-portable-x64.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $dir -DestinationPath $zip -CompressionLevel Optimal
Write-Host ("Portable: {0} ({1:N1} MB)" -f $zip, ((Get-Item $zip).Length / 1MB))
if ($SkipTest) { return }

# --- smoke test on an unzipped copy
$test = Join-Path $env:TEMP 'lvdharness-portable-test'
if (Test-Path $test) { Remove-Item $test -Recurse -Force }
Expand-Archive -Path $zip -DestinationPath $test
$inst = Join-Path $test $name
$ok = $true
function Check([bool]$cond, [string]$msg) { if ($cond) { Write-Host "  ok   $msg" } else { Write-Host "  FAIL $msg"; $script:ok = $false } }
$app = Join-Path $inst 'lvdharness.exe'
$cli = Join-Path $inst 'lvdharness-cli.exe'
Check (Test-Path (Join-Path $inst 'portable.txt')) 'portable.txt present'
Check ((Select-String -Path (Join-Path $inst 'THIRD-PARTY-NOTICES.txt') -Pattern 'zxing' -Quiet)) 'zxing-cpp listed in THIRD-PARTY-NOTICES.txt'
Check (Test-Path (Join-Path $inst 'LICENSES\GPL-3.0-only.txt')) 'GPL text present (LGPL-3.0 section 4b)'
Check ((Select-String -Path (Join-Path $inst 'THIRD-PARTY-NOTICES.txt') -Pattern '^Qt \(qtgui\): ' | Measure-Object).Count -ge 10) 'attributions of the third-party code inside Qt listed'
Check ((& $cli version) -match [regex]::Escape($VersionFull)) "lvdharness-cli version reports $VersionFull"
$env:LVDHARNESS_DATA = ''
$ea = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
$libOut = (& $cli lib test 2>&1 | Out-String).Trim()
$libExit = $LASTEXITCODE
$chk = (& $cli check (Join-Path $inst 'samples\demo\demo.lvdhp') 2>&1 | Out-String).Trim()
$chkExit = $LASTEXITCODE
$ErrorActionPreference = $ea
Check ($libExit -eq 0) "library self test ($($libOut -split "`n" | Select-Object -Last 1))"
Check ($chkExit -eq 0) "sample project checks clean ($($chk -split "`n" | Select-Object -Last 1))"
$png = Join-Path $env:TEMP 'lvdharness-portable.png'
if (Test-Path $png) { Remove-Item $png }
$p = Start-Process $app -ArgumentList '--grab-window', "`"$png`"", '--quit-after-start', "`"$(Join-Path $inst 'samples\demo\demo.lvdhp')`"" -PassThru
if (-not $p.WaitForExit(120000)) { $p.Kill(); throw 'lvdharness.exe did not finish within 120 s' }
Check ($p.ExitCode -eq 0 -and (Test-Path $png)) "app started with the sample and wrote a window image (exit code $($p.ExitCode))"
Check (Test-Path (Join-Path $inst 'settings\lvdharness.log')) 'log written to settings\lvdharness.log'
Remove-Item $test -Recurse -Force -ErrorAction SilentlyContinue
if (-not $ok) { throw 'Portable smoke test failed' }
Write-Host 'Portable smoke test OK.'
