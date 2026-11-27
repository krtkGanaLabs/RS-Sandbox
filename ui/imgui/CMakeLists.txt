cmake_minimum_required(VERSION 3.18)
# RC is needed for RedSquirrel.rc, which carries the application icon. MSVC and
# MinGW both handle it; CMake refuses to compile a .rc without it declared.
project(RedSquirrelApp LANGUAGES C CXX)   # C: SQLite and tree-sitter inside RSCore
if(WIN32)
    enable_language(RC)   # the icon in RedSquirrel.rc
endif()

# ---------------------------------------------------------------------------
# No FetchContent anywhere in this file. The target machine sits behind a
# corporate proxy, so every dependency is either already on disk or is a header
# you drop into third_party/ by hand (see third_party/README.md).
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 20)   # RSCore needs C++20, like APACE
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


# APACE next to this repository (..\APACE): its ExternalLibraries/src has ImGui (docking), GLFW (prebuilt)
# and SQLite. Each is used only when third_party/ does not have it, so a plain clone builds beside APACE
# with nothing copied. Point APACE_DIR elsewhere when APACE sits in another folder.
get_filename_component(_apaceDefault "${CMAKE_CURRENT_SOURCE_DIR}/../../../APACE" ABSOLUTE)
set(APACE_DIR "${_apaceDefault}" CACHE PATH "APACE checkout whose ExternalLibraries/src fills in missing libraries")
set(APACE_LIBRARIES_DIR "${APACE_DIR}/ExternalLibraries/src")
# With APACE (the hook, and testing against what APACE ships): ImGui, GLFW and SQLite come from APACE first.
# Standalone (the default): from third_party/ first, APACE only for what is missing there.
option(REDSQUIRREL_USE_APACE_LIBRARIES "Take ImGui, GLFW and SQLite from APACE next to this repository first" OFF)
if(EXISTS "${APACE_LIBRARIES_DIR}")
    if(REDSQUIRREL_USE_APACE_LIBRARIES)
        message(STATUS "RedSquirrel: with APACE: ImGui, GLFW and SQLite from ${APACE_LIBRARIES_DIR}")
    else()
        message(STATUS "RedSquirrel: standalone: APACE's libraries at ${APACE_LIBRARIES_DIR} fill in what third_party/ lacks")
    endif()
elseif(REDSQUIRREL_USE_APACE_LIBRARIES)
    message(FATAL_ERROR "REDSQUIRREL_USE_APACE_LIBRARIES is on, but there is no APACE at ${APACE_DIR}. Clone RedSquirrel next to APACE or set APACE_DIR.")
endif()

