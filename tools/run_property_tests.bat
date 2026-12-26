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

echo === building property_tests.exe ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0601 ^
   /Fo"%BUILD%\\" /I "%ROOT%\src" ^
   "%ROOT%\tools\property_tests.cpp" ^
   /Fe:"%BUILD%\property_tests.exe" ^
   /link ole32.lib oleaut32.lib strmiids.lib uuid.lib user32.lib
if errorlevel 1 exit /b 1

echo.
echo === running property_tests.exe ===
"%BUILD%\property_tests.exe" "%ROOT%\app\dlssnr_dshow.dll"
exit /b %errorlevel%
