#include "RedSquirrelBaseline.h"
#include "RedSquirrelActionLog.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <fstream>
#include <map>
#include <sstream>

#include "RedSquirrelHash.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelUserData.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		std::string Squeezed(const std::string& line)
		{
			std::string result;
			bool space = false;
			for (const char letter : line)
			{
				if (std::isspace(static_cast<unsigned char>(letter)))
				{
					space = !result.empty();
					continue;
				}
				if (space)
					result += ' ';
				space = false;
				result += letter;
			}
			return result;
		}

		std::string ShortHash(const std::string& text)
		{
			Sha256 hash;
			hash.Update(text);
			return hash.HexDigest().substr(0, 16);
		}

		bool FileWide(const std::string& check)
		{
			return (check == "large-file" || check == "header-guard");
		}

		std::vector<std::string> LinesOf(const std::filesystem::path& file)
		{
			std::vector<std::string> lines;
			std::ifstream stream(file, std::ios::binary);
			std::string text;
			while (std::getline(stream, text))
				lines.push_back(text);
			return lines;
		}

		std::string NowText()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
			return text;
		}
	}

	namespace
	{
		// The keys the run took when it read the files; else read now (an imported run, a test).
		std::vector<std::string> KeysOf(const StaticRun& run)
		{
			return (run.findingKeys.size() == run.findings.size() ? run.findingKeys : FindingKeys(run.root, run.findings));
		}

		// A key without its path ("check|path|symbol|hash[#n]" -> "check|symbol|hash[#n]"): the same finding in a file that
		// was renamed or moved.
		std::string WithoutPath(const std::string& key)
		{
			const std::size_t first = key.find('|');
			const std::size_t second = first == std::string::npos ? std::string::npos : key.find('|', first + 1);
			return (second == std::string::npos ? key : key.substr(0, first) + key.substr(second));
		}
	}

	std::vector<std::string> FindingKeys(const std::string& root, const std::vector<StaticFinding>& findings)
	{
		std::map<std::string, std::vector<std::string>> fileLines;   // each file is read once
		std::map<std::string, int> seen;
		std::vector<std::string> keys;
		keys.reserve(findings.size());
		for (const StaticFinding& finding : findings)
		{
			std::string lineText;
			if (!FileWide(finding.check))
			{
				auto file = fileLines.find(finding.path);
				if (file == fileLines.end())
					file = fileLines.emplace(finding.path, LinesOf(FromUtf8(root) / FromUtf8(finding.path))).first;
				const std::vector<std::string>& lines = file->second;
				if (finding.line >= 1 && finding.line <= static_cast<int>(lines.size()))
					lineText = Squeezed(lines[static_cast<std::size_t>(finding.line) - 1]);
				else
					lineText = "\x01" + finding.message;   // the file is gone or shorter: the message still tells findings apart
			}
			std::string key = finding.check + "|" + finding.path + "|" + finding.symbol + "|" + ShortHash(lineText);
			const int occurrence = ++seen[key];
			if (occurrence > 1)
				key += "#" + std::to_string(occurrence);
			keys.push_back(std::move(key));
		}
		return keys;
	}

	Baseline MakeBaseline(const StaticRun& run, const std::string& repository, const std::string& branch, const std::string& commit)
	{
		Baseline baseline;
		baseline.repository = repository;
		baseline.branch = branch;
		baseline.commit = commit;
		baseline.created = NowText();
		baseline.checks = run.checks;
		const std::vector<std::string> keys = KeysOf(run);
		for (std::size_t index = 0; index < run.findings.size(); ++index)
		{
			const StaticFinding& finding = run.findings[index];
			baseline.entries.push_back({ keys[index], finding.check, finding.path, finding.line, finding.symbol, finding.message });
		}
		return baseline;
	}

	std::optional<Baseline> BaselineFromRef(const std::string& root, const std::string& baseRef, const std::vector<std::string>& files,
		const StaticOptions& options, const std::filesystem::path& scratch, const std::string& repository, const std::string& branch)
	{
		if (baseRef.empty())
			return std::nullopt;
		const ProcessResult known = RunProcess("git", { "rev-parse", "--verify", "--quiet", baseRef + "^{commit}" }, root, {}, std::chrono::seconds(30));
		if (!known.Succeeded())
			return std::nullopt;
		std::error_code error;
		std::filesystem::remove_all(scratch, error);
		std::vector<std::string> present;
		// Every file of the base in one git process (no process stays open); one the batch could not answer gets its own git show below.
		std::vector<std::pair<std::string, std::string>> wanted;
		for (const std::string& file : files)
			wanted.emplace_back(baseRef, file);
		const std::map<std::string, ShownFile> together = (options.cancelled && options.cancelled()) ? std::map<std::string, ShownFile>() : ShowFilesAt(std::filesystem::path(root), wanted);
		for (const std::string& file : files)
		{
			if (options.cancelled && options.cancelled())
				break;
			const auto known = together.find(baseRef + ":" + file);
			std::string content;
			if (known != together.end())
			{
				if (!known->second.ok)
					continue;   // not in the base: a new file
				content = known->second.text;
			}
			else
			{
				const ProcessResult blob = RunProcess("git", { "show", baseRef + ":" + file }, root, {}, std::chrono::seconds(30));
				if (!blob.Succeeded())
					continue;   // not in the base: a new file
				content = blob.output;
			}
			const std::filesystem::path target = scratch / std::filesystem::path(file);
			std::filesystem::create_directories(target.parent_path(), error);
			std::ofstream out(target, std::ios::binary);
			out << content;
			present.push_back(file);
		}
		StaticOptions atBase = options;
		atBase.changedLines.reset();
		atBase.progress = nullptr;
		StaticRun run = RunStaticChecks(scratch.string(), present, atBase);
		run.root = scratch.string();
		run.findingKeys = FindingKeys(run.root, run.findings);
		Baseline made = MakeBaseline(run, repository, branch, baseRef);
		std::filesystem::remove_all(scratch, error);
		return made;
	}

	std::string BaselineComparison::Summary() const
	{
		return (std::to_string(added.size()) + " new, " + std::to_string(fixed.size()) + " fixed, " + std::to_string(unchanged.size()) + " unchanged vs baseline");
	}

	BaselineComparison CompareToBaseline(const Baseline& baseline, const StaticRun& run, const std::vector<std::string>* scannedFiles)
	{
		BaselineComparison result;
		std::map<std::string, const BaselineEntry*> remaining;
		for (const BaselineEntry& entry : baseline.entries)
			remaining.emplace(entry.key, &entry);
		const std::vector<std::string> keys = KeysOf(run);
		// First the same key in the same file; what is left pairs by the key without its path when that pairing is unique on
		// both sides, so a renamed or moved file keeps its findings unchanged instead of all new and all fixed.
		std::vector<std::size_t> unmatched;
		for (std::size_t index = 0; index < run.findings.size(); ++index)
		{
			const auto known = remaining.find(keys[index]);
			if (known != remaining.end())
			{
				result.unchanged.push_back({ run.findings[index], keys[index] });
				remaining.erase(known);
			}
			else
				unmatched.push_back(index);
		}
		std::map<std::string, std::vector<std::size_t>> runByMoveKey;
		for (const std::size_t index : unmatched)
			runByMoveKey[WithoutPath(keys[index])].push_back(index);
		std::map<std::string, std::vector<std::string>> baselineByMoveKey;
		for (const auto& [key, entry] : remaining)
			baselineByMoveKey[WithoutPath(key)].push_back(key);
		std::vector<bool> moved(run.findings.size(), false);
		for (const auto& [moveKey, indexes] : runByMoveKey)
		{
			const auto other = baselineByMoveKey.find(moveKey);
			if (indexes.size() != 1 || other == baselineByMoveKey.end() || other->second.size() != 1)
				continue;
			result.unchanged.push_back({ run.findings[indexes.front()], keys[indexes.front()] });
			remaining.erase(other->second.front());
			moved[indexes.front()] = true;
		}
		for (const std::size_t index : unmatched)
			if (!moved[index])
				result.added.push_back({ run.findings[index], keys[index] });
		for (const BaselineEntry& entry : baseline.entries)
		{
			if (remaining.find(entry.key) == remaining.end())
				continue;
			const bool checkRan = std::find(run.checks.begin(), run.checks.end(), entry.check) != run.checks.end();
			const bool looked = (scannedFiles == nullptr || std::find(scannedFiles->begin(), scannedFiles->end(), entry.path) != scannedFiles->end());
			if (checkRan && looked)
				result.fixed.push_back(entry);
		}
		return result;
	}

	std::filesystem::path BaselineFile(const std::filesystem::path& reportsFolder, const std::string& branch)
	{
		std::string name;
		for (const char letter : branch)
			name += (std::isalnum(static_cast<unsigned char>(letter)) || letter == '.' || letter == '-' || letter == '_') ? letter : '_';
		if (name.empty())
			name = "branch";
		return (reportsFolder / "baseline" / FromUtf8(name + "-" + ShortHash(branch).substr(0, 6) + ".json"));
	}

	std::string BaselineToJson(const Baseline& baseline)
	{
		Json entries = Json::array();
		for (const BaselineEntry& entry : baseline.entries)
			entries.push_back({ { "key", entry.key }, { "check", entry.check }, { "path", entry.path }, { "line", entry.line },
				{ "symbol", entry.symbol }, { "message", entry.message } });
		const Json document = { { "$schema", "rs-schema/baseline.schema.json" }, { "version", 1 }, { "repository", baseline.repository },
			{ "branch", baseline.branch }, { "commit", baseline.commit }, { "created", baseline.created }, { "checks", baseline.checks },
			{ "findings", entries } };
		return (document.dump(1) + "\n");
	}

	bool BaselineFromJson(const std::string& text, Baseline& baseline)
	{
		const Json document = Json::parse(text, nullptr, false);
		if (document.is_discarded() || !document.is_object() || !document.contains("findings") || !document["findings"].is_array() ||
			document.value("$schema", std::string()) != "rs-schema/baseline.schema.json")
			return false;
		Baseline loaded;
		loaded.repository = document.value("repository", std::string());
		loaded.branch = document.value("branch", std::string());
		loaded.commit = document.value("commit", std::string());
		loaded.created = document.value("created", std::string());
		if (document.contains("checks") && document["checks"].is_array())
			for (const Json& id : document["checks"])
				if (id.is_string())
					loaded.checks.push_back(id.get<std::string>());
		for (const Json& entry : document["findings"])
		{
			if (!entry.is_object() || !entry.contains("key") || !entry["key"].is_string())
				return false;
			loaded.entries.push_back({ entry["key"].get<std::string>(), entry.value("check", std::string()), entry.value("path", std::string()),
				entry.value("line", 0), entry.value("symbol", std::string()), entry.value("message", std::string()) });
		}
		baseline = std::move(loaded);
		return true;
	}

	bool SaveBaseline(const std::filesystem::path& file, const Baseline& baseline, std::string& error)
	{
		const ActionQuietScope housekeeping;   // a save of the app's own data: kept in the action log at detail level
		return WriteFileAtomic(file, BaselineToJson(baseline), error);
	}

	std::optional<Baseline> LoadBaseline(const std::filesystem::path& file)
	{
		Baseline baseline;
		std::ifstream stream(file, std::ios::binary);
		if (stream)
		{
			std::ostringstream text;
			text << stream.rdbuf();
			if (BaselineFromJson(text.str(), baseline))
				return baseline;
		}
		// Missing or cut short: the previous good copy, if a save left one.
		if (const std::optional<Json> backup = ReadJsonWithBackup(file))
			if (BaselineFromJson(backup->dump(), baseline))
				return baseline;
		return std::nullopt;
	}
}
