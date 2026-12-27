@echo off
REM Build the standalone D3D12 DirectShow renderer.
setlocal
cd /d "%~dp0.."
set ROOT=%CD%
set OUT=%ROOT%\app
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
if "%VCVARS%"=="" ( echo [error] vcvars64.bat not found. & exit /b 1 )
call "%VCVARS%" >nul 2>&1
echo === building app\DlssNrRenderer64.ax ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0A00 ^
   /Fo"%BUILD%\DlssNrRenderer64.obj" /I "%ROOT%\renderer_d3d12" ^
   "%ROOT%\renderer_d3d12\DlssNrRenderer64.cpp" /LD /Fe:"%OUT%\DlssNrRenderer64.ax" ^
   /link /DEF:"%ROOT%\renderer_d3d12\DlssNrRenderer64.def" ^
   strmiids.lib ole32.lib oleaut32.lib user32.lib gdi32.lib d3d12.lib dxgi.lib advapi32.lib uuid.lib
if errorlevel 1 ( echo [FAILED] & exit /b 1 )
echo === built %OUT%\DlssNrRenderer64.ax ===
exit /b 0
