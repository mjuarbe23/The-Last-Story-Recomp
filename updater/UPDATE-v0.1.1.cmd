@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0"
echo Close the game and launcher.
echo Enter the existing installation folder containing pc-thelaststory and runtime.
set "TLS_ROOT="
set /p "TLS_ROOT=Installation folder: "
if not defined TLS_ROOT goto failed
set "TLS_ROOT=%TLS_ROOT:"=%"
if not exist "%TLS_ROOT%\pc-thelaststory\build\recomp-build\wiiboot.exe" goto failed
if not exist "%TLS_ROOT%\runtime\python\python.exe" goto failed
"%TLS_ROOT%\runtime\python\python.exe" -E -s -B "%~dp0build_fix.py" --root "%TLS_ROOT%"
if errorlevel 1 goto failed
echo.
echo Finished. Check the output for build and installation status.
pause
exit /b 0
:failed
echo.
echo Update stopped. Check the installation path or build output.
pause
exit /b 1
