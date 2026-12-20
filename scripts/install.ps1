param(
    [Parameter(Mandatory = $true)]
    [string]$GameDir,
    [string]$BuildDir = "",
    [switch]$CoreOnly
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$srcBuild = if ($BuildDir) { $BuildDir } else { Join-Path $repoRoot "build" }
$plugRoot = Join-Path $repoRoot "plugins"

if (-not (Test-Path -LiteralPath (Join-Path $GameDir "ysx_pn.exe"))) {
    throw "ysx_pn.exe not found in GameDir: $GameDir"
}

$running = Get-Process -Name "ysx_pn" -ErrorAction SilentlyContinue
if ($running) {
    throw "ysx_pn.exe is currently running. Please close the game before installing."
}

$winmmSrc = Join-Path $srcBuild "winmm.dll"
$mgrSrc   = Join-Path $srcBuild "plugins\mod_manager\plugin.dll"
if (-not (Test-Path -LiteralPath $winmmSrc) -or -not (Test-Path -LiteralPath $mgrSrc)) {
    throw "Build outputs not found in $srcBuild. Run .\scripts\build.ps1 first."
}

Copy-Item -LiteralPath $winmmSrc -Destination (Join-Path $GameDir "winmm.dll") -Force
Write-Host "  [OK] Deployed winmm.dll" -ForegroundColor Green

$mgrDstDir = Join-Path $GameDir "YsX PN Mod\mods\mod_manager"
New-Item -ItemType Directory -Path $mgrDstDir -Force | Out-Null
Copy-Item -LiteralPath $mgrSrc -Destination (Join-Path $mgrDstDir "plugin.dll") -Force
$mgrIni = Join-Path $plugRoot "mod_manager\mod.ini"
if (Test-Path -LiteralPath $mgrIni) {
    Copy-Item -LiteralPath $mgrIni -Destination (Join-Path $mgrDstDir "mod.ini") -Force
}
Write-Host "  [OK] Deployed YsX PN Mod\mods\mod_manager" -ForegroundColor Green

if (-not $CoreOnly) {
    $builtPlugins = Join-Path $srcBuild "plugins"
    Get-ChildItem -LiteralPath $builtPlugins -Directory | Where-Object { $_.Name -ine "mod_manager" } | ForEach-Object {
        $dll = Join-Path $_.FullName "plugin.dll"
        if (-not (Test-Path -LiteralPath $dll)) { return }
        $dstDir = Join-Path $GameDir ("YsX PN Mod\mods\" + $_.Name)
        New-Item -ItemType Directory -Path $dstDir -Force | Out-Null
        Copy-Item -LiteralPath $dll -Destination (Join-Path $dstDir "plugin.dll") -Force
        $srcMetaDir = Join-Path $plugRoot $_.Name
        foreach ($cfgName in @("mod.ini", "config.ini")) {
            $cfgSrc = Join-Path $srcMetaDir $cfgName
            $cfgDst = Join-Path $dstDir $cfgName
            if ((Test-Path -LiteralPath $cfgSrc) -and ($cfgName -eq "mod.ini" -or -not (Test-Path -LiteralPath $cfgDst))) {
                Copy-Item -LiteralPath $cfgSrc -Destination $cfgDst -Force
            }
        }
        Write-Host "  [OK] Deployed YsX PN Mod\mods\$($_.Name)" -ForegroundColor Green
    }
}

Write-Host "[DONE] Installation complete -> $GameDir" -ForegroundColor Cyan
