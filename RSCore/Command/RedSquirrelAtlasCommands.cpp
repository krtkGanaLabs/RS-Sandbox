#include "RedSquirrelAtlasCommands.h"

#include <chrono>
#include <set>
#include <sstream>

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelAtlasWriter.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	namespace
	{
		// The repository's files, the most used first: how often other files refer to what a file defines.
		std::vector<std::string> FilesByUse(Database& database, const std::string& repositoryId)
		{
			std::vector<std::string> files;
			Statement row = database.ForThisThread().Prepare("SELECT f.rel_path, COUNT(r.symbol_id) AS uses FROM files f "
				"LEFT JOIN symbols s ON s.file_id = f.id LEFT JOIN symbol_references r ON r.symbol_id = s.id AND r.file_id <> f.id "
				"WHERE f.repo_id = ?1 GROUP BY f.id ORDER BY uses DESC, f.rel_path");
			row.Bind(1, repositoryId);
			while (row.Step())
				files.push_back(row.Text(0));
			return files;
		}

		std::vector<AtlasSlot> RepositorySlots(const ViewSources& sources)
		{
			const AtlasPage overview = ReadAtlasPage(sources.database, sources.repositoryId, sources.root, "overview", "", sources.minConfidence);
			return AtlasRepositorySlots(overview, 1000);   // every part, not only the main ones on the overview
		}

		std::vector<AtlasSlot> FileSlots(const ViewSources& sources, const std::string& relPath)
		{
			return AtlasFileSlots(ReadAtlasPage(sources.database, sources.repositoryId, sources.root, "file", relPath, sources.minConfidence));
		}
	}

	std::filesystem::path SharedAtlasFile(const std::filesystem::path& root)
	{
		return (root / ".redsquirrel" / "atlas-written.json");
	}

	void AddAtlasCommands(CommandRegistry& registry, const ViewSources& sources)
	{
		registry.Add({ "atlas", "atlas_slots",
			"The places of the Atlas to write and the facts each may use: scope=repository gives the project, where to start, what to keep "
			"in mind and every part; scope=files gives files, the most used first (offset and limit page through them); scope=file one file. "
			"Answer them with atlas_write.",
			{ { "scope", ParameterKind::Choice, "What to write", false, "repository", { "repository", "files", "file" }, {}, {} },
			  { "path", ParameterKind::Text, "For scope=file: the file, repository-relative", false, "", {}, {}, {} },
			  { "offset", ParameterKind::Integer, "For scope=files: how many of the most used files to skip", false, 0, {}, 0.0, 100000.0 },
			  { "limit", ParameterKind::Integer, "For scope=files: how many files", false, 40, {}, 1.0, 400.0 } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::string scope = arguments["scope"].get<std::string>();
				std::vector<AtlasSlot> slots;
				std::size_t total = 0;
				if (scope == "repository")
				{
					slots = RepositorySlots(sources);
					total = slots.size();
				}
				else if (scope == "file")
				{
					slots = FileSlots(sources, arguments["path"].get<std::string>());
					total = slots.size();
					if (slots.empty())
						return CommandResult::Failed("No such file in the index: " + arguments["path"].get<std::string>());
				}
				else
				{
					const std::vector<std::string> files = FilesByUse(sources.database, sources.repositoryId);
					total = files.size();
					const std::size_t offset = arguments["offset"].get<std::size_t>();
					const std::size_t limit = arguments["limit"].get<std::size_t>();
					for (std::size_t index = offset; index < files.size() && index < offset + limit; ++index)
						for (AtlasSlot& slot : FileSlots(sources, files[index]))
							slots.push_back(std::move(slot));
				}
				CommandResult result;
				result.text = "# Atlas places to write (" + std::to_string(slots.size()) + (scope == "files" ? " of " + std::to_string(total) + " files" : "") + ")\n\n"
					"## How to write\n\n" + AtlasWriterInstructions() + "\n\n## The places\n\n" + AtlasWriterRequest(slots);
				Json ids = Json::array();
				for (const AtlasSlot& slot : slots)
					ids.push_back({ { "id", slot.id }, { "title", slot.title }, { "size", AtlasSlotSizeName(slot.size) }, { "words", AtlasSlotWords(slot.size) } });
				result.data = { { "slots", ids }, { "total", total } };
				return result;
			} });

		registry.Add({ "atlas", "atlas_write",
			"Store Atlas texts an agent wrote, each under its own [id] line as atlas_slots asks, into the repository's "
			".redsquirrel/atlas-written.json (shared with everyone who has the code). A text longer than its place is cut at a word.",
			{ { "texts", ParameterKind::Text, "The texts: [id] on its own line, then the text", true, {}, {}, {}, {} },
			  { "model", ParameterKind::Text, "Who wrote them, shown beside the text", false, "agent", {}, {}, {} } },
			CommandTier::Change, [sources](const Json& arguments)
			{
				const std::string texts = arguments["texts"].get<std::string>();
				// The slots the texts name: the repository's when any of its ids appears, and each named file's.
				// An [id] line is "[...]" alone on its line (line by line: MSVC has no std::regex::multiline).
				std::set<std::string> ids;
				std::istringstream lines(texts);
				for (std::string line; std::getline(lines, line);)
				{
					const std::size_t first = line.find_first_not_of(" \t\r");
					const std::size_t last = line.find_last_not_of(" \t\r");
					if (first == std::string::npos || line[first] != '[' || line[last] != ']' || last - first < 2)
						continue;
					const std::string id = line.substr(first + 1, last - first - 1);
					if (id.find(']') == std::string::npos)
						ids.insert(id);
				}
				if (ids.empty())
					return CommandResult::Failed("No [id] lines; write each text under its own [id] line, as atlas_slots names them");
				std::vector<AtlasSlot> slots;
				if (std::any_of(ids.begin(), ids.end(), [](const std::string& id) { return id.rfind("file:", 0) != 0; }))
					slots = RepositorySlots(sources);
				for (const std::string& id : ids)
					if (id.rfind("file:", 0) == 0)
						for (AtlasSlot& slot : FileSlots(sources, id.substr(5)))
							slots.push_back(std::move(slot));
				AtlasWrittenStore store;
				store.Load(SharedAtlasFile(sources.root));
				const std::int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
				const std::map<std::string, std::string> parsed = ParseAtlasWriting(texts, slots);
				int cut = 0;
				for (const auto& [id, text] : parsed)
					for (const AtlasSlot& slot : slots)
						if (slot.id == id)
						{
							if (text.size() > 3 && text.compare(text.size() - 3, 3, "...") == 0)
								++cut;
							store.Put(id, { slot.title, text, slot.size, arguments["model"].get<std::string>(), now, slot.fingerprint });
						}
				std::error_code error;
				std::filesystem::create_directories(SharedAtlasFile(sources.root).parent_path(), error);
				if (!parsed.empty() && !store.Save())
					return CommandResult::Failed("Could not write " + SharedAtlasFile(sources.root).string());
				std::vector<std::string> unknown;
				for (const std::string& id : ids)
					if (parsed.count(id) == 0)
						unknown.push_back(id);
				CommandResult result;
				result.text = "Stored " + std::to_string(parsed.size()) + " texts (" + std::to_string(store.Size()) + " in the repository's Atlas)"
					+ (cut > 0 ? "; " + std::to_string(cut) + " cut to their place's length" : "") + (unknown.empty() ? "." : "; not places of this Atlas: ");
				for (std::size_t index = 0; index < unknown.size() && index < 10; ++index)
					result.text += (index == 0 ? "" : ", ") + unknown[index];
				result.data = { { "stored", parsed.size() }, { "cut", cut }, { "unknown", unknown }, { "total", store.Size() } };
				return result;
			} });
	}
}
