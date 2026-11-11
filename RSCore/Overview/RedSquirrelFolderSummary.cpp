#include "RedSquirrelFolderSummary.h"

#include <algorithm>
#include <map>
#include <optional>
#include <system_error>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		constexpr int kTopFiles = 12;
		constexpr int kMainClasses = 10;

		// "" for the root, else the folder without a trailing '/'.
		std::string Plain(std::string relPath)
		{
			std::replace(relPath.begin(), relPath.end(), '\\', '/');
			while (!relPath.empty() && relPath.back() == '/')
				relPath.pop_back();
			return (relPath == "." ? std::string() : relPath);
		}

		// The SQL that keeps the files under ?2 ("" for all), by their exact path, not LIKE (case and '_' would match more).
		const char* const kUnder = "(?2 = '' OR substr(f.rel_path, 1, length(?2) + 1) = ?2 || '/')";
	}

	bool IsRepositoryFolder(const std::filesystem::path& root, const std::string& relPath)
	{
		if (root.empty())
			return false;
		const std::string plain = Plain(relPath);
		const std::optional<std::filesystem::path> folder = plain.empty() ? std::optional<std::filesystem::path>(root) : InsideRoot(root, plain);
		std::error_code error;
		return (folder && std::filesystem::is_directory(*folder, error));
	}

	FolderSummary ReadFolderSummary(Database& database, const std::string& repositoryId, const std::filesystem::path& root, const std::string& relPath)
	{
		FolderSummary summary;
		const std::string folder = Plain(relPath);
		summary.relPath = folder;
		const std::string prefix = folder.empty() ? std::string() : folder + "/";
		Connection& connection = database.ForThisThread();

		// Every indexed file under it: the counts, the busiest files and the files of each sub-folder.
		std::map<std::string, int> filesBelow;   // sub-folder name -> indexed files under it
		std::vector<FolderFile> files;
		Statement rows = connection.Prepare(std::string("SELECT f.rel_path, COUNT(s.id), SUM(CASE WHEN s.kind IN ('class', 'struct') THEN 1 ELSE 0 END), "
			"SUM(CASE WHEN s.kind IN ('function', 'method') THEN 1 ELSE 0 END) FROM files f LEFT JOIN symbols s ON s.file_id = f.id "
			"WHERE f.repo_id = ?1 AND ") + kUnder + " GROUP BY f.id");
		rows.Bind(1, repositoryId).Bind(2, folder);
		while (rows.Step())
		{
			const std::string path = rows.Text(0);
			const int symbols = static_cast<int>(rows.Int(1));
			const int classes = static_cast<int>(rows.Int(2));
			summary.files += 1;
			summary.symbols += symbols;
			summary.classes += classes;
			summary.functions += static_cast<int>(rows.Int(3));
			const std::string rest = path.substr(prefix.size());
			const std::size_t slash = rest.find('/');
			if (slash == std::string::npos)
				summary.filesHere += 1;
			else
				filesBelow[rest.substr(0, slash)] += 1;
			files.push_back({ path, symbols, classes });
		}
		std::sort(files.begin(), files.end(), [](const FolderFile& left, const FolderFile& right)
			{ return (left.symbols != right.symbols ? left.symbols > right.symbols : left.relPath < right.relPath); });
		if (files.size() > static_cast<std::size_t>(kTopFiles))
			files.resize(static_cast<std::size_t>(kTopFiles));
		summary.topFiles = std::move(files);

		// The classes with the most members (declared in the class or defined elsewhere as Class::name).
		Statement classes = connection.Prepare(std::string("SELECT s.qualified_name, f.rel_path, s.start_line, "
			"(SELECT COUNT(DISTINCT m.qualified_name) FROM symbols m WHERE m.repo_id = s.repo_id "
			"AND m.qualified_name > s.qualified_name || '::' AND m.qualified_name < s.qualified_name || ':;') AS members "
			"FROM symbols s JOIN files f ON f.id = s.file_id WHERE f.repo_id = ?1 AND ") + kUnder
			+ " AND s.kind IN ('class', 'struct') AND s.is_definition = 1 GROUP BY s.qualified_name "
			"ORDER BY members DESC, s.end_line - s.start_line DESC, s.qualified_name LIMIT ?3");
		classes.Bind(1, repositoryId).Bind(2, folder).Bind(3, kMainClasses);
		while (classes.Step())
			summary.mainClasses.push_back({ classes.Text(0), classes.Text(1), static_cast<int>(classes.Int(2)), static_cast<int>(classes.Int(3)) });

		// The disk: the sub-folders (with or without code) and the files right in it.
		if (const std::optional<std::filesystem::path> path = folder.empty() ? std::optional<std::filesystem::path>(root) : InsideRoot(root, folder))
		{
			std::error_code error;
			for (std::filesystem::directory_iterator entry(*path, error), end; !error && entry != end; entry.increment(error))
			{
				std::error_code kind;
				const std::string name = ToUtf8(entry->path().filename());
				if (entry->is_directory(kind))
				{
					const auto below = filesBelow.find(name);
					summary.subFolders.push_back({ prefix + name, below == filesBelow.end() ? 0 : below->second, !name.empty() && name[0] == '.' });
				}
				else if (entry->is_regular_file(kind))
					summary.filesOnDisk += 1;
			}
		}
		std::sort(summary.subFolders.begin(), summary.subFolders.end(), [](const SubFolder& left, const SubFolder& right)
			{ return (left.hidden != right.hidden ? right.hidden : left.relPath < right.relPath); });
		return summary;
	}

	Json FolderSummaryToJson(const FolderSummary& summary)
	{
		Json files = Json::array();
		for (const FolderFile& file : summary.topFiles)
			files.push_back({ { "path", file.relPath }, { "symbols", file.symbols }, { "classes", file.classes } });
		Json classes = Json::array();
		for (const FolderClass& type : summary.mainClasses)
			classes.push_back({ { "name", type.name }, { "path", type.relPath }, { "line", type.line }, { "members", type.members } });
		Json folders = Json::array();
		for (const SubFolder& sub : summary.subFolders)
			folders.push_back({ { "path", sub.relPath }, { "files", sub.files }, { "hidden", sub.hidden } });
		return { { "path", summary.relPath }, { "files", summary.files }, { "files_here", summary.filesHere }, { "files_on_disk", summary.filesOnDisk },
			{ "symbols", summary.symbols }, { "classes", summary.classes }, { "functions", summary.functions }, { "top_files", files },
			{ "main_classes", classes }, { "sub_folders", folders } };
	}

	FolderSummary FolderSummaryFromJson(const Json& json)
	{
		FolderSummary summary;
		if (!json.is_object())
			return summary;
		summary.relPath = json.value("path", "");
		summary.files = json.value("files", 0);
		summary.filesHere = json.value("files_here", 0);
		summary.filesOnDisk = json.value("files_on_disk", 0);
		summary.symbols = json.value("symbols", 0);
		summary.classes = json.value("classes", 0);
		summary.functions = json.value("functions", 0);
		for (const Json& file : json.value("top_files", Json::array()))
			summary.topFiles.push_back({ file.value("path", ""), file.value("symbols", 0), file.value("classes", 0) });
		for (const Json& type : json.value("main_classes", Json::array()))
			summary.mainClasses.push_back({ type.value("name", ""), type.value("path", ""), type.value("line", 0), type.value("members", 0) });
		for (const Json& sub : json.value("sub_folders", Json::array()))
			summary.subFolders.push_back({ sub.value("path", ""), sub.value("files", 0), sub.value("hidden", false) });
		return summary;
	}
}
