param(
    [Parameter(Mandatory = $true)]
    [string]$GameDir,
    [string]$BuildDir = "",
    [switch]$CoreOnly
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$srcBuild = if ($BuildDir) { $BuildDir } else { Join-Path $repoRoot "build" }

if (-not (Test-Path -LiteralPath (Join-Path $GameDir "ysx_pn.exe"))) {
    throw "ysx_pn.exe not found in GameDir: $GameDir"
}

$running = Get-Process -Name "ysx_pn" -ErrorAction SilentlyContinue
if ($running) {
    throw "ysx_pn.exe is currently running. Please close the game before installing."
}

$GameDir = (Resolve-Path -LiteralPath $GameDir).Path
$job = Join-Path $GameDir (".ysx-install-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $job -ErrorAction Stop | Out-Null
$stage = Join-Path $job "new"
$backup = Join-Path $job "previous"
$done = [Collections.Generic.List[object]]::new()
$keep = $false
try {
    & "$PSScriptRoot\stage.ps1" -StageDir $stage -SrcBuild $srcBuild -CoreOnly:$CoreOnly
    $cfg = "YsX PN Mod\mods.cfg"
    $oldCfg = Join-Path $GameDir $cfg
    $newCfg = Join-Path $stage $cfg
    if (Test-Path -LiteralPath $oldCfg -PathType Leaf) {
        $text = [IO.File]::ReadAllText($oldCfg)
        foreach ($line in [IO.File]::ReadAllLines($newCfg)) {
            $key = $line.Split('=')[0]
            if ($text -notmatch ("(?im)^\s*" + [regex]::Escape($key) + "\s*=")) {
                if ($text.Length -and !$text.EndsWith([Environment]::NewLine) -and !$text.EndsWith([char]10)) {
                    $text += [Environment]::NewLine
                }
                $text += $line + [Environment]::NewLine
            }
        }
        if ($text -eq [IO.File]::ReadAllText($oldCfg)) { [IO.File]::Copy($oldCfg,$newCfg,$true) }
        else { [IO.File]::WriteAllText($newCfg,$text,[Text.UTF8Encoding]::new($false)) }
    }
    $plan = foreach ($file in Get-ChildItem -LiteralPath $stage -File -Recurse) {
        $rel = $file.FullName.Substring($stage.Length+1)
        $dest = Join-Path $GameDir $rel
        for ($path=$dest; $path -ne $GameDir; $path=Split-Path -Parent $path) {
            if ((Test-Path -LiteralPath $path) -and ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Linked install path: $path"
            }
        }
        $exists = [IO.File]::Exists($dest)
        if ($exists -and $file.Name -in @("config.ini","camera.ini","character.ini","resource_trace.ini")) { continue }
        $hash = (Get-FileHash -LiteralPath $file.FullName).Hash
        if ($exists -and (Get-FileHash -LiteralPath $dest).Hash -eq $hash) { continue }
        [pscustomobject]@{ source=$file.FullName; dest=$dest; previous=(Join-Path $backup $rel)
                            exists=$exists; hash=$hash; last=($rel -eq "winmm.dll") }
    }
    foreach ($item in ($plan | Sort-Object last,dest)) {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $item.dest) | Out-Null
        if ($item.exists) {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $item.previous) | Out-Null
            [IO.File]::Replace($item.source,$item.dest,$item.previous)
        } else { [IO.File]::Move($item.source,$item.dest) }
        $done.Add($item)
        if ((Get-FileHash -LiteralPath $item.dest).Hash -ne $item.hash) { throw "Verification failed: $($item.dest)" }
    }
    Write-Host "[DONE] Verified $($done.Count) changed files -> $GameDir"
} catch {
    $failure = $_
    for ($i=$done.Count-1; $i -ge 0; $i--) {
        $item=$done[$i]
        try {
            if ((Get-FileHash -LiteralPath $item.dest).Hash -ne $item.hash) { throw "File changed during rollback" }
            if ($item.exists) { [IO.File]::Replace($item.previous,$item.dest,$item.source) }
            else { [IO.File]::Move($item.dest,$item.source) }
        } catch {
            $keep=$true
            Write-Warning "Restore manually from $job for $($item.dest): $_"
        }
    }
    throw $failure
} finally {
    if (!$keep -and (Split-Path -Parent (Resolve-Path -LiteralPath $job).Path) -eq $GameDir) {
        Remove-Item -LiteralPath $job -Recurse -Force
    }
}
