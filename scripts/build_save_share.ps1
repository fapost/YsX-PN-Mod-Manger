param(
    [string]$OutDir = "$PSScriptRoot\..\release\SaveShare\tools",
    [string]$ZstdRoot = "$env:ProgramFiles\Git\ucrt64"
)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Copy-Item -LiteralPath "$ZstdRoot\bin\libzstd.dll" -Destination $OutDir
Copy-Item -LiteralPath "$ZstdRoot\share\licenses\zstd\LICENSE" -Destination "$OutDir\LICENSE-zstd.txt"
& "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /codepage:65001 /target:winexe /platform:x64 /optimize+ /reference:System.Runtime.Serialization.dll /reference:System.Windows.Forms.dll /reference:System.Drawing.dll "/out:$OutDir\SaveShare.exe" "$PSScriptRoot\..\src\SaveShare.cs"
if ($LASTEXITCODE) { throw "SaveShare build failed" }
