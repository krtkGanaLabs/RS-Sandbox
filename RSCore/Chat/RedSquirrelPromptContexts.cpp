#include "RedSquirrelPromptContexts.h"

#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	const char* ContextPlaceName(ContextPlace place)
	{
		return (place == ContextPlace::Footer ? "footer" : "header");
	}

	ContextPlace ContextPlaceFrom(const std::string& name)
	{
		return (name == "footer" ? ContextPlace::Footer : ContextPlace::Header);
	}

	PromptContextStore::PromptContextStore(std::filesystem::path teamFile, std::filesystem::path personalFile)
		: teamFile(std::move(teamFile)), personalFile(std::move(personalFile))
	{
	}

	std::vector<PromptContext> PromptContextStore::Read(const std::filesystem::path& file, bool team) const
	{
		std::vector<PromptContext> contexts;
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
			return contexts;
		std::stringstream text;
		text << stream.rdbuf();
		const nlohmann::json json = nlohmann::json::parse(text.str(), nullptr, false);
		if (!json.is_array())
			return contexts;
		for (const nlohmann::json& entry : json)
		{
			if (!entry.is_object())
				continue;
			PromptContext context;
			context.id = entry.value("id", "");
			context.name = entry.value("name", "");
			context.place = ContextPlaceFrom(entry.value("place", "header"));
			context.text = entry.value("text", "");
			context.enabled = entry.value("enabled", true);
			context.team = team;
			if (!context.id.empty())
				contexts.push_back(std::move(context));
		}
		return contexts;
	}

	bool PromptContextStore::Write(const std::filesystem::path& file, const std::vector<PromptContext>& contexts) const
	{
		nlohmann::json json = nlohmann::json::array();
		for (const PromptContext& context : contexts)
			json.push_back({ { "id", context.id }, { "name", context.name }, { "place", ContextPlaceName(context.place) },
				{ "text", context.text }, { "enabled", context.enabled } });
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		// Written beside and moved over, so a crash never leaves half a file.
		const std::filesystem::path temporary = file.string() + ".tmp";
		{
			std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
			stream << json.dump(1);
			if (!stream)
				return false;
		}
		std::filesystem::rename(temporary, file, error);
		return !error;
	}

	std::vector<PromptContext> PromptContextStore::List() const
	{
		std::vector<PromptContext> contexts = Read(teamFile, true);
		const std::vector<PromptContext> personal = Read(personalFile, false);
		contexts.insert(contexts.end(), personal.begin(), personal.end());
		return contexts;
	}

	std::string PromptContextStore::Save(PromptContext context)
	{
		if (context.id.empty())
		{
			static std::atomic<int> made{ 0 };   // two saved in one millisecond still differ
			context.id = "ctx" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch()).count()) + "-" + std::to_string(++made);
		}
		// A context that moved between team and personal leaves the other file.
		std::vector<PromptContext> team = Read(teamFile, true);
		std::vector<PromptContext> personal = Read(personalFile, false);
		const auto drop = [&](std::vector<PromptContext>& list) {
			for (auto it = list.begin(); it != list.end(); ++it)
				if (it->id == context.id)
				{
					list.erase(it);
					return;
				}
		};
		const auto put = [&](std::vector<PromptContext>& list) {
			for (PromptContext& each : list)
				if (each.id == context.id)
				{
					each = context;
					return;
				}
			list.push_back(context);
		};
		if (context.team)
		{
			drop(personal);
			put(team);
		}
		else
		{
			drop(team);
			put(personal);
		}
		const bool written = Write(teamFile, team) && Write(personalFile, personal);
		return (written ? context.id : std::string());
	}

	bool PromptContextStore::Remove(const std::string& id)
	{
		std::vector<PromptContext> team = Read(teamFile, true);
		std::vector<PromptContext> personal = Read(personalFile, false);
		const std::size_t before = team.size() + personal.size();
		std::erase_if(team, [&](const PromptContext& context) { return context.id == id; });
		std::erase_if(personal, [&](const PromptContext& context) { return context.id == id; });
		if (team.size() + personal.size() == before)
			return false;
		return (Write(teamFile, team) && Write(personalFile, personal));
	}

	std::string PromptContextStore::Apply(const std::string& body) const
	{
		std::string headers;
		std::string footers;
		for (const PromptContext& context : List())
		{
			if (!context.enabled || context.text.empty())
				continue;
			(context.place == ContextPlace::Header ? headers : footers) += context.text + "\n\n";
		}
		return (headers + body + (footers.empty() ? std::string() : "\n\n" + footers));
	}
}
