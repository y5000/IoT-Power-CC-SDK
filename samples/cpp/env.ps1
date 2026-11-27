$toolchain = 'D:\DevTools\llvm-mingw-20261117-ucrt-x86_64'
$cmake = 'D:\DevTools\cmake-4.5.1-windows-x86_64'
$ninja = 'D:\DevTools\ninja-1.13.2'

foreach ($path in @($toolchain, $cmake, $ninja)) {
    if (-not (Test-Path -LiteralPath $path -PathType Container)) {
        throw "C++ 工具目录不存在：$path"
    }
}

$env:PATH = "$toolchain\bin;$cmake\bin;$ninja;$env:PATH"
$env:IOTCC_CPP_COMPILER = "$toolchain\bin\x86_64-w64-mingw32-clang++.exe"
Write-Host "C++ x64 环境就绪：$env:IOTCC_CPP_COMPILER"
& $env:IOTCC_CPP_COMPILER --version | Select-Object -First 1
& "$cmake\bin\cmake.exe" --version | Select-Object -First 1
Write-Host "Ninja $( & "$ninja\ninja.exe" --version )"
