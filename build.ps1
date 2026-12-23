param(
    [switch]$Preview,
    [string]$Zig = "",
    [string]$OutDir = ""
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Zig) {
    $local = Join-Path $root 'work\tools\zig\zig.exe'
    if (Test-Path -LiteralPath $local) { $Zig = $local }
    else { $Zig = 'zig' }
}
if (-not $OutDir) {
    $OutDir = if ($Preview) { Join-Path $root 'work\build' } else { Join-Path $root 'dist' }
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$name = if ($Preview) { 'MouseMeterPreview.exe' } else { 'MouseMeter.exe' }
$out = Join-Path $OutDir $name

$env:ZIG_GLOBAL_CACHE_DIR = Join-Path $root 'work\tools\zig-cache-global'
$env:ZIG_LOCAL_CACHE_DIR = Join-Path $root 'work\tools\zig-cache-local'
New-Item -ItemType Directory -Force -Path $env:ZIG_GLOBAL_CACHE_DIR, $env:ZIG_LOCAL_CACHE_DIR | Out-Null

$src = Join-Path $PSScriptRoot 'src\main.cpp'
$rc = Join-Path $PSScriptRoot 'assets\app.rc'
$zargs = @(
    'c++', '-std=c++17', '-Os', '-municode', '-Wl,--subsystem,windows',
    '-fno-exceptions', '-fno-rtti', '-ffunction-sections', '-fdata-sections',
    '-Wl,--gc-sections', '-DUNICODE', '-D_UNICODE', '-I.',
    $src, $rc, '-o', $out,
    '-static', '-s', '-lsetupapi', '-lhid',
    '-lshell32', '-ladvapi32', '-lgdi32', '-luser32', '-lcomctl32',
    '-lgdiplus', '-lole32'
)
if ($Preview) { $zargs = @($zargs[0], '-DPREVIEW_STATES') + $zargs[1..($zargs.Count - 1)] }
& $Zig @zargs
if ($LASTEXITCODE -ne 0) { throw "MouseMeter build failed ($LASTEXITCODE)" }
Get-Item -LiteralPath $out | Select-Object FullName, Length
