#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelFlowGraph.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// The flow presets: ready-made flows for testers to try, one flow XML file each, filed by section in sub-folders of a
	// presets folder with an index.json listing them (schema "flow-presets"). Shipped presets come with RedSquirrel; a team
	// adds or replaces presets (same id) in <repo>/.redsquirrel/flows/presets. Each preset can carry a tester's feedback
	// (a rating of 1 to 5 and a note), kept in UserData/flow-feedback.json (schema "flow-feedback"), written atomically.
	struct PresetEntry
	{
		std::string id;                  // "pr-review-strict-small", the file's stem
		std::string name;                // what the library shows
		std::string section;             // "PR", "Ask and Atlas", "Tests", "Code analysis", "Process"
		std::string purpose;             // one line
		std::vector<std::string> tags;
		std::string stage;               // "beta"
		std::string dsl;                 // the flow as one line
		bool needsModel = false;         // a step asks a model; offline it runs as a dry run up to there
		std::filesystem::path file;
		bool team = false;               // from the repository, not shipped
		std::string unavailable;         // why it cannot be opened or run in this build (a node it uses is not built in); empty: available
	};

	struct PresetFeedback
	{
		int rating = 0;                  // 1 to 5; 0 when only a note was left
		std::string note;
		std::string updated;             // UTC, ISO 8601
	};

	// Where presets are looked for, in this order (a later folder's preset replaces an earlier one of the same id):
	// REDSQUIRREL_PRESETS (a folder), <the program's folder>/presets, the source tree's RSCore/Flow/Presets (builds run
	// from the build folder): the first with an index.json; then <repo>/.redsquirrel/flows/presets when it exists.
	std::vector<std::filesystem::path> PresetFolders(const std::filesystem::path& repoRoot);
	std::filesystem::path TeamPresetFolder(const std::filesystem::path& repoRoot);
	std::filesystem::path SourcePresetFolder();   // the source tree's presets, empty when the build does not know it
	// The index.json of a presets folder, made from its flow files: what `rs flows index` writes.
	nlohmann::json PresetIndexJson(const FlowRegistry& registry, const std::filesystem::path& folder);
	// Why a flow file cannot run in this build, empty when every node it uses exists: "TestBench is not in this build" for the
	// TestBench nodes, else the first node type that is unknown. Reads only the file's node types.
	std::string UnavailableReasonOfFile(const FlowRegistry& registry, const std::filesystem::path& file);
	// The reason the first preset file in a folder is unavailable, empty when all are: an index made here would be wrong.
	std::string PresetIndexBlocker(const FlowRegistry& registry, const std::filesystem::path& folder);
	std::filesystem::path FeedbackFile(const std::filesystem::path& userDataFolder);   // <UserData>/flow-feedback.json

	class FlowPresetLibrary
	{
	public:
		FlowPresetLibrary(const FlowRegistry& registry, std::vector<std::filesystem::path> folders, std::filesystem::path feedbackFile);

		void Reload();   // reads the folders again (index.json when there is one, else the flow files)
		std::vector<PresetEntry> List() const;
		std::vector<std::string> Sections() const;      // in the order the presets come
		std::vector<std::string> Tags() const;          // sorted
		std::vector<PresetEntry> InSection(const std::string& section) const;
		std::vector<PresetEntry> WithTag(const std::string& tag) const;
		std::optional<PresetEntry> Find(const std::string& id) const;
		// A fresh copy to run or open in the editor; empty for an unknown id, and for an unavailable preset (the reason is
		// then the only warning).
		std::unique_ptr<FlowGraph> Load(const std::string& id, std::vector<std::string>* warnings = nullptr) const;

		std::optional<PresetFeedback> Feedback(const std::string& id) const;
		// Saves a rating (1 to 5, 0 keeps none) and a note for a preset; false with the reason when it could not be written.
		bool SetFeedback(const std::string& id, int rating, const std::string& note, std::string& error);
		// Every preset's feedback as the file holds it, for an export to the team.
		nlohmann::json FeedbackJson() const;

	private:
		const FlowRegistry& registry;
		std::vector<std::filesystem::path> folders;
		std::filesystem::path feedbackFile;
		mutable std::mutex mutex;
		std::vector<PresetEntry> entries;
	};
}
