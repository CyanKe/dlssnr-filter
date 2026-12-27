@echo off
REM One-shot machine-wide install for the Phase 1 D3D12 renderer.
REM Right-click this file -> Run as administrator (or run from an elevated cmd).
setlocal
cd /d "%~dp0.."
set AX=%CD%\app\DlssNrRenderer64.ax
set BRIDGE=%CD%\app\dlssnr_dshow.dll
powershell -NoProfile -Command "if (-not ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { exit 1 }"
if errorlevel 1 ( echo [error] Run this script as Administrator. & pause & exit /b 1 )
if not exist "%AX%" ( echo [error] missing %AX% - run tools\build_renderer_d3d12.bat first & pause & exit /b 1 )
if not exist "%BRIDGE%" ( echo [error] missing %BRIDGE% - run tools\build.bat first & pause & exit /b 1 )
echo Refreshing existing dlssnr_dshow.dll (optional; bridge is already loaded by path)...
regsvr32 /s "%BRIDGE%"
if errorlevel 1 (
  echo [warning] dlssnr_dshow.dll registration refresh failed;
  echo           continuing because its old COM classes are already registered on this machine.
)
echo Registering DLSSNR D3D12 Video Renderer...
regsvr32 /s "%AX%"
if errorlevel 1 ( echo [error] DlssNrRenderer64.ax DllRegisterServer failed & pause & exit /b 1 )
echo.
echo Installed: DLSSNR D3D12 Video Renderer
echo   CLSID {7db5f66c-b083-4b89-aded-eeb757136459}
echo.
echo In PotPlayer: set Video Renderer = DLSSNR D3D12 Video Renderer
echo and use LAV Video Decoder with hardware decode = AMD Radeon 610M.
pause
exit /b 0
