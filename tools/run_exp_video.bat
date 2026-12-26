@echo off
setlocal
cd /d "%~dp0.."
set ROOT=%CD%
set BUILD=%ROOT%\build
set OUT=%ROOT%\out
if not exist "%BUILD%" mkdir "%BUILD%"
if not exist "%OUT%" mkdir "%OUT%"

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

echo === 1. Building exp_make_video.exe ===
cl /nologo /EHsc /O2 /utf-8 /W3 /D_WIN32_WINNT=0x0601 ^
   /Fo"%BUILD%\\" /I "%ROOT%\deps\sdk_include" /I "%ROOT%\src" ^
   "%ROOT%\tools\exp_make_video.cpp" "%ROOT%\src\dlssnr_engine.cpp" ^
   /Fe:"%BUILD%\exp_make_video.exe" ^
   /link d3d12.lib dxgi.lib user32.lib gdi32.lib advapi32.lib version.lib "%ROOT%\deps\sdk_lib\nvsdk_ngx_s.lib"
if errorlevel 1 exit /b 1

set FFMPEG=ffmpeg
for /f "delims=" %%I in ('where ffmpeg 2^>nul') do (
  if "%FFMPEG%"=="ffmpeg" set FFMPEG=%%I
)
if "%FFMPEG%"=="ffmpeg" (
  echo [error] ffmpeg.exe not found on PATH.
  exit /b 1
)
echo [info] ffmpeg = %FFMPEG%

echo.
echo === 2. Rendering + encoding comparison clips (this takes a few minutes) ===
"%BUILD%\exp_make_video.exe" "%ROOT%\app" "%OUT%" "%FFMPEG%"
exit /b %errorlevel%
