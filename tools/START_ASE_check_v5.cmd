@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0ASE_check_v5.ps1" %*
set RC=%ERRORLEVEL%
echo Exit code: %RC%
pause
exit /b %RC%
