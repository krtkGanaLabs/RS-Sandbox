# RedSquirrel: open this folder in Visual Studio (Open a local folder; CMakePresets.json gives x64 Debug and Release,
# standalone or with APACE), write Visual Studio solutions with tools\solutions.cmd, or run
#   cmake -S . -B build-ui -DREDSQUIRREL_WITH_DREY=ON -DREDSQUIRREL_WITH_TESTBENCH=ON
# The app is ui/imgui; it builds RSCore, and Drey and TestBench when asked. The beta/ folders keep their own
# CMakeLists for building them alone; they are not part of this build.
cmake_minimum_required(VERSION 3.20)
project(RedSquirrel LANGUAGES C CXX)
add_subdirectory(ui/imgui)

# Visual Studio solutions (tools\solutions.cmd): F5 starts the app, not ALL_BUILD.
set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY VS_STARTUP_PROJECT RedSquirrelApp)
