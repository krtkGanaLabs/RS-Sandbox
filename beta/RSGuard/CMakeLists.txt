# RS Guard (beta): the guard library for APACE's remote control, plus its build-time tool.
# Builds on its own; the main RedSquirrel build does not include this folder.
#
#   cmake -S beta/RSGuard -B build/rsguard && cmake --build build/rsguard && ctest --test-dir build/rsguard
#
# RSGuard (the library) has no dependencies beyond the C++20 standard library: it is what APACE links.
# rsguard (the tool) and the tests also use nlohmann/json and googletest.

cmake_minimum_required(VERSION 3.20)
project(RSGuard LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(RSGUARD_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RedSquirrel repository root")
set(RSGUARD_JSON_DIR "${RSGUARD_REPO_ROOT}/third_party" CACHE PATH "Folder holding nlohmann/json.hpp")
set(RSGUARD_GTEST_DIR "${RSGUARD_REPO_ROOT}/third_party/googletest" CACHE PATH "googletest sources")
option(RSGUARD_BUILD_TOOLS "Build the rsguard tool and the tests" ON)

if(MSVC)
    set(rsguard_warnings /W4 /WX /utf-8 /permissive-)
else()
    set(rsguard_warnings -Wall -Wextra -Werror)
endif()

# ---- the guard: what APACE links ----
add_library(RSGuard STATIC
    RSGuard/RSGuard.cpp
    RSGuard/RSGuardVerbTable.cpp)
target_include_directories(RSGuard PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(RSGuard PRIVATE ${rsguard_warnings})

if(RSGUARD_BUILD_TOOLS)
    add_library(RSGuardVerbSets STATIC Tools/VerbSets.cpp)
    target_include_directories(RSGuardVerbSets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/Tools ${RSGUARD_JSON_DIR})
    target_compile_options(RSGuardVerbSets PRIVATE ${rsguard_warnings})

    add_executable(rsguard Tools/rsguard_main.cpp)
    target_link_libraries(rsguard PRIVATE RSGuard RSGuardVerbSets)

    # The checked-in table must match the verb files.
    add_custom_target(rsguard_verify ALL
        COMMAND rsguard verify ${CMAKE_CURRENT_SOURCE_DIR}/verbs ${CMAKE_CURRENT_SOURCE_DIR}/RSGuard/RSGuardVerbTable.inl
        DEPENDS rsguard
        COMMENT "Checking RSGuardVerbTable.inl against verbs/*.json")

    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    add_subdirectory(${RSGUARD_GTEST_DIR} ${CMAKE_BINARY_DIR}/googletest EXCLUDE_FROM_ALL)
    add_executable(RSGuardTests Tests/RSGuardTests.cpp Tests/VerbSetTests.cpp)
    target_link_libraries(RSGuardTests PRIVATE RSGuard RSGuardVerbSets GTest::gtest_main)
    target_compile_definitions(RSGuardTests PRIVATE RSGUARD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    enable_testing()
    add_test(NAME RSGuardTests COMMAND RSGuardTests)
endif()
