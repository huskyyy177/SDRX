@echo off
setlocal
set "SDRX_EXE=%~dp0build\bin\Release\sdrx.exe"
if not exist "%SDRX_EXE%" set "SDRX_EXE=%~dp0release\SDRX-1.2.0-x64-portable\sdrx.exe"
if not exist "%SDRX_EXE%" if exist "%~dp0release\SDRX-1.2.0-x64-portable.zip" (
    explorer.exe /select,"%~dp0release\SDRX-1.2.0-x64-portable.zip"
    exit /b 0
)
if not exist "%SDRX_EXE%" set "SDRX_EXE=%LOCALAPPDATA%\Programs\SDRX\sdrx.exe"
if exist "%SDRX_EXE%" (
    for %%I in ("%SDRX_EXE%") do start "" /D "%%~dpI" "%%~fI" %*
    exit /b 0
)
echo Extract the SDRX portable ZIP or build with cmake --preset msvc and cmake --build --preset release.
pause
exit /b 1