# The window is GLFW with OpenGL 3, as in APACE, so the app builds on Windows, Linux and macOS.
# Point GLFW_DIR at a GLFW source folder (APACE's copy, or third_party/glfw); without one, APACE's
# prebuilt GLFW (MSVC) or an installed GLFW package is used.
set(GLFW_DIR "" CACHE PATH "GLFW source folder")
if(NOT GLFW_DIR AND NOT REDSQUIRREL_USE_APACE_LIBRARIES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/glfw/CMakeLists.txt")
    set(GLFW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/glfw")
endif()
if(NOT GLFW_DIR AND MSVC AND EXISTS "${APACE_LIBRARIES_DIR}/GLFW/lib-vc2015/glfw3.lib")
    add_library(glfw STATIC IMPORTED)
    set_target_properties(glfw PROPERTIES
        IMPORTED_LOCATION "${APACE_LIBRARIES_DIR}/GLFW/lib-vc2015/glfw3.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${APACE_LIBRARIES_DIR}/GLFW/include")
    message(STATUS "RedSquirrel: GLFW from APACE (prebuilt)")
elseif(GLFW_DIR)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory("${GLFW_DIR}" glfw EXCLUDE_FROM_ALL)
else()
    find_package(glfw3 3.3 REQUIRED)
endif()
find_package(OpenGL REQUIRED)

# Path to a Dear ImGui checkout on the DOCKING branch. Override with
#   cmake -B build -DIMGUI_DIR=C:/src/imgui
set(IMGUI_DIR "" CACHE PATH "Path to a Dear ImGui checkout (docking branch)")

if(NOT IMGUI_DIR)
    # Convenience fallbacks so the common layouts just work.
    set(_apaceImgui "")
    if(REDSQUIRREL_USE_APACE_LIBRARIES)
        set(_apaceImgui "${APACE_LIBRARIES_DIR}/imgui")
    endif()
    foreach(_candidate
            ${_apaceImgui}
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/imgui"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../external/imgui"
            "${APACE_LIBRARIES_DIR}/imgui")
        if(EXISTS "${_candidate}/imgui.cpp")
            set(IMGUI_DIR "${_candidate}")
            break()
        endif()
    endforeach()
endif()

if(NOT IMGUI_DIR OR NOT EXISTS "${IMGUI_DIR}/imgui.cpp")
    message(FATAL_ERROR
        "Dear ImGui was not found.\n"
        "Clone the docking branch and point IMGUI_DIR at it, for example:\n"
        "  git clone -b docking https://github.com/ocornut/imgui third_party/imgui\n"
        "  cmake -B build -DIMGUI_DIR=${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
endif()

# The GLFW and OpenGL 3 backends: in backends/ in an ImGui checkout, next to imgui.cpp in APACE's copy.
if(EXISTS "${IMGUI_DIR}/backends/imgui_impl_glfw.cpp")
    set(IMGUI_BACKENDS_DIR "${IMGUI_DIR}/backends")
elseif(EXISTS "${IMGUI_DIR}/imgui_impl_glfw.cpp")
    set(IMGUI_BACKENDS_DIR "${IMGUI_DIR}")
else()
    message(FATAL_ERROR
        "IMGUI_DIR=${IMGUI_DIR} has no imgui_impl_glfw.cpp, neither in backends/ nor next to imgui.cpp. "
        "Point it at the root of the ImGui repository, not at a subfolder.")
endif()

# The docking branch is required: the panels dock into a dockspace.
file(READ "${IMGUI_DIR}/imgui.h" _imgui_header_text LIMIT 65536)
string(FIND "${_imgui_header_text}" "IMGUI_HAS_DOCK" _has_dock)
if(_has_dock EQUAL -1)
    message(WARNING
        "The ImGui checkout at ${IMGUI_DIR} does not look like the docking branch. "
        "Panels will still draw, but they will not dock.")
endif()

# --- vendored single headers ------------------------------------------------
set(REDSQUIRREL_UI_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party")
set(NLOHMANN_INCLUDE_DIR "${REDSQUIRREL_UI_THIRD_PARTY}" CACHE PATH "Directory containing nlohmann/json.hpp")

if(NOT EXISTS "${NLOHMANN_INCLUDE_DIR}/nlohmann/json.hpp")
    message(FATAL_ERROR
        "Missing ${NLOHMANN_INCLUDE_DIR}/nlohmann/json.hpp - see third_party/README.md.")
endif()

# Compiled-in assets (fonts, icons): no file paths at run time.
set(REDSQUIRREL_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Assets")
set(REDSQUIRREL_EMBEDDED_DIR "${CMAKE_CURRENT_BINARY_DIR}/RedSquirrelEmbedded")
set(REDSQUIRREL_EMBEDDED_HEADERS "")
function(redsquirrel_embed sourceFile symbol)
    set(header "${REDSQUIRREL_EMBEDDED_DIR}/${symbol}.h")
    add_custom_command(
        OUTPUT "${header}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${REDSQUIRREL_EMBEDDED_DIR}"
        COMMAND ${CMAKE_COMMAND} -DINPUT=${sourceFile} -DOUTPUT=${header} -DSYMBOL=${symbol}
                -P "${REDSQUIRREL_ASSETS}/RedSquirrelEmbedFile.cmake"
        DEPENDS "${sourceFile}" "${REDSQUIRREL_ASSETS}/RedSquirrelEmbedFile.cmake"
        VERBATIM)
    set(REDSQUIRREL_EMBEDDED_HEADERS ${REDSQUIRREL_EMBEDDED_HEADERS} "${header}" PARENT_SCOPE)
endfunction()
redsquirrel_embed("${REDSQUIRREL_ASSETS}/Fonts/Roboto-Medium.ttf" RedSquirrelFontRoboto)
redsquirrel_embed("${REDSQUIRREL_ASSETS}/Fonts/FontAwesome7-Solid-900.otf" RedSquirrelFontAwesomeSolid)
# The rail badge, rasterized from Images/RedSquirrelBadge.svg by tools/badge_png.py (without its state dot).
redsquirrel_embed("${REDSQUIRREL_ASSETS}/Images/RedSquirrelBadge32.png" RedSquirrelBadge32)
redsquirrel_embed("${REDSQUIRREL_ASSETS}/Images/RedSquirrelBadge64.png" RedSquirrelBadge64)
redsquirrel_embed("${REDSQUIRREL_ASSETS}/Images/RedSquirrelBadge128.png" RedSquirrelBadge128)
# The APACE place's pictures: compiled in only with the APACE link, so the IT package never carries them.
if(REDSQUIRREL_WITH_APACE_LINK)
    redsquirrel_embed("${REDSQUIRREL_ASSETS}/Apace/A_Default.png" ApaceIconDefault)
    redsquirrel_embed("${REDSQUIRREL_ASSETS}/Apace/A_Simulation.png" ApaceIconSimulation)
    redsquirrel_embed("${REDSQUIRREL_ASSETS}/Apace/A_Run.png" ApaceIconRun)
    redsquirrel_embed("${REDSQUIRREL_ASSETS}/Apace/A_Error.png" ApaceIconError)
endif()
add_custom_target(RedSquirrelEmbeddedAssets DEPENDS ${REDSQUIRREL_EMBEDDED_HEADERS})

# --- RSCore -----------------------------------------------------------------
# The C++ core: index, retrieval, flows, models, chat. Pass SQLITE_DIR as for RSCore itself.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../RSCore" RSCore)

# --- targets ----------------------------------------------------------------
# Async logger (from GEAR). Standard library only, so it can move into APACE as is.
add_library(RedSquirrelGearLog STATIC RedSquirrel/Logger/RedSquirrelGearLog.cpp)
target_include_directories(RedSquirrelGearLog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Logger")

# Theme tokens. No ImGui dependency, so they are unit-tested on their own.
add_library(RedSquirrelTheme STATIC RedSquirrel/Theme/RedSquirrelColor.cpp RedSquirrel/Theme/RedSquirrelTheme.cpp)
target_include_directories(RedSquirrelTheme PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Theme")

# What the panels show and the bridge to RSCore, kept apart from drawing so it is unit-tested.
add_library(RedSquirrelChat STATIC RedSquirrel/Chat/RedSquirrelChatTimeline.cpp RedSquirrel/Chat/RedSquirrelChatFeed.cpp RedSquirrel/Core/RedSquirrelCoreSession.cpp RedSquirrel/Core/RedSquirrelCapabilities.cpp RedSquirrel/Core/RedSquirrelWorkState.cpp RedSquirrel/Core/RedSquirrelFocusHub.cpp RedSquirrel/Core/RedSquirrelUiCommands.cpp RedSquirrel/Core/RedSquirrelUiActions.cpp RedSquirrel/Core/RedSquirrelSyntaxSpans.cpp RedSquirrel/Chat/RedSquirrelDiffModel.cpp RedSquirrel/Chat/RedSquirrelMarkdown.cpp RedSquirrel/Chat/RedSquirrelHtmlBlocks.cpp RedSquirrel/Explorer/RedSquirrelExplorerTree.cpp RedSquirrelBridge.cpp RedSquirrel/Platform/RedSquirrelShare.cpp RedSquirrel/Platform/RedSquirrelClipboardQueue.cpp)
target_include_directories(RedSquirrelChat PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Platform" "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Chat" "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Core" "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Explorer")
target_link_libraries(RedSquirrelChat PUBLIC RedSquirrelTheme RSCore)
if(WIN32)
    target_link_libraries(RedSquirrelChat PUBLIC shell32)   # opening shared files with the system
endif()

# Everything RedSquirrel draws. ImGui itself is NOT in here:
# the standalone app compiles its own copy, and inside APACE the plugin uses APACE's.
add_library(RedSquirrelUI STATIC
    RedSquirrel/GUI/GUI_RedSquirrelMainWindow.cpp
    RedSquirrel/GUI/GUI_RedSquirrelHostedAssistant.cpp
    RedSquirrel/GUI/GUI_RedSquirrelNavigator.cpp
    RedSquirrel/GUI/GUI_RedSquirrelCodeViewer.cpp
    RedSquirrel/GUI/GUI_RedSquirrelDiffViewer.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAtlasHome.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAtlasWriting.cpp
    RedSquirrel/GUI/GUI_RedSquirrelTour.cpp
    RedSquirrel/GUI/GUI_RedSquirrelSessions.cpp
    RedSquirrel/GUI/GUI_RedSquirrelPrPages.cpp
    RedSquirrel/GUI/GUI_RedSquirrelTestsPlace.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAgentBranch.cpp
    RedSquirrel/GUI/GUI_RedSquirrelJobs.cpp
    RedSquirrel/GUI/GUI_RedSquirrelReviewEval.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAgentCard.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAgentCopy.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAgentSend.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAtlasDashboard.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAnswerCards.cpp
    RedSquirrel/GUI/GUI_RedSquirrelBadge.cpp
    RedSquirrel/GUI/GUI_RedSquirrelBlocks.cpp
    RedSquirrel/GUI/GUI_RedSquirrelBranchReplay.cpp
    RedSquirrel/GUI/GUI_RedSquirrelGitPlace.cpp
    RedSquirrel/GUI/GUI_RedSquirrelGuideMe.cpp
    RedSquirrel/GUI/GUI_RedSquirrelCodeOverlays.cpp
    RedSquirrel/GUI/GUI_RedSquirrelMainWindowActions.cpp
    RedSquirrel/GUI/GUI_RedSquirrelTestEditor.cpp
    RedSquirrel/GUI/GUI_RedSquirrelTestEngine.cpp
    RedSquirrel/GUI/GUI_RedSquirrelPrChecks.cpp
    RedSquirrel/GUI/GUI_RedSquirrelPrStudio.cpp
    RedSquirrel/GUI/GUI_RedSquirrelTestProcesses.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAtlasSections.cpp
    RedSquirrel/GUI/GUI_RedSquirrelChatContext.cpp
    RedSquirrel/GUI/GUI_RedSquirrelScreenshots.cpp
    RedSquirrel/GUI/GUI_RedSquirrelGearRecord.cpp
    RedSquirrel/GUI/GUI_RedSquirrelActionLogTab.cpp
    RedSquirrel/GUI/GUI_RedSquirrelBench.cpp
    RedSquirrel/GUI/GUI_RedSquirrelNightly.cpp
    RedSquirrel/Logger/RedSquirrelGearRecorder.cpp
    RedSquirrel/GUI/GUI_RedSquirrelPictureFile.cpp
    RedSquirrel/GUI/GUI_RedSquirrelMarkdownEditor.cpp
    RedSquirrel/GUI/GUI_RedSquirrelReviewKit.cpp
    RedSquirrel/GUI/GUI_RedSquirrelReviewPanel.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAdoViews.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAdoWidgets.cpp
    RedSquirrel/GUI/GUI_RedSquirrelMemoryPanel.cpp
    RedSquirrel/GUI/GUI_RedSquirrelHomeScreen.cpp
    RedSquirrel/GUI/GUI_RedSquirrelGraphCanvas.cpp
    RedSquirrel/GUI/GUI_RedSquirrelAtlas.cpp
    RedSquirrel/GUI/GUI_RedSquirrelFlowEditor.cpp
    RedSquirrel/GUI/GUI_RedSquirrelFlowLibrary.cpp
    RedSquirrel/GUI/GUI_RedSquirrelThemeRuntime.cpp
    RedSquirrel/GUI/GUI_RedSquirrelFonts.cpp
    RedSquirrel/GUI/GUI_RedSquirrelWidgets.cpp
    RedSquirrel/GUI/GUI_RedSquirrelSettings.cpp
    RedSquirrel/GUI/GUI_RedSquirrelChat.cpp
    RedSquirrel/GUI/GUI_RedSquirrelMascot.cpp
    RedSquirrel/GUI/GUI_RedSquirrelSquirrel.cpp
    RedSquirrel/GUI/GUI_RedSquirrelCharts.cpp
    RedSquirrel/GUI/GUI_RedSquirrelMotion.cpp
    RedSquirrel/GUI/GUI_RedSquirrelReviewCards.cpp
    RedSquirrel/GUI/GUI_RedSquirrelChangeSetCards.cpp
    RedSquirrel/GUI/GUI_RedSquirrelStoryCards.cpp
    RedSquirrel/GUI/GUI_RedSquirrelApaceLink.cpp
    RedSquirrel/GUI/GUI_RedSquirrelTestPanel.cpp
    RedSquirrel/GUI/GUI_RedSquirrelHtmlCards.cpp
    RedSquirrel/GUI/GUI_RedSquirrelMarkdown.cpp
    RedSquirrel/Platform/RedSquirrelClipboard.cpp
    RedSquirrel/Platform/RedSquirrelCredentials.cpp
    RedSquirrel/Platform/RedSquirrelSecretStore.cpp
    RedSquirrel/Platform/RedSquirrelFolderPicker.cpp
)
target_include_directories(RedSquirrelUI PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${REDSQUIRREL_EMBEDDED_DIR}"
    "${REDSQUIRREL_ASSETS}/Fonts"
    "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/GUI"
    "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Mascot"
    "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Platform"
    "${NLOHMANN_INCLUDE_DIR}"
    "${IMGUI_DIR}"
)
if(WIN32)
    target_compile_definitions(RedSquirrelUI PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
add_dependencies(RedSquirrelUI RedSquirrelEmbeddedAssets)
target_link_libraries(RedSquirrelUI PUBLIC RedSquirrelGearLog RedSquirrelTheme RedSquirrelChat)

# --- Drey (beta): HTML cards with SVG pictures, for ui/show_html ---
# ImGui is compiled into the executables, so Drey gets its headers only.
option(REDSQUIRREL_WITH_DREY "Draw agents' HTML pages (ui/show_html) with beta/Drey" ON)
set(REDSQUIRREL_DREY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../beta/Drey")
if(REDSQUIRREL_WITH_DREY AND EXISTS "${REDSQUIRREL_DREY_DIR}/CMakeLists.txt")
    add_library(RedSquirrelImGuiHeaders INTERFACE)
    target_include_directories(RedSquirrelImGuiHeaders INTERFACE "${IMGUI_DIR}")
    set(DREY_IMGUI_TARGET RedSquirrelImGuiHeaders CACHE STRING "" FORCE)
    set(DREY_TINYXML2_TARGET RedSquirrelTinyXml CACHE STRING "" FORCE)
    set(DREY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${REDSQUIRREL_DREY_DIR}" Drey)
    target_link_libraries(RedSquirrelUI PUBLIC Drey)
    target_compile_definitions(RedSquirrelUI PUBLIC REDSQUIRREL_WITH_DREY=1)
endif()

set(REDSQUIRREL_IMGUI_SOURCES
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_BACKENDS_DIR}/imgui_impl_glfw.cpp"
    "${IMGUI_BACKENDS_DIR}/imgui_impl_opengl3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Platform/RedSquirrelAppWindow.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Platform/RedSquirrelPng.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/RedSquirrel/Platform/RedSquirrelGolden.cpp"
)
set(REDSQUIRREL_ICON "")
if(WIN32)
    set(REDSQUIRREL_ICON RedSquirrel.rc)
endif()

add_executable(RedSquirrelApp WIN32 main.cpp RedSquirrel/Platform/RedSquirrelUiScript.cpp ${REDSQUIRREL_ICON} ${REDSQUIRREL_IMGUI_SOURCES})
# Run APACE's click script (tests/ui/runapace.rsui) starts the stand-in APACE the test build already makes (fake_apace).
if(TARGET fake_apace)
    add_dependencies(RedSquirrelApp fake_apace)
    set_source_files_properties(RedSquirrel/GUI/GUI_RedSquirrelMainWindowActions.cpp PROPERTIES
        COMPILE_DEFINITIONS "REDSQUIRREL_FAKE_APACE=\"$<TARGET_FILE:fake_apace>\"")
endif()
# --script: ImGui's test-engine hooks report every item while it is drawn (RedSquirrelUiScript.cpp). The app only; the
# host stub and the tests build ImGui without them.
target_compile_definitions(RedSquirrelApp PRIVATE IMGUI_ENABLE_TEST_ENGINE)
# The flow presets next to the app, as next to rs: the library finds <program folder>/presets first, so a copied app works
# without the source tree. Copied on every build, so a changed preset never hides behind an old copy.
# A post-build step of the app itself: a separate target that names the app's folder would depend on the app and form a cycle.
add_custom_command(TARGET RedSquirrelApp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/../../RSCore/Flow/Presets" "$<TARGET_FILE_DIR:RedSquirrelApp>/presets")
# The Guide me routes next to the app (<program folder>/data/guideme), the same way; the loader falls back to the source tree.
add_custom_command(TARGET RedSquirrelApp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/../../data/guideme" "$<TARGET_FILE_DIR:RedSquirrelApp>/data/guideme")
# AnswerEval's questions next to the app (<program folder>/data/eval/answers.json); the loader falls back to the source tree.
add_custom_command(TARGET RedSquirrelApp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/eval/answers.json" "$<TARGET_FILE_DIR:RedSquirrelApp>/data/eval/answers.json")
# The PR review cases next to the app the same way (<program folder>/data/eval/reviews.json).
add_custom_command(TARGET RedSquirrelApp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/eval/reviews.json" "$<TARGET_FILE_DIR:RedSquirrelApp>/data/eval/reviews.json")
# The failure triage cases the same way (<program folder>/data/eval/triage.json).
add_custom_command(TARGET RedSquirrelApp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/eval/triage.json" "$<TARGET_FILE_DIR:RedSquirrelApp>/data/eval/triage.json")
add_executable(RedSquirrelHostStub WIN32 standalone_host.cpp ${REDSQUIRREL_ICON} ${REDSQUIRREL_IMGUI_SOURCES})
foreach(target RedSquirrelApp RedSquirrelHostStub)
    target_include_directories(${target} PRIVATE "${IMGUI_BACKENDS_DIR}")
    target_link_libraries(${target} PRIVATE RedSquirrelUI glfw OpenGL::GL)
    if(APPLE)
        target_compile_definitions(${target} PRIVATE GL_SILENCE_DEPRECATION)
    endif()
    if(WIN32)
        target_link_libraries(${target} PRIVATE dwmapi)   # title bar and border follow the theme
    endif()
    if(MSVC)
        target_link_options(${target} PRIVATE /ENTRY:mainCRTStartup)   # a window app with a plain main()
    endif()
endforeach()

# apace_simulator: the stand-in APACE for the APACE link's tests and demos, with a window ("SIMULATOR, not APACE") or
# --headless. A console program; it is not installed and never part of a package.
add_executable(apace_simulator "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/apace_simulator/apace_simulator_main.cpp" ${REDSQUIRREL_IMGUI_SOURCES})
target_include_directories(apace_simulator PRIVATE "${IMGUI_BACKENDS_DIR}")
target_link_libraries(apace_simulator PRIVATE ApaceSimulatorCore RedSquirrelUI glfw OpenGL::GL)
if(WIN32)
    target_link_libraries(apace_simulator PRIVATE dwmapi)
endif()
if(REDSQUIRREL_WITH_APACE_LINK)
    add_dependencies(RedSquirrelApp apace_simulator)   # the click script of the link starts it (test.apace_simulator)
    set_property(SOURCE RedSquirrel/GUI/GUI_RedSquirrelMainWindowActions.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS "REDSQUIRREL_APACE_SIMULATOR=\"$<TARGET_FILE:apace_simulator>\"")
endif()
if(TARGET RSCoreTests)
    add_dependencies(RSCoreTests apace_simulator)   # the runner's tests start it in a workspace folder
    target_compile_definitions(RSCoreTests PRIVATE REDSQUIRREL_APACE_SIMULATOR="$<TARGET_FILE:apace_simulator>")
endif()

# The APACE link reaches the app only with REDSQUIRREL_WITH_APACE_LINK=ON. With it OFF (the default, and always in the IT
# package) no target of the product may link the link library or the simulator: checked here, at configure time.
if(REDSQUIRREL_WITH_APACE_LINK)
    target_link_libraries(RedSquirrelUI PUBLIC RedSquirrelApaceLink)
else()
    foreach(productTarget RSCore RedSquirrelCli RedSquirrelUI RedSquirrelApp)
        foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(linked ${productTarget} ${property})
            if(linked MATCHES "RedSquirrelApaceLink|ApaceSimulatorCore|ws2_32|wsock32")
                message(FATAL_ERROR "${productTarget} links socket code (${linked}) although REDSQUIRREL_WITH_APACE_LINK is OFF")
            endif()
        endforeach()
    endforeach()
endif()

if(MSVC)
    # /utf-8 matters: this source contains no non-ASCII text, but MSVC's default
    # narrow encoding still mangles anything the backend returns if a literal
    # ever gains one.
    target_compile_options(RedSquirrelUI PRIVATE /W4 /permissive- /utf-8 /MP)
    target_compile_options(RedSquirrelApp PRIVATE /W4 /permissive- /utf-8 /MP)
    target_compile_options(RedSquirrelHostStub PRIVATE /W4 /permissive- /utf-8 /MP)
    set_property(TARGET RedSquirrelApp PROPERTY VS_DPI_AWARE "PerMonitor")
    set_property(TARGET RedSquirrelHostStub PROPERTY VS_DPI_AWARE "PerMonitor")
else()
    target_compile_options(RedSquirrelApp PRIVATE -Wall -Wextra)
    target_compile_options(RedSquirrelHostStub PRIVATE -Wall -Wextra)
endif()
# Precompiled headers for the UI library (option in the top CMakeLists.txt). Standard library and JSON only: ImGui headers are not stable enough.
if(REDSQUIRREL_PCH)
    target_precompile_headers(RedSquirrelUI PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${REDSQUIRREL_PCH_STD};<nlohmann/json.hpp$<ANGLE-R>>")
endif()

install(TARGETS RedSquirrelApp RUNTIME DESTINATION .)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../../data/guideme" DESTINATION data)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/eval/answers.json" "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/eval/reviews.json" "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/eval/triage.json" DESTINATION data/eval)

# --- unit tests (GoogleTest) ------------------------------------------------
# Offline by design: point GTEST_ROOT at a local googletest source folder, e.g.
# APACE's ExternalLibraries/src/googletest, or have an installed GTest package.
#   cmake -DREDSQUIRREL_BUILD_TESTS=ON -DGTEST_ROOT=<path> ..
option(REDSQUIRREL_BUILD_TESTS "Build the GoogleTest unit tests" OFF)
# The UI tests build whenever RSCore builds its tests (its googletest target exists), so the build queue runs them too.
if(REDSQUIRREL_BUILD_TESTS OR TARGET GTest::gtest_main)
    set(GTEST_ROOT "" CACHE PATH "Local googletest source folder")
    if(TARGET GTest::gtest_main)
        set(REDSQUIRREL_GTEST_LIBS GTest::gtest_main)   # the googletest RSCore already builds
    elseif(GTEST_ROOT AND EXISTS "${GTEST_ROOT}/src/gtest-all.cc")
        add_library(RedSquirrelGTest STATIC "${GTEST_ROOT}/src/gtest-all.cc" "${GTEST_ROOT}/src/gtest_main.cc")
        target_include_directories(RedSquirrelGTest PUBLIC "${GTEST_ROOT}/include" PRIVATE "${GTEST_ROOT}")
        set(REDSQUIRREL_GTEST_LIBS RedSquirrelGTest)
    else()
        find_package(GTest REQUIRED)
        set(REDSQUIRREL_GTEST_LIBS GTest::gtest_main)
    endif()
    add_executable(RedSquirrelTests RedSquirrel/Tests/RedSquirrelChatFeedTests.cpp RedSquirrel/Tests/RedSquirrelCoreSessionTests.cpp RedSquirrel/Tests/RedSquirrelAsyncOpenTests.cpp RedSquirrel/Tests/RedSquirrelShareTests.cpp RedSquirrel/Tests/RedSquirrelBridgeTests.cpp RedSquirrel/Tests/RedSquirrelGearLogTests.cpp RedSquirrel/Tests/RedSquirrelThemeTests.cpp RedSquirrel/Tests/RedSquirrelSquirrelMotionTests.cpp RedSquirrel/Tests/RedSquirrelChartMathTests.cpp RedSquirrel/Tests/RedSquirrelChatTimelineTests.cpp RedSquirrel/Tests/RedSquirrelDiffModelTests.cpp RedSquirrel/Tests/RedSquirrelMarkdownTests.cpp RedSquirrel/Tests/RedSquirrelHtmlBlocksTests.cpp RedSquirrel/Tests/RedSquirrelExplorerTreeTests.cpp RedSquirrel/Tests/RedSquirrelUiActionsTests.cpp RedSquirrel/Tests/RedSquirrelClipboardQueueTests.cpp RedSquirrel/Tests/RedSquirrelWorkStateTests.cpp RedSquirrel/Tests/RedSquirrelStaticStartGateTests.cpp RedSquirrel/Tests/RedSquirrelCapabilitiesTests.cpp RedSquirrel/Tests/RedSquirrelWaitingTests.cpp RedSquirrel/Tests/RedSquirrelPlaybookGroupsTests.cpp
        RedSquirrel/Tests/RedSquirrelUiScriptsLoadTests.cpp RedSquirrel/Tests/RedSquirrelUiSuiteTests.cpp RedSquirrel/Platform/RedSquirrelUiScript.cpp
        RedSquirrel/Tests/RedSquirrelGoldenTests.cpp RedSquirrel/Platform/RedSquirrelGolden.cpp RedSquirrel/Platform/RedSquirrelPng.cpp RedSquirrel/GUI/GUI_RedSquirrelPictureFile.cpp
        "${IMGUI_DIR}/imgui.cpp" "${IMGUI_DIR}/imgui_draw.cpp" "${IMGUI_DIR}/imgui_tables.cpp" "${IMGUI_DIR}/imgui_widgets.cpp")
    # The click scripts of tests/ui are loaded (parsed, not played) by RedSquirrelUiScriptsLoadTests.cpp; ImGui here is the plain build, without the test-engine hooks.
    target_include_directories(RedSquirrelTests PRIVATE RedSquirrel/Platform RedSquirrel/Mascot "${IMGUI_DIR}" "${NLOHMANN_INCLUDE_DIR}")
    target_compile_definitions(RedSquirrelTests PRIVATE REDSQUIRREL_UI_SCRIPTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/ui")
    target_link_libraries(RedSquirrelTests PRIVATE RedSquirrelGearLog RedSquirrelTheme RedSquirrelChat ${REDSQUIRREL_GTEST_LIBS})
    enable_testing()
    add_test(NAME RedSquirrelTests COMMAND RedSquirrelTests)
    set(_redsquirrelTestsOwn "${IMGUI_DIR}/imgui.cpp" "${IMGUI_DIR}/imgui_draw.cpp" "${IMGUI_DIR}/imgui_tables.cpp" "${IMGUI_DIR}/imgui_widgets.cpp"
        RedSquirrel/Platform/RedSquirrelUiScript.cpp RedSquirrel/Platform/RedSquirrelGolden.cpp RedSquirrel/Platform/RedSquirrelPng.cpp
        RedSquirrel/GUI/GUI_RedSquirrelPictureFile.cpp)
    if(REDSQUIRREL_PCH)
        target_precompile_headers(RedSquirrelTests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${REDSQUIRREL_PCH_STD};<nlohmann/json.hpp$<ANGLE-R>;<gtest/gtest.h$<ANGLE-R>>")
        # The ImGui sources and the sources shared with the app (also used by the other programs) keep their own flags and headers.
        set_property(SOURCE ${_redsquirrelTestsOwn} PROPERTY SKIP_PRECOMPILE_HEADERS ON)
    endif()
    if(REDSQUIRREL_UNITY_TESTS)
        set_target_properties(RedSquirrelTests PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 6)
        set_property(SOURCE ${_redsquirrelTestsOwn} PROPERTY SKIP_UNITY_BUILD_INCLUSION ON)
    endif()

    # The script runner on a headless ImGui frame (no window, no renderer): it scrolls to text and buttons above, below and inside child windows.
    # Its own program, because the runner's item hooks need ImGui built with IMGUI_ENABLE_TEST_ENGINE (the tests above use the plain build).
    add_executable(RedSquirrelUiScriptSeekTests RedSquirrel/Tests/RedSquirrelUiScriptSeekTests.cpp RedSquirrel/Platform/RedSquirrelUiScript.cpp
        RedSquirrel/Platform/RedSquirrelGolden.cpp RedSquirrel/Platform/RedSquirrelPng.cpp RedSquirrel/GUI/GUI_RedSquirrelPictureFile.cpp
        "${IMGUI_DIR}/imgui.cpp" "${IMGUI_DIR}/imgui_draw.cpp" "${IMGUI_DIR}/imgui_tables.cpp" "${IMGUI_DIR}/imgui_widgets.cpp")
    target_compile_definitions(RedSquirrelUiScriptSeekTests PRIVATE IMGUI_ENABLE_TEST_ENGINE)
    target_include_directories(RedSquirrelUiScriptSeekTests PRIVATE RedSquirrel/Platform "${IMGUI_DIR}" "${NLOHMANN_INCLUDE_DIR}")
    target_link_libraries(RedSquirrelUiScriptSeekTests PRIVATE RedSquirrelGearLog RedSquirrelTheme RedSquirrelChat ${REDSQUIRREL_GTEST_LIBS})
    add_test(NAME RedSquirrelUiScriptSeekTests COMMAND RedSquirrelUiScriptSeekTests)

    # GEAR recorder on a real ImGui frame without a window (not yet hooked into the app).
    add_executable(RedSquirrelGearRecorderTests RedSquirrel/Logger/RedSquirrelGearRecorder.cpp RedSquirrel/Tests/RedSquirrelGearRecorderTests.cpp
        "${IMGUI_DIR}/imgui.cpp" "${IMGUI_DIR}/imgui_draw.cpp" "${IMGUI_DIR}/imgui_tables.cpp" "${IMGUI_DIR}/imgui_widgets.cpp")
    target_include_directories(RedSquirrelGearRecorderTests PRIVATE RedSquirrel/Logger "${IMGUI_DIR}")
    target_link_libraries(RedSquirrelGearRecorderTests PRIVATE RSCore ${REDSQUIRREL_GTEST_LIBS})
    add_test(NAME RedSquirrelGearRecorderTests COMMAND RedSquirrelGearRecorderTests)
endif()
