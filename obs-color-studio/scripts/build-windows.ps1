param(
  [string]$DependencyRoot = (Join-Path $PSScriptRoot '../../third_party'),
  [switch]$Trial
)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$buildDir = if ($Trial) { "$project/build/trial" } else { "$project/build" }
$stageDir = if ($Trial) { "$project/build/trial-stage" } else { "$project/dist" }
$edition = if ($Trial) { 'ON' } else { 'OFF' }
$command = Get-Command cmake -ErrorAction SilentlyContinue
$cmake = if ($command) { $command.Source } else { 'C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe' }
if (!(Test-Path -LiteralPath $cmake)) { throw 'CMake not found. Add cmake.exe to PATH.' }
& $cmake -S $project -B $buildDir -A x64 "-DDEPENDENCY_ROOT=$DependencyRoot" "-DCOLOR_STUDIO_TRIAL=$edition"
if ($LASTEXITCODE) { throw 'Configuration failed' }
& $cmake --build $buildDir --config RelWithDebInfo
if ($LASTEXITCODE) { throw 'Build failed' }
& $cmake --install $buildDir --config RelWithDebInfo --prefix $stageDir
if ($LASTEXITCODE) { throw 'Packaging failed' }
