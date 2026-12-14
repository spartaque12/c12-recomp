# Pack a release zip: the three exes, recomplauncher.json at the top (RecompLauncher reads it there), the mods and the
# docs. Never game data, and never a c12.ini, saves or states: an update unpacks over the player's folder.
#   powershell -File tools\package_release.ps1 -Version 1.2.0     ->  dist\C12Recomp-v1.2.0-Windows-x64.zip
param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot
$name = "C12Recomp-v$($Version.TrimStart('v'))-Windows-x64"
$stage = "$root\dist\$name"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force "$stage\mods" | Out-Null

$exes = [ordered]@{ "c12.exe" = ""; "c12_usa.exe" = " -Region USA"; "c12_rus.exe" = " -Region RUS" }
foreach ($f in $exes.Keys) {
    if (Test-Path "$root\$f") { Copy-Item "$root\$f" $stage } else { Write-Warning "$f not built: build.ps1$($exes[$f])" }
}
if (-not ($exes.Keys | Where-Object { Test-Path "$stage\$_" })) { throw "no exe to pack" }
foreach ($f in "recomplauncher.json", "c12.ini.example", "README.md", "LICENSE") { Copy-Item "$root\$f" $stage }
Copy-Item "$root\third_party\SDL3\lib\SDL3.dll" $stage   # controllers; the exes don't start without it
# the shipped mods only: not example_mod.dll or the VR test runtime that also sit in mods\
foreach ($f in "first_person.dll", "vr.dll", "openxr_loader.dll") {
    if (Test-Path "$root\mods\$f") { Copy-Item "$root\mods\$f" "$stage\mods" } else { Write-Warning "mods\$f missing" }
}

# the manifest must parse, or the launcher skips it whole
Get-Content "$root\recomplauncher.json" -Raw | ConvertFrom-Json | Out-Null

$zip = "$root\dist\$name.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path "$stage\*" -DestinationPath $zip
Remove-Item -Recurse -Force $stage
Write-Host "$zip"
