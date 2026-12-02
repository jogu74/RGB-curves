param([string]$Compiler, [switch]$Trial)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$Compiler) {
  $Compiler = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
}
if (!$Compiler) {
  $Compiler = @(
    (Join-Path $env:LOCALAPPDATA 'Programs/Inno Setup 6/ISCC.exe')
    (Join-Path $env:USERPROFILE 'AppData/Local/Programs/Inno Setup 6/ISCC.exe')
    (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe')
    (Join-Path $env:ProgramFiles 'Inno Setup 6/ISCC.exe')
  ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (!$Compiler -or !(Test-Path -LiteralPath $Compiler -PathType Leaf)) {
  throw 'Inno Setup 6 compiler not found. Pass the path to ISCC.exe with -Compiler.'
}

$cmake = Get-Content -LiteralPath (Join-Path $project 'CMakeLists.txt') -Raw
$version = [regex]::Match($cmake, 'project\(obs-color-studio\s+VERSION\s+(\d+\.\d+(?:\.\d+)?)')
if (!$version.Success) { throw 'Color Studio version not found in CMakeLists.txt.' }
$versionNumber = $version.Groups[1].Value

& (Join-Path $PSScriptRoot 'build-windows.ps1') -Trial:$Trial
$definitions = @("/DAppVersion=$versionNumber")
if ($Trial) { $definitions += '/DTrialEdition=1' }
& $Compiler @definitions (Join-Path $project 'installer/Color-Studio.iss')
if ($LASTEXITCODE) { throw 'Inno Setup compilation failed.' }

$suffix = if ($Trial) { '-Trial' } else { '' }
$path = Join-Path $project "dist/Color-Studio-${versionNumber}${suffix}-Windows-x64-Setup.exe"
Get-Item -LiteralPath $path
