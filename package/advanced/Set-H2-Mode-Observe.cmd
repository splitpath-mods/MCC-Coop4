@echo off
setlocal
cd /d "%~dp0.."
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0..\Install-MccCoop4.ps1" -Action SetH2Mode -Mode observe
if errorlevel 1 (
    echo.
    echo ERROR: the action failed. Read the message above. If it says "Nothing changed", your files are untouched.
)
echo.
pause
