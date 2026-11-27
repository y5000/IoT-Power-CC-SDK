@echo off
setlocal
cd /d "%~dp0"

where python >nul 2>nul
if not errorlevel 1 (
    python app.py
) else (
    where py >nul 2>nul
    if errorlevel 1 (
        echo Python 3.10 or newer is required.
        pause
        exit /b 1
    )
    py -3 app.py
)

if errorlevel 1 (
    echo.
    echo Launch failed. Check 64-bit Python and the local IOTPower3.0.0.0 DLL.
    pause
    exit /b 1
)
endlocal
