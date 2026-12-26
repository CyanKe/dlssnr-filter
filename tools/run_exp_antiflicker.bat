@echo off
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
if "%VCVARS%"=="" (
  echo [error] vcvars64.bat not found.
  exit /b 1
)
call "%VCVARS%" >nul 2>&1

echo === 1. Building exp_antiflicker.exe ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0601 ^
   /Fo"%BUILD%\\" /I "%ROOT%\deps\sdk_include" /I "%ROOT%\src" ^
   "%ROOT%\tools\exp_antiflicker.cpp" "%ROOT%\src\dlssnr_engine.cpp" ^
   /Fe:"%BUILD%\exp_antiflicker.exe" ^
   /link d3d12.lib dxgi.lib user32.lib advapi32.lib version.lib "%ROOT%\deps\sdk_lib\nvsdk_ngx_s.lib"
if errorlevel 1 exit /b 1

echo.
echo === 2. Running exp_antiflicker.exe ===
"%BUILD%\exp_antiflicker.exe" "%ROOT%\app"
exit /b %errorlevel%
