# SPDX-License-Identifier: Apache-2.0
<#
.SYNOPSIS
  Builds lvdHarness (Release) and the Inno Setup installer lvdharness-<version>-setup-x64.exe (installer/lvdharness.iss).

.DESCRIPTION
  Adapted from the lvdCAD release procedure.
  1. Unless -BuildDir is given: a clean Release build from the CMake preset windows-release in build\windows-release
     (vcpkg_installed is kept unless -FullClean). The Visual Studio environment, VCPKG_ROOT and the Qt prefix are set
     up if the shell lacks them.
  2. Stages lvdharness.exe, lvdharness-cli.exe, runtime DLLs (no gtest), windeployqt output with the Italian Qt
     translations, qt.conf, the app-local VC++ runtime, data\ (built-in libraries), samples\demo, doc\, LICENSE,
     LICENSES\ and THIRD-PARTY-NOTICES.txt (generated from the vcpkg copyright files).
  3. Runs ISCC (Inno Setup 6.3+/7) into installer\out\ and smoke-tests install -> CLI -> start -> uninstall
     (-SkipTest to skip).
  Version and label come from CMakeLists.txt. Run tools\update_translations.ps1 -FailOnUnfinished before a release.
#>
[CmdletBinding()]
param(
    [string]$BuildDir = '',
    [string]$Config   = 'Release',
    [string]$StageDir = '',
    [string]$QtBin    = 'C:\Qt\6.11.1\msvc2022_64\bin',
    [string]$Iscc     = '',
    # Address (e-mail or postal) named in the written offer for the Qt and OpenCASCADE sources (LGPL).
    [string]$SourceOfferContact = '',
    [switch]$FullClean,
    [switch]$StageOnly,
    [switch]$SkipTest
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $StageDir) { $StageDir = Join-Path $root 'scratch\stage' }

# --- version from CMakeLists.txt
$cml = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw
$m = [regex]::Match($cml, 'project\(\s*lvdharness\s+VERSION\s+([0-9]+(\.[0-9]+){0,3})')
if (-not $m.Success) { throw 'Cannot read the project version from CMakeLists.txt' }
$Version = $m.Groups[1].Value
$m = [regex]::Match($cml, 'set\(\s*LVD_VERSION_LABEL\s+"([^"]*)"')
$VersionLabel = if ($m.Success) { $m.Groups[1].Value } else { '' }
$VersionFull = if ($VersionLabel) { "$Version-$VersionLabel" } else { $Version }
Write-Host "Version: $VersionFull"

function Initialize-DevEnv {
    $myVcpkg = $env:VCPKG_ROOT
    if (-not $myVcpkg) {
        $myVcpkg = @('D:\D\vcpkg', 'C:\vcpkg', (Join-Path $env:USERPROFILE 'vcpkg')) |
            Where-Object { Test-Path (Join-Path $_ 'scripts\buildsystems\vcpkg.cmake') } | Select-Object -First 1
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        $vc = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Auxiliary\Build\vcvars64.bat' -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $vc) { throw 'Visual Studio 2022 (MSVC) not found: run from a Developer PowerShell.' }
        cmd /c "`"$($vc.FullName)`" >nul && set" | ForEach-Object {
            if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
        }
    }
    if ($myVcpkg) { $env:VCPKG_ROOT = $myVcpkg }
    if (-not $env:VCPKG_ROOT) { throw 'VCPKG_ROOT is not set and no vcpkg was found.' }
    if (-not $env:CMAKE_PREFIX_PATH) { $env:CMAKE_PREFIX_PATH = (Resolve-Path (Join-Path $QtBin '..')).Path }
}

# --- clean Release build
if (-not $BuildDir) {
    Initialize-DevEnv
    $BuildDir = Join-Path $root 'build\windows-release'
    Push-Location $root
    try {
        if (Test-Path $BuildDir) {
            Get-ChildItem $BuildDir -Force | Where-Object { $FullClean -or $_.Name -ne 'vcpkg_installed' } | Remove-Item -Recurse -Force -ErrorAction Continue
        }
        cmake --preset windows-release | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'cmake configure (preset windows-release) failed' }
        $log = Join-Path $BuildDir 'build.log'
        cmd /c "cmake --build --preset windows-release > `"$log`" 2>&1"
        if ($LASTEXITCODE -ne 0) { Get-Content $log -Tail 30 | Out-Host; throw "cmake build failed, see $log" }
        $w = (Select-String -Path $log -Pattern 'warning C\d+|warning LNK\d+' | Measure-Object).Count
        Write-Host "Release build OK, MSVC warnings: $w (log: $log)"
    } finally { Pop-Location }
}
$BuildDir = (Resolve-Path $BuildDir).Path
New-Item -ItemType Directory -Force $StageDir | Out-Null
$StageDir = (Resolve-Path $StageDir).Path
if ((Split-Path $StageDir -Leaf) -ne 'stage') { throw "Refusing to wipe '$StageDir' (folder name must be 'stage')." }
Get-ChildItem $StageDir -Force | Remove-Item -Recurse -Force

