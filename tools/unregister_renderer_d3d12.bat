@echo off
setlocal
set AX=%~dp0..\app\DlssNrRenderer64.ax
if not exist "%AX%" ( echo not found: %AX% & exit /b 1 )
regsvr32 /s /u "%AX%"
echo Unregistered: DLSSNR D3D12 Video Renderer
exit /b 0
