# RedSquirrel: open this folder in Visual Studio (Open a local folder) or run
#   cmake -S . -B build-ui -DREDSQUIRREL_WITH_DREY=ON -DREDSQUIRREL_WITH_TESTBENCH=ON
# The app is ui/imgui; it builds RSCore, and Drey and TestBench when asked. The beta/ folders keep their own
# CMakeLists for building them alone; they are not part of this build.
cmake_minimum_required(VERSION 3.20)
project(RedSquirrel LANGUAGES C CXX)
add_subdirectory(ui/imgui)
