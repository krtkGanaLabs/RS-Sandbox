#include "RedSquirrelAgentPr.h"

#include <algorithm>
#include <set>

namespace redsquirrel
{
	std::string CapText(const std::string& text, std::size_t most);

	namespace
	{
		std::string Where(const std::string& relPath, int line)
		{
			return (relPath + (line > 0 ? ":" + std::to_string(line) : std::string()));
		}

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

		std::string Cell(std::string text)
		{
			std::replace(text.begin(), text.end(), '|', '/');
			std::replace(text.begin(), text.end(), '\n', ' ');
			return text;
		}

		// One hunk of a unified diff with the line it starts at on the new side.
		struct Hunk
		{
			int newStart = 0;
			int newEnd = 0;
			std::string text;   // header line and body
		};

		std::vector<Hunk> HunksOf(const std::string& patch)
		{
			std::vector<Hunk> hunks;
			std::size_t position = 0;
			while (position < patch.size())
			{
				std::size_t end = patch.find('\n', position);
				const bool last = (end == std::string::npos);
				if (last)
					end = patch.size();
				const std::string line = patch.substr(position, end - position);
				if (line.rfind("@@", 0) == 0)
				{
					Hunk hunk;
					const std::size_t plus = line.find('+');
					if (plus != std::string::npos)
					{
						hunk.newStart = std::atoi(line.c_str() + plus + 1);
						const std::size_t comma = line.find(',', plus);
						const std::size_t space = line.find(' ', plus);
						const int count = (comma != std::string::npos && comma < space) ? std::atoi(line.c_str() + comma + 1) : 1;
						hunk.newEnd = hunk.newStart + (std::max)(count, 1) - 1;
					}
					hunks.push_back(hunk);
				}
				if (!hunks.empty())
					hunks.back().text += line + "\n";
				position = last ? patch.size() : end + 1;
			}
			return hunks;
		}

		std::vector<ContextChangedFile> Sorted(std::vector<ContextChangedFile> files)
		{
			std::stable_sort(files.begin(), files.end(), [](const ContextChangedFile& left, const ContextChangedFile& right) { return left.relPath < right.relPath; });
			for (ContextChangedFile& file : files)
				std::stable_sort(file.functions.begin(), file.functions.end(), [](const ContextFunction& left, const ContextFunction& right)
					{ return (left.start != right.start ? left.start < right.start : left.name < right.name); });
			return files;
		}

		std::vector<ContextRef> SortedRefs(std::vector<ContextRef> refs)
		{
			std::stable_sort(refs.begin(), refs.end(), [](const ContextRef& left, const ContextRef& right)
				{ return (left.name != right.name ? left.name < right.name : left.relPath != right.relPath ? left.relPath < right.relPath : left.line < right.line); });
			refs.erase(std::unique(refs.begin(), refs.end(), [](const ContextRef& left, const ContextRef& right)
				{ return (left.name == right.name && left.relPath == right.relPath && left.line == right.line); }), refs.end());
			return refs;
		}

		struct Section
		{
			std::string title;
			std::string text;
		};
	}

	std::string NoOwnCommitsText(const AgentPrInput& input)
	{
		return ("No commits of its own on this branch yet (compared with " + (input.base.empty() ? std::string("?") : input.base) + (input.baseSha.empty() ? std::string() : " @ " + input.baseSha) + ").");
	}

	std::string AgentPrStoryText(const AgentPrStory& story, std::size_t most)
	{
		if (story.id == 0)
			return "No work item linked";
		const std::string linkedBy = (story.fromBranchName ? " (read from the branch name)" : std::string());
		if (!story.synced)
			return ("Story " + std::to_string(story.id) + linkedBy + ": not synced \xE2\x80\x94 paste it below the prompt");
		std::string text = "**Story " + std::to_string(story.id) + ": " + story.title + "**" + (story.state.empty() ? std::string() : " \xC2\xB7 " + story.state) + linkedBy + "\n\n";
		text += "Description:\n\n" + (Trimmed(story.description).empty() ? std::string("(empty)") : CapText(Trimmed(story.description), most)) + "\n\n";
		text += "Acceptance criteria:\n\n" + (Trimmed(story.acceptance).empty() ? std::string("(none written)") : CapText(Trimmed(story.acceptance), most));
		return text;
	}

