# SPDX-FileCopyrightText: Copyright © 2026 Paul Bowen-Huggett
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.21)

project(cobs VERSION 1.0 LANGUAGES CXX)

add_library(cobs INTERFACE)
target_sources(cobs INTERFACE cobs.hpp)
target_include_directories(cobs INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(cobs INTERFACE cxx_std_20)

# The rest is for the tests, which a project that uses cobs doesn't need
if(NOT PROJECT_IS_TOP_LEVEL)
  return()
endif()

# FuzzTest needs Clang, or GCC for unit test mode only. To fuzz, rather than run each fuzz test briefly as a unit test,
# also set FUZZTEST_FUZZING_MODE.
option(COBS_FUZZTEST "Add the fuzz tests, which use FuzzTest, to cobs-test" OFF)

include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.17.0
  GIT_SHALLOW TRUE
)
# Use the same MSVC runtime library as the rest of the project
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

# Sets the C++ standard of every target in a directory and its subdirectories
function(set_directory_cxx_standard dir standard)
  get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
  if(targets)
    set_target_properties(${targets} PROPERTIES CXX_STANDARD ${standard})
  endif()
  get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(subdir IN LISTS subdirs)
    set_directory_cxx_standard("${subdir}" ${standard})
  endforeach()
endfunction()

if(COBS_FUZZTEST)
  FetchContent_Declare(
    fuzztest
    GIT_REPOSITORY https://github.com/google/fuzztest.git
    GIT_TAG 2026-06-29
    GIT_SHALLOW TRUE
  )
  # Must come before googletest is made available: FuzzTest needs it to be built with Abseil support
  FetchContent_MakeAvailable(fuzztest)
  # FuzzTest builds itself and its dependencies as C++17. Abseil's ABI depends on the language standard, so they must
  # match cobs-test or it won't link.
  set_directory_cxx_standard("${fuzztest_SOURCE_DIR}" 23)
  # Adds the sanitizer and coverage flags if FUZZTEST_FUZZING_MODE is on
  fuzztest_setup_fuzzing_flags()
endif()
FetchContent_MakeAvailable(googletest)

enable_testing()
include(GoogleTest)

add_executable(cobs-test)
target_sources(cobs-test PRIVATE cobs-test.cpp)
target_compile_features(cobs-test PRIVATE cxx_std_23)
target_link_libraries(cobs-test PRIVATE cobs GTest::gmock)
if(COBS_FUZZTEST)
  target_sources(cobs-test PRIVATE fuzz.cpp)
  link_fuzztest(cobs-test)  # Provides main()
else()
  target_link_libraries(cobs-test PRIVATE GTest::gmock_main)
endif()
gtest_discover_tests(cobs-test)