# --- binaries
$binDir = Join-Path $BuildDir $Config
$appExe = Join-Path $binDir 'lvdharness.exe'
$cliExe = @((Join-Path $binDir 'lvdharness-cli.exe'), (Join-Path $BuildDir "cli\$Config\lvdharness-cli.exe")) |
          Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $cliExe) { $cliExe = Join-Path $binDir 'lvdharness-cli.exe' }
foreach ($f in $appExe, $cliExe) { if (-not (Test-Path $f)) { throw "Missing $f (build the $Config configuration first)" } }
Copy-Item $appExe, $cliExe $StageDir
Get-ChildItem $binDir -Filter *.dll | Where-Object { $_.Name -notlike 'gtest*' } | Copy-Item -Destination $StageDir

# --- data, samples, documents, licences
Copy-Item (Join-Path $root 'data') (Join-Path $StageDir 'data') -Recurse
New-Item -ItemType Directory -Force (Join-Path $StageDir 'samples') | Out-Null
Copy-Item (Join-Path $root 'tests\data\demo') (Join-Path $StageDir 'samples\demo') -Recurse
# The example projects (File > Open Example), without their screenshots.
Get-ChildItem (Join-Path $root 'examples') -Directory | Where-Object { $_.Name -ne 'images' } | ForEach-Object {
    Copy-Item $_.FullName (Join-Path $StageDir "samples\$($_.Name)") -Recurse
}
Copy-Item (Join-Path $root 'LICENSE') $StageDir
Copy-Item (Join-Path $root 'LICENSES') (Join-Path $StageDir 'LICENSES') -Recurse
Copy-Item (Join-Path $root 'installer\third-party-licences\*') (Join-Path $StageDir 'LICENSES')
$docDir = Join-Path $StageDir 'doc'
New-Item -ItemType Directory -Force $docDir | Out-Null
Copy-Item (Join-Path $root 'README.md') $docDir
Copy-Item (Join-Path $root 'docs\formats\native.md'), (Join-Path $root 'docs\formats\library.md') $docDir
# The user manual, read in the application (Help > User Manual).
Copy-Item (Join-Path $root 'docs\manual') (Join-Path $docDir 'manual') -Recurse

