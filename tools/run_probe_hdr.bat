@echo off
REM ===========================================================================
REM  run_probe_hdr.bat -- build and run the nvngx_dlssnr.dll HDR/10-bit probe.
REM
REM  Tests static DLL parameter strings, DXGI_FORMAT acceptance (RGBA8 / R10 /
REM  FP16 / R16 / R11G11B10F), linear HDR > 1.0 preservation, PQ [0..1] signal
REM  handling, and >8-bit quantization precision.
REM ===========================================================================
setlocal
cd /d "%~dp0.."
set ROOT=%CD%
set BUILD=%ROOT%\build
if not exist "%BUILD%" mkdir "%BUILD%"

set VCVARS=
for %%P in (
  "E:\MSVC\Product\VC\Auxiliary\Build\vcvars64.bat"
  "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
  "%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
  "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
  "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
) do (
  if exist %%P set VCVARS=%%~P
)
if "%VCVARS%"=="" ( echo [error] vcvars64.bat not found. & exit /b 1 )
call "%VCVARS%" >nul 2>&1

echo === building probe_hdr.exe ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0601 ^
   /Fo"%BUILD%\\" /I "%ROOT%\deps\sdk_include" /I "%ROOT%\src" ^
   "%ROOT%\tools\probe_hdr.cpp" ^
   /Fe:"%BUILD%\probe_hdr.exe" ^
   /link d3d12.lib dxgi.lib user32.lib advapi32.lib version.lib "%ROOT%\deps\sdk_lib\nvsdk_ngx_s.lib"
if errorlevel 1 exit /b 1

echo.
echo === running probe_hdr.exe ===
"%BUILD%\probe_hdr.exe" "%ROOT%\app"
exit /b %errorlevel%
