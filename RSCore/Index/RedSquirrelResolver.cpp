#include "RedSquirrelResolver.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <optional>
#include <unordered_set>
#include <utility>

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kAmbiguousFanOut = 3;
		constexpr int kMaxBaseWalk = 6;   // deep enough for real hierarchies; a cycle cannot hang the indexer
		constexpr int kUnbounded = 1 << 20;

		double Confidence(std::string_view rule)
		{
			static const std::unordered_map<std::string_view, double> confidence = {
				{ "qualified_name", 0.95 }, { "same_file", 0.90 }, { "receiver_type", 0.88 }, { "receiver_class", 0.85 },
				{ "method_of_scope", 0.80 }, { "namespace_scope", 0.78 }, { "include_closure", 0.70 },
				{ "global_unique", 0.55 }, { "ambiguous", 0.25 } };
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
		std::optional<std::pair<int, int>> ParameterRange(const std::string& signature)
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
			std::vector<std::string_view> cleaned;
			for (const std::string& parameter : parameters)
				if (!Trim(parameter).empty())
					cleaned.push_back(Trim(parameter));
			if (cleaned.size() == 1 && cleaned[0] == "void")
				cleaned.clear();
			const bool variadic = std::find(cleaned.begin(), cleaned.end(), "...") != cleaned.end();
			cleaned.erase(std::remove(cleaned.begin(), cleaned.end(), "..."), cleaned.end());
			const int required = static_cast<int>(std::count_if(cleaned.begin(), cleaned.end(),
				[](std::string_view parameter) { return parameter.find('=') == std::string_view::npos; }));
			return std::make_pair(required, variadic ? kUnbounded : static_cast<int>(cleaned.size()));
		}

		class Resolution
		{
		public:
			Resolution(const std::vector<const ParsedFile*>& files, const std::unordered_map<std::string, std::string>& fileIdByPath)
				: files(files), fileIdByPath(fileIdByPath)
			{
				BuildIndex();
			}

			ResolvedGraph Run()
			{
				for (const ParsedFile* file : files)
				{
					currentFileId = fileIdByPath.at(file->relPath);
					AddContains(*file);
					AddIncludes(*file);
					AddInherits(*file);
					AddCalls(*file);
				}
				AddReferences();
				return std::move(graph);
			}

		private:
			// ------------------------------------------------------------ the index
			void BuildIndex()
			{
				for (const auto& [path, id] : fileIdByPath)
				{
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
						Add(storage.back());
					}
					for (const VariableInfo& variable : file->variables)
						if (!variable.scopeQualifiedName.empty())   // the first declaration wins
							(variable.isMember ? memberTypes : localTypes)[variable.scopeQualifiedName].emplace(variable.name, variable.typeName);
					for (const IncludeInfo& include : file->includes)
					{
						const std::string target = IncludedPath(include.target);
						if (!target.empty())
							includes[file->relPath].insert(target);
					}
				}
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
							bases[inheritance.derivedQualifiedName].push_back(base);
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
				else if (symbol.IsCallable())
				{
					const auto [owner, name] = SplitLast(symbol.qualifiedName);
					if (!owner.empty())
						methodsByClass[owner][symbol.name].push_back(&symbol);
				}
			}

			// #include "core/foo.h" matched by path suffix, ignoring case; no include paths without a compile database.
			std::string IncludedPath(const std::string& target) const
			{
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
				const auto found = classesByName.find(SplitLast(type).second);
				if (found != classesByName.end() && found->second.size() == 1)
					return found->second.front()->qualifiedName;
				return std::string();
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
				const auto cached = parameterCache.find(symbol.signature);
				if (cached != parameterCache.end())
					return cached->second;
				return parameterCache.emplace(symbol.signature,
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
					if (call.enclosingQualifiedName.empty())
						continue;   // at file scope, e.g. static initialisation
					const auto callers = byQualifiedName.find(call.enclosingQualifiedName);
					if (callers == byQualifiedName.end())
						continue;
					const Symbol* caller = Definitions(callers->second).front();
					const std::vector<Match> targets = ResolveCallee(call, file.relPath, closure);
					if (targets.empty())
					{
						++graph.unresolvedCalls;
						continue;
					}
					for (const auto& [target, rule] : targets)
						AddEdge(EdgeType::kCalls, caller->id, target->id, call.line, Confidence(rule), rule);
				}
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
						const Symbols found = NarrowByArgumentCount(MethodOn(owner, name), call.argumentCount);
						if (found.size() == 1)
							return { { found.front(), "qualified_name" } };
					}
					const Symbols& candidates = FunctionsNamed(name);
					if (const Symbol* exact = Only(candidates, [&](const Symbol* symbol) { return symbol->qualifiedName == written; }))
						return { { exact, "qualified_name" } };
					if (const Symbol* scoped = Only(candidates, [&](const Symbol* symbol) { return EndsWith(symbol->qualifiedName, "::" + written); }))
						return { { scoped, "qualified_name" } };
				}

				if (!call.receiverHint.empty())
				{
					const std::string owner = ReceiverOwner(call, enclosing, enclosingClass);
					if (!owner.empty())
					{
						const Symbols found = NarrowByArgumentCount(MethodOn(owner, name), call.argumentCount);
						if (found.size() == 1)
							return { { found.front(), ReceiverClass(call.receiverHint) == SplitLast(owner).second ? "receiver_class" : "receiver_type" } };
					}
					// An unknown receiver is no reason to pick the same-file method: peer_->Update() in
					// Widget.cpp is exactly where Widget::Update is the wrong answer.
				}
				else
				{
					if (!enclosingClass.empty())
					{
						const Symbols found = NarrowByArgumentCount(MethodOn(enclosingClass, name), call.argumentCount);
						if (found.size() == 1)
							return { { found.front(), "method_of_scope" } };
					}
					// Narrowed first, so two overloads in one file do not hide the one that fits.
					const Symbols candidates = NarrowByArgumentCount(FunctionsNamed(name), call.argumentCount);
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

				Symbols candidates = NarrowByArgumentCount(FunctionsNamed(name), call.argumentCount);
				if (candidates.empty())
					return {};
				if (const Symbol* included = Only(candidates, [&](const Symbol* symbol) { return closure.count(symbol->relPath) > 0; }))
					return { { included, "include_closure" } };
				if (candidates.size() == 1)
					return { { candidates.front(), "global_unique" } };
				std::stable_sort(candidates.begin(), candidates.end(), [&](const Symbol* left, const Symbol* right)
				{
					const bool leftOutside = closure.count(left->relPath) == 0;
					const bool rightOutside = closure.count(right->relPath) == 0;
					return leftOutside != rightOutside ? !leftOutside : left->relPath < right->relPath;
				});
				std::vector<Match> ambiguous;
				for (std::size_t index = 0; index < candidates.size() && index < kAmbiguousFanOut; ++index)
					ambiguous.emplace_back(candidates[index], "ambiguous");
				return ambiguous;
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
			std::string ReceiverOwner(const CallSite& call, const std::string& enclosing, const std::string& enclosingClass) const
			{
				const std::vector<std::string> chain = MemberChain(call.receiverHint);
				if (chain.size() < 2)
					return OwnerOf(chain.size() == 1 ? chain.front() : call.receiverHint, enclosing, enclosingClass);   // "axes[0]" is axes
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
					return ClassForType(type, owner);
				if (const auto parents = bases.find(owner); parents != bases.end())
					for (const std::string& base : parents->second)
						if (const std::string type = VariableType(memberTypes, base, member); !type.empty())
							return ClassForType(type, base);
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
						if (std::string found = ClassForType(type, lookupScope); !found.empty())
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
				return ClassForType(ReceiverClass(hint), lookupScope);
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
					if (edge.type == EdgeType::kCalls)
						add({ edge.targetId, source->second->fileId, edge.line, "call", edge.sourceId, edge.confidence, edge.resolution });
					else if (edge.type == EdgeType::kInherits)
						add({ edge.targetId, source->second->fileId, source->second->startLine, "inherit", edge.sourceId, edge.confidence, "inherits" });
				}
				for (const Symbol& symbol : storage)   // the declaration is a reference too
					add({ symbol.id, symbol.fileId, symbol.startLine, "declaration", "", 1.0, "definition" });
				for (const ParsedFile* file : files)
				{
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
			ResolvedGraph graph;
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
			std::unordered_map<std::string, std::vector<std::string>> sourcesByStem;
			std::unordered_map<std::string, std::unordered_set<std::string>> includes;   // file -> included files
			std::unordered_map<std::string, std::string> pathByNormal;
			std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>> pathsByFileName;
			std::unordered_map<std::string, std::unordered_set<std::string>> closureCache;
			std::unordered_map<std::string, Symbols> callableCache;
			std::unordered_map<std::string, std::optional<std::pair<int, int>>> parameterCache;
		};
	}

	ResolvedGraph Resolver::Resolve(const std::vector<const ParsedFile*>& files,
		const std::unordered_map<std::string, std::string>& fileIdByPath)
	{
		return Resolution(files, fileIdByPath).Run();
	}
}
