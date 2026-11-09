# AnswerEval (beta): score assistants with and without RedSquirrel's tools, and count their tokens.
# Builds on its own; the main RedSquirrel build does not include this folder.

cmake_minimum_required(VERSION 3.20)
project(AnswerEval LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ANSWEREVAL_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RedSquirrel repository root")
set(ANSWEREVAL_JSON_DIR "${ANSWEREVAL_REPO_ROOT}/third_party" CACHE PATH "Folder holding nlohmann/json.hpp")
set(ANSWEREVAL_GTEST_DIR "${ANSWEREVAL_REPO_ROOT}/third_party/googletest" CACHE PATH "googletest sources")
option(ANSWEREVAL_BUILD_TESTS "Build the tests" ON)

if(MSVC)
    set(answereval_warnings /W4 /WX /utf-8 /permissive-)
else()
    set(answereval_warnings -Wall -Wextra -Werror)
endif()

add_library(AnswerEval STATIC
    AnswerEval/AnswerEvalData.cpp
    AnswerEval/AnswerEvalProcess.cpp
    AnswerEval/AnswerEvalScore.cpp)
target_include_directories(AnswerEval PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${ANSWEREVAL_JSON_DIR})
target_compile_options(AnswerEval PRIVATE ${answereval_warnings})

add_executable(rseval Tools/rseval_main.cpp)
target_link_libraries(rseval PRIVATE AnswerEval)

if(ANSWEREVAL_BUILD_TESTS)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    add_subdirectory(${ANSWEREVAL_GTEST_DIR} ${CMAKE_BINARY_DIR}/googletest EXCLUDE_FROM_ALL)
    add_executable(AnswerEvalTests Tests/AnswerEvalTests.cpp)
    target_link_libraries(AnswerEvalTests PRIVATE AnswerEval GTest::gtest_main)
    enable_testing()
    add_test(NAME AnswerEvalTests COMMAND AnswerEvalTests)
endif()
