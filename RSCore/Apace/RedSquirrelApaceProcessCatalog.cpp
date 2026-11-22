#include "RedSquirrelApaceProcessCatalog.h"

#include <algorithm>
#include <cctype>
#include <fstream>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	namespace
	{
		// For matching only: lower case, without underscores and spaces.
		std::string Folded(std::string_view text)
		{
			std::string folded;
			for (const char letter : text)
				if (letter != '_' && letter != ' ')
					folded.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(letter))));
			return folded;
		}

		std::size_t EditDistance(const std::string& left, const std::string& right)
		{
			std::vector<std::size_t> row(right.size() + 1);
			for (std::size_t column = 0; column <= right.size(); ++column)
				row[column] = column;
			for (std::size_t line = 1; line <= left.size(); ++line)
			{
				std::size_t diagonal = row[0];
				row[0] = line;
				for (std::size_t column = 1; column <= right.size(); ++column)
				{
					const std::size_t above = row[column];
					row[column] = (std::min)({ row[column] + 1, row[column - 1] + 1, diagonal + (left[line - 1] == right[column - 1] ? 0u : 1u) });
					diagonal = above;
				}
			}
			return row[right.size()];
		}

		Json ReadDocument(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
				return Json::object();
			const Json document = Json::parse(stream, nullptr, false);
			return (document.is_object() ? document : Json::object());
		}
	}

	bool ApaceProcessCatalog::Has(std::string_view name) const
	{
		return (std::find(names.begin(), names.end(), name) != names.end());
	}

	std::string ApaceCatalogKey(const std::string& workspace, int port)
	{
		return (std::to_string(port) + "|" + workspace);
	}

	ApaceProcessCatalog ReadApaceCatalog(const std::filesystem::path& file, const std::string& key)
	{
		ApaceProcessCatalog catalog;
		if (file.empty())
			return catalog;
		const Json document = ReadDocument(file);
		const Json lists = document.value("lists", Json::object());
		if (!lists.is_object() || !lists.contains(key) || !lists[key].is_object())
			return catalog;
		const Json& kept = lists[key];
		if (kept.value("fetched", Json()).is_number())
			catalog.fetchedAt = kept["fetched"].get<double>();
		if (kept.value("simulator", Json()).is_boolean())
			catalog.simulator = kept["simulator"].get<bool>();
		if (kept.value("names", Json()).is_array())
			for (const Json& name : kept["names"])
				if (name.is_string() && !name.get<std::string>().empty())
					catalog.names.push_back(name.get<std::string>());
		catalog.fromCache = true;
		return catalog;
	}

	bool WriteApaceCatalog(const std::filesystem::path& file, const std::string& key, const ApaceProcessCatalog& catalog)
	{
		if (file.empty())
			return false;
		Json document = ReadDocument(file);
		document["version"] = 1;
		if (!document.contains("lists") || !document["lists"].is_object())
			document["lists"] = Json::object();
		document["lists"][key] = Json{ { "fetched", catalog.fetchedAt }, { "simulator", catalog.simulator }, { "names", catalog.names } };
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		// Written beside and renamed, so a reader never sees half a file.
		std::filesystem::path beside = file;
		beside += ".new";
		{
			std::ofstream stream(beside, std::ios::binary | std::ios::trunc);
			if (!stream)
				return false;
			stream << document.dump(1, '\t');
			if (!stream)
				return false;
		}
		std::filesystem::rename(beside, file, error);
		return !error;
	}

	std::vector<std::string> SuggestApaceProcesses(std::string_view typed, const std::vector<std::string>& names, std::size_t most)
	{
		const std::string wanted = Folded(typed);
		std::vector<std::string> starting;
		std::vector<std::string> holding;
		for (const std::string& name : names)
		{
			const std::size_t at = wanted.empty() ? 0 : Folded(name).find(wanted);
			if (at == std::string::npos)
				continue;
			(at == 0 ? starting : holding).push_back(name);
		}
		starting.insert(starting.end(), holding.begin(), holding.end());
		if (starting.size() > most)
			starting.resize(most);
		return starting;
	}

	std::vector<std::string> ClosestApaceProcesses(std::string_view wanted, const std::vector<std::string>& names, std::size_t most)
	{
		const std::string folded = Folded(wanted);
		if (folded.empty())
			return {};
		std::vector<std::pair<std::size_t, std::string>> scored;
		for (const std::string& name : names)
		{
			const std::string candidate = Folded(name);
			if (candidate.empty())
				continue;
			// A name that holds what was typed (or the other way round) is near whatever its length; else by edits.
			const bool inside = candidate.find(folded) != std::string::npos || folded.find(candidate) != std::string::npos;
			const std::size_t distance = inside ? 1 : EditDistance(folded, candidate);
			const std::size_t allowed = (std::max<std::size_t>)(2, folded.size() / 2);
			if (distance <= allowed)
				scored.emplace_back(distance, name);
		}
		std::stable_sort(scored.begin(), scored.end(), [](const auto& left, const auto& right) { return left.first < right.first; });
		std::vector<std::string> closest;
		for (const auto& entry : scored)
			if (closest.size() < most)
				closest.push_back(entry.second);
		return closest;
	}
}
