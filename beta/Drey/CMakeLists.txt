# Drey (beta): HTML cards for RedSquirrel, drawn with litehtml on ImGui.
# Builds on its own; the main RedSquirrel build does not include this folder.
#
#   cmake -S beta/Drey -B build/drey -DDREY_BUILD_TESTS=ON
#   cmake --build build/drey && ctest --test-dir build/drey
#
# Inside a host that already has an ImGui target, set DREY_IMGUI_TARGET to its name.

cmake_minimum_required(VERSION 3.20)
project(Drey LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(DREY_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RedSquirrel repository root")
set(DREY_IMGUI_DIR "${DREY_REPO_ROOT}/third_party/imgui" CACHE PATH "ImGui sources (when no ImGui target is given)")
set(DREY_GTEST_DIR "${DREY_REPO_ROOT}/third_party/googletest" CACHE PATH "googletest sources")
set(DREY_IMGUI_TARGET "" CACHE STRING "Existing ImGui target to link instead of building one")
set(DREY_TINYXML2_DIR "${DREY_REPO_ROOT}/third_party/tinyxml2" CACHE PATH "tinyxml2 sources (for SVG)")
set(DREY_TINYXML2_TARGET "" CACHE STRING "Existing tinyxml2 target (RedSquirrelTinyXml, APACE's) instead of building one")
option(DREY_BUILD_TESTS "Build Drey's tests" ON)

# ---- litehtml (vendored, warnings off: third-party code) ----
set(LITEHTML_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(LITEHTML_ENABLE_LINT OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/litehtml EXCLUDE_FROM_ALL)
foreach(vendored litehtml gumbo)
    if(MSVC)
        target_compile_options(${vendored} PRIVATE /W0)
    else()
        target_compile_options(${vendored} PRIVATE -w)
    endif()
endforeach()

# ---- ImGui ----
if(DREY_IMGUI_TARGET)
    set(drey_imgui ${DREY_IMGUI_TARGET})
else()
    add_library(DreyImGui STATIC
        ${DREY_IMGUI_DIR}/imgui.cpp
        ${DREY_IMGUI_DIR}/imgui_draw.cpp
        ${DREY_IMGUI_DIR}/imgui_tables.cpp
        ${DREY_IMGUI_DIR}/imgui_widgets.cpp)
    target_include_directories(DreyImGui PUBLIC ${DREY_IMGUI_DIR})
    set(drey_imgui DreyImGui)
endif()

# ---- tinyxml2 (SVG pictures) ----
if(DREY_TINYXML2_TARGET)
    set(drey_tinyxml2 ${DREY_TINYXML2_TARGET})
else()
    add_library(DreyTinyXml2 STATIC ${DREY_TINYXML2_DIR}/tinyxml2.cpp)
    target_include_directories(DreyTinyXml2 PUBLIC ${DREY_TINYXML2_DIR})
    set(drey_tinyxml2 DreyTinyXml2)
endif()

# ---- Drey ----
add_library(Drey STATIC
    Drey/DreyPolicy.cpp
    Drey/DreyContainer.cpp
    Drey/DreyCard.cpp
    Drey/DreyFeed.cpp
    Drey/DreySvg.cpp)
target_include_directories(Drey PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(Drey PUBLIC litehtml ${drey_imgui} ${drey_tinyxml2})
if(MSVC)
    target_compile_options(Drey PRIVATE /W4 /WX /utf-8 /permissive-)
    target_compile_definitions(Drey PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_compile_options(Drey PRIVATE -Wall -Wextra -Werror)
endif()

# ---- tests (headless ImGui, no window) ----
if(DREY_BUILD_TESTS)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    add_subdirectory(${DREY_GTEST_DIR} ${CMAKE_BINARY_DIR}/googletest EXCLUDE_FROM_ALL)
    add_executable(DreyTests Tests/DreyTests.cpp Tests/DreySvgTests.cpp)
    target_link_libraries(DreyTests PRIVATE Drey GTest::gtest_main)
    enable_testing()
    add_test(NAME DreyTests COMMAND DreyTests)
endif()
