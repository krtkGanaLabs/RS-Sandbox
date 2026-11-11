#include "RedSquirrelCliFlows.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowLibrary.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelUserData.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		const FlowRegistry& Registry()
		{
			static const FlowRegistry registry = []
			{
				FlowRegistry made;
				RegisterAgentNodes(made);
				return made;
			}();
			return registry;
		}

		std::string FileStem(const std::string& id)
		{
			std::string stem;
			for (const char letter : id)
				stem += std::isalnum(static_cast<unsigned char>(letter)) || letter == '-' || letter == '_' || letter == '.' ? letter : '-';
			return stem;
		}

		// "Code analysis" -> "code-analysis": a section's folder.
		std::string Slug(const std::string& section)
		{
			std::string slug;
			for (const char letter : section)
			{
				if (std::isalnum(static_cast<unsigned char>(letter)))
					slug.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(letter))));
				else if (!slug.empty() && slug.back() != '-')
					slug.push_back('-');
			}
			while (!slug.empty() && slug.back() == '-')
				slug.pop_back();
			return slug;
		}

		// Every .xml under the folders (one level of sub-folders: a preset section each).
		std::vector<std::filesystem::path> FlowFiles(const std::vector<std::filesystem::path>& places)
		{
			std::vector<std::filesystem::path> files;
			for (const std::filesystem::path& place : places)
			{
				std::error_code error;
				if (std::filesystem::is_regular_file(place, error))
				{
					files.push_back(place);
					continue;
				}
				if (!std::filesystem::is_directory(place, error))
					continue;
				for (auto entry = std::filesystem::recursive_directory_iterator(place, error); entry != std::filesystem::recursive_directory_iterator(); entry.increment(error))
				{
					if (entry.depth() > 1)
						entry.disable_recursion_pending();
					if (entry->is_regular_file(error) && entry->path().extension() == ".xml")
						files.push_back(entry->path());
				}
			}
			std::sort(files.begin(), files.end());
			return files;
		}

		int Lint(const std::vector<std::string>& paths, const FlowsCliPlaces& places, bool json, std::ostream& out, std::ostream& err)
		{
			std::vector<std::filesystem::path> where;
			for (const std::string& path : paths)
				where.push_back(FromUtf8(path));
			for (std::filesystem::path& path : where)
				if (path == "team")
					path = places.teamFolder;   // "rs flows lint team": the repository's own flows
			if (where.empty())
				where = places.presetFolders;
			const std::vector<std::filesystem::path> files = FlowFiles(where);
			if (files.empty())
			{
				err << "No flow files to lint\n";
				return 2;
			}
			int failed = 0;
			Json reports = Json::array();
			// Sub-flows by name: the presets, then the built-in, team and personal flows.
			const FlowPresetLibrary presets(Registry(), places.presetFolders, {});
			const FlowLibrary flows(Registry(), places.teamFolder, places.personalFolder);
			LintOptions options;
			options.loadFlow = [&](const std::string& name) -> std::unique_ptr<FlowGraph>
			{
				for (const PresetEntry& entry : presets.List())
					if (entry.name == name)
						return presets.Load(entry.id);
				return flows.Load(name);
			};
			for (const std::filesystem::path& file : files)
			{
				// A PR flow folder of the older single-purpose files is not a flow graph; leave those to the PR place.
				const LintReport report = LintFlowFile(Registry(), file, options);
				if (!report.Clean())
					++failed;
				if (json)
					reports.push_back({ { "flow", report.flow }, { "file", ToUtf8(file) }, { "errors", report.errors }, { "warnings", report.warnings },
						{ "needsModel", report.needsModel }, { "offline", report.offline }, { "dryRun", report.dryRunMessage } });
				else if (!report.Clean() || !report.warnings.empty())
					out << report.Text();
			}
			if (json)
				out << Json({ { "files", files.size() }, { "failed", failed }, { "reports", reports } }).dump(1) << "\n";
			else
				out << files.size() << " flows linted, " << failed << (failed == 1 ? " with errors" : " with errors") << "\n";
			return (failed == 0 ? 0 : 1);
		}

		int Import(const std::vector<std::string>& values, const FlowsCliPlaces& places, std::ostream& out, std::ostream& err)
		{
			if (values.empty())
			{
				err << "rs flows import <file.json|file.xml|file.txt> [to=mine|team|<folder>]\n";
				return 2;
			}
			std::filesystem::path target = places.personalFolder;
			for (const std::string& value : values)
				if (value.rfind("to=", 0) == 0)
				{
					const std::string to = value.substr(3);
					target = to == "team" ? places.teamFolder : to == "mine" ? places.personalFolder : FromUtf8(to);
				}
			std::string error;
			std::vector<ImportedFlow> flows = ImportFlowFile(Registry(), FromUtf8(values.front()), error);
			if (!error.empty())
				err << error << "\n";
			int saved = 0;
			for (ImportedFlow& imported : flows)
			{
				if (!imported.flow)
				{
					for (const std::string& problem : imported.problems)
						err << imported.id << ": " << problem << "\n";
					continue;
				}
				std::filesystem::path file = target;
				if (!imported.flow->section.empty() && target != places.personalFolder && target != places.teamFolder)
					file /= Slug(imported.flow->section);
				file /= FileStem(imported.id.empty() ? imported.flow->name : imported.id) + ".xml";
				if (!SaveFlow(*imported.flow, file))
				{
					err << "Could not write " << ToUtf8(file) << "\n";
					continue;
				}
				++saved;
				out << ToUtf8(file) << "\n";
				for (const std::string& problem : imported.problems)
					out << "  problem: " << problem << "\n";
			}
			return (saved == 0 ? 1 : 0);
		}

		int Dsl(const std::vector<std::string>& values, std::ostream& out, std::ostream& err)
		{
			if (values.empty())
			{
				err << "rs flows dsl <file.xml | \"a>b|c\">\n";
				return 2;
			}
			const std::filesystem::path file = FromUtf8(values.front());
			std::error_code code;
			if (std::filesystem::is_regular_file(file, code))
			{
				const LoadedFlow loaded = LoadFlow(Registry(), file);
				if (!loaded.flow)
				{
					err << (loaded.warnings.empty() ? "Not a flow file" : loaded.warnings.front()) << "\n";
					return 1;
				}
				std::string error;
				std::vector<std::string> warnings;
				const std::string line = FlowToDsl(*loaded.flow, error, DefaultFlowCatalog(), &warnings);
				if (line.empty())
				{
					err << "No one-line form: " << error << "\n";
					return 1;
				}
				out << line << "\n";
				for (const std::string& warning : warnings)
					out << "  warning: " << warning << "\n";
				return 0;
			}
			const DslImport imported = FlowFromDsl(Registry(), values.front());
			if (!imported.flow)
			{
				err << imported.problems.front() << "\n";
				return 1;
			}
			std::string error;
			out << FlowToDsl(*imported.flow, error) << "\n";
			for (const std::string& problem : imported.problems)
				out << "  problem: " << problem << "\n";
			return (imported.problems.empty() ? 0 : 1);
		}

		int List(const FlowsCliPlaces& places, bool json, std::ostream& out)
		{
			const FlowPresetLibrary library(Registry(), places.presetFolders, FeedbackFile(places.userData));
			if (json)
			{
				Json presets = Json::array();
				for (const PresetEntry& entry : library.List())
					presets.push_back({ { "id", entry.id }, { "name", entry.name }, { "section", entry.section }, { "purpose", entry.purpose },
						{ "tags", entry.tags }, { "stage", entry.stage }, { "needsModel", entry.needsModel }, { "dsl", entry.dsl }, { "team", entry.team } });
				out << presets.dump(1) << "\n";
				return 0;
			}
			for (const std::string& section : library.Sections())
			{
				out << "\n" << section << ":\n";
				for (const PresetEntry& entry : library.InSection(section))
				{
					const std::optional<PresetFeedback> feedback = library.Feedback(entry.id);
					out << "  " << entry.id << std::string(entry.id.size() < 30 ? 30 - entry.id.size() : 1, ' ') << entry.purpose
						<< (entry.needsModel ? " [model]" : " [offline]") << (feedback && feedback->rating > 0 ? " (" + std::to_string(feedback->rating) + "/5)" : "") << "\n";
				}
			}
			out << "\n" << library.List().size() << " presets\n";
			return 0;
		}

		int Index(const std::vector<std::string>& values, std::ostream& out, std::ostream& err)
		{
			if (values.empty())
			{
				err << "rs flows index <presets folder>\n";
				return 2;
			}
			const std::filesystem::path folder = FromUtf8(values.front());
			const Json index = PresetIndexJson(Registry(), folder);
			std::string error;
			if (!WriteFileAtomic(folder / "index.json", index.dump(1) + "\n", error, false))
			{
				err << error << "\n";
				return 1;
			}
			out << index["presets"].size() << " presets in " << ToUtf8(folder / "index.json") << "\n";
			return 0;
		}

		int Feedback(const std::vector<std::string>& values, const FlowsCliPlaces& places, std::ostream& out, std::ostream& err)
		{
			FlowPresetLibrary library(Registry(), places.presetFolders, FeedbackFile(places.userData));
			if (values.empty())
			{
				out << library.FeedbackJson().dump(1) << "\n";
				return 0;
			}
			int rating = 0;
			std::string note;
			for (std::size_t index = 1; index < values.size(); ++index)
			{
				if (values[index].rfind("rating=", 0) == 0)
					rating = std::atoi(values[index].c_str() + 7);
				else if (values[index].rfind("note=", 0) == 0)
					note = values[index].substr(5);
			}
			std::string error;
			if (!library.SetFeedback(values.front(), rating, note, error))
			{
				err << error << "\n";
				return 1;
			}
			out << "Saved for " << values.front() << "\n";
			return 0;
		}
	}

	int RunFlowsCli(const std::vector<std::string>& values, const FlowsCliPlaces& places, bool json, std::ostream& out, std::ostream& err)
	{
		const std::string action = values.empty() ? std::string() : values.front();
		const std::vector<std::string> rest(values.begin() + (values.empty() ? 0 : 1), values.end());
		if (action == "catalog")
		{
			out << DefaultFlowCatalog().Table();
			return 0;
		}
		if (action == "lint")
			return Lint(rest, places, json, out, err);
		if (action == "import")
			return Import(rest, places, out, err);
		if (action == "dsl")
			return Dsl(rest, out, err);
		if (action == "list")
			return List(places, json, out);
		if (action == "index")
			return Index(rest, out, err);
		if (action == "feedback")
			return Feedback(rest, places, out, err);
		err << "rs flows list | catalog | dsl <file.xml|\"a>b\"> | import <file> [to=mine|team|<folder>] | lint [file|folder|team ...]\n"
			"  | index <presets folder> | feedback [<preset id> rating=1..5 note=\"...\"]\n";
		return 2;
	}
}
