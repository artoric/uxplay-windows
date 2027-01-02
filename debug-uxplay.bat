@echo off
setlocal
chcp 65001 >nul
title UxPlay Debug Console (Privacy-Filtered)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0_internal\debug-uxplay.ps1" -BaseDir "%~dp0."
set "EXIT_CODE=%ERRORLEVEL%"
echo.
pause
exit /b %EXIT_CODE%
