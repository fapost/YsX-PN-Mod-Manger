param(
    [string]$Version = "v1.9",
    [string]$BuildDir = "",
    [string]$OutDir = "",
    [string]$ContentBase = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$srcBuild = if ($BuildDir) { $BuildDir } else { Join-Path $repoRoot "build" }
$relDir   = if ($OutDir) { $OutDir } else { Join-Path $repoRoot "release" }

if ($Version -notmatch '^[a-zA-Z0-9][a-zA-Z0-9._-]*$') { throw "Invalid version" }
New-Item -ItemType Directory -Path $relDir -Force | Out-Null
$relDir = (Resolve-Path -LiteralPath $relDir).Path
$jobDir = Join-Path $relDir (".stage-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $jobDir -ErrorAction Stop | Out-Null
try {
    $stageDir = Join-Path $jobDir "files"
    & "$PSScriptRoot\stage.ps1" -StageDir $stageDir -SrcBuild $srcBuild -ContentBase $ContentBase
    $zipPath = Join-Path $relDir "YsX_PN_Mod_Manager_$Version.zip"
    $tmpZip = Join-Path $jobDir "candidate.zip"
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($stageDir,$tmpZip)
    $check = [IO.Compression.ZipFile]::OpenRead($tmpZip)
    try {
        foreach ($entry in $check.Entries) {
            $name = $entry.FullName.Replace('\','/')
            if ($name -match '(^|/)(cache|logs|saves?|save\d+|sdmem\d+|backups?|_cn_work|zh_cn|mod_test_arena|whitecat_reward|whitecat_ys9)/|\.(p3a|modsave|pdb|obj|zip|bak|earned|tmp|log)$|(^|/)(user\.dat|detail\.json|registration\.ini|load_plan\.json)$') {
                throw "Local file in release: $name"
            }
        }
    } finally { $check.Dispose() }
    if ([IO.File]::Exists($zipPath)) {
        [IO.File]::Replace($tmpZip,$zipPath,(Join-Path $jobDir "previous.zip"))
    } else { [IO.File]::Move($tmpZip,$zipPath) }
    Write-Host "[DONE] Packaged release archive -> $zipPath"
} finally {
    if ((Split-Path -Parent (Resolve-Path -LiteralPath $jobDir).Path) -eq $relDir) {
        Remove-Item -LiteralPath $jobDir -Recurse -Force
    }
}
