# SPDX-FileCopyrightText: Copyright © 2026 Paul Bowen-Huggett
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.16)

project(cobs VERSION 1.0 SPDX_LICENSE MIT LANGUAGES CXX)

add_library(cobs INTERFACE)
target_sources(cobs INTERFACE cobs.hpp)

include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.17.0
  GIT_SHALLOW TRUE
)
# Use the same MSVC runtime library as the rest of the project
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()
include(GoogleTest)

add_executable(cobs-test)
target_sources(cobs-test PRIVATE main.cpp)
target_compile_features(cobs-test PRIVATE cxx_std_23)
target_link_libraries(cobs-test PRIVATE cobs GTest::gmock_main)
gtest_discover_tests(cobs-test)
