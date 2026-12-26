@echo off
REM Register the DLSSNR Zero-Copy build of MpcVideoRenderer64.ax (auto-elevates to Admin).
setlocal
net session >nul 2>&1
if errorlevel 1 (
    echo Requesting Administrator privileges...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b 0
)

for %%I in ("%~dp0..\app\MpcVideoRenderer64.ax") do set "DLL=%%~fI"
if not exist "%DLL%" (
    echo [error] Not found: %DLL%
    echo Run: python tools\build_mpcvr.py
    pause
    exit /b 1
)

echo Registering Zero-Copy MPC Video Renderer:
echo   %DLL%
regsvr32 "%DLL%"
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
echo [OK] Now restart PotPlayer to activate Zero-Copy DLSSNR!
echo.
pause
