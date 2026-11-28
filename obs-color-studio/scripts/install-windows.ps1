$ErrorActionPreference = 'Stop'
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Run this script in an Administrator PowerShell window.'
}
if (Get-Process obs64 -ErrorAction SilentlyContinue) { throw 'Close OBS before installing.' }
$project = Split-Path -Parent $PSScriptRoot
$obsRoot = Join-Path $env:ProgramFiles 'obs-studio'
if (!(Test-Path "$obsRoot/bin/64bit/obs64.exe")) { throw 'OBS installation not found.' }
$payloads = @(
  @('obs-plugins/64bit/obs-color-studio.dll', 'obs-plugins/64bit/obs-color-studio.dll'),
  @('data/obs-plugins/obs-color-studio/identity.effect', 'data/obs-plugins/obs-color-studio/identity.effect')
)
foreach ($pair in $payloads) {
  if (!(Test-Path -LiteralPath "$project/dist/$($pair[0])")) { throw 'Build the prototype first.' }
}
foreach ($pair in $payloads) {
  $sourceFile = Join-Path "$project/dist" $pair[0]
  $targetFile = Join-Path $obsRoot $pair[1]
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $targetFile) | Out-Null
  Copy-Item -LiteralPath $sourceFile -Destination $targetFile -Force
  if ((Get-FileHash $sourceFile).Hash -ne (Get-FileHash $targetFile).Hash) { throw "Verification failed: $targetFile" }
}
Write-Output 'Color Studio prototype installed and verified.'
