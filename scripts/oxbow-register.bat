@echo off
setlocal

"%~dp0\oxbow.com" --register
if %errorlevel% neq 0 (
    echo Registration failed. See the messages above for details.
    pause
    exit /b %errorlevel%
)

pause
endlocal
exit /b 0
