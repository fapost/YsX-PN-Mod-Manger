@echo off
setlocal
if not defined YSX_SAMPLE_EXE exit /b 2
set "REPO=%~dp0.."
set "OUT=%TEMP%\ysx-compat-%RANDOM%-%RANDOM%"
mkdir "%OUT%" || exit /b 1
pushd "%OUT%" || exit /b 1
set "CL=/nologo /utf-8 /std:c++17 /EHsc /O2 /MT /Gy /I"%REPO%\sdk" /I"%REPO%\src" /I"%REPO%""
for %%t in (compat manager) do (
    cl "%REPO%\tests\%%t_state_test.cpp" "%REPO%\src\aob_scanner.cpp" "%REPO%\src\vfs_hooks.cpp" "%REPO%\src\lang_registry.cpp" /Fe:%%t.exe /link /OPT:REF user32.lib gdi32.lib shell32.lib d3d11.lib dxgi.lib d3dcompiler.lib || goto fail
    %%t.exe "%YSX_SAMPLE_EXE%" "%REPO%\scripts\compat.rules" || goto fail
)
for %%t in (safety_state save_state saved_item_state photo_keys photo_input item_tab_new combat_assist) do (
    cl /DYSX_SAVE_ONLY "%REPO%\tests\%%t_test.cpp" /Fe:%%t.exe /link /OPT:REF user32.lib gdi32.lib d3d11.lib dxgi.lib d3dcompiler.lib || goto fail
    %%t.exe || goto fail
)
cl "%REPO%\tests\resource_state_test.cpp" "%REPO%\src\aob_scanner.cpp" /Fe:resource.exe /link /OPT:REF user32.lib || goto fail
resource.exe || goto fail
popd
exit /b 0
:fail
popd
exit /b 1
