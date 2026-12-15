@echo off
rem Resistance: Fall of Man - native PC port: setup (see setup.ps1).
rem   Setup.bat           the setup window
rem   Setup.bat console   the same steps in a console instead
cd /d "%~dp0"
if /i "%~1"=="console" (
  "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" -Console
  exit /b
)
start "" "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0setup.ps1"
