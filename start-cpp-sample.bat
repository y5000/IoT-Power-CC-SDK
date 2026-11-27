@echo off
setlocal
cd /d "%~dp0"
set "TOOLCHAIN=D:\DevTools\llvm-mingw-20261117-ucrt-x86_64"
set "CMAKE=D:\DevTools\cmake-4.5.1-windows-x86_64\bin\cmake.exe"
set "NINJA=D:\DevTools\ninja-1.13.2"
if not exist "%TOOLCHAIN%\bin\x86_64-w64-mingw32-clang++.exe" goto missing
if not exist "%CMAKE%" goto missing
if not exist "%NINJA%\ninja.exe" goto missing
set "PATH=%TOOLCHAIN%\bin;%NINJA%;%PATH%"
"%CMAKE%" -S "samples\cpp" -B "samples\cpp\build" -G Ninja -DCMAKE_CXX_COMPILER="%TOOLCHAIN%\bin\x86_64-w64-mingw32-clang++.exe"
if errorlevel 1 goto failed
"%CMAKE%" --build "samples\cpp\build" --config Release
if errorlevel 1 goto failed
"samples\cpp\build\IoTPowerCppSample.exe"
if errorlevel 1 goto failed
exit /b 0
:missing
echo C++ toolchain is missing. See samples\cpp\README.md.
pause
exit /b 1
:failed
echo C++ sample build or launch failed.
pause
exit /b 1
