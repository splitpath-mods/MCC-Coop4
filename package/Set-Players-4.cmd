@echo off
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-CeCoop4.ps1" -Action SetPlayers -Players 4
echo.
pause
