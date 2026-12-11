@echo off
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Collect-MccCoop4Logs.ps1"
if errorlevel 1 (
    echo.
    echo ERROR: the log collection failed. Read the message above.
)
echo.
pause
