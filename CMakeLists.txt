# The C++ engine and its Python binding. `make compile` is the way in.
cmake_minimum_required(VERSION 3.28)
project(chunksim LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# **Parity with Python is bit for bit**, so nothing may reassociate or fuse a
# floating-point operation: no -ffast-math, and contraction off, since a fused
# multiply-add rounds once where Python rounds twice.
if(MSVC)
  add_compile_options(/W4 /fp:precise /utf-8)
else()
  add_compile_options(-Wall -Wextra -ffp-contract=off)
endif()
option(CHUNKSIM_SANITIZE "Build with ASan and UBSan" OFF)
if(CHUNKSIM_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS src/chunksim/engine/*.cpp)
add_library(chunksim_engine STATIC ${ENGINE_SOURCES})
target_include_directories(chunksim_engine PUBLIC src/chunksim/engine)

find_package(Python 3.14 REQUIRED COMPONENTS Interpreter Development.Module)
execute_process(COMMAND ${Python_EXECUTABLE} -m nanobind --cmake_dir
                OUTPUT_STRIP_TRAILING_WHITESPACE OUTPUT_VARIABLE nanobind_ROOT)
find_package(nanobind CONFIG REQUIRED)
nanobind_add_module(_engine NB_STATIC NOMINSIZE src/chunksim/binding/module.cpp)
target_include_directories(_engine PRIVATE src/chunksim)
target_link_libraries(_engine PRIVATE chunksim_engine)
set_target_properties(_engine PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/src/chunksim)
