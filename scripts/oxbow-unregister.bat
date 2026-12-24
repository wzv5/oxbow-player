@echo off
setlocal

"%~dp0\oxbow.com" --unregister
if %errorlevel% neq 0 (
    echo Unregistration failed. See the messages above for details.
    pause
    exit /b %errorlevel%
)

pause
endlocal
exit /b 0
