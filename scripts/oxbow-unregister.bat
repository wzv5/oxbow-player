@echo off
setlocal

"%~dp0\oxbow.exe" --unregister
if %errorlevel% neq 0 (
    echo Unregistration failed. Make sure oxbow.exe is in the same folder as this script.
    pause
    exit /b %errorlevel%
)

pause
endlocal
