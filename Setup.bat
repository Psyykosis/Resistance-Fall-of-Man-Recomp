@echo off
rem Resistance: Fall of Man - native PC port: setup (see setup.ps1).
rem   Setup.bat           the setup window
rem   Setup.bat console   the same steps in a console instead
rem   Setup.bat update    get the newest release from GitHub, then rebuild (the launcher's Update button)
cd /d "%~dp0"
set "PSH=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if /i "%~1"=="console" (
  "%PSH%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" -Console
  exit /b
)
if /i "%~1"=="update" (
  start "" "%PSH%" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0setup.ps1" -Update
  exit /b
)
start "" "%PSH%" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0setup.ps1"
