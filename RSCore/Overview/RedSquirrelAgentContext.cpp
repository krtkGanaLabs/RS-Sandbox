#include "RedSquirrelAgentContext.h"

#include "RedSquirrelAgentPr.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

namespace redsquirrel
{
	std::string CapText(const std::string& text, std::size_t most);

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

		// Lines first..last (1-based), at most maxLines; a cut ends with a line saying so.
		std::string Slice(const std::vector<std::string>& lines, int first, int last, int maxLines)
		{
			std::string text;
			int shown = 0;
			first = (std::max)(first, 1);
			last = (std::min)(last, static_cast<int>(lines.size()));
			for (int number = first; number <= last; ++number)
			{
				if (++shown > maxLines)
				{
					text += "// ... " + std::to_string(last - number + 1) + " more lines\n";
					break;
				}
				text += CapText(lines[static_cast<std::size_t>(number - 1)], 400) + "\n";
			}
			return text;
		}

		// A block with no code is not written empty: it says why, so the reader does not look for what is not there.
		std::string Fence(const std::string& code, const char* whenEmpty = "(source not available)")
		{
			if (code.find_first_not_of(" \t\r\n") == std::string::npos)
				return (std::string(whenEmpty) + "\n");
			return ("```cpp\n" + code + (code.empty() || code.back() != '\n' ? "\n" : "") + "```\n");
		}

