#include "RedSquirrelLibrary.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "RedSquirrelChat.h"
#include "RedSquirrelDocumentSplitter.h"
#include "RedSquirrelDocumentStore.h"
#include "RedSquirrelDocx.h"
#include "RedSquirrelHash.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::uintmax_t largestFile = 20u * 1024u * 1024u;
		const char* const configKey = "doc_libraries";

		std::string Lower(std::string text)
		{
			for (char& letter : text)
				letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			return text;
		}

		bool ValidName(const std::string& name)
		{
			return (!name.empty() && name.size() <= 40 &&
			        std::all_of(name.begin(), name.end(), [](unsigned char letter) { return std::isalnum(letter) || letter == '-' || letter == '_'; }));
		}

		bool Readable(const std::filesystem::path& file)
		{
			const std::string extension = Lower(ToUtf8(file.extension()));
			const std::string name = ToUtf8(file.filename());
			return ((extension == ".md" || extension == ".markdown" || extension == ".txt" || extension == ".docx") && name.rfind("~$", 0) != 0);
		}

		std::string ReadBytes(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream bytes;
			bytes << stream.rdbuf();
			return bytes.str();
		}

		std::string Prefix(const std::string& name)
		{
			return ("@" + name + "/");
		}
	}

	std::vector<LibrarySource> ReadLibraries(AppConfigStore& config)
	{
		std::vector<LibrarySource> libraries;
		const Json list = Json::parse(config.Get(configKey).value_or("[]"), nullptr, false);
		if (!list.is_array())
			return libraries;
		for (const Json& entry : list)
			if (entry.is_object() && ValidName(entry.value("name", std::string())))
				libraries.push_back({ entry.value("name", std::string()), FromUtf8(entry.value("folder", std::string())) });
		return libraries;
	}

	std::string WriteLibraries(AppConfigStore& config, const std::vector<LibrarySource>& libraries)
	{
		Json list = Json::array();
		std::set<std::string> names;
		for (const LibrarySource& library : libraries)
		{
			if (!ValidName(library.name))
				return ("\"" + library.name + "\" is not a library name: letters, digits, - and _ only");
			if (!names.insert(Lower(library.name)).second)
				return ("Two libraries are called " + library.name);
			std::error_code error;
			if (!std::filesystem::is_directory(library.folder, error))
				return ("Not a folder: " + ToUtf8(library.folder));
			list.push_back({ { "name", library.name }, { "folder", ToUtf8(library.folder) } });
		}
		config.Set(configKey, list.dump());
		return {};
	}

	bool IsCloudOnly(const std::filesystem::path& file)
	{
#ifdef _WIN32
		const DWORD attributes = GetFileAttributesW(file.c_str());
		if (attributes == INVALID_FILE_ATTRIBUTES)
			return false;
		return ((attributes & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_OFFLINE)) != 0);
#else
		(void)file;
		return false;
