@echo off
setlocal
pushd "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build-windows.ps1" %*
set "RESULT=%ERRORLEVEL%"
popd
if not "%RESULT%"=="0" echo Build failed. Exit code %RESULT%
if /I not "%AUDIOREPEATER_NO_PAUSE%"=="1" pause
exit /b %RESULT%
