# Regenerate recompiled C and build c12.exe (MSVC + Ninja). -Region USA: the US release (disc_usa\, gen_usa\,
# build_usa\, c12_usa.exe); -Region RUS: the Russian one (disc_rus\, gen_rus\, build_rus\, c12_rus.exe).
param([switch]$NoRecomp, [string]$Config = "RelWithDebInfo", [ValidateSet("PAL", "USA", "RUS")][string]$Region = "PAL")
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$vs = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools"
if (-not $env:VSCMD_VER) {
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>&1 && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
    }
}
# the other releases: file-name suffix and boot executable on their disc
$other = @{ USA = @("_usa", "SCUS_946.66"); RUS = @("_rus", "SCES_034.26") }
$s = if ($other[$Region]) { $other[$Region][0] } else { "" }
$bdir = "$root\build$s"
if (-not $NoRecomp) {
    if ($s) {
        # PAL addresses -> this release's (the runtime's table and the recompiler's seeds)
        $exe = "$root\disc$s\$($other[$Region][1])"
        $re = "$root\re\$($Region.ToLower())"
        New-Item -ItemType Directory -Force $re | Out-Null
        python "$root\tools\region_map.py" "$root\disc\SCES_033.64" "$root\gen\main_map.txt" $exe "$re\map.json" "$root\runtime\region$s.inc"
        if ($LASTEXITCODE) { exit 1 }
        python "$root\tools\region_seeds.py" "$re\map.json" "$root\gen\main_map.txt" "$root\seeds_main.txt" "$root\seeds_main$s.txt" "$root\disc\SCES_033.64" $exe
        if ($LASTEXITCODE) { exit 1 }
    }
    python "$root\tools\recomp\recomp.py" "$root\recomp$s.json"; if ($LASTEXITCODE) { exit 1 }
}
$cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path "$bdir\build.ninja")) {
    & $cmake -S $root -B $bdir -G Ninja "-DCMAKE_BUILD_TYPE=$Config" -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl "-DC12_REGION=$Region" | Out-Host
    if ($LASTEXITCODE) { exit 1 }
}
& $cmake --build $bdir 2>&1 | Select-String -NotMatch '^\[\d+/\d+\] Building' | Out-Host
exit $LASTEXITCODE
