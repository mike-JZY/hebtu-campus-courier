@echo off
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0courier.ps1" %*
exit /b %ERRORLEVEL%
