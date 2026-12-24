@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0"
echo Close game and launcher before rollback.
set "TLS_ROOT="
set /p "TLS_ROOT=Existing installation folder: "
if not defined TLS_ROOT exit /b 1
set "TLS_ROOT=%TLS_ROOT:"=%"
if not exist "%TLS_ROOT%\runtime\python\python.exe" exit /b 1
"%TLS_ROOT%\runtime\python\python.exe" -E -s -B "%~dp0build_fix.py" --root "%TLS_ROOT%" --rollback
pause
