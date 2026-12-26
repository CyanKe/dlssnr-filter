@echo off
REM ===========================================================================
REM  run_engine_selftest.bat -- build and run the GPU-side engine self check.
REM
REM  Needs the NGX SDK headers/lib in deps\ (build-time only) and an RTX GPU
REM  with nvngx_dlssnr.dll in app\. Takes a couple of minutes: it warms the GPU
REM  for >=2 s per section so the numbers are steady-state.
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

echo === building engine_selftest.exe ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0601 ^
   /Fo"%BUILD%\\" /I "%ROOT%\deps\sdk_include" /I "%ROOT%\src" ^
   "%ROOT%\tools\engine_selftest.cpp" "%ROOT%\src\dlssnr_engine.cpp" ^
   /Fe:"%BUILD%\engine_selftest.exe" ^
   /link d3d12.lib dxgi.lib user32.lib advapi32.lib version.lib "%ROOT%\deps\sdk_lib\nvsdk_ngx_s.lib"
if errorlevel 1 exit /b 1

echo.
echo === running engine_selftest.exe ===
"%BUILD%\engine_selftest.exe" "%ROOT%\app"
exit /b %errorlevel%
