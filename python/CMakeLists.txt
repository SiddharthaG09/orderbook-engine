cmake_minimum_required(VERSION 3.24)
project(lob_python LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(pybind11 CONFIG REQUIRED)

pybind11_add_module(_lob src/bindings.cpp)
target_include_directories(_lob PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_compile_options(_lob PRIVATE -Wall -Wextra -Werror -Wshadow)

install(TARGETS _lob DESTINATION lob)
