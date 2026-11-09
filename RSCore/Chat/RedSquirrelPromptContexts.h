#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel
{
	// Where a prompt context goes in what is sent or copied. More places can join later (before the code,
	// after the answer format, ...); the stores and the editor go by this list.
	enum class ContextPlace
	{
		Header,   // before everything: who we are, house rules, the language to answer in
		Footer,   // after everything: how to answer, what to leave out
	};
	const char* ContextPlaceName(ContextPlace place);
	ContextPlace ContextPlaceFrom(const std::string& name);

	// A piece of text the team or one person adds to every brief and, when connected, to every model request.
	struct PromptContext
	{
		std::string id;
		std::string name;
		ContextPlace place = ContextPlace::Header;
		std::string text;
		bool enabled = true;
		bool team = false;   // team contexts live in the repository (.redsquirrel/prompt-contexts.json) and are shared by commit
	};

	// The team's contexts in the repository and the person's own in their data folder, read and written as JSON.
	// Headers come first in the order kept here, team before personal; footers the same at the end.
	class PromptContextStore
	{
	public:
		PromptContextStore(std::filesystem::path teamFile, std::filesystem::path personalFile);
		std::vector<PromptContext> List() const;
		std::string Save(PromptContext context);    // a new one gets an id; returns the id, empty on failure
		bool Remove(const std::string& id);
		// The text with the enabled headers before it and footers after it.
		std::string Apply(const std::string& body) const;

	private:
		std::vector<PromptContext> Read(const std::filesystem::path& file, bool team) const;
		bool Write(const std::filesystem::path& file, const std::vector<PromptContext>& contexts) const;
		std::filesystem::path teamFile;
		std::filesystem::path personalFile;
	};
}
