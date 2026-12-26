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
if "%VCVARS%"=="" ( echo [error] vcvars64.bat not found & exit /b 1 )
call "%VCVARS%" >nul 2>&1

echo === Building V3 GUI preview harness ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0601 ^
   /Fo"%BUILD%\\" "%ROOT%\tools\preview_ui.cpp" ^
   /Fe:"%BUILD%\preview_ui.exe" ^
   /link user32.lib gdi32.lib comctl32.lib
if errorlevel 1 exit /b 1

if "%1"=="open" (
  echo === Launching interactive V3 panel ===
  "%BUILD%\preview_ui.exe"
) else (
  echo === Running automated V3 geometry audit + 9 screenshots ===
  "%BUILD%\preview_ui.exe" --dump "%BUILD%\ui_shots"
)
exit /b %errorlevel%
