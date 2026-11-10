# TestBench (beta): RedSquirrel's integration test bench. Suites as data, runs with reports and history, APACE steps
# straight over its remote-control port in C++ behind RS Guard. Builds on its own; the main build does not include it.
#
#   cmake -S beta/TestBench -B build/testbench && cmake --build build/testbench && ctest --test-dir build/testbench

cmake_minimum_required(VERSION 3.20)
project(TestBench LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(TESTBENCH_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RedSquirrel repository root")
set(TESTBENCH_RSGUARD_DIR "${TESTBENCH_REPO_ROOT}/beta/RSGuard" CACHE PATH "RS Guard (the verb table and its rules)")
set(TESTBENCH_JSON_DIR "${TESTBENCH_REPO_ROOT}/third_party" CACHE PATH "Folder holding nlohmann/json.hpp")
set(TESTBENCH_GTEST_DIR "${TESTBENCH_REPO_ROOT}/third_party/googletest" CACHE PATH "googletest sources")
option(TESTBENCH_BUILD_TESTS "Build the tests" ON)

if(MSVC)
    set(testbench_warnings /W4 /WX /utf-8 /permissive-)
else()
    set(testbench_warnings -Wall -Wextra -Werror)
endif()

set(RSGUARD_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory(${TESTBENCH_RSGUARD_DIR} ${CMAKE_BINARY_DIR}/RSGuard EXCLUDE_FROM_ALL)

add_library(TestBench STATIC
    TestBench/TestSuite.cpp
    TestBench/Support.cpp
    TestBench/ApaceLink.cpp
    TestBench/TestRunner.cpp
    TestBench/Png.cpp
    TestBench/ApaceLog.cpp
    TestBench/ProcessCatalog.cpp
    TestBench/Evidence.cpp
    TestBench/AppControl.cpp)
target_include_directories(TestBench PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${TESTBENCH_JSON_DIR})
target_link_libraries(TestBench PUBLIC RSGuard)
if(WIN32)
    target_link_libraries(TestBench PUBLIC ws2_32 gdi32 user32)
    target_compile_definitions(TestBench PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
target_compile_options(TestBench PRIVATE ${testbench_warnings})

add_executable(rstest Tools/rstest_main.cpp)
target_link_libraries(rstest PRIVATE TestBench)
target_compile_options(rstest PRIVATE ${testbench_warnings})

# A stand-in for APACE's remote-control hook: tests, and trying suites on a PC without APACE.
find_package(Threads REQUIRED)
target_link_libraries(TestBench PUBLIC Threads::Threads)
add_executable(fake_apace Tools/fake_apace.cpp)
if(WIN32)
    target_link_libraries(fake_apace PRIVATE ws2_32)
endif()
target_compile_options(fake_apace PRIVATE ${testbench_warnings})

if(TESTBENCH_BUILD_TESTS)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    add_subdirectory(${TESTBENCH_GTEST_DIR} ${CMAKE_BINARY_DIR}/googletest EXCLUDE_FROM_ALL)
    add_executable(TestBenchTests Tests/TestBenchTests.cpp)
    target_link_libraries(TestBenchTests PRIVATE TestBench GTest::gtest_main)
    add_dependencies(TestBenchTests fake_apace)
    target_compile_definitions(TestBenchTests PRIVATE TESTBENCH_FAKE_APACE="$<TARGET_FILE:fake_apace>")
    enable_testing()
    add_test(NAME TestBenchTests COMMAND TestBenchTests)
endif()