# --- third-party notices from the vcpkg copyright files
$share = Join-Path $BuildDir 'vcpkg_installed\x64-windows\share'
$n = New-Object System.Text.StringBuilder
[void]$n.AppendLine("lvdHarness $VersionFull - third-party software")
[void]$n.AppendLine('')
[void]$n.AppendLine('lvdHarness is licensed under the Apache License 2.0 (LICENSE). It includes the following components.')
[void]$n.AppendLine('')
[void]$n.AppendLine('================================================================================')
# Qt version (for the source location and the attribution pages of the Qt documentation).
$qtVersion = (& (Join-Path $QtBin 'qtpaths.exe') --query QT_VERSION | Select-Object -First 1)
if (-not $qtVersion -or $qtVersion -notmatch '^(\d+)\.(\d+)\.\d+$') { throw "Cannot read the Qt version with $QtBin\qtpaths.exe" }
$qtMinor = "$($Matches[1]).$($Matches[2])"
# OpenCASCADE version and the vcpkg port it was built with (its patches touch the build scripts only).
$occtSpdx = Get-Content (Join-Path $share 'opencascade\vcpkg.spdx.json') -Raw | ConvertFrom-Json
$occtVersion = ($occtSpdx.packages | Where-Object name -eq 'opencascade' | Select-Object -First 1).versionInfo
$vcpkgPort = ($occtSpdx.packages | Where-Object name -eq 'opencascade' | Select-Object -First 1).downloadLocation -replace '^git\+', ''
$offerFrom = if ($SourceOfferContact) { "LVD Systems S.r.l. ($SourceOfferContact)" } else { 'LVD Systems S.r.l., the distributor of this package' }
if (-not $SourceOfferContact) { Write-Warning 'No -SourceOfferContact given: the written source offer in THIRD-PARTY-NOTICES.txt names no address.' }
[void]$n.AppendLine("Qt $qtVersion (https://www.qt.io) - GNU Lesser General Public License v3.0 (LICENSES\LGPL-3.0-only.txt),")
[void]$n.AppendLine('which supplements the GNU General Public License v3.0 (LICENSES\GPL-3.0-only.txt).')
[void]$n.AppendLine('Qt is used through dynamically linked, unmodified libraries (Qt6*.dll and the plugins next to them); you may')
[void]$n.AppendLine('replace them with your own build of the same Qt version. lvdHarness uses Qt private API (QRhi), so a')
[void]$n.AppendLine('replacement must be the same Qt version. The corresponding source code of these Qt libraries is the Qt')
[void]$n.AppendLine("$qtVersion source release: https://download.qt.io/official_releases/qt/$qtMinor/$qtVersion/single/")
[void]$n.AppendLine('')
[void]$n.AppendLine("OpenCASCADE $occtVersion is used through dynamically linked libraries (TK*.dll) under the GNU LGPL 2.1 with the")
[void]$n.AppendLine('Open CASCADE exception (text below); you may replace them with your own build of the same version. The')
[void]$n.AppendLine("corresponding source code is OCCT $occtVersion (https://github.com/Open-Cascade-SAS/OCCT/releases) built with the vcpkg")
[void]$n.AppendLine("port at $vcpkgPort (ports/opencascade; its patches change the build scripts only).")
[void]$n.AppendLine('')
[void]$n.AppendLine("Written offer: for at least three years from the date you received this package, $offerFrom,")
[void]$n.AppendLine('will give anyone who asks a complete machine-readable copy of the corresponding source code of the Qt and')
[void]$n.AppendLine('OpenCASCADE libraries shipped in it, on a medium customarily used for software interchange, for a charge no more')
[void]$n.AppendLine('than the cost of physically performing the distribution.')
[void]$n.AppendLine('')
[void]$n.AppendLine('The Qt Shader Tools compiler (qsb) and Qt Linguist (lrelease) are used only when building lvdHarness; they are')
[void]$n.AppendLine('licensed under the GPL v3 with the Qt GPL Exception 1.0, and their output (shaders, translations) is not covered')
[void]$n.AppendLine('by the GPL. Qt Shader Tools is not shipped.')
# opencascade and the libraries it brings (freetype is used under the FreeType License).
foreach ($pkg in 'fmt', 'spdlog', 'lua', 'nu-book-zxing-cpp', 'opencascade', 'freetype', 'zlib', 'libpng', 'bzip2', 'brotli') {
    $c = Join-Path $share "$pkg\copyright"
    if (-not (Test-Path $c)) { Write-Warning "No copyright file for $pkg"; continue }
    [void]$n.AppendLine('')
    [void]$n.AppendLine('================================================================================')
    [void]$n.AppendLine($pkg + $(if ($pkg -eq 'lua') { ' 5.4 (with the lvdHarness sandbox patches, vcpkg-overlay\ports\lua)' } else { '' }))
    [void]$n.AppendLine('--------------------------------------------------------------------------------')
    [void]$n.AppendLine((Get-Content $c -Raw))
}

