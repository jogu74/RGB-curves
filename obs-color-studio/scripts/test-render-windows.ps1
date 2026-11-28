param([string]$ObsRoot = "$env:ProgramFiles/obs-studio")
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$previousPath = $env:PATH
$previousPlatformPath = $env:QT_QPA_PLATFORM_PLUGIN_PATH
try {
  $env:PATH = "$ObsRoot/bin/64bit;" + $previousPath
  $env:QT_QPA_PLATFORM_PLUGIN_PATH = "$ObsRoot/bin/64bit/platforms"
  Push-Location "$ObsRoot/bin/64bit"
  try {
    & "$project/build/RelWithDebInfo/color-studio-render-tests.exe" $ObsRoot "$project/build/RelWithDebInfo/obs-color-studio.dll" "$project/data"
    if ($LASTEXITCODE) { throw "GPU render tests failed: $LASTEXITCODE" }
  } finally { Pop-Location }
} finally {
  $env:PATH = $previousPath
  $env:QT_QPA_PLATFORM_PLUGIN_PATH = $previousPlatformPath
}
