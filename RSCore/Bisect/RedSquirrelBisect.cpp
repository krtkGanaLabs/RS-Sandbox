#include "RedSquirrelBisect.h"

#include <algorithm>
#include <cctype>

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		std::string Short(const std::string& sha)
		{
			return sha.substr(0, 7);
		}

		std::string Trim(const std::string& text)
		{
			std::size_t first = 0;
			std::size_t last = text.size();
			while (first < last && std::isspace(static_cast<unsigned char>(text[first])))
				++first;
			while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1])))
				--last;
			return text.substr(first, last - first);
		}

		std::string Cell(const std::string& text)
		{
			std::string out;
			for (const char letter : text)
			{
				if (letter == '|')
					out += "\\|";
				else if (letter == '\n' || letter == '\r')
					out += ' ';
				else
					out += letter;
			}
			return out;
		}

		std::string Plural(int count, const char* one, const char* many)
		{
			return std::to_string(count) + " " + (count == 1 ? one : many);
		}
	}

	const char* BisectVerdictName(BisectVerdict verdict)
	{
		switch (verdict)
		{
		case BisectVerdict::Good: return "good";
		case BisectVerdict::Bad: return "bad";
		default: return "skip";
		}
	}

	std::vector<std::string> BisectParseRevList(const std::string& output)
	{
		std::vector<std::string> newestFirst;
		std::size_t at = 0;
		while (at <= output.size())
		{
			std::size_t end = output.find('\n', at);
			if (end == std::string::npos)
				end = output.size();
			const std::string line = Trim(output.substr(at, end - at));
			if (!line.empty())
				newestFirst.push_back(line);
			at = end + 1;
		}
		std::reverse(newestFirst.begin(), newestFirst.end());
		return newestFirst;
	}

	bool BisectParseCommitLine(const std::string& line, BisectCommit& commit)
	{
		std::vector<std::string> fields;
		std::size_t at = 0;
		while (true)
		{
			const std::size_t split = line.find('\x1f', at);
			if (split == std::string::npos)
			{
				fields.push_back(line.substr(at));
				break;
			}
			fields.push_back(line.substr(at, split - at));
			at = split + 1;
		}
		if (fields.empty() || Trim(fields[0]).empty())
			return false;
		commit.sha = Trim(fields[0]);
		commit.author = (fields.size() > 1 ? fields[1] : std::string());
		commit.date = (fields.size() > 2 ? Trim(fields[2]) : std::string());
		commit.subject = (fields.size() > 3 ? Trim(fields[3]) : std::string());
		return true;
	}

	std::vector<BisectCommit> BisectParseGitLog(const std::string& output)
	{
		std::vector<BisectCommit> commits;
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
			const std::size_t headerEnd = record.find('\n');
			BisectCommit commit;
			if (!BisectParseCommitLine(record.substr(0, headerEnd), commit))
				continue;
			std::size_t lineStart = (headerEnd == std::string::npos ? record.size() : headerEnd + 1);
			while (lineStart < record.size())
			{
				std::size_t lineEnd = record.find('\n', lineStart);
				if (lineEnd == std::string::npos)
					lineEnd = record.size();
				const std::string file = Trim(record.substr(lineStart, lineEnd - lineStart));
				if (!file.empty())
					commit.files.push_back(file);
				lineStart = lineEnd + 1;
			}
			commits.push_back(std::move(commit));
		}
		return commits;
	}

	std::string BisectFilterProblem(const std::string& filter)
	{
		if (filter.empty())
			return "The test filter is empty.";
		for (const char letter : filter)
		{
			const unsigned char code = static_cast<unsigned char>(letter);
			const bool allowed = (std::isalnum(code) != 0 || letter == '_' || letter == '.' || letter == '*' || letter == ':' || letter == '/' || letter == '-');
			if (!allowed)
				return "The test filter may only hold letters, digits and _ . * : / - (got \"" + filter + "\").";
		}
		return std::string();
	}

	int BisectStepBudget(int rangeSize)
	{
		if (rangeSize <= 0)
			return 0;
		int bits = 0;
		while ((1LL << bits) < rangeSize)
			++bits;
		return (bits + 2);
	}

	// ---- the walk ----------------------------------------------------------------------------------------------------------------

	BisectWalk::BisectWalk(int size)
		: rangeSize((std::max)(size, 0)), budget(BisectStepBudget(size)), lo(-1), hi((std::max)(size, 0) - 1)
	{
	}

	bool BisectWalk::IsTried(int index) const
	{
		return (std::find(tried.begin(), tried.end(), index) != tried.end());
	}

	int BisectWalk::Skipped() const
	{
		return static_cast<int>(skipped.size());
	}

	int BisectWalk::Untested() const
	{
		int count = 0;
		for (int index = lo + 1; index < hi; ++index)
			count += (IsTried(index) ? 0 : 1);
		return count;
	}

	BisectState BisectWalk::State() const
	{
		if (Untested() == 0)
			return (Candidates().empty() ? BisectState::Found : BisectState::Ambiguous);
		return (Steps() >= budget ? BisectState::BudgetReached : BisectState::Walking);
	}

	std::optional<int> BisectWalk::Next() const
	{
		if (State() != BisectState::Walking)
			return std::nullopt;
		const int middle = lo + (hi - lo) / 2;
		// mid, mid+1, mid-1, mid+2, ...: the nearest untested neighbour when the middle was skipped.
		for (int distance = 0; distance <= (hi - lo); ++distance)
		{
			const int above = middle + distance;
			if (above > lo && above < hi && !IsTried(above))
				return above;
			const int below = middle - distance;
			if (distance > 0 && below > lo && below < hi && !IsTried(below))
				return below;
		}
		return std::nullopt;
	}

	void BisectWalk::Record(int index, BisectVerdict verdict)
	{
		if (index <= lo || index >= hi || IsTried(index))
			return;
		tried.push_back(index);
		if (verdict == BisectVerdict::Good)
			lo = index;
		else if (verdict == BisectVerdict::Bad)
			hi = index;
		else
			skipped.push_back(index);
	}

	std::vector<int> BisectWalk::Candidates() const
	{
		std::vector<int> found;
		if (Untested() != 0)
			return found;
		for (int index = lo + 1; index < hi; ++index)
			if (std::find(skipped.begin(), skipped.end(), index) != skipped.end())
				found.push_back(index);
		if (!found.empty() && hi >= 0)
			found.push_back(hi);
		return found;
	}

	int BisectWalk::FirstBad() const
	{
		const BisectState state = State();
		return ((state == BisectState::Found || state == BisectState::Ambiguous) && hi >= 0 ? hi : -1);
	}

	// ---- the result --------------------------------------------------------------------------------------------------------------

	const char* BisectEndName(BisectEnd end)
	{
		switch (end)
		{
		case BisectEnd::Running: return "running";
		case BisectEnd::FirstBad: return "first-bad";
		case BisectEnd::Ambiguous: return "ambiguous";
		case BisectEnd::BudgetReached: return "budget";
		case BisectEnd::Stopped: return "stopped";
		default: return "needs-you";
		}
	}

	bool BisectNeedsYou(BisectEnd end)
	{
		return (end == BisectEnd::GoodNotGood || end == BisectEnd::BadNotBad || end == BisectEnd::EndDoesNotBuild || end == BisectEnd::EmptyRange || end == BisectEnd::CannotRun);
	}

	int BisectResult::Skipped() const
	{
		int count = 0;
		for (const BisectTry& each : tries)
			count += (each.role == "probe" && each.verdict == BisectVerdict::Skip ? 1 : 0);
		return count;
	}

	const BisectCommit* BisectResult::FirstBadCommit() const
	{
		if ((end != BisectEnd::FirstBad && end != BisectEnd::Ambiguous) || firstBadIndex < 0 || firstBadIndex >= static_cast<int>(range.size()))
			return nullptr;
		return &range[static_cast<std::size_t>(firstBadIndex)];
	}

	std::string BisectResult::Walk() const
	{
		std::string text;
		for (const BisectTry& each : tries)
			if (each.role == "probe")
				text += (text.empty() ? "" : " ") + std::to_string(each.index + 1) + ":" + BisectVerdictName(each.verdict);
		return text;
	}

	std::string BisectGoodNotGoodText(const std::string& subject)
	{
		return "The test fails at the commit you named good (" + subject + "), so there is no passing commit to start from.";
	}

	std::string BisectBadNotBadText(const std::string& subject)
	{
		return "The test passes at the commit you named bad (" + subject + "), so there is nothing to find.";
	}

	void BisectFinish(BisectResult& result, const BisectWalk& walk)
	{
		result.steps = walk.Steps();
		result.budget = walk.Budget();
		switch (walk.State())
		{
		case BisectState::Found:
			result.end = BisectEnd::FirstBad;
			result.firstBadIndex = walk.FirstBad();
			break;
		case BisectState::Ambiguous:
			result.end = BisectEnd::Ambiguous;
			result.firstBadIndex = walk.FirstBad();
			result.candidates = walk.Candidates();
			break;
		case BisectState::BudgetReached:
			result.end = BisectEnd::BudgetReached;
			result.firstBadIndex = -1;
			break;
		default:
			result.end = BisectEnd::Running;
			break;
		}
	}

	std::string BisectWhy(const BisectResult& result)
	{
		const BisectCommit* commit = result.FirstBadCommit();
		if (commit == nullptr)
			return std::string();
		const int parentIndex = result.firstBadIndex - 1;
		std::string parentSha = (parentIndex >= 0 ? result.range[static_cast<std::size_t>(parentIndex)].sha : result.good);
		bool parentPassed = false;
		for (const BisectTry& each : result.tries)
			if (each.sha == parentSha && each.verdict == BisectVerdict::Good)
				parentPassed = true;
		if (result.end == BisectEnd::FirstBad && parentPassed)
			return "The test passed at the parent " + Short(parentSha) + " and failed here.";
		if (result.end == BisectEnd::FirstBad)
			return "The test passed before this commit and failed here.";
		return "The test fails here and passed at the last good commit; the commits before it that do not build could not be tested.";
	}

	std::string BisectHeadline(const BisectResult& result)
	{
		switch (result.end)
		{
		case BisectEnd::FirstBad:
		{
			const BisectCommit* commit = result.FirstBadCommit();
			return (commit != nullptr ? "First bad commit: " + Short(commit->sha) + " " + commit->subject : std::string("First bad commit: unknown"));
		}
		case BisectEnd::Ambiguous:
		{
			std::string list;
			for (const int index : result.candidates)
				if (index >= 0 && index < static_cast<int>(result.range.size()))
					list += (list.empty() ? "" : ", ") + Short(result.range[static_cast<std::size_t>(index)].sha) + " " + result.range[static_cast<std::size_t>(index)].subject;
			return "First bad commit is one of " + std::to_string(result.candidates.size()) + " (the others do not build): " + list;
		}
		case BisectEnd::BudgetReached:
			return "Budget reached after " + Plural(result.steps, "step", "steps") + ": the first bad commit is still somewhere in the range.";
		case BisectEnd::Stopped:
			return "Stopped before the first bad commit was found.";
		case BisectEnd::Running:
			return "Bisecting...";
		default:
			return "Needs you: " + result.problem;
		}
	}

	std::string BisectSummaryMarkdown(const BisectResult& result)
	{
		std::string text;
		const BisectCommit* commit = result.FirstBadCommit();
		if (result.end == BisectEnd::FirstBad && commit != nullptr)
			text += "## First bad commit: " + Short(commit->sha) + " " + commit->subject + "\n\n";
		else
			text += "## " + BisectHeadline(result) + "\n\n";
		text += "- Test: `" + result.test + "`\n";
		text += "- Range: `" + Short(result.good) + "`..`" + Short(result.bad) + "`, " + Plural(static_cast<int>(result.range.size()), "commit", "commits") + " (first parent)\n";
		if (commit != nullptr)
		{
			text += "- Author: " + commit->author + (commit->date.empty() ? std::string() : ", " + commit->date) + "\n";
			text += "- Why: " + BisectWhy(result) + "\n";
			text += "- Files changed (" + std::to_string(commit->files.size()) + "):";
			if (commit->files.empty())
				text += " none listed";
			for (const std::string& file : commit->files)
				text += " `" + file + "`";
			text += "\n";
		}
		text += "- Steps: " + std::to_string(result.steps) + " of a budget of " + std::to_string(result.budget) + ", " + std::to_string(result.Skipped()) + " skipped\n\n";
		text += "## Bisect table\n\n| # | Commit | Subject | Build | Test | Result |\n|---|---|---|---|---|---|\n";
		for (const BisectTry& each : result.tries)
		{
			const std::string number = (each.role == "probe" ? std::to_string(each.index + 1) : each.role);
			text += "| " + number + " | " + Short(each.sha) + " | " + Cell(each.subject) + " | " + each.build + " | " + each.test + " | " + BisectVerdictName(each.verdict) + " |\n";
		}
		text += "\nNothing was committed, pushed or sent anywhere: the commits were checked out in a separate worktree.\n";
		return text;
	}

	// ---- json --------------------------------------------------------------------------------------------------------------------

	Json BisectResultToJson(const BisectResult& result)
	{
		Json json = { { "good", result.good }, { "bad", result.bad }, { "test", result.test }, { "end", BisectEndName(result.end) }, { "end_code", static_cast<int>(result.end) },
			{ "steps", result.steps }, { "budget", result.budget }, { "first_bad_index", result.firstBadIndex }, { "candidates", result.candidates }, { "problem", result.problem } };
		json["range"] = Json::array();
		for (const BisectCommit& commit : result.range)
			json["range"].push_back({ { "sha", commit.sha }, { "subject", commit.subject }, { "author", commit.author }, { "date", commit.date }, { "files", commit.files } });
		json["tries"] = Json::array();
		for (const BisectTry& each : result.tries)
			json["tries"].push_back({ { "role", each.role }, { "index", each.index }, { "sha", each.sha }, { "subject", each.subject }, { "verdict", static_cast<int>(each.verdict) },
				{ "build", each.build }, { "test", each.test }, { "millis", each.millis } });
		return json;
	}

	BisectResult BisectResultFromJson(const Json& json)
	{
		BisectResult result;
		if (!json.is_object())
			return result;
		result.good = json.value("good", std::string());
		result.bad = json.value("bad", std::string());
		result.test = json.value("test", std::string());
		result.end = static_cast<BisectEnd>(json.value("end_code", 0));
		result.steps = json.value("steps", 0);
		result.budget = json.value("budget", 0);
		result.firstBadIndex = json.value("first_bad_index", -1);
		result.problem = json.value("problem", std::string());
		if (json.contains("candidates") && json["candidates"].is_array())
			for (const Json& item : json["candidates"])
				result.candidates.push_back(item.get<int>());
		if (json.contains("range") && json["range"].is_array())
			for (const Json& item : json["range"])
			{
				BisectCommit commit;
				commit.sha = item.value("sha", std::string());
				commit.subject = item.value("subject", std::string());
				commit.author = item.value("author", std::string());
				commit.date = item.value("date", std::string());
				if (item.contains("files") && item["files"].is_array())
					for (const Json& file : item["files"])
						commit.files.push_back(file.get<std::string>());
				result.range.push_back(std::move(commit));
			}
		if (json.contains("tries") && json["tries"].is_array())
			for (const Json& item : json["tries"])
			{
				BisectTry each;
				each.role = item.value("role", std::string());
				each.index = item.value("index", -1);
				each.sha = item.value("sha", std::string());
				each.subject = item.value("subject", std::string());
				each.verdict = static_cast<BisectVerdict>(item.value("verdict", 2));
				each.build = item.value("build", std::string());
				each.test = item.value("test", std::string());
				each.millis = item.value("millis", 0LL);
				result.tries.push_back(std::move(each));
			}
		return result;
	}
}
