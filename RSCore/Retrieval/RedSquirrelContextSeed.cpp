#include "RedSquirrelContextSeed.h"

#include <algorithm>
#include <cctype>
#include <chrono>

#include <map>

#include "RedSquirrelCodeSearch.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelTokens.h"

namespace redsquirrel
{
	namespace
	{
		constexpr int kSearchHits = 8;
		constexpr int kGraphSeeds = 3;
		constexpr int kGraphSymbols = 4;
		constexpr std::size_t kOverviewModules = 8;
		constexpr std::size_t kOverviewEntryPoints = 3;

		std::string Overview(const Atlas* atlas)
		{
			if (atlas == nullptr || atlas->modules.empty())
				return std::string();
			std::vector<const AtlasModule*> modules;
			for (const AtlasModule& module : atlas->modules)
				modules.push_back(&module);
			std::stable_sort(modules.begin(), modules.end(), [](const AtlasModule* left, const AtlasModule* right) { return left->symbols > right->symbols; });
			std::string text = "Repository overview (largest modules): ";
			for (std::size_t index = 0; index < modules.size() && index < kOverviewModules; ++index)
				text += (index ? ", " : "") + modules[index]->name + " (" + std::to_string(modules[index]->files) + " files)";
			if (!atlas->entryPoints.empty())
			{
				text += "\nEntry points: ";
				for (std::size_t index = 0; index < atlas->entryPoints.size() && index < kOverviewEntryPoints; ++index)
					text += (index ? ", " : "") + atlas->entryPoints[index].name + " (" + atlas->entryPoints[index].relPath + ")";
			}
			return text;
		}
	}

	namespace
	{
		constexpr int kShapedNames = 2;
		constexpr std::size_t kShapedCharacters = 1800;   // per answer, about 450 tokens

		bool HasAny(const std::string& text, std::initializer_list<const char*> phrases)
		{
			return std::any_of(phrases.begin(), phrases.end(), [&text](const char* phrase) { return text.find(phrase) != std::string::npos; });
		}

		// Names written like code: with "::", an underscore or a capital inside ("TryStartCommand", "cmd_pos").
		std::vector<std::string> CodeNames(const std::string& question)
		{
			std::vector<std::string> names;
			std::string current;
			const auto flush = [&]()
			{
				while (!current.empty() && (current.back() == ':' || current.back() == '.'))
					current.pop_back();
				const bool codeLike = current.find("::") != std::string::npos || current.find('_') != std::string::npos ||
					std::any_of(current.begin() + (current.empty() ? 0 : 1), current.end(), [](char character) { return std::isupper(static_cast<unsigned char>(character)); });
				if (current.size() > 2 && codeLike && std::find(names.begin(), names.end(), current) == names.end())
					names.push_back(current);
				current.clear();
			};
			for (const char character : question)
			{
				if (std::isalnum(static_cast<unsigned char>(character)) || character == '_' || character == ':')
					current += character;
				else
					flush();
			}
			flush();
			return names;
		}

		// "Who calls X?", "what does X call?", "if X changes?", "how does X reach Y?": the answer's skeleton from the
		// graph, so the model starts from the call chain instead of searching for it.
		std::string ShapedAnswers(const SeedSources& sources, const SeedRequest& request)
		{
			std::string question = request.question;
			std::transform(question.begin(), question.end(), question.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			const bool callers = HasAny(question, { "who calls", "callers", "called from", "who uses", "who reads", "who writes", "who starts" });
			const bool callees = HasAny(question, { " call?", " calls?", "what does", "callees" }) && !callers;
			const bool impact = HasAny(question, { "if ", "change", "affect", "impact", "break", "depend" });
			const bool flow = HasAny(question, { "how does", "reach", "flow", "what happens", "path", "sequence", "end up" });
			if (!callers && !callees && !impact && !flow)
				return std::string();
			std::string text;
			int shown = 0;
			for (const std::string& name : CodeNames(request.question))
			{
				if (shown >= kShapedNames)
					break;
				const std::optional<GraphRow> found = sources.graph.Locate(request.repositoryId, name);
				if (!found || found->detail == "class" || found->detail == "struct")
					continue;
				ExplainLimits limits;
				limits.depth = flow ? 4 : 2;
				const ExplainView view = callers || impact || found->detail == "field" ? Impact(sources.graph, request.repositoryId, found->name, limits)
					: CallFlow(sources.graph, request.repositoryId, found->name, limits);
				if (!view.error.empty() || view.edges.empty())
					continue;
				std::string answer = ExplainToText(view);
				if (answer.size() > kShapedCharacters)
					answer = answer.substr(0, kShapedCharacters) + "...\n";
				text += (text.empty() ? "" : "\n") + answer;
				++shown;
			}
			return text.empty() ? std::string() : "From the call graph (who calls what, may run means a virtual override):\n" + text;
		}
	}

