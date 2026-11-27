#include "RedSquirrelPrContext.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPrNodes.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelUserData.h"
#include "tinyxml2.h"

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::string current;
			for (const char letter : text)
			{
				if (letter == '\n')
				{
					if (!current.empty() && current.back() == '\r')
						current.pop_back();
					lines.push_back(current);
					current.clear();
				}
				else
					current.push_back(letter);
			}
			if (!current.empty())
				lines.push_back(current);
			return lines;
		}

		struct Hunk
		{
			int oldStart = 0, oldCount = 0, newStart = 0, newCount = 0;
			std::vector<std::string> lines;   // with their leading ' ', '-' or '+'
		};

		int NumberAt(const std::string& text, std::size_t& at)
		{
			int value = 0;
			while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])))
				value = value * 10 + (text[at++] - '0');
			return value;
		}

		std::vector<Hunk> ParseHunks(const std::string& patch)
		{
			std::vector<Hunk> hunks;
			for (const std::string& line : SplitLines(patch))
			{
				if (line.rfind("@@ -", 0) == 0)
				{
					Hunk hunk;
					std::size_t at = 4;
					hunk.oldStart = NumberAt(line, at);
					hunk.oldCount = 1;
					if (at < line.size() && line[at] == ',')
					{
						++at;
						hunk.oldCount = NumberAt(line, at);
					}
					while (at < line.size() && line[at] != '+')
						++at;
					++at;
					hunk.newStart = NumberAt(line, at);
					hunk.newCount = 1;
					if (at < line.size() && line[at] == ',')
					{
						++at;
						hunk.newCount = NumberAt(line, at);
					}
					hunks.push_back(hunk);
				}
				else if (!hunks.empty() && !line.empty() && (line[0] == ' ' || line[0] == '-' || line[0] == '+'))
					hunks.back().lines.push_back(line);
				else if (!hunks.empty() && line.empty())
					hunks.back().lines.push_back(" ");
			}
			return hunks;
		}

		// How far the old line number is from the new one after the hunks that end before `line` (or start at it, with inclusive).
		int OldOffset(const std::vector<Hunk>& hunks, int line, bool inclusive)
		{
			int offset = 0;
			for (const Hunk& hunk : hunks)
			{
				const int newEnd = hunk.newStart + hunk.newCount - 1;
				if (inclusive ? hunk.newStart <= line : newEnd < line)
					offset = (hunk.oldStart + hunk.oldCount) - (hunk.newStart + hunk.newCount);
			}
			return offset;
		}

		// First line of text from `start` (1-based) to the end of its braces; a declaration ends at its ';'. Capped.
		int BodyEnd(const std::vector<std::string>& lines, int start, int maxLines)
		{
			int depth = 0;
			bool opened = false;
			const int last = (std::min)(static_cast<int>(lines.size()), start + maxLines * 4);
			for (int number = start; number <= last; ++number)
			{
				for (const char letter : lines[static_cast<std::size_t>(number - 1)])
				{
					if (letter == '{')
					{
						++depth;
						opened = true;
					}
					else if (letter == '}')
						--depth;
					else if (letter == ';' && !opened && depth == 0)
						return number;
				}
				if (opened && depth <= 0)
					return number;
			}
			return (std::min)(static_cast<int>(lines.size()), start);
		}

		std::string Slice(const std::vector<std::string>& lines, int first, int last, int maxLines, int* cutAt = nullptr)
		{
			std::string text;
			first = (std::max)(first, 1);
			last = (std::min)(last, static_cast<int>(lines.size()));
			int shown = 0;
			for (int number = first; number <= last; ++number)
			{
				if (++shown > maxLines)
				{
					text += "// ... " + std::to_string(last - number + 1) + " more lines\n";
					if (cutAt)
						*cutAt = number;
					break;
				}
				text += lines[static_cast<std::size_t>(number - 1)] + "\n";
			}
			return text;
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

		// The declaration line(s) at `line`: up to the first '{' or ';', at most three lines.
		std::string Declaration(const std::vector<std::string>& lines, int line)
		{
			std::string text;
			for (int number = line; number < line + 3 && number <= static_cast<int>(lines.size()); ++number)
			{
				const std::string& current = lines[static_cast<std::size_t>(number - 1)];
				const std::size_t stop = current.find_first_of("{;");
				text += (text.empty() ? "" : " ") + Trim(stop == std::string::npos ? current : current.substr(0, stop));
				if (stop != std::string::npos)
					break;
			}
			return Trim(text);
		}

		std::string ShortName(const std::string& name)
		{
			const std::size_t at = name.rfind("::");
			return (at == std::string::npos ? name : name.substr(at + 2));
		}

		std::string Where(const std::string& relPath, int line)
		{
			return (relPath + ":" + std::to_string(line));
		}

		std::string Fence(const std::string& code)
		{
			if (code.find_first_not_of(" \t\r\n") == std::string::npos)
				return std::string("(source not available)\n");   // never an empty block
			return ("```cpp\n" + code + (code.empty() || code.back() != '\n' ? "\n" : "") + "```\n");
		}

		bool IsSourceFile(const std::string& path)
		{
			static const char* const extensions[] = { ".cpp", ".cc", ".cxx", ".c", ".h", ".hpp", ".hh", ".inl" };
			for (const char* extension : extensions)
			{
				const std::string text = extension;
				if (path.size() > text.size() && path.compare(path.size() - text.size(), text.size(), text) == 0)
					return true;
			}
			return false;
		}

		bool HasWord(const std::string& line, const std::string& word, bool callLike)
		{
			for (std::size_t at = line.find(word); at != std::string::npos; at = line.find(word, at + 1))
			{
				const bool startOk = at == 0 || !(std::isalnum(static_cast<unsigned char>(line[at - 1])) || line[at - 1] == '_');
				std::size_t after = at + word.size();
				const bool endOk = after >= line.size() || !(std::isalnum(static_cast<unsigned char>(line[after])) || line[after] == '_');
				if (!startOk || !endOk)
					continue;
				if (!callLike)
					return true;
				while (after < line.size() && line[after] == ' ')
					++after;
				if (after < line.size() && line[after] == '(')
					return true;
			}
			return false;
		}

		std::set<std::string> Identifiers(const std::string& text)
		{
			std::set<std::string> found;
			std::string word;
			const auto flush = [&]
			{
				if (word.size() >= 3 && std::isupper(static_cast<unsigned char>(word[0])))
					found.insert(word);
				word.clear();
			};
			for (const char letter : text)
				if (std::isalnum(static_cast<unsigned char>(letter)) || letter == '_')
					word.push_back(letter);
				else
					flush();
			flush();
			return found;
		}

		// The parts between the parentheses that start at `open`, split on the commas of that level (strings and nested brackets are
		// respected; with `angles`, so are < > of a template). `closed` says whether the closing parenthesis was found.
		std::vector<std::string> ParenthesisParts(const std::string& text, std::size_t open, bool angles, bool& closed)
		{
			std::vector<std::string> parts;
			std::string current;
			int depth = 0;
			closed = false;
			for (std::size_t at = open + 1; at < text.size(); ++at)
			{
				const char letter = text[at];
				if (letter == '"' || letter == '\'')
				{
					current.push_back(letter);
					for (++at; at < text.size() && text[at] != letter; ++at)
					{
						current.push_back(text[at]);
						if (text[at] == '\\' && at + 1 < text.size())
							current.push_back(text[++at]);
					}
					if (at < text.size())
						current.push_back(letter);
					continue;
				}
				if (letter == '(' || letter == '[' || letter == '{' || (angles && letter == '<'))
					++depth;
				else if (letter == ')' && depth == 0)
				{
					closed = true;
					break;
				}
				else if (letter == ')' || letter == ']' || letter == '}' || (angles && letter == '>'))
					depth = (std::max)(depth - 1, 0);
				if (letter == ',' && depth == 0)
				{
					parts.push_back(current);
					current.clear();
					continue;
				}
				current.push_back(letter);
			}
			if (!Trim(current).empty())
				parts.push_back(current);
			return parts;
		}

		bool IsWordAt(const std::string& text, std::size_t at, std::size_t length)
		{
			const auto isWordCharacter = [](char letter) { return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_'); };
			return ((at == 0 || !isWordCharacter(text[at - 1])) && (at + length >= text.size() || !isWordCharacter(text[at + length])));
		}

		ParameterRange ParametersOf(const std::string& declaration, const std::string& shortName)
		{
			ParameterRange range;
			if (shortName.empty())
				return range;
			for (std::size_t at = declaration.find(shortName); at != std::string::npos; at = declaration.find(shortName, at + 1))
			{
				if (!IsWordAt(declaration, at, shortName.size()))
					continue;
				std::size_t after = at + shortName.size();
				while (after < declaration.size() && declaration[after] == ' ')
					++after;
				if (after >= declaration.size() || declaration[after] != '(')
					continue;
				bool closed = false;
				const std::vector<std::string> parts = ParenthesisParts(declaration, after, true, closed);
				range.callable = true;
				range.most = (closed ? 0 : -1);
				for (const std::string& raw : parts)
				{
					const std::string part = Trim(raw);
					if (part == "void" && parts.size() == 1)
						continue;
					if (part == "...")
					{
						range.most = -1;
						continue;
					}
					if (range.most >= 0)
						++range.most;
					if (part.find('=') == std::string::npos)
						++range.fewest;
				}
				return range;
			}
			return range;
		}

		// The number of arguments of each call of `shortName(` in `code`; empty when the code has no such call.
		std::vector<int> CallArgumentCounts(const std::string& code, const std::string& shortName)
		{
			std::vector<int> counts;
			if (shortName.empty())
				return counts;
			for (std::size_t at = code.find(shortName); at != std::string::npos; at = code.find(shortName, at + 1))
			{
				if (!IsWordAt(code, at, shortName.size()))
					continue;
				std::size_t after = at + shortName.size();
				while (after < code.size() && code[after] == ' ')
					++after;
				if (after >= code.size() || code[after] != '(')
					continue;
				bool closed = false;
				const std::vector<std::string> parts = ParenthesisParts(code, after, false, closed);
				if (closed)
					counts.push_back(static_cast<int>(parts.size()));
			}
			return counts;
		}

		bool IsTypeKind(const std::string& kind)
		{
			return (kind == "class" || kind == "struct" || kind == "enum" || kind == "union" || kind == "namespace" || kind == "typedef" || kind == "alias" || kind == "type");
		}

		// True when the declaration at `line` ends in ';' before any '{': a prototype, whose body is somewhere else.
		bool IsPrototype(const std::vector<std::string>& lines, int line)
		{
			for (int number = line; number < line + 3 && number <= static_cast<int>(lines.size()); ++number)
			{
				const std::size_t stop = lines[static_cast<std::size_t>(number - 1)].find_first_of("{;");
				if (stop != std::string::npos)
					return (lines[static_cast<std::size_t>(number - 1)][stop] == ';');
			}
			return false;
		}

		// Empty when the line the index gives for a callee is the called function itself (a function of that name taking the arguments the
		// call passes); otherwise why its body is not shown, naming what the index points at instead.
		std::string UnresolvedCalleeReason(const ContextRef& callee, const std::string& callerName, const std::vector<std::string>& calleeFileLines, const std::string& symbolKind,
			const std::vector<int>& callArgumentCounts)
		{
			const std::string declaration = Declaration(calleeFileLines, callee.line);
			const std::string shown = "`" + (declaration.empty() ? ShortName(callee.name) : declaration) + "` (" + Where(callee.relPath, callee.line) + ")";
			if (IsTypeKind(symbolKind))
				return ("the index names the " + symbolKind + " " + shown + ", not the called function `" + callee.name + "`");
			const ParameterRange range = ParametersOf(declaration, ShortName(callee.name));
			if (!range.callable)
				return ("the index points at " + shown + ", which is not a function named `" + ShortName(callee.name) + "`");
			if (IsPrototype(calleeFileLines, callee.line))
				return ("the index points at the declaration " + shown + ", not at the body of `" + callee.name + "`");
			if (callArgumentCounts.empty())
				return std::string();   // the call is not in the changed code: nothing to compare with
			bool fits = false;
			for (const int count : callArgumentCounts)
				fits = fits || (count >= range.fewest && (range.most < 0 || count <= range.most));
			if (fits)
				return std::string();
			const std::string takes = (range.most == range.fewest ? std::to_string(range.fewest) : range.most < 0 ? "at least " + std::to_string(range.fewest) : std::to_string(range.fewest) + " to " + std::to_string(range.most));
			std::string passes;
			for (std::size_t at = 0; at < callArgumentCounts.size(); ++at)
				passes += (at == 0 ? "" : "/") + std::to_string(callArgumentCounts[at]);
			return (shown + " takes " + takes + (takes == "1" ? " parameter" : " parameters") + ", the call in `" + callerName + "` passes " + passes);
		}

		bool HasExtension(const std::string& path, std::initializer_list<const char*> extensions)
		{
			for (const char* extension : extensions)
			{
				const std::string text = extension;
				if (path.size() > text.size() && path.compare(path.size() - text.size(), text.size(), text) == 0)
					return true;
			}
			return false;
		}

		bool IsHeaderPath(const std::string& path)
		{
			return HasExtension(path, { ".h", ".hpp", ".hh", ".hxx" });
		}

		bool IsImplementationPath(const std::string& path)
		{
			return HasExtension(path, { ".cpp", ".cc", ".cxx", ".c" });
		}

		// The file name without its folders and extension.
		std::string FileStem(const std::string& path)
		{
			const std::size_t slash = path.find_last_of('/');
			const std::string name = (slash == std::string::npos ? path : path.substr(slash + 1));
			const std::size_t dot = name.find_last_of('.');
			return (dot == std::string::npos ? name : name.substr(0, dot));
		}

		std::size_t CommonPrefixLength(const std::string& left, const std::string& right)
		{
			std::size_t length = 0;
			while (length < left.size() && length < right.size() && left[length] == right[length])
				++length;
			return length;
		}

		// The other half of a changed header (the source of the same name) or of a changed source (its header): the file of the same stem and the
		// other kind that shares the most of the path (the same folder first, then include/x and src/x); the smaller path when equal. Empty when none.
		std::string PairedPath(const std::string& relPath, const std::vector<std::string>& all, const std::set<std::string>& excluded)
		{
			const bool header = IsHeaderPath(relPath);
			if (!header && !IsImplementationPath(relPath))
				return std::string();
			const std::string stem = FileStem(relPath);
			std::string best;
			std::size_t bestScore = 0;
			for (const std::string& path : all)
			{
				if (path == relPath || excluded.count(path) != 0 || FileStem(path) != stem || !(header ? IsImplementationPath(path) : IsHeaderPath(path)))
					continue;
				const std::size_t score = CommonPrefixLength(path, relPath);
				if (best.empty() || score > bestScore || (score == bestScore && path < best))
				{
					best = path;
					bestScore = score;
				}
			}
			return best;
		}

		// The first line (1-based) that declares or defines the function `shortName`: the name is called like a function and what stands before it
		// is a return type or a qualifier (no '=', '(', '.', ';' or arrow, and not return, if, ...). A line that also carries `qualifier::name` wins;
		// 0 when there is none.
		int FunctionHeadLine(const std::vector<std::string>& lines, const std::string& shortName, const std::string& qualifier)
		{
			const std::string qualified = (qualifier.empty() ? std::string() : qualifier + "::" + shortName);
			for (int pass = (qualified.empty() ? 1 : 0); pass < 2; ++pass)
				for (std::size_t at = 0; at < lines.size(); ++at)
				{
					const std::string& line = lines[at];
					const std::string trimmed = Trim(line);
					if (trimmed.empty() || trimmed[0] == '/' || trimmed[0] == '*' || trimmed[0] == '#' || !HasWord(line, shortName, true))
						continue;
					if (pass == 0 && line.find(qualified) == std::string::npos)
						continue;
					for (std::size_t found = line.find(shortName); found != std::string::npos; found = line.find(shortName, found + 1))
					{
						if (!HasWord(line.substr(found), shortName, true) || !IsWordAt(line, found, shortName.size()))
							continue;
						const std::string before = Trim(line.substr(0, found));
						const std::string firstWord = before.substr(0, before.find_first_of(" \t<("));
						static const std::set<std::string> statements = { "return", "if", "else", "while", "for", "switch", "case", "throw", "co_return", "do", "delete", "new" };
						if (before.empty() || before.find_first_of("=(.;") != std::string::npos || before.find("->") != std::string::npos || statements.count(firstWord) != 0)
							break;
						return static_cast<int>(at) + 1;
					}
				}
			return 0;
		}

		constexpr std::size_t kMostTestLinesSearched = 300000;   // lines of test files scanned for names in one neighbour pass (the scan runs on the caller's thread)
		constexpr std::size_t kMostTestFilesSearched = 400;   // test files read for one changed file when the index links no test to a function (the likeliest first)

		bool LooksLikeTestPath(const std::string& path)
		{
			std::string lower = path;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return (lower.find("test") != std::string::npos);
		}

		// The line (1-based) of the test case macro that holds `line` (TEST, TEST_F, TEST_CASE, ...), looking back at most 80 lines; 0 when none.
		int TestCaseStart(const std::vector<std::string>& lines, int line)
		{
			static const char* const heads[] = { "TEST(", "TEST_F(", "TEST_P(", "TYPED_TEST(", "TEST_CASE(", "TEST_CASE_METHOD(", "SCENARIO(", "BOOST_AUTO_TEST_CASE(", "BOOST_FIXTURE_TEST_CASE(" };
			for (int number = (std::min)(line, static_cast<int>(lines.size())); number >= 1 && number > line - 80; --number)
			{
				const std::string trimmed = Trim(lines[static_cast<std::size_t>(number - 1)]);
				for (const char* head : heads)
					if (trimmed.rfind(head, 0) == 0)
						return number;
			}
			return 0;
		}

		const char* const kSectionTitles[] = { "Callee bodies", "Call sites", "Tests that reach the change", "Last commits", "Class family",
			"Types used (definitions)", "Whole files", "Changed code", "Callers and callees", "Types used", "Other half of the changed files" };

		// The order the sections are read in.
		const ContextGroup kReadingOrder[] = { ContextGroup::Changed, ContextGroup::Signature, ContextGroup::TypeDeclaration, ContextGroup::TypeBody, ContextGroup::Pair,
			ContextGroup::CallSite, ContextGroup::CalleeBody, ContextGroup::Test, ContextGroup::Family, ContextGroup::Commits, ContextGroup::WholeFile };

		std::string AddCapped(std::string text, std::size_t limit)
		{
			return (text.size() > limit ? text.substr(0, limit) + "\n// ... cut\n" : text);
		}
	}

	const char* ContextDepthName(ContextDepth depth)
	{
		return (depth == ContextDepth::Full ? "full" : "small");
	}

	const char* ContextGroupName(ContextGroup group)
	{
		switch (group)
		{
		case ContextGroup::CalleeBody: return "callee bodies";
		case ContextGroup::CallSite: return "call sites";
		case ContextGroup::Test: return "tests";
		case ContextGroup::Commits: return "last commits";
		case ContextGroup::Family: return "class family";
		case ContextGroup::TypeBody: return "type definitions";
		case ContextGroup::WholeFile: return "whole files";
		case ContextGroup::Changed: return "changed code";
		case ContextGroup::Signature: return "signatures";
		case ContextGroup::TypeDeclaration: return "type declarations";
		case ContextGroup::Pair: return "paired files";
		}
		return "";
	}

	int EstimateTokens(const std::string& text)
	{
		return static_cast<int>((text.size() + 3) / 4);
	}

	const char* ConfidenceLabel(double confidence)
	{
		return (confidence >= 0.85 ? "resolved" : confidence >= 0.6 ? "likely" : "name only");
	}

	std::string OldSideText(const std::string& newText, const std::string& patch)
	{
		const std::vector<std::string> newLines = SplitLines(newText);
		std::string out;
		int position = 1;
		const auto copyTo = [&](int last)
		{
			for (; position <= last && position <= static_cast<int>(newLines.size()); ++position)
				out += newLines[static_cast<std::size_t>(position - 1)] + "\n";
		};
		for (const Hunk& hunk : ParseHunks(patch))
		{
			copyTo(hunk.newCount == 0 ? hunk.newStart : hunk.newStart - 1);
			for (const std::string& line : hunk.lines)
				if (line[0] != '+')
					out += line.substr(1) + "\n";
			position = hunk.newCount == 0 ? hunk.newStart + 1 : hunk.newStart + hunk.newCount;
		}
		copyTo(static_cast<int>(newLines.size()));
		return out;
	}

	std::string BaseSignature(const std::string& newText, const std::string& patch, const ContextFunction& function)
	{
		if (function.isNew || function.start <= 0)
			return std::string();
		const std::vector<Hunk> hunks = ParseHunks(patch);
		if (hunks.empty())
			return std::string();
		const std::vector<std::string> oldLines = SplitLines(OldSideText(newText, patch));
		const int oldFirst = function.start + OldOffset(hunks, function.start, false);
		if (oldFirst < 1 || oldFirst > static_cast<int>(oldLines.size()))
			return std::string();
		return Declaration(oldLines, oldFirst);
	}

	ParameterRange ParametersOfDeclaration(const std::string& declaration, const std::string& shortName)
	{
		return ParametersOf(declaration, shortName);
	}

	std::vector<int> CallArgumentCountsIn(const std::string& code, const std::string& shortName)
	{
		return CallArgumentCounts(code, shortName);
	}

	std::string SignatureAt(const std::string& text, int line)
	{
		return Declaration(SplitLines(text), line);
	}

	PrContext GatherNeighbours(const std::vector<ContextChangedFile>& files, const ContextIndex& index)
	{
		PrContext context;
		context.depth = ContextDepth::Small;
		std::set<std::string> seen;
		std::map<std::string, std::vector<std::string>> fileLines;   // read once
		std::set<std::string> changedFiles;
		for (const ContextChangedFile& file : files)
			changedFiles.insert(file.relPath);
		const auto linesOf = [&](const std::string& relPath) -> const std::vector<std::string>&
		{
			auto found = fileLines.find(relPath);
			if (found == fileLines.end())
				found = fileLines.emplace(relPath, SplitLines(index.readFile ? index.readFile(relPath) : std::string())).first;
			return found->second;
		};
		const auto add = [&](ContextGroup group, const std::string& title, const std::string& relPath, int line, const std::string& text)
		{
			if (!seen.insert(std::string(ContextGroupName(group)) + "|" + title + "|" + relPath + ":" + std::to_string(line)).second)
				return;
			ContextItem item;
			item.group = group;
			item.title = title;
			item.relPath = relPath;
			item.line = line;
			item.text = text;
			item.tokens = EstimateTokens(text) + 12;   // the heading
			context.items.push_back(std::move(item));
		};
		const auto bodyOf = [&](const ContextSymbol& symbol, int maxLines, int& first, int& last) -> std::string
		{
			const std::vector<std::string>& lines = linesOf(symbol.relPath);
			if (lines.empty() || symbol.line < 1 || symbol.line > static_cast<int>(lines.size()))
				return {};
			first = symbol.line;
			last = BodyEnd(lines, symbol.line, maxLines);
			return Slice(lines, first, last, maxLines);
		};
		// The list of every file is read only when a lookup by name is not there to ask (and then once).
		std::vector<std::string> allFiles;
		bool allFilesRead = false;
		const auto everyFile = [&]() -> const std::vector<std::string>&
		{
			if (!allFilesRead)
			{
				allFiles = (index.listFiles ? index.listFiles() : index.referenceFiles ? index.referenceFiles() : std::vector<std::string>());
				allFilesRead = true;
			}
			return allFiles;
		};
		const auto addLeftOut = [&](const std::string& phrase)
		{
			if (context.leftOut.size() < 12 && std::find(context.leftOut.begin(), context.leftOut.end(), phrase) == context.leftOut.end())
				context.leftOut.push_back(phrase);
		};
		int pairItems = 0;
		std::set<std::string> pairsDone;
		for (const ContextChangedFile& file : files)
		{
			const std::string pairPath = PairedPath(file.relPath, (index.filesWithStem ? index.filesWithStem(FileStem(file.relPath)) : everyFile()), changedFiles);
			if (pairPath.empty() || !pairsDone.insert(pairPath).second)
				continue;
			const std::vector<std::string>& pairLines = linesOf(pairPath);
			int shownFromFile = 0;
			for (const ContextFunction& function : file.functions)
			{
				if (pairLines.empty() || shownFromFile >= 4 || pairItems >= 8)
					break;
				const std::string shortName = ShortName(function.name);
				const std::size_t scope = function.name.rfind("::");
				const std::string owner = (scope == std::string::npos ? std::string() : ShortName(function.name.substr(0, scope)));
				const int head = FunctionHeadLine(pairLines, shortName, owner);
				if (head == 0)
					continue;
				const bool prototype = IsPrototype(pairLines, head);
				const int last = BodyEnd(pairLines, head, prototype ? 3 : kPairBodyLines);
				add(ContextGroup::Pair, "pair of " + function.name, pairPath, head,
					std::string(prototype ? "Declaration" : "Definition") + " of `" + function.name + "` in the paired " + (IsHeaderPath(pairPath) ? "header" : "source")
					+ " " + Where(pairPath, head) + (last > head ? "-" + std::to_string(last) : std::string()) + ":\n" + Fence(Slice(pairLines, head, last, prototype ? 6 : kPairBodyLines)));
				++shownFromFile;
				++pairItems;
			}
			if (shownFromFile == 0)
				addLeftOut(pairPath + " (other half of " + file.relPath + (file.functions.empty() ? ")" : ", no matching function found)"));
		}

		int testItems = 0;
		std::set<std::string> testKeys;
		std::map<std::string, std::vector<std::string>> testPathsByStem;   // the test files to search for the functions of one changed file, the likeliest first
		std::size_t testLinesSearched = 0;
		for (const ContextChangedFile& file : files)
			for (const ContextFunction& function : file.functions)
			{
				if (testItems >= kSmallTestsMost)
				{
					addLeftOut("tests reaching " + function.name + " (at most " + std::to_string(kSmallTestsMost) + " test cases shown)");
					continue;
				}
				const std::vector<std::string> reaching = (index.testsReaching ? index.testsReaching(function.name) : std::vector<std::string>());
				bool shown = false;
				std::size_t used = reaching.size();
				for (std::size_t at = 0; at < reaching.size() && !shown && index.locate; ++at)
				{
					const std::optional<ContextSymbol> found = index.locate(reaching[at]);
					if (!found || changedFiles.count(found->relPath) != 0)
						continue;   // a test of this change is in the diff already
					used = at;
					shown = true;
					if (testKeys.insert(reaching[at]).second)
					{
						int first = 0, last = 0;
						const std::string body = bodyOf(*found, kSmallTestLines, first, last);
						add(ContextGroup::Test, "test " + reaching[at] + " reaches " + function.name, found->relPath, found->line,
							"`" + reaching[at] + "` " + Where(found->relPath, first) + "-" + std::to_string(last) + ":\n" + Fence(body));
						++testItems;
					}
				}
				if (shown && reaching.size() > 1)
				{
					std::string others;
					int named = 0;
					for (std::size_t at = 0; at < reaching.size() && named < 2; ++at)
						if (at != used)
						{
							const std::optional<ContextSymbol> other = (index.locate ? index.locate(reaching[at]) : std::nullopt);
							others += (others.empty() ? "" : ", ") + reaching[at] + (other ? " " + Where(other->relPath, other->line) : std::string());
							++named;
						}
					addLeftOut(std::to_string(reaching.size() - 1) + " more test" + (reaching.size() == 2 ? " reaches " : "s reach ") + function.name + " (" + others + ")");
				}
				if (shown || !index.readFile)
					continue;
				// The index links no test to it: the first test file that calls it by name, from the enclosing test case on.
				const std::string fileStem = FileStem(file.relPath);
				auto found = testPathsByStem.find(fileStem);
				if (found == testPathsByStem.end())
				{
					std::vector<std::string> testPaths;
					const std::vector<std::string> candidates = (index.testFiles ? index.testFiles() : everyFile());
					for (const std::string& path : candidates)
						if (IsSourceFile(path) && LooksLikeTestPath(path) && changedFiles.count(path) == 0)
							testPaths.push_back(path);
					std::sort(testPaths.begin(), testPaths.end());
					// Tests named after the changed file come first; a big repository is searched as far as the limit, and the rest is said to be left.
					std::string lowerStem = fileStem;
					std::transform(lowerStem.begin(), lowerStem.end(), lowerStem.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
					std::stable_partition(testPaths.begin(), testPaths.end(), [&](const std::string& path)
					{
						std::string lower = path;
						std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
						return (!lowerStem.empty() && lower.find(lowerStem) != std::string::npos);
					});
					if (testPaths.size() > kMostTestFilesSearched)
					{
						addLeftOut(std::to_string(testPaths.size() - kMostTestFilesSearched) + " more test files not searched for the name of " + function.name);
						testPaths.resize(kMostTestFilesSearched);
					}
					found = testPathsByStem.emplace(fileStem, std::move(testPaths)).first;
				}
				const std::vector<std::string>& testPaths = found->second;
				const std::string shortName = ShortName(function.name);
				for (const std::string& path : testPaths)
				{
					if (testLinesSearched >= kMostTestLinesSearched)
					{
						addLeftOut("the test search for " + function.name + " stopped at its limit of " + std::to_string(kMostTestLinesSearched) + " lines");
						break;
					}
					const std::vector<std::string>& lines = linesOf(path);
					testLinesSearched += lines.size();
					for (std::size_t at = 0; at < lines.size(); ++at)
						if (HasWord(lines[at], shortName, true))
						{
							const int hit = static_cast<int>(at) + 1;
							const int start = TestCaseStart(lines, hit);
							const int first = (start > 0 ? start : (std::max)(hit - 3, 1));
							const int last = (start > 0 ? BodyEnd(lines, start, kSmallTestLines) : (std::min)(hit + 8, static_cast<int>(lines.size())));
							add(ContextGroup::Test, "test code in " + path + " calls " + function.name, path, first,
								"Calls `" + function.name + "` at " + Where(path, hit) + " (not linked by the index) " + Where(path, first) + "-" + std::to_string(last) + ":\n"
								+ Fence(Slice(lines, first, last, kSmallTestLines)));
							++testItems;
							shown = true;
							break;
						}
					if (shown)
						break;
				}
			}

		return context;
	}

	PrContext GatherContext(const std::vector<ContextChangedFile>& files, const ContextIndex& index, ContextDepth depth, int budgetTokens, std::chrono::seconds timeLimit,
		bool neighbours)
	{
		const auto startedAt = std::chrono::steady_clock::now();
		PrContext context;
		context.filesTotal = static_cast<int>(files.size());
		context.depth = depth;
		context.budgetTokens = budgetTokens > 0 ? budgetTokens : (depth == ContextDepth::Full ? kFullBudgetTokens : kSmallBudgetTokens);
		const bool full = depth == ContextDepth::Full;
		std::set<std::string> seen;
		std::map<std::string, std::vector<std::string>> fileLines;   // read once
		const auto linesOf = [&](const std::string& relPath) -> const std::vector<std::string>&
		{
			auto found = fileLines.find(relPath);
			if (found == fileLines.end())
				found = fileLines.emplace(relPath, SplitLines(index.readFile ? index.readFile(relPath) : std::string())).first;
			return found->second;
		};
		const auto add = [&](ContextGroup group, const std::string& title, const std::string& relPath, int line, const std::string& text, const std::string& confidence = {})
		{
			const std::string key = std::string(ContextGroupName(group)) + "|" + title + "|" + relPath + ":" + std::to_string(line);
			if (!seen.insert(key).second)
				return;
			ContextItem item;
			item.group = group;
			item.title = title;
			item.relPath = relPath;
			item.line = line;
			item.text = text;
			item.confidence = confidence;
			item.tokens = EstimateTokens(text) + 12;   // the heading
			context.items.push_back(std::move(item));
		};
		// The body of a symbol found in the index: its first line to the closing brace.
		const auto bodyOf = [&](const ContextSymbol& symbol, int maxLines, int& first, int& last) -> std::string
		{
			const std::vector<std::string>& lines = linesOf(symbol.relPath);
			if (lines.empty() || symbol.line < 1 || symbol.line > static_cast<int>(lines.size()))
				return {};
			first = symbol.line;
			last = BodyEnd(lines, symbol.line, maxLines);
			return Slice(lines, first, last, maxLines);
		};

		std::set<std::string> linkedFiles;
		std::set<std::string> changedFiles;
		std::set<std::string> typeNames;
		std::string changedBodies;
		for (const ContextChangedFile& file : files)
		{
			if (std::chrono::steady_clock::now() - startedAt >= timeLimit)
			{
				context.partial = true;   // what is read so far is kept
				break;
			}
			++context.filesRead;
			changedFiles.insert(file.relPath);
			const std::string newText = index.readFile ? index.readFile(file.relPath) : std::string();
			const std::vector<std::string>& newLines = linesOf(file.relPath);
			const std::vector<Hunk> hunks = ParseHunks(file.patch);
			const std::vector<std::string> oldLines = SplitLines(hunks.empty() ? std::string() : OldSideText(newText, file.patch));
			for (const ContextFunction& function : file.functions)
			{
				std::string text;
				const bool isNew = function.isNew;
				if (!isNew && !oldLines.empty() && function.start > 0)
				{
					const int oldFirst = function.start + OldOffset(hunks, function.start, false);
					const int oldLast = function.end + OldOffset(hunks, function.end, true);
					if (oldFirst >= 1 && oldLast >= oldFirst)
						text += "Before (" + Where(file.relPath, oldFirst) + "-" + std::to_string(oldLast) + "):\n" + Fence(Slice(oldLines, oldFirst, oldLast, kChangedFunctionLines));
				}
				const int end = function.end > 0 ? function.end : function.start;
				text += "After (" + Where(file.relPath, function.start) + "-" + std::to_string(end) + "):\n" + Fence(Slice(newLines, function.start, end, kChangedFunctionLines));
				add(ContextGroup::Changed, function.name + (function.signatureChanged ? " (signature changed)" : ""), file.relPath, function.start, text);
				const std::string changedCode = Slice(newLines, function.start, end, 400);
				changedBodies += changedCode;

				// Direct callers and callees: their signatures, and in Full their call sites and bodies.
				if (index.callers)
				{
					std::vector<ContextRef> callers = index.callers(function.name);
					if (callers.size() > 8)
						callers.resize(8);
					for (const ContextRef& caller : callers)
					{
						linkedFiles.insert(caller.relPath);
						std::string signature = ShortName(caller.name) + "()";
						std::string definition = Where(caller.relPath, caller.line);
						int definitionLine = caller.line;
						if (index.locate)
							if (const std::optional<ContextSymbol> found = index.locate(caller.name))
							{
								definitionLine = found->line;
								definition = Where(found->relPath, found->line);
								const std::string declared = Declaration(linesOf(found->relPath), found->line);
								signature = declared.empty() ? signature : declared;
							}
						add(ContextGroup::Signature, "caller of " + function.name + ": " + caller.name, caller.relPath, definitionLine,
							"- caller `" + signature + "` " + definition + " (" + ConfidenceLabel(caller.confidence) + "; calls it at " + Where(caller.relPath, caller.line) + ")",
							ConfidenceLabel(caller.confidence));
						if (full)
						{
							const std::vector<std::string>& lines = linesOf(caller.relPath);
							if (!lines.empty() && caller.line > 0)
								add(ContextGroup::CallSite, "call site in " + caller.name, caller.relPath, caller.line,
									std::string(ConfidenceLabel(caller.confidence)) + " call of `" + function.name + "` at " + Where(caller.relPath, caller.line) + ":\n"
									+ Fence(Slice(lines, caller.line - kCallSiteLines, caller.line + kCallSiteLines, 2 * kCallSiteLines + 1)), ConfidenceLabel(caller.confidence));
						}
					}
				}
				if (index.callees)
				{
					std::vector<ContextRef> callees = index.callees(function.name);
					if (callees.size() > 8)
						callees.resize(8);
					for (const ContextRef& callee : callees)
					{
						const std::string declared = Declaration(linesOf(callee.relPath), callee.line);
						add(ContextGroup::Signature, "callee of " + function.name + ": " + callee.name, callee.relPath, callee.line,
							"- callee `" + (declared.empty() ? ShortName(callee.name) + "()" : declared) + "` " + Where(callee.relPath, callee.line) + " (" + ConfidenceLabel(callee.confidence) + ")",
							ConfidenceLabel(callee.confidence));
						if (full)
						{
							// Only a small callee, and not a GUI helper: the others stay a signature above.
							const bool guiHelper = (callee.relPath.find("/GUI/") != std::string::npos || callee.name.rfind("ImGui::", 0) == 0);
							if (!guiHelper)
							{
								// The label and the body must match: the line the index gives must be the called function itself (a function of that name taking
								// the arguments of the call), not the type around it (Scale::Apply -> struct Scale) or a function of a similar name.
								std::string symbolKind;
								if (index.locate)
									if (const std::optional<ContextSymbol> found = index.locate(callee.name))
										symbolKind = found->kind;
								const std::string unresolved = UnresolvedCalleeReason(callee, function.name, linesOf(callee.relPath), symbolKind, CallArgumentCounts(changedCode, ShortName(callee.name)));
								int first = 0, last = 0;
								const std::string body = (unresolved.empty() ? bodyOf({ callee.name, callee.relPath, callee.line, "function" }, kCalleeBodyMaxLines + 1, first, last) : std::string());
								if (!unresolved.empty())
									add(ContextGroup::CalleeBody, "callee " + callee.name, callee.relPath, callee.line, "Body not resolved: " + unresolved + ".\n");
								else if (!body.empty() && last > first && last - first + 1 <= kCalleeBodyMaxLines)
									add(ContextGroup::CalleeBody, "callee " + callee.name, callee.relPath, callee.line,
										"`" + callee.name + "` " + Where(callee.relPath, first) + "-" + std::to_string(last) + ":\n" + Fence(body));
							}
						}
					}
				}
				if (full && index.testsReaching)
				{
					int count = 0;
					for (const std::string& test : index.testsReaching(function.name))
					{
						if (++count > 4)
							break;
						if (!index.locate)
							continue;
						if (const std::optional<ContextSymbol> found = index.locate(test))
						{
							int first = 0, last = 0;
							const std::string body = bodyOf(*found, kCalleeBodyLines, first, last);
							add(ContextGroup::Test, "test " + test + " reaches " + function.name, found->relPath, found->line,
								"`" + test + "` " + Where(found->relPath, first) + "-" + std::to_string(last) + ":\n" + Fence(body));
						}
					}
				}
				if (full && index.family)
				{
					const std::vector<std::string> family = index.family(function.name);
					if (!family.empty())
					{
						std::string text;
						for (const std::string& line : family)
							text += "- " + line + "\n";
						add(ContextGroup::Family, "class family of " + function.name, file.relPath, function.start, text);
					}
				}
			}
			if (full)
			{
				if (index.recentCommits)
				{
					std::vector<std::string> commits = index.recentCommits(file.relPath);
					if (commits.size() > 5)
						commits.resize(5);
					if (!commits.empty())
					{
						std::string text;
						for (const std::string& commit : commits)
							text += "- " + commit + "\n";
						add(ContextGroup::Commits, "last commits of " + file.relPath, file.relPath, 1, text);
					}
				}
				if (!newLines.empty() && static_cast<int>(newLines.size()) <= kWholeFileLines)
					add(ContextGroup::WholeFile, "whole file " + file.relPath, file.relPath, 1, Fence(newText));
			}
		}

		// Types, enums and constants the changed code names: declarations always, definitions in Full.
		if (index.locate)
		{
			static const std::set<std::string> typeKinds = { "class", "struct", "enum", "union", "typedef", "type_alias", "using", "constant", "macro" };
			int lookups = 0;
			for (const std::string& name : Identifiers(changedBodies))
			{
				if (++lookups > 40)
					break;
				const std::optional<ContextSymbol> found = index.locate(name);
				if (!found || typeKinds.count(found->kind) == 0 || changedFiles.count(found->relPath) != 0)
					continue;
				const std::vector<std::string>& lines = linesOf(found->relPath);
				const std::string declared = Declaration(lines, found->line);
				add(ContextGroup::TypeDeclaration, name, found->relPath, found->line,
					"- " + found->kind + " `" + (declared.empty() ? name : declared) + "` " + Where(found->relPath, found->line));
				if (full)
				{
					int first = 0, last = 0;
					const std::string body = bodyOf(*found, kCalleeBodyLines, first, last);
					if (last > first)
						add(ContextGroup::TypeBody, name, found->relPath, found->line, "`" + name + "` " + Where(found->relPath, first) + "-" + std::to_string(last) + ":\n" + Fence(body));
				}
			}
		}

		// Small: the neighbours of the change (the other half of a changed file, the first test that reaches it); shown here, so not again as name-only hits.
		if (!full && neighbours)
		{
			PrContext found = GatherNeighbours(files, index);
			for (ContextItem& item : found.items)
			{
				linkedFiles.insert(item.relPath);
				context.items.push_back(std::move(item));
			}
			context.leftOut = std::move(found.leftOut);
		}

		// Plain text matches of a changed function's name in files the resolver did not link to it.
		if (index.listFiles && index.readFile)
		{
			const std::vector<std::string> all = index.listFiles();
			if (index.prefetch)
			{
				// The scan below reads at most this many files of the repository: ask for them together.
				const bool anyName = std::any_of(files.begin(), files.end(), [](const ContextChangedFile& file) {
					return std::any_of(file.functions.begin(), file.functions.end(), [](const ContextFunction& function) { return ShortName(function.name).size() >= 4; });
				});
				std::vector<std::string> toRead;
				for (const std::string& path : all)
					if (anyName && toRead.size() <= 400 && IsSourceFile(path) && changedFiles.count(path) == 0 && linkedFiles.count(path) == 0)
						toRead.push_back(path);
				if (!toRead.empty())
					index.prefetch(toRead);
			}
			int scanned = 0;
			for (const ContextChangedFile& file : files)
				for (const ContextFunction& function : file.functions)
				{
					const std::string name = ShortName(function.name);
					if (name.size() < 4 || context.nameOnly.size() >= 20)
						continue;
					int hits = 0;
					for (const std::string& path : all)
					{
						if (hits >= 4 || scanned > 400)
							break;
						if (!IsSourceFile(path) || changedFiles.count(path) != 0 || linkedFiles.count(path) != 0)
							continue;
						++scanned;
						const std::vector<std::string>& lines = linesOf(path);
						for (std::size_t number = 0; number < lines.size() && hits < 4; ++number)
							if (HasWord(lines[number], name, true))
							{
								context.nameOnly.push_back({ function.name, path, static_cast<int>(number) + 1, Trim(lines[number]).substr(0, 140) });
								++hits;
							}
					}
				}
			fileLines.clear();
		}

		// Reading order, then the ids.
		std::stable_sort(context.items.begin(), context.items.end(), [&](const ContextItem& left, const ContextItem& right)
		{
			const auto rank = [&](ContextGroup group) { return std::find(std::begin(kReadingOrder), std::end(kReadingOrder), group) - std::begin(kReadingOrder); };
			return rank(left.group) < rank(right.group);
		});
		for (std::size_t position = 0; position < context.items.size(); ++position)
			context.items[position].id = "C" + std::to_string(position + 1);

		CutToBudget(context);
		return context;
	}

	void CutToBudget(PrContext& context)
	{
		// The budget: cut the least related first, the last of a group before the first; never changed code, signatures or declarations.
		int total = 0;
		for (const ContextItem& item : context.items)
			if (item.included)
				total += item.tokens;
		const ContextGroup cutOrder[] = { ContextGroup::CalleeBody, ContextGroup::CallSite, ContextGroup::Test, ContextGroup::Commits, ContextGroup::Family,
			ContextGroup::TypeBody, ContextGroup::WholeFile, ContextGroup::Pair };
		for (const ContextGroup group : cutOrder)
			for (auto item = context.items.rbegin(); item != context.items.rend() && total > context.budgetTokens; ++item)
				if (item->group == group && item->included)
				{
					item->included = false;
					total -= item->tokens;
				}
		context.tokens = total;
	}

	std::string PrContextMarkdown(const PrContext& context)
	{
		std::string text = "# Gather Context (" + std::string(ContextDepthName(context.depth)) + ", about " + std::to_string(context.tokens) + " of "
			+ std::to_string(context.budgetTokens) + " tokens)\n\n"
			"Everything below comes from the index and the files, so you do not need to search for it. Confidence of a link between two functions: "
			"resolved (the index is sure), likely, name only (matched by name).\n\n## Contents\n\n";
		if (context.partial)
			text += "Partial: the time allowed ran out after " + std::to_string(context.filesRead) + " of " + std::to_string(context.filesTotal)
				+ " changed files; the rest are not covered here.\n\n";
		for (const ContextItem& item : context.items)
			if (item.included)
				text += "- " + item.id + " " + (item.group == ContextGroup::Changed ? "changed " : "") + item.title + " — " + Where(item.relPath, item.line) + "\n";
		if (std::none_of(context.items.begin(), context.items.end(), [](const ContextItem& item) { return item.included; }))
			text += "Nothing: the change touches no indexed function.\n";
		text += "\n## Not included (budget)\n\n";
		bool any = false;
		for (const ContextGroup group : { ContextGroup::CalleeBody, ContextGroup::CallSite, ContextGroup::Test, ContextGroup::Commits, ContextGroup::Family,
			ContextGroup::TypeBody, ContextGroup::WholeFile, ContextGroup::Pair })
		{
			std::string line;
			int count = 0;
			for (const ContextItem& item : context.items)
				if (item.group == group && !item.included)
				{
					if (++count <= 12)
						line += (line.empty() ? "" : "; ") + item.title + " " + Where(item.relPath, item.line);
				}
			if (count > 0)
			{
				text += "- " + std::string(ContextGroupName(group)) + " (" + std::to_string(count) + "): " + line + (count > 12 ? "; ..." : "") + "\n";
				any = true;
			}
		}
		if (!any)
			text += "Nothing was cut.\n";
		if (context.depth == ContextDepth::Small && !context.leftOut.empty())
		{
			text += "\nExists, not shown: ";
			for (std::size_t at = 0; at < context.leftOut.size(); ++at)
				text += (at == 0 ? "" : "; ") + context.leftOut[at];
			text += ".\n";
		}
		if (context.depth == ContextDepth::Small)
			text += "\nSmall depth: call sites, callee bodies, class family, commits and whole files are left out on purpose, and of the tests only the first case per changed function; ask for the Full depth to get them.\n";
		for (const ContextGroup group : kReadingOrder)
		{
			bool heading = false;
			for (const ContextItem& item : context.items)
			{
				if (item.group != group || !item.included)
					continue;
				if (!heading)
				{
					text += "\n## " + std::string(kSectionTitles[static_cast<int>(group)]) + "\n\n";
					heading = true;
				}
				if (group == ContextGroup::Signature || group == ContextGroup::TypeDeclaration)
					text += item.text + "\n";
				else
					text += "### " + item.id + " " + item.title + "\n\n" + item.text + "\n";
			}
		}
		if (!context.nameOnly.empty())
		{
			text += "\n## Name-only hits\n\nPlain text matches of the changed functions in files the index did not link to them. They may be other functions of the same name.\n\n";
			for (const NameOnlyHit& hit : context.nameOnly)
				text += "- `" + hit.function + "` " + Where(hit.relPath, hit.line) + ": `" + hit.text + "`\n";
		}
		return text;
	}

	Json PrContextJson(const PrContext& context)
	{
		Json contents = Json::array();
		Json notIncluded = Json::array();
		Json items = Json::array();
		for (const ContextItem& item : context.items)
		{
			const Json entry = { { "id", item.id }, { "group", ContextGroupName(item.group) }, { "title", item.title }, { "path", item.relPath }, { "line", item.line },
				{ "tokens", item.tokens }, { "confidence", item.confidence } };
			(item.included ? contents : notIncluded).push_back(entry);
			if (item.included)
				items.push_back({ { "id", item.id }, { "markdown", item.text } });
		}
		Json nameOnly = Json::array();
		for (const NameOnlyHit& hit : context.nameOnly)
			nameOnly.push_back({ { "function", hit.function }, { "path", hit.relPath }, { "line", hit.line }, { "text", hit.text } });
		return { { "depth", ContextDepthName(context.depth) }, { "budgetTokens", context.budgetTokens }, { "tokens", context.tokens }, { "partial", context.partial },
			{ "filesRead", context.filesRead }, { "filesTotal", context.filesTotal }, { "contents", contents },
			{ "notIncluded", notIncluded }, { "nameOnly", nameOnly }, { "leftOut", context.leftOut }, { "items", items } };
	}

	std::string ChangesMarkdown(const std::vector<ContextChangedFile>& files)
	{
		std::string text;
		for (const ContextChangedFile& file : files)
			text += "### " + file.relPath + " (+" + std::to_string(file.added) + " -" + std::to_string(file.removed) + ")\n\n```diff\n" + AddCapped(file.patch, 20000)
				+ (file.patch.empty() || file.patch.back() != '\n' ? "\n" : "") + "```\n\n";
		return (text.empty() ? std::string("No changed files.\n") : text);
	}

	// ---- Flows and the packet ------------------------------------------------------------------------------------------

	const std::vector<PrFlow>& BuiltInPrFlows()
	{
		static const std::vector<PrFlow> flows = {
			{ "Review", "Review the pull request below as a strict senior C++ reviewer who did not write it. Check it against the story and the guidelines.",
				"Answer as a list: file:line, the problem, the fix. Separate must-fix from suggestions. Say \"nothing found\" when there is nothing.",
				{ "header", "story", "pr", "changes", "context", "checks", "guidelines", "extra" }, {}, {} },
			{ "Self-review", "Review my change below as a strict senior C++ reviewer. Look for bugs, unsafe changes, threading and lifetime problems, and missing tests.",
				"Answer as a list: file:line, the problem, the fix. Say \"nothing found\" when there is nothing.",
				{ "header", "story", "changes", "context", "checks", "guidelines", "extra" }, {}, {} },
			{ "Describe", "Write the pull request description for the change below.",
				"Use the headings Summary, Why, What changed, How it was tested, Risks. Plain language, no marketing.",
				{ "header", "story", "pr", "changes", "context", "extra" }, {}, {} },
			{ "Test plan", "Plan the tests for the change below. The callers show what else the change reaches.",
				"List test cases with inputs and expected results, and mark which existing tests already cover them.",
				{ "header", "story", "changes", "context", "extra" }, {}, {} },
			{ "Risk check", "Assess the risk of the change below for a motion-control code base.",
				"Rate each changed function low, medium or high with one reason each, then name the riskiest one.",
				{ "header", "changes", "context", "checks", "extra" }, {}, {} },
		};
		return flows;
	}

	const PrFlow* FindPrFlow(const std::string& name)
	{
		for (const PrFlow& flow : BuiltInPrFlows())
			if (flow.name == name)
				return &flow;
		return nullptr;
	}

	std::string PrFlowToXml(const PrFlow& flow)
	{
		tinyxml2::XMLDocument document;
		tinyxml2::XMLElement* root = document.NewElement("APACE");
		root->SetAttribute("FileType", "RedSquirrelPrFlow");
		root->SetAttribute("Version", "1.0");
		document.InsertEndChild(root);
		tinyxml2::XMLElement* element = document.NewElement("flow");
		root->InsertEndChild(element);
		const auto text = [&](tinyxml2::XMLElement* parent, const char* name, const std::string& value)
		{
			tinyxml2::XMLElement* child = document.NewElement(name);
			child->SetText(value.c_str());
			parent->InsertEndChild(child);
			return child;
		};
		text(element, "name", flow.name);
		text(element, "header", flow.header);
		text(element, "footer", flow.footer);
		text(element, "extra", flow.extra);
		tinyxml2::XMLElement* cards = document.NewElement("cards");
		element->InsertEndChild(cards);
		for (const std::string& card : flow.cardsOn)
			text(cards, "item", card);
		if (!flow.guidelineTags.empty())
		{
			tinyxml2::XMLElement* tags = document.NewElement("guidelineTags");
			element->InsertEndChild(tags);
			for (const std::string& tag : flow.guidelineTags)
				text(tags, "item", tag);
		}
		tinyxml2::XMLPrinter printer;
		document.Print(&printer);
		return printer.CStr();
	}

	std::optional<PrFlow> PrFlowFromXml(const std::string& xml, std::string& error)
	{
		tinyxml2::XMLDocument document;
		if (document.Parse(xml.c_str(), xml.size()) != tinyxml2::XML_SUCCESS)
		{
			error = "Not an XML file";
			return std::nullopt;
		}
		const tinyxml2::XMLElement* root = document.FirstChildElement("APACE");
		const tinyxml2::XMLElement* element = root ? root->FirstChildElement("flow") : nullptr;
		if (!root || !element || std::string(root->Attribute("FileType") ? root->Attribute("FileType") : "") != "RedSquirrelPrFlow")
		{
			error = "Not a pull request playbook (FileType RedSquirrelPrFlow)";
			return std::nullopt;
		}
		const auto read = [&](const char* name)
		{
			const tinyxml2::XMLElement* child = element->FirstChildElement(name);
			return std::string(child && child->GetText() ? child->GetText() : "");
		};
		PrFlow flow;
		flow.name = read("name");
		flow.header = read("header");
		flow.footer = read("footer");
		flow.extra = read("extra");
		if (flow.name.empty())
		{
			error = "The playbook has no name";
			return std::nullopt;
		}
		if (const tinyxml2::XMLElement* cards = element->FirstChildElement("cards"))
			for (const tinyxml2::XMLElement* item = cards->FirstChildElement("item"); item; item = item->NextSiblingElement("item"))
				if (item->GetText())
					flow.cardsOn.push_back(item->GetText());
		if (const tinyxml2::XMLElement* tags = element->FirstChildElement("guidelineTags"))
			for (const tinyxml2::XMLElement* item = tags->FirstChildElement("item"); item; item = item->NextSiblingElement("item"))
				if (item->GetText())
					flow.guidelineTags.push_back(item->GetText());
		return flow;
	}

	std::vector<PacketCard> OrderCards(const PrFlow& flow, const std::string& story, const std::string& pullRequest, const std::string& changes,
		const std::string& context, const std::string& checks, const std::string& guidelines)
	{
		const auto on = [&](const char* id) { return std::find(flow.cardsOn.begin(), flow.cardsOn.end(), id) != flow.cardsOn.end(); };
		const auto make = [&](const char* id, const char* title, const std::string& text, const char* empty)
		{
			PacketCard card;
			card.id = id;
			card.title = title;
			card.text = text.empty() ? empty : text;
			card.on = on(id);
			card.tokens = EstimateTokens(card.text);
			return card;
		};
		return { make("header", "Header prompt", flow.header, "(no header prompt)"),
			make("story", "Story", story, "No story: the Azure DevOps copy has none for this branch, and no recorded demo is loaded."),
			make("pr", "Pull request", pullRequest, "No pull request in the Azure DevOps copy for this branch."),
			make("changes", "Changes", changes, "No changed files."),
			make("context", "Gather Context", context, "No context was gathered."),
			make("checks", "Checks", checks, "No new findings on the changed lines."),
			make("guidelines", "Guidelines", guidelines, "No guidelines page is pinned (Settings, Wiki)."),
			make("extra", "Extra prompts", flow.extra, "(no extra prompts)") };
	}

	std::string PacketText(const PrFlow& flow, const std::vector<PacketCard>& cards)
	{
		std::string text;
		for (const PacketCard& card : cards)
		{
			if (!card.on)
				continue;
			if (card.id == "header")
				text += card.text + "\n\n";
			else if (card.id == "extra")
			{
				if (!flow.extra.empty())
					text += flow.extra + "\n\n";
			}
			else
				text += "## " + card.title + "\n\n" + card.text + (card.text.back() == '\n' ? "" : "\n") + "\n";
		}
		return (text + flow.footer + "\n");
	}

	Json PacketJson(const PrFlow& flow, const std::vector<PacketCard>& cards, const std::string& branch, const std::string& base, const std::string& made,
		ContextDepth depth, const PrContext& context)
	{
		Json sections = Json::array();
		Json cardList = Json::array();
		std::string header;
		int tokens = EstimateTokens(flow.footer);
		for (const PacketCard& card : cards)
		{
			cardList.push_back({ { "id", card.id }, { "on", card.on }, { "tokens", card.tokens } });
			if (!card.on)
				continue;
			tokens += card.tokens;
			if (card.id == "header")
				header = card.text;
			else if (card.id == "extra")
			{
				if (!flow.extra.empty())
					sections.push_back({ { "title", card.title }, { "markdown", flow.extra } });
			}
			else
				sections.push_back({ { "title", card.title }, { "markdown", card.text } });
		}
		Json packet = { { "$schema", SchemaId("packet") }, { "version", 2 }, { "kind", "packet" }, { "branch", branch }, { "base", base }, { "flow", flow.name },
			{ "made", made }, { "header", header }, { "sections", sections }, { "footer", flow.footer }, { "depth", ContextDepthName(depth) }, { "tokens", tokens },
			{ "cards", cardList } };
		const Json gathered = PrContextJson(context);
		packet["contents"] = gathered["contents"];
		packet["notIncluded"] = gathered["notIncluded"];
		packet["nameOnly"] = gathered["nameOnly"];
		if (!flow.guidelineTags.empty())
			packet["guidelineTags"] = flow.guidelineTags;
		return packet;
	}

	std::string PacketId(int pullRequestId, const std::string& branch)
	{
		if (pullRequestId > 0)
			return std::to_string(pullRequestId);
		std::string id;
		for (const char letter : branch)
			id.push_back(std::isalnum(static_cast<unsigned char>(letter)) || letter == '.' || letter == '_' || letter == '-' ? letter : '-');
		return (id.empty() ? std::string("branch") : id);
	}

	std::string PromptFileRelPath(const std::string& id)
	{
		return (".github/prompts/rs-pr-" + id + ".prompt.md");
	}

	std::string ContextFileRelPath(const std::string& id)
	{
		return (".redsquirrel/context/pr-" + id + ".md");
	}

	bool ExcludeLocally(const std::filesystem::path& repoRoot, const std::string& relPath, std::string& error)
	{
		const std::filesystem::path gitFolder = repoRoot / ".git";
		std::error_code code;
		if (!std::filesystem::is_directory(gitFolder, code))
		{
			error = "No .git folder here, so the file is not hidden from git: add " + relPath + " to your own exclude list";
			return false;
		}
		const std::filesystem::path file = gitFolder / "info" / "exclude";
		std::filesystem::create_directories(file.parent_path(), code);
		std::string text;
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream all;
			all << stream.rdbuf();
			text = all.str();
		}
		const std::string entry = "/" + relPath;
		for (const std::string& line : SplitLines(text))
			if (Trim(line) == entry)
				return true;
		std::ofstream out(file, std::ios::binary | std::ios::app);
		if (!out)
		{
			error = "Could not write " + file.string();
			return false;
		}
		out << (text.empty() || text.back() == '\n' ? "" : "\n") << entry << "\n";
		return true;
	}

	std::vector<std::filesystem::path> DeliverFiles(const std::filesystem::path& repoRoot, const std::string& id, const std::string& packetText,
		bool promptFile, bool contextFile, std::string& error)
	{
		std::vector<std::filesystem::path> written;
		const auto write = [&](const std::string& relPath)
		{
			const std::filesystem::path file = repoRoot / relPath;
			std::error_code code;
			std::filesystem::create_directories(file.parent_path(), code);
			if (!WriteFileAtomic(file, packetText, error, false))
				return false;
			written.push_back(file);
			return true;
		};
		if (contextFile && !write(ContextFileRelPath(id)))
			return {};
		if (promptFile)
		{
			if (!write(PromptFileRelPath(id)))
				return {};
			std::string problem;
			if (!ExcludeLocally(repoRoot, PromptFileRelPath(id), problem))
				error = problem;   // the file is written; the person is told it is not hidden
		}
		return written;
	}

	std::string DeliverNotice(const std::vector<std::filesystem::path>& written, const std::string& problem, bool promptFile)
	{
		if (written.empty())
			return (problem.empty() ? std::string("Nothing was written.") : problem);
		std::string notice;
		for (const std::filesystem::path& file : written)
			notice += (notice.empty() ? "" : "\n") + std::string("Wrote ") + file.string();
		if (promptFile)
			notice += problem.empty() ? "\nAdded to .git/info/exclude, so git does not list it." : "\n" + problem;
		return notice;
	}

	bool IsFlowXml(const std::string& relPath, const std::string& patch)
	{
		if (relPath.size() < 4 || relPath.compare(relPath.size() - 4, 4, ".xml") != 0)
			return false;
		std::string lower = relPath;
		for (char& letter : lower)
			letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
		return (lower.find("flows/") != std::string::npos || patch.find("<nodeType>") != std::string::npos);
	}

	std::vector<FlowNodeChange> FlowNodeChanges(const std::string& patch)
	{
		std::vector<FlowNodeChange> changes;
		const std::vector<std::string> lines = SplitLines(patch);
		const auto between = [](const std::string& line, const char* tag) -> std::string
		{
			const std::string open = std::string("<") + tag + ">";
			const std::string close = std::string("</") + tag + ">";
			const std::size_t first = line.find(open);
			const std::size_t last = line.find(close);
			return (first == std::string::npos || last == std::string::npos ? std::string() : line.substr(first + open.size(), last - first - open.size()));
		};
		for (std::size_t at = 0; at < lines.size(); ++at)
		{
			const std::string& line = lines[at];
			if (line.size() < 2 || (line[0] != '+' && line[0] != '-') || line.rfind("+++", 0) == 0 || line.rfind("---", 0) == 0)
				continue;
			const std::string type = between(line, "nodeType");
			if (type.empty())
				continue;
			FlowNodeChange change;
			change.type = type;
			change.added = line[0] == '+';
			change.risky = type == "NodeCommand" || type == "NodeScript";
			for (std::size_t next = at + 1; next < lines.size() && next < at + 4; ++next)
				if (!lines[next].empty() && lines[next][0] == line[0])
					if (const std::string name = between(lines[next], "name"); !name.empty())
					{
						change.name = name;
						break;
					}
			changes.push_back(change);
		}
		return changes;
	}

	std::filesystem::path PrFlowsFolder(const std::filesystem::path& repoRoot)
	{
		return (repoRoot / ".redsquirrel" / "flows" / "pr");
	}

	namespace
	{
		std::string PrFlowFileName(const std::string& name)
		{
			std::string file;
			for (const char letter : name)
				file.push_back(std::isalnum(static_cast<unsigned char>(letter)) ? static_cast<char>(std::tolower(static_cast<unsigned char>(letter))) : '-');
			return file;
		}

		// The built-in flows as flow files, written the first time they are needed so a team can read, change and commit them.
		void EnsurePrFlowFiles(const std::filesystem::path& repoRoot)
		{
			std::error_code code;
			for (const PrFlow& flow : BuiltInPrFlows())
			{
				const std::filesystem::path file = PrFlowsFolder(repoRoot) / (PrFlowFileName(flow.name) + ".xml");
				if (std::filesystem::exists(file, code))
					continue;
				std::filesystem::create_directories(PrFlowsFolder(repoRoot), code);
				if (const std::unique_ptr<FlowGraph> graph = PrFlowToGraph(PrFlowRegistry(), flow))
					SaveFlow(*graph, file);
			}
		}
	}

	std::vector<PrFlow> LoadPrFlows(const std::filesystem::path& repoRoot)
	{
		EnsurePrFlowFiles(repoRoot);
		std::vector<PrFlow> flows = BuiltInPrFlows();
		std::error_code code;
		std::vector<std::filesystem::path> files;
		for (const auto& entry : std::filesystem::directory_iterator(PrFlowsFolder(repoRoot), code))
			if (entry.path().extension() == ".xml")
				files.push_back(entry.path());
		std::sort(files.begin(), files.end());
		for (const std::filesystem::path& file : files)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream all;
			all << stream.rdbuf();
			std::string error;
			std::optional<PrFlow> flow;
			if (all.str().find("FileType=\"RedSquirrelFlow\"") != std::string::npos || all.str().find("<RedSquirrelFlow") != std::string::npos)
			{
				const LoadedFlow loaded = FlowFromXml(PrFlowRegistry(), all.str());
				if (loaded.flow)
					flow = PrFlowFromGraph(*loaded.flow);
			}
			else
				flow = PrFlowFromXml(all.str(), error);   // the older single-purpose file
			if (flow)
			{
				const auto same = std::find_if(flows.begin(), flows.end(), [&](const PrFlow& other) { return other.name == flow->name; });
				if (same != flows.end())
					*same = *flow;
				else
					flows.push_back(*flow);
			}
		}
		return flows;
	}

	bool SavePrFlow(const std::filesystem::path& repoRoot, const PrFlow& flow, std::string& error)
	{
		const std::string file = PrFlowFileName(flow.name);
		if (file.empty())
		{
			error = "The playbook has no name";
			return false;
		}
		std::error_code code;
		std::filesystem::create_directories(PrFlowsFolder(repoRoot), code);
		const std::unique_ptr<FlowGraph> graph = PrFlowToGraph(PrFlowRegistry(), flow);
		if (!graph || !SaveFlow(*graph, PrFlowsFolder(repoRoot) / (file + ".xml")))
		{
			error = "The playbook file could not be written";
			return false;
		}
		return true;
	}
}
