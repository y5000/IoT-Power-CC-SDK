@echo off
setlocal
cd /d "%~dp0samples\go" || exit /b 1
set "GO_EXE="
where go.exe >nul 2>nul && set "GO_EXE=go.exe"
if not defined GO_EXE if exist "D:\DevTools\go\bin\go.exe" set "GO_EXE=D:\DevTools\go\bin\go.exe"
if not defined GO_EXE (
  echo Go not found. Install Go for Windows x64 or add go.exe to PATH.
  pause
  exit /b 1
)
if not exist build mkdir build
"%GO_EXE%" build -o "build\IoTPowerGoSample.exe" .
if errorlevel 1 (
  echo Go build failed.
  pause
  exit /b 1
)
echo The browser will open the local Go interface. Keep this window open while using it.
"build\IoTPowerGoSample.exe"
endlocal
