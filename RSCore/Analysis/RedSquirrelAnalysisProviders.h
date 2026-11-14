#pragma once
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelCompileDb.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelSarif.h"
#include "RedSquirrelToolFinder.h"

namespace redsquirrel
{
	// How much a tool checks; the Tools card picks one per tool.
	enum class AnalysisLevel
	{
		Bugs,          // real defects only: null dereference, uninitialised memory, overruns, leaks
		Recommended,   // bugs plus lifetime, concurrency and performance
		Full           // every rule the tool has that fits C++ (Core Guidelines, modernize, readability)
	};
	std::string AnalysisLevelName(AnalysisLevel level);          // "bugs" | "recommended" | "full"
	AnalysisLevel AnalysisLevelFrom(const std::string& name);   // unknown: Recommended

	// One process run for one file.
	struct AnalysisJob
	{
		std::string program;
		std::vector<std::string> arguments;
		std::string workingDirectory;
		std::string outputFile;          // the tool writes its report here; empty: the report is stdout
		ProcessEnvironment environment;  // MSVC: the vcvars64 variables
	};

	// An analyser outside RedSquirrel: MSVC Code Analysis, clang-tidy, cppcheck. Building the job and reading its output
	// are pure, so they are tested without the tool; only running the job touches the PC.
	class AnalysisProvider
	{
	public:
		virtual ~AnalysisProvider() = default;
		virtual std::string Id() const = 0;      // "msvc" | "clang-tidy" | "cppcheck"; findings' checks are "<id>:<rule>"
		virtual std::string Name() const = 0;    // "MSVC Code Analysis"
		virtual const ToolInfo& Tool() const = 0;
		// Changes whenever the same file could get other findings: tool version and the level's rule set.
		virtual std::string CacheKey(AnalysisLevel level) const = 0;
		// Empty when the file cannot be checked by this tool (header without a command, a C# file); why says so.
		// scratchFolder: a folder of this run for output files and, for clang-tidy, a one-file compile_commands.json.
		virtual std::optional<AnalysisJob> BuildJob(const FileCommand& command, AnalysisLevel level, const std::string& scratchFolder,
			std::string& why) const = 0;
		virtual std::vector<SarifFinding> ReadOutput(const std::string& stdoutText, const std::string& outputFileText,
			const std::string& root) const = 0;
	};

	// One provider per found tool among msvc, clang-tidy and cppcheck (cmake and ninja are not analysers).
	// msvcEnvironment: what CaptureVcvarsEnvironment returned (empty off Windows).
	std::vector<std::unique_ptr<AnalysisProvider>> MakeAnalysisProviders(const std::vector<ToolInfo>& tools,
		const ProcessEnvironment& msvcEnvironment);
	// Windows: runs `cmd /c call "<vcvars64.bat>" >nul && set` once and returns the variables vcvars added or changed.
	ProcessEnvironment CaptureVcvarsEnvironment(const ToolInfo& msvc, const std::atomic<bool>* cancel = nullptr);

	// The pure parts, for tests.
	std::vector<std::string> MsvcAnalyzeArguments(const FileCommand& command, AnalysisLevel level, const std::string& sarifFile,
		const std::string& ruleSetFile, const std::string& ruleSetFolder, const std::string& pluginFolder);
	std::string MsvcRuleSetXml(AnalysisLevel level);   // a .ruleset that includes VS's own rule sets for the level
	std::string ClangTidyChecks(AnalysisLevel level);
	std::vector<std::string> ClangTidyArguments(const FileCommand& command, AnalysisLevel level, const std::string& compileDbFolder);
	std::string OneFileCompileCommands(const FileCommand& command);   // compile_commands.json text with this one entry
	std::vector<SarifFinding> ParseClangTidyOutput(const std::string& text, const std::string& root, const std::string& version);
	std::vector<std::string> CppcheckArguments(const FileCommand& command, AnalysisLevel level, const std::string& sarifFile);
}
