#include "RedSquirrelHostSetup.h"

#include <fstream>
#include <sstream>

#include "RedSquirrelChat.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProvider.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kStart = "<!-- redsquirrel:start -->";
		constexpr const char* kEnd = "<!-- redsquirrel:end -->";

		constexpr const char* kInstructions =
			"## RedSquirrel code tools\n\n"
			"This repository is indexed by RedSquirrel. Use its MCP tools before reading whole files: they answer from the\n"
			"index and cost far fewer tokens.\n\n"
			"- Find: `search_symbols`, `find_text`, `search_docs`\n"
			"- Read: `read_symbol` (one function or class), `read_code` (a line range), `file_overview`\n"
			"- Relations: `callers`, `callees`, `class_hierarchy`\n"
			"- Pictures and impact: `explain_view` (call_flow, impact, class_tree, file_impact, module_map, include_cycles)\n"
			"- Reviews: `review_changes` lists the touched functions and the callers to check\n"
			"- `git_status` shows the branch. Changes are proposed as diffs; RedSquirrel applies them only after a person approves.\n";

		std::string ReadHome()
		{
			const std::string profile = ReadEnvironment("USERPROFILE");   // Windows
			return profile.empty() ? ReadEnvironment("HOME") : profile;
		}

		bool ReadFile(const std::filesystem::path& file, std::string& text)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
				return false;
			std::ostringstream content;
			content << stream.rdbuf();
			text = content.str();
			return true;
		}

		// The host's server list with RedSquirrel set; every other entry stays as it was.
		HostFile McpFile(const std::filesystem::path& root, const std::filesystem::path& relPath, const char* listKey, Json server,
			std::string& error)
		{
			HostFile file{ relPath, {}, false };
			std::string text;
			Json config = Json::object();
			if (ReadFile(root / relPath, text))
			{
				file.exists = true;
				config = Json::parse(text, nullptr, false, true);   // comments allowed, as VS Code writes them
				if (!config.is_object())
				{
					error = ToUtf8(relPath) + " is not valid JSON; fix it first, nothing was changed";
					return file;
				}
			}
			if (!config.contains(listKey) || !config[listKey].is_object())
				config[listKey] = Json::object();
			config[listKey]["redsquirrel"] = std::move(server);
			file.content = config.dump(2) + "\n";
			return file;
		}
	}

	std::string WithInstructions(const std::string& existing)
	{
		const std::string section = std::string(kStart) + "\n" + kInstructions + kEnd + "\n";
		const std::size_t start = existing.find(kStart);
		const std::size_t end = existing.find(kEnd);
		if (start != std::string::npos && end != std::string::npos && end > start)
		{
			std::size_t after = end + std::string(kEnd).size();
			if (after < existing.size() && existing[after] == '\n')
				++after;
			return (existing.substr(0, start) + section + existing.substr(after));
		}
		if (existing.empty())
			return section;
		return (existing + (existing.back() == '\n' ? "\n" : "\n\n") + section);
	}

	std::vector<HostFile> HostSetupFiles(const std::string& host, const std::filesystem::path& root,
		const std::filesystem::path& rsProgram, std::string& error)
	{
		const Json arguments = Json::array({ "--repo", ToUtf8(root), "mcp" });
		std::vector<HostFile> files;
		std::filesystem::path instructions;
		if (host == "claude")
		{
			files.push_back(McpFile(root, ".mcp.json", "mcpServers", { { "command", ToUtf8(rsProgram) }, { "args", arguments } }, error));
			instructions = "CLAUDE.md";
		}
		else if (host == "copilot")
		{
			files.push_back(McpFile(root, std::filesystem::path(".vscode") / "mcp.json", "servers",
				{ { "type", "stdio" }, { "command", ToUtf8(rsProgram) }, { "args", arguments } }, error));
			instructions = std::filesystem::path(".github") / "copilot-instructions.md";
		}
		else if (host == "copilot-cli")
		{
			// The Copilot CLI reads its servers from the user's home, not from the repository.
			const std::string home = ReadHome();
			if (home.empty())
			{
				error = "No home folder (USERPROFILE or HOME) for the Copilot CLI settings";
				return {};
			}
			files.push_back(McpFile(root, FromUtf8(home) / ".copilot" / "mcp-config.json", "mcpServers",
				{ { "type", "stdio" }, { "command", ToUtf8(rsProgram) }, { "args", arguments } }, error));
			instructions = std::filesystem::path(".github") / "copilot-instructions.md";
		}
		else
		{
			error = "Unknown host '" + host + "'; use claude, copilot (VS Code) or copilot-cli";
			return {};
		}
		if (!error.empty())
			return {};
		HostFile notes{ instructions, {}, false };
		std::string existing;
		notes.exists = ReadFile(root / instructions, existing);
		notes.content = WithInstructions(existing);
		files.push_back(std::move(notes));
		return files;
	}
}
