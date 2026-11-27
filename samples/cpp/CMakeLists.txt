cmake_minimum_required(VERSION 3.20)
project(IoTPowerCppSample LANGUAGES CXX)

add_executable(IoTPowerCppSample WIN32 main.cpp winusb_device.cpp)
target_compile_features(IoTPowerCppSample PRIVATE cxx_std_17)
target_compile_options(IoTPowerCppSample PRIVATE -Wall -Wextra)
target_link_options(IoTPowerCppSample PRIVATE -municode -static)
target_link_libraries(IoTPowerCppSample PRIVATE setupapi winusb)

add_executable(IoTPowerWinUsbProbe winusb_probe.cpp)
target_compile_features(IoTPowerWinUsbProbe PRIVATE cxx_std_17)
target_compile_options(IoTPowerWinUsbProbe PRIVATE -Wall -Wextra)
target_link_options(IoTPowerWinUsbProbe PRIVATE -static)
target_link_libraries(IoTPowerWinUsbProbe PRIVATE setupapi winusb)
