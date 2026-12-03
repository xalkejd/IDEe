@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Unregister-IDEe.ps1"
echo.
pause