#endif
	}

	std::string ReadLibraryText(const std::filesystem::path& file, std::string& error)
	{
		error.clear();
		std::error_code sizeError;
		const std::uintmax_t size = std::filesystem::file_size(file, sizeError);
		if (sizeError)
		{
			error = "cannot read " + ToUtf8(file.filename());
			return {};
		}
		if (size > largestFile)
		{
			error = ToUtf8(file.filename()) + " is larger than 20 MB";
			return {};
		}
		const std::string bytes = ReadBytes(file);
		if (Lower(ToUtf8(file.extension())) == ".docx")
			return DocxToMarkdown(bytes, error);
		return bytes;
	}

	LibraryScanResult ScanLibrary(Database& database, const std::string& repositoryId, const LibrarySource& library,
		const std::function<bool(const std::filesystem::path&)>& cloudOnly)
	{
		LibraryScanResult result;
		std::map<std::string, std::pair<std::string, std::string>> known;   // relPath -> sha256, fileId
		{
			Statement rows = database.ForThisThread().Prepare("SELECT rel_path, sha256, file_id FROM library_files WHERE repo_id = ? AND library = ?");
			rows.Bind(1, repositoryId).Bind(2, library.name);
			while (rows.Step())
				known[rows.Text(0)] = { rows.Text(1), rows.Text(2) };
		}

		std::vector<FileSections> changed;
		std::vector<std::tuple<std::string, std::string, std::string>> stored;   // relPath, sha256, fileId
		std::set<std::string> present;
		std::error_code walkError;
		std::filesystem::recursive_directory_iterator walk(library.folder, std::filesystem::directory_options::skip_permission_denied, walkError);
		for (; !walkError && walk != std::filesystem::recursive_directory_iterator(); walk.increment(walkError))
		{
			const std::filesystem::directory_entry& entry = *walk;
			const std::string leaf = ToUtf8(entry.path().filename());
			if (entry.is_directory() && !leaf.empty() && leaf.front() == '.')   // .rsatlas and other hidden folders
			{
				walk.disable_recursion_pending();
				continue;
			}
			if (!entry.is_regular_file() || !Readable(entry.path()))
				continue;
			std::string inside = ToUtf8(std::filesystem::relative(entry.path(), library.folder));
			std::replace(inside.begin(), inside.end(), '\\', '/');
			const std::string relPath = Prefix(library.name) + inside;
			present.insert(relPath);
			if (cloudOnly && cloudOnly(entry.path()))
			{
				result.cloudOnly.push_back(relPath);
				continue;
			}
			const std::string hash = Sha256OfFile(entry.path());
			const auto previous = known.find(relPath);
			if (previous != known.end() && previous->second.first == hash)
			{
				++result.unchanged;
				continue;
			}
			std::string error;
			const std::string text = ReadLibraryText(entry.path(), error);
			if (!error.empty())
			{
				result.failed.push_back({ relPath, error });
				continue;
			}
			const std::string fileId = FileId(repositoryId, relPath);
			std::vector<DocumentSection> sections = SplitDocument(text, relPath, Language::Document);
			result.sections += static_cast<int>(sections.size());
			changed.push_back({ fileId, relPath, std::move(sections) });
			stored.emplace_back(relPath, hash, fileId);
			++(previous == known.end() ? result.added : result.updated);
		}
		if (walkError && present.empty())
			result.failed.push_back({ Prefix(library.name), "cannot read the folder " + ToUtf8(library.folder) });

		DocumentStore documents(database);
		documents.ReplaceForFiles(repositoryId, changed);
		Connection& connection = database.ForThisThread();
		Transaction transaction(connection);
		Statement upsert = connection.Prepare(
			"INSERT INTO library_files(repo_id, library, rel_path, sha256, file_id) VALUES (?, ?, ?, ?, ?) "
			"ON CONFLICT(repo_id, library, rel_path) DO UPDATE SET sha256 = excluded.sha256, file_id = excluded.file_id");
		for (const auto& [relPath, hash, fileId] : stored)
		{
			upsert.Bind(1, repositoryId).Bind(2, library.name).Bind(3, relPath).Bind(4, hash).Bind(5, fileId).Run();
			upsert.Reset();
		}
		std::vector<std::string> gone;
		Statement remove = connection.Prepare("DELETE FROM library_files WHERE repo_id = ? AND library = ? AND rel_path = ?");
		for (const auto& [relPath, previous] : known)
			if (present.count(relPath) == 0)
			{
				gone.push_back(previous.second);
				remove.Bind(1, repositoryId).Bind(2, library.name).Bind(3, relPath).Run();
				remove.Reset();
				++result.removed;
			}
		transaction.Commit();
		if (!gone.empty())
			documents.RemoveForFiles(gone);
		return result;
	}

	std::filesystem::path LibraryFile(const std::vector<LibrarySource>& libraries, const std::string& indexedPath)
	{
		for (const LibrarySource& library : libraries)
		{
			const std::string prefix = Prefix(library.name);
			if (indexedPath.rfind(prefix, 0) != 0)
				continue;
			const std::optional<std::filesystem::path> file = InsideRoot(library.folder, indexedPath.substr(prefix.size()));
			return file ? *file : std::filesystem::path();
		}
		return {};
	}

	std::vector<SpecMention> SpecsMentioning(Database& database, const std::string& repositoryId, const std::string& name, int limit)
	{
		std::vector<SpecMention> mentions;
		// The last part of a qualified name, quoted as one FTS5 phrase ("AxisBase::StartCommand" -> "StartCommand").
		std::string word = name.substr(name.rfind(':') == std::string::npos ? 0 : name.rfind(':') + 1);
		word.erase(std::remove(word.begin(), word.end(), '"'), word.end());
		if (word.empty())
			return mentions;
		Statement rows = database.ForThisThread().Prepare(
			"SELECT rel_path, heading, snippet(doc_chunks, 1, '', '', ' … ', 16) FROM doc_chunks "
			"WHERE doc_chunks MATCH ? AND repo_id = ? AND rel_path LIKE '@%' ORDER BY bm25(doc_chunks, 4.0, 1.0) LIMIT ?");
		rows.Bind(1, "\"" + word + "\"").Bind(2, repositoryId).Bind(3, limit);
		while (rows.Step())
			mentions.push_back({ rows.Text(0), rows.Text(1), rows.Text(2) });
		return mentions;
	}
}