	namespace
	{
		constexpr int kGrepQuoted = 2;
		constexpr int kGrepNames = 2;
		constexpr std::size_t kGrepHitsPerPattern = 3;
		constexpr std::size_t kGrepHitsTotal = 6;
		constexpr auto kGrepTime = std::chrono::milliseconds(700);

		// "log text", `key` or 'text' in the question; an apostrophe inside a word is no quote.
		std::vector<std::string> QuotedTexts(const std::string& question)
		{
			std::vector<std::string> found;
			for (std::size_t at = 0; at < question.size(); ++at)
			{
				const char quote = question[at];
				if (quote != '"' && quote != '`' && quote != '\'')
					continue;
				if (at > 0 && std::isalnum(static_cast<unsigned char>(question[at - 1])) != 0)
					continue;
				const std::size_t close = question.find(quote, at + 1);
				if (close == std::string::npos)
					break;
				const std::string text = question.substr(at + 1, close - at - 1);
				if (text.size() >= 3 && text.size() <= 80 && std::find(found.begin(), found.end(), text) == found.end())
					found.push_back(text);
				at = close;
			}
			return found;
		}

		// Plain text matches for what the index cannot resolve: quoted texts and code-like names it does not know. Inside the tokens left.
		std::string GrepSection(const SeedSources& sources, const SeedRequest& request, int tokensLeft, std::vector<SeedFile>& files)
		{
			if (!sources.settings.askUseGrep || tokensLeft < 60 || request.root.empty())
				return std::string();
			std::vector<std::pair<std::string, bool>> patterns;   // text, a name (whole word, case matters)
			for (const std::string& text : QuotedTexts(request.question))
				if (static_cast<int>(patterns.size()) < kGrepQuoted)
					patterns.emplace_back(text, false);
			int names = 0;
			for (const std::string& name : CodeNames(request.question))
			{
				if (names >= kGrepNames)
					break;
				if (sources.graph.Locate(request.repositoryId, name) || !sources.symbols.ByQualifiedName(request.repositoryId, name).empty())
					continue;
				patterns.emplace_back(name, true);
				++names;
			}
			if (patterns.empty())
				return std::string();
			std::map<std::string, std::vector<SymbolRecord>> symbolsByPath;
			const auto enclosing = [&](const std::string& path, int line) -> std::string
			{
				auto found = symbolsByPath.find(path);
				if (found == symbolsByPath.end())
				{
					std::vector<SymbolRecord> symbols;
					if (const std::optional<FileRecord> file = sources.files.GetByPath(request.repositoryId, path))
						symbols = sources.symbols.ForFile(file->id);
					found = symbolsByPath.emplace(path, std::move(symbols)).first;
				}
				const SymbolRecord* best = nullptr;
				for (const SymbolRecord& symbol : found->second)
					if (symbol.startLine <= line && line <= symbol.endLine && (best == nullptr || symbol.endLine - symbol.startLine < best->endLine - best->startLine))
						best = &symbol;
				return (best != nullptr ? best->qualifiedName : std::string());
			};
			grep::CodeSearch& search = grep::CodeSearchFor(request.root);
			grep::SearchResult merged;
			for (const auto& [text, isName] : patterns)
			{
				if (merged.hits.size() >= kGrepHitsTotal)
					break;
				grep::SearchQuery query;
				query.pattern = text;
				query.caseSensitive = isName;
				query.wholeWord = isName;
				query.maxHits = kGrepHitsPerPattern;
				query.contextLines = 0;
				query.timeout = kGrepTime;
				query.resolveSymbol = enclosing;
				grep::SearchResult found = search.SearchAndWait(query);
				for (grep::SearchHit& hit : found.hits)
					if (merged.hits.size() < kGrepHitsTotal)
						merged.hits.push_back(std::move(hit));
			}
			if (merged.hits.empty())
				return std::string();
			const std::string header = "Text matches (a plain text search of the files, not the index; check them):\n";
			std::size_t bytes = static_cast<std::size_t>(tokensLeft) * 3;
			std::string body;
			for (int attempt = 0; attempt < 6; ++attempt)
			{
				body = grep::RenderSearchResult(merged, bytes, false);
				if (EstimateTokens(header + body) <= tokensLeft)
					break;
				bytes /= 2;
				body.clear();
			}
			if (body.empty())
				return std::string();
			for (const grep::SearchHit& hit : merged.hits)
				if (body.find(hit.path + ":" + std::to_string(hit.line) + ":") != std::string::npos)
					files.push_back({ hit.path, hit.line, hit.line, ChunkSource::Lexical, "grep" });
			return header + body;
		}
	}

