#include "RedSquirrelCliFlows.h"

#include <algorithm>
#include <cctype>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"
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
			for (const std::filesystem::path& file : files)
			{
				// A PR flow folder of the older single-purpose files is not a flow graph; leave those to the PR place.
				const LintReport report = LintFlowFile(Registry(), file);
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
				const std::string line = FlowToDsl(*loaded.flow, error);
				if (line.empty())
				{
					err << "No one-line form: " << error << "\n";
					return 1;
				}
				out << line << "\n";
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
		err << "rs flows catalog | dsl <file.xml|\"a>b\"> | import <file> [to=mine|team|<folder>] | lint [file|folder|team ...]\n";
		return 2;
	}
}
