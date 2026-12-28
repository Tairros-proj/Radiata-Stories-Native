@echo off
setlocal
"%~dp0Extract Native Assets.exe" %*
set "result=%errorlevel%"
if "%~1"=="" pause
if not "%result%"=="0" if /I "%~x1"==".chd" pause
if not "%result%"=="0" if /I "%~x1"==".iso" pause
exit /b %result%
