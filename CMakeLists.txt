# The C++ engine, the `chunksim` program over it, and the Python binding the GUI
# uses. `make engine` is the way in from a checkout, and `pip install` from anywhere.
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
if(WIN32)
  target_compile_definitions(chunksim_engine PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
find_package(zstd CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(CURL REQUIRED)
# Not every distribution ships PCRE2's own CMake package, so it is found by name.
find_path(PCRE2_INCLUDE pcre2.h REQUIRED)
find_library(PCRE2_LIBRARY NAMES pcre2-8 pcre2-8-static REQUIRED)
if(VCPKG_TARGET_TRIPLET MATCHES "static")
  target_compile_definitions(chunksim_engine PRIVATE PCRE2_STATIC)
endif()
target_link_libraries(chunksim_engine PRIVATE $<IF:$<TARGET_EXISTS:zstd::libzstd_shared>,zstd::libzstd_shared,zstd::libzstd_static> CURL::libcurl ${PCRE2_LIBRARY} PUBLIC Threads::Threads)
target_include_directories(chunksim_engine PRIVATE ${PCRE2_INCLUDE})
target_compile_definitions(chunksim_engine PRIVATE CHUNKSIM_PACKAGE_DIR="${CMAKE_SOURCE_DIR}/src/chunksim")

# The combat calculator is a separate project, and optional: without it fights
# keep their scraped rates. Any checkout of `osrs-dps` with a `cpp/` will do.
set(OSRS_DPS_DIR "" CACHE PATH "A checkout of osrs-dps; empty looks beside this one")
foreach(candidate IN ITEMS "${OSRS_DPS_DIR}" "${CMAKE_SOURCE_DIR}/../osrs-dps" "${CMAKE_SOURCE_DIR}/../osrsdps")
  if(candidate AND EXISTS "${candidate}/cpp/CMakeLists.txt" AND NOT TARGET osrs_dps)
    add_subdirectory("${candidate}/cpp" osrs_dps EXCLUDE_FROM_ALL)
  endif()
endforeach()
option(CHUNKSIM_WITH_DPS "Link osrs-dps where a checkout is found" ON)
if(CHUNKSIM_WITH_DPS AND TARGET osrs_dps)
  target_link_libraries(chunksim_engine PRIVATE osrs_dps)
  # A stored price belongs to the calculator that made it, so its sources are part of the key.
  get_target_property(DPS_ROOT osrs_dps SOURCE_DIR)
  file(GLOB_RECURSE DPS_SOURCES CONFIGURE_DEPENDS ${DPS_ROOT}/*.cpp ${DPS_ROOT}/*.hpp)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${DPS_SOURCES})
  set(DPS_HASHES "")
  foreach(source IN LISTS DPS_SOURCES)
    file(SHA256 ${source} hash)
    string(APPEND DPS_HASHES ${hash})
  endforeach()
  string(SHA256 DPS_DIGEST "${DPS_HASHES}")
  string(SUBSTRING ${DPS_DIGEST} 0 16 DPS_DIGEST)
  target_compile_definitions(chunksim_engine PRIVATE CHUNKSIM_DPS)
  file(STRINGS ${DPS_ROOT}/../pyproject.toml DPS_VERSION REGEX "^version = ")
  string(REGEX REPLACE "^version = \"(.*)\"$" "\\1" DPS_VERSION "${DPS_VERSION}")
  set_source_files_properties(src/chunksim/engine/costing/dps_bridge.cpp PROPERTIES
                              COMPILE_DEFINITIONS "CHUNKSIM_DPS_VERSION=\"${DPS_VERSION}\"")
  set_source_files_properties(src/chunksim/engine/store/derived_cache.cpp PROPERTIES
                              COMPILE_DEFINITIONS "CHUNKSIM_DPS_DIGEST=\"${DPS_DIGEST}\"")
else()
  message(STATUS "osrs-dps not found: building without the combat calculator")
endif()

file(GLOB CLI_SOURCES CONFIGURE_DEPENDS src/chunksim/cli2/*.cpp)
add_executable(chunksim ${CLI_SOURCES})
target_include_directories(chunksim PRIVATE src/chunksim)
target_link_libraries(chunksim PRIVATE chunksim_engine)

find_package(Python 3.14 REQUIRED COMPONENTS Interpreter Development.Module)
execute_process(COMMAND ${Python_EXECUTABLE} -m nanobind --cmake_dir
                OUTPUT_STRIP_TRAILING_WHITESPACE OUTPUT_VARIABLE nanobind_ROOT)
find_package(nanobind CONFIG REQUIRED)
nanobind_add_module(_engine NB_STATIC NOMINSIZE src/chunksim/binding/module.cpp)
target_include_directories(_engine PRIVATE src/chunksim)
target_link_libraries(_engine PRIVATE chunksim_engine)
if(MSVC)
  target_compile_options(_engine PRIVATE /bigobj)
endif()

# A wheel carries both. **Anything built from a checkout puts the binding into the
# source tree instead**, an editable install included: there it has to be the one
# file `make engine` rewrites, or the GUI would go on importing the copy made on
# the day it was installed.
if(SKBUILD_STATE STREQUAL "wheel")
  install(TARGETS _engine LIBRARY DESTINATION chunksim)
else()
  set_target_properties(_engine PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/src/chunksim)
endif()
if(SKBUILD)
  install(TARGETS chunksim RUNTIME DESTINATION ${SKBUILD_SCRIPTS_DIR})
endif()