		std::string Where(const std::string& relPath, int line)
		{
			return (relPath + ":" + std::to_string(line));
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		bool StartsWith(const std::string& text, const std::string& prefix)
		{
			return (text.rfind(prefix, 0) == 0);
		}

		bool ValueLetter(char letter)
		{
			return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_' || letter == '-' || letter == '+' || letter == '/' || letter == '=' || letter == '.');
		}

		bool IdentifierLetter(char letter)
		{
			return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_');
		}

		// scheme://user:pass@host: the user and password are masked.
		std::string RedactUrls(const std::string& line)
		{
			std::string out;
			std::size_t at = 0;
			while (true)
			{
				const std::size_t scheme = line.find("://", at);
				if (scheme == std::string::npos)
					break;
				const std::size_t start = scheme + 3;
				std::size_t end = start;
				while (end < line.size() && line[end] != '/' && line[end] != '?' && line[end] != '#' && line[end] != '"' && line[end] != '\'' && line[end] != ' ' && line[end] != '\t' && line[end] != '<' && line[end] != '>')
					++end;
				const std::size_t sign = end == start ? std::string::npos : line.rfind('@', end - 1);
				if (sign != std::string::npos && sign >= start && line.substr(start, sign - start) != "git")
				{
					out += line.substr(at, start - at) + "[redacted]";
					at = sign;
				}
				else
				{
					out += line.substr(at, end - at);
					at = end;
				}
			}
			return (out + line.substr(at));
		}

		struct KeyWord
		{
			const char* text;
			bool whole;    // only as a word of its own (key, pat, pwd), not inside other names
			bool strong;   // a password-like name: any literal value counts, however short
		};

		bool WholeWordAt(const std::string& lower, std::size_t at, std::size_t length)
		{
			const bool before = at == 0 || !std::isalnum(static_cast<unsigned char>(lower[at - 1]));
			const bool after = at + length >= lower.size() || !std::isalnum(static_cast<unsigned char>(lower[at + length]));
			return (before && after);
		}

		// After a name like "password" or "token": an assignment of a literal gets its value cut ("x", x, <Password>x</Password>,
		// "Authorization: Basic x"). Appends the text from at to the cut and "[redacted]", and returns where to go on; at when nothing was cut.
		std::size_t RedactValueAfter(const std::string& line, std::size_t at, bool strong, std::string& out)
		{
			std::size_t position = at;
			while (position < line.size() && (IdentifierLetter(line[position]) || line[position] == '-' || line[position] == '"' || line[position] == '\'' || line[position] == ']'))
				++position;
			std::size_t probe = position;
			while (probe < line.size() && line[probe] == ' ')
				++probe;
			bool markup = false;
			if (probe < line.size() && (line[probe] == '=' || line[probe] == ':'))
			{
				position = probe + 1;
				if (position < line.size() && line[position] == '=')
					++position;
			}
			else if (position < line.size() && line[position] == '>')
			{
				markup = true;
				++position;
			}
			else
				return at;
			while (position < line.size() && line[position] == ' ')
				++position;
			if (position >= line.size())
				return at;
			if (markup)
			{
				const std::size_t close = line.find('<', position);
				const std::size_t end = close == std::string::npos ? line.size() : close;
				if (end <= position)
					return at;
				out += line.substr(at, position - at) + "[redacted]";
				return end;
			}
			// "Basic x" and "Bearer x": the scheme stays, the credential goes.
			std::size_t word = position;
			while (word < line.size() && std::isalpha(static_cast<unsigned char>(line[word])) != 0)
				++word;
			const std::string scheme = Lower(line.substr(position, word - position));
			bool afterScheme = false;
			if ((scheme == "basic" || scheme == "bearer" || scheme == "digest" || scheme == "token") && word + 1 < line.size() && line[word] == ' ')
			{
				position = word + 1;
				afterScheme = true;
			}
			if (line[position] == '"' || line[position] == '\'')
			{
				const std::size_t close = line.find(line[position], position + 1);
				if (close == std::string::npos || close == position + 1)
					return at;
				out += line.substr(at, position + 1 - at) + "[redacted]";
				return close;   // the closing quote is copied by the caller
			}
			std::size_t end = position;
			if (strong)
			{
				while (end < line.size() && std::isspace(static_cast<unsigned char>(line[end])) == 0 && line[end] != ';' && line[end] != ',' && line[end] != '<' && line[end] != '"' && line[end] != '\'' && line[end] != ')')
					++end;
				if (end == position || line.find('(', position) < end)
					return at;   // a call, not a literal
			}
			else
			{
				while (end < line.size() && ValueLetter(line[end]))
					++end;
				if (end - position < (afterScheme ? 6u : 12u) || (end < line.size() && line[end] == '('))
					return at;
			}
			out += line.substr(at, position - at) + "[redacted]";
			return end;
		}

		bool AdoToken(const std::string& word)
		{
			if (word.size() != 52)
				return false;
			return std::all_of(word.begin(), word.end(), [](char letter) { return ((letter >= 'a' && letter <= 'z') || (letter >= '2' && letter <= '7')); });
		}

		bool HighEntropy(const std::string& word)
		{
			if (word.size() < 40)
				return false;
			bool lower = false, upper = false, digit = false;
			for (const char letter : word)
			{
				lower = lower || (letter >= 'a' && letter <= 'z');
				upper = upper || (letter >= 'A' && letter <= 'Z');
				digit = digit || (letter >= '0' && letter <= '9');
			}
			return (lower && upper && digit);
		}

		std::string RedactLine(const std::string& input)
		{
			static const KeyWord words[] = { { "password", false, true }, { "passwd", false, true }, { "pwd", true, true }, { "secret", false, true },
				{ "token", false, false }, { "apikey", false, false }, { "api_key", false, false }, { "api-key", false, false }, { "accesskey", false, false },
				{ "access_key", false, false }, { "accountkey", false, false }, { "account_key", false, false }, { "credential", false, false },
				{ "connectionstring", false, false }, { "private_key", false, false }, { "authorization", false, false }, { "key", true, false }, { "pat", true, false } };
			const std::string line = RedactUrls(input);
			const std::string lower = Lower(line);
			std::string out;
			std::size_t at = 0;
			while (at < line.size())
			{
				std::size_t hit = std::string::npos;
				std::size_t hitEnd = 0;
				bool strong = false;
				for (const KeyWord& word : words)
				{
					const std::size_t length = std::string(word.text).size();
					std::size_t found = lower.find(word.text, at);
					while (found != std::string::npos && word.whole && !WholeWordAt(lower, found, length))
						found = lower.find(word.text, found + 1);
					if (found != std::string::npos && found < hit)
					{
						hit = found;
						hitEnd = found + length;
						strong = word.strong;
					}
				}
				const std::size_t bearer = lower.find("bearer ", at);
				if (bearer != std::string::npos && bearer < hit)
				{
					// "Bearer <token>" on its own.
					std::size_t end = bearer + 7;
					while (end < line.size() && ValueLetter(line[end]))
						++end;
					if (end - (bearer + 7) >= 8)
					{
						out += line.substr(at, bearer + 7 - at) + "[redacted]";
						at = end;
						continue;
					}
				}
				if (hit == std::string::npos)
					break;
				out += line.substr(at, hitEnd - at);
				at = RedactValueAfter(line, hitEnd, strong, out);
				if (at < hitEnd)
					at = hitEnd;
			}
			out += line.substr(at);

			// Well-known token shapes anywhere in the line.
			std::string shaped;
			std::size_t position = 0;
			while (position < out.size())
			{
				if (!(std::isalnum(static_cast<unsigned char>(out[position])) != 0 || out[position] == '_' || out[position] == '-'))
				{
					shaped.push_back(out[position++]);
					continue;
				}
				std::size_t end = position;
				while (end < out.size() && (std::isalnum(static_cast<unsigned char>(out[end])) != 0 || out[end] == '_' || out[end] == '-' || out[end] == '.'))
					++end;
				const std::string word = out.substr(position, end - position);
				const bool shape = word.size() >= 20 && (StartsWith(word, "ghp_") || StartsWith(word, "gho_") || StartsWith(word, "github_pat_") || StartsWith(word, "glpat-")
					|| StartsWith(word, "xoxb-") || StartsWith(word, "xoxp-") || StartsWith(word, "sk-") || (StartsWith(word, "AKIA") && word.size() == 20)
					|| (StartsWith(word, "eyJ") && word.size() >= 30));
				shaped += (shape || AdoToken(word) || HighEntropy(word)) ? std::string("[redacted]") : word;
				position = end;
			}
			return shaped;
		}

		// A commit body without the lines that name a person (Signed-off-by, Co-authored-by, Reviewed-by ...: name and e-mail).
		std::string WithoutPersonLines(const std::string& body)
		{
			std::string kept;
			for (const std::string& line : SplitLines(body))
			{
				const std::string lower = Lower(line);
				const bool person = (StartsWith(lower, "signed-off-by:") || StartsWith(lower, "co-authored-by:") || StartsWith(lower, "reviewed-by:")
					|| StartsWith(lower, "acked-by:") || StartsWith(lower, "tested-by:") || StartsWith(lower, "reported-by:") || StartsWith(lower, "author:"));
				if (!person)
					kept += line + "\n";
			}
			while (!kept.empty() && std::isspace(static_cast<unsigned char>(kept.back())))
				kept.pop_back();
			return kept;
		}

		// What the envelope, the contents list and the left-out list take of the budget, which the items may not use.
		constexpr int kEnvelopeReserveTokens = 600;

		struct Builder
		{
			const AgentSources& sources;
			AgentKind kind;
			AgentDepth depth;
			PrContext context;
			std::vector<std::string> extraNotIncluded;
			std::string what;   // "Axis::Home (function)"
			std::string error;
			ContextIndex index;   // the sources' index with secret files closed
			mutable std::map<std::string, std::vector<std::string>> lineCache;   // each file read once
			std::string subject;   // symbol: its name; conflict: the file (or the number of files)

			bool Large() const { return (depth == AgentDepth::Large); }

			void Add(ContextGroup group, const std::string& title, const std::string& relPath, int line, const std::string& text)
			{
				ContextItem item;
				item.group = group;
				item.title = title;
				item.relPath = relPath;
				item.line = line;
				item.text = RedactSecrets(CapText(text, 40000));
				item.tokens = EstimateTokens(item.text) + 12;
				context.items.push_back(std::move(item));
			}

			const std::vector<std::string>& LinesOf(const std::string& relPath) const
			{
				auto found = lineCache.find(relPath);
				if (found == lineCache.end())
					found = lineCache.emplace(relPath, index.readFile ? SplitLines(index.readFile(relPath)) : std::vector<std::string>()).first;
				return found->second;
			}

			// Every caller the index knows, one row each (file:line of the call); the first rows also carry the line of code that makes the call.
			// GatherContext shows at most eight callers, and a reader who is shown four callers takes them for all of them: so the packet says how many
			// there are, lists them all up to what the budget allows, and names how many rows it left out. `shownAbove` callers have an item of their own.
			void AddAllCallers(const ContextFunction& function, int codeRows, int shownAbove)
			{
				if (!index.callers)
					return;
				const std::vector<ContextRef> callers = index.callers(function.name);
				if (static_cast<int>(callers.size()) <= shownAbove)
					return;
				const int mostRows = (std::max)(20, context.budgetTokens / 80);
				std::string text = std::to_string(callers.size()) + " callers of `" + function.name + "` in the index, the most certain first; each row is the place of the call:\n\n";
				int rows = 0;
				// Rows that say the same thing are one line with a count and every file:line: the same line of code at the same certainty
				// (many callers that only "run X here"), or, with no code shown, the same function at several places.
				struct CallerGroup
				{
					std::string name;
					std::string label;
					std::string code;
					std::vector<std::string> places;   // file:line, and with a code line the caller's name after it
				};
				std::vector<CallerGroup> groups;
				for (const ContextRef& caller : callers)
				{
					if (rows >= mostRows)
						break;
					std::string code;
					if (rows < codeRows && caller.line > 0)
					{
						const std::vector<std::string>& lines = LinesOf(caller.relPath);
						if (caller.line <= static_cast<int>(lines.size()))
						{
							code = lines[static_cast<std::size_t>(caller.line - 1)];
							code.erase(0, code.find_first_not_of(" \t"));
							if (!code.empty())
								code = CapText(code, 160);
						}
					}
					const std::string label = ConfidenceLabel(caller.confidence);
					const auto same = std::find_if(groups.begin(), groups.end(), [&](const CallerGroup& group)
					{
						return (group.label == label && group.code == code && (!code.empty() || group.name == caller.name));
					});
					const std::string place = Where(caller.relPath, caller.line) + (code.empty() ? std::string() : " " + caller.name);
					if (same != groups.end())
						same->places.push_back(place);
					else
						groups.push_back({ caller.name, label, code, { place } });
					++rows;
				}
				for (const CallerGroup& group : groups)
				{
					if (group.places.size() == 1)
						text += "- " + group.places.front() + (group.code.empty() ? " " + group.name : std::string()) + " (" + group.label + ")";
					else
					{
						text += "- " + std::to_string(group.places.size()) + " callers (" + group.label + ")" + (group.code.empty() ? " of the same function " + group.name : std::string()) + " at ";
						for (std::size_t place = 0; place < group.places.size(); ++place)
							text += (place == 0 ? "" : ", ") + group.places[place];
					}
					if (!group.code.empty())
						text += ": `" + group.code + "`";
					text += "\n";
				}
				const int left = static_cast<int>(callers.size()) - rows;
				if (left > 0)
					extraNotIncluded.push_back(std::to_string(left) + " more callers of `" + function.name + "` (the list of " + std::to_string(callers.size()) + " is cut to " + std::to_string(rows) + " rows by the budget) [callers]");
				Add(ContextGroup::Signature, "all callers of " + function.name + " (" + std::to_string(callers.size()) + ")", std::string(), 0, text);
			}

			// What GatherContext finds around one function, filtered to the groups the target wants.
			void AddAround(const ContextFunction& function, const std::set<ContextGroup>& groups, bool callersOnly, int topRows)
			{
				ContextFunction fn = function;
				fn.isNew = true;
				// Small brings the other half of the function's file and the first test that reaches it when the target asks for those groups.
				const bool neighbours = (!Large() && (groups.count(ContextGroup::Pair) != 0 || groups.count(ContextGroup::Test) != 0));
				const PrContext gathered = GatherContext({ ContextChangedFile{ fn.relPath, std::string(), 0, 0, { fn } } }, index,
					Large() ? ContextDepth::Full : ContextDepth::Small, 1000000, std::chrono::seconds(8), neighbours);
				for (const std::string& phrase : gathered.leftOut)
					extraNotIncluded.push_back(phrase + " [neighbours]");
				int callers = 0;
				int callees = 0;
				for (const ContextItem& item : gathered.items)
				{
					if (groups.count(item.group) == 0)
						continue;
					if (item.group == ContextGroup::Signature)
					{
						const bool isCaller = StartsWith(item.title, "caller of");
						if (callersOnly && !isCaller)
							continue;
						if (++(isCaller ? callers : callees) > topRows)
							continue;
					}
					if (item.group == ContextGroup::Changed)
					{
						std::string text = item.text;
						if (StartsWith(text, "After ("))
							text = "Code (" + text.substr(7);
						Add(item.group, "code of " + fn.name, item.relPath, item.line, text);
						continue;
					}
					ContextItem copy = item;
					copy.text = RedactSecrets(CapText(copy.text, 40000));
					copy.tokens = EstimateTokens(copy.text) + 12;
					context.items.push_back(std::move(copy));
				}
				if (groups.count(ContextGroup::Signature) != 0)
					AddAllCallers(fn, topRows, (std::min)(topRows, 8));
			}

			void Symbol(const AgentTarget& target)
			{
				const AnswerCard card = sources.card ? sources.card(target.key) : AnswerCard();
				const std::size_t colon = target.key.find(':');
				const std::string name = colon == std::string::npos ? target.key : target.key.substr(colon + 1);
				std::optional<ContextFunction> function;
				if (StartsWith(target.key, "symbol:") && sources.findFunction)
					function = sources.findFunction(name);
				if (card.Empty() && !function)
				{
					error = "Nothing in the index for " + target.key;
					return;
				}
				const std::string relPath = function ? function->relPath : card.relPath;
				const int line = function ? function->start : card.line;
				subject = (card.title.empty() ? name : card.title);
				what = (card.title.empty() ? name : card.title) + (card.kind.empty() ? std::string() : " (" + card.kind + ")");
				if (function)
				{
					std::string about;
					if (!card.signature.empty())
						about += "Signature: `" + card.signature + "`\n\n";
					about += "Location: " + (card.where.empty() ? Where(relPath, line) : card.where) + "\n\n";
					if (!card.purpose.empty())
						about += "Purpose: " + card.purpose + "\n";
					Add(ContextGroup::Changed, "about " + (card.title.empty() ? name : card.title), relPath, line, about);
				}
				else
					Add(ContextGroup::Changed, "about " + (card.title.empty() ? name : card.title), relPath, line, AnswerCardMarkdown(card));
				if (function)
				{
					// The function's own code goes into Small too: an agent cannot explain code it was not shown.
					std::set<ContextGroup> groups = { ContextGroup::Changed, ContextGroup::Signature, ContextGroup::Pair, ContextGroup::Test };
					if (Large())
						groups = { ContextGroup::Changed, ContextGroup::Signature, ContextGroup::CallSite, ContextGroup::CalleeBody, ContextGroup::TypeDeclaration,
							ContextGroup::TypeBody, ContextGroup::Test, ContextGroup::Commits };
					AddAround(*function, groups, false, Large() ? 8 : 5);
				}
				else if (Large() && index.recentCommits && !relPath.empty())
				{
					std::string text;
					int shown = 0;
					for (const std::string& commit : index.recentCommits(relPath))
						if (++shown <= 5)
							text += "- " + commit + "\n";
					if (!text.empty())
						Add(ContextGroup::Commits, "last commits of " + relPath, relPath, 1, text);
				}
			}

			void Selection(const AgentTarget& target)
			{
				const std::vector<std::string>& lines = LinesOf(target.relPath);
				if (lines.empty())
				{
					error = "Cannot read " + target.relPath;
					return;
				}
				const int first = (std::max)(target.firstLine, 1);
				const int last = (std::max)(target.lastLine, first);
				what = "lines " + std::to_string(first) + "-" + std::to_string(last) + " of " + target.relPath;
				subject = what;
				Add(ContextGroup::Changed, "selection " + std::to_string(first) + "-" + std::to_string(last), target.relPath, first, Fence(Slice(lines, first, last, 200)));
				const std::optional<ContextFunction> function = sources.enclosing ? sources.enclosing(target.relPath, first) : std::nullopt;
				if (!function)
					return;
				if (function->start != first || function->end != last)
					Add(ContextGroup::Changed, "enclosing function " + function->name, target.relPath, function->start,
						Where(target.relPath, function->start) + "-" + std::to_string(function->end) + ":\n" + Fence(Slice(lines, function->start, function->end, 150)));
				if (Large())
					AddAround(*function, { ContextGroup::Signature, ContextGroup::CallSite, ContextGroup::TypeDeclaration, ContextGroup::TypeBody, ContextGroup::Test }, true, 8);
				else
				{
					AddAllCallers(*function, 3, 0);
					AddAround(*function, { ContextGroup::Pair, ContextGroup::Test }, true, 0);
				}
			}

			// A commit: its message, then the patch of each file (Small cuts a long patch to its first lines, Large keeps more).
			void Commit(const AgentTarget& target)
			{
				const std::optional<AgentCommit> commit = sources.commit ? sources.commit(target.key) : std::nullopt;
				if (!commit || commit->hash.empty())
				{
					error = "Cannot read the commit " + target.key;
					return;
				}
				const std::string shortHash = commit->hash.substr(0, 7);
				subject = shortHash;
				what = "commit " + shortHash + " " + commit->subject;
				Add(ContextGroup::Signature, "commit message " + shortHash, std::string(), 0,
					commit->subject + "\n\n" + (commit->body.empty() ? std::string() : WithoutPersonLines(commit->body) + "\n\n") + "Commit: " + shortHash + "\nDate: " + commit->date + "\n");   // no author, no e-mail
				int shown = 0;
				int used = EstimateTokens(context.items.back().text);
				std::vector<std::string> skippedFiles;   // named in one line, so the left-out list itself stays short
				const int limit = context.budgetTokens - kEnvelopeReserveTokens;
				for (const AgentCommitFile& file : commit->files)
				{
					if (LooksLikeSecretFile(file.path))
						continue;   // never read, and not named in the packet
					if (++shown > (Large() ? 60 : 30))
					{
						skippedFiles.push_back(file.path);
						continue;
					}
					const std::vector<std::string> patchLines = SplitLines(file.patch);
					const int most = Large() ? 600 : 120;
					std::string text;
					for (std::size_t at = 0; at < patchLines.size() && static_cast<int>(at) < most; ++at)
						text += patchLines[at] + "\n";
					const int cost = EstimateTokens(text) + 12;
					if (shown > 1 && used + cost > limit)
					{
						skippedFiles.push_back(file.path);
						continue;
					}
					if (static_cast<int>(patchLines.size()) > most)
						extraNotIncluded.push_back(std::to_string(patchLines.size() - static_cast<std::size_t>(most)) + " more patch lines of " + file.path);
					used += cost;
					Add(ContextGroup::Changed, "patch of " + file.path + " (+" + std::to_string(file.added) + " -" + std::to_string(file.removed) + ")", file.path, 1,
						"```diff\n" + text + "```\n");
				}
				if (!skippedFiles.empty())
				{
					std::string names;
					for (std::size_t at = 0; at < skippedFiles.size() && at < 5; ++at)
						names += (at == 0 ? "" : ", ") + skippedFiles[at];
					extraNotIncluded.push_back("patches of " + std::to_string(skippedFiles.size()) + " more files [budget]: " + names + (skippedFiles.size() > 5 ? ", and " + std::to_string(skippedFiles.size() - 5) + " more" : std::string()));
				}
			}

			std::string LineText(const std::string& relPath, int line, int around = 0) const
			{
				const std::vector<std::string>& lines = LinesOf(relPath);
				if (lines.empty() || line < 1)
					return std::string();
				return Fence(Slice(lines, line - around, line + around, 2 * around + 1));
			}

			void Finding(const AgentTarget& target)
			{
				if (target.findings.empty())
				{
					error = "No finding given";
					return;
				}
				const StaticFinding& finding = target.findings.front();
				const AgentRule rule = sources.rule ? sources.rule(finding.check) : AgentRule();
				what = (rule.name.empty() ? finding.check : rule.name) + " at " + Where(finding.path, finding.line);
				std::string text = "- Rule: **" + (rule.name.empty() ? finding.check : rule.name) + "** (`" + finding.check + "`)\n";
				const std::string source = rule.source.empty() ? finding.citation.Label() : rule.source;
				text += "- Source guideline: " + (source.empty() ? std::string("none named for this rule") : source) + "\n";
				if (!rule.guideline.empty())
					text += "- Guideline text: " + rule.guideline + "\n";
				Add(ContextGroup::Changed, "rule " + finding.check, finding.path, finding.line, text);
				const int last = (std::max)(finding.endLine, finding.line);
				const std::vector<std::string>& lines = LinesOf(finding.path);
				std::string where = "Finding: " + finding.message + "\n\n" + Where(finding.path, finding.line) + (last > finding.line ? "-" + std::to_string(last) : std::string()) + "\n";
				// The whole function around the finding; 30 lines around it when no function is known.
				const std::optional<ContextFunction> function = sources.enclosing ? sources.enclosing(finding.path, finding.line) : std::nullopt;
				if (!lines.empty() && function && function->end >= function->start && function->start > 0)
					where += "In `" + function->name + "`, " + Where(finding.path, function->start) + "-" + std::to_string(function->end) + ":\n\n" + Fence(Slice(lines, function->start, function->end, 150));
				else if (!lines.empty())
					where += Fence(Slice(lines, finding.line - 15, last + 15, 60));
				Add(ContextGroup::Changed, "the lines", finding.path, finding.line, where);
				if (!Large())
					return;
				int similar = 0;
				for (std::size_t index = 1; index < target.findings.size(); ++index)
				{
					const StaticFinding& other = target.findings[index];
					if (++similar > 12)
					{
						extraNotIncluded.push_back("similar findings (" + std::to_string(target.findings.size() - 13) + " more): the first 12 are shown");
						break;
					}
					Add(ContextGroup::CallSite, "similar " + Where(other.path, other.line), other.path, other.line, other.message + "\n\n" + LineText(other.path, other.line));
				}
			}

			void TestsReport(const AgentTarget& target)
			{
				const StaticRun& run = target.run;
				what = run.scope.empty() ? std::string("static checks report") : run.scope;
				subject = run.scope.empty() ? std::string("static checks report") : "static checks report (" + run.scope + ")";
				std::map<std::string, int> perCheck;
				int errors = 0;
				int fresh = 0;
				std::vector<const StaticFinding*> newOnes;
				for (const StaticFinding& finding : run.findings)
				{
					++perCheck[finding.check];
					errors += FindingSeverity(finding) == "error" ? 1 : 0;
					if (!target.hasBaseline || target.newFindings.count(AgentFindingKey(finding)) != 0)
					{
						++fresh;
						newOnes.push_back(&finding);
					}
				}
				std::string summary = run.scope + (run.started.empty() ? std::string() : ", " + run.started) + "\n\n- " + std::to_string(run.findings.size()) + " findings, "
					+ std::to_string(errors) + " errors, " + std::to_string(run.files) + " files, " + std::to_string(run.lines) + " lines\n";
				summary += !target.hasBaseline ? "- No baseline: every finding counts as new\n" : "- " + std::to_string(fresh) + " new since the baseline\n";
				for (const auto& [check, count] : perCheck)
					summary += "- " + check + ": " + std::to_string(count) + "\n";
				Add(ContextGroup::Changed, "summary", std::string(), 0, summary);

				// The new findings per file (never cut, capped), then in Large every finding with its line.
				const std::size_t cap = Large() ? 400 : 80;
				const auto perFile = [&](const std::vector<const StaticFinding*>& rows, ContextGroup group, bool withCode, const std::string& title)
				{
					std::map<std::string, std::vector<const StaticFinding*>> byFile;
					std::size_t counted = 0;
					for (const StaticFinding* row : rows)
					{
						if (++counted > cap)
							break;
						byFile[row->path].push_back(row);
					}
					for (const auto& [path, findings] : byFile)
					{
						const std::vector<std::string> lines = withCode ? LinesOf(path) : std::vector<std::string>();
						std::string text;
						for (const StaticFinding* row : findings)
						{
							text += "- line " + std::to_string(row->line) + " `" + row->check + "`: " + row->message + "\n";
							if (withCode && row->line >= 1 && row->line <= static_cast<int>(lines.size()))
								text += Fence(Slice(lines, row->line, row->line, 1));
						}
						Add(group, title + " " + path, path, findings.front()->line, text);
					}
					if (rows.size() > cap)
						extraNotIncluded.push_back(std::to_string(rows.size() - cap) + " more findings (cap of " + std::to_string(cap) + ")");
				};
				if (Large())
				{
					std::vector<const StaticFinding*> all;
					for (const StaticFinding& finding : run.findings)
						all.push_back(&finding);
					perFile(all, ContextGroup::CallSite, true, "findings in");
				}
				else
					perFile(newOnes, ContextGroup::Signature, false, "new findings in");
			}

			void Conflict(const AgentTarget& target)
			{
				const std::vector<AgentConflict> files = sources.conflicts ? sources.conflicts(target.relPath) : std::vector<AgentConflict>();
				if (files.empty())
				{
					error = "No file is in conflict";
					return;
				}
				subject = files.size() == 1 ? files.front().path : std::to_string(files.size()) + " files";
				what = files.size() == 1 ? "conflict in " + files.front().path : std::to_string(files.size()) + " files in conflict";
				std::vector<AgentConflict> shown;
				for (const AgentConflict& file : files)
				{
					if (LooksLikeSecretFile(file.path))
						continue;   // never read, and not named in the packet
					if (shown.size() >= 20)
						extraNotIncluded.push_back(file.path + " (more than 20 files in conflict)");
					else
						shown.push_back(file);
				}
				if (shown.empty())
				{
					error = "Only secret files are in conflict: nothing to copy";
					return;
				}
				int used = 0;
				const int limit = context.budgetTokens - kEnvelopeReserveTokens;
				std::size_t written = 0;
				for (const AgentConflict& file : shown)
				{
					std::string hunks;
					int number = 0;
					for (const AgentConflictHunk& hunk : file.hunks)
					{
						if (++number > 12)
						{
							extraNotIncluded.push_back(std::to_string(file.hunks.size() - 12) + " more regions of " + file.path);
							break;
						}
						hunks += "Region " + std::to_string(number) + " (line " + std::to_string(hunk.line) + ")\n\nBase (before both):\n" + Fence(CapText(hunk.base, 4000), "(empty)")
							+ "\nMaster:\n" + Fence(CapText(hunk.master, 4000), "(empty)") + "\nMine:\n" + Fence(CapText(hunk.mine, 4000), "(empty)") + "\n";
					}
					if (hunks.empty())
						hunks = "No regions to show: one side deleted the file or the markers are gone.\n";
					const int cost = EstimateTokens(hunks) + 40;
					if (written > 0 && used + cost > limit)
					{
						extraNotIncluded.push_back("regions of " + file.path + " [budget]");
						continue;
					}
					++written;
					used += cost;
					Add(ContextGroup::Changed, "conflicting regions of " + file.path, file.path, file.hunks.empty() ? 1 : file.hunks.front().line, hunks);
					Add(ContextGroup::Signature, "both commit messages for " + file.path, file.path, 1,
						"- Master: " + (file.masterMessage.empty() ? std::string("(not found)") : file.masterMessage) + "\n- Mine: "
						+ (file.mineMessage.empty() ? std::string("(not found)") : file.mineMessage) + "\n");
				}
				if (!Large())
					return;
				for (const AgentConflict& file : shown)
				{
					if (!file.masterChanges.empty())
						Add(ContextGroup::Family, "what master changed in " + file.path, file.path, 1, "```diff\n" + file.masterChanges + (file.masterChanges.back() == '\n' ? "" : "\n") + "```\n");
					if (!file.masterSide.empty())
						Add(ContextGroup::WholeFile, "master's side of " + file.path, file.path, 1, Fence(Slice(SplitLines(file.masterSide), 1, 400, 400)));
					if (!file.mineSide.empty())
						Add(ContextGroup::WholeFile, "my side of " + file.path, file.path, 1, Fence(Slice(SplitLines(file.mineSide), 1, 400, 400)));
				}
			}
		};

		const char* LeftOutAtSmall(AgentKind kind)
		{
			switch (kind)
			{
			case AgentKind::Symbol: return "caller call sites, callee bodies, the types used, tests reaching it and recent commits";
			case AgentKind::Selection: return "callers and their call sites, the types used and the tests reaching the function";
			case AgentKind::Finding: return "the whole function and similar findings";
			case AgentKind::TestsReport: return "the unchanged findings and the code line of each";
			case AgentKind::Conflict: return "both whole files and what master changed in them";
			case AgentKind::Pr: return "call sites, callee bodies, class family, commits, small files and all but the first test case per changed function";
			case AgentKind::Commit: return "the long patches of the files, cut to their first lines";
			}
			return "";
		}

		std::string Cleaned(const std::string& text, const std::string& rootPath)
		{
			return RedactSecrets(ScrubLocalPaths(text, rootPath));
		}

		// The last lines of a Small packet: what Small leaves out on purpose.
		std::string SmallNote(AgentKind kind, AgentDepth depth)
		{
			return (depth == AgentDepth::Small ? "\nSmall leaves out on purpose: " + std::string(LeftOutAtSmall(kind)) + ". Copy Large to get them.\n" : std::string());
		}

		// ---- The envelope every in-scope prompt starts with: task, goal, where, size, then the answer format ----------------
		std::string TaskTitle(AgentKind kind, const std::string& subject)
		{
			switch (kind)
			{
			case AgentKind::Pr: return "Review " + (subject.empty() ? std::string("the branch") : subject) + " against its story";
			case AgentKind::Symbol: return "Explain " + subject;
			case AgentKind::Selection: return "Explain " + subject;
			case AgentKind::Finding: return "Judge and fix " + subject;
			case AgentKind::TestsReport: return "Triage the " + subject;
			case AgentKind::Commit: return "Review commit " + subject;
			case AgentKind::Conflict: return (subject.size() > 6 && subject.compare(subject.size() - 6, 6, " files") == 0 ? "Resolve the conflicts in " + subject : "Resolve the conflict in " + subject);
			default: return subject;
			}
		}

		std::string GoalLine(AgentKind kind, bool branchOnly = false)
		{
			switch (kind)
			{
			case AgentKind::Pr: return std::string(branchOnly ? "Review this branch (it has no pull request yet) against its story and the team's rules." : "Review this pull request against its story and the team's rules.") + " Everything you need is below; answer in one pass and do not ask for files.";
			case AgentKind::Symbol: return "Explain this code so a colleague can change it safely. Use only what is below: where the code of a caller or callee is not shown, do not guess what it does, name it under Gaps. Answer in one pass and do not ask for files.";
			case AgentKind::Conflict: return "Resolve every conflicting region so the file builds and keeps both intents; where both cannot be kept, say so and pick the safer side. Everything you need is below; answer in one pass and do not ask for files.";
			case AgentKind::Selection: return "Explain this selection of code so a colleague can change it safely. Everything you need is below; answer in one pass and do not ask for files.";
			case AgentKind::Finding: return "Judge whether this finding of the static checks is right and, if it is, give the smallest fix that follows the rule. Everything you need is below; answer in one pass and do not ask for files.";
			case AgentKind::TestsReport: return "Sort the findings of this static checks report into real problems and noise, and say what to fix first. Everything you need is below; answer in one pass and do not ask for files.";
			case AgentKind::Commit: return "Review this commit: what it changes, whether the message matches, and what is wrong or missing. Everything you need is below; answer in one pass and do not ask for files.";
			}
			return "";
		}

		const char* AnswerFormatText(AgentKind kind)
		{
			switch (kind)
			{
			case AgentKind::Pr:
				return "1. Findings, one per line: file:line \xC2\xB7 severity (high/medium/low) \xC2\xB7 problem \xC2\xB7 suggested fix.\n"
					"2. Story check: each acceptance criterion \xE2\x86\x92 met / not met / unclear, with file:line.\n"
					"3. Missing tests.\n"
					"4. Verdict: approve / approve with comments / changes needed.\n"
					"Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n";
			case AgentKind::Symbol:
				return "1. What it does (3\xE2\x80\x93" "5 lines).\n"
					"2. How it is used by its callers.\n"
					"3. Risks when changing it.\n"
					"4. Tests that cover it or are missing.\n"
					"Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n";
			case AgentKind::Conflict:
				return "For each conflicting region: the resolved code, then one line why (what master changed, what my commit changed).\n"
					"If both intents cannot be kept, say so, pick the safer side, and list what is lost.\n"
					"Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n";
			case AgentKind::Selection:
				return "1. What it does (3\xE2\x80\x93" "5 lines).\n"
					"2. Risks when changing it.\n"
					"3. Tests that cover it or are missing.\n"
					"Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n";
			case AgentKind::Finding:
				return "1. Verdict: real problem or false positive, one line why.\n"
					"2. The fix as code, following the rule and guideline above.\n"
					"3. Other places with the same problem, if the packet names them.\n"
					"Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n";
			case AgentKind::TestsReport:
				return "1. What to fix first, one per line: file:line \xC2\xB7 check \xC2\xB7 why it matters.\n"
					"2. What is noise or a false positive, grouped by check.\n"
					"3. One fix pattern for each check that repeats.\n"
					"Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n";
			case AgentKind::Commit:
				return "1. What the commit changes, in 3 lines.\n"
					"2. Problems, one per line: file:line \xC2\xB7 severity (high/medium/low) \xC2\xB7 problem \xC2\xB7 suggested fix.\n"
					"3. Does the message match the change?\n"
					"4. Missing tests.\n"
					"Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n";
			}
			return "";
		}

		// The Gaps lines of a pull request packet: what the packet itself left out (it knows), then what only the reader can name.
		std::string PrGapsLines(const std::vector<std::string>& leftOut)
		{
			std::string items;
			for (const std::string& item : leftOut)
				items += (items.empty() ? "" : "; ") + item;
			return "Gaps (left out by this packet): " + (items.empty() ? std::string("nothing") : items) + ".\n"
				"Other gaps: what else you needed that is not named above, at most 3 lines, or \"none\".\n";
		}

		std::string TestAnswerFormat(const std::vector<std::string>* leftOut)
		{
			return std::string("1. Missing tests, one per line: function \xC2\xB7 file:line \xC2\xB7 why it needs one.\n"
				"2. Test cases: for each, the name, the setup, the call, the expected result (code in the style of the existing tests above).\n"
				"3. Existing tests that should change, and why.\n")
				+ (leftOut ? PrGapsLines(*leftOut) : std::string("Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n"));
		}

		std::string PrAnswerFormat(bool partial, bool noStory, const std::vector<std::string>* leftOut)
		{
			std::string text = noStory ? "No story linked.\n" : "";
			int number = 1;
			text += std::to_string(number++) + ". Findings, one per line: file:line \xC2\xB7 severity (high/medium/low) \xC2\xB7 problem \xC2\xB7 suggested fix.\n";
			if (!noStory)
				text += std::to_string(number++) + ". Story check: each acceptance criterion \xE2\x86\x92 met / not met / unclear, with file:line.\n";
			text += std::to_string(number++) + ". Missing tests.\n";
			text += std::to_string(number) + (partial ? ". Verdict only on what is shown; list what is missing under Gaps.\n" : ". Verdict: approve / approve with comments / changes needed.\n");
			return text + (leftOut ? PrGapsLines(*leftOut) : std::string("Gaps: what this packet did not contain that you needed, at most 3 lines, or \"none\".\n"));
		}

		std::string Envelope(AgentKind kind, const std::string& subject, const AgentOrigin& origin, AgentDepth depth, int tokens, const std::string& placeLine = std::string(), bool branchOnly = false, bool testGoal = false, bool partial = false, bool noStory = false, const std::vector<std::string>* leftOut = nullptr)
		{
			const auto orElse = [](const std::string& value, const char* none) { return (value.empty() ? std::string(none) : value); };
			const std::string goal = (testGoal ? std::string("Write the tests this change is missing, from the tests that already reach it and the suggested cases. Everything you need is below; answer in one pass and do not ask for files.") : GoalLine(kind, branchOnly));
			const std::string title = (testGoal ? "Test " + subject : TaskTitle(kind, subject));
			const std::string format = (testGoal ? TestAnswerFormat(leftOut) : (kind == AgentKind::Pr ? PrAnswerFormat(partial, noStory, leftOut) : std::string(AnswerFormatText(kind))));
			return "# " + title + "\n\nGoal: " + goal + "\n\nRepository: " + orElse(origin.repository, "?") + " \xC2\xB7 branch " + orElse(origin.branch, "?")
				+ " \xC2\xB7 base " + orElse(origin.base, "-") + (origin.baseSha.empty() ? std::string() : " @ " + origin.baseSha) + " \xC2\xB7 " + orElse(origin.commit, "?") + (placeLine.empty() ? std::string() : "\n" + placeLine) + "\nSize: " + (depth == AgentDepth::Large ? "Large" : "Small")
				+ " \xC2\xB7 \xE2\x89\x88" + std::to_string(tokens) + " tokens\n\n## Answer format\n\n" + format + "\n";
		}
	}

