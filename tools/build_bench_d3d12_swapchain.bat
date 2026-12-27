@echo off
REM Build the Phase 0 independent D3D12 SwapChain gate benchmark.
setlocal
cd /d "%~dp0.."
set ROOT=%CD%
set OUT=%ROOT%\build
set BUILD=%ROOT%\build
if not exist "%OUT%" mkdir "%OUT%"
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
if "%VCVARS%"=="" (
  echo [error] vcvars64.bat not found.
  exit /b 1
)
if not exist "%ROOT%\deps\sdk_include\nvsdk_ngx.h" (
  echo [error] deps\sdk_include is missing.
  exit /b 1
)
call "%VCVARS%" >nul 2>&1
echo === building build\bench_d3d12_swapchain.exe ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0A00 ^
   /Fo"%BUILD%\bench_d3d12_swapchain_phase0.obj" /I "%ROOT%\deps\sdk_include" ^
   "%ROOT%\renderer_d3d12\bench_d3d12_swapchain.cpp" ^
   /Fe:"%OUT%\bench_d3d12_swapchain.exe" ^
   /link /LIBPATH:"%ROOT%\deps\sdk_lib" nvsdk_ngx_s.lib ^
   d3d12.lib dxgi.lib user32.lib gdi32.lib avrt.lib shell32.lib advapi32.lib version.lib ole32.lib oleaut32.lib
if errorlevel 1 ( echo [FAILED] & exit /b 1 )
del /q "%OUT%\bench_d3d12_swapchain.lib" "%OUT%\bench_d3d12_swapchain.exp" 2>nul
echo === built %OUT%\bench_d3d12_swapchain.exe ===
exit /b 0
