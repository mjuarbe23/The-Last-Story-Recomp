@echo off
setlocal DisableDelayedExpansion
set "TLS_ROOT=%~1"
if not defined TLS_ROOT set /p "TLS_ROOT=Path to installed game folder: "
set "TLS_ROOT=%TLS_ROOT:"=%"
if not defined TLS_ROOT goto fail
if not exist "%TLS_ROOT%\runtime\python\python.exe" goto fail
"%TLS_ROOT%\runtime\python\python.exe" -E -s -B "%~dp0launcher_label_fix.py" --root "%TLS_ROOT%"
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
:fail
echo STOP: Select the installed game folder containing pc-thelaststory and runtime.
pause
exit /b 1
