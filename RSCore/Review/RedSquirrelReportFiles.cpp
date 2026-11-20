#include "RedSquirrelReportFiles.h"
#include "RedSquirrelActionLog.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>

#include "RedSquirrelPaths.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		std::string ReadText(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		struct IndexEntryCacheItem
		{
			std::uintmax_t size = 0;
			long long written = 0;
			Json entry;
		};

		std::mutex& IndexEntryCacheMutex()
		{
			static std::mutex mutex;
			return mutex;
		}

		std::map<std::string, IndexEntryCacheItem>& IndexEntryCache()
		{
			static std::map<std::string, IndexEntryCacheItem> cache;
			return cache;
		}
	}

	Json PacketDocument(const std::string& branch, const std::string& base, const std::string& flow, const std::string& header,
		const std::vector<std::pair<std::string, std::string>>& sections, const std::string& footer, const std::string& made)
	{
		Json parts = Json::array();
		for (const auto& [title, markdown] : sections)
			parts.push_back({ { "title", title }, { "markdown", markdown } });
		return { { "$schema", SchemaId("packet") }, { "version", 1 }, { "kind", "packet" }, { "branch", branch }, { "base", base }, { "flow", flow },
			{ "made", made }, { "header", header }, { "sections", parts }, { "footer", footer } };
	}

	std::string PacketMarkdownText(const Json& packet)
	{
		std::string text = packet.value("header", std::string()) + "\n\n";
		for (const Json& section : packet.value("sections", Json::array()))
			text += "## " + section.value("title", std::string()) + "\n\n" + section.value("markdown", std::string()) + "\n";
		return (text + packet.value("footer", std::string()) + "\n");
	}

	namespace
	{
		// "kind" read without throwing: a file whose kind is a number, list or object has an unknown kind.
		std::string KindText(const Json& parsed)
		{
			return ((parsed.is_object() && parsed.contains("kind") && parsed["kind"].is_string()) ? parsed["kind"].get<std::string>() : std::string());
		}
	}

	bool PacketFromJson(const std::string& text, Json& packet)
	{
		const Json parsed = Json::parse(text, nullptr, false);
		if (!parsed.is_object() || KindText(parsed) != "packet" || !parsed.contains("sections") || !parsed["sections"].is_array())
			return false;
		packet = parsed;
		return true;
	}

	std::string ReportKindOf(const std::string& text)
	{
		const Json parsed = Json::parse(text, nullptr, false);
		if (!parsed.is_object())
			return {};
		const std::string kind = KindText(parsed);
		return (kind == "static" || kind == "packet" ? kind : std::string());
	}

	Json ReportIndexDocument(const std::filesystem::path& folder, const std::string& repository)
	{
		std::vector<std::filesystem::path> files;
		std::error_code error;
		for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
		{
			const std::string name = ToUtf8(it->path().filename());
			const std::string extension = ToUtf8(it->path().extension());
			if (it->is_regular_file(error) && name != "index.json" && extension != ".tmp" && extension != ".bak")
				files.push_back(it->path());
		}
		// Newest first: the names carry their stamp after the kind, so sort on the part after the first '-'.
		const auto stampOf = [](const std::filesystem::path& file)
		{
			// "static-20261110-210400.json", "imported-20261110-221010-static-....json": the 15 characters of the stamp.
			const std::string name = ToUtf8(file.filename());
			if (name.rfind("imported-", 0) == 0)
				return name.substr(9, 15);
			const std::size_t dash = name.find('-');
			return (dash == std::string::npos ? name : name.substr(dash + 1, 15));
		};
		std::sort(files.begin(), files.end(), [&](const auto& left, const auto& right) { return stampOf(left) > stampOf(right); });
		Json reports = Json::array();
		for (const std::filesystem::path& file : files)
		{
			const std::string name = ToUtf8(file.filename());
			// A report is read and parsed once: a 50k-finding run takes seconds, and the list is built again whenever the folder changes.
			// The entry is kept per file, path and size and write time; a changed or replaced file is read again.
			std::error_code statError;
			const std::uintmax_t size = std::filesystem::file_size(file, statError);
			const long long written = std::filesystem::last_write_time(file, statError).time_since_epoch().count();
			const std::string cacheKey = ToUtf8(file);
			{
				std::lock_guard<std::mutex> lock(IndexEntryCacheMutex());
				const auto cached = IndexEntryCache().find(cacheKey);
				if (!statError && cached != IndexEntryCache().end() && cached->second.size == size && cached->second.written == written)
				{
					reports.push_back(cached->second.entry);
					continue;
				}
			}
			Json entry = { { "file", name }, { "imported", name.rfind("imported-", 0) == 0 } };
			const std::string text = file.extension() == ".json" ? ReadText(file) : std::string();
			StaticRun run;
			Json packet;
			if (!text.empty() && StaticRunFromJson(text, run))
			{
				entry["kind"] = "static";
				entry["title"] = run.scope;
				entry["made"] = run.started;
				entry["findings"] = static_cast<int>(run.findings.size());
				entry["schema"] = SchemaId("static-report");
			}
			else if (!text.empty() && PacketFromJson(text, packet))
			{
				entry["kind"] = "packet";
				entry["title"] = packet.value("flow", std::string()) + " · " + packet.value("branch", std::string());
				entry["made"] = packet.value("made", std::string());
				entry["schema"] = SchemaId("packet");
			}
			else
				entry["kind"] = "export";
			if (!statError)
			{
				std::lock_guard<std::mutex> lock(IndexEntryCacheMutex());
				IndexEntryCache()[cacheKey] = IndexEntryCacheItem{ size, written, entry };
			}
			reports.push_back(entry);
		}
		return { { "$schema", SchemaId("report-index") }, { "version", 1 }, { "repository", repository }, { "reports", reports } };
	}

	bool WriteReportIndex(const std::filesystem::path& folder, const std::string& repository)
	{
		std::string error;
		const ActionQuietScope housekeeping;   // a save of the app's own data: kept in the action log at detail level
		return WriteFileAtomic(folder / "index.json", ReportIndexDocument(folder, repository).dump(1, '\t'), error, false);
	}

	std::filesystem::path ImportReportFile(const std::filesystem::path& source, const std::filesystem::path& folder, const std::string& repository,
		const std::string& stamp, std::string& error)
	{
		std::error_code fileError;
		if (source.empty() || !std::filesystem::is_regular_file(source, fileError))
		{
			error = "No file at " + ToUtf8(source);
			return {};
		}
		const std::string text = ReadText(source);
		if (ReportKindOf(text).empty())
		{
			error = ToUtf8(source.filename()) + " is not a static report or a packet: its \"kind\" is missing or not the text static or packet (rs schema get static-report, rs schema get packet)";
			return {};
		}
		std::string name = ToUtf8(source.stem());
		if (name.rfind("imported-", 0) == 0 && name.size() > 25)
			name = name.substr(25);   // imported again: one prefix and stamp, not two
		const std::filesystem::path target = folder / FromUtf8("imported-" + stamp + "-" + name + ".json");
		if (!WriteFileAtomic(target, text, error, false))
			return {};
		WriteReportIndex(folder, repository);
		return target;
	}

	bool LoadLastStaticRun(const std::filesystem::path& folder, const std::string& branch, StaticRun& run)
	{
		std::error_code error;
		std::vector<std::filesystem::path> files;
		for (const auto& entry : std::filesystem::directory_iterator(folder, error))
		{
			const std::string name = entry.path().filename().string();
			if (name.rfind("static-", 0) == 0 && entry.path().extension() == ".json")
				files.push_back(entry.path());
		}
		std::sort(files.begin(), files.end(), std::greater<>());   // the stamp in the name sorts by time
		const std::string wanted = "Branch " + branch;
		for (const std::filesystem::path& file : files)
		{
			StaticRun loaded;
			if (!StaticRunFromJson(ReadText(file), loaded))
				continue;
			const std::size_t at = loaded.scope.find(wanted);
			const std::size_t after = at + wanted.size();
			if (at == std::string::npos || (after < loaded.scope.size() && loaded.scope[after] != ' '))
				continue;   // another scope, or a longer branch name with the same start
			run = std::move(loaded);
			return true;
		}
		return false;
	}

	std::vector<StaticFinding> AnalyserFindings(const StaticRun& run, const std::set<std::string>& files)
	{
		std::vector<StaticFinding> found;
		for (const StaticFinding& finding : run.findings)
			if (finding.check.find(':') != std::string::npos && (files.empty() || files.count(finding.path) > 0))
				found.push_back(finding);
		return found;
	}

	std::string AnalyserFindingsMarkdown(const std::vector<StaticFinding>& findings, std::size_t maxCount)
	{
		std::string text;
		std::size_t shown = 0;
		for (const StaticFinding& finding : findings)
		{
			if (shown++ >= maxCount)
				break;
			const std::size_t colon = finding.check.find(':');
			const std::string tool = finding.check.substr(0, colon);
			const std::string rule = (colon == std::string::npos ? std::string() : finding.check.substr(colon + 1));
			text += "- " + tool + " " + rule + " " + finding.path + (finding.line > 0 ? ":" + std::to_string(finding.line) : std::string()) + " " + finding.message + "\n";
		}
		if (findings.size() > maxCount)
			text += "- ... and " + std::to_string(findings.size() - maxCount) + " more\n";
		return text;
	}

	std::filesystem::path ReportsFolderFor(const std::filesystem::path& dataFolder, const std::string& repositoryId, const std::string& repositoryName)
	{
		const std::string key = (!repositoryId.empty() ? repositoryId : repositoryName.empty() ? std::string("unnamed") : repositoryName);
		return (dataFolder / "Reports" / key);
	}

	int AdoptNameKeyedReports(const std::filesystem::path& dataFolder, const std::string& repositoryId, const std::string& repositoryName)
	{
		if (repositoryId.empty() || repositoryName.empty() || repositoryId == repositoryName)
			return 0;
		const std::filesystem::path legacy = dataFolder / "Reports" / repositoryName;
		const std::filesystem::path target = dataFolder / "Reports" / repositoryId;
		const std::filesystem::path marker = legacy / ".adopted-by";
		std::error_code error;
		if (!std::filesystem::is_directory(legacy, error) || std::filesystem::exists(marker, error) || std::filesystem::exists(target, error))
			return 0;   // nothing to take, or already taken, or the repository has reports of its own
		std::filesystem::create_directories(target, error);
		int copied = 0;
		for (const auto& entry : std::filesystem::directory_iterator(legacy, error))
		{
			if (!entry.is_regular_file(error) || entry.path().filename() == "index.json")
				continue;   // the index is made again from the files
			std::error_code copyError;
			if (std::filesystem::copy_file(entry.path(), target / entry.path().filename(), std::filesystem::copy_options::skip_existing, copyError))
				++copied;
		}
		std::ofstream(marker) << repositoryId << "\n";
		return copied;
	}
}
