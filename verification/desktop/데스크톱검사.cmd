@echo off
setlocal
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File "%~dp0input\verify.ps1"
set "verifyExitCode=%errorlevel%"
if not "%verifyExitCode%"=="0" (
    echo Check failed. Please review results.
) else (
    echo Check finished. See results for screenshots and CSV files.
)
pause
endlocal & exit /b %verifyExitCode%
