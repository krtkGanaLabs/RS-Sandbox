#include "RedSquirrelTriageSources.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include "RedSquirrelProcess.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	TriageReaders TriageFileReaders(const std::filesystem::path& storeRoot)
	{
		TriageReaders readers;
		readers.readLog = [storeRoot](const NightlyReport& report, const std::string& relative) -> std::string
		{
			if (report.folder.empty() || relative.empty())
				return std::string();
			const std::filesystem::path file = storeRoot / FromUtf8(report.folder) / FromUtf8(relative);
			std::ifstream input(file, std::ios::binary);
			if (!input)
				return std::string();
			std::stringstream text;
			text << input.rdbuf();
			return text.str();
		};
		readers.screenshots = [storeRoot](const NightlyReport& report, const std::string& test) -> std::vector<std::string>
		{
			std::vector<std::string> found;
			if (report.folder.empty() || test.empty())
				return found;
			std::error_code error;
			const std::filesystem::path folder = storeRoot / FromUtf8(report.folder) / "screens";
			for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
			{
				const std::string name = ToUtf8(it->path().filename());
				if (it->is_regular_file(error) && name.compare(0, test.size(), test) == 0)
					found.push_back("screens/" + name);
			}
			std::sort(found.begin(), found.end());
			return found;
		};
		return readers;
	}

	std::vector<TriageCommit> TriageParseGitLog(const std::string& output)
	{
		// Records start with \x1e: hash \x1f author \x1f subject, then the file names, one per line.
		std::vector<TriageCommit> commits;
		std::size_t at = 0;
		while (at < output.size())
		{
			const std::size_t start = output.find('\x1e', at);
			if (start == std::string::npos)
				break;
			std::size_t next = output.find('\x1e', start + 1);
			if (next == std::string::npos)
				next = output.size();
			const std::string record = output.substr(start + 1, next - start - 1);
			at = next;
			const std::size_t headEnd = record.find('\n');
			const std::string head = record.substr(0, headEnd);
			std::vector<std::string> parts;
			std::string part;
			for (const char letter : head)
			{
				if (letter == '\x1f')
				{
					parts.push_back(part);
					part.clear();
				}
				else
					part += letter;
			}
			parts.push_back(part);
			if (parts.size() < 3)
				continue;
			TriageCommit commit;
			commit.sha = parts[0];
			commit.author = parts[1];
			commit.subject = parts[2];
			if (headEnd != std::string::npos)
			{
				std::istringstream lines(record.substr(headEnd + 1));
				std::string line;
				while (std::getline(lines, line))
				{
					while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
						line.pop_back();
					if (!line.empty())
						commit.files.push_back(line);
				}
			}
			commits.push_back(std::move(commit));
		}
		return commits;
	}

	std::vector<TriageCommit> TriageGitCommits(const std::filesystem::path& repoRoot, const std::string& from, const std::string& to)
	{
		if (repoRoot.empty() || from.empty() || to.empty())
			return {};
		const ProcessResult result = RunProcess("git", { "log", "--name-only", "--no-renames", "-n", "200", "--format=%x1e%H%x1f%an%x1f%s", from + ".." + to }, repoRoot, std::string(),
			std::chrono::seconds(30), { { "LC_ALL", "C" } });
		if (!result.Succeeded())
			return {};
		return TriageParseGitLog(result.output);
	}

	std::string TriageGitRevision(const std::filesystem::path& repoRoot, const std::string& revision)
	{
		if (repoRoot.empty() || revision.empty())
			return std::string();
		const ProcessResult result = RunProcess("git", { "rev-parse", "--verify", "--quiet", revision + "^{commit}" }, repoRoot, std::string(), std::chrono::seconds(15), { { "LC_ALL", "C" } });
		if (!result.Succeeded())
			return std::string();
		std::string hash = result.output;
		while (!hash.empty() && std::isspace(static_cast<unsigned char>(hash.back())) != 0)
			hash.pop_back();
		return hash;
	}
}