	std::string AgentPlaceLine(const AgentSources& sources, const std::vector<std::string>& files)
	{
		std::vector<std::string> modules, projects, targets;
		const auto addOnce = [](std::vector<std::string>& list, const std::string& value)
		{
			if (!value.empty() && std::find(list.begin(), list.end(), value) == list.end())
				list.push_back(value);
		};
		for (const std::string& relPath : files)
		{
			if (relPath.empty() || LooksLikeSecretFile(relPath))
				continue;
			AgentPlace place = (sources.placeOf ? sources.placeOf(relPath) : AgentPlace());
			if (place.module.empty())
				place.module = (relPath.find('/') == std::string::npos ? std::string("(repository root)") : relPath.substr(0, relPath.find('/')));
			addOnce(modules, place.module);
			addOnce(projects, place.project);
			addOnce(targets, place.target);
		}
		if (modules.empty())
			return std::string();
		const auto joined = [](const std::vector<std::string>& list)
		{
			std::string text;
			for (std::size_t at = 0; at < list.size() && at < 3; ++at)
				text += (at == 0 ? "`" : ", `") + list[at] + "`";
			if (list.size() > 3)
				text += " and " + std::to_string(list.size() - 3) + " more";
			return text;
		};
		std::string line = "Where: module " + joined(modules);
		if (!projects.empty())
			line += " \xC2\xB7 project " + joined(projects);
		if (!targets.empty())
			line += " \xC2\xB7 build target " + joined(targets);
		return line;
	}

