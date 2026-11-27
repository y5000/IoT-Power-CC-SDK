cmake_minimum_required(VERSION 3.20)
project(IoTPowerCppSample LANGUAGES CXX)

add_executable(IoTPowerCppSample WIN32 main.cpp)
target_compile_features(IoTPowerCppSample PRIVATE cxx_std_17)
target_compile_options(IoTPowerCppSample PRIVATE -Wall -Wextra)
target_link_options(IoTPowerCppSample PRIVATE -municode -static)
target_link_libraries(IoTPowerCppSample PRIVATE bcrypt)
