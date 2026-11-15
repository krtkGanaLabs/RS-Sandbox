#include "RedSquirrelResolver.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_set>
#include <utility>

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	namespace
	{
		// A precompiled header (pch.h, stdafx.h): nearly every file includes it and it includes most of the
		// project, so as a dependency it only joins everything to everything. Its declarations still count for
		// resolving calls; only the include edge is left out.
		bool IsPrecompiledHeader(const std::string& relPath)
		{
			const std::size_t slash = relPath.find_last_of('/');
			std::string name = relPath.substr(slash == std::string::npos ? 0 : slash + 1);
			std::transform(name.begin(), name.end(), name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return (name == "pch.h" || name == "stdafx.h" || name == "precompiled.h");
		}

		constexpr std::size_t kAmbiguousFanOut = 3;
		// More candidates than this for a bare call, after every narrowing: the call stays unresolved.
		constexpr std::size_t kAmbiguousLimit = 64;
		constexpr int kMaxBaseWalk = 6;   // deep enough for real hierarchies; a cycle cannot hang the indexer
		constexpr int kUnbounded = 1 << 20;
		constexpr int kMaxIncludeDepth = 12;   // how far a file "sees" declarations through nested includes
		constexpr std::size_t kMaxOverrides = 16;   // a virtual call may run this many overrides, at most
		const std::unordered_set<std::string_view> kNotifyNames = { "notify_one", "notify_all" };
		const std::unordered_set<std::string_view> kWaitNames = { "wait", "wait_for", "wait_until" };
		// Members of standard containers, strings, smart pointers, streams and locks. Called on a receiver whose type is
		// unknown, they are the library's: matching them by name to a class of ours was wrong far more often than right.
		const std::unordered_set<std::string_view> kLibraryMemberNames = { "size", "empty", "data", "get", "release", "reset",
			"begin", "end", "cbegin", "cend", "rbegin", "rend", "push_back", "emplace_back", "push_front", "emplace_front",
			"pop_back", "pop_front", "insert", "emplace", "erase", "find", "count", "contains", "clear", "at", "front", "back",
			"resize", "reserve", "swap", "string", "c_str", "str", "substr", "append", "length", "compare", "load", "store",
			"exchange", "lock", "unlock", "try_lock", "join", "detach", "joinable", "value", "has_value", "value_or",
			"first", "second", "top", "push", "pop", "assign", "capacity", "shrink_to_fit", "u8string", "filename",
			"extension", "parent_path", "stem", "is_open", "close", "flush", "read", "write", "good", "fail", "eof" };

		// Standard functions whose result type is their template argument: make_shared<T>, get_if<T>, ...
		const std::unordered_set<std::string_view> kTypedByArgument = { "make_shared", "make_unique", "get_if", "get", "any_cast",
			"dynamic_pointer_cast", "static_pointer_cast", "make_optional", "move" };

		double Confidence(std::string_view rule)
		{
			static const std::unordered_map<std::string_view, double> confidence = {
				{ "qualified_name", 0.95 }, { "same_file", 0.90 }, { "receiver_type", 0.88 }, { "receiver_class", 0.85 },
				{ "declared_in_include", 0.85 }, { "method_of_scope", 0.80 }, { "namespace_scope", 0.78 }, { "include_closure", 0.70 },
				{ "overload", 0.60 }, { "global_unique", 0.55 }, { "ambiguous", 0.25 },
				// Links that are not plain calls, each named for what it is so views can draw it differently.
				{ "callback", 0.80 }, { "virtual_override", 0.75 }, { "hands_over", 0.75 }, { "wakes", 0.70 },
				{ "reads", 0.90 }, { "writes", 0.90 } };
			return confidence.at(rule);
		}

		struct Symbol
		{
			std::string id;
			std::string fileId;
			std::string relPath;
			SymbolKind kind = SymbolKind::Function;
			std::string name;
			std::string qualifiedName;
			std::string signature;
			int startLine = 0;
			bool isDefinition = true;
			int fileSlot = -1;   // the file's bit in a reach set, so a reach test needs no path lookup

			bool IsClass() const { return kind == SymbolKind::Class || kind == SymbolKind::Struct; }
			bool IsCallable() const { return kind == SymbolKind::Function || kind == SymbolKind::Method; }
		};

		using Symbols = std::vector<const Symbol*>;
		using Match = std::pair<const Symbol*, const char*>;   // the symbol and the rule that found it

		std::string_view Trim(std::string_view text)
		{
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
				text.remove_prefix(1);
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.remove_suffix(1);
			return text;
		}

		std::string_view TrimEnd(std::string_view text, std::string_view characters)
		{
			while (!text.empty() && characters.find(text.back()) != std::string_view::npos)
				text.remove_suffix(1);
			return text;
		}

		// "a::b::c" gives "a::b" and "c"; without "::" the owner is empty.
		std::pair<std::string, std::string> SplitLast(const std::string& name)
		{
			const std::size_t at = name.rfind("::");
			if (at == std::string::npos)
				return { std::string(), name };
			return { name.substr(0, at), name.substr(at + 2) };
		}

		std::vector<std::string> Segments(const std::string& name)
		{
			std::vector<std::string> parts;
			std::size_t start = 0;
			for (std::size_t at = name.find("::"); at != std::string::npos; at = name.find("::", start))
			{
				parts.push_back(name.substr(start, at - start));
				start = at + 2;
			}
			parts.push_back(name.substr(start));
			return parts;
		}

		std::string JoinSegments(const std::vector<std::string>& parts, std::size_t count)
		{
			std::string joined;
			for (std::size_t index = 0; index < count; ++index)
				joined += (index ? "::" : "") + parts[index];
			return joined;
		}

		bool EndsWith(std::string_view text, std::string_view suffix)
		{
			return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
		}

		std::string FileName(const std::string& path)
		{
			return path.substr(path.rfind('/') + 1);
		}

		std::string Folder(const std::string& path)
		{
			const std::size_t slash = path.rfind('/');
			return slash == std::string::npos ? std::string() : path.substr(0, slash);
		}

		std::string Stem(const std::string& path)
		{
			const std::string name = FileName(path);
			return name.substr(0, name.rfind('.'));
		}

		// "src/tools" + "../include/llama.h" gives "src/include/llama.h"; empty when ".." leaves the repository.
		std::string JoinRelative(const std::string& folder, const std::string& target)
		{
			std::vector<std::string> kept;
			for (const std::string& path : { folder, target })
			{
				std::size_t start = 0;
				while (start <= path.size())
				{
					const std::size_t slash = path.find('/', start);
					const std::string part = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
					if (part == "..")
					{
						if (kept.empty())
							return std::string();
						kept.pop_back();
					}
					else if (!part.empty() && part != ".")
						kept.push_back(part);
					if (slash == std::string::npos)
						break;
					start = slash + 1;
				}
			}
			std::string joined;
			for (const std::string& part : kept)
				joined += (joined.empty() ? "" : "/") + part;
			return joined;
		}

		bool IsHeader(const std::string& path)
		{
			for (const std::string_view extension : { ".h", ".hpp", ".hh", ".hxx", ".inl" })
				if (EndsWith(path, extension))
					return true;
			return false;
		}

		// "Logger::Instance()" as a receiver means the class Logger, the usual singleton idiom.
		std::string ReceiverClass(std::string_view hint)
		{
			std::string_view text = Trim(hint);
			text = text.substr(0, text.find('('));
			text = TrimEnd(text, " \t*&");
			const std::size_t scope = text.rfind("::");
			if (scope != std::string_view::npos)
				text = text.substr(0, scope);
			return std::string(Trim(text));
		}

		// Where the parameter list opens; "operator()" carries a pair of parentheses in its name.
		std::size_t ParametersOpen(const std::string& signature)
		{
			std::size_t from = 0;
			const std::size_t at = signature.find("operator");
			if (at != std::string::npos)
			{
				std::size_t after = at + 8;
				while (after < signature.size() && std::isspace(static_cast<unsigned char>(signature[after])))
					++after;
				if (signature.compare(after, 2, "()") == 0)
					from = after + 2;
			}
			return signature.find('(', from);
		}

		// How many arguments a declaration takes, as (fewest, most); nothing when it cannot be read,
		// which must mean "takes anything". Defaults widen the range, "..." removes the upper bound,
		// and commas inside templates or nested brackets do not separate parameters.
		std::optional<std::vector<std::string>> ParameterList(const std::string& signature)
		{
			const std::size_t open = ParametersOpen(signature);
			if (open == std::string::npos)
				return std::nullopt;
			int depth = 0;
			int angle = 0;
			char previous = 0;
			bool closed = false;
			std::vector<std::string> parameters;
			std::string current;
			for (std::size_t index = open; index < signature.size(); ++index)
			{
				const char character = signature[index];
				if (character == '<')
				{
					if (std::isalnum(static_cast<unsigned char>(previous)) || previous == '_')
						++angle;   // a template bracket, not a comparison in a default argument
				}
				else if (character == '>')
				{
					if (angle > 0)
						--angle;
				}
				else if (character == '(' || character == '[' || character == '{')
				{
					previous = character;
					if (++depth == 1)
						continue;
				}
				else if (character == ')' || character == ']' || character == '}')
				{
					if (--depth == 0)
					{
						closed = true;
						break;
					}
				}
				previous = character;
				if (depth == 1 && angle == 0 && character == ',')
				{
					parameters.push_back(std::move(current));
					current.clear();
					continue;
				}
				current.push_back(character);
			}
			if (!closed)
				return std::nullopt;
			parameters.push_back(std::move(current));
			std::vector<std::string> cleaned;
			for (const std::string& parameter : parameters)
				if (!Trim(parameter).empty())
					cleaned.emplace_back(Trim(parameter));
			if (cleaned.size() == 1 && cleaned[0] == "void")
				cleaned.clear();
			return cleaned;
		}

		std::optional<std::pair<int, int>> ParameterRange(const std::string& signature)
		{
			std::optional<std::vector<std::string>> cleaned = ParameterList(signature);
			if (!cleaned)
				return std::nullopt;
			const bool variadic = std::find(cleaned->begin(), cleaned->end(), "...") != cleaned->end();
			cleaned->erase(std::remove(cleaned->begin(), cleaned->end(), "..."), cleaned->end());
			const int required = static_cast<int>(std::count_if(cleaned->begin(), cleaned->end(),
				[](const std::string& parameter) { return parameter.find('=') == std::string::npos; }));
			return std::make_pair(required, variadic ? kUnbounded : static_cast<int>(cleaned->size()));
		}

		// The type a parameter names, without qualifiers, template arguments or the parameter's own name:
		// "const llama_batch & batch" is llama_batch. Empty when it cannot be read.
		std::string ParameterTypeName(const std::string& parameter)
		{
			std::string_view text = parameter;
			text = text.substr(0, text.find('='));
			std::vector<std::string> words;
			std::string word;
			int angle = 0;
			for (const char character : text)
			{
				if (character == '<')
					++angle;
				else if (character == '>')
					angle = (std::max)(0, angle - 1);
				else if (angle == 0 && (std::isalnum(static_cast<unsigned char>(character)) || character == '_' || character == ':'))
				{
					word.push_back(character);
					continue;
				}
				if (!word.empty())
					words.push_back(std::move(word));
				word.clear();
			}
			if (!word.empty())
				words.push_back(std::move(word));
			static const std::unordered_set<std::string_view> qualifiers = { "const", "volatile", "struct", "class", "enum", "typename" };
			words.erase(std::remove_if(words.begin(), words.end(), [](const std::string& each) { return qualifiers.count(each) > 0; }), words.end());
			return words.empty() ? std::string() : SplitLast(words.front()).second;
		}

		class Resolution
		{
		public:
			Resolution(const std::vector<const ParsedFile*>& files, const std::unordered_map<std::string, std::string>& fileIdByPath,
				const std::function<bool()>& cancelled, const std::function<void(int, int)>& progress)
				: files(files), fileIdByPath(fileIdByPath), cancelled(cancelled), progress(progress)
			{
				BuildIndex();
			}

			ResolvedGraph Run(const std::unordered_set<std::string>* only = nullptr)
			{
				scope = only;
				std::size_t done = 0;
				for (const ParsedFile* file : files)
				{
					++done;
					if (scope != nullptr && scope->count(file->relPath) == 0)
						continue;
					if (cancelled && done % 16 == 0 && cancelled())
						return std::move(graph);   // Stop: the caller drops the half graph
					if (progress && done % 100 == 0)
						progress(static_cast<int>(done), static_cast<int>(files.size()));
					currentFileId = fileIdByPath.at(file->relPath);
					AddContains(*file);
					AddIncludes(*file);
					AddInherits(*file);
					AddCalls(*file);
					AddPassedFunctions(*file);
					AddMemberUses(*file);
				}
				if (scope == nullptr)
					AddWakeUps();
				else if (!notifiers.empty() || !waiters.empty())
					graph.wakeUps = true;
				AddReferences();
				return std::move(graph);
			}

			// The paths whose links can differ after the change; empty when that is not safe to tell (see Resolver::ResolveChanged).
			std::optional<std::unordered_set<std::string>> Affected(const LinkChange& change)
			{
				std::unordered_map<std::string, const ParsedFile*> now;
				for (const ParsedFile* file : files)
					now.emplace(file->relPath, file);
				std::unordered_set<std::string> names;
				std::unordered_set<std::string> includeChanged;
				std::vector<std::string> derivedRoots;   // classes whose base list changed
				for (const std::string& path : change.changed)
				{
					const auto after = now.find(path);
					const auto before = change.before.find(path);
					if (after == now.end() || before == change.before.end())
						return std::nullopt;
					if (Resolver::HasWakeUpCalls(*after->second) || Resolver::HasWakeUpCalls(*before->second))
						return std::nullopt;
					const ParsedFile& oldFile = *before->second;
					const ParsedFile& newFile = *after->second;
					const auto symbolKey = [](const SymbolInfo& symbol)
					{
						return (std::string(SymbolKindName(symbol.kind)) + '\x1f' + symbol.name + '\x1f' + symbol.qualifiedName + '\x1f' +
							std::to_string(symbol.span.startLine) + '\x1f' + symbol.signature + '\x1f' + (symbol.isDefinition ? "1" : "0"));
					};
					Difference<SymbolInfo>(oldFile.symbols, newFile.symbols, symbolKey, [&](const SymbolInfo& symbol)
					{
						AddTokens(symbol.name, names);
						AddTokens(symbol.qualifiedName, names);
					});
					const auto variableKey = [](const VariableInfo& variable)
					{
						return (variable.scopeQualifiedName + '\x1f' + variable.name + '\x1f' + variable.typeName + '\x1f' + (variable.isMember ? "1" : "0"));
					};
					Difference<VariableInfo>(oldFile.variables, newFile.variables, variableKey, [&](const VariableInfo& variable)
					{
						AddTokens(variable.name, names);
						AddTokens(variable.scopeQualifiedName, names);
					});
					const auto inheritanceKey = [](const Inheritance& inheritance)
					{
						return (inheritance.derivedQualifiedName + '\x1f' + inheritance.baseName + '\x1f' + inheritance.access);
					};
					Difference<Inheritance>(oldFile.inherits, newFile.inherits, inheritanceKey, [&](const Inheritance& inheritance)
					{
						AddTokens(inheritance.derivedQualifiedName, names);
						AddTokens(inheritance.baseName.substr(0, inheritance.baseName.find('<')), names);
						derivedRoots.push_back(inheritance.derivedQualifiedName);
					});
					std::vector<std::string> oldIncludes;
					std::vector<std::string> newIncludes;
					for (const IncludeInfo& include : oldFile.includes)
						oldIncludes.push_back(include.target);
					for (const IncludeInfo& include : newFile.includes)
						newIncludes.push_back(include.target);
					std::sort(oldIncludes.begin(), oldIncludes.end());
					std::sort(newIncludes.begin(), newIncludes.end());
					if (oldIncludes != newIncludes)
						includeChanged.insert(path);
				}
				// A class that gained or lost a base changes what its derived classes inherit, whatever they are called.
				std::unordered_set<std::string> reachedClasses(derivedRoots.begin(), derivedRoots.end());
				for (std::size_t next = 0; next < derivedRoots.size(); ++next)
				{
					const auto children = derived.find(derivedRoots[next]);
					if (children == derived.end())
						continue;
					for (const std::string& child : children->second)
						if (reachedClasses.insert(child).second)
						{
							AddTokens(child, names);
							derivedRoots.push_back(child);
						}
				}

				std::unordered_set<std::string> affected = change.changed;
				// Whoever sees a file whose includes changed sees different files now.
				std::unordered_map<std::string, std::vector<std::string>> includedBy;
				for (const auto& [path, targets] : includes)
					for (const std::string& target : targets)
						includedBy[target].push_back(path);
				std::vector<std::string> frontier(includeChanged.begin(), includeChanged.end());
				std::unordered_set<std::string> visited(frontier.begin(), frontier.end());
				for (std::size_t next = 0; next < frontier.size(); ++next)
				{
					affected.insert(frontier[next]);
					const auto parents = includedBy.find(frontier[next]);
					if (parents == includedBy.end())
						continue;
					for (const std::string& parent : parents->second)
						if (visited.insert(parent).second)
							frontier.push_back(parent);
				}
				if (!names.empty())
				{
					const std::size_t limit = static_cast<std::size_t>(static_cast<double>(files.size()) * change.maxShare) + 1;
					for (const ParsedFile* file : files)
					{
						if (affected.count(file->relPath) > 0)
							continue;
						if (Mentions(*file, names))
						{
							affected.insert(file->relPath);
							if (affected.size() > limit)
								return std::nullopt;
						}
					}
				}
				if (static_cast<double>(affected.size()) > static_cast<double>(files.size()) * change.maxShare + 1.0)
					return std::nullopt;
				return affected;
			}

		private:
			// The entries of `before` and `after` that are not in both (as a multiset), by key; the sequence also counts: the same
			// entries in another order name every entry (the first declaration of a variable wins).
			template <typename Item, typename Key, typename Visit>
			static void Difference(const std::vector<Item>& before, const std::vector<Item>& after, Key key, Visit visit)
			{
				std::unordered_map<std::string, int> balance;
				std::vector<std::string> beforeKeys;
				std::vector<std::string> afterKeys;
				for (const Item& item : before)
				{
					beforeKeys.push_back(key(item));
					++balance[beforeKeys.back()];
				}
				for (const Item& item : after)
				{
					afterKeys.push_back(key(item));
					--balance[afterKeys.back()];
				}
				const bool sameEntries = std::all_of(balance.begin(), balance.end(), [](const auto& entry) { return (entry.second == 0); });
				if (sameEntries && beforeKeys == afterKeys)
					return;
				if (sameEntries)
				{
					for (const Item& item : after)
						visit(item);
					return;
				}
				for (const Item& item : before)
					if (balance[key(item)] > 0)
						visit(item);
				for (const Item& item : after)
					if (balance[key(item)] < 0)
						visit(item);
			}

			// The identifiers in a text: "ns::Foo<Bar>" gives ns, Foo and Bar.
			template <typename Visit>
			static void ForEachToken(std::string_view text, Visit visit)
			{
				std::size_t start = std::string_view::npos;
				for (std::size_t at = 0; at <= text.size(); ++at)
				{
					const bool word = at < text.size() && (std::isalnum(static_cast<unsigned char>(text[at])) != 0 || text[at] == '_');
					if (word && start == std::string_view::npos)
						start = at;
					else if (!word && start != std::string_view::npos)
					{
						if (visit(text.substr(start, at - start)))
							return;
						start = std::string_view::npos;
					}
				}
			}

			static void AddTokens(std::string_view text, std::unordered_set<std::string>& names)
			{
				ForEachToken(text, [&names](std::string_view token) { names.emplace(token); return false; });
			}

			// Whether a file writes any of the names anywhere its links come from.
			static bool Mentions(const ParsedFile& file, const std::unordered_set<std::string>& names)
			{
				std::string token;
				const auto has = [&](std::string_view text)
				{
					bool found = false;
					ForEachToken(text, [&](std::string_view word)
					{
						token.assign(word);
						found = names.count(token) > 0;
						return found;
					});
					return found;
				};
				for (const SymbolInfo& symbol : file.symbols)
					if (has(symbol.qualifiedName) || has(symbol.name) || has(symbol.signature))
						return true;
				for (const CallSite& call : file.callSites)
					if (has(call.calleeName) || has(call.enclosingQualifiedName) || has(call.receiverHint) || has(call.argumentNames))
						return true;
				for (const VariableInfo& variable : file.variables)
					if (has(variable.name) || has(variable.typeName) || has(variable.scopeQualifiedName))
						return true;
				for (const Inheritance& inheritance : file.inherits)
					if (has(inheritance.derivedQualifiedName) || has(inheritance.baseName))
						return true;
				for (const TypeReference& reference : file.references)
					if (has(reference.name) || has(reference.enclosingQualifiedName))
						return true;
				for (const PassedFunction& passed : file.passedFunctions)
					if (has(passed.name) || has(passed.enclosingQualifiedName))
						return true;
				for (const MemberUse& use : file.memberUses)
					if (has(use.name) || has(use.enclosingQualifiedName) || has(use.receiverHint))
						return true;
				return false;
			}

			// ------------------------------------------------------------ the index
			void BuildIndex()
			{
				for (const auto& [path, id] : fileIdByPath)
				{
					fileIndex.emplace(path, static_cast<int>(fileIndex.size()));
					const std::string normal = NormalisePath(path);
					pathByNormal.emplace(normal, path);
					pathsByFileName[FileName(normal)].emplace_back(normal, path);
				}
				for (const ParsedFile* file : files)
				{
					const std::string& fileId = fileIdByPath.at(file->relPath);
					for (const SymbolInfo& info : file->symbols)
					{
						storage.push_back({ SymbolId(fileId, info.qualifiedName, SymbolKindName(info.kind), info.span.startLine), fileId,
							file->relPath, info.kind, info.name, info.qualifiedName, info.signature, info.span.startLine, info.isDefinition });
						if (const auto slot = fileIndex.find(file->relPath); slot != fileIndex.end())
							storage.back().fileSlot = slot->second;
						Add(storage.back());
					}
					for (const VariableInfo& variable : file->variables)
						if (!variable.scopeQualifiedName.empty())   // the first declaration wins
							(variable.isMember ? memberTypes : localTypes)[variable.scopeQualifiedName].emplace(variable.name, variable.typeName);
					for (const IncludeInfo& include : file->includes)
					{
						const std::string target = IncludedPath(file->relPath, include.target);
						if (!target.empty())
							includes[file->relPath].insert(target);
					}
				}
				includedIndexes.resize(fileIndex.size());
				for (const auto& [path, targets] : includes)
					for (const std::string& target : targets)
						includedIndexes[fileIndex.at(path)].push_back(fileIndex.at(target));
				for (const auto& [path, symbols] : byFile)
					if (!IsHeader(path))
						sourcesByStem[Stem(path)].push_back(path);
				for (auto& [stem, paths] : sourcesByStem)
					std::sort(paths.begin(), paths.end());
				for (const ParsedFile* file : files)
				{
					for (const Inheritance& inheritance : file->inherits)
					{
						const std::string written(Trim(inheritance.baseName.substr(0, inheritance.baseName.find('<'))));
						const std::string base = ClassForType(written, inheritance.derivedQualifiedName);
						if (!base.empty() && base != inheritance.derivedQualifiedName)
						{
							bases[inheritance.derivedQualifiedName].push_back(base);
							derived[base].push_back(inheritance.derivedQualifiedName);
						}
					}
				}
			}

			void Add(const Symbol& symbol)
			{
				byQualifiedName[symbol.qualifiedName].push_back(&symbol);
				byName[symbol.name].push_back(&symbol);
				byFile[symbol.relPath].push_back(&symbol);
				if (symbol.IsClass())
				{
					classesByName[symbol.name].push_back(&symbol);
					classByQualifiedName.emplace(symbol.qualifiedName, &symbol);
				}
				else if (symbol.kind == SymbolKind::Field)
					fieldsByClass[SplitLast(symbol.qualifiedName).first].emplace(symbol.name, &symbol);
				else if (symbol.IsCallable())
				{
					const auto [owner, name] = SplitLast(symbol.qualifiedName);
					if (!owner.empty())
						methodsByClass[owner][symbol.name].push_back(&symbol);
					if (!symbol.isDefinition)
						prototypesByName[symbol.name].push_back(&symbol);
				}
			}

			// #include "core/foo.h": first next to the including file, as compilers look it up ("../src/foo.h" too),
			// then by path suffix, ignoring case; no include paths without a compile database.
			std::string IncludedPath(const std::string& from, const std::string& target) const
			{
				if (const std::string beside = JoinRelative(Folder(NormalisePath(from)), NormalisePath(target)); !beside.empty())
					if (const auto found = pathByNormal.find(beside); found != pathByNormal.end())
						return found->second;
				const std::string needle = NormalisePath(target);
				if (const auto exact = pathByNormal.find(needle); exact != pathByNormal.end())
					return exact->second;
				const auto sameName = pathsByFileName.find(FileName(needle));
				if (sameName == pathsByFileName.end())
					return std::string();
				std::string found;
				for (const auto& [normal, path] : sameName->second)
				{
					if (!EndsWith(normal, "/" + needle))
						continue;
					if (!found.empty())
						return std::string();   // two candidates: no guess
					found = path;
				}
				return found;
			}

			// The class a written type names: as written, then inside each enclosing scope, then a unique
			// bare name. Never a guess between several, because a wrong class makes a confident wrong edge.
			std::string ClassForType(const std::string& type, const std::string& scope) const
			{
				if (type.empty())
					return std::string();
				if (classByQualifiedName.count(type) > 0)
					return type;
				if (!scope.empty())
				{
					const std::vector<std::string> parts = Segments(scope);
					for (std::size_t cut = parts.size(); cut > 0; --cut)
					{
						const std::string candidate = JoinSegments(parts, cut) + "::" + type;
						if (classByQualifiedName.count(candidate) > 0)
							return candidate;
					}
				}
				// One class of that name, however often it is declared: "class X;" in a header and its definition
				// are the same class, not two candidates.
				const auto found = classesByName.find(SplitLast(type).second);
				if (found == classesByName.end() || found->second.empty())
					return std::string();
				const std::string& first = found->second.front()->qualifiedName;
				const bool one = std::all_of(found->second.begin(), found->second.end(), [&first](const Symbol* candidate) { return candidate->qualifiedName == first; });
				return (one ? first : std::string());
			}

			static Symbols Definitions(const Symbols& candidates)
			{
				Symbols definitions;
				std::copy_if(candidates.begin(), candidates.end(), std::back_inserter(definitions),
					[](const Symbol* symbol) { return symbol->isDefinition; });
				return definitions.empty() ? candidates : definitions;
			}

			// The method on this class or the nearest base class that declares it.
			Symbols MethodOn(const std::string& className, const std::string& method) const
			{
				std::unordered_set<std::string> seen;
				std::vector<std::string> frontier = { className };
				for (int level = 0; level < kMaxBaseWalk && !frontier.empty(); ++level)
				{
					std::vector<std::string> next;
					for (const std::string& current : frontier)
					{
						if (!seen.insert(current).second)
							continue;
						if (const auto methods = methodsByClass.find(current); methods != methodsByClass.end())
							if (const auto found = methods->second.find(method); found != methods->second.end())
								return Definitions(found->second);
						if (const auto parents = bases.find(current); parents != bases.end())
							next.insert(next.end(), parents->second.begin(), parents->second.end());
					}
					frontier = std::move(next);
				}
				return {};
			}

			// Every function or method of that name, definitions first. Cached: a popular name such as
			// "Update" may have thousands of definitions and is asked for at every call site.
			const Symbols& FunctionsNamed(const std::string& name)
			{
				const auto cached = callableCache.find(name);
				if (cached != callableCache.end())
					return cached->second;
				Symbols callables;
				if (const auto found = byName.find(name); found != byName.end())
					std::copy_if(found->second.begin(), found->second.end(), std::back_inserter(callables),
						[](const Symbol* symbol) { return symbol->IsCallable(); });
				return callableCache.emplace(name, Definitions(callables)).first->second;
			}

			const std::optional<std::pair<int, int>>& ParametersOf(const Symbol& symbol)
			{
				const auto cached = parameterCache.find(&symbol);   // by symbol: hashing a long signature per call was slow
				if (cached != parameterCache.end())
					return cached->second;
				return parameterCache.emplace(&symbol,
					symbol.signature.empty() ? std::nullopt : ParameterRange(symbol.signature)).first->second;
			}

			// Drops overloads that cannot take this many arguments. Leaves the set alone when the count or a
			// signature is unknown, or when nothing would be left: narrowing to the wrong answer is worse.
			Symbols NarrowByArgumentCount(const Symbols& candidates, int argumentCount)
			{
				if (argumentCount < 0 || candidates.size() < 2)
					return candidates;
				Symbols kept;
				for (const Symbol* candidate : candidates)
				{
					const auto& range = ParametersOf(*candidate);
					if (!range || (range->first <= argumentCount && argumentCount <= range->second))
						kept.push_back(candidate);
				}
				return kept.empty() ? candidates : kept;
			}

			// The short type names of a function's parameters, read once per symbol: a call is checked against
			// every function of its name, and llama.cpp has hundreds of some names.
			const std::optional<std::vector<std::string>>& ParameterTypesOf(const Symbol& symbol)
			{
				const auto cached = parameterTypeCache.find(&symbol);
				if (cached != parameterTypeCache.end())
					return cached->second;
				std::optional<std::vector<std::string>> types = ParameterList(symbol.signature);
				if (types)
					for (std::string& parameter : *types)
						parameter = parameter == "..." ? parameter : ParameterTypeName(parameter);
				return parameterTypeCache.emplace(&symbol, std::move(types)).first->second;
			}

			// The class or one of its bases, by short name: a Derived& argument fits a Base& parameter.
			bool IsOrDerivesFrom(const std::string& qualifiedClass, const std::string& shortName, int depth = 0) const
			{
				const auto parents = bases.find(qualifiedClass);
				if (parents == bases.end() || depth >= kMaxIncludeDepth)
					return false;
				for (const std::string& base : parents->second)
					if (SplitLast(base).second == shortName || IsOrDerivesFrom(base, shortName, depth + 1))
						return true;
				return false;
			}

			// Drops overloads whose parameter types do not fit the arguments whose class is known:
			// decode(batch) with a llama_batch picks decode(const llama_batch&) over decode(const llama_batch_ext&).
			// Same safety as the count: unknown types rule nothing out, and an empty result keeps the set.
			Symbols NarrowByArgumentTypes(const Symbols& candidates, const CallSite& call)
			{
				if (call.argumentNames.empty() || candidates.size() < 2)
					return candidates;
				const std::string enclosingClass = SplitLast(call.enclosingQualifiedName).first;
				std::vector<std::string> argumentClasses;
				std::vector<std::string> argumentShortNames;
				bool anyKnown = false;
				std::size_t from = 0;
				while (from <= call.argumentNames.size())
				{
					const std::size_t comma = (std::min)(call.argumentNames.find(',', from), call.argumentNames.size());
					const std::string name = call.argumentNames.substr(from, comma - from);
					argumentClasses.push_back(name.empty() ? std::string() : OwnerOf(name, call.enclosingQualifiedName, enclosingClass));
					argumentShortNames.push_back(SplitLast(argumentClasses.back()).second);
					anyKnown = anyKnown || !argumentClasses.back().empty();
					from = comma + 1;
				}
				if (!anyKnown)
					return candidates;
				Symbols kept;
				for (const Symbol* candidate : candidates)
				{
					const std::optional<std::vector<std::string>>& parameters = ParameterTypesOf(*candidate);
					bool fits = true;
					for (std::size_t index = 0; fits && parameters && index < argumentClasses.size() && index < parameters->size(); ++index)
					{
						const std::string& wanted = (*parameters)[index];
						if (argumentClasses[index].empty() || wanted == "..." || wanted.empty() || wanted == argumentShortNames[index])
							continue;
						fits = IsOrDerivesFrom(argumentClasses[index], wanted);
					}
					if (fits)
						kept.push_back(candidate);
				}
				return kept.empty() ? candidates : kept;
			}

			Symbols Narrow(const Symbols& candidates, const CallSite& call)
			{
				return NarrowByArgumentTypes(NarrowByArgumentCount(candidates, call.argumentCount), call);
			}

			// FunctionsNamed narrowed by the argument count, cached per name and count: "Update" with thousands of
			// definitions is narrowed once instead of at every call.
			Symbols NarrowNamed(const std::string& name, const CallSite& call)
			{
				const std::string key = name + '\x1f' + std::to_string(call.argumentCount);
				auto cached = countedCache.find(key);
				if (cached == countedCache.end())
					cached = countedCache.emplace(key, NarrowByArgumentCount(FunctionsNamed(name), call.argumentCount)).first;
				return (NarrowByArgumentTypes(cached->second, call));
			}

			// Several overloads of one known class are still a far better guess than any function of that name.
			static std::vector<Match> Overloads(const Symbols& found)
			{
				std::vector<Match> overloads;
				for (std::size_t index = 0; index < found.size() && index < kAmbiguousFanOut; ++index)
					overloads.emplace_back(found[index], "overload");
				return overloads;
			}

			// The files a file includes, plus the .cpp that implements each included header.
			const std::unordered_set<std::string>& ImplementationClosure(const std::string& relPath)
			{
				const auto cached = closureCache.find(relPath);
				if (cached != closureCache.end())
					return cached->second;
				std::unordered_set<std::string> closure;
				if (const auto found = includes.find(relPath); found != includes.end())
					closure = found->second;
				const std::vector<std::string> headers(closure.begin(), closure.end());
				for (const std::string& header : headers)
				{
					const auto sources = sourcesByStem.find(Stem(header));
					if (sources == sourcesByStem.end())
						continue;
					const std::vector<std::string>& matches = sources->second;
					if (matches.size() == 1)
					{
						closure.insert(matches.front());
						continue;
					}
					// "utils.h" may have a "utils.cpp" in twelve modules: prefer the one next to the header.
					const std::string headerFolder = Folder(header);
					std::vector<std::string> siblings;
					for (const std::string& match : matches)
						if (Folder(match) == headerFolder)
							siblings.push_back(match);
					const std::string headerTail = FileName(headerFolder);
					if (siblings.empty() && !headerTail.empty())
						for (const std::string& match : matches)
							if (("/" + match).find("/" + headerTail + "/") != std::string::npos)
								siblings.push_back(match);
					if (siblings.size() == 1)
						closure.insert(siblings.front());
				}
				return closureCache.emplace(relPath, std::move(closure)).first->second;
			}

			// ---------------------------------------------------------------- edges
			void AddEdge(const char* type, const std::string& source, const std::string& target, int line = 0,
				double confidence = 1.0, std::string resolution = {}, std::string access = {})
			{
				GraphEdge edge{ type, source, target, line, confidence, std::move(resolution), std::move(access), currentFileId };
				const std::string key = edge.type + '\x1f' + edge.sourceId + '\x1f' + edge.targetId + '\x1f' + std::to_string(edge.line);
				if (edgeKeys.insert(key).second)
					graph.edges.push_back(std::move(edge));
			}

			const Symbol* OwningClass(const Symbol& symbol) const
			{
				const auto [owner, name] = SplitLast(symbol.qualifiedName);
				if (owner.empty())
					return nullptr;
				if (const auto found = byQualifiedName.find(owner); found != byQualifiedName.end())
					for (const Symbol* candidate : found->second)
						if (candidate->IsClass())
							return candidate;
				const auto byOwnerName = classesByName.find(SplitLast(owner).second);
				if (byOwnerName != classesByName.end() && byOwnerName->second.size() == 1)
					return byOwnerName->second.front();
				return nullptr;
			}

			void AddContains(const ParsedFile& file)
			{
				const auto symbols = byFile.find(file.relPath);
				if (symbols == byFile.end())
					return;
				const std::string& fileId = fileIdByPath.at(file.relPath);
				for (const Symbol* symbol : symbols->second)
				{
					AddEdge(EdgeType::kContains, fileId, symbol->id);
					if (symbol->IsClass())
						continue;
					if (const Symbol* owner = OwningClass(*symbol))
						AddEdge(EdgeType::kContains, owner->id, symbol->id);
				}
			}

			void AddIncludes(const ParsedFile& file)
			{
				const auto targets = includes.find(file.relPath);
				if (targets == includes.end())
					return;
				std::vector<std::string> sorted(targets->second.begin(), targets->second.end());
				std::sort(sorted.begin(), sorted.end());
				for (const std::string& target : sorted)
					if (!IsPrecompiledHeader(target))
						AddEdge(EdgeType::kIncludes, fileIdByPath.at(file.relPath), fileIdByPath.at(target));
			}

			Symbols ClassesNamed(const std::string& qualifiedName) const
			{
				Symbols classes;
				if (const auto found = byQualifiedName.find(qualifiedName); found != byQualifiedName.end())
					std::copy_if(found->second.begin(), found->second.end(), std::back_inserter(classes),
						[](const Symbol* symbol) { return symbol->IsClass(); });
				return classes;
			}

			void AddInherits(const ParsedFile& file)
			{
				for (const Inheritance& inheritance : file.inherits)
				{
					const auto derived = byQualifiedName.find(inheritance.derivedQualifiedName);
					if (derived == byQualifiedName.end())
						continue;
					const std::string base(Trim(inheritance.baseName.substr(0, inheritance.baseName.find('<'))));
					Symbols exact = ClassesNamed(base);
					const std::string derivedScope = SplitLast(inheritance.derivedQualifiedName).first;
					if (exact.empty() && !derivedScope.empty())
						exact = ClassesNamed(derivedScope + "::" + base);   // a base written without its namespace
					Symbols targets;
					double confidence = 1.0;
					if (!exact.empty())
						targets = { exact.front() };
					else
					{
						const auto simple = classesByName.find(SplitLast(base).second);
						if (simple == classesByName.end())
							continue;   // a base class from outside the repository
						confidence = simple->second.size() == 1 ? 0.8 : 0.4;
						targets.assign(simple->second.begin(),
							simple->second.begin() + static_cast<std::ptrdiff_t>((std::min)(simple->second.size(), kAmbiguousFanOut)));
					}
					for (const Symbol* target : targets)
						AddEdge(EdgeType::kInherits, derived->second.front()->id, target->id, 0, confidence, "", inheritance.access);
				}
			}

			void AddCalls(const ParsedFile& file)
			{
				const std::unordered_set<std::string>& closure = ImplementationClosure(file.relPath);
				for (const CallSite& call : file.callSites)
				{
					const Symbol* caller = CallerOf(call.enclosingQualifiedName);
					if (caller == nullptr)
						continue;   // at file scope, e.g. static initialisation
					const std::string name = SplitLast(call.calleeName).second;
					const std::string enclosingClass = SplitLast(call.enclosingQualifiedName).first;
					if (!call.receiverHint.empty() && (kNotifyNames.count(name) > 0 || kWaitNames.count(name) > 0))
					{
						// A condition variable: the notifying function hands work to the waiting one.
						std::string member = call.receiverHint;
						if (member.rfind("this->", 0) == 0)
							member.erase(0, 6);
						(kNotifyNames.count(name) > 0 ? notifiers : waiters)[enclosingClass + "::" + member].push_back({ caller, call.line, currentFileId });
						continue;
					}
					// done(true) where done is a std::function member of the receiver's class, or of our own.
					const std::string owner = call.receiverHint.empty() ? enclosingClass : ReceiverOwner(call.receiverHint, call.enclosingQualifiedName, enclosingClass);
					if (call.calleeName.find("::") == std::string::npos && !owner.empty() && MethodOn(owner, name).empty())
						if (const Symbol* callback = FieldOn(owner, name))
						{
							AddEdge(EdgeType::kCalls, caller->id, callback->id, call.line, Confidence("callback"), "callback");
							continue;
						}
					const std::vector<Match> targets = ResolveCallee(call, file.relPath, closure);
					if (targets.empty())
					{
						++graph.unresolvedCalls;
						continue;
					}
					for (const auto& [target, rule] : targets)
					{
						AddEdge(EdgeType::kCalls, caller->id, target->id, call.line, Confidence(rule), rule);
						// axis->Reset() or an unqualified CmdStartAbs() may run any override; AxisBase::Reset() may not.
						const std::string_view how = rule;
						if (how == "receiver_class" || how == "receiver_type" || how == "method_of_scope")
							for (const Symbol* override : Overrides(*target))
								AddEdge(EdgeType::kCalls, caller->id, override->id, call.line, Confidence("virtual_override"), "virtual_override");
					}
				}
			}

			const Symbol* CallerOf(const std::string& enclosing) const
			{
				if (enclosing.empty())
					return nullptr;
				const auto callers = byQualifiedName.find(enclosing);
				if (callers == byQualifiedName.end())
					return nullptr;
				return Definitions(callers->second).front();
			}

			// CREATE_THREAD(WorkerThread), std::thread(&Axis::Run, this): the function runs later, started from here.
			// Only names that clearly mean a function of this class or file count, never a guess.
			void AddPassedFunctions(const ParsedFile& file)
			{
				const std::unordered_set<std::string>& closure = ImplementationClosure(file.relPath);
				for (const PassedFunction& passed : file.passedFunctions)
				{
					const Symbol* caller = CallerOf(passed.enclosingQualifiedName);
					if (caller == nullptr)
						continue;
					const std::string enclosingClass = SplitLast(passed.enclosingQualifiedName).first;
					if (passed.name.find("::") == std::string::npos && FieldOn(enclosingClass, passed.name) != nullptr)
						continue;   // a member variable passed on, not a function
					const std::vector<Match> targets = ResolveCallee({ passed.name, passed.enclosingQualifiedName, passed.line, "", -1, "" }, file.relPath, closure);
					if (targets.size() != 1)
						continue;
					const std::string_view rule = targets.front().second;
					if (rule == "qualified_name" || rule == "method_of_scope" || rule == "same_file" || rule == "namespace_scope" || rule == "declared_in_include")
						AddEdge(EdgeType::kCalls, caller->id, targets.front().first->id, passed.line, Confidence("hands_over"), "hands_over");
				}
			}

			// "cmdTargetPos = target" in a method, "status.homed" through a receiver: which member, read or written.
			void AddMemberUses(const ParsedFile& file)
			{
				for (const MemberUse& use : file.memberUses)
				{
					const Symbol* user = CallerOf(use.enclosingQualifiedName);
					if (user == nullptr)
						continue;
					const std::string enclosingClass = SplitLast(use.enclosingQualifiedName).first;
					const std::string owner = use.receiverHint.empty() ? enclosingClass : ReceiverOwner(use.receiverHint, use.enclosingQualifiedName, enclosingClass);
					if (const Symbol* field = FieldOn(owner, use.name))
						AddEdge(EdgeType::kUses, user->id, field->id, use.line, Confidence(use.isWrite ? "writes" : "reads"), use.isWrite ? "writes" : "reads");
				}
			}

			// notify_one() on a member wakes every function of the class that waits on that member.
			void AddWakeUps()
			{
				for (const auto& [member, notifying] : notifiers)
				{
					const auto waiting = waiters.find(member);
					if (waiting == waiters.end())
						continue;
					for (const Signal& notify : notifying)
						for (const Signal& wait : waiting->second)
							if (notify.function != wait.function)
							{
								currentFileId = notify.fileId;
								AddEdge(EdgeType::kCalls, notify.function->id, wait.function->id, notify.line, Confidence("wakes"), "wakes");
							}
				}
			}

			// The data member of a class or of the nearest base class that has it.
			const Symbol* FieldOn(const std::string& className, const std::string& member) const
			{
				std::unordered_set<std::string> seen;
				std::vector<std::string> frontier = { className };
				for (int level = 0; level < kMaxBaseWalk && !frontier.empty(); ++level)
				{
					std::vector<std::string> next;
					for (const std::string& current : frontier)
					{
						if (current.empty() || !seen.insert(current).second)
							continue;
						if (const auto fields = fieldsByClass.find(current); fields != fieldsByClass.end())
							if (const auto found = fields->second.find(member); found != fields->second.end())
								return found->second;
						if (const auto parents = bases.find(current); parents != bases.end())
							next.insert(next.end(), parents->second.begin(), parents->second.end());
					}
					frontier = std::move(next);
				}
				return nullptr;
			}

			// The methods of derived classes with the same name as this method: what a virtual call may run.
			Symbols Overrides(const Symbol& method)
			{
				const auto cached = overrideCache.find(method.id);
				if (cached != overrideCache.end())
					return cached->second;
				Symbols overrides;
				const std::string owner = SplitLast(method.qualifiedName).first;
				std::unordered_set<std::string> seen;
				std::vector<std::string> frontier = { owner };
				for (int level = 0; level < kMaxBaseWalk && !frontier.empty() && overrides.size() < kMaxOverrides; ++level)
				{
					std::vector<std::string> next;
					for (const std::string& current : frontier)
					{
						const auto children = derived.find(current);
						if (children == derived.end())
							continue;
						for (const std::string& child : children->second)
						{
							if (!seen.insert(child).second)
								continue;
							next.push_back(child);
							if (const auto methods = methodsByClass.find(child); methods != methodsByClass.end())
								if (const auto found = methods->second.find(method.name); found != methods->second.end())
									for (const Symbol* candidate : Definitions(found->second))
										if (candidate != &method && overrides.size() < kMaxOverrides)
											overrides.push_back(candidate);
						}
					}
					frontier = std::move(next);
				}
				return overrideCache.emplace(method.id, std::move(overrides)).first->second;
			}

			// The order matters more than the rules: a receiver or a written qualifier says which class is
			// meant; "a function of that name is in this file" is a coincidence on a large code base.
			std::vector<Match> ResolveCallee(const CallSite& call, const std::string& relPath, const std::unordered_set<std::string>& closure)
			{
				const std::string& written = call.calleeName;
				const std::string name = SplitLast(written).second;
				if (byName.count(name) == 0)
					return {};   // the standard library and other outside code
				const std::string& enclosing = call.enclosingQualifiedName;
				const std::string enclosingClass = SplitLast(enclosing).first;
				const std::string& lookupScope = enclosingClass.empty() ? enclosing : enclosingClass;

				if (written.find("::") != std::string::npos)
				{
					const std::string owner = ClassForType(SplitLast(written).first, lookupScope);
					if (!owner.empty())
					{
						const Symbols found = Narrow(MethodOn(owner, name), call);
						if (found.size() == 1)
							return { { found.front(), "qualified_name" } };
						if (found.size() > 1)
							return Overloads(found);
					}
					const Symbols& candidates = FunctionsNamed(name);
					if (const Symbol* exact = Only(candidates, [&](const Symbol* symbol) { return symbol->qualifiedName == written; }))
						return { { exact, "qualified_name" } };
					if (const Symbol* scoped = Only(candidates, [&](const Symbol* symbol) { return EndsWith(symbol->qualifiedName, "::" + written); }))
						return { { scoped, "qualified_name" } };
					// The written qualifier says where it lives, and nothing of ours lives there: std::move, std::string,
					// boost::split. Guessing by the bare name linked std::move to moe_cache_lru::move.
					return {};
				}

				if (!call.receiverHint.empty())
				{
					const std::string owner = ReceiverOwner(call.receiverHint, enclosing, enclosingClass);
					if (!owner.empty())
					{
						const Symbols found = Narrow(MethodOn(owner, name), call);
						if (found.size() == 1)
							return { { found.front(), ReceiverClass(call.receiverHint) == SplitLast(owner).second ? "receiver_class" : "receiver_type" } };
						if (found.size() > 1)
							return Overloads(found);   // not base64::decode because llama_context has two decode()s
					}
					// An unknown receiver is no reason to pick the same-file method: peer_->Update() in
					// Widget.cpp is exactly where Widget::Update is the wrong answer.
					// Nor a container's or smart pointer's member: path.size() or handle.release() on a type we do not know
					// is the library's, never the one class elsewhere with a size() or a release().
					if (kLibraryMemberNames.count(name) > 0)
						return {};
				}
				else
				{
					if (!enclosingClass.empty())
					{
						const Symbols found = Narrow(MethodOn(enclosingClass, name), call);
						if (found.size() == 1)
							return { { found.front(), "method_of_scope" } };
						if (found.size() > 1)
							return Overloads(found);
					}
					// Narrowed first, so two overloads in one file do not hide the one that fits.
					const Symbols candidates = NarrowNamed(name, call);
					if (const Symbol* sameFile = Only(candidates, [&](const Symbol* symbol) { return symbol->relPath == relPath; }))
						return { { sameFile, "same_file" } };
					const std::vector<std::string> scopes = Segments(enclosing);
					for (std::size_t cut = scopes.size() - 1; cut > 0; --cut)   // innermost namespace first
					{
						const std::string inScope = JoinSegments(scopes, cut) + "::" + name;
						if (const Symbol* found = Only(candidates, [&](const Symbol* symbol) { return symbol->qualifiedName == inScope; }))
							return { { found, "namespace_scope" } };
					}
				}

				Symbols candidates = NarrowNamed(name, call);
				if (candidates.empty())
					return {};
				if (const Symbol* declared = DeclaredInReach(written, name, relPath, candidates))
					return { { declared, "declared_in_include" } };
				if (const Symbol* included = Only(candidates, [&](const Symbol* symbol) { return closure.count(symbol->relPath) > 0; }))
					return { { included, "include_closure" } };
				if (candidates.size() == 1)
					return { { candidates.front(), "global_unique" } };
				if (candidates.size() > kAmbiguousLimit)
					return {};   // "Update" in hundreds of classes: any three of them would be a guess, and ranking them is slow
				// The first few by (inside the include closure first, then path): each key once, then only the head sorted.
				struct Ranked { bool outside; std::size_t order; const Symbol* symbol; };   // order: as found, like a stable sort
				std::vector<Ranked> ranked;
				ranked.reserve(candidates.size());
				for (std::size_t index = 0; index < candidates.size(); ++index)
					ranked.push_back({ closure.count(candidates[index]->relPath) == 0, index, candidates[index] });
				const auto before = [](const Ranked& left, const Ranked& right)
				{
					if (left.outside != right.outside)
						return !left.outside;
					if (left.symbol->relPath != right.symbol->relPath)
						return left.symbol->relPath < right.symbol->relPath;
					return left.order < right.order;
				};
				const std::size_t keep = (std::min)(ranked.size(), kAmbiguousFanOut);
				std::partial_sort(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(keep), ranked.end(), before);
				std::vector<Match> ambiguous;
				for (std::size_t index = 0; index < keep; ++index)
					ambiguous.emplace_back(ranked[index].symbol, "ambiguous");
				return ambiguous;
			}

			// The definition a prototype names, when the calling file can see that prototype: in itself or in a
			// header it includes, directly or through other headers. A tool that includes llama.h and calls
			// llama_decode() means the one definition of the function llama.h declares, wherever that is.
			const Symbol* DeclaredInReach(const std::string& written, const std::string& name, const std::string& relPath, const Symbols& candidates)
			{
				const auto prototypes = prototypesByName.find(name);
				const auto file = fileIndex.find(relPath);
				if (prototypes == prototypesByName.end() || file == fileIndex.end())
					return nullptr;
				const std::vector<std::uint64_t>& reach = Reach(file->second);
				// The prototypes this file sees: usually a handful, even when the name has thousands.
				std::vector<const std::string*> declared;
				for (const Symbol* prototype : prototypes->second)
				{
					const int index = prototype->fileSlot;
					if (index >= 0 && (reach[static_cast<std::size_t>(index) / 64] >> (index % 64)) & 1U)
						declared.push_back(&prototype->qualifiedName);
				}
				if (declared.empty())
					return nullptr;
				const bool qualified = written.find("::") != std::string::npos;
				return Only(candidates, [&](const Symbol* symbol)
				{
					return std::any_of(declared.begin(), declared.end(), [symbol](const std::string* name) { return (*name == symbol->qualifiedName); }) &&
						(!qualified || EndsWith("::" + symbol->qualifiedName, "::" + written));
				});
			}

			// The files one file sees through its includes, itself included, as a bit per file. Cached: a bit set
			// stays small even for thousands of files.
			const std::vector<std::uint64_t>& Reach(int file)
			{
				const auto cached = reachCache.find(file);
				if (cached != reachCache.end())
					return cached->second;
				std::vector<std::uint64_t> reach((fileIndex.size() + 63) / 64, 0);
				std::vector<int> frontier = { file };
				reach[static_cast<std::size_t>(file) / 64] |= std::uint64_t(1) << (file % 64);
				for (int depth = 0; depth < kMaxIncludeDepth && !frontier.empty(); ++depth)
				{
					std::vector<int> next;
					for (const int current : frontier)
						for (const int included : includedIndexes[static_cast<std::size_t>(current)])
						{
							std::uint64_t& word = reach[static_cast<std::size_t>(included) / 64];
							const std::uint64_t bit = std::uint64_t(1) << (included % 64);
							if ((word & bit) == 0)
							{
								word |= bit;
								next.push_back(included);
							}
						}
					frontier = std::move(next);
				}
				return reachCache.emplace(file, std::move(reach)).first->second;
			}

			template <typename Predicate>
			static const Symbol* Only(const Symbols& candidates, Predicate predicate)
			{
				const Symbol* found = nullptr;
				for (const Symbol* candidate : candidates)
				{
					if (!predicate(candidate))
						continue;
					if (found != nullptr)
						return nullptr;
					found = candidate;
				}
				return found;
			}

			// The class a receiver refers to: "this", a local of the function, a member of the class or of a
			// base class, or the receiver read as a class name (Logger::Instance().Info()).
			std::string ReceiverOwner(const std::string& receiverHint, const std::string& enclosing, const std::string& enclosingClass) const
			{
				const std::vector<std::string> chain = MemberChain(receiverHint);
				if (chain.size() < 2)
					return OwnerOf(chain.size() == 1 ? chain.front() : receiverHint, enclosing, enclosingClass);   // "axes[0]" is axes
				// "active->run" or "axes[0].drive": the first name's class, then each member's type in turn.
				std::string owner = OwnerOf(chain.front(), enclosing, enclosingClass);
				for (std::size_t index = 1; index < chain.size() && !owner.empty(); ++index)
					owner = MemberClass(owner, chain[index]);
				return owner;
			}

			// The names of a receiver like "a->b.c", without indexing; empty when a part is a call or a cast.
			static std::vector<std::string> MemberChain(std::string_view hint)
			{
				std::vector<std::string> parts;
				std::string current;
				int depth = 0;
				for (std::size_t index = 0; index < hint.size(); ++index)
				{
					const char character = hint[index];
					if (character == '[' || character == '(')
						++depth;
					else if (character == ']' || character == ')')
						--depth;
					else if (depth == 0 && (character == '.' || (character == '-' && index + 1 < hint.size() && hint[index + 1] == '>')))
					{
						parts.push_back(std::string(Trim(current)));
						current.clear();
						index += character == '-' ? 1 : 0;
					}
					else if (depth == 0)
						current += character;
					if (depth > 0 && character == '(')
						return {};   // the result of a call: its type is not known here
				}
				parts.push_back(std::string(Trim(current)));
				for (std::string& part : parts)
				{
					part = std::string(TrimEnd(Trim(part), "*& \t"));
					while (!part.empty() && part.front() == '*')
						part.erase(0, 1);
					if (part.empty())
						return {};
				}
				return parts;
			}

			// The class of a member of this class or of one of its base classes.
			std::string MemberClass(const std::string& owner, const std::string& member) const
			{
				if (const std::string type = VariableType(memberTypes, owner, member); !type.empty())
					return ClassForType(TypeOf(type, owner, owner), owner);
				if (const auto parents = bases.find(owner); parents != bases.end())
					for (const std::string& base : parents->second)
						if (const std::string type = VariableType(memberTypes, base, member); !type.empty())
							return ClassForType(TypeOf(type, base, base), base);
				return std::string();
			}

			std::string OwnerOf(std::string_view receiver, const std::string& enclosing, const std::string& enclosingClass) const
			{
				const std::string_view hint = Trim(receiver);
				if (hint == "this" || hint == "(*this)" || hint == "*this")
					return enclosingClass;
				const std::string bare(TrimEnd(hint, "*& \t"));
				const std::string& lookupScope = enclosingClass.empty() ? enclosing : enclosingClass;
				if (!enclosing.empty())
					if (const std::string type = VariableType(localTypes, enclosing, bare); !type.empty())
						if (std::string found = ClassForType(TypeOf(type, enclosing, enclosingClass), lookupScope); !found.empty())
							return found;
				if (!enclosingClass.empty())
				{
					if (const std::string type = VariableType(memberTypes, enclosingClass, bare); !type.empty())
						if (std::string found = ClassForType(type, enclosingClass); !found.empty())
							return found;
					if (const auto parents = bases.find(enclosingClass); parents != bases.end())
						for (const std::string& base : parents->second)
							if (const std::string type = VariableType(memberTypes, base, bare); !type.empty())
								if (std::string found = ClassForType(type, base); !found.empty())
									return found;
				}
				// A variable of the namespace, or of an anonymous namespace in it, innermost first.
				const std::vector<std::string> scopes = Segments(enclosing);
				for (std::size_t cut = scopes.size(); cut-- > 0;)
				{
					const std::string space = cut == 0 ? std::string("(global)") : JoinSegments(scopes, cut);
					for (const std::string& key : { space, space + "::(anonymous)" })
						if (const std::string type = VariableType(localTypes, key, bare); !type.empty())
							if (std::string found = ClassForType(TypeOf(type, enclosing, enclosingClass), lookupScope); !found.empty())
								return found;
				}
				return ClassForType(ReceiverClass(hint), lookupScope);
			}

			// A written type, or "@call:F" / "@var:x" from an auto: the type F returns or x holds, without
			// pointers, references and single-argument wrappers (shared_ptr<T>, vector<T>, optional<T>).
			std::string TypeOf(const std::string& type, const std::string& enclosing, const std::string& enclosingClass, int depth = 0) const
			{
				if (type.rfind("@call:", 0) == 0 && depth < 3)
				{
					const std::string function = type.substr(6);
					const std::size_t open = function.find('<');
					const std::string name = function.substr(0, open);
					if (open != std::string::npos && kTypedByArgument.count(SplitLast(name).second) > 0)
						return UnwrapType(function.substr(open + 1, function.rfind('>') - open - 1));
					return UnwrapType(ReturnType(name, enclosingClass));
				}
				if (type.rfind("@var:", 0) == 0 && depth < 3)
				{
					const std::vector<std::string> chain = MemberChain(type.substr(5));
					if (chain.empty())
						return std::string();
					std::string held = VariableType(localTypes, enclosing, chain.front());
					if (held.empty() && !enclosingClass.empty())
						held = VariableType(memberTypes, enclosingClass, chain.front());
					return UnwrapType(TypeOf(held, enclosing, enclosingClass, depth + 1));
				}
				return type;
			}

			// The return type in a function's signature, from the function's name as called.
			std::string ReturnType(const std::string& written, const std::string& enclosingClass) const
			{
				const std::string name = SplitLast(written).second;
				const auto found = byName.find(name);
				if (found == byName.end())
					return std::string();
				const std::string owner = SplitLast(written).first;
				const std::string ownerClass = owner.empty() ? enclosingClass : ClassForType(owner, enclosingClass);
				const Symbol* best = nullptr;
				for (const Symbol* candidate : found->second)
				{
					if (!candidate->IsCallable() || candidate->signature.empty())
						continue;
					const std::string candidateOwner = SplitLast(candidate->qualifiedName).first;
					if (!owner.empty() && candidateOwner != ownerClass && !EndsWith(candidate->qualifiedName, "::" + written))
						continue;
					if (best != nullptr && best->qualifiedName != candidate->qualifiedName)
						return std::string();   // two different functions of that name: no guess
					best = candidate;
				}
				if (best == nullptr)
					return std::string();
				const std::size_t at = best->signature.find(name + "(");
				if (at == std::string::npos)
					return std::string();
				std::string returned = std::string(Trim(best->signature.substr(0, at)));
				while (returned.size() >= 2 && returned.compare(returned.size() - 2, 2, "::") == 0)   // "Foo Bar::" -> "Foo"
				{
					returned.resize(returned.size() - 2);
					const std::size_t start = returned.find_last_of(" *&>");
					returned = std::string(Trim(returned.substr(0, start == std::string::npos ? 0 : start + 1)));
				}
				return returned;
			}

			static std::string UnwrapType(std::string type)
			{
				for (bool changed = true; changed;)
				{
					changed = false;
					std::string_view view = Trim(type);
					for (const std::string_view prefix : { "const ", "volatile ", "static ", "virtual ", "inline ", "constexpr ", "typename ", "struct ", "class " })
						if (view.substr(0, prefix.size()) == prefix)
						{
							view = Trim(view.substr(prefix.size()));
							changed = true;
						}
					view = Trim(TrimEnd(view, " *&"));
					const std::size_t open = view.find('<');
					if (open != std::string_view::npos && !view.empty() && view.back() == '>')
					{
						const std::string_view inner = view.substr(open + 1, view.size() - open - 2);
						int depth = 0;
						bool single = true;
						for (const char character : inner)
						{
							depth += character == '<' ? 1 : character == '>' ? -1 : 0;
							single = single && !(character == ',' && depth == 0);
						}
						if (single)
						{
							view = Trim(inner);
							changed = true;
						}
					}
					type = std::string(view);
				}
				return type;
			}

			static std::string VariableType(const std::unordered_map<std::string, std::unordered_map<std::string, std::string>>& table,
				const std::string& scope, const std::string& name)
			{
				const auto variables = table.find(scope);
				if (variables == table.end())
					return std::string();
				const auto found = variables->second.find(name);
				return found == variables->second.end() ? std::string() : found->second;
			}

			// ----------------------------------------------------------- references
			// "Find all references" is read off the edges already made, so the two views cannot disagree.
			// Only type mentions are resolved here, through the same ClassForType.
			void AddReferences()
			{
				std::unordered_map<std::string, const Symbol*> byId;
				for (const Symbol& symbol : storage)
					byId.emplace(symbol.id, &symbol);
				std::unordered_set<std::string> seen;
				const auto add = [&](SymbolReference reference)
				{
					if (reference.fileId.empty())
						return;
					const std::string key = reference.symbolId + '\x1f' + reference.fileId + '\x1f' + std::to_string(reference.line) +
						'\x1f' + reference.kind;
					if (seen.insert(key).second)
						graph.references.push_back(std::move(reference));
				};
				for (const GraphEdge& edge : graph.edges)
				{
					const auto source = byId.find(edge.sourceId);
					if (source == byId.end())
						continue;
					if (edge.type != EdgeType::kContains && source->second->fileId != edge.fileId)
						graph.foreignAttribution = true;
					if (edge.type == EdgeType::kCalls)
						add({ edge.targetId, source->second->fileId, edge.line, "call", edge.sourceId, edge.confidence, edge.resolution });
					else if (edge.type == EdgeType::kInherits)
						add({ edge.targetId, source->second->fileId, source->second->startLine, "inherit", edge.sourceId, edge.confidence, "inherits" });
					else if (edge.type == EdgeType::kUses)
						add({ edge.targetId, source->second->fileId, edge.line, "member", edge.sourceId, edge.confidence, edge.resolution });
				}
				for (const Symbol& symbol : storage)   // the declaration is a reference too
					if (scope == nullptr || scope->count(symbol.relPath) > 0)
						add({ symbol.id, symbol.fileId, symbol.startLine, "declaration", "", 1.0, "definition" });
				for (const ParsedFile* file : files)
				{
					if (scope != nullptr && scope->count(file->relPath) == 0)
						continue;
					const std::string& fileId = fileIdByPath.at(file->relPath);
					for (const TypeReference& reference : file->references)
					{
						const std::string& enclosing = reference.enclosingQualifiedName;
						const std::string scope = enclosing.find("::") != std::string::npos ? SplitLast(enclosing).first : enclosing;
						const std::string target = ClassForType(reference.name, scope);
						const auto record = classByQualifiedName.find(target);
						if (target.empty() || record == classByQualifiedName.end())
							continue;
						const auto enclosingSymbols = byQualifiedName.find(enclosing);
						add({ record->second->id, fileId, reference.line, "type",
							enclosingSymbols == byQualifiedName.end() ? std::string() : enclosingSymbols->second.front()->id, 0.9, "type_name" });
					}
				}
			}

			const std::vector<const ParsedFile*>& files;
			const std::unordered_map<std::string, std::string>& fileIdByPath;
			const std::function<bool()>& cancelled;
			const std::function<void(int, int)>& progress;
			ResolvedGraph graph;
			const std::unordered_set<std::string>* scope = nullptr;   // the files to link; null: all
			std::unordered_set<std::string> edgeKeys;
			std::string currentFileId;   // the file whose facts are being turned into edges

			std::deque<Symbol> storage;   // stable addresses for the lookups below
			std::unordered_map<std::string, Symbols> byQualifiedName;
			std::unordered_map<std::string, Symbols> byName;
			std::unordered_map<std::string, Symbols> byFile;
			std::unordered_map<std::string, Symbols> classesByName;
			std::unordered_map<std::string, const Symbol*> classByQualifiedName;
			std::unordered_map<std::string, std::unordered_map<std::string, Symbols>> methodsByClass;
			std::unordered_map<std::string, std::unordered_map<std::string, std::string>> memberTypes;   // class: member -> type
			std::unordered_map<std::string, std::unordered_map<std::string, std::string>> localTypes;    // function: local -> type
			std::unordered_map<std::string, std::vector<std::string>> bases;
			std::unordered_map<std::string, std::vector<std::string>> derived;   // class -> classes that derive from it
			std::unordered_map<std::string, std::unordered_map<std::string, const Symbol*>> fieldsByClass;
			std::unordered_map<std::string, Symbols> overrideCache;
			struct Signal { const Symbol* function; int line; std::string fileId; };
			std::unordered_map<std::string, std::vector<Signal>> notifiers;   // "Class::member" of a condition variable
			std::unordered_map<std::string, std::vector<Signal>> waiters;
			std::unordered_map<std::string, std::vector<std::string>> sourcesByStem;
			std::unordered_map<std::string, std::unordered_set<std::string>> includes;   // file -> included files
			std::unordered_map<std::string, std::string> pathByNormal;
			std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>> pathsByFileName;
			std::unordered_map<std::string, std::unordered_set<std::string>> closureCache;
			std::unordered_map<std::string, Symbols> callableCache;
			std::unordered_map<std::string, Symbols> prototypesByName;   // declarations without a body, by short name
			std::unordered_map<std::string, int> fileIndex;               // path -> bit in a reach set
			std::vector<std::vector<int>> includedIndexes;                // file -> files it includes
			std::unordered_map<int, std::vector<std::uint64_t>> reachCache;
			std::unordered_map<const Symbol*, std::optional<std::pair<int, int>>> parameterCache;
			std::unordered_map<std::string, Symbols> countedCache;   // "name\x1fcount" -> the callables that take that many
			std::unordered_map<const Symbol*, std::optional<std::vector<std::string>>> parameterTypeCache;
		};
	}

	bool Resolver::HasWakeUpCalls(const ParsedFile& file)
	{
		return std::any_of(file.callSites.begin(), file.callSites.end(), [](const CallSite& call)
		{
			const std::string name = SplitLast(call.calleeName).second;
			return (!call.receiverHint.empty() && (kNotifyNames.count(name) > 0 || kWaitNames.count(name) > 0));
		});
	}

	std::optional<PartialGraph> Resolver::ResolveChanged(const std::vector<const ParsedFile*>& files,
		const std::unordered_map<std::string, std::string>& fileIdByPath, const LinkChange& change, const std::function<bool()>& cancelled,
		const std::function<void(int done, int total)>& progress)
	{
		Resolution resolution(files, fileIdByPath, cancelled, progress);
		std::optional<std::unordered_set<std::string>> affected = resolution.Affected(change);
		if (!affected)
			return std::nullopt;
		PartialGraph result;
		result.graph = resolution.Run(&*affected);
		if (result.graph.wakeUps || result.graph.foreignAttribution)
			return std::nullopt;
		result.paths = std::move(*affected);
		return result;
	}

	ResolvedGraph Resolver::Resolve(const std::vector<const ParsedFile*>& files,
		const std::unordered_map<std::string, std::string>& fileIdByPath, const std::function<bool()>& cancelled,
		const std::function<void(int done, int total)>& progress)
	{
		return Resolution(files, fileIdByPath, cancelled, progress).Run();
	}
}
