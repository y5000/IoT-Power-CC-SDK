@echo off
setlocal
cd /d "%~dp0"
where dotnet >nul 2>nul
if errorlevel 1 (
    echo .NET 10 SDK is required.
    pause
    exit /b 1
)
dotnet run --project "samples\dotnet\IoTPowerSample.csproj" --configuration Release
if errorlevel 1 (
    echo.
    echo Launch failed. Check .NET 10, 64-bit Windows, and the local DLL.
    pause
    exit /b 1
)
endlocal