	AgentCommit ParseGitShow(const std::string& output)
	{
		AgentCommit commit;
		const std::size_t headerEnd = output.find('\x1e');
		if (headerEnd == std::string::npos)
			return commit;
		std::vector<std::string> fields;
		std::size_t start = 0;
		const std::string header = output.substr(0, headerEnd);
		for (std::size_t at = 0; at <= header.size(); ++at)
			if (at == header.size() || header[at] == '\x1f')
			{
				fields.push_back(header.substr(start, at - start));
				start = at + 1;
			}
		if (fields.size() < 4 || fields[0].empty())
			return commit;
		commit.hash = fields[0];
		commit.author = fields[1];
		commit.date = fields[2];
		commit.subject = fields[3];
		commit.body = fields.size() > 4 ? fields[4] : std::string();
		while (!commit.body.empty() && std::isspace(static_cast<unsigned char>(commit.body.back())))
			commit.body.pop_back();
		const std::string patch = output.substr(headerEnd + 1);
		std::size_t at = 0;
		const std::string marker = "diff --git ";
		while ((at = patch.find(marker, at)) != std::string::npos)
		{
			std::size_t next = patch.find("\n" + marker, at);
			next = next == std::string::npos ? patch.size() : next + 1;
			AgentCommitFile file;
			file.patch = patch.substr(at, next - at);
			const std::size_t lineEnd = file.patch.find('\n');
			const std::string first = file.patch.substr(0, lineEnd);
			const std::size_t split = first.rfind(" b/");
			file.path = split == std::string::npos ? first.substr(marker.size()) : first.substr(split + 3);
			for (const std::string& line : SplitLines(file.patch))
			{
				if (line.size() > 1 && line[0] == '+' && !StartsWith(line, "+++"))
					++file.added;
				else if (line.size() > 1 && line[0] == '-' && !StartsWith(line, "---"))
					++file.removed;
			}
			commit.files.push_back(std::move(file));
			at = next;
		}
		return commit;
	}

