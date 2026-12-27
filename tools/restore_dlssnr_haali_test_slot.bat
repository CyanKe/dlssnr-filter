@echo off
REM Remove only our per-user Haali test shadow; no HKLM or MPC/madVR keys are touched.
reg delete "HKCU\Software\Classes\CLSID\{760A8F35-97E7-479D-AAF5-DA9EFF95D751}" /f >nul 2>nul
echo Haali test slot removed.
exit /b 0
