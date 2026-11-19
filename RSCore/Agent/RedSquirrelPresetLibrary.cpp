#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelActionLog.h"
#include "RedSquirrelBenchNodes.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowLibrary.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProvider.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		// Fields of files people edit, read without throwing: a wrong type reads as missing.
		std::string StringOf(const Json& item, const char* key, const std::string& fallback = std::string())
		{
			return (item.is_object() && item.contains(key) && item[key].is_string() ? item[key].get<std::string>() : fallback);
		}

		bool BoolOf(const Json& item, const char* key)
		{
			return (item.is_object() && item.contains(key) && item[key].is_boolean() && item[key].get<bool>());
		}

		int IntOf(const Json& item, const char* key)
		{
			return (item.is_object() && item.contains(key) && item[key].is_number_integer() ? static_cast<int>(item[key].get<long long>()) : 0);
		}

		// A preset file named by an index stays inside the index's folder: no absolute path, no "..".
		bool InsideFolder(const std::string& relative)
		{
			const std::filesystem::path path = FromUtf8(relative);
			if (relative.empty() || path.is_absolute() || path.has_root_name() || path.has_root_directory())
				return false;
			for (const std::filesystem::path& part : path)
				if (part == "..")
					return false;
			return true;
		}

		const std::vector<std::string> kSectionOrder = { "PR", "Ask and Atlas", "Tests", "Code analysis", "Process" };

		std::size_t SectionRank(const std::string& section)
		{
			const auto found = std::find(kSectionOrder.begin(), kSectionOrder.end(), section);
			return static_cast<std::size_t>(found - kSectionOrder.begin());
		}

		std::filesystem::path ProgramFolder()
		{
#ifdef _WIN32
			wchar_t path[MAX_PATH] = {};
			const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
			return (length > 0 ? std::filesystem::path(path).parent_path() : std::filesystem::path());
#else
			std::error_code error;
			const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
			return (error ? std::filesystem::path() : self.parent_path());
#endif
		}

		std::vector<std::filesystem::path> FlowFilesIn(const std::filesystem::path& folder)
		{
			std::vector<std::filesystem::path> files;
			std::error_code error;
			for (auto entry = std::filesystem::recursive_directory_iterator(folder, error); !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error))
			{
				if (entry.depth() > 1)
					entry.disable_recursion_pending();
				if (entry->is_regular_file(error) && entry->path().extension() == ".xml")
					files.push_back(entry->path());
			}
			std::sort(files.begin(), files.end());
			return files;
		}

		PresetEntry EntryOf(const FlowGraph& flow, const std::filesystem::path& file)
		{
			PresetEntry entry;
			entry.id = ToUtf8(file.stem());
			entry.name = flow.name.empty() ? entry.id : flow.name;
			entry.section = flow.section;
			entry.purpose = flow.description;
			entry.tags = flow.tags;
			entry.stage = flow.stage;
			std::string error;
			entry.dsl = FlowToDsl(flow, error);
			entry.needsModel = FlowNeedsModel(flow);
			entry.file = file;
			return entry;
		}

		std::vector<PresetEntry> ReadFolder(const FlowRegistry& registry, const std::filesystem::path& folder, bool team)
		{
			std::vector<PresetEntry> entries;
			const std::optional<Json> index = ReadJsonWithBackup(folder / "index.json");
			if (index && index->is_object() && index->contains("presets") && (*index)["presets"].is_array())
			{
				for (const Json& item : (*index)["presets"])
				{
					PresetEntry entry;
					entry.id = StringOf(item, "id");
					entry.name = StringOf(item, "name", entry.id);
					entry.section = StringOf(item, "section");
					entry.purpose = StringOf(item, "purpose");
					if (item.is_object() && item.contains("tags") && item["tags"].is_array())
						for (const Json& tag : item["tags"])
							if (tag.is_string())
								entry.tags.push_back(tag.get<std::string>());
					entry.stage = StringOf(item, "stage");
					entry.dsl = StringOf(item, "dsl");
					entry.needsModel = BoolOf(item, "needsModel");
					const std::string relative = StringOf(item, "file");
					if (!InsideFolder(relative))
						continue;
					entry.file = folder / FromUtf8(relative);
					entry.team = team;
					std::error_code error;
					if (!entry.id.empty() && std::filesystem::is_regular_file(entry.file, error))
						entries.push_back(std::move(entry));
				}
				return entries;
			}
			for (const std::filesystem::path& file : FlowFilesIn(folder))
			{
				const LoadedFlow loaded = LoadFlow(registry, file);
				if (!loaded.flow)
					continue;
				PresetEntry entry = EntryOf(*loaded.flow, file);
				entry.team = team;
				entries.push_back(std::move(entry));
			}
			return entries;
		}

		Json ReadFeedback(const std::filesystem::path& file)
		{
			std::optional<Json> document = ReadJsonWithBackup(file);
			if (!document || !document->is_object())
				document = Json::object();
			if (!document->contains("presets") || !(*document)["presets"].is_object())
				(*document)["presets"] = Json::object();
			return *document;
		}
	}

	std::string UnavailableReasonOfFile(const FlowRegistry& registry, const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		const std::string xml = text.str();
		static const std::string open = "<nodeType>";
		static const std::string close = "</nodeType>";
		std::string unknown;
		std::set<std::string> seen;
		for (std::size_t at = xml.find(open); at != std::string::npos; at = xml.find(open, at))
		{
			const std::size_t start = at + open.size();
			const std::size_t end = xml.find(close, start);
			if (end == std::string::npos)
				break;
			const std::string type = xml.substr(start, end - start);
			at = end;
			if (!seen.insert(type).second || registry.Create(type))
				continue;
			if (IsTestBenchNodeType(type))
				return kTestBenchNotInBuild;
			if (unknown.empty())
				unknown = type;
		}
		return (unknown.empty() ? std::string() : "Needs the node " + unknown + ", which is not in this build");
	}

	std::string PresetIndexBlocker(const FlowRegistry& registry, const std::filesystem::path& folder)
	{
		for (const std::filesystem::path& file : FlowFilesIn(folder))
			if (const std::string reason = UnavailableReasonOfFile(registry, file); !reason.empty())
				return (ToUtf8(file.stem()) + ": " + reason);
		return {};
	}

	std::filesystem::path TeamPresetFolder(const std::filesystem::path& repoRoot)
	{
		return (repoRoot / ".redsquirrel" / "flows" / "presets");
	}

	std::filesystem::path SourcePresetFolder()
	{
#ifdef REDSQUIRREL_SOURCE_PRESETS
		return FromUtf8(REDSQUIRREL_SOURCE_PRESETS);
#else
		return {};
#endif
	}

	std::filesystem::path FeedbackFile(const std::filesystem::path& userDataFolder)
	{
		return (userDataFolder / "flow-feedback.json");
	}

	std::vector<std::filesystem::path> PresetFolders(const std::filesystem::path& repoRoot)
	{
		std::vector<std::filesystem::path> candidates;
		if (const std::string chosen = ReadEnvironment("REDSQUIRREL_PRESETS"); !chosen.empty())
			candidates.push_back(FromUtf8(chosen));
		else
		{
			if (const std::filesystem::path program = ProgramFolder(); !program.empty())
				candidates.push_back(program / "presets");
			if (const std::filesystem::path source = SourcePresetFolder(); !source.empty())
				candidates.push_back(source);
		}
		std::vector<std::filesystem::path> folders;
		std::error_code error;
		for (const std::filesystem::path& candidate : candidates)
			if (std::filesystem::is_regular_file(candidate / "index.json", error))   // an empty copy does not count
			{
				folders.push_back(candidate);
				break;   // one shipped set: the first found
			}
		if (!repoRoot.empty() && std::filesystem::is_directory(TeamPresetFolder(repoRoot), error))
			folders.push_back(TeamPresetFolder(repoRoot));
		return folders;
	}

	Json PresetIndexJson(const FlowRegistry& registry, const std::filesystem::path& folder)
	{
		std::vector<PresetEntry> entries;
		for (const std::filesystem::path& file : FlowFilesIn(folder))
		{
			const LoadedFlow loaded = LoadFlow(registry, file);
			if (loaded.flow)
				entries.push_back(EntryOf(*loaded.flow, file));
		}
		std::stable_sort(entries.begin(), entries.end(), [](const PresetEntry& left, const PresetEntry& right)
			{
				const std::size_t leftRank = SectionRank(left.section);
				const std::size_t rightRank = SectionRank(right.section);
				return (leftRank != rightRank ? leftRank < rightRank : left.section != right.section ? left.section < right.section : left.id < right.id);
			});
		Json presets = Json::array();
		for (const PresetEntry& entry : entries)
		{
			std::string relative = ToUtf8(std::filesystem::relative(entry.file, folder));
			std::replace(relative.begin(), relative.end(), '\\', '/');
			presets.push_back({ { "id", entry.id }, { "name", entry.name }, { "section", entry.section }, { "purpose", entry.purpose },
				{ "tags", entry.tags }, { "stage", entry.stage }, { "file", relative }, { "dsl", entry.dsl }, { "needsModel", entry.needsModel } });
		}
		return { { "$schema", SchemaId("flow-presets") }, { "version", 1 }, { "presets", presets } };
	}

	FlowPresetLibrary::FlowPresetLibrary(const FlowRegistry& registry, std::vector<std::filesystem::path> folders, std::filesystem::path feedbackFile)
		: registry(registry), folders(std::move(folders)), feedbackFile(std::move(feedbackFile))
	{
		Reload();
	}

	void FlowPresetLibrary::Reload()
	{
		std::vector<PresetEntry> merged;
		for (std::size_t index = 0; index < folders.size(); ++index)
		{
			// A team folder is <repo>/.redsquirrel/flows/presets (as PresetFolders gives it); a shipped one is anything else.
			const std::filesystem::path folder = folders[index].lexically_normal();
			const std::filesystem::path name = folder.filename().empty() ? folder.parent_path() : folder;
			const bool team = name.filename() == "presets" && name.parent_path().filename() == "flows" && name.parent_path().parent_path().filename() == ".redsquirrel";
			for (PresetEntry& entry : ReadFolder(registry, folders[index], team))
			{
				if (entry.stage != "future")   // a future preset is a placeholder with its own wording
					entry.unavailable = UnavailableReasonOfFile(registry, entry.file);
				const auto same = std::find_if(merged.begin(), merged.end(), [&](const PresetEntry& known) { return known.id == entry.id; });
				if (same != merged.end())
					*same = std::move(entry);
				else
					merged.push_back(std::move(entry));
			}
		}
		std::lock_guard<std::mutex> lock(mutex);
		entries = std::move(merged);
	}

	std::vector<PresetEntry> FlowPresetLibrary::List() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return entries;
	}

	std::vector<std::string> FlowPresetLibrary::Sections() const
	{
		std::vector<std::string> sections;
		for (const PresetEntry& entry : List())
			if (std::find(sections.begin(), sections.end(), entry.section) == sections.end())
				sections.push_back(entry.section);
		std::stable_sort(sections.begin(), sections.end(), [](const std::string& left, const std::string& right) { return SectionRank(left) < SectionRank(right); });
		return sections;
	}

	std::vector<std::string> FlowPresetLibrary::Tags() const
	{
		std::set<std::string> tags;
		for (const PresetEntry& entry : List())
			tags.insert(entry.tags.begin(), entry.tags.end());
		return { tags.begin(), tags.end() };
	}

	std::vector<PresetEntry> FlowPresetLibrary::InSection(const std::string& section) const
	{
		std::vector<PresetEntry> found;
		for (const PresetEntry& entry : List())
			if (entry.section == section)
				found.push_back(entry);
		return found;
	}

	std::vector<PresetEntry> FlowPresetLibrary::WithTag(const std::string& tag) const
	{
		std::vector<PresetEntry> found;
		for (const PresetEntry& entry : List())
			if (std::find(entry.tags.begin(), entry.tags.end(), tag) != entry.tags.end())
				found.push_back(entry);
		return found;
	}

	std::optional<PresetEntry> FlowPresetLibrary::Find(const std::string& id) const
	{
		for (const PresetEntry& entry : List())
			if (entry.id == id)
				return entry;
		return std::nullopt;
	}

	std::unique_ptr<FlowGraph> FlowPresetLibrary::Load(const std::string& id, std::vector<std::string>* warnings) const
	{
		const std::optional<PresetEntry> entry = Find(id);
		if (!entry)
			return nullptr;
		if (!entry->unavailable.empty())
		{
			if (warnings != nullptr)
				*warnings = { entry->unavailable };
			return nullptr;
		}
		LoadedFlow loaded = LoadFlow(registry, entry->file);
		if (warnings != nullptr)
			*warnings = std::move(loaded.warnings);
		return std::move(loaded.flow);
	}

	std::optional<PresetFeedback> FlowPresetLibrary::Feedback(const std::string& id) const
	{
		std::lock_guard<std::mutex> lock(mutex);
		const Json document = ReadFeedback(feedbackFile);
		const Json& presets = document["presets"];
		if (!presets.contains(id) || !presets[id].is_object())
			return std::nullopt;
		const Json& item = presets[id];
		return PresetFeedback{ std::clamp(IntOf(item, "rating"), 0, 5), StringOf(item, "note"), StringOf(item, "updated") };
	}

	bool FlowPresetLibrary::SetFeedback(const std::string& id, int rating, const std::string& note, std::string& error)
	{
		if (!Find(id))
		{
			error = "No preset called " + id;
			return false;
		}
		if (rating < 0 || rating > 5)
		{
			error = "A rating is 1 to 5 (0 for none)";
			return false;
		}
		if (note.size() > 4000)
		{
			error = "The note is longer than 4000 characters";
			return false;
		}
		std::lock_guard<std::mutex> lock(mutex);
		Json document = ReadFeedback(feedbackFile);
		document["$schema"] = SchemaId("flow-feedback");
		document["version"] = 1;
		document["presets"][id] = { { "rating", rating }, { "note", note }, { "updated", NowUtc() } };
		const ActionQuietScope housekeeping;   // a save of the app's own data: kept in the action log at detail level
		return WriteFileAtomic(feedbackFile, document.dump(1) + "\n", error, true);
	}

	Json FlowPresetLibrary::FeedbackJson() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return ReadFeedback(feedbackFile);
	}
}
