#include "RedSquirrelChangeSet.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <set>
#include <sstream>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"

namespace redsquirrel
{
	namespace
	{
		struct ParsedSide
		{
			ParsedFile parsed;
			std::vector<std::string> lines;
		};

		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
				{
					line.pop_back();
				}
				lines.push_back(std::move(line));
			}
			return lines;
		}

		ParsedSide ParseSide(CppParser& parser, const std::string& relPath, const std::string& source)
		{
			ParsedSide side;
			if (!source.empty())
			{
				side.parsed = parser.Parse(relPath, source, LanguageFor(relPath));
				side.lines = SplitLines(source);
			}
			return side;
		}

		bool IsCallable(SymbolKind kind)
		{
			return kind == SymbolKind::Function || kind == SymbolKind::Method;
		}

		bool IsClassLike(SymbolKind kind)
		{
			return kind == SymbolKind::Class || kind == SymbolKind::Struct;
		}

		// Definitions of functions, classes and fields; prototypes follow their definitions.
		bool IsTracked(const SymbolInfo& symbol)
		{
			if (IsCallable(symbol.kind))
			{
				return symbol.isDefinition;
			}
			return IsClassLike(symbol.kind) || symbol.kind == SymbolKind::Field;
		}

		std::string CollapseSpaces(const std::string& text)
		{
			std::string collapsed;
			bool pendingSpace = false;
			for (const char letter : text)
			{
				if (letter == ' ' || letter == '\t' || letter == '\n' || letter == '\r')
				{
					pendingSpace = !collapsed.empty();
					continue;
				}
				if (pendingSpace && letter != ')' && letter != ',' && collapsed.back() != '(')
				{
					collapsed += ' ';
				}
				pendingSpace = false;
				collapsed += letter;
			}
			return collapsed;
		}

		// "void Move(int target) const" -> "(int target) const": what tells overloads apart.
		std::string ParameterText(const std::string& signature)
		{
			const std::size_t open = signature.find('(');
			return (open == std::string::npos ? std::string() : CollapseSpaces(signature.substr(open)));
		}

		std::string KeyOf(const SymbolInfo& symbol)
		{
			return (IsCallable(symbol.kind) ? symbol.qualifiedName + ParameterText(symbol.signature) : symbol.qualifiedName);
		}

		// The symbol's lines with indentation and blank lines dropped, so moving or re-indenting is no change.
		std::string BodyText(const ParsedSide& side, const SourceSpan& span)
		{
			std::string body;
			const int last = std::min<int>(span.endLine, static_cast<int>(side.lines.size()));
			for (int lineNumber = std::max(1, span.startLine); lineNumber <= last; ++lineNumber)
			{
				const std::string trimmed = CollapseSpaces(side.lines[static_cast<std::size_t>(lineNumber - 1)]);
				if (!trimmed.empty())
				{
					body += trimmed;
					body += '\n';
				}
			}
			return body;
		}

		std::vector<std::string> BasesOf(const ParsedSide& side, const std::string& qualifiedName)
		{
			std::vector<std::string> bases;
			for (const Inheritance& inheritance : side.parsed.inherits)
			{
				if (inheritance.derivedQualifiedName == qualifiedName)
				{
					bases.push_back(inheritance.baseName);
				}
			}
			std::sort(bases.begin(), bases.end());
			return bases;
		}

		bool IsTestPath(const std::string& relPath)
		{
			std::string lower = relPath;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return (lower.find("test") != std::string::npos);
		}

		std::vector<std::string> HandedToThreads(const ParsedSide& side, const std::string& qualifiedName)
		{
			std::set<std::string> handed;
			for (const PassedFunction& passed : side.parsed.passedFunctions)
			{
				if (passed.enclosingQualifiedName == qualifiedName)
				{
					handed.insert(passed.name);
				}
			}
			return { handed.begin(), handed.end() };
		}

		ChangedSymbol Describe(const SymbolInfo& symbol, SymbolChange change, const std::string& relPath)
		{
			ChangedSymbol changed;
			changed.qualifiedName = symbol.qualifiedName;
			changed.name = symbol.name;
			changed.kind = SymbolKindName(symbol.kind);
			changed.change = change;
			changed.relPath = relPath;
			return changed;
		}

		struct GitOutput
		{
			bool ok = false;
			std::string text;
		};

		GitOutput Git(const std::filesystem::path& root, std::vector<std::string> arguments)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			const ProcessResult run = RunProcess("git", arguments, root);
			return { run.Succeeded(), run.Succeeded() ? run.output : run.errors };
		}

		std::string FirstLine(const std::string& text)
		{
			return text.substr(0, text.find_first_of("\r\n"));
		}

		bool IsSourceFile(const std::string& relPath)
		{
			const Language language = LanguageFor(relPath);
			return language == Language::Cpp || language == Language::C || language == Language::Header;
		}

		std::string NameList(const std::vector<std::string>& names, std::size_t most = 4)
		{
			std::string text;
			for (std::size_t index = 0; index < names.size() && index < most; ++index)
			{
				text += (index == 0 ? "`" : ", `") + names[index] + "`";
			}
			if (names.size() > most)
			{
				text += " and " + std::to_string(names.size() - most) + " more";
			}
			return text;
		}

		void AddChecks(ChangeSet& changeSet)
		{
			for (const ChangedSymbol& symbol : changeSet.symbols)
			{
				const bool callable = symbol.kind == "function" || symbol.kind == "method";
				std::vector<std::string> outsideCallers;
				for (const ImpactCaller& caller : symbol.callers)
				{
					if (!caller.changedToo)
					{
						outsideCallers.push_back(caller.name);
					}
				}

				if (symbol.change == SymbolChange::SignatureChanged && callable && !outsideCallers.empty())
				{
					changeSet.checks.push_back({ "watch", "`" + symbol.qualifiedName + "` changed its signature; " +
						std::to_string(outsideCallers.size()) + " callers are outside this change: " + NameList(outsideCallers),
						symbol.qualifiedName });
				}
				if (symbol.change == SymbolChange::Removed && callable && !symbol.callers.empty())
				{
					std::vector<std::string> names;
					for (const ImpactCaller& caller : symbol.callers)
					{
						names.push_back(caller.name);
					}
					changeSet.checks.push_back({ "watch", "`" + symbol.qualifiedName + "` was removed, but the index still has callers: " +
						NameList(names) + " (if the index describes the base, re-index the head)", symbol.qualifiedName });
				}
				if (symbol.change == SymbolChange::BasesChanged)
				{
					std::string text = "`" + symbol.qualifiedName + "` now derives from " +
						(symbol.headBases.empty() ? std::string("nothing") : NameList(symbol.headBases)) + " (was " +
						(symbol.baseBases.empty() ? std::string("nothing") : NameList(symbol.baseBases)) + ")";
					if (!symbol.derived.empty())
					{
						text += "; classes built on it: " + NameList(symbol.derived);
					}
					changeSet.checks.push_back({ "watch", text, symbol.qualifiedName });
				}
				const bool bodyOrSignature = symbol.change == SymbolChange::BodyChanged || symbol.change == SymbolChange::SignatureChanged;
				if (bodyOrSignature && !symbol.overrides.empty())
				{
					changeSet.checks.push_back({ "info", "`" + symbol.qualifiedName + "` is overridden in " + NameList(symbol.overrides) +
						": do they still agree?", symbol.qualifiedName });
				}
				if (bodyOrSignature && callable && symbol.testsReaching.empty() && !IsTestPath(symbol.relPath))
				{
					changeSet.checks.push_back({ "info", "No test reaches `" + symbol.qualifiedName + "`.", symbol.qualifiedName });
				}
				if (!symbol.handsToThreads.empty() && symbol.change != SymbolChange::Removed)
				{
					changeSet.checks.push_back({ "thread", "`" + symbol.qualifiedName + "` hands " + NameList(symbol.handsToThreads) +
						" on to run elsewhere (a thread or a callback): check what they share.", symbol.qualifiedName });
				}
			}
		}

		void AddImpact(ChangeSet& changeSet, Database& database, const std::string& repositoryId, const ChangeSetOptions& options)
		{
			GraphQueries graph(database, options.minConfidence);
			std::set<std::string> changedNames;
			for (const ChangedSymbol& symbol : changeSet.symbols)
			{
				changedNames.insert(symbol.qualifiedName);
			}

			for (ChangedSymbol& symbol : changeSet.symbols)
			{
				if (symbol.change == SymbolChange::Added && symbol.kind != "method")
				{
					continue;   // nothing in the index knows it yet
				}
				if (symbol.kind == "function" || symbol.kind == "method")
				{
					if (symbol.change != SymbolChange::Added)
					{
						for (const GraphRow& row : graph.CallersOf(repositoryId, symbol.qualifiedName, options.callersPerSymbol))
						{
							symbol.callers.push_back({ row.name, row.relPath, row.line, changedNames.contains(row.name) });
						}
						symbol.callerPaths = FindCallerPaths(database, repositoryId, symbol.qualifiedName, options.minConfidence,
							options.callerPaths, options.callerPathDepth);
						std::set<std::string> tests;
						for (const CallerPath& path : symbol.callerPaths.paths)
						{
							if (path.test && !path.names.empty())
							{
								tests.insert(path.names.front());
							}
						}
						symbol.testsReaching.assign(tests.begin(), tests.end());
					}
					if (symbol.kind == "method")
					{
						const std::size_t scope = symbol.qualifiedName.rfind("::");
						if (scope == std::string::npos)
						{
							continue;
						}
						const std::string owner = symbol.qualifiedName.substr(0, scope);
						for (const GraphRow& derived : graph.ClassDescendants(repositoryId, owner))
						{
							symbol.derived.push_back(derived.name);
							for (const GraphRow& method : graph.ClassMethods(repositoryId, derived.name))
							{
								if (method.name == derived.name + "::" + symbol.name)
								{
									symbol.overrides.push_back(method.name);
								}
							}
						}
					}
				}
				else if (symbol.kind == "class" || symbol.kind == "struct")
				{
					for (const GraphRow& derived : graph.ClassDescendants(repositoryId, symbol.qualifiedName))
					{
						symbol.derived.push_back(derived.name);
					}
				}

				// A declaration and a definition give the same name twice.
				for (std::vector<std::string>* names : { &symbol.derived, &symbol.overrides })
				{
					std::sort(names->begin(), names->end());
					names->erase(std::unique(names->begin(), names->end()), names->end());
				}
			}

			// The parser names every argument of a hand-over macro (CREATE_THREAD(threadVariable, Worker));
			// only the ones the index knows as symbols are functions.
			for (ChangedSymbol& symbol : changeSet.symbols)
			{
				std::erase_if(symbol.handsToThreads, [&](const std::string& name) {
					// Every argument that is not a local is named: keep only the ones the index knows as functions.
					const std::optional<GraphRow> found = graph.Locate(repositoryId, name);
					if (!found || (found->detail != "function" && found->detail != "method"))
					{
						return true;
					}
					const auto lastName = [](const std::string& qualified) {
						const std::size_t colons = qualified.rfind("::");
						return (colons == std::string::npos ? qualified : qualified.substr(colons + 2));
					};
					return (lastName(found->name) != lastName(name));   // Locate also finds near names (Commands for commands)
				});
			}
		}
	}

	const char* SymbolChangeName(SymbolChange change)
	{
		switch (change)
		{
		case SymbolChange::Added: return "added";
		case SymbolChange::Removed: return "removed";
		case SymbolChange::BodyChanged: return "body changed";
		case SymbolChange::SignatureChanged: return "signature changed";
		case SymbolChange::BasesChanged: return "bases changed";
		}
		return "changed";
	}

	std::vector<ChangedSymbol> CompareParsedFiles(const std::string& relPath, const std::string& baseSource, const std::string& headSource)
	{
		CppParser parser;
		const ParsedSide baseSide = ParseSide(parser, relPath, baseSource);
		const ParsedSide headSide = ParseSide(parser, relPath, headSource);

		auto collect = [](const ParsedSide& side) {
			std::map<std::string, const SymbolInfo*> byKey;
			for (const SymbolInfo& symbol : side.parsed.symbols)
			{
				if (IsTracked(symbol))
				{
					byKey.emplace(KeyOf(symbol), &symbol);   // the first of two identical keys (#ifdef branches) wins
				}
			}
			return byKey;
		};
		const auto baseSymbols = collect(baseSide);
		const auto headSymbols = collect(headSide);

		std::vector<ChangedSymbol> changes;
		std::vector<const SymbolInfo*> onlyInBase;
		std::vector<const SymbolInfo*> onlyInHead;

		for (const auto& [key, headSymbol] : headSymbols)
		{
			const auto found = baseSymbols.find(key);
			if (found == baseSymbols.end())
			{
				onlyInHead.push_back(headSymbol);
				continue;
			}
			const SymbolInfo& baseSymbol = *found->second;
			std::optional<SymbolChange> change;
			if (IsClassLike(headSymbol->kind))
			{
				if (BasesOf(baseSide, key) != BasesOf(headSide, key))
				{
					change = SymbolChange::BasesChanged;   // member bodies are reported as their own symbols
				}
			}
			else if (headSymbol->kind == SymbolKind::Field)
			{
				if (CollapseSpaces(baseSymbol.signature) != CollapseSpaces(headSymbol->signature))
				{
					change = SymbolChange::SignatureChanged;
				}
			}
			else if (BodyText(baseSide, baseSymbol.span) != BodyText(headSide, headSymbol->span))
			{
				change = SymbolChange::BodyChanged;
			}
			if (!change)
			{
				continue;
			}
			ChangedSymbol changed = Describe(*headSymbol, *change, relPath);
			changed.baseLine = baseSymbol.span.startLine;
			changed.headLine = headSymbol->span.startLine;
			changed.baseSignature = baseSymbol.signature;
			changed.headSignature = headSymbol->signature;
			changed.baseBases = BasesOf(baseSide, key);
			changed.headBases = BasesOf(headSide, key);
			changed.handsToThreads = HandedToThreads(headSide, headSymbol->qualifiedName);
			changes.push_back(std::move(changed));
		}
		for (const auto& [key, baseSymbol] : baseSymbols)
		{
			if (!headSymbols.contains(key))
			{
				onlyInBase.push_back(baseSymbol);
			}
		}

		// One overload left on each side under the same name: its parameters changed.
		std::map<std::string, std::pair<std::vector<const SymbolInfo*>, std::vector<const SymbolInfo*>>> byName;
		for (const SymbolInfo* symbol : onlyInBase)
		{
			byName[symbol->qualifiedName].first.push_back(symbol);
		}
		for (const SymbolInfo* symbol : onlyInHead)
		{
			byName[symbol->qualifiedName].second.push_back(symbol);
		}
		for (const auto& [qualifiedName, sides] : byName)
		{
			const auto& [baseList, headList] = sides;
			if (baseList.size() == 1 && headList.size() == 1)
			{
				ChangedSymbol changed = Describe(*headList[0], SymbolChange::SignatureChanged, relPath);
				changed.baseLine = baseList[0]->span.startLine;
				changed.headLine = headList[0]->span.startLine;
				changed.baseSignature = baseList[0]->signature;
				changed.headSignature = headList[0]->signature;
				changed.handsToThreads = HandedToThreads(headSide, qualifiedName);
				changes.push_back(std::move(changed));
				continue;
			}
			for (const SymbolInfo* symbol : baseList)
			{
				ChangedSymbol changed = Describe(*symbol, SymbolChange::Removed, relPath);
				changed.baseLine = symbol->span.startLine;
				changed.baseSignature = symbol->signature;
				changed.baseBases = BasesOf(baseSide, symbol->qualifiedName);
				changes.push_back(std::move(changed));
			}
			for (const SymbolInfo* symbol : headList)
			{
				ChangedSymbol changed = Describe(*symbol, SymbolChange::Added, relPath);
				changed.headLine = symbol->span.startLine;
				changed.headSignature = symbol->signature;
				changed.headBases = BasesOf(headSide, symbol->qualifiedName);
				changed.handsToThreads = HandedToThreads(headSide, symbol->qualifiedName);
				changes.push_back(std::move(changed));
			}
		}

		std::sort(changes.begin(), changes.end(), [](const ChangedSymbol& left, const ChangedSymbol& right) {
			const int leftLine = left.headLine != 0 ? left.headLine : left.baseLine;
			const int rightLine = right.headLine != 0 ? right.headLine : right.baseLine;
			return (leftLine != rightLine ? leftLine < rightLine : left.qualifiedName < right.qualifiedName);
		});
		return changes;
	}

	ChangeSet BuildChangeSet(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& base, const std::string& head, const ChangeSetOptions& options)
	{
		ChangeSet changeSet;
		changeSet.base = base;
		if (!IsSafeRef(base) || !IsSafeRef(head))
		{
			changeSet.error = "not a branch or commit name: " + (IsSafeRef(base) ? head : base);
			return changeSet;
		}

		const GitOutput mergeBase = Git(root, { "merge-base", base, head });
		const GitOutput headCommit = Git(root, { "rev-parse", "--short", head });
		if (!mergeBase.ok || !headCommit.ok)
		{
			changeSet.error = "git could not compare " + base + " and " + head + ": " + FirstLine(mergeBase.ok ? headCommit.text : mergeBase.text);
			return changeSet;
		}
		const std::string from = FirstLine(mergeBase.text);
		changeSet.mergeBase = from.substr(0, 9);
		changeSet.head = FirstLine(headCommit.text);

		const GitOutput status = Git(root, { "diff", "--name-status", "-M", from, head });
		if (!status.ok)
		{
			changeSet.error = "git diff failed: " + FirstLine(status.text);
			return changeSet;
		}

		std::istringstream lines(status.text);
		for (std::string line; std::getline(lines, line);)
		{
			std::vector<std::string> fields;
			std::istringstream parts(line);
			for (std::string field; std::getline(parts, field, '\t');)
			{
				fields.push_back(field);
			}
			if (fields.size() < 2 || fields[0].empty())
			{
				continue;
			}
			const char kind = fields[0][0];
			const std::string oldPath = fields[1];
			const std::string newPath = fields.size() >= 3 ? fields[2] : fields[1];
			if (!IsSourceFile(newPath) && !IsSourceFile(oldPath))
			{
				continue;
			}

			std::string baseSource;
			std::string headSource;
			bool readable = true;
			if (kind != 'A')
			{
				const GitOutput content = Git(root, { "show", from + ":" + oldPath });
				readable = readable && content.ok;
				baseSource = content.ok ? content.text : std::string();
			}
			if (kind != 'D')
			{
				const GitOutput content = Git(root, { "show", head + ":" + newPath });
				readable = readable && content.ok;
				headSource = content.ok ? content.text : std::string();
			}
			const std::string relPath = kind == 'D' ? oldPath : newPath;
			if (!readable)
			{
				changeSet.unparsedFiles.push_back(relPath);
				continue;
			}
			changeSet.files.push_back(relPath);
			for (ChangedSymbol& symbol : CompareParsedFiles(relPath, baseSource, headSource))
			{
				changeSet.symbols.push_back(std::move(symbol));
			}
		}

		AddImpact(changeSet, database, repositoryId, options);
		AddChecks(changeSet);
		return changeSet;
	}

	std::vector<TestReach> TestsForChange(const ChangeSet& changeSet)
	{
		std::map<std::string, std::set<std::string>> reached;
		for (const ChangedSymbol& symbol : changeSet.symbols)
		{
			for (const std::string& test : symbol.testsReaching)
			{
				reached[test].insert(symbol.qualifiedName);
			}
		}
		std::vector<TestReach> tests;
		for (const auto& [test, symbols] : reached)
		{
			tests.push_back({ test, { symbols.begin(), symbols.end() } });
		}
		std::stable_sort(tests.begin(), tests.end(), [](const TestReach& left, const TestReach& right) { return left.symbols.size() > right.symbols.size(); });
		return tests;
	}

	std::string ChangeSetToMarkdown(const ChangeSet& changeSet)
	{
		std::ostringstream out;
		out << "# Change set: " << changeSet.base << " (" << changeSet.mergeBase << ") to " << changeSet.head << "\n\n";
		if (!changeSet.error.empty())
		{
			out << "Could not build it: " << changeSet.error << "\n";
			return out.str();
		}
		out << changeSet.symbols.size() << " changed symbols in " << changeSet.files.size() << " files.\n\n";

		if (!changeSet.symbols.empty())
		{
			out << "| Change | Symbol | Where | Callers | Tests reaching it |\n|---|---|---|---|---|\n";
			for (const ChangedSymbol& symbol : changeSet.symbols)
			{
				const int line = symbol.headLine != 0 ? symbol.headLine : symbol.baseLine;
				out << "| " << SymbolChangeName(symbol.change) << " | `" << symbol.qualifiedName << "` " << symbol.kind << " | "
					<< symbol.relPath << ":" << line << " | " << symbol.callers.size() << " | "
					<< (symbol.testsReaching.empty() ? std::string("–") : NameList(symbol.testsReaching, 3)) << " |\n";
			}
		}

		if (!changeSet.checks.empty())
		{
			out << "\n## Checks\n\n";
			for (const ChangeSetCheck& check : changeSet.checks)
			{
				out << "- **" << check.tone << "**: " << check.text << "\n";
			}
		}

		const std::vector<TestReach> tests = TestsForChange(changeSet);
		out << "\n## Tests to run\n\n";
		if (tests.empty())
		{
			out << "No test reaches the changed symbols through the index.\n";
		}
		for (const TestReach& test : tests)
		{
			out << "- `" << test.test << "`: " << NameList(test.symbols) << "\n";
		}

		for (const ChangedSymbol& symbol : changeSet.symbols)
		{
			if (symbol.change != SymbolChange::SignatureChanged || symbol.baseSignature.empty())
			{
				continue;
			}
			out << "\n### `" << symbol.qualifiedName << "`\n\n```cpp\n- " << CollapseSpaces(symbol.baseSignature) << "\n+ "
				<< CollapseSpaces(symbol.headSignature) << "\n```\n";
		}
		if (!changeSet.unparsedFiles.empty())
		{
			out << "\nNot compared (could not be read at one side): " << NameList(changeSet.unparsedFiles, 8) << "\n";
		}
		return out.str();
	}

	Json ChangeSetToJson(const ChangeSet& changeSet)
	{
		Json symbols = Json::array();
		for (const ChangedSymbol& symbol : changeSet.symbols)
		{
			Json callers = Json::array();
			for (const ImpactCaller& caller : symbol.callers)
			{
				callers.push_back({ { "name", caller.name }, { "relPath", caller.relPath }, { "line", caller.line }, { "changedToo", caller.changedToo } });
			}
			symbols.push_back({
				{ "qualifiedName", symbol.qualifiedName },
				{ "kind", symbol.kind },
				{ "change", SymbolChangeName(symbol.change) },
				{ "relPath", symbol.relPath },
				{ "baseLine", symbol.baseLine },
				{ "headLine", symbol.headLine },
				{ "baseSignature", symbol.baseSignature },
				{ "headSignature", symbol.headSignature },
				{ "baseBases", symbol.baseBases },
				{ "headBases", symbol.headBases },
				{ "callers", callers },
				{ "callerPaths", CallerPathsToJson(symbol.callerPaths) },
				{ "testsReaching", symbol.testsReaching },
				{ "derived", symbol.derived },
				{ "overrides", symbol.overrides },
				{ "handsToThreads", symbol.handsToThreads },
			});
		}
		Json checks = Json::array();
		for (const ChangeSetCheck& check : changeSet.checks)
		{
			checks.push_back({ { "tone", check.tone }, { "text", check.text }, { "qualifiedName", check.qualifiedName } });
		}
		Json tests = Json::array();
		for (const TestReach& test : TestsForChange(changeSet))
		{
			tests.push_back({ { "test", test.test }, { "symbols", test.symbols } });
		}
		return {
			{ "format", "rs-changeset/1" },
			{ "base", changeSet.base },
			{ "mergeBase", changeSet.mergeBase },
			{ "head", changeSet.head },
			{ "files", changeSet.files },
			{ "unparsedFiles", changeSet.unparsedFiles },
			{ "symbols", symbols },
			{ "checks", checks },
			{ "tests", tests },
			{ "error", changeSet.error },
		};
	}

	std::string ChangeSetSection(const ChangeSet& changeSet, std::size_t limit)
	{
		if (!changeSet.error.empty() || changeSet.symbols.empty())
		{
			return {};
		}
		std::istringstream lines(ChangeSetToMarkdown(changeSet));
		std::string section;
		for (std::string line; std::getline(lines, line);)
		{
			if (!line.empty() && line[0] == '#')
			{
				line.insert(0, "#");
			}
			if (section.size() + line.size() + 1 > limit)
			{
				section += "\n… (the change set is cut here; run `change_set` for all of it)\n";
				break;
			}
			section += line + "\n";
		}
		return section;
	}
}
