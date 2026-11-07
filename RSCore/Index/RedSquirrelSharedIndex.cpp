#include "RedSquirrelSharedIndex.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kFormat = "redsquirrel-shared-index 1";
		constexpr const char* kFactsFolder = "facts";

		// "motion/axis/Axis.cpp" goes to "motion__axis.facts"; files in the root to "_root.facts".
		std::string ShardOf(const std::string& relPath)
		{
			std::string module;
			std::size_t start = 0;
			for (int depth = 0; depth < 2; ++depth)
			{
				const std::size_t slash = relPath.find('/', start);
				if (slash == std::string::npos)
					break;
				module = relPath.substr(0, slash);
				start = slash + 1;
			}
			if (module.empty())
				return "_root.facts";
			std::string name;
			for (const char character : module)
				name += character == '/' ? std::string("__") : std::string(1, character);
			return (name + ".facts");
		}

		std::vector<std::string> SplitTabs(const std::string& line)
		{
			std::vector<std::string> fields;
			std::size_t start = 0;
			for (std::size_t tab = line.find('\t'); ; tab = line.find('\t', start))
			{
				fields.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
				if (tab == std::string::npos)
					return fields;
				start = tab + 1;
			}
		}
	}

	std::unordered_map<std::string, SharedFacts> LoadSharedIndex(const std::filesystem::path& folder)
	{
		std::unordered_map<std::string, SharedFacts> shared;
		std::ifstream format(folder / "format.txt");
		std::string formatLine;
		if (!std::getline(format, formatLine) || formatLine.rfind(kFormat, 0) != 0)
			return shared;
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(folder / kFactsFolder, error))
		{
			if (entry.path().extension() != ".facts")
				continue;
			std::ifstream stream(entry.path(), std::ios::binary);
			SharedFacts* current = nullptr;
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();   // a checkout with Windows line endings
				if (line.rfind("@\t", 0) == 0)
				{
					const std::vector<std::string> header = SplitTabs(line);
					current = nullptr;
					if (header.size() == 5)
						current = &(shared[header[1]] = { header[2], header[3], ParseStatusFrom(header[4]), {} });
					continue;
				}
				if (current != nullptr && !line.empty())
					current->facts += (current->facts.empty() ? "" : "\n") + line;
			}
		}
		return shared;
	}

	SharedIndexExport ExportSharedIndex(const std::string& repositoryId, FileStore& files, FactStore& facts,
		const std::filesystem::path& folder)
	{
		std::unordered_map<std::string, FileRecord> fileById;
		for (FileRecord& file : files.List(repositoryId, "", 1 << 30))
			fileById.emplace(file.id, std::move(file));
		std::map<std::string, std::map<std::string, std::string>> shards;   // shard -> relPath -> block
		SharedIndexExport result;
		for (const FileFacts& saved : facts.ForRepository(repositoryId))
		{
			const auto file = fileById.find(saved.fileId);
			if (file == fileById.end())
				continue;
			const FileRecord& record = file->second;
			shards[ShardOf(record.relPath)][record.relPath] = "@\t" + record.relPath + "\t" + record.sha256 + "\t" +
				saved.parserVersion + "\t" + ParseStatusName(record.parseStatus) + "\n" + saved.facts + "\n";
			++result.files;
		}
		std::filesystem::create_directories(folder / kFactsFolder);
		std::ofstream(folder / "format.txt", std::ios::binary) << kFormat << "\n"
			<< "Shared RedSquirrel index: what the parser found per file. Written by RedSquirrel; safe to commit.\n";
		std::set<std::string> written;
		for (const auto& [shard, blocks] : shards)
		{
			std::ofstream stream(folder / kFactsFolder / FromUtf8(shard), std::ios::binary);
			for (const auto& [relPath, block] : blocks)
				stream << block;
			written.insert(shard);
			++result.shards;
		}
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(folder / kFactsFolder, error))
			if (entry.path().extension() == ".facts" && written.count(ToUtf8(entry.path().filename())) == 0)
				std::filesystem::remove(entry.path(), error);
		Log(LogLevel::Info, "Exported the shared index: " + std::to_string(result.files) + " files in " +
			std::to_string(result.shards) + " module files");
		return result;
	}
}