	const char* AgentKindName(AgentKind kind)
	{
		switch (kind)
		{
		case AgentKind::Symbol: return "symbol";
		case AgentKind::Selection: return "selection";
		case AgentKind::Finding: return "finding";
		case AgentKind::TestsReport: return "tests_report";
		case AgentKind::Conflict: return "conflict";
		case AgentKind::Pr: return "pr";
		case AgentKind::Commit: return "commit";
		}
		return "symbol";
	}

	bool AgentKindFromName(const std::string& name, AgentKind& kind)
	{
		for (const AgentKind candidate : { AgentKind::Symbol, AgentKind::Selection, AgentKind::Finding, AgentKind::TestsReport, AgentKind::Conflict, AgentKind::Pr, AgentKind::Commit })
			if (name == AgentKindName(candidate))
			{
				kind = candidate;
				return true;
			}
		return false;
	}

	const char* AgentDepthName(AgentDepth depth)
	{
		return (depth == AgentDepth::Large ? "large" : "small");
	}

	std::string AgentFindingKey(const StaticFinding& finding)
	{
		return (finding.check + "|" + finding.path + "|" + std::to_string(finding.line));
	}

	bool LooksLikeSecretFile(const std::string& relPath)
	{
		const std::string lower = Lower(relPath);
		const std::size_t slash = lower.find_last_of("/\\");
		const std::string name = slash == std::string::npos ? lower : lower.substr(slash + 1);
		if (name == ".env" || StartsWith(name, ".env.") || name == "id_rsa" || name == "id_ed25519" || StartsWith(name, "secrets.") || StartsWith(name, "secret.") || name == ".npmrc"
			|| name == ".netrc" || name == "credentials" || name == "credentials.json")
			return true;
		for (const char* extension : { ".pem", ".pfx", ".p12", ".key", ".keystore", ".jks" })
			if (name.size() > std::string(extension).size() && name.compare(name.size() - std::string(extension).size(), std::string::npos, extension) == 0)
				return true;
		return false;
	}

