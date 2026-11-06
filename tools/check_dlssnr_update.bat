@echo off
rem ---------------------------------------------------------------------------
rem  Is the nvngx_dlssnr.dll in app\ the newest build the mirror publishes?
rem  Thin wrapper so the check can be run by double-click as well as from a shell.
rem  Exit codes: 0 up to date, 10 update available, 11 local newer than mirror,
rem  2 unreadable DLL. Arguments are passed through (--json, --no-tags, --dll ...).
rem ---------------------------------------------------------------------------
setlocal
where py >nul 2>nul
if errorlevel 1 (
  python "%~dp0check_dlssnr_update.py" %*
) else (
  py -3 "%~dp0check_dlssnr_update.py" %*
)
set rc=%errorlevel%
if "%~1"=="" pause
exit /b %rc%
