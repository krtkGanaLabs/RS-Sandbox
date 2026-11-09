# ChangeSet (beta): a change as symbols, with what each one reaches, for the PR review and the test side bar.
# Builds on its own against the repository's RSCore; the main build does not include this folder.
#
#   cmake -S beta/ChangeSet -B build/changeset -DSQLITE_DIR=<repo>/third_party/sqlite
#   cmake --build build/changeset && build/changeset/RedSquirrelChangeSetTests

cmake_minimum_required(VERSION 3.20)
project(RedSquirrelChangeSet LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CHANGESET_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RedSquirrel repository root")
if(NOT DEFINED SQLITE_DIR)
    set(SQLITE_DIR "${CHANGESET_REPO_ROOT}/third_party/sqlite" CACHE PATH "SQLite amalgamation")
endif()
add_subdirectory(${CHANGESET_REPO_ROOT}/RSCore ${CMAKE_BINARY_DIR}/RSCore EXCLUDE_FROM_ALL)

add_library(RedSquirrelChangeSet STATIC ChangeSet/RedSquirrelChangeSet.cpp)
target_include_directories(RedSquirrelChangeSet PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/ChangeSet)
target_link_libraries(RedSquirrelChangeSet PUBLIC RSCore)
if(MSVC)
    target_compile_options(RedSquirrelChangeSet PRIVATE /W4 /WX /utf-8 /permissive-)
else()
    target_compile_options(RedSquirrelChangeSet PRIVATE -Wall -Wextra -Werror)
endif()

if(NOT TARGET GTest::gtest_main)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CHANGESET_REPO_ROOT}/third_party/googletest ${CMAKE_BINARY_DIR}/googletest EXCLUDE_FROM_ALL)
endif()
add_executable(RedSquirrelChangeSetTests Tests/RedSquirrelChangeSetTests.cpp)
target_link_libraries(RedSquirrelChangeSetTests PRIVATE RedSquirrelChangeSet GTest::gtest_main)
enable_testing()
add_test(NAME RedSquirrelChangeSetTests COMMAND RedSquirrelChangeSetTests)