	std::string CapText(const std::string& text, std::size_t most)
	{
		if (text.size() <= most)
			return text;
		std::size_t end = most;
		while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
			--end;   // a continuation byte: back to the lead byte of the character
		return (text.substr(0, end) + " ... cut");
	}

	std::string RedactSecrets(const std::string& text)
	{
		std::string out;
		bool inPrivateKey = false;
		std::size_t start = 0;
		while (true)
		{
			std::size_t end = text.find('\n', start);
			const bool last = (end == std::string::npos);
			if (last)
				end = text.size();
			const std::string line = text.substr(start, end - start);
			const bool closes = (line.find("-----END") != std::string::npos);
			if (inPrivateKey)
				inPrivateKey = !closes;   // the key's lines are dropped
			else
			{
				if (line.find("-----BEGIN") != std::string::npos && line.find("PRIVATE KEY") != std::string::npos)
				{
					out += "[private key removed]";
					inPrivateKey = !closes;
				}
				else
					out += RedactLine(line);
				if (!last)
					out += '\n';
			}
			if (last)
				break;
			start = end + 1;
		}
		return out;
	}

	namespace
	{
		bool IsNameEnd(char letter)
		{
			return (std::isspace(static_cast<unsigned char>(letter)) != 0 || letter == '\\' || letter == '/' || letter == '"' || letter == '\'' || letter == '`' || letter == ')'
				|| letter == ',' || letter == ';' || letter == ':' || letter == '<' || letter == '>' || letter == '|');
		}

