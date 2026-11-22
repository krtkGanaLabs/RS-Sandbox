# RedSquirrel: open this folder in Visual Studio (Open a local folder; CMakePresets.json gives x64 Debug and Release,
# standalone or with APACE), write Visual Studio solutions with tools\solutions.cmd, or run
#   cmake -S . -B build-ui -DREDSQUIRREL_WITH_DREY=ON -DREDSQUIRREL_WITH_TESTBENCH=ON
# The app is ui/imgui; it builds RSCore, and Drey and TestBench when asked. The beta/ folders keep their own
# CMakeLists for building them alone; they are not part of this build.
cmake_minimum_required(VERSION 3.20)
project(RedSquirrel LANGUAGES C CXX)
# A build folder keeps the library paths it found the first time. When the RedSquirrel folder is renamed or moved
# (RedSquirrel_0.9.4 -> RedSquirrel_0.9.5), those paths point nowhere; forget them so they are found again.
foreach(_remembered SQLITE_DIR REDSQUIRREL_THIRD_PARTY TINYXML2_FROM_HOST APACE_DIR GLFW_DIR IMGUI_DIR NLOHMANN_INCLUDE_DIR
        GTEST_ROOT TESTBENCH_REPO_ROOT TESTBENCH_RSGUARD_DIR TESTBENCH_JSON_DIR TESTBENCH_GTEST_DIR)
    if(DEFINED CACHE{${_remembered}} AND NOT "$CACHE{${_remembered}}" STREQUAL "" AND NOT EXISTS "$CACHE{${_remembered}}")
        message(STATUS "RedSquirrel: ${_remembered}=$CACHE{${_remembered}} is gone; looking for it again")
        unset(${_remembered} CACHE)
    endif()
endforeach()
# MSVC reads sources as the ANSI code page unless told otherwise, which garbles every UTF-8 literal in the UI
# ("Settings › Connections"). Set it here so every target below gets it, not only the ones that list it themselves.
if(MSVC)
    add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    # Release keeps a PDB next to the exe (never packaged) so thread-check lines and crash stacks name their functions.
    add_compile_options($<$<CONFIG:Release>:/Zi> $<$<CONFIG:Release>:/FS>)
    add_link_options($<$<CONFIG:Release>:/DEBUG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
endif()
# Faster builds. REDSQUIRREL_PCH precompiles a small, stable set of headers (standard library, nlohmann/json, sqlite3) for RSCore, the UI
# library and the two unit test programs; no project header goes in, so editing one never rebuilds the precompiled header. Switch it off
# (-DREDSQUIRREL_PCH=OFF) when hunting a missing #include: the precompiled header hides it. A '>' inside the C++-only
# generator expression closes it early, so each header name ends in $<ANGLE-R>.
option(REDSQUIRREL_PCH "Precompile the common standard library, JSON and SQLite headers" ON)
# Unity build of RSCoreTests and RedSquirrelTests: sources are glued into batches. Each test file keeps its helpers in an anonymous
# namespace, so equal names in two files (Write, Git, Folder, MakeRepo...) clash inside a batch; a trial decides if it is worth fixing them.
option(REDSQUIRREL_UNITY_TESTS "Unity build for the unit test programs (RSCoreTests, RedSquirrelTests)" OFF)
set(REDSQUIRREL_PCH_STD
    <algorithm$<ANGLE-R> <array$<ANGLE-R> <atomic$<ANGLE-R> <chrono$<ANGLE-R> <cstdint$<ANGLE-R> <filesystem$<ANGLE-R> <fstream$<ANGLE-R> <functional$<ANGLE-R> <map$<ANGLE-R> <memory$<ANGLE-R> <mutex$<ANGLE-R> <optional$<ANGLE-R>
    <set$<ANGLE-R> <sstream$<ANGLE-R> <string$<ANGLE-R> <string_view$<ANGLE-R> <unordered_map$<ANGLE-R> <unordered_set$<ANGLE-R> <vector$<ANGLE-R>)
add_subdirectory(ui/imgui)

# Visual Studio solutions (tools\solutions.cmd): F5 starts the app, not ALL_BUILD.
set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY VS_STARTUP_PROJECT RedSquirrelApp)
