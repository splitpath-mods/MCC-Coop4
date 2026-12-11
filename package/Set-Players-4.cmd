@echo off
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-MccCoop4.ps1" -Action SetPlayers -Players 4
if errorlevel 1 (
    echo.
    echo ERROR: the action failed. Read the message above. If it says "Nothing changed", your files are untouched.
)
echo.
pause
