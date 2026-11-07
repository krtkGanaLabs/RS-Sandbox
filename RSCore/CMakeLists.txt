# RSCore: everything except the UI. Plain C++20 plus sqlite3, so the same
# sources build standalone here and inside APACE (whose ExternalLibraries has sqlite3).
cmake_minimum_required(VERSION 3.20)
project(RSCore LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Point at a folder holding sqlite3.c/sqlite3.h (e.g. APACE's ExternalLibraries/src/SQLite);
# without it a system SQLite is used.
set(SQLITE_DIR "" CACHE PATH "Folder with the sqlite3.c amalgamation")

if(SQLITE_DIR)
    add_library(RedSquirrelSqlite STATIC "${SQLITE_DIR}/sqlite3.c")
    target_include_directories(RedSquirrelSqlite PUBLIC "${SQLITE_DIR}")
    target_compile_definitions(RedSquirrelSqlite PUBLIC SQLITE_ENABLE_FTS5 SQLITE_THREADSAFE=1)
    set(REDSQUIRREL_SQLITE RedSquirrelSqlite)
else()
    find_package(SQLite3 REQUIRED)
    set(REDSQUIRREL_SQLITE SQLite::SQLite3)
endif()

add_library(RSCore STATIC
    RSCore.cpp
    Common/RedSquirrelHash.cpp
    Common/RedSquirrelIds.cpp
    Common/RedSquirrelLog.cpp
    Storage/RedSquirrelDatabase.cpp
    Storage/RedSquirrelMigrations.cpp
    Storage/RedSquirrelRepositoryStore.cpp
    Storage/RedSquirrelWorkingSetStore.cpp
    Index/RedSquirrelFileRules.cpp
    Index/RedSquirrelIndexWatcher.cpp
    Index/RedSquirrelScanner.cpp
)
target_include_directories(RSCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/Common"
    "${CMAKE_CURRENT_SOURCE_DIR}/Storage"
    "${CMAKE_CURRENT_SOURCE_DIR}/Index"
)
target_link_libraries(RSCore PUBLIC ${REDSQUIRREL_SQLITE})
if(MSVC)
    target_compile_options(RSCore PRIVATE /W3 /WX /utf-8)
else()
    target_compile_options(RSCore PRIVATE -Wall -Wextra -Werror)
endif()

find_package(GTest CONFIG QUIET)
if(GTest_FOUND)
    add_executable(RSCoreTests
        Tests/RedSquirrelHashTests.cpp
        Tests/RedSquirrelIndexTests.cpp
        Tests/RedSquirrelStorageTests.cpp
    )
    target_link_libraries(RSCoreTests PRIVATE RSCore GTest::gtest_main)
    enable_testing()
    add_test(NAME RSCoreTests COMMAND RSCoreTests)
endif()