		// Every `from` (any case) in `text` becomes `to`.
		std::string ReplaceAnyCase(const std::string& text, const std::string& from, const std::string& to)
		{
			if (from.empty())
				return text;
			const std::string lowerText = Lower(text);
			const std::string lowerFrom = Lower(from);
			std::string out;
			std::size_t start = 0;
			for (std::size_t at = lowerText.find(lowerFrom); at != std::string::npos; at = lowerText.find(lowerFrom, start))
			{
				out += text.substr(start, at - start) + to;
				start = at + from.size();
			}
			return (out + text.substr(start));
		}

		// The name after a folder marker ("\\users\\", "/users/", "/home/") becomes <user>. A drive marker needs "X:" before it; the Unix
		// ones need the start of a word before them, so a URL path like host/home/page stays.
		std::string HideUserNames(const std::string& text, const std::string& marker, bool afterDrive)
		{
			const std::string lowerText = Lower(text);
			std::string out;
			std::size_t start = 0;
			for (std::size_t at = lowerText.find(marker); at != std::string::npos; at = lowerText.find(marker, start))
			{
				bool fits = false;
				if (afterDrive)
				{
					// "C:\Users\" and, as it stands in a C++ string literal, "C:\\Users\\".
					fits = (at >= 2 && text[at - 1] == ':' && std::isalpha(static_cast<unsigned char>(text[at - 2])) != 0)
						|| (at >= 3 && text[at - 1] == '\\' && text[at - 2] == ':' && std::isalpha(static_cast<unsigned char>(text[at - 3])) != 0);
				}
				else
				{
					const char before = at == 0 ? ' ' : text[at - 1];
					fits = (std::isspace(static_cast<unsigned char>(before)) != 0 || before == '"' || before == '\'' || before == '(' || before == '=' || before == '[' || before == '`'
						|| before == '<' || before == ',' || before == ';' || before == '|');
				}
				std::size_t nameStart = at + marker.size();
				if (fits && afterDrive && text[at - 1] == '\\' && nameStart < text.size() && text[nameStart] == '\\')
					++nameStart;   // the doubled form of a string literal: C:\\Users\\name
				std::size_t nameEnd = nameStart;
				while (nameEnd < text.size() && !IsNameEnd(text[nameEnd]))
					++nameEnd;
				if (!fits || nameEnd == nameStart || text.compare(nameStart, nameEnd - nameStart, "<user>") == 0)
				{
					out += text.substr(start, nameStart - start);
					start = nameStart;
					continue;
				}
				out += text.substr(start, nameStart - start) + "<user>";
				start = nameEnd;
			}
			return (out + text.substr(start));
		}
	}

	std::string ScrubLocalPaths(const std::string& text, const std::string& rootPath)
	{
		std::string out = text;
		std::string root = rootPath;
		while (root.size() > 3 && (root.back() == '\\' || root.back() == '/'))
			root.pop_back();
		if (root.size() >= 4)
		{
			std::string backslashes = root;
			std::string slashes = root;
			std::replace(backslashes.begin(), backslashes.end(), '/', '\\');
			std::replace(slashes.begin(), slashes.end(), '\\', '/');
			std::string doubled;
			for (const char letter : backslashes)
				doubled += (letter == '\\' ? std::string("\\\\") : std::string(1, letter));   // the folder as it stands in a string literal
			out = ReplaceAnyCase(out, doubled, "<repo>");
			out = ReplaceAnyCase(out, backslashes, "<repo>");
			out = ReplaceAnyCase(out, slashes, "<repo>");
		}
		out = HideUserNames(out, "\\users\\", true);
		out = HideUserNames(out, "/users/", true);
		out = HideUserNames(out, "/users/", false);
		out = HideUserNames(out, "/home/", false);
		return out;
	}

	ContextIndex StableOrder(const ContextIndex& index)
	{
		using RefLookup = std::function<std::vector<ContextRef>(const std::string&)>;
		const auto ordered = [](const RefLookup& source) -> RefLookup
		{
			if (!source)
				return source;
			return [source](const std::string& name)
			{
				std::vector<ContextRef> refs = source(name);
				std::stable_sort(refs.begin(), refs.end(), [](const ContextRef& left, const ContextRef& right)
					{ return (left.confidence != right.confidence ? left.confidence > right.confidence : left.name != right.name ? left.name < right.name
						: left.relPath != right.relPath ? left.relPath < right.relPath : left.line < right.line); });
				refs.erase(std::unique(refs.begin(), refs.end(), [](const ContextRef& left, const ContextRef& right)
					{ return (left.name == right.name && left.relPath == right.relPath && left.line == right.line); }), refs.end());
				return refs;
			};
		};
		ContextIndex stable = index;
		stable.callers = ordered(index.callers);
		stable.callees = ordered(index.callees);
		return stable;
	}

	std::string AgentHandoffMarkdown(const AgentHandoffInput& input)
	{
		std::size_t characters = 0;
		for (const AgentHandoffItem& item : input.items)
			characters += item.title.size() + item.text.size();
		const int tokens = EstimateTokens(std::string(characters, 'x'));
		std::string markdown = "# " + input.heading + "\n\n";
		markdown += "Task: " + input.task + "\n";
		if (!input.session.empty())
			markdown += "Session: " + input.session + "\n";
		markdown += "Size: " + std::to_string(input.items.size()) + (input.items.size() == 1 ? " item, " : " items, ") + "\xE2\x89\x88" + std::to_string(tokens) + " tokens\n\n## Contents\n\n";
		for (const AgentHandoffItem& item : input.items)
			markdown += "- " + item.title + "\n";
		if (!input.notIncluded.empty())
		{
			markdown += "\n## Not included (budget)\n\n";
			for (const std::string& line : input.notIncluded)
				markdown += "- " + line + "\n";
		}
		markdown += "\n";
		for (const AgentHandoffItem& item : input.items)
			markdown += "## " + item.title + "\n\n" + item.text + "\n\n";
		return RedactSecrets(ScrubLocalPaths(markdown, input.rootPath));
	}

