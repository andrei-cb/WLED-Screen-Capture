<#
.SYNOPSIS
    Builds WLED Screen Capture and collects the runnable files in .\dist.

.EXAMPLE
    .\build.ps1                 # configure, build (Release), run self-tests, copy to .\dist
.EXAMPLE
    .\build.ps1 build -Config Debug
.EXAMPLE
    .\build.ps1 clean           # remove .\build and .\dist only, no build
.EXAMPLE
    .\build.ps1 clean -All      # also remove downloaded .\third_party dependencies
#>
param(
    [ValidateSet('build', 'clean')]
    [string]$Action = 'build',

    [ValidateSet('Release', 'Debug', 'RelWithDebInfo', 'MinSizeRel')]
    [string]$Config = 'Release',

    [switch]$SkipTests,
    [switch]$All
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$buildDir = Join-Path $root 'build'
$distDir = Join-Path $root 'dist'
$thirdPartyDir = Join-Path $root 'third_party'

function Remove-Dir([string]$path) {
    if (Test-Path $path) {
        Write-Host "Removing $path"
        try {
            Remove-Item -Recurse -Force $path
        } catch {
            throw "Could not remove $path - a file is in use (is WLEDScreenCap.exe or a compiler still running?). $($_.Exception.Message)"
        }
    }
}

# Prefer the CMake that ships with Visual Studio (it knows the installed VS generator), then PATH.
function Find-Tool([string]$name) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vs) {
            $candidate = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\$name.exe"
            if (Test-Path $candidate) { return $candidate }
        }
    }
    $command = Get-Command $name -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    throw "$name not found. Install Visual Studio with the 'Desktop development with C++' workload."
}

function Invoke-Checked([string]$exe, [string[]]$arguments) {
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$(Split-Path $exe -Leaf) failed with exit code $LASTEXITCODE" }
}

if ($Action -eq 'clean') {
    Remove-Dir $buildDir
    Remove-Dir $distDir
    if ($All) { Remove-Dir $thirdPartyDir }
    Write-Host 'Clean done.'
    return
}

$cmake = Find-Tool 'cmake'
$ctest = Find-Tool 'ctest'

Push-Location $root # presets are read from the current directory
try {
    Write-Host "== Configure" -ForegroundColor Cyan
    Invoke-Checked $cmake @('--preset', 'vs')
} finally {
    Pop-Location
}

Write-Host "== Build ($Config)" -ForegroundColor Cyan
Invoke-Checked $cmake @('--build', $buildDir, '--config', $Config, '--parallel', '--', '/nologo', '/v:minimal')

if (-not $SkipTests) {
    Write-Host "== Self-tests" -ForegroundColor Cyan
    Invoke-Checked $ctest @('--test-dir', $buildDir, '-C', $Config, '--output-on-failure')
}

Write-Host "== Collect into dist" -ForegroundColor Cyan
Remove-Dir $distDir
Invoke-Checked $cmake @('--install', $buildDir, '--config', $Config, '--prefix', $distDir)

Write-Host ''
Write-Host "Done. Files in ${distDir}:" -ForegroundColor Green
Get-ChildItem $distDir | ForEach-Object { '  {0,-26} {1,10:N0} KB' -f $_.Name, ($_.Length / 1KB) }