	ContextSeed BuildContextSeed(const SeedSources& sources, const SeedRequest& request)
	{
		RetrievalInput input;
		input.repositoryId = request.repositoryId;
		input.root = request.root;
		input.pinnedPaths = request.pinnedPaths;
		input.symbolHits = sources.search.Symbols(request.repositoryId, request.question, kSearchHits);
		std::vector<std::string> seeds;
		for (std::size_t index = 0; index < input.symbolHits.size() && static_cast<int>(index) < kGraphSeeds; ++index)
			seeds.push_back(input.symbolHits[index].symbol.qualifiedName);
		std::vector<std::string> neighbours;
		input.facts = sources.graph.FactsAround(request.repositoryId, seeds, sources.settings.maxGraphFacts, &neighbours);
		for (const std::string& name : neighbours)
		{
			if (static_cast<int>(input.graphSymbols.size()) >= kGraphSymbols)
				break;
			const std::vector<SymbolRecord> found = sources.symbols.ByQualifiedName(request.repositoryId, name);
			if (!found.empty())
				input.graphSymbols.push_back(found.front());
		}

		RetrievalSettings seedSettings = sources.settings;
		seedSettings.contextTokenBudget = sources.settings.seedTokenBudget;
		seedSettings.pinnedTokenBudget = sources.settings.seedTokenBudget / 2;
		ContextBuilder builder(sources.files, sources.symbols, seedSettings);
		const ContextBundle bundle = builder.Build(input);

		ContextSeed seed;
		const std::string overview = Overview(sources.atlas);
		std::vector<std::string> parts = { "## Starting context",
			"Found by a local search before you were asked. Use it to skip searching, but check anything you rely on with the tools." };
		if (!overview.empty())
			parts.push_back(overview);
		if (!request.workingSet.empty())
		{
			std::string used = "Files this conversation already used: ";
			for (std::size_t index = 0; index < request.workingSet.size(); ++index)
				used += (index ? ", " : "") + request.workingSet[index];
			parts.push_back(used);
		}
		if (const std::string shaped = ShapedAnswers(sources, request); !shaped.empty())
			parts.push_back(shaped);
		if (!bundle.chunks.empty() || !bundle.facts.empty())
			parts.push_back(RenderContext(bundle));
		for (std::size_t index = 0; index < parts.size(); ++index)
			seed.text += (index ? "\n\n" : "") + parts[index];
		for (const CodeChunk& chunk : bundle.chunks)
			seed.files.push_back({ chunk.relPath, chunk.startLine, chunk.endLine, chunk.source });
		// Text the index does not know (a log text, a setting key, a new name): a few lines of plain search, inside the seed budget.
		if (const std::string grepped = GrepSection(sources, request, sources.settings.seedTokenBudget - EstimateTokens(seed.text), seed.files); !grepped.empty())
			seed.text += (seed.text.empty() ? "" : "\n\n") + grepped;
		seed.tokens = EstimateTokens(seed.text);
		return seed;
	}
}
