param(
    [Parameter(Mandatory = $true)]
    [string]$GameDir,
    [string]$CompileBat = ""
)

$ErrorActionPreference = "Stop"
$root = $GameDir
if ([string]::IsNullOrWhiteSpace($CompileBat)) {
    $CompileBat = Join-Path $root "_cn_work\build\_compile.bat"
}
$compileBat = $CompileBat

Write-Host "[1/3] Building winmm.dll (host), one_hit_999999\plugin.dll, and dana_karja\plugin.dll..." -ForegroundColor Cyan
& cmd.exe /c "`"$compileBat`""
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code: $LASTEXITCODE"
}

Write-Host "[2/3] Cleaning redundant dana_karja test files..." -ForegroundColor Cyan
$staleFiles = @(
    "YsX PN Mod\mods\dana_karja\override\asset\common\model\equ0199.mdl",
    "YsX PN Mod\mods\dana_karja\override\asset\common\model_info\equ0199.mi",
    "YsX PN Mod\mods\dana_karja\override\table_eng\t_costume.tbl",
    "YsX PN Mod\mods\dana_karja\override\table\t_costume.tbl"
)
foreach ($rel in $staleFiles) {
    $full = Join-Path $root $rel
    if (Test-Path -LiteralPath $full) {
        Remove-Item -LiteralPath $full -Force
        Write-Host "  Deleted: $rel" -ForegroundColor Yellow
    } else {
        Write-Host "  Skipped (missing): $rel" -ForegroundColor DarkGray
    }
}
$staleDirs = @(
    "YsX PN Mod\mods\dana_karja\override\asset\common\model_info",
    "YsX PN Mod\mods\dana_karja\override\table_eng",
    "YsX PN Mod\mods\dana_karja\override\table"
)
foreach ($rel in $staleDirs) {
    $full = Join-Path $root $rel
    if ((Test-Path -LiteralPath $full) -and ((Get-ChildItem -LiteralPath $full -Force).Count -eq 0)) {
        Remove-Item -LiteralPath $full -Force
        Write-Host "  Removed empty dir: $rel" -ForegroundColor Yellow
    }
}

Write-Host "[3/3] Deploying winmm.dll and plugin DLLs..." -ForegroundColor Cyan
$running = Get-Process -Name "ysx_pn" -ErrorAction SilentlyContinue
if ($running) {
    Write-Host "  ERROR: ysx_pn.exe is still running. Please close the game first." -ForegroundColor Red
    exit 2
}

Copy-Item -LiteralPath (Join-Path $root "_cn_work\build\winmm.dll") -Destination (Join-Path $root "winmm.dll") -Force

$plugins = @("one_hit_999999", "dana_karja", "exp_hud")
foreach ($id in $plugins) {
    $dstDir = Join-Path $root ("YsX PN Mod\mods\" + $id)
    if (-not (Test-Path -LiteralPath $dstDir)) {
        New-Item -ItemType Directory -Path $dstDir -Force | Out-Null
    }
    $srcDll = Join-Path $root ("_cn_work\build\plugins\" + $id + "\plugin.dll")
    Copy-Item -LiteralPath $srcDll -Destination (Join-Path $dstDir "plugin.dll") -Force
    Write-Host "  Deployed: YsX PN Mod\mods\$id\plugin.dll" -ForegroundColor Green
}

Write-Host "Done! Host winmm.dll and all plugin DLLs are deployed." -ForegroundColor Green
