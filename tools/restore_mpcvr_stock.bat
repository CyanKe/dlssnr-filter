@echo off
REM Restore the original stock MpcVideoRenderer64.ax (auto-elevates to Admin).
setlocal
net session >nul 2>&1
if errorlevel 1 (
    echo Requesting Administrator privileges...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b 0
)

set "STOCK=D:\[Programe]\LAV Filters\rtx-hdr-1.2-0194d76\MpcVideoRenderer64.ax"
if not exist "%STOCK%" (
    echo [error] Stock MpcVideoRenderer64.ax not found at:
    echo   %STOCK%
    pause
    exit /b 1
)

echo Restoring stock MPC Video Renderer:
echo   %STOCK%
regsvr32 "%STOCK%"
if errorlevel 1 (
    echo.
    echo [error] regsvr32 failed (code %ERRORLEVEL%).
    pause
    exit /b 1
)

echo.
echo Verifying registry entry:
reg query "HKCR\CLSID\{71F080AA-8661-4093-B15E-4F6903E77D0A}\InprocServer32"
echo.
echo [OK] Restored stock MpcVideoRenderer64.ax.
echo.
pause
