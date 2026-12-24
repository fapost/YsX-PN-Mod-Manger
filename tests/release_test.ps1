param([string]$BuildDir = "", [string]$Python = "python")
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
if (!$BuildDir) { $BuildDir = Join-Path $repo "build" }
$tempRoot = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).Path.TrimEnd('\')
$job = Join-Path $tempRoot ("ysx-release-" + [guid]::NewGuid().ToString("N"))
New-Item -Path $job -ItemType Directory | Out-Null
function Assert-Release([bool]$Test,[string]$Message) {
    if (!$Test) { throw $Message }
}
function Get-TreeStamp([string]$Root) {
    $rows = foreach ($file in Get-ChildItem -LiteralPath $Root -Recurse -File | Sort-Object FullName) {
        $file.FullName.Substring($Root.Length) + ":" + (Get-FileHash -LiteralPath $file.FullName).Hash
    }
    return ($rows -join ";")
}
try {
    & $Python "$PSScriptRoot\public_offline.py"
    Assert-Release ($LASTEXITCODE -eq 0) "public samples"
    $game = Join-Path $job "empty game"
    $bin = Join-Path $job "build"
    New-Item -Path $game -ItemType Directory | Out-Null
    New-Item -Path "$game\ysx_pn.exe" -ItemType File | Out-Null
    foreach ($file in Get-ChildItem -LiteralPath $BuildDir -Filter *.dll -File -Recurse) {
        $to = Join-Path $bin $file.FullName.Substring((Resolve-Path -LiteralPath $BuildDir).Path.Length+1)
        New-Item -ItemType Directory -Path (Split-Path -Parent $to) -Force | Out-Null
        Copy-Item -LiteralPath $file.FullName -Destination $to
    }
    $install = Join-Path $repo "scripts\install.ps1"
    $package = Join-Path $repo "scripts\package.ps1"
    $base = "$game\YsX PN Mod"
    & $install -GameDir $game -BuildDir $bin -CoreOnly
    Assert-Release ((Get-ChildItem -LiteralPath "$base\core_mod" -Directory).Count -eq 7) "missing service"
    Assert-Release (!(Test-Path "$base\mods\photo_mode")) "core-only included extras"
    & $install -GameDir $game -BuildDir $bin
    $cfg = "$base\mods.cfg"
    $flags = [IO.File]::ReadAllText($cfg)
    foreach ($key in @("god_mode","one_hit_999999")) {
        Assert-Release ($flags.Contains("$key=0") -and (Test-Path "$base\mods\$key\mod.ini")) "missing $key"
    }
    [IO.File]::WriteAllText($cfg,$flags.Replace("god_mode=0","god_mode=1")+"custom=0")
    [IO.File]::WriteAllText("$base\config\resource_trace.ini","local")
    New-Item -Path "$base\saves" -ItemType Directory | Out-Null
    [IO.File]::WriteAllText("$base\saves\test.modsave","keep")
    $prior = Get-TreeStamp $game
    & $install -GameDir $game -BuildDir $bin
    Assert-Release ((Get-TreeStamp $game) -eq $prior) "reinstall changed overrides"
    & $package -Version smoke -BuildDir $bin -OutDir $job
    & $package -Version smoke -BuildDir $bin -OutDir $job
    $zip = "$job\YsX_PN_Mod_Manager_smoke.zip"
    $sha = (Get-FileHash -LiteralPath $zip).Hash
    Expand-Archive -LiteralPath $zip -DestinationPath "$job\clean"
    & $Python "$repo\scripts\verify.py" --game-dir "$job\clean" --build-dir $bin --mode core
    Assert-Release ($LASTEXITCODE -eq 0) "clean archive verification"
    # Release input validation must precede any installation writes.
    $missing = "$bin\plugins\core_world\plugin.dll"
    [IO.File]::Move($missing,"$job\held.dll")
    [IO.File]::WriteAllText("$bin\winmm.dll","candidate")
    foreach ($step in @("install","pack")) {
        $failed=$false
        try {
            if ($step -eq "install") { & $install -GameDir $game -BuildDir $bin }
            else { & $package -Version smoke -BuildDir $bin -OutDir $job }
        } catch { $failed=$_.Exception.Message -like "*Missing service core_world*" }
        Assert-Release $failed "expected missing world service"
    }
    Assert-Release ((Get-TreeStamp $game) -eq $prior -and (Get-FileHash -LiteralPath $zip).Hash -eq $sha) "preflight overwrote files"
    [IO.File]::Move("$job\held.dll",$missing)
    # The proxy is committed last. Lock it after changing a preceding file.
    [IO.File]::WriteAllText("$bin\plugins\core_ui\plugin.dll","pending")
    $locked=[IO.File]::Open("$game\winmm.dll",'Open','Read','Read')
    try {
        $failed=$false
        try { & $install -GameDir $game -BuildDir $bin } catch { $failed=$_.Exception.Message -like "*Replace*" }
        Assert-Release $failed "expected blocked commit"
    } finally { $locked.Dispose() }
    Assert-Release ((Get-TreeStamp $game) -eq $prior) "rollback mismatch"
    Write-Host "PASS core-only, clean install, reinstall, archive, missing service and late rollback"
} finally {
    if ((Split-Path -Parent (Resolve-Path -LiteralPath $job).Path) -eq $tempRoot) {
        Remove-Item -LiteralPath $job -Recurse -Force
    }
}
