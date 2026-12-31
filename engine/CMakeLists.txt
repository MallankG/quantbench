cmake_minimum_required(VERSION 3.25)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
project(QuantBench VERSION 1.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
option(QB_NATIVE "Tune for this exact CPU (-march=native)" ON)
option(QB_WERROR "Treat warnings as errors" OFF)
option(QB_FUZZ "Build libFuzzer targets (clang only)" OFF)
option(QB_RACE "Build the races against other libraries (FastPFor)" OFF)
set(QB_SANITIZE "" CACHE STRING "address,undefined or thread")
set(QB_LATENCYENGINE_DIR "" CACHE PATH "A local LatencyEngine checkout, instead of downloading it")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Threads REQUIRED)

include(FetchContent)
# LatencyEngine is pinned to one commit and moved forward on purpose.
set(QB_LATENCYENGINE_COMMIT f776d12edbb3704ecd94af585275d7274bc4d902)
set(LE_NATIVE ${QB_NATIVE} CACHE BOOL "" FORCE)
set(LE_LIBRARY_ONLY ON CACHE BOOL "" FORCE)
if(QB_LATENCYENGINE_DIR)
  add_subdirectory(${QB_LATENCYENGINE_DIR}/engine latencyengine EXCLUDE_FROM_ALL)
else()
  FetchContent_Declare(latencyengine
    GIT_REPOSITORY https://github.com/MallankG/LatencyEngine
    GIT_TAG ${QB_LATENCYENGINE_COMMIT} SOURCE_SUBDIR engine)
  FetchContent_MakeAvailable(latencyengine)
endif()
FetchContent_Declare(json
  GIT_REPOSITORY https://github.com/nlohmann/json GIT_TAG v3.11.3 GIT_SHALLOW ON SYSTEM)
FetchContent_Declare(httplib
  GIT_REPOSITORY https://github.com/yhirose/cpp-httplib GIT_TAG v0.24.0 GIT_SHALLOW ON SYSTEM)
set(JSON_BuildTests OFF CACHE INTERNAL "")
foreach(extra OPENSSL ZLIB BROTLI ZSTD)  # the web host in front of us does TLS and compression
  set(HTTPLIB_USE_${extra}_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
endforeach()
# Asking for names in the background makes its client fail now and then (seen in the tests).
set(HTTPLIB_USE_NON_BLOCKING_GETADDRINFO OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(json httplib)

# Header-only: every hot function is visible for inlining.
add_library(qb INTERFACE)
target_include_directories(qb INTERFACE include)
target_link_libraries(qb INTERFACE le nlohmann_json::nlohmann_json Threads::Threads)
target_compile_options(qb INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
# Whether a * b + c is rounded once or twice must not depend on the CPU that this is built
# for, or two machines disagree in the last digit. Where we want one step, we write fma().
target_compile_options(qb INTERFACE -ffp-contract=off)
if(QB_WERROR)
  target_compile_options(qb INTERFACE -Werror)
endif()
if(QB_NATIVE)
  target_compile_options(qb INTERFACE -march=native)
else()
  # The oldest CPUs we care about: Haswell, 2013. SIMD code needs AVX2.
  target_compile_options(qb INTERFACE -march=x86-64-v3)
endif()
if(QB_SANITIZE)
  target_compile_options(qb INTERFACE -fsanitize=${QB_SANITIZE} -fno-omit-frame-pointer -g)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")  # with sanitizers, GCC 13 warns about its own <regex>
    target_compile_options(qb INTERFACE -Wno-maybe-uninitialized)
  endif()
  target_link_options(qb INTERFACE -fsanitize=${QB_SANITIZE})
endif()
set(QB_COMMIT_OVERRIDE "" CACHE STRING "The commit, where there is no git folder to ask")
execute_process(COMMAND git rev-parse --short=12 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  OUTPUT_VARIABLE QB_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(QB_COMMIT_OVERRIDE)
  string(SUBSTRING "${QB_COMMIT_OVERRIDE}" 0 12 QB_COMMIT)
elseif(NOT QB_COMMIT)
  set(QB_COMMIT "unknown")
endif()
# Included only where a result or an answer names its version, so that a new
# commit does not rebuild everything.
configure_file(cmake/commit.hpp.in generated/qb/commit.hpp)
target_include_directories(qb INTERFACE ${CMAKE_CURRENT_BINARY_DIR}/generated)

# Each .cpp in these folders becomes one program with the same name.
foreach(dir apps bench)
  file(GLOB sources CONFIGURE_DEPENDS ${dir}/*.cpp)
  foreach(src ${sources})
    get_filename_component(name ${src} NAME_WE)
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE qb httplib::httplib)
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${dir})
  endforeach()
endforeach()

include(CTest)
if(BUILD_TESTING)
  find_package(GTest QUIET)
  if(NOT GTest_FOUND)
    FetchContent_Declare(googletest
      GIT_REPOSITORY https://github.com/google/googletest GIT_TAG v1.15.2 GIT_SHALLOW ON)
    FetchContent_MakeAvailable(googletest)
  endif()
  include(GoogleTest)
  # One test program per file, so that parts can be built and run alone.
  file(GLOB test_sources CONFIGURE_DEPENDS tests/*.cpp)
  foreach(src ${test_sources})
    get_filename_component(name ${src} NAME_WE)
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE qb httplib::httplib GTest::gtest_main)
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tests)
    if(name STREQUAL test_cluster_run)  # it starts, freezes and kills the real programs
      add_dependencies(${name} qb_coordinator qb_worker qb_sweep qb_make_demo)
      target_compile_definitions(${name} PRIVATE QB_APPS="${CMAKE_BINARY_DIR}/apps")
    endif()
    gtest_discover_tests(${name} DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 300)
  endforeach()
endif()

if(QB_FUZZ)
  file(GLOB fuzz_sources CONFIGURE_DEPENDS fuzz/*.cpp)
  foreach(src ${fuzz_sources})
    get_filename_component(name ${src} NAME_WE)
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE qb)
    target_compile_options(${name} PRIVATE -fsanitize=fuzzer,address,undefined -g)
    target_link_options(${name} PRIVATE -fsanitize=fuzzer,address,undefined)
  endforeach()
endif()

if(QB_RACE)
  add_subdirectory(race)
endif()
