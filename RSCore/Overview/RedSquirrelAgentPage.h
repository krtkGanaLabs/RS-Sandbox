#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel
{
	// A page an agent wrote for one source file, kept in the repository at .redsquirrel/atlas/<path>.md:
	//   ---
	//   source: <path>   sha256: <hash of the file it was written from>   made_by: <who>
	//   ---
	//   # <file name>
	//   **In one line:** <sentence>
	//   ## How it works / ## Who uses it / ## Watch out for   (Markdown under each)
	struct AgentPageSection
	{
		std::string title;
		std::string markdown;
	};

	struct AgentPage
	{
		bool found = false;
		std::string source;
		std::string sha256;
		std::string madeBy;
		std::string oneLine;                      // the sentence after "In one line:", Markdown
		std::vector<AgentPageSection> sections;   // in the order written
	};

	enum class AgentPageState
	{
		Unknown,    // the page names no hash, or the file cannot be read
		Current,    // the hash is the file's own: "matches this code"
		OutOfDate   // the file changed since: "out of date"
	};

	// The front matter and the sections; found is false for a text with neither.
	AgentPage ParseAgentPage(const std::string& text);
	AgentPageState AgentPageStateFor(const AgentPage& page, const std::string& currentSha256);

	// <root>/.redsquirrel/atlas/<relPath>.md
	std::filesystem::path AgentPagePath(const std::filesystem::path& root, const std::string& relPath);

	// Reads the page of a file and compares its hash with the file's (the file's lines may end in CR LF in the working tree, the
	// hash is taken of the text with LF as the page's author saw it, so either form counts). Not for the UI thread.
	struct LoadedAgentPage
	{
		AgentPage page;
		AgentPageState state = AgentPageState::Unknown;
	};
	LoadedAgentPage LoadAgentPage(const std::filesystem::path& root, const std::string& relPath);
}
