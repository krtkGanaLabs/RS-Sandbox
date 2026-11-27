# RSCore: everything except the UI. Plain C++20 plus sqlite3, so the same
# sources build standalone here and inside APACE (whose ExternalLibraries has sqlite3).
cmake_minimum_required(VERSION 3.20)
project(RSCore LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Point at a folder holding sqlite3.c/sqlite3.h (e.g. APACE's ExternalLibraries/src/SQLite);
# without it a system SQLite is used. Inside a host that already compiles SQLite (APACE), also set
# SQLITE_FROM_HOST: RSCore then uses only the header and the host's own copy at link time, so the
# executable does not get two SQLites. The host's copy must be built with SQLITE_ENABLE_FTS5.
set(SQLITE_DIR "" CACHE PATH "Folder with the sqlite3.c amalgamation")
option(SQLITE_FROM_HOST "Use SQLITE_DIR for the header only; the host links its own SQLite" OFF)
# Not set: the repository's third_party/sqlite, else APACE's copy next to this repository (APACE's first with APACE).
if(NOT SQLITE_DIR)
    get_filename_component(_repositoryRoot "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
    set(_sqliteCandidates "${_repositoryRoot}/third_party/sqlite" "${_repositoryRoot}/../APACE/ExternalLibraries/src/SQLite")
    if(REDSQUIRREL_USE_APACE_LIBRARIES)   # with APACE: APACE's own copy first
        list(REVERSE _sqliteCandidates)
    endif()
    foreach(_sqliteCandidate ${_sqliteCandidates})
        if(EXISTS "${_sqliteCandidate}/sqlite3.c")
            set(SQLITE_DIR "${_sqliteCandidate}")
            message(STATUS "RSCore: SQLite from ${_sqliteCandidate}")
            break()
        endif()
    endforeach()
endif()

if(SQLITE_DIR AND SQLITE_FROM_HOST)
    add_library(RedSquirrelSqlite INTERFACE)
    target_include_directories(RedSquirrelSqlite INTERFACE "${SQLITE_DIR}")
    set(REDSQUIRREL_SQLITE RedSquirrelSqlite)
elseif(SQLITE_DIR)
    add_library(RedSquirrelSqlite STATIC "${SQLITE_DIR}/sqlite3.c")
    target_include_directories(RedSquirrelSqlite PUBLIC "${SQLITE_DIR}")
    target_compile_definitions(RedSquirrelSqlite PUBLIC SQLITE_ENABLE_FTS5 SQLITE_THREADSAFE=1)
    set(REDSQUIRREL_SQLITE RedSquirrelSqlite)
else()
    find_package(SQLite3 REQUIRED)
    set(REDSQUIRREL_SQLITE SQLite::SQLite3)
endif()

# Vendored sources, no downloads: tree-sitter (C API + C++ grammar), tinyxml2, googletest.
set(REDSQUIRREL_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/../third_party" CACHE PATH "Folder with the vendored libraries")
set(TREE_SITTER_DIR "${REDSQUIRREL_THIRD_PARTY}/tree-sitter/lib")
set(TREE_SITTER_CPP_DIR "${REDSQUIRREL_THIRD_PARTY}/tree-sitter-cpp/src")

add_library(RedSquirrelTreeSitter STATIC
    "${TREE_SITTER_DIR}/src/lib.c"
    "${TREE_SITTER_CPP_DIR}/parser.c"
    "${TREE_SITTER_CPP_DIR}/scanner.c"
)
target_include_directories(RedSquirrelTreeSitter
    PUBLIC "${TREE_SITTER_DIR}/include"
    PRIVATE "${TREE_SITTER_DIR}/src" "${TREE_SITTER_CPP_DIR}")
set_target_properties(RedSquirrelTreeSitter PROPERTIES C_STANDARD 11)

# Inside a host that already compiles tinyxml2 (APACE: 9.0 in ExternalLibraries/src/TinyXML2), point
# TINYXML2_FROM_HOST at its folder: RSCore then uses only that header and the host's copy at link time.
# tinyxml2 has no versioned namespace, so two compiled copies in one executable would clash.
set(TINYXML2_FROM_HOST "" CACHE PATH "Folder with the host's tinyxml2.h; empty compiles RedSquirrel's own copy")
if(TINYXML2_FROM_HOST)
    add_library(RedSquirrelTinyXml INTERFACE)
    target_include_directories(RedSquirrelTinyXml INTERFACE "${TINYXML2_FROM_HOST}")
else()
    add_library(RedSquirrelTinyXml STATIC "${REDSQUIRREL_THIRD_PARTY}/tinyxml2/tinyxml2.cpp")
    target_include_directories(RedSquirrelTinyXml PUBLIC "${REDSQUIRREL_THIRD_PARTY}/tinyxml2")
endif()

add_library(RSCore STATIC
    RSCore.cpp
    Ado/RedSquirrelAdo.cpp
    Library/RedSquirrelDocx.cpp
    Library/RedSquirrelLibrary.cpp
    Library/RedSquirrelZip.cpp
    Ado/RedSquirrelAdoStore.cpp
    Ado/RedSquirrelAdoRecorded.cpp
    Ado/RedSquirrelAdoSync.cpp
    Ado/RedSquirrelAdoView.cpp
    Ado/RedSquirrelAdoWebView2.cpp
    Agent/RedSquirrelAgentNodes.cpp
    Agent/RedSquirrelAgentLoop.cpp
    Agent/RedSquirrelAgentLoopNode.cpp
    Agent/RedSquirrelAgentPacket.cpp
    Agent/RedSquirrelAgentParts.cpp
    Agent/RedSquirrelAgentExecutor.cpp
    Agent/RedSquirrelAgentBranch.cpp
    Agent/RedSquirrelAgentJobs.cpp
    Agent/RedSquirrelAgentJobRun.cpp
    Agent/RedSquirrelAgentTools.cpp
    Agent/RedSquirrelAgentMerge.cpp
    Agent/RedSquirrelAgentMergeFlow.cpp
    Agent/RedSquirrelAgentToolsIndex.cpp
    Agent/RedSquirrelAgentBuildTools.cpp
    Agent/RedSquirrelReviewJob.cpp
    Agent/RedSquirrelTriageJob.cpp
    Agent/RedSquirrelNightlySummaryJob.cpp
    Agent/RedSquirrelBisectJob.cpp
    Agent/RedSquirrelModelNodes.cpp
    Agent/RedSquirrelHumanNodes.cpp
    Agent/RedSquirrelBenchNodes.cpp
    Agent/RedSquirrelDefaultFlows.cpp
    Agent/RedSquirrelFlowLibrary.cpp
    Agent/RedSquirrelFlowLint.cpp
    Agent/RedSquirrelFlowPack.cpp
    Agent/RedSquirrelPresetLibrary.cpp
    Agent/RedSquirrelTestFlows.cpp
    Agent/RedSquirrelTools.cpp
    Chat/RedSquirrelChatService.cpp
    Chat/RedSquirrelChatOnce.cpp
    Chat/RedSquirrelPromptContexts.cpp
    Cli/RedSquirrelCliArguments.cpp
    Cli/RedSquirrelCliChat.cpp
    Cli/RedSquirrelCliFlows.cpp
    Cli/RedSquirrelEval.cpp
    Cli/RedSquirrelHostSetup.cpp
    Cli/RedSquirrelMcpServer.cpp
    Command/RedSquirrelActivityLog.cpp
    Command/RedSquirrelAdoCommands.cpp
    Command/RedSquirrelLibraryCommands.cpp
    Command/RedSquirrelCodeCommands.cpp
    Command/RedSquirrelGitCommands.cpp
    Command/RedSquirrelReplayCommands.cpp
    Command/RedSquirrelMemoryCommands.cpp
    Command/RedSquirrelSettingsCommands.cpp
    Command/RedSquirrelViewCommands.cpp
    Command/RedSquirrelAtlasCommands.cpp Command/RedSquirrelFlowCommands.cpp
    Command/RedSquirrelCommand.cpp
    Command/RedSquirrelCommandRegistry.cpp
    Command/RedSquirrelStaticCommands.cpp
    Command/RedSquirrelReviewEvalCommands.cpp
    Command/RedSquirrelStoryCommands.cpp
    Common/RedSquirrelBase64.cpp
    Common/RedSquirrelHash.cpp
    Common/RedSquirrelIds.cpp
    Common/RedSquirrelActionLog.cpp
    Common/RedSquirrelBuildInfo.cpp
    Common/RedSquirrelActionLogView.cpp
    Common/RedSquirrelMyRuns.cpp
    Common/RedSquirrelLog.cpp
    Common/RedSquirrelThreads.cpp
    Common/RedSquirrelSeal.cpp
    Common/RedSquirrelPaths.cpp
    Common/RedSquirrelUserData.cpp
    Common/RedSquirrelSchemas.cpp
    Common/RedSquirrelTaskHub.cpp
    Common/RedSquirrelAgentSchemas.cpp
    Overview/RedSquirrelAtlas.cpp
    Overview/RedSquirrelAtlasPage.cpp
    Overview/RedSquirrelAtlasRules.cpp
    Overview/RedSquirrelReadingOrder.cpp
    Overview/RedSquirrelAnswerCard.cpp
    Overview/RedSquirrelAgentCopyTargets.cpp
    Overview/RedSquirrelDescriber.cpp
    Overview/RedSquirrelFileMap.cpp
    Overview/RedSquirrelFolderSummary.cpp
    Overview/RedSquirrelAgentPage.cpp
    Overview/RedSquirrelWalkTree.cpp
    Overview/RedSquirrelAtlasTree.cpp
    Overview/RedSquirrelFunctionFlow.cpp
    Overview/RedSquirrelSequence.cpp
    Overview/RedSquirrelExplainView.cpp
    Overview/RedSquirrelGraphLayout.cpp
    Review/RedSquirrelReview.cpp
    Review/RedSquirrelReviewBrief.cpp
    Review/RedSquirrelChangeSet.cpp
    Review/RedSquirrelStoryCheck.cpp
    Review/RedSquirrelStaticChecks.cpp
    Review/RedSquirrelReviewFindings.cpp
    Review/RedSquirrelReviewHeuristics.cpp
    Review/RedSquirrelRules.cpp
    Review/RedSquirrelBaseline.cpp
    Review/RedSquirrelPrCheck.cpp
    Review/RedSquirrelGuidelines.cpp
    Analysis/RedSquirrelSarif.cpp
    Analysis/RedSquirrelCompileDb.cpp
    Analysis/RedSquirrelToolFinder.cpp
    Analysis/RedSquirrelAnalysisProviders.cpp
    Analysis/RedSquirrelAnalysisRuleNames.cpp
    Analysis/RedSquirrelAnalysisRunner.cpp
    Analysis/RedSquirrelAnalysisSetup.cpp
    Analysis/RedSquirrelAnalysisSuppressions.cpp
    Review/RedSquirrelReportFiles.cpp
    Review/RedSquirrelPrContext.cpp
    Review/RedSquirrelPrNodes.cpp
    Review/RedSquirrelPromptParts.cpp
    Command/RedSquirrelPrContextCommands.cpp
    Command/RedSquirrelAgentCommands.cpp
    Overview/RedSquirrelAgentContext.cpp
    Overview/RedSquirrelAgentPr.cpp
    Overview/RedSquirrelNotes.cpp
    Overview/RedSquirrelHtmlPage.cpp
    Common/RedSquirrelFileKinds.cpp
    Overview/RedSquirrelAtlasWriter.cpp
    Overview/RedSquirrelSessionAtlas.cpp
    Chat/RedSquirrelMeaningSearch.cpp
    Chat/RedSquirrelAnswerAtlasCards.cpp
    Chat/RedSquirrelMeaningPhrases.cpp
    Overview/RedSquirrelProfile.cpp
    Overview/RedSquirrelReport.cpp
    Retrieval/RedSquirrelContextBuilder.cpp
    Retrieval/RedSquirrelContextSeed.cpp
    Retrieval/RedSquirrelGraphQueries.cpp
    Retrieval/RedSquirrelSearch.cpp
    Retrieval/RedSquirrelSlicer.cpp
    Retrieval/RedSquirrelTokens.cpp
    Storage/RedSquirrelAppConfigStore.cpp
    Storage/RedSquirrelConversationStore.cpp
    Storage/RedSquirrelDatabase.cpp
    Storage/RedSquirrelDatabaseFiles.cpp
    Storage/RedSquirrelDbWriter.cpp
    Storage/RedSquirrelDocumentStore.cpp
    Storage/RedSquirrelFactStore.cpp
    Storage/RedSquirrelFileStore.cpp
    Storage/RedSquirrelMemoryStore.cpp
    Storage/RedSquirrelAppSettings.cpp
    Storage/RedSquirrelGraphStore.cpp
    Storage/RedSquirrelIndexRunStore.cpp
    Storage/RedSquirrelMigrations.cpp
    Storage/RedSquirrelRepositoryStore.cpp
    Storage/RedSquirrelSymbolStore.cpp
    Storage/RedSquirrelWorkingSetStore.cpp
    Flow/RedSquirrelFlowControl.cpp
    Flow/RedSquirrelFlowDsl.cpp
    Flow/RedSquirrelFlowEdit.cpp
    Flow/RedSquirrelFlowGraph.cpp
    Flow/RedSquirrelFlowSpec.cpp
    Flow/RedSquirrelFlowSpecTable.cpp
    Flow/Nodes/RedSquirrelGitFileDataNodes.cpp
    Flow/Nodes/RedSquirrelNightlyNode.cpp
    Flow/Nodes/RedSquirrelCodePrNodes.cpp
    Flow/RedSquirrelFlowNode.cpp
    Flow/RedSquirrelFlowRegistry.cpp
    Flow/RedSquirrelFlowRun.cpp
    Flow/RedSquirrelFlowXml.cpp
    Flow/RedSquirrelLogicNodes.cpp
    Integration/RedSquirrelIntegrationModel.cpp
    Integration/RedSquirrelIntegrationSet.cpp
    Integration/RedSquirrelIntegrationBackend.cpp
    Integration/RedSquirrelIntegrationSimulator.cpp
    Integration/RedSquirrelIntegrationRunner.cpp
    Integration/RedSquirrelIntegrationTable.cpp
    Integration/RedSquirrelIntegrationResults.cpp
    Integration/RedSquirrelIntegrationJson.cpp
    Integration/RedSquirrelIntegrationVerified.cpp
    Integration/RedSquirrelIntegrationPlaybook.cpp
    Integration/RedSquirrelIntegrationSchema.cpp
    Gear/RedSquirrelGearWalk.cpp
    Bench/RedSquirrelBench.cpp
    Nightly/RedSquirrelNightly.cpp
    Nightly/RedSquirrelNightlyDemo.cpp
    Nightly/RedSquirrelNightlyReal.cpp
    Nightly/RedSquirrelNightlyStatic.cpp
    Nightly/RedSquirrelNightlySummary.cpp
    Triage/RedSquirrelTriage.cpp
    Triage/RedSquirrelTriageDemo.cpp
    Triage/RedSquirrelTriageSources.cpp
    Bisect/RedSquirrelBisect.cpp
    Git/RedSquirrelBranchReplay.cpp
    Git/RedSquirrelGitPlace.cpp
    Git/RedSquirrelGitWorkspace.cpp
    Git/RedSquirrelGitStatus.cpp
    Git/RedSquirrelFocus.cpp
    GuideMe/RedSquirrelGuideMe.cpp
    Git/RedSquirrelProcess.cpp
    Git/RedSquirrelApaceRunner.cpp
    Search/RedSquirrelCodeSearch.cpp
    Search/RedSquirrelTrigramIndex.cpp
    Search/RedSquirrelCodeGrepTool.cpp
    Search/RedSquirrelCodeSearchNode.cpp
    Git/RedSquirrelGitService.cpp
    Index/RedSquirrelCppParser.cpp
    Index/RedSquirrelDocumentSplitter.cpp
    Index/RedSquirrelFactsCodec.cpp
    Index/RedSquirrelFileRules.cpp
    Index/RedSquirrelIndexPipeline.cpp
    Index/RedSquirrelIndexService.cpp
    Index/RedSquirrelIndexWatcher.cpp
    Index/RedSquirrelResolver.cpp
    Index/RedSquirrelSharedIndex.cpp
    Index/RedSquirrelIndexVersion.cpp
    Index/RedSquirrelIndexPack.cpp
    Index/RedSquirrelSolution.cpp
    Index/RedSquirrelScanner.cpp
    Llm/RedSquirrelAnthropic.cpp
    Llm/RedSquirrelHttp.cpp
    Llm/RedSquirrelChatCompletions.cpp
    Llm/RedSquirrelLocalModel.cpp
    Llm/RedSquirrelLocalModelManager.cpp
    Llm/RedSquirrelFakeLlama.cpp
    Eval/RedSquirrelAnswerEval.cpp
    Eval/RedSquirrelReviewEval.cpp
    Eval/RedSquirrelTriageEval.cpp
    Llm/RedSquirrelM365Copilot.cpp
    Llm/RedSquirrelQuickModel.cpp
    Mcp/RedSquirrelAgentMcpApproval.cpp
    Mcp/RedSquirrelAgentMcpServer.cpp
    Mcp/RedSquirrelMcpClient.cpp
    Mcp/RedSquirrelRemoteTools.cpp
    Mcp/RedSquirrelVerbTable.cpp
    Llm/RedSquirrelProvider.cpp
    Llm/RedSquirrelProviderConfig.cpp
    Llm/RedSquirrelWinHttp.cpp
)
target_include_directories(RSCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/Ado"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library"
    "${CMAKE_CURRENT_SOURCE_DIR}/Agent"
    "${CMAKE_CURRENT_SOURCE_DIR}/Chat"
    "${CMAKE_CURRENT_SOURCE_DIR}/Cli"
    "${CMAKE_CURRENT_SOURCE_DIR}/Command"
    "${CMAKE_CURRENT_SOURCE_DIR}/Eval"
    "${CMAKE_CURRENT_SOURCE_DIR}/Common"
    "${CMAKE_CURRENT_SOURCE_DIR}/Storage"
    "${CMAKE_CURRENT_SOURCE_DIR}/Flow"
    "${CMAKE_CURRENT_SOURCE_DIR}/Gear"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bench"
    "${CMAKE_CURRENT_SOURCE_DIR}/Nightly"
    "${CMAKE_CURRENT_SOURCE_DIR}/Triage"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bisect"
    "${CMAKE_CURRENT_SOURCE_DIR}/Git"
    "${CMAKE_CURRENT_SOURCE_DIR}/GuideMe"
    "${CMAKE_CURRENT_SOURCE_DIR}/Index"
    "${CMAKE_CURRENT_SOURCE_DIR}/Llm"
    "${CMAKE_CURRENT_SOURCE_DIR}/Mcp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Overview"
    "${CMAKE_CURRENT_SOURCE_DIR}/Retrieval"
    "${CMAKE_CURRENT_SOURCE_DIR}/Search"
    "${CMAKE_CURRENT_SOURCE_DIR}/Review"
    "${CMAKE_CURRENT_SOURCE_DIR}/Analysis"
    "${CMAKE_CURRENT_SOURCE_DIR}/Flow/Nodes"
    "${CMAKE_CURRENT_SOURCE_DIR}/Integration"
)
target_include_directories(RSCore SYSTEM PUBLIC "${REDSQUIRREL_THIRD_PARTY}")   # nlohmann/json.hpp
target_link_libraries(RSCore PUBLIC ${REDSQUIRREL_SQLITE} RedSquirrelTreeSitter RedSquirrelTinyXml)

# IMPORTANT: REDSQUIRREL_WITH_MCP_SERVER turns on the MCP server commands: `rs mcp`, `rs mcp-agent` and `rs host` (writes the MCP host
# configs). It is stdio only and opens no port: an MCP host (Claude Code, Copilot, ...) starts rs.exe from its file path and talks over
# stdin/stdout. OFF by default and a programmer must set it by hand. It is OFF for the Phase 1 laptop build and must NOT be turned on
# without IT approval. When OFF the commands answer "MCP server is not in this build" and exit non-zero, and Settings > Agents shows
# the MCP part greyed with that reason. The build queue's test builds set it ON on purpose (the MCP tests and click scripts need it).
option(REDSQUIRREL_WITH_MCP_SERVER "Enable the MCP server commands (rs mcp, rs mcp-agent, rs host); stdio only, needs IT approval" OFF)
if(REDSQUIRREL_WITH_MCP_SERVER)
    target_compile_definitions(RSCore PUBLIC REDSQUIRREL_WITH_MCP_SERVER=1)
endif()

# Phase 1 (IT handover) build: the app opens only folders and plain documents with the system and copies every address instead of
# opening it (OpenWithSystem in ui/.../Platform/RedSquirrelShare.cpp). OFF by default; tools/package_beta.cmd turns it ON.
option(REDSQUIRREL_PHASE1 "Phase 1 (IT) build: allowlist for what the app opens with the system" OFF)
if(REDSQUIRREL_PHASE1)
    target_compile_definitions(RSCore PUBLIC REDSQUIRREL_PHASE1=1)
endif()

# Demo data: the recorded Azure DevOps replies behind "Try with recorded data", the tour and the stand-in samples.
# On for development (tests and click scripts use it); off for packages that leave the team, which then compile none of it
# and show empty states instead.
option(REDSQUIRREL_DEMO_DATA "Compile in the recorded Azure DevOps demo and the stand-in samples" ON)
if(REDSQUIRREL_DEMO_DATA)
    target_sources(RSCore PRIVATE Ado/RedSquirrelAdoDemo.cpp)
    target_compile_definitions(RSCore PUBLIC REDSQUIRREL_DEMO_DATA=1)
endif()

# TestBench (beta): integration test suites as commands (test_list, test_run, ...) when beta/TestBench is present.
option(REDSQUIRREL_WITH_ADO_READER "Build the signed-in Azure DevOps reader (Edge WebView2, needs its SDK); OFF = no reader, PR pages show stored copy or demo data" ON)
option(REDSQUIRREL_WITH_TESTBENCH "Add TestBench's test commands from beta/TestBench" ON)
set(REDSQUIRREL_TESTBENCH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../beta/TestBench")
if(REDSQUIRREL_WITH_TESTBENCH AND EXISTS "${REDSQUIRREL_TESTBENCH_DIR}/CMakeLists.txt")
    set(TESTBENCH_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(RSGUARD_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${REDSQUIRREL_TESTBENCH_DIR}" "${CMAKE_BINARY_DIR}/beta-TestBench" EXCLUDE_FROM_ALL)
    target_sources(RSCore PRIVATE Command/RedSquirrelTestCommands.cpp)
    target_link_libraries(RSCore PUBLIC TestBench)
    target_compile_definitions(RSCore PUBLIC REDSQUIRREL_WITH_TESTBENCH=1)
    set(REDSQUIRREL_TESTBENCH_TESTS Tests/RedSquirrelTestCommandsTests.cpp Tests/RedSquirrelBenchNodesTests.cpp)
    message(STATUS "RSCore: TestBench test commands from beta/TestBench")
endif()
if(NOT WIN32)
    find_package(CURL QUIET)   # model calls on Linux and macOS; without it they fail with a reason
    if(CURL_FOUND)
        target_sources(RSCore PRIVATE Llm/RedSquirrelCurlHttp.cpp)
        target_compile_definitions(RSCore PRIVATE REDSQUIRREL_HAVE_CURL)
        target_link_libraries(RSCore PRIVATE CURL::libcurl)
    endif()
endif()
if(WIN32)
    target_link_libraries(RSCore PRIVATE winhttp crypt32)   # crypt32: DPAPI for the full activity log
    # The signed-in Azure DevOps reader (Edge WebView2), when its SDK is in third_party/webview2: the headers in include/
    # and the static loader in x64/. Without it RedSquirrel builds as before and ADO sync says the reader is not built.
    # REDSQUIRREL_WITH_ADO_READER (default ON) switches it off on purpose, e.g. for a build IT approves without a browser:
    # then nothing of WebView2 is linked and the reader is null (stored copy and demo data still show; git fetch is unaffected).
    set(REDSQUIRREL_WEBVIEW2 "${REDSQUIRREL_THIRD_PARTY}/webview2")
    if(NOT REDSQUIRREL_WITH_ADO_READER)
        message(STATUS "RSCore: Azure DevOps reader switched off (REDSQUIRREL_WITH_ADO_READER=OFF)")
    elseif(NOT (EXISTS "${REDSQUIRREL_WEBVIEW2}/include/WebView2.h" AND EXISTS "${REDSQUIRREL_WEBVIEW2}/x64/WebView2LoaderStatic.lib"))
        message(WARNING "RSCore: REDSQUIRREL_WITH_ADO_READER is ON but the WebView2 SDK is missing in ${REDSQUIRREL_WEBVIEW2}; building without the Azure DevOps reader")
    else()
        target_compile_definitions(RSCore PRIVATE RS_HAVE_WEBVIEW2)
        target_include_directories(RSCore SYSTEM PRIVATE "${REDSQUIRREL_WEBVIEW2}/include")
        target_link_libraries(RSCore PUBLIC "${REDSQUIRREL_WEBVIEW2}/x64/WebView2LoaderStatic.lib" version)
        message(STATUS "RSCore: Azure DevOps reader with WebView2")
    endif()
endif()
if(MSVC)
    target_compile_options(RSCore PRIVATE /W3 /WX /utf-8)
else()
    target_compile_options(RSCore PRIVATE -Wall -Wextra -Werror)
endif()
# Precompiled headers (option in the top CMakeLists.txt; not defined when RSCore is built inside APACE, which then builds as before).
# PRIVATE: the programs that link RSCore do not inherit it. nlohmann/json.hpp comes with the include folder above.
if(REDSQUIRREL_PCH)
    target_precompile_headers(RSCore PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${REDSQUIRREL_PCH_STD};<nlohmann/json.hpp$<ANGLE-R>;<sqlite3.h$<ANGLE-R>>")
endif()

# The flow presets ship as files: next to rs (copied after each build) and, for builds run from the build folder, found
# in the source tree.
set_source_files_properties(Agent/RedSquirrelPresetLibrary.cpp PROPERTIES
    COMPILE_DEFINITIONS "REDSQUIRREL_SOURCE_PRESETS=\"${CMAKE_CURRENT_SOURCE_DIR}/Flow/Presets\"")

# The Guide me routes ship as files (data/guideme): next to the app (copied after each build, see ui/imgui) and, for builds run
# from the build folder, found in the source tree.
set_source_files_properties(GuideMe/RedSquirrelGuideMe.cpp PROPERTIES
    COMPILE_DEFINITIONS "REDSQUIRREL_SOURCE_GUIDEME=\"${CMAKE_CURRENT_SOURCE_DIR}/../data/guideme/routes\"")

# AnswerEval's questions ship as a file (tests/eval/answers.json): next to the app (data/eval, copied after each build, see ui/imgui) and, for
# builds run from the build folder, found in the source tree.
set_source_files_properties(Eval/RedSquirrelAnswerEval.cpp PROPERTIES
    COMPILE_DEFINITIONS "REDSQUIRREL_SOURCE_ANSWERS=\"${CMAKE_CURRENT_SOURCE_DIR}/../tests/eval/answers.json\"")
set_source_files_properties(Eval/RedSquirrelReviewEval.cpp PROPERTIES
    COMPILE_DEFINITIONS "REDSQUIRREL_SOURCE_REVIEWS=\"${CMAKE_CURRENT_SOURCE_DIR}/../tests/eval/reviews.json\"")
set_source_files_properties(Eval/RedSquirrelTriageEval.cpp PROPERTIES
    COMPILE_DEFINITIONS "REDSQUIRREL_SOURCE_TRIAGE=\"${CMAKE_CURRENT_SOURCE_DIR}/../tests/eval/triage.json\"")

# The APACE link (RSCore/Apace): RedSquirrel's client for APACE's remote-control line protocol, the only code here that
# opens a socket (127.0.0.1 only). It is a library of its own, so that the offline build provably holds none of it:
# RSCore and the app link it only when REDSQUIRREL_WITH_APACE_LINK is ON. OFF by default; the IT package keeps it OFF
# (tools/package_beta.cmd). The unit tests link the library directly, whatever the option says.
option(REDSQUIRREL_WITH_APACE_LINK "Link the APACE link (a loopback TCP client for APACE's remote control); never in the IT package" OFF)
add_library(RedSquirrelApaceLink STATIC
    Apace/RedSquirrelApaceIntegrationBackend.cpp
    Apace/RedSquirrelApaceLinkClient.cpp
    Apace/RedSquirrelApaceLinkService.cpp
    Apace/RedSquirrelApaceProcessCatalog.cpp
    Apace/RedSquirrelApaceReplies.cpp
    Apace/RedSquirrelApaceRun.cpp
    Apace/RedSquirrelApaceSocket.cpp
    Apace/RedSquirrelApaceTcpTransport.cpp
    Apace/RedSquirrelApaceTransport.cpp
)
target_include_directories(RedSquirrelApaceLink PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Apace")
target_link_libraries(RedSquirrelApaceLink PUBLIC RSCore)
if(WIN32)
    target_link_libraries(RedSquirrelApaceLink PUBLIC ws2_32)
endif()
if(REDSQUIRREL_WITH_APACE_LINK)
    target_compile_definitions(RedSquirrelApaceLink PUBLIC REDSQUIRREL_WITH_APACE_LINK=1)
    target_compile_definitions(RSCore PUBLIC REDSQUIRREL_WITH_APACE_LINK=1)   # the runner then asks APACE for remote control
    message(STATUS "RSCore: APACE link ON (not for the IT package)")
endif()

# The stand-in APACE for the link's tests and demos ("SIMULATOR, not APACE", tests/apace_simulator): the answering part
# as a library for the unit tests; the program with its window is built in ui/imgui. Never part of a package.
add_library(ApaceSimulatorCore STATIC "${CMAKE_CURRENT_SOURCE_DIR}/../tests/apace_simulator/ApaceSimulator.cpp")
target_include_directories(ApaceSimulatorCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../tests/apace_simulator")
target_link_libraries(ApaceSimulatorCore PUBLIC RedSquirrelApaceLink)

# rs: the command line and MCP server on the same commands as the app.
add_executable(RedSquirrelCli Cli/RedSquirrelCliMain.cpp)
set_target_properties(RedSquirrelCli PROPERTIES OUTPUT_NAME rs)
target_link_libraries(RedSquirrelCli PRIVATE RSCore)
# Copied on every build, not only when rs links, so a changed preset never hides behind an old copy.
add_custom_command(TARGET RedSquirrelCli POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Flow/Presets" "$<TARGET_FILE_DIR:RedSquirrelCli>/presets")
if(WIN32)
    target_link_libraries(RedSquirrelCli PRIVATE shell32)
endif()
if(MSVC)
    target_compile_options(RedSquirrelCli PRIVATE /W3 /WX /utf-8)
else()
    target_compile_options(RedSquirrelCli PRIVATE -Wall -Wextra -Werror)
endif()

if(EXISTS "${REDSQUIRREL_THIRD_PARTY}/googletest/CMakeLists.txt")
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)   # /MD, like APACE
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    add_subdirectory("${REDSQUIRREL_THIRD_PARTY}/googletest" googletest EXCLUDE_FROM_ALL)
endif()
if(TARGET GTest::gtest_main)
    add_executable(RSCoreTests
        Tests/RedSquirrelAdoTests.cpp
        Tests/RedSquirrelApaceRunnerTests.cpp
        Tests/RedSquirrelApaceLinkClientTests.cpp
        Tests/RedSquirrelApaceLinkServiceTests.cpp
        Tests/RedSquirrelApaceProcessCatalogTests.cpp
        Tests/RedSquirrelApaceRunTests.cpp
        Tests/RedSquirrelApaceSimulatorTests.cpp
        Tests/RedSquirrelApaceTransportTests.cpp
        Tests/RedSquirrelAdoReplayTests.cpp
        Tests/RedSquirrelAdoSyncTests.cpp
        Tests/RedSquirrelLibraryTests.cpp
        Tests/RedSquirrelAgentTests.cpp
        Tests/RedSquirrelChatTests.cpp
        Tests/RedSquirrelCliTests.cpp
        Tests/RedSquirrelBuildInfoTests.cpp
        Tests/RedSquirrelCommandTests.cpp
        Tests/RedSquirrelHashTests.cpp
        Tests/RedSquirrelCodeSearchTests.cpp
        Tests/RedSquirrelCppParserTests.cpp
        Tests/RedSquirrelDocumentTests.cpp
        Tests/RedSquirrelFlowTests.cpp
        Tests/RedSquirrelLogicNodesTests.cpp
        Tests/RedSquirrelModelNodesTests.cpp
        Tests/RedSquirrelAgentLoopTests.cpp
        Tests/RedSquirrelAgentPacketTests.cpp
        Tests/RedSquirrelAgentPartsTests.cpp
        Tests/RedSquirrelAgentCopyLedgerTests.cpp
        Tests/RedSquirrelAgentBranchTests.cpp
        Tests/RedSquirrelAgentJobsTests.cpp
        Tests/RedSquirrelAgentToolsTests.cpp
        Tests/RedSquirrelAgentMcpTests.cpp
        Tests/RedSquirrelAgentMcpApprovalTests.cpp
        Tests/RedSquirrelAgentBuildToolsTests.cpp
        Tests/RedSquirrelAgentMergeTests.cpp
        Tests/RedSquirrelAgentAutoModeTests.cpp
        Tests/RedSquirrelGearWalkTests.cpp
        Tests/RedSquirrelBenchTests.cpp
        Tests/RedSquirrelNightlyTests.cpp
        Tests/RedSquirrelNightlyRealTests.cpp
        Tests/RedSquirrelNightlyStaticTests.cpp
        Tests/RedSquirrelNightlyNodeTests.cpp
        Tests/RedSquirrelTriageTests.cpp
        Tests/RedSquirrelTriageJobTests.cpp
        Tests/RedSquirrelNightlySummaryTests.cpp
        Tests/RedSquirrelNightlySummaryJobTests.cpp
        Tests/RedSquirrelBisectTests.cpp
        Tests/RedSquirrelBisectJobTests.cpp
        Tests/RedSquirrelFixtureCache.cpp
        Tests/RedSquirrelTestGitCeiling.cpp
        Tests/RedSquirrelBranchReplayTests.cpp
        Tests/RedSquirrelGitTests.cpp
        Tests/RedSquirrelGraphLayoutTests.cpp
        Tests/RedSquirrelSolutionTests.cpp
        Tests/RedSquirrelIndexPipelineTests.cpp
        Tests/RedSquirrelSlowScopeTests.cpp
        Tests/RedSquirrelSyncTests.cpp
        Tests/RedSquirrelMailboxTests.cpp
        Tests/RedSquirrelIndexTests.cpp
        Tests/RedSquirrelLlmTests.cpp
        Tests/RedSquirrelOverviewTests.cpp
        Tests/RedSquirrelResolverTests.cpp
        Tests/RedSquirrelReviewTests.cpp
        Tests/RedSquirrelFocusTests.cpp
        Tests/RedSquirrelGuideMeTests.cpp
        Tests/RedSquirrelChangeSetTests.cpp
        Tests/RedSquirrelStoryCheckTests.cpp
        Tests/RedSquirrelPrContextTests.cpp
        Tests/RedSquirrelAgentContextTests.cpp
        Tests/RedSquirrelAgentPromptTests.cpp
        Tests/RedSquirrelAgentPacketKindsTests.cpp
        Tests/RedSquirrelGoldenPacketsTests.cpp
        Tests/RedSquirrelFlowDebugTests.cpp
        Tests/RedSquirrelFlowLoopTests.cpp
        Tests/RedSquirrelFlowEditTests.cpp
        Tests/RedSquirrelFlowSpecTests.cpp
        Tests/RedSquirrelFlowWireTests.cpp
        Tests/RedSquirrelFlowXmlV2Tests.cpp
        Tests/RedSquirrelGitFileDataNodesTests.cpp
        Tests/RedSquirrelCodePrNodesTests.cpp
        Tests/RedSquirrelFlowDslTests.cpp
        Tests/RedSquirrelPromptPartsTests.cpp
        Tests/RedSquirrelPresetLibraryTests.cpp
        Tests/RedSquirrelFlowSafetyTests.cpp
        Tests/RedSquirrelFlowPackTests.cpp
        Tests/RedSquirrelStaticChecksTests.cpp
        Tests/RedSquirrelSarifTests.cpp
        Tests/RedSquirrelParserFuzzTests.cpp
        Tests/RedSquirrelCompileDbTests.cpp
        Tests/RedSquirrelToolFinderTests.cpp
        Tests/RedSquirrelAnalysisProvidersTests.cpp
        Tests/RedSquirrelAnalysisRuleNamesTests.cpp
        Tests/RedSquirrelAnalysisRunnerTests.cpp
        Tests/RedSquirrelAnalysisSetupTests.cpp
        Tests/RedSquirrelAnalysisSuppressionsTests.cpp
        ${REDSQUIRREL_TESTBENCH_TESTS}
        Tests/RedSquirrelHumanNodesTests.cpp
        Tests/RedSquirrelFlowDraftTests.cpp
        Tests/RedSquirrelNotesTests.cpp
        Tests/RedSquirrelHtmlPageTests.cpp
        Tests/RedSquirrelFileKindsTests.cpp
        Tests/RedSquirrelAtlasWriterTests.cpp
        Tests/RedSquirrelMeaningSearchTests.cpp
        Tests/RedSquirrelAnswerAtlasCardsTests.cpp
        Tests/RedSquirrelAgentCopyTargetsTests.cpp
        Tests/RedSquirrelRemoteToolsTests.cpp
        Tests/RedSquirrelLocalModelTests.cpp
        Tests/RedSquirrelLocalModelManagerTests.cpp
        Tests/RedSquirrelAnswerEvalTests.cpp
        Tests/RedSquirrelReviewFindingsTests.cpp
        Tests/RedSquirrelReviewJobTests.cpp
        Tests/RedSquirrelReviewEvalTests.cpp
        Tests/RedSquirrelQuickModelTests.cpp
        Tests/RedSquirrelMemoryTests.cpp
        Tests/RedSquirrelEvalTests.cpp
        Tests/RedSquirrelFixtureEvalTests.cpp
        Tests/RedSquirrelWorldFactsTests.cpp
        Tests/RedSquirrelFunctionFlowTests.cpp
        Tests/RedSquirrelDescriberTests.cpp
        Tests/RedSquirrelFolderSummaryTests.cpp
        Tests/RedSquirrelAgentPageTests.cpp
        Tests/RedSquirrelWalkTreeTests.cpp
        Tests/RedSquirrelAtlasRulesTests.cpp
        Tests/RedSquirrelReadingOrderTests.cpp
        Tests/RedSquirrelRetrievalTests.cpp
        Tests/RedSquirrelTreeSitterTests.cpp
        Tests/RedSquirrelStorageTests.cpp
        Tests/RedSquirrelDatabaseSplitTests.cpp
        Tests/RedSquirrelStabilityTests.cpp
        Tests/RedSquirrelUserDataTests.cpp
        Tests/RedSquirrelWriterSurvivalTests.cpp
        Tests/RedSquirrelActionLogTests.cpp
        Tests/RedSquirrelActionLogChokePointTests.cpp
        Tests/RedSquirrelProcessStopTests.cpp
        Tests/RedSquirrelActionLogViewTests.cpp
        Tests/RedSquirrelMyRunsTests.cpp
        Tests/RedSquirrelTaskHubTests.cpp
        Tests/RedSquirrelOneDefinitionTests.cpp
        Tests/RedSquirrelUiStartsReportTests.cpp
        Tests/RedSquirrelRequestQueueTests.cpp
        Tests/RedSquirrelSessionLinksTests.cpp
        Tests/RedSquirrelRulesTests.cpp
        Tests/RedSquirrelBaselineTests.cpp
        Tests/RedSquirrelRuleSourceTests.cpp
        Tests/RedSquirrelCodeRuleKindsTests.cpp
        Tests/RedSquirrelPrCheckTests.cpp
        Tests/RedSquirrelGuidelinesTests.cpp
        Tests/RedSquirrelFailurePathTests.cpp
        Tests/RedSquirrelThreadsTests.cpp
        Tests/RedSquirrelGitServiceTests.cpp
        Tests/RedSquirrelIntegrationModelTests.cpp
        Tests/RedSquirrelIntegrationRunnerTests.cpp
        Tests/RedSquirrelIntegrationTableTests.cpp
        Tests/RedSquirrelApaceIntegrationBackendTests.cpp
        Tests/RedSquirrelIntegrationPlaybookTests.cpp
        Tests/RedSquirrelIntegrationSchemaTests.cpp
    )
    # The diff view model is plain C++ in the UI tree; the failure-path tests exercise it here when the UI sources are present.
    set(REDSQUIRREL_DIFF_MODEL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../ui/imgui/RedSquirrel/Chat")
    if(EXISTS "${REDSQUIRREL_DIFF_MODEL_DIR}/RedSquirrelDiffModel.cpp")
        target_sources(RSCoreTests PRIVATE "${REDSQUIRREL_DIFF_MODEL_DIR}/RedSquirrelDiffModel.cpp")
        target_include_directories(RSCoreTests PRIVATE "${REDSQUIRREL_DIFF_MODEL_DIR}")
        target_compile_definitions(RSCoreTests PRIVATE REDSQUIRREL_FAILURE_DIFF_MODEL=1)
    endif()
    target_link_libraries(RSCoreTests PRIVATE RSCore RedSquirrelApaceLink ApaceSimulatorCore GTest::gtest_main)
    if(REDSQUIRREL_PCH)
        target_precompile_headers(RSCoreTests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${REDSQUIRREL_PCH_STD};<nlohmann/json.hpp$<ANGLE-R>;<gtest/gtest.h$<ANGLE-R>>")
    endif()
    if(REDSQUIRREL_UNITY_TESTS)
        # Batches of 8 files. Files that include windows.h or define a macro of their own (REQUIRE_GIT_SEED), and the shared fixture sources, stay
        # single so a macro or a using-directive cannot leak into the files beside them; FailurePathTests is simply too big to share a batch.
        set_target_properties(RSCoreTests PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 8)
        set_source_files_properties(Tests/RedSquirrelFixtureCache.cpp Tests/RedSquirrelTestGitCeiling.cpp Tests/RedSquirrelCodeRuleKindsTests.cpp
            Tests/RedSquirrelFailurePathTests.cpp Tests/RedSquirrelBisectJobTests.cpp
            PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
        if(TARGET RSCoreTests AND EXISTS "${REDSQUIRREL_DIFF_MODEL_DIR}/RedSquirrelDiffModel.cpp")
            set_source_files_properties("${REDSQUIRREL_DIFF_MODEL_DIR}/RedSquirrelDiffModel.cpp" PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
        endif()
    endif()
    if(NOT REDSQUIRREL_DEMO_DATA)
        # These tests read the recorded demo; without it they are left out.
        get_target_property(rscoreTestSources RSCoreTests SOURCES)
        list(REMOVE_ITEM rscoreTestSources Tests/RedSquirrelAdoTests.cpp Tests/RedSquirrelStoryCheckTests.cpp Tests/RedSquirrelPrContextTests.cpp Tests/RedSquirrelGoldenPacketsTests.cpp)
        set_target_properties(RSCoreTests PROPERTIES SOURCES "${rscoreTestSources}")
    endif()
    if(TARGET fake_apace)
        add_dependencies(RSCoreTests fake_apace)   # the flow nodes' tests start the stand-in hook
        target_compile_definitions(RSCoreTests PRIVATE REDSQUIRREL_FAKE_APACE="$<TARGET_FILE:fake_apace>")
    endif()
    # The sources of ui/ and RSCore, read by the one-definition-per-type-name test.
    target_compile_definitions(RSCoreTests PRIVATE REDSQUIRREL_SOURCE_TREE="${CMAKE_CURRENT_SOURCE_DIR}/..")
    # Test repositories with known answers (Tests/Fixtures), read from the source tree.
    target_compile_definitions(RSCoreTests PRIVATE REDSQUIRREL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures"
        REDSQUIRREL_WORLD_ADO="${CMAKE_CURRENT_SOURCE_DIR}/../tests/ui/fixtures/world_ado"
        REDSQUIRREL_WORLD_SRC="${CMAKE_CURRENT_SOURCE_DIR}/../tests/ui/fixtures/world_src"
        REDSQUIRREL_WORLD_FACTS="${CMAKE_CURRENT_SOURCE_DIR}/../tests/golden/world_facts.json"
        REDSQUIRREL_ANSWERS="${CMAKE_CURRENT_SOURCE_DIR}/../tests/eval/answers.json"
        REDSQUIRREL_REVIEWS="${CMAKE_CURRENT_SOURCE_DIR}/../tests/eval/reviews.json"
        REDSQUIRREL_TRIAGE="${CMAKE_CURRENT_SOURCE_DIR}/../tests/eval/triage.json"
        REDSQUIRREL_FOCUS_REPO_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/../tests/ui/fixtures/focus_repo.sh"
        REDSQUIRREL_GUIDEME_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../data/guideme"
        REDSQUIRREL_GUIDEME_BROKEN="${CMAKE_CURRENT_SOURCE_DIR}/../tests/ui/fixtures/guideme/broken")
    # docs/schema is written from the built-in schemas by a test, so the copies in the repository never drift.
    target_compile_definitions(RSCoreTests PRIVATE REDSQUIRREL_DOCS_SCHEMA="${CMAKE_CURRENT_SOURCE_DIR}/../docs/schema")
    enable_testing()
    add_test(NAME RSCoreTests COMMAND RSCoreTests)

    # Speed and scale benchmark (tests/scale): its own small executable, skipped unless REDSQUIRREL_SCALE_REPO is set.
    add_executable(RSScaleTests Tests/RedSquirrelScaleTests.cpp)
    target_link_libraries(RSScaleTests PRIVATE RSCore GTest::gtest)
    target_compile_definitions(RSScaleTests PRIVATE REDSQUIRREL_SCALE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tests/scale")
    add_test(NAME RSScaleTests COMMAND RSScaleTests)
endif()
