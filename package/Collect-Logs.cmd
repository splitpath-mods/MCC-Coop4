@echo off
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Collect-CeCoop4Logs.ps1" 
echo.
pause
