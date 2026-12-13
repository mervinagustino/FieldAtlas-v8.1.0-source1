@echo off
setlocal
cd /d "%~dp0"

where py >nul 2>nul
if %ERRORLEVEL%==0 (
  py -3 scripts\build_and_install.py %*
) else (
  where python >nul 2>nul
  if errorlevel 1 (
    echo Python 3 was not found. Install Python 3 and enable Add Python to PATH.
    set "RESULT=1"
    goto finished
  )
  python scripts\build_and_install.py %*
)
set "RESULT=%ERRORLEVEL%"

:finished
echo.
if "%RESULT%"=="0" (
  echo Field Atlas APK process completed successfully.
) else (
  echo Field Atlas APK process failed with exit code %RESULT%.
)
pause
exit /b %RESULT%
