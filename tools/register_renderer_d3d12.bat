@echo off
REM Register the standalone D3D12 renderer (independent CLSID).
setlocal
set AX=%~dp0..\app\DlssNrRenderer64.ax
if not exist "%AX%" ( echo [error] not found: %AX% ^(run tools\build_renderer_d3d12.bat first^) & exit /b 1 )
regsvr32 /s "%AX%"
if errorlevel 1 ( echo registration failed - run from an elevated prompt & exit /b 1 )
echo Registered: DLSSNR D3D12 Video Renderer
exit /b 0
