#include "RedSquirrelChangeSet.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelGitRunCache.h"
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
			return IsClassLike(symbol.kind);   // variables and objects are not changes of their own; the functions using them are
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

		// ---- prototypes: a declaration can change while its definition does not --------------------------

		// The ')' closing the '(' at `open`, or npos.
		std::size_t MatchingClose(const std::string& text, std::size_t open)
		{
			int depth = 0;
			for (std::size_t index = open; index < text.size(); ++index)
			{
				if (text[index] == '(')
				{
					++depth;
				}
				else if (text[index] == ')' && --depth == 0)
				{
					return index;
				}
			}
			return std::string::npos;
		}

		struct DeclarationParts
		{
			std::set<std::string> leading;    // virtual, static, explicit, ...
			std::string returnType;
			std::vector<std::string> parameters;   // as written, defaults included
			std::set<std::string> trailing;   // const, noexcept, override, final, = 0, ...
		};

		DeclarationParts SplitDeclaration(const std::string& text, const std::string& name)
		{
			static const std::set<std::string> leadingWords = { "virtual", "static", "explicit", "inline", "constexpr", "consteval",
				"friend", "[[nodiscard]]" };
			static const std::set<std::string> trailingWords = { "const", "volatile", "noexcept", "override", "final", "&", "&&" };

			DeclarationParts parts;
			// The name as a whole word followed by '(': not the same letters inside the return type (MoveResult Move()).
			std::size_t namePosition = std::string::npos;
			for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
			{
				const bool wordStart = at == 0 || !(std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_');
				const std::size_t after = text.find_first_not_of(' ', at + name.size());
				if (wordStart && after != std::string::npos && text[after] == '(')
				{
					namePosition = at;
					break;
				}
			}
			const std::size_t open = text.find('(', namePosition == std::string::npos ? 0 : namePosition);
			const std::size_t close = open == std::string::npos ? std::string::npos : MatchingClose(text, open);
			if (close == std::string::npos)
			{
				parts.returnType = text;
				return parts;
			}

			std::istringstream leadingWordsIn(text.substr(0, namePosition == std::string::npos ? open : namePosition));
			for (std::string word; leadingWordsIn >> word;)
			{
				if (leadingWords.contains(word))
				{
					parts.leading.insert(word);
				}
				else
				{
					parts.returnType += (parts.returnType.empty() ? "" : " ") + word;
				}
			}

			int depth = 0;
			std::string parameter;
			for (std::size_t index = open + 1; index < close; ++index)
			{
				const char letter = text[index];
				depth += (letter == '(' || letter == '<' || letter == '{' || letter == '[') ? 1 : 0;
				depth -= (letter == ')' || letter == '>' || letter == '}' || letter == ']') ? 1 : 0;
				if (letter == ',' && depth == 0)
				{
					parts.parameters.push_back(CollapseSpaces(parameter));
					parameter.clear();
					continue;
				}
				parameter += letter;
			}
			if (!CollapseSpaces(parameter).empty())
			{
				parts.parameters.push_back(CollapseSpaces(parameter));
			}

			std::string tail = text.substr(close + 1);
			tail = tail.substr(0, tail.find_first_of(";{"));
			const std::size_t equals = tail.find('=');
			if (equals != std::string::npos)
			{
				parts.trailing.insert("= " + CollapseSpaces(tail.substr(equals + 1)));   // = 0, = delete, = default
				tail = tail.substr(0, equals);
			}
			std::istringstream trailingWordsIn(tail);
			for (std::string word; trailingWordsIn >> word;)
			{
				if (trailingWords.contains(word) || word.rfind("noexcept", 0) == 0)
				{
					parts.trailing.insert(word);
				}
			}
			return parts;
		}

		std::string WithoutDefault(const std::string& parameter)
		{
			int depth = 0;
			for (std::size_t index = 0; index < parameter.size(); ++index)
			{
				const char letter = parameter[index];
				depth += (letter == '(' || letter == '<' || letter == '{' || letter == '[') ? 1 : 0;
				depth -= (letter == ')' || letter == '>' || letter == '}' || letter == ']') ? 1 : 0;
				if (letter == '=' && depth == 0)
				{
					return CollapseSpaces(parameter.substr(0, index));
				}
			}
			return parameter;
		}

		// "`const` added", "`virtual` removed, default argument changed", or "prototype changed".
		std::string DeclarationDifference(const std::string& baseText, const std::string& headText, const std::string& name)
		{
			const DeclarationParts baseParts = SplitDeclaration(baseText, name);
			const DeclarationParts headParts = SplitDeclaration(headText, name);
			std::vector<std::string> notes;
			const auto compareWords = [&](const std::set<std::string>& before, const std::set<std::string>& after) {
				for (const std::string& word : after)
				{
					if (!before.contains(word))
					{
						notes.push_back("`" + word + "` added");
					}
				}
				for (const std::string& word : before)
				{
					if (!after.contains(word))
					{
						notes.push_back("`" + word + "` removed");
					}
				}
			};
			compareWords(baseParts.leading, headParts.leading);
			compareWords(baseParts.trailing, headParts.trailing);
			if (baseParts.returnType != headParts.returnType)
			{
				notes.push_back("return type `" + baseParts.returnType + "` to `" + headParts.returnType + "`");
			}
			if (baseParts.parameters != headParts.parameters)
			{
				std::vector<std::string> baseTypes;
				std::vector<std::string> headTypes;
				std::transform(baseParts.parameters.begin(), baseParts.parameters.end(), std::back_inserter(baseTypes), WithoutDefault);
				std::transform(headParts.parameters.begin(), headParts.parameters.end(), std::back_inserter(headTypes), WithoutDefault);
				notes.push_back(baseTypes == headTypes ? "default argument changed" : "parameters changed");
			}
			std::string text;
			for (const std::string& note : notes)
			{
				text += (text.empty() ? "" : ", ") + note;
			}
			return (text.empty() ? std::string("prototype changed") : text);
		}

		// Prototypes of the two sides whose text changed, matched by name (and by parameters among overloads).
		std::vector<ChangedSymbol> CompareDeclarations(const std::string& relPath, const ParsedSide& baseSide, const ParsedSide& headSide)
		{
			auto collect = [](const ParsedSide& side) {
				std::map<std::string, std::vector<const SymbolInfo*>> byName;
				for (const SymbolInfo& symbol : side.parsed.symbols)
				{
					if (IsCallable(symbol.kind) && !symbol.isDefinition)
					{
						byName[symbol.qualifiedName].push_back(&symbol);
					}
				}
				return byName;
			};
			const auto basePrototypes = collect(baseSide);
			const auto headPrototypes = collect(headSide);

			std::vector<ChangedSymbol> changes;
			for (const auto& [qualifiedName, headList] : headPrototypes)
			{
				const auto found = basePrototypes.find(qualifiedName);
				if (found == basePrototypes.end())
				{
					continue;   // a new prototype is reported with its definition
				}
				std::vector<const SymbolInfo*> baseLeft = found->second;
				std::vector<const SymbolInfo*> headLeft;
				for (const SymbolInfo* headSymbol : headList)
				{
					const std::string headText = BodyText(headSide, headSymbol->span);
					const auto same = std::find_if(baseLeft.begin(), baseLeft.end(),
						[&](const SymbolInfo* baseSymbol) { return BodyText(baseSide, baseSymbol->span) == headText; });
					if (same != baseLeft.end())
					{
						baseLeft.erase(same);
					}
					else
					{
						headLeft.push_back(headSymbol);
					}
				}

				for (const SymbolInfo* headSymbol : headLeft)
				{
					// One left on each side, or the overload with the same parameters.
					const SymbolInfo* baseSymbol = nullptr;
					if (baseLeft.size() == 1 && headLeft.size() == 1)
					{
						baseSymbol = baseLeft.front();
					}
					else
					{
						const auto sameKey = std::find_if(baseLeft.begin(), baseLeft.end(),
							[&](const SymbolInfo* candidate) { return KeyOf(*candidate) == KeyOf(*headSymbol); });
						baseSymbol = sameKey == baseLeft.end() ? nullptr : *sameKey;
					}
					if (baseSymbol == nullptr)
					{
						continue;
					}
					std::erase(baseLeft, baseSymbol);

					const std::string baseText = CollapseSpaces(BodyText(baseSide, baseSymbol->span));
					const std::string headText = CollapseSpaces(BodyText(headSide, headSymbol->span));
					ChangedSymbol changed = Describe(*headSymbol, SymbolChange::DeclarationChanged, relPath);
					changed.baseLine = baseSymbol->span.startLine;
					changed.headLine = headSymbol->span.startLine;
					changed.baseSignature = baseText;
					changed.headSignature = headText;
					changed.detail = DeclarationDifference(baseText, headText, headSymbol->name);
					changes.push_back(std::move(changed));
				}
			}
			return changes;
		}

		struct GitOutput
		{
			bool ok = false;
			std::string text;
		};

		GitOutput Git(const std::filesystem::path& root, std::vector<std::string> arguments, GitRunCache* cache = nullptr)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			const auto run = [&]
			{
				const ProcessResult result = RunProcess("git", arguments, root);
				return GitAnswer{ result.Succeeded(), result.Succeeded() ? result.output : result.errors };
			};
			// With a run cache the question is a read-only one: an identical one that another run has going is joined, not started twice.
			const GitAnswer answer = (cache != nullptr ? cache->Answer(arguments, [&] { return JoinRunning(root.generic_string(), arguments, run); }) : run());
			return { answer.ok, answer.text };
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
				if (symbol.change == SymbolChange::DeclarationChanged && callable)
				{
					changeSet.checks.push_back({ outsideCallers.empty() ? "info" : "watch", "`" + symbol.qualifiedName +
						"` changed its declaration (" + symbol.detail + "); " + (outsideCallers.empty() ? std::string("no callers outside this change") :
						std::to_string(outsideCallers.size()) + " callers outside this change: " + NameList(outsideCallers)), symbol.qualifiedName });
				}
				const bool bodyOrSignature = symbol.change == SymbolChange::BodyChanged || symbol.change == SymbolChange::SignatureChanged ||
					symbol.change == SymbolChange::DeclarationChanged;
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
		case SymbolChange::DeclarationChanged: return "declaration changed";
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

		// A prototype whose definition is reported here already (added, removed, new parameters) says nothing more.
		std::set<std::string> reportedDefinitions;
		for (const ChangedSymbol& changed : changes)
		{
			if (changed.change != SymbolChange::BodyChanged)
			{
				reportedDefinitions.insert(changed.qualifiedName);
			}
		}
		for (ChangedSymbol& declaration : CompareDeclarations(relPath, baseSide, headSide))
		{
			if (!reportedDefinitions.contains(declaration.qualifiedName))
			{
				changes.push_back(std::move(declaration));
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
		const auto git = [&](std::vector<std::string> arguments) { return Git(root, std::move(arguments), options.gitCache); };
		ChangeSet changeSet;
		changeSet.base = base;
		if (!IsSafeRef(base) || !IsSafeRef(head))
		{
			changeSet.error = "not a branch or commit name: " + (IsSafeRef(base) ? head : base);
			return changeSet;
		}

		const GitOutput mergeBase = git({ "merge-base", base, head });
		const GitOutput headCommit = git({ "rev-parse", "--short", head });
		if (!mergeBase.ok || !headCommit.ok)
		{
			changeSet.error = "git could not compare " + base + " and " + head + ": " + FirstLine(mergeBase.ok ? headCommit.text : mergeBase.text);
			return changeSet;
		}
		const GitOutput workingTree = git({ "rev-parse", "--short", "HEAD" });
		if (workingTree.ok)
		{
			changeSet.checkedOut = FirstLine(workingTree.text);
			changeSet.headCheckedOut = changeSet.checkedOut == FirstLine(headCommit.text);
		}
		const std::string from = FirstLine(mergeBase.text);
		changeSet.mergeBase = from.substr(0, 9);
		changeSet.head = FirstLine(headCommit.text);

		const GitOutput status = git({ "diff", "--name-status", "-M", from, head });
		if (!status.ok)
		{
			changeSet.error = "git diff failed: " + FirstLine(status.text);
			return changeSet;
		}

		// Both sides of every changed source file, read together: one git process, not two per file.
		std::map<std::string, ShownFile> sides;
		{
			std::vector<std::pair<std::string, std::string>> wanted;
			std::istringstream preLines(status.text);
			for (std::string line; std::getline(preLines, line);)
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
				const std::string oldPath = fields[1];
				const std::string newPath = fields.size() >= 3 ? fields[2] : fields[1];
				if (!IsSourceFile(newPath) && !IsSourceFile(oldPath))
				{
					continue;
				}
				if (fields[0][0] != 'A')
				{
					wanted.emplace_back(from, oldPath);
				}
				if (fields[0][0] != 'D')
				{
					wanted.emplace_back(head, newPath);
				}
			}
			sides = ShowFilesAt(root, wanted, options.gitCache);   // also kept in the run cache when there is one
		}
		const auto showSide = [&](const std::string& revision, const std::string& path)
		{
			const auto found = sides.find(revision + ":" + path);
			return (found != sides.end() ? GitOutput{ found->second.ok, found->second.text } : git({ "show", revision + ":" + path }));
		};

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
				const GitOutput content = showSide(from, oldPath);
				readable = readable && content.ok;
				baseSource = content.ok ? content.text : std::string();
			}
			if (kind != 'D')
			{
				const GitOutput content = showSide(head, newPath);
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

		// The header's prototype and the source's definition both changed their parameters: the definition says it.
		std::set<std::string> newParameters;
		for (const ChangedSymbol& symbol : changeSet.symbols)
		{
			if (symbol.change == SymbolChange::SignatureChanged)
			{
				newParameters.insert(symbol.qualifiedName);
			}
		}
		std::erase_if(changeSet.symbols, [&](const ChangedSymbol& symbol) {
			return (symbol.change == SymbolChange::DeclarationChanged && newParameters.contains(symbol.qualifiedName));
		});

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
		if (!changeSet.headCheckedOut)
		{
			out << "The head (" << changeSet.head << ") is not checked out (" << changeSet.checkedOut
				<< " is): callers come from the checked-out tree, so those of removed or renamed symbols may be out of date.\n\n";
		}

		if (!changeSet.symbols.empty())
		{
			out << "| Change | Symbol | Where | Callers | Tests reaching it |\n|---|---|---|---|---|\n";
			for (const ChangedSymbol& symbol : changeSet.symbols)
			{
				const int line = symbol.headLine != 0 ? symbol.headLine : symbol.baseLine;
				out << "| " << SymbolChangeName(symbol.change) << (symbol.detail.empty() ? std::string() : " (" + symbol.detail + ")") << " | `" << symbol.qualifiedName << "` " << symbol.kind << " | "
					<< symbol.relPath << ":" << line << " | " << symbol.callers.size()
					<< (!changeSet.headCheckedOut && (symbol.change == SymbolChange::Removed || symbol.change == SymbolChange::SignatureChanged)
						? " (from the checked-out tree)" : "") << " | "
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
			const bool showsSignature = symbol.change == SymbolChange::SignatureChanged || symbol.change == SymbolChange::DeclarationChanged;
			if (!showsSignature || symbol.baseSignature.empty())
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
				{ "detail", symbol.detail },
				{ "callers", callers },
				{ "callerPaths", CallerPathsToJson(symbol.callerPaths) },
				{ "testsReaching", symbol.testsReaching },
				{ "derived", symbol.derived },
				{ "overrides", symbol.overrides },
				{ "handsToThreads", symbol.handsToThreads },
				{ "callersFrom", !changeSet.headCheckedOut && (symbol.change == SymbolChange::Removed || symbol.change == SymbolChange::SignatureChanged)
					? "checked-out tree" : "head" },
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
			{ "checkedOut", changeSet.checkedOut },
			{ "headCheckedOut", changeSet.headCheckedOut },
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