	AgentPrBody BuildAgentPrBody(const AgentPrInput& input, const ContextIndex& baseIndex, AgentDepth depth, int budgetTokens, AgentGoal goal)
	{
		AgentPrBody body;
		const bool large = (depth == AgentDepth::Large);
		ContextIndex index = baseIndex;
		if (input.readFile)
			index.readFile = input.readFile;
		if (index.readFile)
		{
			const auto read = index.readFile;
			index.readFile = [read](const std::string& relPath) { return (LooksLikeSecretFile(relPath) ? std::string() : read(relPath)); };
		}
		index = StableOrder(index);

		std::vector<ContextChangedFile> files = Sorted(input.files);
		std::vector<ContextChangedFile> readable;
		for (const ContextChangedFile& file : files)
		{
			if (!LooksLikeSecretFile(file.relPath))   // its row stays in the Files table; its content is never read
				readable.push_back(file);
		}

		const bool noOwnCommits = (input.commits.empty() && input.files.empty());
		std::vector<Section> sections;

		// Story
		// The text parts of the prompt share the budget: each gets at most 7% of it (4 characters to a token), so a long story, long rules
		// or long notes cannot push the packet over the budget. A part that is cut is named under Not included.
		const std::size_t share = static_cast<std::size_t>((std::max)(1500, budgetTokens * 28 / 100));
		const auto cappedPart = [&](const char* name, const std::string& raw, std::size_t original)
		{
			const std::string trimmed = Trimmed(raw);
			const std::size_t most = (std::min)(original, share);
			if (trimmed.size() > most)
				body.notIncluded.push_back(std::string(name) + " cut to " + std::to_string(most) + " characters (" + std::to_string(trimmed.size()) + " given) [budget]");
			return CapText(trimmed, most);
		};
		AgentPrStory story = input.story;
		story.description = cappedPart("story description", story.description, 6000);
		story.acceptance = cappedPart("story acceptance criteria", story.acceptance, 6000);
		if (story.id != 0)
			sections.push_back({ "Story", AgentPrStoryText(story, share + 64) });

		// Pull request
		{
			std::string text;
			if (input.hasPullRequest)   // a branch without a pull request has no such section: the branch and base are in the header
			{
				text += "Title: " + input.title + "\nSource \xE2\x86\x92 target: " + input.source + " \xE2\x86\x92 " + input.target + "\n\nDescription:\n\n";
				text += Trimmed(input.description).empty() ? std::string("(empty)") : cappedPart("pull request description", input.description, 6000);
			}
			if (input.hasPullRequest)
				sections.push_back({ "Pull request", text });
		}

		// Files
		{
			std::string text = "| File | + | - | Changed functions |\n|---|---|---|---|\n";
			for (const ContextChangedFile& file : files)
				text += "| `" + Cell(file.relPath) + "` | " + std::to_string(file.added) + " | " + std::to_string(file.removed) + " | " + std::to_string(file.functions.size()) + " |\n";
			if (files.empty())
				text = noOwnCommits ? NoOwnCommitsText(input) + "\n" : std::string("No changed files.\n");
			sections.push_back({ "Files", text });
		}

		// Commits
		{
			std::string text;
			for (const std::string& commit : input.commits)
				text += "- " + commit + "\n";
			sections.push_back({ "Commits", text.empty() ? (noOwnCommits ? NoOwnCommitsText(input) + "\n" : std::string("No commits of its own.\n")) : text });
		}

		// Changed functions and callers
		std::set<std::string> tests;
		{
			std::string text;
			const std::size_t callerLimit = large ? 12 : 3;
			for (const ContextChangedFile& file : readable)
			{
				text += "- `" + file.relPath + "`\n";
				const std::string headText = index.readFile ? index.readFile(file.relPath) : std::string();
				for (const ContextFunction& function : file.functions)
				{
					text += "  - `" + function.name + "` " + Where(file.relPath, function.start) + (function.isNew ? ", new" : function.signatureChanged ? ", signature changed" : "") + "\n";
					if (function.signatureChanged)
					{
						// The hunks show the new signature; the old one is named here, so Small knows what the callers were written against.
						const std::string baseSignature = BaseSignature(headText, file.patch, function);
						if (!baseSignature.empty())
							text += "    - signature before: `" + Cell(baseSignature) + "`\n";
					}
					const std::vector<ContextRef> callers = index.callers ? SortedRefs(index.callers(function.name)) : std::vector<ContextRef>();
					for (std::size_t at = 0; at < callers.size() && at < callerLimit; ++at)
						text += "    - called from `" + callers[at].name + "` " + Where(callers[at].relPath, callers[at].line) + "\n";
					if (callers.size() > callerLimit)
						text += "    - and " + std::to_string(callers.size() - callerLimit) + " more callers\n";
					if (callers.empty())
						text += "    - no callers found in the index\n";
					if (index.testsReaching)
						for (const std::string& test : index.testsReaching(function.name))
							tests.insert(test);
				}
			}
			sections.push_back({ "Changed functions and callers", text.empty() ? std::string("None.\n") : text });
		}

		// File outlines from the index, changed functions marked: names and lines when Small, signatures when Large.
		if (index.outline)
		{
			std::string text;
			const std::size_t entryLimit = (large ? 80 : 30);
			for (const ContextChangedFile& file : readable)
			{
				const std::vector<ContextOutlineEntry> entries = index.outline(file.relPath);
				if (entries.empty())
					continue;
				text += "- `" + file.relPath + "`\n";
				std::size_t shown = 0;
				for (const ContextOutlineEntry& entry : entries)
				{
					if (shown >= entryLimit)
						break;
					++shown;
					bool changed = false;
					for (const ContextFunction& function : file.functions)
						changed = changed || (function.name == entry.name || (entry.line == function.start && function.start > 0));
					text += std::string(static_cast<std::size_t>(2 + 2 * entry.depth), ' ') + "- " + entry.kind + " `" + Cell((large && !entry.signature.empty()) ? entry.signature : entry.name) + "` :" + std::to_string(entry.line) + (changed ? " \xE2\x80\x94 changed" : "") + "\n";
				}
				if (entries.size() > shown)
					body.notIncluded.push_back("outline of " + file.relPath + ": " + std::to_string(entries.size() - shown) + " more symbols [budget]");
			}
			if (!text.empty())
				sections.push_back({ "File outlines", cappedPart("file outlines", text, 12000) + "\n" });
		}

		// Includes and included-by of every changed file, names only, capped.
		if (index.includesOf || index.includedBy)
		{
			std::string text;
			const std::size_t nameLimit = (large ? 12 : 5);
			const auto listed = [&](const char* label, const std::vector<std::string>& names)
			{
				std::vector<std::string> visible;
				for (const std::string& name : names)
					if (!LooksLikeSecretFile(name))
						visible.push_back(name);
				if (visible.empty())
					return std::string();
				std::string line = std::string("  - ") + label + ": ";
				for (std::size_t at = 0; at < visible.size() && at < nameLimit; ++at)
					line += (at == 0 ? "`" : ", `") + visible[at] + "`";
				if (visible.size() > nameLimit)
					line += " and " + std::to_string(visible.size() - nameLimit) + " more";
				return line + "\n";
			};
			for (const ContextChangedFile& file : readable)
			{
				const std::string includes = (index.includesOf ? listed("includes", index.includesOf(file.relPath)) : std::string());
				const std::string includedBy = (index.includedBy ? listed("included by", index.includedBy(file.relPath)) : std::string());
				if (!includes.empty() || !includedBy.empty())
					text += "- `" + file.relPath + "`\n" + includes + includedBy;
			}
			if (!text.empty())
				sections.push_back({ "Includes", cappedPart("includes", text, 6000) + "\n" });
		}

		// Fixed sections measured first, so the diff gets what is left of the budget.
		std::string fixed;
		for (const Section& section : sections)
			fixed += section.text;
		fixed += input.rules + input.checks + input.analysers + input.notes;
		int remaining = (std::max)(budgetTokens - EstimateTokens(fixed) - 400, 600);

		// Diff: hunks, each under the changed function it falls in.
		std::string diff;
		for (const ContextChangedFile& file : readable)
		{
			std::string fileText = "### " + file.relPath + " (+" + std::to_string(file.added) + " -" + std::to_string(file.removed) + ")\n\n";
			const std::vector<Hunk> hunks = HunksOf(file.patch);
			if (hunks.empty())
				fileText += "(no textual diff)\n\n";
			for (const Hunk& hunk : hunks)
			{
				std::string in;
				for (const ContextFunction& function : file.functions)
					if (function.start <= hunk.newEnd && (function.end == 0 ? function.start : function.end) >= hunk.newStart)
					{
						in = function.name;
						break;
					}
				fileText += (in.empty() ? std::string("Outside any function:") : "In `" + in + "`:") + "\n\n```diff\n" + CapText(hunk.text, 12000) + (hunk.text.empty() || hunk.text.back() != '\n' ? "\n" : "") + "```\n\n";
			}
			const int cost = EstimateTokens(fileText);
			if (cost > remaining && !diff.empty())
			{
				body.notIncluded.push_back("diff of " + file.relPath + " [budget]");
				continue;
			}
			remaining -= cost;
			diff += fileText;
		}
		std::string wholeFunctions;
		std::string calleeBodies;
		std::string testBodies;
		if (large && remaining > 400 && !readable.empty())
		{
			PrContext gathered = GatherContext(readable, index, ContextDepth::Full, remaining);
			for (const ContextItem& item : gathered.items)
			{
				if (!item.included)
				{
					if (item.group == ContextGroup::CalleeBody || item.group == ContextGroup::Test)
						body.notIncluded.push_back(item.title + " " + Where(item.relPath, item.line) + " [budget]");
					continue;
				}
				const std::string entry = "#### " + item.title + " \xE2\x80\x94 " + Where(item.relPath, item.line) + "\n\n" + item.text + (item.text.empty() || item.text.back() != '\n' ? "\n" : "") + "\n";
				if (item.group == ContextGroup::Changed)
				{
					// Both sides of a changed function (the base body, then the body after) go in while the budget lasts; one that does not fit is named.
					const int cost = EstimateTokens(entry);
					if (cost > remaining && !wholeFunctions.empty())
					{
						body.notIncluded.push_back("before and after of " + item.title + " " + Where(item.relPath, item.line) + " [budget]");
						continue;
					}
					remaining -= cost;
					wholeFunctions += entry;
				}
				else if (item.group == ContextGroup::CalleeBody)
					calleeBodies += entry;
				else if (item.group == ContextGroup::Test)
					testBodies += entry;
			}
		}
		else if (!large)
			body.notIncluded.push_back("whole changed functions, callee bodies and the tests' code [Small]");
		if (!wholeFunctions.empty())
			diff += "### Whole changed functions\n\n" + wholeFunctions;
		if (!calleeBodies.empty())
			diff += "### Callee bodies\n\n" + calleeBodies;
		// Large: the changed files as they are after the change, while the budget lasts; the rest are named.
		if (large)
		{
			std::string wholeFiles;
			for (const ContextChangedFile& file : readable)
			{
				const std::string content = (index.readFile ? index.readFile(file.relPath) : std::string());
				if (content.empty())
					continue;
				const std::string entry = "#### " + file.relPath + "\n\n```\n" + content + (content.back() != '\n' ? "\n" : "") + "```\n\n";
				const int cost = EstimateTokens(entry);
				if (cost > remaining)
				{
					body.notIncluded.push_back("whole file " + file.relPath + " [budget]");
					continue;
				}
				remaining -= cost;
				wholeFiles += entry;
			}
			if (!wholeFiles.empty())
				diff += "### Whole changed files (after the change)\n\n" + wholeFiles;
		}
		sections.push_back({ "Diff", diff.empty() ? std::string("No diff.\n") : diff });

		// Tests reaching the change
		{
			std::string text;
			for (const std::string& test : tests)
				text += "- `" + test + "`\n";
			if (text.empty())
				text = "No test reaches the changed functions in the index.\n";
			if (!testBodies.empty())
				text += "\n" + testBodies;
			sections.push_back({ "Tests reaching the change", text });
		}

		// Test goal: which changed functions no test reaches, and the cases to write for them.
		if (goal == AgentGoal::Test)
		{
			std::string missing;
			std::string cases;
			for (const ContextChangedFile& file : readable)
				for (const ContextFunction& function : file.functions)
				{
					const bool reached = (index.testsReaching && !index.testsReaching(function.name).empty());
					const std::string where = "`" + function.name + "` (" + Where(file.relPath, function.start) + ")";
					missing += "- " + where + (reached ? ": reached by a test" : ": no test reaches it") + (function.isNew ? " [new]" : "") + "\n";
					if (!reached)
						cases += "- " + where + ": the changed path with a normal input; each changed condition at and next to its boundary; the failure path; the unchanged behaviour a caller relies on.\n";
				}
			sections.push_back({ "Missing tests per changed function", missing.empty() ? std::string("No changed functions found.\n") : missing });
			sections.push_back({ "Suggested test cases", cases.empty() ? std::string("Every changed function is reached by a test; check that the changed lines are asserted.\n") : cases });
		}

		// Team rules and check findings
		{
			std::string text;
			if (!Trimmed(input.rules).empty())
				text += "Team rules:\n\n" + cappedPart("team rules", input.rules, 12000) + "\n\n";
			text += Trimmed(input.checks).empty() ? std::string("Checks on the changed lines: nothing found.\n") : "Checks on the changed lines:\n\n" + cappedPart("check findings", input.checks, 8000) + "\n";
			sections.push_back({ "Team rules and check findings", text });
		}

		// What the analysers (MSVC, clang-tidy, cppcheck) found in the last Tests run, only when there is something
		if (!Trimmed(input.analysers).empty())
			sections.push_back({ "Analyser findings", cappedPart("analyser findings", input.analysers, 4000) + "\n" });

		// Your notes
		sections.push_back({ "Your notes", Trimmed(input.notes).empty() ? std::string("(none)\n") : cappedPart("your notes", input.notes, 6000) + "\n" });

		std::string text = "## Contents\n\n";
		for (std::size_t at = 0; at < sections.size(); ++at)
			text += "- C" + std::to_string(at + 1) + " " + sections[at].title + "\n";
		for (std::size_t at = 0; at < sections.size(); ++at)
		{
			std::string sectionText = sections[at].text;
			while (!sectionText.empty() && sectionText.back() == '\n')
				sectionText.pop_back();
			text += "\n## C" + std::to_string(at + 1) + " " + sections[at].title + "\n\n" + sectionText + "\n";
		}
		if (!body.notIncluded.empty())
		{
			text += "\n## Not included (budget)\n\n";
			for (const std::string& line : body.notIncluded)
				text += "- " + line + "\n";
		}
		body.markdown = text;
		return body;
	}
}
