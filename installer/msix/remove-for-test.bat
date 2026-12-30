@echo off
if "%~1"=="" (
  powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install-for-test.ps1" -Remove
) else (
  powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install-for-test.ps1" -Remove -Package "%~1"
)
pause
