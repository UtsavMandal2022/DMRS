cmake_minimum_required(VERSION 3.20)
project(tickreplay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(TR_PYTHON "Build the pybind11 Python module" ON)
option(TR_NATIVE "Tune for the build machine (-march/-mcpu=native)" OFF)
option(TR_SANITIZE "Build with ASan + UBSan" OFF)

add_compile_options(-Wall -Wextra -Wpedantic)
# Determinism: forbid FMA contraction and value-changing FP optimisations so
# model outputs (and therefore strategy decisions) are bit-identical across
# compilers and CPUs.
add_compile_options(-ffp-contract=off -fno-fast-math)
if(TR_NATIVE)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
    add_compile_options(-mcpu=native)
  else()
    add_compile_options(-march=native)
  endif()
endif()
if(TR_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(tr_core
  src/book_manager.cpp
  src/exchange.cpp
  src/simulator.cpp
  src/gbdt.cpp
  src/generator.cpp)
target_include_directories(tr_core PUBLIC include)

foreach(app gen replay bench features check)
  add_executable(tr_${app} apps/${app}.cpp)
  target_link_libraries(tr_${app} PRIVATE tr_core)
endforeach()

enable_testing()
add_executable(tr_tests tests/test_main.cpp tests/test_parser.cpp tests/test_book.cpp
  tests/test_exchange.cpp tests/test_determinism.cpp tests/test_gbdt.cpp)
target_link_libraries(tr_tests PRIVATE tr_core)
add_test(NAME unit COMMAND tr_tests)

if(TR_PYTHON)
  find_package(Python 3.9 COMPONENTS Interpreter Development.Module QUIET)
  if(Python_FOUND)
    execute_process(COMMAND ${Python_EXECUTABLE} -m pybind11 --cmakedir
      OUTPUT_VARIABLE pybind11_DIR OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    find_package(pybind11 CONFIG QUIET)
  endif()
  if(pybind11_FOUND)
    pybind11_add_module(tickreplay python/bindings.cpp)
    target_link_libraries(tickreplay PRIVATE tr_core)
  else()
    message(STATUS "pybind11 not found: Python module disabled")
  endif()
endif()
