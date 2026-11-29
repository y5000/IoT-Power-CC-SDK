@echo off
setlocal
cd /d "%~dp0samples\delphi7" || exit /b 1
set "COMPILER=D:\Program Files\Borland\Delphi7\Bin\dcc32.exe"
if not exist "%COMPILER%" (
  echo Delphi 7 compiler not found: %COMPILER%
  pause
  exit /b 1
)
if not exist build mkdir build
"%COMPILER%" -B -Q -Ebuild -Nbuild IoTPowerDelphi7.dpr
if errorlevel 1 (
  echo Delphi 7 build failed.
  pause
  exit /b 1
)
"build\IoTPowerDelphi7.exe"
endlocal
