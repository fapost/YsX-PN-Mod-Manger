# Prepare a new private staging tree before either installation or packaging.
param([string]$StageDir, [string]$SrcBuild, [string]$ContentBase, [switch]$CoreOnly)
$ErrorActionPreference = "Stop"
$plugRoot = Join-Path (Split-Path -Parent $PSScriptRoot) "plugins"
if (-not $StageDir -or (Test-Path -LiteralPath $StageDir)) { throw "Staging requires a fresh directory" }
$winmmSrc = Join-Path $srcBuild "winmm.dll"
$mgrSrc   = Join-Path $srcBuild "plugins\mod_manager\plugin.dll"
if (-not (Test-Path -LiteralPath $winmmSrc) -or -not (Test-Path -LiteralPath $mgrSrc)) {
    throw "Build outputs not found in $srcBuild. Run .\scripts\build.ps1 first."
}

foreach ($service in @("core_character","core_content","core_lang","core_system","core_ui","core_world","save_core")) {
    if (-not (Test-Path -LiteralPath (Join-Path $srcBuild "plugins\$service\plugin.dll"))) {
        throw "Missing service $service"
    }
}
New-Item -ItemType Directory -Path (Join-Path $stageDir "YsX PN Mod\mods\mod_manager") -Force | Out-Null

Copy-Item -LiteralPath $winmmSrc -Destination (Join-Path $stageDir "winmm.dll") -Force
Copy-Item -LiteralPath $mgrSrc -Destination (Join-Path $stageDir "YsX PN Mod\mods\mod_manager\plugin.dll") -Force
$mgrIni = Join-Path $plugRoot "mod_manager\mod.ini"
if (-not (Test-Path -LiteralPath $mgrIni -PathType Leaf)) { throw "Missing manager manifest" }
Copy-Item -LiteralPath $mgrIni -Destination (Join-Path $stageDir "YsX PN Mod\mods\mod_manager\mod.ini") -Force

$configDir = Join-Path $stageDir "YsX PN Mod\config"
New-Item -ItemType Directory -Path $configDir -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $PSScriptRoot "resource_trace.ini") -Destination $configDir
$cfgLines = @("mod_manager=1")
$builtPlugins = Join-Path $srcBuild "plugins"
Get-ChildItem -LiteralPath $builtPlugins -Directory | Where-Object { $_.Name -notin @("mod_manager","mod_test_arena","whitecat_ys9","whitecat_reward") } | Sort-Object Name | ForEach-Object {
    $dll = Join-Path $_.FullName "plugin.dll"
    if (-not (Test-Path -LiteralPath $dll)) { return }
    $id = $_.Name -replace '^core_(ui|lang|content|character|world|system)$','$1_core'
    $folder = if ($id -match '^(ui|lang|content|character|world|save|system)_core$') { "core_mod" } else { "mods" }
    if ($CoreOnly -and $folder -ne "core_mod") { return }
    if (-not (Test-Path -LiteralPath (Join-Path $plugRoot "$($_.Name)\plugin.cpp") -PathType Leaf)) {
        throw "Stale build directory without plugin source: $($_.Name)"
    }
    $dstDir = Join-Path $stageDir ("YsX PN Mod\$folder\" + $id)
    New-Item -ItemType Directory -Path $dstDir -Force | Out-Null
    Copy-Item -LiteralPath $dll -Destination (Join-Path $dstDir "plugin.dll") -Force
    $srcMetaDir = Join-Path $plugRoot $_.Name
    if (-not (Test-Path -LiteralPath (Join-Path $srcMetaDir "mod.ini") -PathType Leaf)) {
        throw "Missing manifest for $id"
    }
    if ($_.Name -eq "core_content" -and $ContentBase) {
        Copy-Item -LiteralPath $ContentBase -Destination (Join-Path $dstDir "base") -Recurse -Force
    }
    $enableByDefault = ($folder -eq "core_mod")
    foreach ($cfgName in @("mod.ini", "config.ini", "character.ini", "lang.ini", "content.ini", "bindings.ini", "animation_bindings.ini", "world_patch.ini", "systems.ini", "dialogue.ini", "words.ini", "translation.ini")) {
        $cfgSrc = Join-Path $srcMetaDir $cfgName
        if (Test-Path -LiteralPath $cfgSrc) {
            Copy-Item -LiteralPath $cfgSrc -Destination (Join-Path $dstDir $cfgName) -Force
            if ($cfgName -ieq "mod.ini") {
                $iniRaw = Get-Content -LiteralPath $cfgSrc -Raw -Encoding UTF8
                if ($iniRaw -match '(?mi)^\s*(type|role)\s*=\s*service\s*$' -or
                    $iniRaw -match '(?mi)^\s*default_enabled\s*=\s*(1|true)\s*$') {
                    $enableByDefault = $true
                }
            }
        }
    }
    $locales = Join-Path $srcMetaDir "locales"
    if (Test-Path -LiteralPath $locales -PathType Container) {
        $localeOut = Join-Path $dstDir "locales"
        New-Item -ItemType Directory -Path $localeOut -Force | Out-Null
        Get-ChildItem -LiteralPath $locales -Filter "*.ini" -File | ForEach-Object {
            if ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Linked locale" }
            Copy-Item -LiteralPath $_.FullName -Destination $localeOut -Force
        }
    }
    # Only copy package-local assets explicitly referenced by content.ini.
    $manifest = Join-Path $srcMetaDir "content.ini"
    if (Test-Path -LiteralPath $manifest) {
        foreach ($line in Get-Content -LiteralPath $manifest -Encoding UTF8) {
            if ($line -notmatch '^(bgm|sfx|icon)\.[a-z0-9_.-]+=(.*)$') { continue }
            $kind = $Matches[1]
            $rel = $Matches[2]
            $extensions = if ($kind -eq 'icon') { '.png','.dds' } else { '.wav','.ogg' }
            if ($rel -match '[\\:]|(^|/)(\.{1,2}|)(/|$)|[. ]/' -or [IO.Path]::GetExtension($rel) -notin $extensions) {
                throw "Invalid media reference $line"
            }
            $asset = $srcMetaDir
            foreach ($piece in $rel.Split('/')) {
                $asset = Join-Path $asset $piece
                if ((Get-Item -LiteralPath $asset).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                    throw "Linked media asset $rel"
                }
            }
            if (!(Test-Path -LiteralPath $asset -PathType Leaf)) { throw "Missing media file $rel" }
            $outFile = Join-Path $dstDir $rel
            New-Item -ItemType Directory -Path (Split-Path -Parent $outFile) -Force | Out-Null
            Copy-Item -LiteralPath $asset -Destination $outFile -Force
        }
    }
    $cfgLines += "$id=$(if ($enableByDefault) { 1 } else { 0 })"
}

Set-Content -LiteralPath (Join-Path $stageDir "YsX PN Mod\mods.cfg") -Value ($cfgLines -join "`r`n") -Encoding UTF8
