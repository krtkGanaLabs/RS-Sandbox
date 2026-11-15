#include "RedSquirrelReviewHeuristics.h"

#include <algorithm>
#include <cctype>
#include <regex>

namespace redsquirrel
{
	namespace
	{
		bool IsIdentifierChar(char letter)
		{
			return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_');
		}

		std::string Trim(const std::string& text)
		{
			std::size_t first = 0;
			std::size_t last = text.size();
			while (first < last && std::isspace(static_cast<unsigned char>(text[first])) != 0)
				++first;
			while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1])) != 0)
				--last;
			return text.substr(first, last - first);
		}

		const ReviewFunctionSpan* FunctionAt(const ReviewFileInput& file, int line)
		{
			for (const ReviewFunctionSpan& function : file.functions)
				if (line >= function.startLine && line <= function.endLine)
					return &function;
			return nullptr;
		}

		ReviewFinding Make(const ReviewFileInput& file, int line, const std::string& rule, const std::string& severity, const std::string& reason, const ReviewFunctionSpan* function)
		{
			ReviewFinding finding;
			finding.path = file.path;
			finding.line = line;
			finding.rule = rule;
			finding.severity = severity;
			finding.reason = reason;
			const auto text = file.lines.find(line);
			finding.evidence = (text == file.lines.end() ? std::string() : Trim(text->second));
			finding.source = "rules";
			finding.confidence = "medium";
			if (function != nullptr)
				finding.symbol = function->qualifiedName;
			finding.id = ReviewFindingId(rule, file.path, line);
			return finding;
		}

		bool Keyword(const std::string& word)
		{
			static const char* const words[] = { "return", "delete", "new", "throw", "goto", "else", "case", "co_return", "co_yield", "co_await", "typedef", "using",
				"namespace", "sizeof", "typeid", "public", "private", "protected", "class", "struct", "enum", "union", "template", "typename", "default", "do", "if", "while",
				"switch", "catch", "try", "operator", "friend", "virtual", "explicit", "inline", "extern" };
			return std::any_of(std::begin(words), std::end(words), [&word](const char* known) { return word == known; });
		}

		bool AllUpper(const std::string& name)
		{
			return std::none_of(name.begin(), name.end(), [](unsigned char letter) { return std::islower(letter) != 0; });
		}

		// The word at text[at..] that is `word`, with no identifier character around it.
		bool WordAt(const std::string& text, std::size_t at, const char* word)
		{
			const std::string expected(word);
			if (text.compare(at, expected.size(), expected) != 0)
				return false;
			if (at > 0 && IsIdentifierChar(text[at - 1]))
				return false;
			const std::size_t after = at + expected.size();
			return (after >= text.size() || !IsIdentifierChar(text[after]));
		}

		std::size_t SkipSpaces(const std::string& text, std::size_t at)
		{
			while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])) != 0)
				++at;
			return at;
		}

		char PreviousSignificant(const std::string& text, std::size_t at)
		{
			while (at > 0)
			{
				--at;
				if (std::isspace(static_cast<unsigned char>(text[at])) == 0)
					return text[at];
			}
			return '\0';
		}

		bool EndsWithWord(const std::string& text, std::size_t end, const char* word)
		{
			const std::string expected(word);
			std::size_t last = end;
			while (last > 0 && std::isspace(static_cast<unsigned char>(text[last - 1])) != 0)
				--last;
			if (last < expected.size())
				return false;
			const std::size_t begin = last - expected.size();
			return (text.compare(begin, expected.size(), expected) == 0 && (begin == 0 || !IsIdentifierChar(text[begin - 1])));
		}

		// What the line allocates or frees by hand, or empty: "new char[64]", "delete[] text", "malloc(".
		std::string RawMemoryUse(const std::string& code)
		{
			for (std::size_t at = 0; at < code.size(); ++at)
			{
				if (!std::isalpha(static_cast<unsigned char>(code[at])))
					continue;
				if (WordAt(code, at, "new"))
				{
					if (EndsWithWord(code, at, "operator"))
						continue;
					const std::size_t next = SkipSpaces(code, at + 3);
					if (next >= code.size() || code[next] == '(')   // placement new, or the word on its own
						continue;
					if (std::isalpha(static_cast<unsigned char>(code[next])) != 0 || code[next] == '_' || code[next] == ':')
					{
						std::size_t end = next;
						while (end < code.size() && (IsIdentifierChar(code[end]) || code[end] == ':' || code[end] == '<' || code[end] == '>' || code[end] == '[' || code[end] == ']' || code[end] == ' '))
							++end;
						return Trim(code.substr(at, end - at));
					}
				}
				else if (WordAt(code, at, "delete"))
				{
					if (EndsWithWord(code, at, "operator") || PreviousSignificant(code, at) == '=')
						continue;   // operator delete, or a deleted function: "= delete"
					std::size_t next = SkipSpaces(code, at + 6);
					bool array = false;
					if (next < code.size() && code[next] == '[')
					{
						const std::size_t close = code.find(']', next);
						if (close == std::string::npos)
							continue;
						array = true;
						next = SkipSpaces(code, close + 1);
					}
					if (next < code.size() && (IsIdentifierChar(code[next]) || code[next] == '(' || code[next] == '*'))
						return (array ? "delete[]" : "delete");
				}
				else
				{
					for (const char* name : { "malloc", "calloc", "realloc", "free" })
					{
						if (!WordAt(code, at, name))
							continue;
						const std::size_t after = SkipSpaces(code, at + std::string(name).size());
						if (after >= code.size() || code[after] != '(')
							continue;
						// a member (x.free()) or another scope's name is not the C function; std:: is
						if (at >= 1 && (code[at - 1] == '.' || (code[at - 1] == '>' && at >= 2 && code[at - 2] == '-')))
							continue;
						if (at >= 2 && code[at - 1] == ':' && code[at - 2] == ':' && !(at >= 5 && code.compare(at - 5, 5, "std::") == 0))
							continue;
						return std::string(name) + "(";
					}
				}
			}
			return std::string();
		}
	}

	std::string ReviewCodeOnly(const std::string& line, bool& inBlockComment)
	{
		std::string code;
		for (std::size_t at = 0; at < line.size(); ++at)
		{
			if (inBlockComment)
			{
				if (line.compare(at, 2, "*/") == 0)
				{
					inBlockComment = false;
					++at;
				}
				continue;
			}
			if (line.compare(at, 2, "//") == 0)
				break;
			if (line.compare(at, 2, "/*") == 0)
			{
				inBlockComment = true;
				++at;
				continue;
			}
			if (line[at] == '"' || line[at] == '\'')
			{
				const char quote = line[at];
				code += quote;
				for (++at; at < line.size() && line[at] != quote; ++at)
					if (line[at] == '\\')
						++at;
				code += quote;
				continue;
			}
			code += line[at];
		}
		return code;
	}

	std::string ReviewFunctionKey(const std::string& path, const std::string& qualifiedName)
	{
		return path + "|" + qualifiedName;
	}

	std::vector<ReviewFunctionSpan> ReviewChangedFunctions(const std::vector<ReviewFunctionSpan>& allFunctions, const std::set<int>& changedLines,
		const std::vector<std::string>& removedLines, const std::map<int, std::string>& signatureLines)
	{
		std::vector<ReviewFunctionSpan> changed;
		for (ReviewFunctionSpan function : allFunctions)
		{
			if (function.endLine < function.startLine)
				continue;
			int added = 0;
			for (int line = function.startLine; line <= function.endLine; ++line)
				added += (changedLines.count(line) != 0 ? 1 : 0);
			if (added == 0)
				continue;
			function.isNew = (added == function.endLine - function.startLine + 1);
			function.signatureChanged = false;
			if (!function.isNew && changedLines.count(function.startLine) != 0)
			{
				// The signature line is new text while the function is old: a removed line with the same name( is its old signature.
				const auto now = signatureLines.find(function.startLine);
				const std::string needle = function.name + "(";
				for (const std::string& old : removedLines)
					if (old.find(needle) != std::string::npos && (now == signatureLines.end() || Trim(old) != Trim(now->second)))
					{
						function.signatureChanged = true;
						break;
					}
			}
			changed.push_back(std::move(function));
		}
		return changed;
	}

	std::vector<ReviewFinding> HeuristicNamingLocal(const ReviewFileInput& file)
	{
		static const std::regex declaration(
			R"(^\s*(?:for\s*\(\s*)?(?:(?:const|static|constexpr|volatile|unsigned|signed|register)\s+)*([A-Za-z_][A-Za-z0-9_:]*(?:\s*<[^;=(){}]*>)?)(?:\s*(?:\*|&&|&))*\s+(?:(?:\*|&&|&)\s*)*([A-Za-z0-9]+(?:_[A-Za-z0-9]+)+)\s*(=|;|\{|\[|,|\)|:))");
		std::vector<ReviewFinding> findings;
		bool inBlock = false;
		for (const auto& [number, text] : file.lines)
		{
			const std::string code = ReviewCodeOnly(text, inBlock);
			const ReviewFunctionSpan* function = FunctionAt(file, number);
			if (function == nullptr || number <= function->startLine)
				continue;   // the signature line holds parameters, not locals
			std::smatch match;
			if (!std::regex_search(code, match, declaration))
				continue;
			const std::string type = match[1].str();
			const std::string name = match[2].str();
			if (Keyword(type) || AllUpper(name))
				continue;
			findings.push_back(Make(file, number, "h-naming-local", "warning",
				"The local variable " + name + " has an underscore in its name. The team writes local variables in camelCase, for example " + [&name]
				{
					std::string camel;
					bool upper = false;
					for (const char letter : name)
					{
						if (letter == '_')
							upper = true;
						else
						{
							camel += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(letter))) : letter;
							upper = false;
						}
					}
					return camel;
				}() + ".", function));
		}
		return findings;
	}

	std::vector<ReviewFinding> HeuristicRawNew(const ReviewFileInput& file)
	{
		std::vector<ReviewFinding> findings;
		bool inBlock = false;
		for (const auto& [number, text] : file.lines)
		{
			const std::string code = ReviewCodeOnly(text, inBlock);
			const ReviewFunctionSpan* function = FunctionAt(file, number);
			if (function == nullptr)
				continue;
			const std::string use = RawMemoryUse(code);
			if (use.empty())
				continue;
			const bool freeing = (use.rfind("delete", 0) == 0 || use == "free(");
			findings.push_back(Make(file, number, "h-raw-new", "warning",
				std::string("The ") + (freeing ? "manual release" : "manual allocation") + " `" + use + "` is a raw memory call. The guidelines say no raw new/delete: use std::make_unique, a container or an object on the stack, "
				"so the memory is released on every path out of " + function->name + ".", function));
		}
		return findings;
	}

	std::vector<ReviewFinding> HeuristicNoTest(const std::vector<ReviewFunctionUse>& uses, const std::set<std::string>& flagged)
	{
		std::vector<ReviewFinding> findings;
		for (const ReviewFunctionUse& use : uses)
		{
			if (use.inTestFile || use.function.name == "main" || use.function.name == "wmain" || use.function.name == "WinMain")
				continue;
			if (flagged.count(ReviewFunctionKey(use.path, use.function.qualifiedName)) != 0)
				continue;
			const bool tested = (use.testsReaching > 0 || std::any_of(use.callers.begin(), use.callers.end(), [](const ReviewUseCaller& caller) { return caller.isTest; }));
			if (tested)
				continue;
			ReviewFinding finding;
			finding.path = use.path;
			finding.line = use.function.startLine;
			finding.rule = "h-no-test";
			finding.severity = "note";
			finding.confidence = "medium";
			finding.symbol = use.function.qualifiedName;
			finding.reason = std::string(use.function.isNew ? "The new function " : "The changed function ") + use.function.qualifiedName + " has no caller that is a test. A test that calls it would show the change works.";
			if (!use.callers.empty())
				finding.evidence = "called from " + use.callers.front().name + ", no test";
			else
				finding.evidence = "no caller found, no test";
			finding.id = ReviewFindingId(finding.rule, finding.path, finding.line);
			findings.push_back(std::move(finding));
		}
		return findings;
	}

	std::vector<ReviewFinding> HeuristicChangedSignature(const std::vector<ReviewFunctionUse>& uses)
	{
		std::vector<ReviewFinding> findings;
		for (const ReviewFunctionUse& use : uses)
		{
			if (!use.function.signatureChanged)
				continue;
			const auto stale = std::find_if(use.callers.begin(), use.callers.end(), [](const ReviewUseCaller& caller) { return !caller.changedToo && !caller.isTest; });
			if (stale == use.callers.end())
				continue;
			ReviewFinding finding;
			finding.path = use.path;
			finding.line = use.function.startLine;
			finding.rule = "h-callers-changed-signature";
			finding.severity = "warning";
			finding.confidence = "medium";
			finding.symbol = use.function.qualifiedName;
			finding.reason = "The signature of " + use.function.qualifiedName + " changed, but its caller " + stale->name + " (" + stale->path + ":" + std::to_string(stale->line)
				+ ") is not changed in this branch. Check that the call still means the same.";
			finding.evidence = "called from " + stale->name + " at " + stale->path + ":" + std::to_string(stale->line) + ", not changed in this branch";
			finding.id = ReviewFindingId(finding.rule, finding.path, finding.line);
			findings.push_back(std::move(finding));
		}
		return findings;
	}
}
