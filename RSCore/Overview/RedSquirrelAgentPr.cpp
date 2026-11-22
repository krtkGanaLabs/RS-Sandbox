#include "RedSquirrelAgentPr.h"

#include <algorithm>
#include <map>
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

		// The new-side line numbers a unified diff of one file adds or changes (its '+' lines).
		std::set<int> AddedLines(const std::string& patch)
		{
			std::set<int> added;
			int newLine = 0;
			bool inHunk = false;
			std::size_t position = 0;
			while (position < patch.size())
			{
				std::size_t end = patch.find('\n', position);
				if (end == std::string::npos)
					end = patch.size();
				const std::string line = patch.substr(position, end - position);
				position = end + 1;
				if (line.rfind("diff --git", 0) == 0)
					inHunk = false;
				else if (line.rfind("@@", 0) == 0)
				{
					const std::size_t plus = line.find('+');
					newLine = (plus != std::string::npos ? std::atoi(line.c_str() + plus + 1) : 0);
					inHunk = true;
				}
				else if (inHunk && !line.empty() && line[0] == '+')
					added.insert(newLine++);
				else if (inHunk && (line.empty() || (line[0] != '-' && line[0] != '\\')))
					++newLine;   // a context line
			}
			return added;
		}

		std::vector<std::string> LinesOfText(const std::string& text)
		{
			std::vector<std::string> lines;
			std::size_t position = 0;
			while (position < text.size())
			{
				std::size_t end = text.find('\n', position);
				if (end == std::string::npos)
					end = text.size();
				std::string line = text.substr(position, end - position);
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(line);
				position = end + 1;
			}
			return lines;
		}

		const char* const kCallerUpdated = "updated in this PR";
		const char* const kCallerNotUpdated = "not updated";
		const char* const kCallerUnknown = "unknown";

		// Whether the change wrote the line of a call: "updated in this PR" when that line is one of the change's added lines, "not updated"
		// when it is not (its file is not in the change, or the line was left as it was), "unknown" when the line cannot be read (a secret
		// file, a file or line the index and the branch no longer agree on).
		const char* CallerFlag(const ContextRef& caller, const std::vector<std::string>& callerFileLines, const std::map<std::string, std::set<int>>& addedByFile)
		{
			if (caller.line < 1 || caller.line > static_cast<int>(callerFileLines.size()))
				return kCallerUnknown;
			const auto added = addedByFile.find(caller.relPath);
			return ((added != addedByFile.end() && added->second.count(caller.line) > 0) ? kCallerUpdated : kCallerNotUpdated);
		}

		// Whether a line of source names a function (as a whole word: a call, or the function handed over as a value).
		bool MentionsName(const std::string& line, const std::string& name)
		{
			const auto isWord = [](char letter) { return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_'); };
			for (std::size_t at = line.find(name); at != std::string::npos; at = line.find(name, at + 1))
				if ((at == 0 || !isWord(line[at - 1])) && (at + name.size() >= line.size() || !isWord(line[at + name.size()])))
					return true;
			return false;
		}

		// The line of the call. The index gives a line inside the calling function; when that line does not name the called function (the
		// opening brace, a declaration line, a line that moved since the index was made) the call is looked for on the lines after it, as far as
		// kCallSearchLines. 0 when no line names it: the index and the branch no longer agree.
		const int kCallSearchLines = 40;
		int CallLine(const ContextRef& caller, const std::string& calledFunction, const std::vector<std::string>& callerFileLines)
		{
			if (caller.line < 1 || caller.line > static_cast<int>(callerFileLines.size()))
				return 0;
			const std::size_t scope = calledFunction.rfind("::");
			const std::string shortName = (scope == std::string::npos ? calledFunction : calledFunction.substr(scope + 2));
			const int last = (std::min)(caller.line + kCallSearchLines, static_cast<int>(callerFileLines.size()));
			for (int number = caller.line; number <= last; ++number)
				if (MentionsName(callerFileLines[static_cast<std::size_t>(number - 1)], shortName))
					return number;
			return 0;
		}

		// One line of source for a list item: trimmed, no backticks, cut when long.
		std::string CodeInline(const std::string& line)
		{
			std::string text = CapText(Trimmed(line), 160);
			std::replace(text.begin(), text.end(), '`', '\'');
			return text;
		}

		// A caller, its call line (and two lines each side in Large) and whether the change updated that line.
		std::string CallerRows(const ContextRef& caller, const char* flag, const std::vector<std::string>& callerFileLines, bool large)
		{
			std::string text = "    - called from `" + caller.name + "` " + Where(caller.relPath, caller.line) + " \xE2\x80\x94 " + flag + "\n";
			if (flag == kCallerUnknown || caller.line < 1 || caller.line > static_cast<int>(callerFileLines.size()))
				return text;
			if (!large)
			{
				const std::string code = CodeInline(callerFileLines[static_cast<std::size_t>(caller.line - 1)]);
				return (code.empty() ? text : text + "      `" + code + "`\n");
			}
			const int first = (std::max)(caller.line - 2, 1);
			const int last = (std::min)(caller.line + 2, static_cast<int>(callerFileLines.size()));
			text += "      ```cpp\n";
			for (int number = first; number <= last; ++number)
			{
				std::string code = callerFileLines[static_cast<std::size_t>(number - 1)];
				while (!code.empty() && std::isspace(static_cast<unsigned char>(code.back())) != 0)
					code.pop_back();
				for (std::size_t fence = code.find("```"); fence != std::string::npos; fence = code.find("```", fence))
					code.replace(fence, 3, "'''");
				text += std::string("      ") + (number == caller.line ? "> " : "  ") + std::to_string(number) + " |" + (code.empty() ? std::string() : " " + code) + "\n";
			}
			return (text + "      ```\n");
		}

		// "`A` file:12, `B` file:3 and 2 more"
		std::string NamedCallers(const std::vector<std::string>& references, std::size_t limit)
		{
			std::string text;
			for (std::size_t at = 0; at < references.size() && at < limit; ++at)
				text += (at == 0 ? "" : ", ") + references[at];
			if (references.size() > limit)
				text += " and " + std::to_string(references.size() - limit) + " more";
			return text;
		}

		// The one-line finding at the top of the callers section for a function whose signature changed.
		std::string SignatureFinding(const std::string& functionName, std::size_t callerCount, const std::vector<std::string>& notUpdated, const std::vector<std::string>& unknown)
		{
			std::string text = "Signature changed (`" + functionName + "`); ";
			if (callerCount == 0)
				return (text + "no callers found in the index, so nothing to check.");
			if (notUpdated.empty() && unknown.empty())
				return (text + (callerCount == 1 ? std::string("its only caller is updated in this PR.") : "all " + std::to_string(callerCount) + " callers updated in this PR."));
			text += std::to_string(notUpdated.size()) + " of " + std::to_string(callerCount) + " callers not updated" + (notUpdated.empty() ? std::string() : ": " + NamedCallers(notUpdated, 6)) + ".";
			if (!unknown.empty())
				text += " " + std::to_string(unknown.size()) + " could not be checked: " + NamedCallers(unknown, 6) + ".";
			return text;
		}

		bool WordAt(const std::string& text, std::size_t at, std::size_t length)
		{
			const auto isWordCharacter = [](char letter) { return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_'); };
			return ((at == 0 || !isWordCharacter(text[at - 1])) && (at + length >= text.size() || !isWordCharacter(text[at + length])));
		}

		bool ContainsWord(const std::string& text, const std::string& word)
		{
			for (std::size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1))
				if (WordAt(text, at, word.size()))
					return true;
			return false;
		}

		// True when the line has `name` followed by an opening parenthesis: a declaration, a definition or a call of that function.
		bool HasFunctionShape(const std::string& line, const std::string& name)
		{
			for (std::size_t at = line.find(name); at != std::string::npos; at = line.find(name, at + 1))
			{
				if (!WordAt(line, at, name.size()))
					continue;
				std::size_t after = at + name.size();
				while (after < line.size() && line[after] == ' ')
					++after;
				if (after < line.size() && line[after] == '(')
					return true;
			}
			return false;
		}

		// The function that starts at `line` (1-based): its lines up to the closing brace, at most `most` lines.
		std::string BodyFrom(const std::vector<std::string>& lines, int line, int most)
		{
			std::string text;
			int depth = 0;
			bool opened = false;
			for (int number = line; number >= 1 && number <= static_cast<int>(lines.size()) && number < line + most; ++number)
			{
				const std::string& current = lines[static_cast<std::size_t>(number - 1)];
				text += current + "\n";
				for (const char letter : current)
				{
					depth += (letter == '{' ? 1 : letter == '}' ? -1 : 0);
					opened = opened || (letter == '{');
				}
				if (opened && depth <= 0)
					break;
			}
			return text;
		}

		std::string ArgumentsText(const std::vector<int>& counts)
		{
			std::string text;
			for (std::size_t at = 0; at < counts.size(); ++at)
				if (at == 0 || counts[at] != counts[at - 1])
					text += (text.empty() ? "" : "/") + std::to_string(counts[at]);
			return (text + (text == "1" ? " argument" : " arguments"));
		}

		bool FitsParameters(int arguments, const ParameterRange& range)
		{
			return (range.callable && arguments >= range.fewest && (range.most < 0 || arguments <= range.most));
		}

		bool IsSourcePath(const std::string& relPath)
		{
			for (const char* extension : { ".cpp", ".cc", ".cxx", ".c", ".h", ".hpp", ".hh", ".hxx", ".inl" })
			{
				const std::string text = extension;
				if (relPath.size() > text.size() && relPath.compare(relPath.size() - text.size(), text.size(), text) == 0)
					return true;
			}
			return false;
		}

		std::string ShortNameOf(const std::string& name)
		{
			const std::size_t at = name.rfind("::");
			return (at == std::string::npos ? name : name.substr(at + 2));
		}

		// A name that looks declared in this code base: PascalCase (types, functions, enumerators, macros), kConstant, m_member or member_.
		bool LooksLikeDeclaredName(const std::string& name)
		{
			if (name.size() < 3)
				return false;
			const bool pascal = (std::isupper(static_cast<unsigned char>(name[0])) != 0 && name.size() >= 4);
			const bool constant = (name[0] == 'k' && std::isupper(static_cast<unsigned char>(name[1])) != 0);
			const bool member = (name.rfind("m_", 0) == 0 || name.back() == '_');
			return (pascal || constant || member);
		}

		std::vector<std::string> WordsOf(const std::string& line)
		{
			std::vector<std::string> words;
			std::string word;
			const auto flush = [&]
			{
				if (!word.empty() && std::isdigit(static_cast<unsigned char>(word[0])) == 0)
					words.push_back(word);
				word.clear();
			};
			for (const char letter : line)
				if (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_')
					word.push_back(letter);
				else
					flush();
			flush();
			return words;
		}

		// The names a file's change took out: words on its removed lines that look like a declared name (a function, constant, member or type),
		// that no added line of the file writes again and that the file no longer has after the change. Comment lines do not count.
		std::vector<std::string> RemovedNames(const std::string& patch, const std::string& headText)
		{
			std::set<std::string> removed;
			std::set<std::string> written;
			bool inHunk = false;
			std::size_t position = 0;
			while (position < patch.size())
			{
				std::size_t end = patch.find('\n', position);
				if (end == std::string::npos)
					end = patch.size();
				std::string line = patch.substr(position, end - position);
				position = end + 1;
				if (line.rfind("diff --git", 0) == 0)
					inHunk = false;
				else if (line.rfind("@@", 0) == 0)
					inHunk = true;
				if (!inHunk || line.empty() || (line[0] != '-' && line[0] != '+'))
					continue;
				const bool isRemoved = (line[0] == '-');
				line = line.substr(1);
				const std::string code = Trimmed(line.substr(0, line.find("//")));
				if (code.empty() || code[0] == '*' || code.rfind("/*", 0) == 0)
					continue;
				for (const std::string& word : WordsOf(code))
				{
					if (!isRemoved)
						written.insert(word);
					else if (LooksLikeDeclaredName(word))
						removed.insert(word);
				}
			}
			std::vector<std::string> names;
			for (const std::string& name : removed)
				if (written.count(name) == 0 && !ContainsWord(headText, name))
					names.push_back(name);
			return names;
		}

		// The header that goes with a source file: same folder and name, .h, .hpp, .hh or .hxx, the first one the branch has. Empty when there is none.
		std::string HeaderOf(const std::string& sourcePath, const std::function<std::string(const std::string&)>& readFile)
		{
			const std::size_t dot = sourcePath.rfind('.');
			const std::size_t slash = sourcePath.find_last_of("/\\");
			if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || !readFile)
				return std::string();
			const std::string extension = sourcePath.substr(dot);
			if (extension != ".cpp" && extension != ".cc" && extension != ".cxx" && extension != ".c")
				return std::string();
			for (const char* headerExtension : { ".h", ".hpp", ".hh", ".hxx" })
			{
				const std::string candidate = sourcePath.substr(0, dot) + headerExtension;
				if (!readFile(candidate).empty())
					return candidate;
			}
			return std::string();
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

		std::map<std::string, std::set<int>> addedByFile;   // the lines the change wrote, by file
		for (const ContextChangedFile& file : files)
			addedByFile[file.relPath] = AddedLines(file.patch);
		std::map<std::string, std::vector<std::string>> linesByFile;   // a file of the branch, read once
		const auto linesOfFile = [&](const std::string& relPath) -> const std::vector<std::string>&
		{
			auto found = linesByFile.find(relPath);
			if (found == linesByFile.end())
				found = linesByFile.emplace(relPath, LinesOfText(index.readFile ? index.readFile(relPath) : std::string())).first;
			return found->second;
		};

		std::vector<std::string> signatureFacts;   // the lines of the Facts section, by kind, in the order they are shown
		std::vector<std::string> callerFacts;
		std::vector<std::string> headerFacts;
		std::vector<std::string> untestedFacts;
		std::vector<std::string> removedFacts;
		int changedFunctions = 0;
		int newFunctions = 0;
		int signatureChanges = 0;

		// Names the change removed, and the code that still mentions them (shown at the end of the callers section)
		std::string removedNamesText;
		{
			struct RemovedName
			{
				std::string name;
				std::string fromFile;
			};
			std::vector<RemovedName> removedNames;
			std::set<std::string> seenNames;
			for (const ContextChangedFile& file : readable)
			{
				if (!IsSourcePath(file.relPath))
					continue;
				for (const std::string& name : RemovedNames(file.patch, index.readFile ? index.readFile(file.relPath) : std::string()))
					if (seenNames.insert(name).second)
						removedNames.push_back({ name, file.relPath });
			}
			std::sort(removedNames.begin(), removedNames.end(), [](const RemovedName& left, const RemovedName& right) { return left.name < right.name; });
			const std::size_t nameLimit = 12;
			if (removedNames.size() > nameLimit)
			{
				body.notIncluded.push_back(std::to_string(removedNames.size() - nameLimit) + " more removed names not searched for [budget]");
				removedNames.resize(nameLimit);
			}
			if (!removedNames.empty() && !index.referenceFiles)
				body.notIncluded.push_back("where the " + std::to_string(removedNames.size()) + " removed names are still referenced [the index gave no file list]");
			else if (!removedNames.empty())
			{
				std::vector<std::string> paths = index.referenceFiles();
				std::sort(paths.begin(), paths.end());
				paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
				const std::size_t scanLimit = 3000;
				std::map<std::string, std::vector<std::string>> hits;     // by name: "file:line `code`" in file order
				std::map<std::string, std::vector<std::string>> places;   // by name: "file:line" alone
				std::size_t scanned = 0;
				for (const std::string& path : paths)
				{
					if (scanned >= scanLimit)
						break;
					const std::vector<std::string>& lines = linesOfFile(path);
					if (lines.empty())
						continue;
					++scanned;
					const auto added = addedByFile.find(path);
					for (std::size_t at = 0; at < lines.size(); ++at)
						for (const RemovedName& removed : removedNames)
							if (ContainsWord(lines[at], removed.name))
							{
								places[removed.name].push_back(Where(path, static_cast<int>(at) + 1));
								hits[removed.name].push_back(Where(path, static_cast<int>(at) + 1) + " `" + CodeInline(lines[at]) + "`"
									+ ((added != addedByFile.end() && added->second.count(static_cast<int>(at) + 1) > 0) ? " (added in this PR)" : ""));
							}
					if (path != paths.back() && scanned == scanLimit)
						body.notIncluded.push_back("search for the removed names stopped after " + std::to_string(scanLimit) + " of " + std::to_string(paths.size()) + " files [budget]");
				}
				std::string text;
				for (const RemovedName& removed : removedNames)
				{
					const std::vector<std::string>& found = hits[removed.name];
					if (!found.empty())
						removedFacts.push_back("`" + removed.name + "` removed from `" + removed.fromFile + "` but still referenced at " + NamedCallers(places[removed.name], 3) + ".");
					text += "- `" + removed.name + "` removed from `" + removed.fromFile + "`; ";
					if (found.empty())
						text += "no remaining reference in the " + std::to_string(scanned) + " files searched\n";
					else
					{
						text += "still referenced in " + std::to_string(found.size()) + (found.size() == 1 ? " place" : " places") + ":\n";
						for (std::size_t at = 0; at < found.size() && at < 6; ++at)
							text += "  - " + found[at] + "\n";
						if (found.size() > 6)
							text += "  - and " + std::to_string(found.size() - 6) + " more\n";
					}
				}
				removedNamesText = text;
			}
		}

		// Changed functions and callers
		std::set<std::string> tests;
		std::map<std::string, std::string> testPlaces;                // by test: "file:line", when the index knows it
		std::map<std::string, std::vector<std::string>> testNotes;   // by test: one line per changed function it reaches, how it calls it
		{
			std::string text;
			std::string signatureFindings;
			const std::size_t callerLimit = large ? 12 : 3;
			for (const ContextChangedFile& file : readable)
			{
				text += "- `" + file.relPath + "`\n";
				const std::string headText = index.readFile ? index.readFile(file.relPath) : std::string();
				const std::string headerPath = HeaderOf(file.relPath, index.readFile);   // the declarations of a source file's functions are in its header
				for (const ContextFunction& function : file.functions)
				{
					text += "  - `" + function.name + "` " + Where(file.relPath, function.start) + (function.isNew ? ", new" : function.signatureChanged ? ", signature changed" : "") + "\n";
					++changedFunctions;
					newFunctions += (function.isNew ? 1 : 0);
					signatureChanges += (function.signatureChanged ? 1 : 0);
					if (function.signatureChanged)
					{
						// The hunks show the new signature; the old one is named here, so Small knows what the callers were written against.
						const std::string baseSignature = BaseSignature(headText, file.patch, function);
						if (!baseSignature.empty())
							text += "    - signature before: `" + Cell(baseSignature) + "`\n";
						signatureFacts.push_back("`" + function.name + "` signature changed, " + Where(file.relPath, function.start) + ": "
							+ (baseSignature.empty() ? std::string("`" + Cell(SignatureAt(headText, function.start)) + "` now") : "`" + Cell(baseSignature) + "` \xE2\x86\x92 `" + Cell(SignatureAt(headText, function.start)) + "`") + ".");
					}
					std::vector<ContextRef> callers = index.callers ? SortedRefs(index.callers(function.name)) : std::vector<ContextRef>();
					std::vector<std::string> notUpdated;     // "`name` file:line" of each caller the change left as it was
					std::vector<std::string> unknownCallers;   // and of each whose line could not be read
					for (std::size_t at = 0; at < callers.size(); ++at)
					{
						const std::vector<std::string>& callerFileLines = linesOfFile(callers[at].relPath);
						const int callLine = CallLine(callers[at], function.name, callerFileLines);
						if (callLine > 0)
							callers[at].line = callLine;
						const char* flag = (callLine > 0 ? CallerFlag(callers[at], callerFileLines, addedByFile) : kCallerUnknown);
						const std::string reference = "`" + callers[at].name + "` " + Where(callers[at].relPath, callers[at].line);
						if (flag == kCallerNotUpdated)
							notUpdated.push_back(reference);
						else if (flag == kCallerUnknown)
							unknownCallers.push_back(reference);
						if (at < callerLimit)
							text += CallerRows(callers[at], flag, callerFileLines, large);
					}
					if (function.signatureChanged)
					{
						signatureFindings += SignatureFinding(function.name, callers.size(), notUpdated, unknownCallers) + "\n";
						if (callers.empty())
							callerFacts.push_back("`" + function.name + "` has no callers in the index, so no call was checked.");
						else if (notUpdated.empty() && unknownCallers.empty())
							callerFacts.push_back("`" + function.name + "`: all " + std::to_string(callers.size()) + " callers are updated in this PR.");
						else
							callerFacts.push_back("`" + function.name + "`: " + std::to_string(notUpdated.size()) + " of " + std::to_string(callers.size()) + " callers not updated"
								+ (notUpdated.empty() ? std::string() : ": " + NamedCallers(notUpdated, 3)) + (unknownCallers.empty() ? std::string() : "; not checkable: " + NamedCallers(unknownCallers, 2)) + ".");
					}
					if (callers.size() > callerLimit)
						text += "    - and " + std::to_string(callers.size() - callerLimit) + " more callers\n";
					if (callers.empty())
						text += "    - no callers found in the index\n";
					if (!headerPath.empty())
					{
						// The declaration in the header, next to the change in the source file: changed with it, or left as it was.
						const std::vector<std::string>& headerLines = linesOfFile(headerPath);
						const auto headerAdded = addedByFile.find(headerPath);
						std::vector<std::string> staleDeclarations;
						int declarations = 0;
						for (int number = 1; number <= static_cast<int>(headerLines.size()) && declarations < 3; ++number)
						{
							const std::string& headerLine = headerLines[static_cast<std::size_t>(number - 1)];
							if (Trimmed(headerLine).rfind("//", 0) == 0 || !HasFunctionShape(headerLine, ShortNameOf(function.name)))
								continue;
							++declarations;
							const bool lineChanged = (headerAdded != addedByFile.end() && headerAdded->second.count(number) > 0);
							const std::string status = (lineChanged ? "changed in this PR" : headerAdded != addedByFile.end() ? "this line unchanged, the header has other changes in this PR" : "not changed in this PR");
							text += "    - declared in `" + Where(headerPath, number) + "` `" + CodeInline(headerLine) + "` \xE2\x80\x94 " + status + "\n";
							if (!lineChanged)
								staleDeclarations.push_back("`" + Where(headerPath, number) + "` `" + CodeInline(headerLine) + "`");
							else if (large)
								for (const ContextChangedFile& headerFile : files)
									if (headerFile.relPath == headerPath)
										for (const Hunk& hunk : HunksOf(headerFile.patch))
											if (hunk.newStart <= number && number <= hunk.newEnd)
											{
												text += "      ```diff\n";
												for (const std::string& hunkLine : LinesOfText(CapText(hunk.text, 3000)))
													text += "      " + hunkLine + "\n";
												text += "      ```\n";
											}
						}
						if (function.signatureChanged && !staleDeclarations.empty())
							headerFacts.push_back("`" + function.name + "` header declaration not updated: " + NamedCallers(staleDeclarations, 2) + ".");
						if (function.signatureChanged && !staleDeclarations.empty())
							signatureFindings += "Declaration not updated (`" + function.name + "`): " + NamedCallers(staleDeclarations, 3) + " " + (staleDeclarations.size() == 1 ? "is" : "are") + " unchanged in this PR.\n";
					}
					if (index.testsReaching && index.testsReaching(function.name).empty())
						untestedFacts.push_back("No test reaches `" + function.name + "` " + Where(file.relPath, function.start) + ".");
					if (index.testsReaching)
						for (const std::string& test : index.testsReaching(function.name))
						{
							tests.insert(test);
							// How the test calls the function: with the signature it has now or the one it had before, from the test's own code.
							const std::string label = "`" + function.name + "`: ";
							const std::optional<ContextSymbol> found = (index.locate ? index.locate(test) : std::nullopt);
							const std::vector<std::string> noLines;
							const std::vector<std::string>& testLines = (found ? linesOfFile(found->relPath) : noLines);
							if (!found || testLines.empty())
							{
								testNotes[test].push_back(label + "the test's code is not in the index, so how it calls this function is not known");
								continue;
							}
							testPlaces[test] = Where(found->relPath, found->line);
							const std::string shortName = ShortNameOf(function.name);
							const std::string testBody = BodyFrom(testLines, found->line, 80);
							const std::vector<int> argumentCounts = CallArgumentCountsIn(testBody, shortName);
							if (argumentCounts.empty())
							{
								testNotes[test].push_back(label + "reaches it through other code; the test body has no direct call");
								continue;
							}
							int callLine = found->line;
							for (int number = found->line; number < found->line + 80 && number <= static_cast<int>(testLines.size()); ++number)
								if (HasFunctionShape(testLines[static_cast<std::size_t>(number - 1)], shortName))
								{
									callLine = number;
									break;
								}
							const std::string callText = " (" + ArgumentsText(argumentCounts) + ", " + Where(found->relPath, callLine) + ")";
							if (!function.signatureChanged)
							{
								testNotes[test].push_back(label + "calls it directly" + callText);
								continue;
							}
							const ParameterRange nowRange = ParametersOfDeclaration(SignatureAt(headText, function.start), shortName);
							const ParameterRange beforeRange = ParametersOfDeclaration(BaseSignature(headText, file.patch, function), shortName);
							bool newOnly = false, oldOnly = false, both = false, neither = false;
							for (const int count : argumentCounts)
							{
								const bool fitsNow = FitsParameters(count, nowRange);
								const bool fitsBefore = FitsParameters(count, beforeRange);
								newOnly = newOnly || (fitsNow && !fitsBefore);
								oldOnly = oldOnly || (!fitsNow && fitsBefore);
								both = both || (fitsNow && fitsBefore);
								neither = neither || (!fitsNow && !fitsBefore);
							}
							const char* verdict = ((newOnly && oldOnly) ? "calls both the old and the new signature"
								: oldOnly ? "calls the OLD signature"
								: newOnly ? "calls the new signature"
								: both ? "its call fits the old and the new signature"
								: neither ? "its call fits neither signature"
								: "calls it");
							testNotes[test].push_back(label + verdict + callText);
						}
				}
			}
			std::string callersText = (text.empty() ? std::string("None.\n") : (signatureFindings.empty() || !large ? text : signatureFindings + "\n" + text));   // Small has the same lines under Facts
			if (!removedNamesText.empty())
				callersText += "\nRemoved by this change, and what still mentions it:\n\n" + removedNamesText;
			sections.push_back({ "Changed functions and callers", callersText });
		}

		// Facts, computed from the diff, the index and the branch's files: in front of the numbered sections, so a reader who stops early still has them.
		std::string factsText;
		if (!readable.empty())
		{
			std::vector<std::string> facts;
			facts.push_back(std::to_string(readable.size()) + " file" + (readable.size() == 1 ? "" : "s") + " read" + (files.size() > readable.size() ? ", " + std::to_string(files.size() - readable.size()) + " secret by name not read" : std::string())
				+ "; " + std::to_string(changedFunctions) + " changed function" + (changedFunctions == 1 ? "" : "s") + " (" + std::to_string(newFunctions) + " new, " + std::to_string(signatureChanges) + " with a changed signature).");
			const auto addFacts = [&](const std::vector<std::string>& more, std::size_t most)
			{
				for (std::size_t at = 0; at < more.size() && at < most; ++at)
					facts.push_back(more[at]);
			};
			addFacts(signatureFacts, 3);
			addFacts(callerFacts, 3);
			addFacts(headerFacts, 2);
			addFacts(removedFacts, 3);
			// A test that calls the old signature, or neither, comes before the ones that follow the change.
			std::vector<std::string> testFacts;
			for (const std::string& test : tests)
			{
				const auto place = testPlaces.find(test);
				const std::string where = (place == testPlaces.end() ? std::string() : " " + place->second);
				const std::string testFile = (place == testPlaces.end() ? std::string() : place->second.substr(0, place->second.rfind(':')));
				const std::string fileStatus = (place == testPlaces.end() ? std::string() : (addedByFile.count(testFile) > 0 ? "; its file is changed in this PR" : "; its file is not part of this PR"));
				for (const std::string& note : testNotes[test])
				{
					const std::string fact = "Test `" + test + "`" + where + " \xE2\x80\x94 " + note + fileStatus + ".";
					const bool behind = (note.find("OLD signature") != std::string::npos || note.find("fits neither") != std::string::npos || note.find("both the old") != std::string::npos);
					testFacts.insert(behind ? testFacts.begin() : testFacts.end(), fact);
				}
			}
			addFacts(testFacts, 3);
			addFacts(untestedFacts, 2);
			if (facts.size() > 10)
				facts.resize(10);
			factsText = "## Facts (computed)\n\nComputed from the diff, the index and the branch's files; each line names where to check it.\n\n";
			for (const std::string& fact : facts)
				factsText += "- " + fact + "\n";
			factsText += "\n";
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
		std::string fixed = factsText;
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
		{
			body.notIncluded.push_back("whole changed functions and callee bodies [Small]");
			// Small still brings the neighbours of the change while the budget lasts: the other half of a changed header or source (only the
			// matching functions) first, then the first test case that reaches each changed function. What does not fit is named.
			if (!readable.empty())
			{
				const PrContext neighbours = GatherNeighbours(readable, index);
				std::string otherHalves;
				std::string firstTests;
				for (const ContextGroup group : { ContextGroup::Pair, ContextGroup::Test })
					for (const ContextItem& item : neighbours.items)
					{
						if (item.group != group)
							continue;
						const std::string entry = "#### " + item.title + " \xE2\x80\x94 " + Where(item.relPath, item.line) + "\n\n" + item.text + (item.text.empty() || item.text.back() != '\n' ? "\n" : "") + "\n";
						const int cost = EstimateTokens(entry);
						if (cost > remaining)
						{
							body.notIncluded.push_back(item.title + " " + Where(item.relPath, item.line) + " [budget]");
							continue;
						}
						remaining -= cost;
						(group == ContextGroup::Pair ? otherHalves : firstTests) += entry;
					}
				for (const std::string& left : neighbours.leftOut)
					body.notIncluded.push_back(left + " [Small]");
				if (!otherHalves.empty())
					diff += "### Other half of the changed files\n\n" + otherHalves;
				if (!firstTests.empty())
					diff += "### First test case reaching each changed function\n\n" + firstTests;
			}
		}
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
			{
				text += "- `" + test + "`";
				const auto place = testPlaces.find(test);
				if (place != testPlaces.end())
				{
					const std::string testFile = place->second.substr(0, place->second.rfind(':'));
					text += " " + place->second + " \xE2\x80\x94 test file " + (addedByFile.count(testFile) > 0 ? "changed in this PR" : "not part of this PR");
				}
				text += "\n";
				for (const std::string& note : testNotes[test])
					text += "  - " + note + "\n";
			}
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

		std::string text = factsText + "## Contents\n\n";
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
		// What this packet left out, for the Gaps line: the files it never read, then every line of Not included, each with its reason.
		for (const ContextChangedFile& file : files)
			if (LooksLikeSecretFile(file.relPath))
				body.leftOut.push_back("the content of `" + file.relPath + "` [secret file by name, never read]");
		for (const std::string& line : body.notIncluded)
			body.leftOut.push_back(line);
		body.markdown = text;
		return body;
	}
}
