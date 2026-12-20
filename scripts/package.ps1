param(
    [string]$Version = "v1.6",
    [string]$BuildDir = "",
    [string]$OutDir = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$srcBuild = if ($BuildDir) { $BuildDir } else { Join-Path $repoRoot "build" }
$plugRoot = Join-Path $repoRoot "plugins"
$relDir   = if ($OutDir) { $OutDir } else { Join-Path $repoRoot "release" }

$winmmSrc = Join-Path $srcBuild "winmm.dll"
$mgrSrc   = Join-Path $srcBuild "plugins\mod_manager\plugin.dll"
if (-not (Test-Path -LiteralPath $winmmSrc) -or -not (Test-Path -LiteralPath $mgrSrc)) {
    throw "Build outputs not found in $srcBuild. Run .\scripts\build.ps1 first."
}

New-Item -ItemType Directory -Path $relDir -Force | Out-Null
$stageDir = Join-Path $relDir ("_stage_" + $Version)
if (Test-Path -LiteralPath $stageDir) { Remove-Item -LiteralPath $stageDir -Recurse -Force }
New-Item -ItemType Directory -Path (Join-Path $stageDir "YsX PN Mod\mods\mod_manager") -Force | Out-Null

Copy-Item -LiteralPath $winmmSrc -Destination (Join-Path $stageDir "winmm.dll") -Force
Copy-Item -LiteralPath $mgrSrc -Destination (Join-Path $stageDir "YsX PN Mod\mods\mod_manager\plugin.dll") -Force
$mgrIni = Join-Path $plugRoot "mod_manager\mod.ini"
if (Test-Path -LiteralPath $mgrIni) {
    Copy-Item -LiteralPath $mgrIni -Destination (Join-Path $stageDir "YsX PN Mod\mods\mod_manager\mod.ini") -Force
}

$cfgLines = @("mod_manager=1")
$builtPlugins = Join-Path $srcBuild "plugins"
Get-ChildItem -LiteralPath $builtPlugins -Directory | Where-Object { $_.Name -ine "mod_manager" } | Sort-Object Name | ForEach-Object {
    $dll = Join-Path $_.FullName "plugin.dll"
    if (-not (Test-Path -LiteralPath $dll)) { return }
    $dstDir = Join-Path $stageDir ("YsX PN Mod\mods\" + $_.Name)
    New-Item -ItemType Directory -Path $dstDir -Force | Out-Null
    Copy-Item -LiteralPath $dll -Destination (Join-Path $dstDir "plugin.dll") -Force
    $srcMetaDir = Join-Path $plugRoot $_.Name
    foreach ($cfgName in @("mod.ini", "config.ini")) {
        $cfgSrc = Join-Path $srcMetaDir $cfgName
        if (Test-Path -LiteralPath $cfgSrc) {
            Copy-Item -LiteralPath $cfgSrc -Destination (Join-Path $dstDir $cfgName) -Force
        }
    }
    $cfgLines += "$($_.Name)=0"
}

Set-Content -LiteralPath (Join-Path $stageDir "YsX PN Mod\mods.cfg") -Value ($cfgLines -join "`r`n") -Encoding UTF8

$zipPath = Join-Path $relDir "YsX_PN_Mod_Manager_$Version.zip"
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
Compress-Archive -Path (Join-Path $stageDir "*") -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item -LiteralPath $stageDir -Recurse -Force

Write-Host "[DONE] Packaged release archive -> $zipPath" -ForegroundColor Green
