param(
    [string]$OutDir = "",
    [string]$VcVarsPath = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$srcDir   = Join-Path $repoRoot "src"
$sdkDir   = Join-Path $repoRoot "sdk"
$plugRoot = Join-Path $repoRoot "plugins"
$buildDir = if ($OutDir) { $OutDir } else { Join-Path $repoRoot "build" }

function Find-VcVars64 {
    param([string]$Hint)
    if ($Hint -and (Test-Path -LiteralPath $Hint)) { return $Hint }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($installPath) {
            $cand = Join-Path $installPath "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path -LiteralPath $cand) { return $cand }
        }
    }

    $fallbacks = @(
        "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
    )
    foreach ($fb in $fallbacks) {
        if (Test-Path -LiteralPath $fb) { return $fb }
    }
    throw "Could not locate Visual Studio vcvars64.bat. Install MSVC C++ x64 build tools or pass -VcVarsPath."
}

$vcvars = Find-VcVars64 -Hint $VcVarsPath
Write-Host "[INFO] Using MSVC environment: $vcvars" -ForegroundColor Cyan

New-Item -ItemType Directory -Path (Join-Path $buildDir "plugins\mod_manager") -Force | Out-Null

# Auto-discover child plugins containing plugin.cpp
$childPlugins = @()
if (Test-Path -LiteralPath $plugRoot) {
    Get-ChildItem -LiteralPath $plugRoot -Directory | Sort-Object Name | ForEach-Object {
        if ($_.Name -ieq "mod_manager") { return }
        $cpp = Join-Path $_.FullName "plugin.cpp"
        if (Test-Path -LiteralPath $cpp) {
            $childPlugins += $_.Name
            New-Item -ItemType Directory -Path (Join-Path $buildDir "plugins\$($_.Name)") -Force | Out-Null
        }
    }
}

$batLines = @(
    "@echo off",
    "call `"$vcvars`" >nul",
    "if errorlevel 1 exit /b %errorlevel%",
    "echo [1/2] Building winmm.dll (Thin Proxy / Bootstrapper, Core ABI v1)...",
    "cl.exe /nologo /std:c++17 /O2 /EHsc /MT /W3 /LD /utf-8 `"$srcDir\winmm_proxy.cpp`" /I`"$sdkDir`" /Fe:`"$buildDir\winmm.dll`" /Fo:`"$buildDir\\`" /link /DEF:`"$srcDir\winmm.def`"",
    "if errorlevel 1 exit /b %errorlevel%",
    "echo [2/2] Building mod_manager\plugin.dll (Core MOD Manager Host v1.9)...",
    "cl.exe /nologo /std:c++17 /O2 /EHsc /MT /W3 /LD /utf-8 `"$srcDir\aob_scanner.cpp`" `"$srcDir\vfs_hooks.cpp`" `"$srcDir\lang_registry.cpp`" `"$srcDir\mod_manager.cpp`" /I`"$srcDir`" /I`"$sdkDir`" /Fe:`"$buildDir\plugins\mod_manager\plugin.dll`" /Fo:`"$buildDir\plugins\mod_manager\\`" /link user32.lib gdi32.lib shell32.lib d3d11.lib dxgi.lib d3dcompiler.lib",
    "if errorlevel 1 exit /b %errorlevel%"
)

foreach ($pidName in $childPlugins) {
    $cpp = Join-Path $plugRoot "$pidName\plugin.cpp"
    $outDll = Join-Path $buildDir "plugins\$pidName\plugin.dll"
    $outObj = Join-Path $buildDir "plugins\$pidName\plugin.obj"
    $extraLink = ""
    if ($pidName -ieq "core_ui") {
        $extraLink = " /link user32.lib gdi32.lib d3d11.lib dxgi.lib d3dcompiler.lib"
    } elseif ($pidName -ieq "exp_hud" -or $pidName -ieq "photo_mode") {
        $extraLink = " /link user32.lib"
    }
    $batLines += "echo [PLUGIN] Building $pidName\plugin.dll..."
    $batLines += "cl.exe /nologo /std:c++17 /O2 /EHsc /MT /W3 /LD /utf-8 `"$cpp`" /I`"$sdkDir`" /Fe:`"$outDll`" /Fo:`"$outObj`"$extraLink"
    $batLines += "if errorlevel 1 exit /b %errorlevel%"
}

$uiShaderSrc = Join-Path $plugRoot "core_ui\shaders"
$uiShaderDst = Join-Path $plugRoot "core_ui\override\asset\dx11\shader"
if (Test-Path -LiteralPath $uiShaderSrc -PathType Container) {
    New-Item -ItemType Directory -Path $uiShaderDst -Force | Out-Null
    $batLines += "echo [SHADER] Compiling core_ui MTSDF UI pixel shaders..."
    Get-ChildItem -LiteralPath $uiShaderSrc -Filter "*.hlsl" -File | Sort-Object Name | ForEach-Object {
        $outFxo = Join-Path $uiShaderDst ($_.BaseName + ".fxo")
        $batLines += "fxc.exe /nologo /T ps_5_0 /E main /O3 /WX /Fo `"$outFxo`" `"$($_.FullName)`""
        $batLines += "if errorlevel 1 exit /b %errorlevel%"
    }
}

$batLines += "echo Build OK!"

$tmpBat = Join-Path $buildDir "_repo_compile.bat"
Set-Content -LiteralPath $tmpBat -Value ($batLines -join "`r`n") -Encoding ASCII
try {
    & cmd.exe /c "`"$tmpBat`""
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed with exit code: $LASTEXITCODE"
    }
} finally {
    if (Test-Path -LiteralPath $tmpBat) { Remove-Item -LiteralPath $tmpBat -Force }
}

Write-Host "[DONE] Built winmm.dll, mod_manager, and $($childPlugins.Count) plugin(s) -> $buildDir" -ForegroundColor Green
