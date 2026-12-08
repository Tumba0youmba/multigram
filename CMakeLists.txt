cmake_minimum_required(VERSION 3.15)
project(Multigram CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Статическая сборка: один exe, без лишних dll
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

find_package(Td CONFIG REQUIRED)

add_executable(Multigram multigram.cpp)
target_compile_definitions(Multigram PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(Multigram PRIVATE /utf-8)
endif()
target_link_libraries(Multigram PRIVATE Td::TdJsonStatic)
