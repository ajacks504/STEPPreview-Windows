# Builds STEPPreview (Release) with MSVC and Ninja.
param(
  [switch]$Clean,
  [switch]$Installer,
  [switch]$Viewer
)
$ErrorActionPreference = 'Stop'
$root  = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build'
if ($Installer) { throw 'Use the thumbnail-only registration commands in README.md.' }

# --- locate tools
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path -LiteralPath $vswhere)) {
  throw 'Visual Studio Build Tools with Desktop development with C++ are required.'
}
$vsPath  = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Visual Studio C++ Build Tools not found.' }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
$ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
  $cmake = Join-Path $root 'deps\build-tools\cmake\data\bin\cmake.exe'
  if (-not (Test-Path -LiteralPath $cmake)) {
    $cmake = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
  }
}
if (-not $ninja) {
  $ninja = Join-Path $root 'deps\build-tools\bin\ninja.exe'
  if (-not (Test-Path -LiteralPath $ninja)) {
    $ninja = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
  }
}
if (-not (Test-Path -LiteralPath $cmake) -or -not (Test-Path -LiteralPath $ninja)) {
  throw 'CMake and Ninja are required. See README.md for workspace-local installation.'
}

# --- import the MSVC developer environment into this PowerShell session
cmd /d /c "call `"$vcvars`" >nul && set" | ForEach-Object {
  if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2]) }
}
if ($LASTEXITCODE -ne 0 -or -not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
  throw 'Could not initialize the x64 MSVC environment.'
}

if ($Clean -and (Test-Path -LiteralPath $build)) {
  $resolved = (Resolve-Path -LiteralPath $build).ProviderPath
  if ($resolved -ne $build -or (Get-Item -LiteralPath $build).Attributes -band [IO.FileAttributes]::ReparsePoint) {
    throw 'The build folder must be a regular directory inside STEPPreview.'
  }
  Remove-Item -LiteralPath $resolved -Recurse -Force
}

$viewerOption = if ($Viewer) { 'ON' } else { 'OFF' }
& $cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_MAKE_PROGRAM=$ninja" "-DSTEPPREVIEW_BUILD_VIEWER=$viewerOption"
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
& $cmake --build $build --config Release
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

# --- MSVC runtime next to the binaries (app-local deployment)
$redist = Get-ChildItem (Join-Path $vsPath 'VC\Redist\MSVC') -Directory | Where-Object { $_.Name -match '^\d' } |
          Sort-Object Name -Descending | Select-Object -First 1
$crt = Get-ChildItem (Join-Path $redist.FullName 'x64') -Directory -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
Copy-Item (Join-Path $crt.FullName '*.dll') (Join-Path $build 'out') -Force

Write-Host "`nBuild OK -> $build\out" -ForegroundColor Green