# Third-party code built into the shipped Qt libraries and plugins (Core, Gui, Widgets, Network, PrintSupport, Svg),
# from the attribution pages of the Qt documentation of the same version. Pages for other platforms are skipped.
$qtDocs = Join-Path (Split-Path (Split-Path (Split-Path $QtBin -Parent) -Parent) -Parent) "Docs\Qt-$qtVersion"
if (-not (Test-Path $qtDocs)) { throw "Qt documentation not found at $qtDocs (install the Qt $qtVersion documentation: it holds the attributions of the third-party code inside Qt)" }
$skip = 'android|cocoa|qeventdispatcher-cf|xcb|xserverhelper|kwin|extra-cmake-modules|forkfd'
$pages = foreach ($mod in 'qtcore', 'qtgui', 'qtwidgets', 'qtnetwork', 'qtprintsupport', 'qtsvg') {
    $dir = Join-Path $qtDocs $mod
    if (Test-Path $dir) { Get-ChildItem $dir -Filter "$mod-attribution-*.html" | Where-Object { $_.Name -notmatch $skip } | Sort-Object Name }
}
if (-not $pages) { throw "No Qt attribution pages found in $qtDocs" }
[void]$n.AppendLine('')
[void]$n.AppendLine('================================================================================')
[void]$n.AppendLine("Third-party code inside Qt $qtVersion (from the Qt documentation, Licenses Used in Qt)")
foreach ($page in $pages) {
    $html = [IO.File]::ReadAllText($page.FullName, [Text.Encoding]::UTF8)
    $title = [regex]::Match($html, '<h1 class="title">(.*?)</h1>', 'Singleline').Groups[1].Value
    $body = [regex]::Match($html, '(?s)<div class="descr" id="details">(.*?)<!-- @@@').Groups[1].Value
    if (-not $title -or -not $body) { throw "Unexpected layout of $($page.FullName)" }
    $text = $body -replace '(?i)</p>|<br\s*/?>|<pre[^>]*>|</pre>', "`n" -replace '<[^>]+>', ''
    $text = ([Net.WebUtility]::HtmlDecode($text) -replace "\r", '' -replace "\n{3,}", "`n`n").Trim()
    [void]$n.AppendLine('')
    [void]$n.AppendLine('--------------------------------------------------------------------------------')
    [void]$n.AppendLine("Qt ($($page.Directory.Name)): $([Net.WebUtility]::HtmlDecode($title))")
    [void]$n.AppendLine('--------------------------------------------------------------------------------')
    [void]$n.AppendLine($text)
}
Write-Host "Third-party notices: $($pages.Count) Qt attribution(s) from $qtDocs"
Set-Content -Path (Join-Path $StageDir 'THIRD-PARTY-NOTICES.txt') -Value $n.ToString() -Encoding utf8

