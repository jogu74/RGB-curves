param([string]$DependencyRoot = (Join-Path $PSScriptRoot '../../third_party'))
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$command = Get-Command cmake -ErrorAction SilentlyContinue
$cmake = if ($command) { $command.Source } else { 'C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe' }
if (!(Test-Path -LiteralPath $cmake)) { throw 'CMake not found. Add cmake.exe to PATH.' }
& $cmake -S $project -B "$project/build" -A x64 "-DDEPENDENCY_ROOT=$DependencyRoot"
if ($LASTEXITCODE) { throw 'Configuration failed' }
& $cmake --build "$project/build" --config RelWithDebInfo
if ($LASTEXITCODE) { throw 'Build failed' }
& $cmake --install "$project/build" --config RelWithDebInfo --prefix "$project/dist"
if ($LASTEXITCODE) { throw 'Packaging failed' }
