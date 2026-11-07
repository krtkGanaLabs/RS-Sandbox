#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel
{
	// A file that connects an AI host (Claude Code, GitHub Copilot in VS Code) to `rs mcp`, with
	// the content it should have after the change. Existing settings and text are kept.
	struct HostFile
	{
		std::filesystem::path relPath;
		std::string content;
		bool exists = false;
	};

	// The files for a host ("claude" or "copilot"): its MCP server list with RedSquirrel added, and
	// its instructions file with a RedSquirrel section added or replaced. Empty with error set when
	// the host is unknown or an existing file cannot be read as JSON.
	std::vector<HostFile> HostSetupFiles(const std::string& host, const std::filesystem::path& root,
		const std::filesystem::path& rsProgram, std::string& error);

	// The instructions section with its markers; a second run replaces it instead of adding another.
	std::string WithInstructions(const std::string& existing);
}
