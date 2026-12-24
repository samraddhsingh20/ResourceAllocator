cmake_minimum_required(VERSION 3.20)
project(ResourceAllocator VERSION 2.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(RALLOC_BUILD_TESTS "Build the tests" ON)
option(RALLOC_BUILD_BENCHMARKS "Build the benchmarks" ON)
set(RALLOC_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. thread or address,undefined")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Threads REQUIRED)
include(FetchContent)

if(RALLOC_SANITIZE)
  add_compile_options(-fsanitize=${RALLOC_SANITIZE} -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=${RALLOC_SANITIZE})
endif()

add_library(ralloc INTERFACE)
target_include_directories(ralloc INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ralloc INTERFACE Threads::Threads)

add_library(ralloc_warnings INTERFACE)
target_compile_options(ralloc_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)

if(RALLOC_BUILD_TESTS)
  enable_testing()
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2)
  FetchContent_MakeAvailable(googletest)
  include(GoogleTest)

  add_executable(ralloc_tests tests/heap_test.cpp tests/allocator_test.cpp tests/scheduler_test.cpp)
  target_link_libraries(ralloc_tests PRIVATE ralloc ralloc_warnings GTest::gtest_main)
  gtest_discover_tests(ralloc_tests)

  add_executable(bounded_work_test tests/bounded_work_test.cpp)
  target_compile_definitions(bounded_work_test PRIVATE RALLOC_COUNT_STEPS=1)
  target_link_libraries(bounded_work_test PRIVATE ralloc ralloc_warnings GTest::gtest_main)
  gtest_discover_tests(bounded_work_test)

  add_executable(no_alloc_test tests/no_alloc_test.cpp)
  target_link_libraries(no_alloc_test PRIVATE ralloc ralloc_warnings)
  add_test(NAME HotPathNeverAllocates COMMAND no_alloc_test)
endif()

if(RALLOC_BUILD_BENCHMARKS)
  set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(benchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG v1.8.3)
  FetchContent_MakeAvailable(benchmark)

  foreach(name crossover_bench latency_bench)
    add_executable(${name} benchmarks/${name}.cpp)
    target_link_libraries(${name} PRIVATE ralloc ralloc_warnings benchmark::benchmark_main)
  endforeach()

  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(tail_audit benchmarks/tail_audit.cpp)
    target_compile_definitions(tail_audit PRIVATE RALLOC_COUNT_STEPS=1)
    target_link_libraries(tail_audit PRIVATE ralloc ralloc_warnings)
  endif()
endif()
