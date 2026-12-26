# Races our compression against FastPFor (Daniel Lemire and others, Apache 2.0).
# Built only with -DQB_RACE=ON. Nothing of FastPFor is part of this repository:
# it is downloaded at one fixed commit, or taken from a folder you name.
set(QB_FASTPFOR_DIR "" CACHE PATH "A local FastPFor checkout, instead of downloading it")
set(QB_FASTPFOR_COMMIT 738f563d9fb653ad5183d40c2720d4c9fdadc2ad)
if(QB_FASTPFOR_DIR)
  set(fastpfor ${QB_FASTPFOR_DIR})
else()
  FetchContent_Declare(fastpfor GIT_REPOSITORY https://github.com/lemire/FastPFor
    GIT_TAG ${QB_FASTPFOR_COMMIT}
    SOURCE_SUBDIR no-cmake)  # only the files: its own build downloads more
  FetchContent_MakeAvailable(fastpfor)
  set(fastpfor ${fastpfor_SOURCE_DIR})
endif()

# The four files that its SIMD codecs need, with the same CPU flags as ours.
add_library(fastpfor_simd STATIC
  ${fastpfor}/src/bitpacking.cpp ${fastpfor}/src/bitpackingaligned.cpp
  ${fastpfor}/src/simdbitpacking.cpp ${fastpfor}/src/simdunalignedbitpacking.cpp)
target_include_directories(fastpfor_simd SYSTEM PUBLIC ${fastpfor}/headers)
if(QB_NATIVE)
  target_compile_options(fastpfor_simd PRIVATE -w -march=native)
else()
  target_compile_options(fastpfor_simd PRIVATE -w -march=x86-64-v3)
endif()

add_executable(race_fastpfor race_fastpfor.cpp)
target_include_directories(race_fastpfor PRIVATE ../bench)
target_link_libraries(race_fastpfor PRIVATE qb fastpfor_simd)
