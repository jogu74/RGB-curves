param([string]$ObsRoot = "$env:ProgramFiles/obs-studio", [switch]$Trial)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$previousPath = $env:PATH
$previousPlatformPath = $env:QT_QPA_PLATFORM_PLUGIN_PATH
try {
  $env:PATH = "$ObsRoot/bin/64bit;" + $previousPath
  $env:QT_QPA_PLATFORM_PLUGIN_PATH = "$ObsRoot/bin/64bit/platforms"
  Push-Location "$ObsRoot/bin/64bit"
  try {
    $build = if ($Trial) { "$project/build/trial/RelWithDebInfo" } else { "$project/build/RelWithDebInfo" }
    $arguments = @($ObsRoot, "$build/obs-color-studio.dll", "$project/data")
    if ($Trial) { $arguments += 'trial' }
    & "$build/color-studio-render-tests.exe" @arguments
    if ($LASTEXITCODE) { throw "GPU render tests failed: $LASTEXITCODE" }
    if ($Trial) {
      $arguments[-1] = 'expired-trial'
      & "$build/color-studio-render-tests.exe" @arguments
      if ($LASTEXITCODE) { throw "Trial expiration tests failed: $LASTEXITCODE" }
    }
  } finally { Pop-Location }
} finally {
  $env:PATH = $previousPath
  $env:QT_QPA_PLATFORM_PLUGIN_PATH = $previousPlatformPath
}
