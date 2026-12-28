@echo off
setlocal
set "REPO=%~dp0.."
where cl.exe >nul 2>nul
if errorlevel 1 (
    echo Run from an x64 Visual Studio Developer Command Prompt.
    exit /b 1
)
set "OUT=%TEMP%\ysx-state-%RANDOM%-%RANDOM%"
mkdir "%OUT%" || exit /b 1
pushd "%OUT%" || exit /b 1
set "CL=/nologo /utf-8 /std:c++17 /EHsc /Od /MTd /Gy /I"%REPO%\sdk" /I"%REPO%\src" /I"%REPO%""
cl "%REPO%\tests\manager_state_test.cpp" "%REPO%\src\aob_scanner.cpp" "%REPO%\src\vfs_hooks.cpp" "%REPO%\src\lang_registry.cpp" /Fe:manager_test.exe /link /OPT:REF user32.lib gdi32.lib shell32.lib d3d11.lib dxgi.lib d3dcompiler.lib || goto fail
manager_test.exe || goto fail
cl "%REPO%\tests\world_state_test.cpp" /Fe:world_test.exe || goto fail
world_test.exe || goto fail
for %%t in (safety save asset content system saved_item) do (
    cl "%REPO%\tests\%%t_state_test.cpp" /Fe:%%t_test.exe /link /OPT:REF || goto fail
    %%t_test.exe || goto fail
)
cl "%REPO%\tests\photo_keys_test.cpp" /Fe:keys_test.exe || goto fail
keys_test.exe || goto fail
cl "%REPO%\tests\combat_test.cpp" /Fe:combat_test.exe || goto fail
combat_test.exe || goto fail
cl "%REPO%\tests\music_test.cpp" /Fe:music_test.exe /link /OPT:REF || goto fail
music_test.exe || goto fail
cl "%REPO%\tests\resource_state_test.cpp" "%REPO%\src\aob_scanner.cpp" /Fe:resource_test.exe /link /OPT:REF user32.lib || goto fail
resource_test.exe || goto fail
popd
exit /b 0
:fail
popd
exit /b 1
