cmake_minimum_required(VERSION 3.20)
project(MachineDemo CXX)
set(CMAKE_CXX_STANDARD 17)

add_library(mach_common common/Logger.cpp common/Config.cpp common/WorkQueue.cpp common/Timer.cpp common/Units.cpp)
add_library(mach_motion motion/Limits.cpp motion/Profile.cpp motion/AxisController.cpp motion/MultiAxis.cpp motion/Homing.cpp)
add_library(mach_process process/StepResult.cpp process/Step.cpp process/Recipe.cpp process/ProcessFlow.cpp process/CycleRunner.cpp)
add_library(mach_io io/DigitalOutput.cpp io/Sensor.cpp io/ValveDriver.cpp io/ValveCommand.cpp io/Gripper.cpp)
add_library(mach_planning planning/Grid.cpp planning/Route.cpp planning/Collision.cpp planning/PathPlanner.cpp)
add_library(mach_ui ui/StatusPanel.cpp ui/AxisPanel.cpp ui/FlowPanel.cpp)

target_link_libraries(mach_motion PUBLIC mach_common)
target_link_libraries(mach_process PUBLIC mach_common)
target_link_libraries(mach_io PUBLIC mach_common)
target_link_libraries(mach_ui PUBLIC mach_motion mach_process mach_common)

find_package(GTest REQUIRED)
add_executable(mach_tests tests/motion_test.cpp tests/process_test.cpp tests/io_test.cpp tests/planning_test.cpp tests/common_test.cpp)
target_link_libraries(mach_tests mach_motion mach_process mach_io mach_planning mach_common GTest::gtest_main)