# --- Qt (with the Qt base translations for the standard dialogs)
$wdq = Join-Path $QtBin 'windeployqt.exe'
if (-not (Test-Path $wdq)) { throw "windeployqt not found at $wdq" }
& $wdq --release --translations it --no-system-d3d-compiler --no-opengl-sw --no-compiler-runtime `
    --skip-plugin-types 'generic,networkinformation,tls,qmltooling' (Join-Path $StageDir 'lvdharness.exe') | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'windeployqt failed' }
# windeployqt (6.11) leaves translations\ empty here: copy the Qt Italian catalogues for the widgets in use.
$qtTr = Join-Path (Split-Path $QtBin -Parent) 'translations'
$trDir = Join-Path $StageDir 'translations'
New-Item -ItemType Directory -Force $trDir | Out-Null
foreach ($q in 'qtbase_it.qm', 'qt_it.qm') { if (Test-Path (Join-Path $qtTr $q)) { Copy-Item (Join-Path $qtTr $q) $trDir } }
Set-Content -Path (Join-Path $StageDir 'qt.conf') -Encoding ascii -Value "[Paths]`r`nPrefix = .`r`nPlugins = .`r`nTranslations = translations`r`n"

# --- VC++ runtime, app-local
$crt = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT' -Directory -ErrorAction SilentlyContinue |
       Sort-Object FullName | Select-Object -Last 1
if ($crt) { Copy-Item (Join-Path $crt.FullName '*.dll') $StageDir -Force }
else { Write-Warning 'VC++ redistributable DLLs not found; target PCs need vc_redist.x64.exe.' }

# --- unresolved dependency check
$dumpbin = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe' -ErrorAction SilentlyContinue | Select-Object -Last 1
if ($dumpbin) {
    $have = @{}; Get-ChildItem $StageDir -Recurse -Filter *.dll | ForEach-Object { $have[$_.Name.ToLower()] = $true }
    $missing = @{}
    foreach ($bin in Get-ChildItem $StageDir -Recurse -Include *.exe, *.dll) {
        & $dumpbin.FullName /nologo /dependents $bin.FullName | ForEach-Object {
            if ($_ -match '^\s+(\S+\.dll)\s*$') {
                $d = $Matches[1].ToLower()
                if (-not $have[$d] -and -not (Test-Path (Join-Path $env:SystemRoot "System32\$d")) -and $d -notlike 'api-ms-win-*') { $missing[$d] = $bin.Name }
            }
        }
    }
    if ($missing.Count) { $missing.GetEnumerator() | ForEach-Object { Write-Warning "Unresolved dependency: $($_.Key) (needed by $($_.Value))" } }
    else { Write-Host 'Dependency check: all DLL dependencies are staged or part of Windows.' }
}
$sum = (Get-ChildItem $StageDir -Recurse -File | Measure-Object Length -Sum)
Write-Host ("Staged {0} files, {1:N1} MB in {2}" -f $sum.Count, ($sum.Sum / 1MB), $StageDir)
if ($StageOnly) { return }

# --- ISCC
if (-not $Iscc) {
    $Iscc = @('C:\Program Files (x86)\Inno Setup 6\ISCC.exe', 'C:\Program Files\Inno Setup 6\ISCC.exe',
              'C:\Program Files\Inno Setup 7\ISCC.exe', 'C:\Program Files (x86)\Inno Setup 7\ISCC.exe',
              "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 7\ISCC.exe") |
            Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $Iscc) { throw 'Inno Setup not found. Install it with:  winget install --id JRSoftware.InnoSetup -e' }
Write-Host "ISCC: $Iscc"
$outDir = Join-Path $root 'installer\out'
New-Item -ItemType Directory -Force $outDir | Out-Null
$iss = Join-Path $root 'installer\lvdharness.iss'
$bytes = [IO.File]::ReadAllBytes($iss)   # Inno Setup wants UTF-8 with BOM for non-ASCII text
if (-not ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)) {
    [IO.File]::WriteAllBytes($iss, [byte[]](0xEF, 0xBB, 0xBF) + $bytes)
}
& $Iscc "/DAppVersion=$Version" "/DAppVersionFull=$VersionFull" "/DStageDir=$StageDir" "/DOutDir=$outDir" $iss | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'ISCC failed' }
$setup = Join-Path $outDir "lvdharness-$VersionFull-setup-x64.exe"
Write-Host "Installer: $setup"
if ($SkipTest) { return }

# --- smoke test: silent per-user install to a temp folder, CLI and app from the installation only, uninstall
function Wait-Proc($p, [int]$seconds, [string]$what) {
    if (-not $p.WaitForExit($seconds * 1000)) { $p.Kill(); throw "$what did not finish within $seconds s" }
}
$inst = Join-Path $env:TEMP 'lvdharness-install-test'
if (Test-Path $inst) { Remove-Item $inst -Recurse -Force }
$p = Start-Process $setup -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', "/DIR=`"$inst`"", "/LOG=`"$env:TEMP\lvdharness-install.log`"" -PassThru
Wait-Proc $p 300 'Installer'
if ($p.ExitCode -ne 0) { throw "Install failed: $($p.ExitCode)" }
$ok = $true
function Check([bool]$cond, [string]$msg) { if ($cond) { Write-Host "  ok   $msg" } else { Write-Host "  FAIL $msg"; $script:ok = $false } }
$app = Join-Path $inst 'lvdharness.exe'
$cli = Join-Path $inst 'lvdharness-cli.exe'
Check (Test-Path $app) 'lvdharness.exe installed'
Check (Test-Path (Join-Path $inst 'data\libraries\builtin\connectors\d38999.data.lua')) 'built-in library installed'
Check (Test-Path (Join-Path $inst 'THIRD-PARTY-NOTICES.txt')) 'THIRD-PARTY-NOTICES.txt installed'
Check (Test-Path (Join-Path $inst 'LICENSES\LGPL-3.0-only.txt')) 'LGPL text installed'
Check (Test-Path (Join-Path $inst 'LICENSES\GPL-3.0-only.txt')) 'GPL text installed (LGPL-3.0 section 4b)'
Check ((Select-String -Path (Join-Path $inst 'THIRD-PARTY-NOTICES.txt') -Pattern '^Qt \(qtgui\): ' | Measure-Object).Count -ge 10) 'attributions of the third-party code inside Qt listed'
Check (Test-Path (Join-Path $inst 'translations\qtbase_it.qm')) 'Qt Italian translations installed'
Check ((& $cli version) -match [regex]::Escape($VersionFull)) "lvdharness-cli version reports $VersionFull"
# The release build has no source-tree fallback: the library must be found next to the exe.
$env:LVDHARNESS_DATA = ''
$ea = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
$libOut = (& $cli lib test 2>&1 | Out-String).Trim()
$libExit = $LASTEXITCODE
$chk = (& $cli check (Join-Path $inst 'samples\demo\demo.lvdhp') 2>&1 | Out-String).Trim()
$chkExit = $LASTEXITCODE
$ErrorActionPreference = $ea
Check ($libExit -eq 0 -and $libOut -match '[1-9]\d* generator' -and $libOut -match '\b0 problem') "installed library self test ($($libOut -split "`n" | Select-Object -Last 1))"
Check ($chkExit -eq 0) "sample project checks clean ($($chk -split "`n" | Select-Object -Last 1))"
$png = Join-Path $env:TEMP 'lvdharness-smoke.png'
if (Test-Path $png) { Remove-Item $png }
$p = Start-Process $app -ArgumentList '--grab-window', "`"$png`"", '--quit-after-start', "`"$(Join-Path $inst 'samples\demo\demo.lvdhp')`"" -PassThru
Wait-Proc $p 120 'lvdharness.exe --grab-window'
Check ($p.ExitCode -eq 0 -and (Test-Path $png)) "app started with the sample and wrote a window image (exit code $($p.ExitCode))"
if (Test-Path $png) {
    Add-Type -AssemblyName System.Drawing
    $bmp = New-Object System.Drawing.Bitmap $png
    $colours = @{}
    for ($y = 0; $y -lt $bmp.Height; $y += 7) { for ($x = 0; $x -lt $bmp.Width; $x += 7) { $colours[$bmp.GetPixel($x, $y).ToArgb()] = 1 } }
    $bmp.Dispose()
    Check ($colours.Count -ge 20) "window image is not blank ($($colours.Count) distinct sampled colours)"
}
$unins = Get-ChildItem $inst -Filter 'unins*.exe' | Select-Object -First 1
$u = Start-Process $unins.FullName -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -PassThru
Wait-Proc $u 120 'Uninstaller'
Start-Sleep -Seconds 3
Check (-not (Test-Path $inst)) "uninstall exit code $($u.ExitCode); install folder removed"
if (-not $ok) { throw 'Smoke test failed' }
Write-Host 'Smoke test OK.'
