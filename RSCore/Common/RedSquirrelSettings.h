#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel
{
	struct StorageSettings
	{
		std::filesystem::path databaseFile;   // created with its folder on first start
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
			"extern", "external", "vendor" };
		std::uintmax_t maxFileBytes = 2'000'000;
		int parseThreads = 0;             // 0: one per processor core
		std::uintmax_t documentMaxBytes = 400'000;   // so one huge file does not crowd out the rest
		bool watch = true;                // reindex changed files in the background
		double watchIntervalSeconds = 3.0;
		double watchSettleSeconds = 1.5;  // wait this long after the last change
	};

	struct CoreSettings
	{
		StorageSettings storage;
		IndexSettings index;
	};
}
