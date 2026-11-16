#include "RedSquirrelTriage.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		constexpr int kBlockLines = 12;
		constexpr int kLinesBefore = 2;

		std::string Trimmed(const std::string& text)
		{
			std::size_t first = 0;
			std::size_t last = text.size();
			while (first < last && std::isspace(static_cast<unsigned char>(text[first])) != 0)
				++first;
			while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1])) != 0)
				--last;
			return text.substr(first, last - first);
		}

		std::string Lower(std::string text)
		{
			for (char& letter : text)
				letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			return text;
		}

		bool StartsWith(const std::string& text, const std::string& prefix)
		{
			return (text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0);
		}

		bool EndsWith(const std::string& text, const std::string& suffix)
		{
			return (text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0);
		}

		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::string current;
			for (const char letter : text)
			{
				if (letter == '\n')
				{
					lines.push_back(current);
					current.clear();
				}
				else if (letter != '\r')
					current += letter;
			}
			if (!current.empty())
				lines.push_back(current);
			return lines;
		}

		std::string Slashed(std::string path)
		{
			std::replace(path.begin(), path.end(), '\\', '/');
			return path;
		}

		bool SamePath(const std::string& left, const std::string& right)
		{
			const std::string a = Slashed(left);
			const std::string b = Slashed(right);
			if (a.empty() || b.empty())
				return false;
			return (a == b || EndsWith(a, "/" + b) || EndsWith(b, "/" + a));
		}

		std::string BaseName(const std::string& path)
		{
			const std::string slashed = Slashed(path);
			const std::size_t slash = slashed.rfind('/');
			return (slash == std::string::npos ? slashed : slashed.substr(slash + 1));
		}

		bool ParseInt(const std::string& text, int& value)
		{
			if (text.empty() || text.size() > 9)
				return false;
			int result = 0;
			for (const char letter : text)
			{
				if (std::isdigit(static_cast<unsigned char>(letter)) == 0)
					return false;
				result = (result * 10 + (letter - '0'));
			}
			value = result;
			return true;
		}

		// "<file>:<line>: Failure" or "<file>(<line>): error:" -> true with the parts.
		bool ParseAssertLine(const std::string& raw, std::string& file, int& line)
		{
			const std::string text = Trimmed(raw);
			if (EndsWith(text, ": Failure"))
			{
				const std::string head = text.substr(0, text.size() - 9);
				const std::size_t colon = head.rfind(':');
				if (colon != std::string::npos && colon > 0 && ParseInt(head.substr(colon + 1), line))
				{
					file = head.substr(0, colon);
					return true;
				}
			}
			const std::size_t error = text.find("): error:");
			if (error != std::string::npos)
			{
				const std::size_t open = text.rfind('(', error);
				if (open != std::string::npos && open > 0 && ParseInt(text.substr(open + 1, error - open - 1), line))
				{
					file = text.substr(0, open);
					return true;
				}
			}
			return false;
		}

		// "at <file>:<line> in <function>" -> true.
		bool ParseFrameLine(const std::string& raw, TriageFrame& frame)
		{
			const std::string text = Trimmed(raw);
			if (!StartsWith(text, "at "))
				return false;
			std::string rest = text.substr(3);
			std::string function;
			const std::size_t in = rest.find(" in ");
			if (in != std::string::npos)
			{
				function = Trimmed(rest.substr(in + 4));
				rest = rest.substr(0, in);
			}
			const std::size_t colon = rest.rfind(':');
			int line = 0;
			if (colon == std::string::npos || colon == 0 || !ParseInt(Trimmed(rest.substr(colon + 1)), line))
				return false;
			frame.file = Trimmed(rest.substr(0, colon));
			frame.line = line;
			frame.function = function;
			return true;
		}

		bool IsHexWord(const std::string& text)
		{
			if (text.size() < 3 || text[0] != '0' || (text[1] != 'x' && text[1] != 'X'))
				return false;
			for (std::size_t index = 2; index < text.size(); ++index)
				if (std::isxdigit(static_cast<unsigned char>(text[index])) == 0)
					return false;
			return true;
		}

		bool LooksLikeTime(const std::string& core)
		{
			int digits = 0;
			int dashes = 0;
			bool colon = false;
			for (const char letter : core)
			{
				if (std::isdigit(static_cast<unsigned char>(letter)) != 0)
					++digits;
				else if (letter == '-')
					++dashes;
				else if (letter == ':')
					colon = true;
				else if (letter != '.' && letter != 'T' && letter != 'Z' && letter != '+')
					return false;
			}
			return ((colon && digits >= 3) || (dashes == 2 && digits >= 6));
		}

		bool LooksLikePath(const std::string& core)
		{
			if (core.find('/') != std::string::npos || core.find('\\') != std::string::npos)
				return true;
			static const char* const kExtensions[] = { ".cpp", ".h", ".hpp", ".c", ".cc", ".cxx", ".inl", ".rsui", ".json", ".txt", ".md", ".png", ".log" };
			for (const char* extension : kExtensions)
			{
				const std::size_t at = core.find(extension);
				if (at == std::string::npos || at == 0)
					continue;
				const std::string after = core.substr(at + std::char_traits<char>::length(extension));
				bool onlyLine = true;
				for (const char letter : after)
					onlyLine = onlyLine && (letter == ':' || std::isdigit(static_cast<unsigned char>(letter)) != 0);
				if (onlyLine)
					return true;
			}
			return false;
		}

		bool IsEdgePunctuation(char letter)
		{
			return (letter == '(' || letter == ')' || letter == ',' || letter == ';' || letter == '\'' || letter == '"' || letter == '`' || letter == '[' || letter == ']');
		}

		std::string DigitsToHash(const std::string& word)
		{
			std::string result;
			bool inDigits = false;
			for (const char letter : word)
			{
				if (std::isdigit(static_cast<unsigned char>(letter)) != 0)
				{
					if (!inDigits)
						result += '#';
					inDigits = true;
				}
				else
				{
					inDigits = false;
					result += letter;
				}
			}
			return result;
		}

		std::string NormalizeWord(const std::string& word)
		{
			std::size_t first = 0;
			std::size_t last = word.size();
			while (first < last && IsEdgePunctuation(word[first]))
				++first;
			while (last > first && (IsEdgePunctuation(word[last - 1]) || word[last - 1] == '.'))
				--last;
			const std::string head = word.substr(0, first);
			const std::string core = word.substr(first, last - first);
			const std::string tail = word.substr(last);
			std::string replaced;
			if (core.empty())
				replaced = core;
			else if (IsHexWord(core))
				replaced = "<hex>";
			else if (LooksLikeTime(core))
				replaced = "<time>";
			else if (LooksLikePath(core))
				replaced = "<path>";
			else
				replaced = DigitsToHash(core);
			return (head + replaced + tail);
		}

		std::string KeyOf(const std::string& suite, const std::string& test)
		{
			return (suite + "|" + test);
		}

		std::string JoinNames(const std::vector<std::string>& names)
		{
			std::string text;
			for (const std::string& name : names)
				text += (text.empty() ? "" : ", ") + name;
			return text;
		}

		bool IsTestFile(const std::string& path)
		{
			const std::string lower = Lower(BaseName(path));
			return (lower.find("test") != std::string::npos);
		}
	}

	// ---- log ----------------------------------------------------------------------------------------------------------------------

	std::vector<TriageLogBlock> TriageParseLog(const std::string& text)
	{
		std::vector<TriageLogBlock> blocks;
		const std::vector<std::string> lines = SplitLines(text);
		for (std::size_t index = 0; index < lines.size(); ++index)
		{
			const std::string head = Trimmed(lines[index]);
			if (!StartsWith(head, "[ RUN"))
				continue;
			const std::size_t closing = head.find(']');
			if (closing == std::string::npos)
				continue;
			TriageLogBlock block;
			block.test = Trimmed(head.substr(closing + 1));
			bool haveLocation = false;
			bool failed = false;
			bool ended = false;
			std::vector<std::string> inside;
			std::vector<std::string> messageLines;
			std::size_t cursor = index + 1;
			for (; cursor < lines.size(); ++cursor)
			{
				const std::string current = Trimmed(lines[cursor]);
				if (StartsWith(current, "[ RUN"))
					break;   // the next block starts: this one never ended
				if (StartsWith(current, "[  FAILED  ]") || StartsWith(current, "[       OK ]"))
				{
					const std::size_t end = current.find(']');
					std::string name = Trimmed(current.substr(end + 1));
					const std::size_t space = name.find(' ');
					if (space != std::string::npos)
						name = name.substr(0, space);
					if (name == block.test)
					{
						failed = StartsWith(current, "[  FAILED  ]");
						ended = true;
						++cursor;
						break;
					}
				}
				inside.push_back(lines[cursor]);
				TriageFrame frame;
				std::string file;
				int line = 0;
				if (!haveLocation && ParseAssertLine(current, file, line))
				{
					block.file = file;
					block.line = line;
					haveLocation = true;
				}
				else if (ParseFrameLine(current, frame))
					block.stack.push_back(frame);
				else if (haveLocation && !current.empty())
					messageLines.push_back(current);
			}
			if (ended && failed)
			{
				for (std::size_t at = 0; at < messageLines.size(); ++at)
					block.message += (at == 0 ? "" : "\n") + messageLines[at];
				std::vector<std::string> context;   // the lines just before "[ RUN ]", back to the line of the block before it
				for (std::size_t before = index; before > 0 && static_cast<int>(context.size()) < kLinesBefore; --before)
				{
					const std::string earlier = Trimmed(lines[before - 1]);
					if (earlier.empty() || StartsWith(earlier, "["))
						break;
					context.insert(context.begin(), earlier);
				}
				block.lines = context;
				for (const std::string& each : inside)
				{
					if (static_cast<int>(block.lines.size()) >= kBlockLines + kLinesBefore)
						break;
					block.lines.push_back(Trimmed(each));
				}
				blocks.push_back(std::move(block));
			}
			index = (cursor > index + 1 ? cursor - 1 : index);
		}
		return blocks;
	}

	std::string TriageFailure::Location() const
	{
		return (file.empty() ? std::string() : file + ":" + std::to_string(line));
	}

	// ---- signature ----------------------------------------------------------------------------------------------------------------

	std::string TriageNormalizeMessage(const std::string& message)
	{
		std::string result;
		std::string word;
		const auto flush = [&]
		{
			if (word.empty())
				return;
			result += (result.empty() ? "" : " ") + NormalizeWord(word);
			word.clear();
		};
		for (const char letter : message)
		{
			if (std::isspace(static_cast<unsigned char>(letter)) != 0)
				flush();
			else
				word += letter;
		}
		flush();
		return result;
	}

	std::string TriageNormalizeTest(const std::string& test)
	{
		const std::string trimmed = Trimmed(test);
		const std::size_t slash = trimmed.rfind('/');
		int number = 0;
		if (slash != std::string::npos && ParseInt(trimmed.substr(slash + 1), number))
			return (trimmed.substr(0, slash) + "/#");
		return trimmed;
	}

	std::string TriageSignature(const std::string& test, const std::string& file, int line, const std::string& message)
	{
		const std::string where = (file.empty() ? std::string() : Slashed(file) + ":" + std::to_string(line));
		return (TriageNormalizeTest(test) + " | " + where + " | " + TriageNormalizeMessage(message));
	}

	std::string TriageSignature(const TriageFailure& failure)
	{
		return TriageSignature(failure.test, failure.file, failure.line, failure.message);
	}

	// ---- groups -------------------------------------------------------------------------------------------------------------------

	std::string TriageGroup::Location() const
	{
		return (file.empty() ? std::string() : file + ":" + std::to_string(line));
	}

	std::string TriageGroup::FlakyLabel() const
	{
		return (flaky ? "flaky, seen " + std::to_string(flakySeen) + " of " + std::to_string(flakyOf) : std::string());
	}

	std::string TriageGroup::Title() const
	{
		return (Location().empty() ? test + " fails" : test + " fails in " + Location());
	}

	TriageOutcome TriageHistoryRun::OutcomeOf(const std::string& suite, const std::string& test, const std::string& signature) const
	{
		const auto failed = failures.find(KeyOf(suite, test));
		if (failed != failures.end())
			return ((failed->second.empty() || failed->second == signature) ? TriageOutcome::Failed : TriageOutcome::OtherFailure);
		if (std::find(suitesRan.begin(), suitesRan.end(), suite) != suitesRan.end())
			return TriageOutcome::Passed;
		return TriageOutcome::NotRun;
	}

	std::vector<TriageFailure> TriageCollect(const NightlyReport& report, const TriageReaders& readers)
	{
		std::vector<TriageFailure> failures;
		std::map<std::string, std::vector<TriageLogBlock>> blocksOfLog;
		for (const NightlyTestRef& ref : report.failed)
		{
			TriageFailure failure;
			failure.suite = ref.suite;
			failure.test = ref.name;
			std::string log;
			for (const NightlySuiteReport& suite : report.suites)
				if (suite.name == ref.suite)
				{
					failure.part = suite.part;
					log = suite.log;
				}
			if (!log.empty() && readers.readLog)
			{
				const std::string key = log;
				if (blocksOfLog.count(key) == 0)
					blocksOfLog[key] = TriageParseLog(readers.readLog(report, log));
				for (const TriageLogBlock& block : blocksOfLog[key])
					if (TriageNormalizeTest(block.test) == TriageNormalizeTest(ref.name))
					{
						failure.file = block.file;
						failure.line = block.line;
						failure.message = block.message;
						failure.stack = block.stack;
						failure.logLines = block.lines;
						break;
					}
			}
			if (readers.screenshots)
				failure.screenshots = readers.screenshots(report, ref.name);
			failures.push_back(std::move(failure));
		}
		return failures;
	}

	void TriageSortGroups(std::vector<TriageGroup>& groups)
	{
		std::stable_sort(groups.begin(), groups.end(), [](const TriageGroup& a, const TriageGroup& b)
			{
				if (a.flaky != b.flaky)
					return !a.flaky;
				if (a.Failures() != b.Failures())
					return (a.Failures() > b.Failures());
				return (a.test < b.test);
			});
	}

	std::vector<TriageGroup> TriageGroupFailures(const std::vector<TriageFailure>& failures)
	{
		std::vector<TriageGroup> groups;
		for (const TriageFailure& failure : failures)
		{
			const std::string signature = TriageSignature(failure);
			TriageGroup* found = nullptr;
			for (TriageGroup& group : groups)
				if (group.signature == signature)
					found = &group;
			if (found == nullptr)
			{
				TriageGroup group;
				group.signature = signature;
				group.test = failure.test;
				group.part = failure.part;
				group.file = failure.file;
				group.line = failure.line;
				group.message = failure.message;
				group.stack = failure.stack;
				group.logLines = failure.logLines;
				group.screenshots = failure.screenshots;
				groups.push_back(std::move(group));
				found = &groups.back();
			}
			if (std::find(found->suites.begin(), found->suites.end(), failure.suite) == found->suites.end())
				found->suites.push_back(failure.suite);
			for (const std::string& shot : failure.screenshots)
				if (std::find(found->screenshots.begin(), found->screenshots.end(), shot) == found->screenshots.end())
					found->screenshots.push_back(shot);
		}
		TriageSortGroups(groups);
		return groups;
	}

	std::vector<TriageHistoryRun> TriageHistory(const std::vector<NightlyReport>& olderNewestFirst, const TriageReaders& readers)
	{
		std::vector<TriageHistoryRun> history;
		for (const NightlyReport& report : olderNewestFirst)
		{
			TriageHistoryRun run;
			run.seq = report.seq;
			run.started = report.started;
			run.commit = report.commit;
			run.green = (report.overall == kNightlyPassed);
			std::map<std::string, std::vector<TriageLogBlock>> blocksOfLog;
			for (const NightlySuiteReport& suite : report.suites)
			{
				if (suite.waiting || !suite.skipReason.empty() || (suite.passed + suite.failed + suite.flaky) == 0)
					continue;
				run.suitesRan.push_back(suite.name);
				for (const std::string& name : suite.failedNames)
				{
					std::string signature;
					if (!suite.log.empty() && readers.readLog)
					{
						if (blocksOfLog.count(suite.log) == 0)
							blocksOfLog[suite.log] = TriageParseLog(readers.readLog(report, suite.log));
						for (const TriageLogBlock& block : blocksOfLog[suite.log])
							if (TriageNormalizeTest(block.test) == TriageNormalizeTest(name))
							{
								signature = TriageSignature(name, block.file, block.line, block.message);
								break;
							}
					}
					run.failures[KeyOf(suite.name, name)] = signature;
				}
			}
			history.push_back(std::move(run));
		}
		return history;
	}

	void TriageMarkFlaky(std::vector<TriageGroup>& groups, const std::vector<TriageHistoryRun>& olderNewestFirst, int window)
	{
		const std::size_t older = static_cast<std::size_t>((std::max)(window - 1, 0));
		for (TriageGroup& group : groups)
		{
			int failedBefore = 0;
			int passedBefore = 0;
			int ranBefore = 0;
			for (std::size_t index = 0; index < olderNewestFirst.size() && index < older; ++index)
			{
				bool failed = false;
				bool passed = false;
				bool other = false;
				for (const std::string& suite : group.suites)
				{
					const TriageOutcome outcome = olderNewestFirst[index].OutcomeOf(suite, group.test, group.signature);
					failed = failed || (outcome == TriageOutcome::Failed);
					passed = passed || (outcome == TriageOutcome::Passed);
					other = other || (outcome == TriageOutcome::OtherFailure);
				}
				failedBefore += (failed ? 1 : 0);
				passedBefore += (!failed && passed ? 1 : 0);
				ranBefore += ((failed || passed || other) ? 1 : 0);
			}
			group.flaky = (failedBefore >= 1 && passedBefore >= 1);
			group.flakySeen = (1 + failedBefore);
			group.flakyOf = (1 + ranBefore);
		}
		TriageSortGroups(groups);
	}

	const TriageHistoryRun* TriageLastGreen(const std::vector<TriageHistoryRun>& olderNewestFirst)
	{
		for (const TriageHistoryRun& run : olderNewestFirst)
			if (run.green && !run.commit.empty())
				return &run;
		return nullptr;
	}

	// ---- suspects -----------------------------------------------------------------------------------------------------------------

	std::vector<TriageSuspect> TriageRankSuspects(const TriageGroup& group, const std::vector<TriageCommit>& commits, int limit)
	{
		std::string fixture = group.test;
		if (const std::size_t dot = fixture.find('.'); dot != std::string::npos)
			fixture = fixture.substr(0, dot);
		if (const std::size_t slash = fixture.rfind('/'); slash != std::string::npos)
			fixture = fixture.substr(slash + 1);
		const std::string lowerFixture = Lower(fixture);

		std::vector<TriageSuspect> suspects;
		for (const TriageCommit& commit : commits)
		{
			int score = 0;
			std::string reason;
			std::vector<std::string> matched;
			std::set<std::string> counted;
			const auto add = [&](const std::string& file, int points, const std::string& why)
			{
				if (!counted.insert(Slashed(file)).second)
					return;
				score += points;
				reason += (reason.empty() ? "" : "; ") + std::string("changes ") + file + ", " + why;
				matched.push_back(file);
			};
			for (const std::string& file : commit.files)
			{
				if (!group.file.empty() && SamePath(file, group.file))
					add(file, 5, "the assert file");
				for (std::size_t frame = 0; frame < group.stack.size(); ++frame)
					if (SamePath(file, group.stack[frame].file))
						add(file, (frame == 0 ? 4 : 2), (frame == 0 ? "the top stack frame" : "a stack frame"));
				if (!lowerFixture.empty() && IsTestFile(file) && Lower(BaseName(file)).find(lowerFixture) != std::string::npos)
					add(file, 3, "a test file named like " + fixture);
			}
			if (score > 0)
			{
				TriageSuspect suspect;
				suspect.sha = commit.sha;
				suspect.subject = commit.subject;
				suspect.score = score;
				suspect.reason = reason;
				suspect.files = matched;
				suspects.push_back(std::move(suspect));
			}
		}
		std::stable_sort(suspects.begin(), suspects.end(), [](const TriageSuspect& a, const TriageSuspect& b) { return (a.score > b.score); });
		if (static_cast<int>(suspects.size()) > limit)
			suspects.resize(static_cast<std::size_t>((std::max)(limit, 0)));
		return suspects;
	}

	void TriageAddSuspects(std::vector<TriageGroup>& groups, const std::vector<TriageCommit>& commits, int limit)
	{
		for (TriageGroup& group : groups)
			group.suspects = TriageRankSuspects(group, commits, limit);
	}

	// ---- the draft ----------------------------------------------------------------------------------------------------------------

	std::string TriageRerunCommand(const TriageGroup& group)
	{
		if (group.part == "ui")
			return "RedSquirrelApp --script tests\\ui\\" + (group.suites.empty() ? group.test : group.suites.front()) + ".rsui";
		if (group.part == "unit" || (group.part.empty() && group.test.find('.') != std::string::npos))
			return "RSCoreTests --gtest_filter=" + group.test;
		return "Rerun the suite " + (group.suites.empty() ? std::string("of the test") : group.suites.front()) + " in Tests > Nightly";
	}

	std::string TriageBugReport(const TriageGroup& group, const TriageContext& context)
	{
		std::ostringstream out;
		out << "# " << group.Title() << "\n\n";
		out << "## Where\n";
		out << "- Test: `" << group.test << "`\n";
		if (!group.Location().empty())
			out << "- Assert: " << group.Location() << "\n";
		for (std::size_t frame = 0; frame < group.stack.size(); ++frame)
			out << "- " << (frame == 0 ? "Stack (top): " : "Stack: ") << group.stack[frame].file << ":" << group.stack[frame].line
				<< (group.stack[frame].function.empty() ? "" : " in " + group.stack[frame].function) << "\n";
		out << "- Failed in: " << JoinNames(group.suites) << " (" << group.Failures() << (group.Failures() == 1 ? " failure" : " failures") << ")\n";
		if (group.flaky)
			out << "- Known flaky: " << group.FlakyLabel() << "\n";
		out << "\n## Nightly\n";
		out << "- Report: " << context.reportStarted << (context.commit.empty() ? "" : ", commit " + context.commit.substr(0, 7)) << "\n";
		if (!context.greenCommit.empty())
			out << "- Last green: " << context.greenStarted << ", commit " << context.greenCommit.substr(0, 7) << "\n";
		else
			out << "- Last green: not known\n";
		out << "\n## Expected vs actual\n";
		if (group.message.empty())
			out << "The log has no assertion message for this test.\n";
		else
			out << group.message << "\n";
		out << "\n## Evidence\n";
		if (group.logLines.empty())
			out << "No log lines were found for this test.\n";
		else
		{
			out << "```\n";
			for (const std::string& line : group.logLines)
				out << line << "\n";
			out << "```\n";
		}
		for (const std::string& shot : group.screenshots)
			out << "- Screenshot: " << shot << "\n";
		out << "\n## Suspect commits\n";
		if (group.suspects.empty())
			out << "No commit in range touches these files.\n";
		for (std::size_t index = 0; index < group.suspects.size(); ++index)
			out << (index + 1) << ". `" << group.suspects[index].sha.substr(0, 7) << "` " << group.suspects[index].subject << " (" << group.suspects[index].reason << ")\n";
		out << "\n## How to rerun\n`" << TriageRerunCommand(group) << "`\n";
		return out.str();
	}

	void TriageDraftAll(std::vector<TriageGroup>& groups, const TriageContext& context)
	{
		for (TriageGroup& group : groups)
		{
			group.rerun = TriageRerunCommand(group);
			group.draft = TriageBugReport(group, context);
		}
	}

	// ---- the run ------------------------------------------------------------------------------------------------------------------

	int TriageResult::FlakyCount() const
	{
		int count = 0;
		for (const TriageGroup& group : groups)
			count += (group.flaky ? 1 : 0);
		return count;
	}

	std::string TriageResult::Summary() const
	{
		std::string text = std::to_string(failures) + (failures == 1 ? " failure" : " failures") + " in " + std::to_string(groups.size()) + (groups.size() == 1 ? " group" : " groups");
		if (FlakyCount() > 0)
			text += ", " + std::to_string(FlakyCount()) + " known flaky";
		return text;
	}

	TriageResult RunTriage(const TriageInput& input)
	{
		TriageResult result;
		result.reportStarted = input.report.started;
		result.reportSeq = input.report.seq;
		result.commit = input.report.commit;
		const std::vector<TriageFailure> failures = TriageCollect(input.report, input.readers);
		result.failures = static_cast<int>(failures.size());
		result.groups = TriageGroupFailures(failures);
		const std::vector<TriageHistoryRun> history = TriageHistory(input.olderNewestFirst, input.readers);
		TriageMarkFlaky(result.groups, history, input.window);
		if (const TriageHistoryRun* green = TriageLastGreen(history))
		{
			result.greenStarted = green->started;
			result.greenCommit = green->commit;
		}
		if (!result.greenCommit.empty() && !result.commit.empty() && input.commits)
		{
			const std::vector<TriageCommit> commits = input.commits(result.greenCommit, result.commit);
			result.commitsScanned = static_cast<int>(commits.size());
			TriageAddSuspects(result.groups, commits, input.maxSuspects);
		}
		TriageContext context;
		context.reportStarted = result.reportStarted;
		context.commit = result.commit;
		context.greenStarted = result.greenStarted;
		context.greenCommit = result.greenCommit;
		TriageDraftAll(result.groups, context);
		return result;
	}

	// ---- json ---------------------------------------------------------------------------------------------------------------------

	namespace
	{
		Json FramesToJson(const std::vector<TriageFrame>& frames)
		{
			Json array = Json::array();
			for (const TriageFrame& frame : frames)
				array.push_back({ { "file", frame.file }, { "line", frame.line }, { "function", frame.function } });
			return array;
		}

		std::vector<TriageFrame> FramesFromJson(const Json& json)
		{
			std::vector<TriageFrame> frames;
			if (json.is_array())
				for (const Json& item : json)
					frames.push_back({ item.value("file", ""), item.value("line", 0), item.value("function", "") });
			return frames;
		}

		std::vector<std::string> StringsOf(const Json& json, const char* key)
		{
			std::vector<std::string> result;
			if (json.contains(key) && json[key].is_array())
				for (const Json& item : json[key])
					if (item.is_string())
						result.push_back(item.get<std::string>());
			return result;
		}
	}

	Json TriageResultToJson(const TriageResult& result)
	{
		Json json = { { "version", 1 }, { "report_started", result.reportStarted }, { "report_seq", result.reportSeq }, { "commit", result.commit },
			{ "green_started", result.greenStarted }, { "green_commit", result.greenCommit }, { "failures", result.failures }, { "commits_scanned", result.commitsScanned } };
		json["groups"] = Json::array();
		for (const TriageGroup& group : result.groups)
		{
			Json item = { { "signature", group.signature }, { "test", group.test }, { "part", group.part }, { "file", group.file }, { "line", group.line },
				{ "message", group.message }, { "stack", FramesToJson(group.stack) }, { "suites", group.suites }, { "log_lines", group.logLines },
				{ "screenshots", group.screenshots }, { "flaky", group.flaky }, { "flaky_seen", group.flakySeen }, { "flaky_of", group.flakyOf },
				{ "rerun", group.rerun }, { "draft", group.draft } };
			item["suspects"] = Json::array();
			for (const TriageSuspect& suspect : group.suspects)
				item["suspects"].push_back({ { "sha", suspect.sha }, { "subject", suspect.subject }, { "score", suspect.score }, { "reason", suspect.reason }, { "files", suspect.files } });
			json["groups"].push_back(std::move(item));
		}
		return json;
	}

	TriageResult TriageResultFromJson(const Json& json)
	{
		TriageResult result;
		if (!json.is_object())
			return result;
		result.reportStarted = json.value("report_started", "");
		result.reportSeq = json.value("report_seq", 0);
		result.commit = json.value("commit", "");
		result.greenStarted = json.value("green_started", "");
		result.greenCommit = json.value("green_commit", "");
		result.failures = json.value("failures", 0);
		result.commitsScanned = json.value("commits_scanned", 0);
		if (json.contains("groups") && json["groups"].is_array())
			for (const Json& item : json["groups"])
			{
				TriageGroup group;
				group.signature = item.value("signature", "");
				group.test = item.value("test", "");
				group.part = item.value("part", "");
				group.file = item.value("file", "");
				group.line = item.value("line", 0);
				group.message = item.value("message", "");
				group.stack = FramesFromJson(item.value("stack", Json::array()));
				group.suites = StringsOf(item, "suites");
				group.logLines = StringsOf(item, "log_lines");
				group.screenshots = StringsOf(item, "screenshots");
				group.flaky = item.value("flaky", false);
				group.flakySeen = item.value("flaky_seen", 0);
				group.flakyOf = item.value("flaky_of", 0);
				group.rerun = item.value("rerun", "");
				group.draft = item.value("draft", "");
				if (item.contains("suspects") && item["suspects"].is_array())
					for (const Json& each : item["suspects"])
					{
						TriageSuspect suspect;
						suspect.sha = each.value("sha", "");
						suspect.subject = each.value("subject", "");
						suspect.score = each.value("score", 0);
						suspect.reason = each.value("reason", "");
						suspect.files = StringsOf(each, "files");
						group.suspects.push_back(std::move(suspect));
					}
				result.groups.push_back(std::move(group));
			}
		return result;
	}
}
