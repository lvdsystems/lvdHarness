# SPDX-License-Identifier: Apache-2.0
<#
.SYNOPSIS
  Refreshes the Italian catalogue i18n/lvdharness_it.ts from every tr() in the sources and checks it (UI-04).

.DESCRIPTION
  1. lupdate over src/ and cli/ (the whole tree, so that classes in "namespace lvd::app" get their full
     context names), relative locations.
  2. Reports the number of messages and of unfinished ones.
  3. lrelease into a temporary file to prove the catalogue compiles.
  The build embeds the compiled catalogue (qt_add_translations in src/app/CMakeLists.txt): rebuild afterwards.
  Translate new messages (type="unfinished") with Qt Linguist or by hand, keeping %1 and %n placeholders.
#>
[CmdletBinding()]
param(
    [string]$QtBin = 'C:\Qt\6.11.1\msvc2022_64\bin',
    [switch]$FailOnUnfinished
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$ts = Join-Path $root 'i18n\lvdharness_it.ts'
Push-Location $root
try {
    & (Join-Path $QtBin 'lupdate.exe') 'src' 'cli' -locations relative -target-language it -ts $ts | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'lupdate failed' }
    $text = [IO.File]::ReadAllText($ts)
    $total = ([regex]::Matches($text, '<message')).Count
    $unfinished = ([regex]::Matches($text, 'type="unfinished"')).Count
    Write-Host ("lvdharness_it.ts: {0} messages, {1} unfinished" -f $total, $unfinished)
    $qm = Join-Path ([IO.Path]::GetTempPath()) 'lvdharness_it_check.qm'
    & (Join-Path $QtBin 'lrelease.exe') $ts -qm $qm | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'lrelease failed' }
    if ($FailOnUnfinished -and $unfinished -gt 0) { throw "$unfinished unfinished translations" }
} finally {
    Pop-Location
}
