#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	// The index and chats live per user, so switching an APACE workspace keeps them. Layouts and UI
	// settings belong to the workspace inside APACE; the host points layoutFolder there.
	struct StorageSettings
	{
		std::filesystem::path databaseFile = DefaultDataFolder() / "redsquirrel.db";   // created on first start
		std::filesystem::path layoutFolder = DefaultDataFolder() / "Layouts";
	};

	struct IndexSettings
	{
		std::vector<std::string> includeGlobs = { "**/*.c", "**/*.cc", "**/*.cpp", "**/*.cxx", "**/*.ixx", "**/*.cppm",
			"**/*.h", "**/*.hh", "**/*.hpp", "**/*.hxx", "**/*.inl" };
		// Indexed and searchable as text, never parsed.
		std::vector<std::string> documentGlobs = { "**/*.md", "**/*.markdown", "**/*.rst", "**/*.txt", "**/*.adoc",
			"**/CMakeLists.txt", "**/*.cmake", "**/meson.build", "**/Makefile", "**/*.sln", "**/*.vcxproj" };
		// Generated code, even inside indexed folders.
		std::vector<std::string> excludeGlobs = { "**/*.pb.cc", "**/*.pb.h", "**/*_generated.h", "**/*.grpc.pb.*",
			"**/moc_*.cpp", "**/ui_*.h", "**/qrc_*.cpp", "**/*.generated.*", "**/*_gen.cpp", "**/*_gen.h", "**/*.g.cpp",
			"**/lex.yy.c", "**/*.tab.c", "**/*.tab.h" };
		// Build output, editor state and vendored code. Folders starting with "." are always skipped.
		std::vector<std::string> excludeFolders = { "generated", "gen", "autogen", "vcpkg_installed", "conan",
			"x64", "x86", "Win32", "Debug", "Release", "RelWithDebInfo", "ipch",
			"build", "_build", "out", "cmake-build-debug", "cmake-build-release", "CMakeFiles", "bin", "obj",
			"DerivedData", "Pods", "Carthage", "packages", "node_modules", "ThirdParty", "third_party",
			"extern", "external", "vendor", "ExternalLibraries", "3rdparty", "thirdparty" };
		std::uintmax_t maxFileBytes = 2'000'000;
		int parseThreads = 0;             // 0: one per processor core
		bool belowNormalPriority = false; // parse threads run below normal priority (Settings › Performance, background_priority)
		std::uintmax_t documentMaxBytes = 400'000;   // so one huge file does not crowd out the rest
		bool watch = true;                // reindex changed files in the background
		double watchIntervalSeconds = 3.0;
		double watchSettleSeconds = 1.5;  // wait this long after the last change
		// A shared index in the repository: files whose content matches it are not parsed.
		bool useSharedIndex = true;
		std::string sharedIndexFolder = ".redsquirrel";
	};

	// How much code goes to the model. Tokens are the expensive part, so every limit is explicit.
	struct RetrievalSettings
	{
		int contextTokenBudget = 5000;   // all excerpts and graph facts together
		int pinnedTokenBudget = 1200;    // pinned files, so a large pin cannot crowd out the search
		int seedTokenBudget = 1500;      // the starting context of a question
		bool askUseGrep = true;          // setting ask_use_grep: a quoted string or a name the index does not know is searched as text (RSCore/Search)
		int maxChunks = 12;
		int maxGraphFacts = 40;
		int chunkContextLines = 4;       // lines around a symbol, never into the next symbol
		double minEdgeConfidence = 0.4;  // weaker graph edges are left out of answers
	};

	// The wire format of a provider. M365 Copilot is the Microsoft Graph Chat API (beta): text only.
	enum class ProviderKind { Anthropic, ChatCompletions, M365Copilot };

	// One model endpoint. Agent nodes pick a provider by name. The key is never stored: it is read
	// from the environment variable named here (empty for a local server without a key).
	struct ProviderSettings
	{
		std::string name = "Claude";
		ProviderKind kind = ProviderKind::Anthropic;
		std::string baseUrl = "https://api.anthropic.com";   // chat completions: up to and including /v1
		std::string model = "claude-sonnet-5-5";
		std::string apiKeyEnv = "ANTHROPIC_API_KEY";
		bool stream = true;          // text reaches the chat while the model writes
		bool cachePrompt = true;     // Anthropic: cache the system prompt and tools between turns
		int timeoutSeconds = 120;
		int maxRetries = 3;
		bool tools = true;           // the model may call tools; off for text-only models

		// What flows read instead of the vendor: a provider without tools only serves text-only steps.
		bool UsesTools() const { return tools && kind != ProviderKind::M365Copilot; }
	};

	struct CoreSettings
	{
		StorageSettings storage;
		IndexSettings index;
		RetrievalSettings retrieval;
		std::vector<ProviderSettings> providers = { ProviderSettings{} };
	};
}