	AgentContext BuildAgentContext(const AgentSources& sources, AgentKind kind, const AgentTarget& target, AgentDepth depth, int budgetTokens)
	{
		AgentContext result;
		result.budgetTokens = budgetTokens > 0 ? budgetTokens : (depth == AgentDepth::Large ? kFullBudgetTokens : kSmallBudgetTokens);

		if (kind == AgentKind::Pr && sources.prInput)
		{
			const std::optional<AgentPrInput> input = sources.prInput(target.key, target.notes);
			if (!input || (input->files.empty() && !input->commits.empty()))
			{
				result.error = "No changes found for this pull request or branch";
				return result;
			}
			AgentOrigin origin = sources.origin;
			if (!input->branch.empty())
				origin.branch = input->branch;
			origin.base = input->base;
			origin.baseSha = input->baseSha;
			const AgentPrBody body = BuildAgentPrBody(*input, sources.index, depth, result.budgetTokens, target.goal);
			result.notIncluded = body.notIncluded;
			result.title = (target.goal == AgentGoal::Test ? "Test " + origin.branch : "Review " + origin.branch + " against its story");
			const std::string closing = SmallNote(kind, depth);
			const bool partial = (depth == AgentDepth::Small || !body.notIncluded.empty());
			std::vector<std::string> changedPaths;
			for (const ContextChangedFile& file : input->files)
				changedPaths.push_back(file.relPath);
			const std::string placeLine = AgentPlaceLine(sources, changedPaths);
			result.markdown = Cleaned(Envelope(kind, origin.branch, origin, depth, 0, placeLine, !input->hasPullRequest, target.goal == AgentGoal::Test, partial, input->story.id == 0, &body.leftOut) + body.markdown + closing, sources.rootPath);
			result.tokens = EstimateTokens(result.markdown);
			result.markdown = Cleaned(Envelope(kind, origin.branch, origin, depth, result.tokens, placeLine, !input->hasPullRequest, target.goal == AgentGoal::Test, partial, input->story.id == 0, &body.leftOut) + body.markdown + closing, sources.rootPath);
			result.tokens = EstimateTokens(result.markdown);
			return result;
		}

		if (kind == AgentKind::Pr)
		{
			const std::string raw = sources.prPacket ? sources.prPacket(depth) : std::string();
			if (raw.empty())
			{
				result.error = "No packet for this pull request or branch";
				return result;
			}
			// Sections and contents lines about a secret file are dropped; the rest is cut to a size an agent can take.
			std::string packet;
			int skipLevel = 0;
			for (const std::string& line : SplitLines(CapText(raw, 400000)))
			{
				const int level = static_cast<int>(line.find_first_not_of('#'));
				const bool heading = StartsWith(line, "#") && level > 0 && level < 5 && line.size() > static_cast<std::size_t>(level) && line[static_cast<std::size_t>(level)] == ' ';
				if (heading && skipLevel > 0 && level <= skipLevel)
					skipLevel = 0;
				bool secret = false;
				std::string wordText;
				for (std::size_t position = 0; position <= line.size(); ++position)
				{
					const char letter = position < line.size() ? line[position] : ' ';
					if (std::isspace(static_cast<unsigned char>(letter)) != 0 || letter == '`' || letter == '(' || letter == ')')
					{
						secret = secret || (!wordText.empty() && LooksLikeSecretFile(wordText.substr(0, wordText.find(':'))));
						wordText.clear();
					}
					else
						wordText.push_back(letter);
				}
				if (secret && heading)
					skipLevel = level;
				if (secret || skipLevel > 0)
					continue;
				packet += line + "\n";
			}
			// The packet has its own contents and its own list of what the budget cut: read that list back.
			bool inList = false;
			for (const std::string& line : SplitLines(packet))
			{
				if (StartsWith(line, "## "))
					inList = (line.find("Not included") != std::string::npos);
				else if (inList && StartsWith(line, "- "))
					result.notIncluded.push_back(line.substr(2));
			}
			result.title = "Pull request packet";
			const std::string closing = SmallNote(kind, depth);
			result.markdown = Cleaned(Envelope(kind, sources.origin.branch, sources.origin, depth, 0) + packet + closing, sources.rootPath);
			result.tokens = EstimateTokens(result.markdown);
			result.markdown = Cleaned(Envelope(kind, sources.origin.branch, sources.origin, depth, result.tokens) + packet + closing, sources.rootPath);
			result.tokens = EstimateTokens(result.markdown);
			return result;
		}

		Builder builder{ sources, kind, depth, PrContext(), {}, std::string(), std::string(), sources.index, {}, {} };
		builder.context.depth = depth == AgentDepth::Large ? ContextDepth::Full : ContextDepth::Small;
		builder.context.budgetTokens = result.budgetTokens;
		if (sources.index.readFile)
		{
			const auto read = sources.index.readFile;
			builder.index.readFile = [read](const std::string& relPath) { return (LooksLikeSecretFile(relPath) ? std::string() : read(relPath)); };
		}
		builder.index = StableOrder(builder.index);
		switch (kind)
		{
		case AgentKind::Symbol: builder.Symbol(target); break;
		case AgentKind::Selection: builder.Selection(target); break;
		case AgentKind::Finding: builder.Finding(target); break;
		case AgentKind::TestsReport: builder.TestsReport(target); break;
		case AgentKind::Conflict: builder.Conflict(target); break;
		case AgentKind::Commit: builder.Commit(target); break;
		case AgentKind::Pr: break;
		}
		if (!builder.error.empty())
		{
			result.error = builder.error;
			return result;
		}
		// The envelope, the contents and the left-out list count against the budget too: the items get what is left.
		builder.context.budgetTokens = (std::max)(result.budgetTokens - kEnvelopeReserveTokens, result.budgetTokens / 4);
		for (std::size_t position = 0; position < builder.context.items.size(); ++position)
			builder.context.items[position].id = "C" + std::to_string(position + 1);
		CutToBudget(builder.context);

		for (const ContextItem& item : builder.context.items)
			if (!item.included)
				result.notIncluded.push_back(item.title + (item.relPath.empty() ? std::string() : " " + Where(item.relPath, item.line)) + " [" + ContextGroupName(item.group) + "]");
		for (const std::string& line : builder.extraNotIncluded)
			result.notIncluded.push_back(line);

		result.title = builder.what;
		std::vector<std::string> changedPaths;
		for (const ContextItem& item : builder.context.items)
			if (item.group == ContextGroup::Changed && !item.relPath.empty())
				changedPaths.push_back(item.relPath);
		const std::string placeLine = AgentPlaceLine(sources, changedPaths);
		const auto render = [&](int tokens)
		{
			std::string text = Envelope(kind, builder.subject.empty() ? builder.what : builder.subject, sources.origin, depth, tokens, placeLine);
			text += "## Contents\n\n";
			for (const ContextItem& item : builder.context.items)
				if (item.included)
					text += "- " + item.id + " " + item.title + (item.relPath.empty() ? std::string() : " — " + Where(item.relPath, item.line)) + "\n";
			if (!result.notIncluded.empty())
			{
				text += "\n## Not included (budget)\n\n";
				for (const std::string& line : result.notIncluded)
					text += "- " + line + "\n";
			}
			text += SmallNote(kind, depth);
			for (const ContextItem& item : builder.context.items)
				if (item.included)
					text += "\n## " + item.id + " " + item.title + "\n\n" + item.text + (item.text.empty() || item.text.back() != '\n' ? "\n" : "");
			return Cleaned(text, sources.rootPath);
		};
		result.markdown = render(0);
		result.tokens = EstimateTokens(result.markdown);
		result.markdown = render(result.tokens);
		result.tokens = EstimateTokens(result.markdown);
		return result;
	}
}
