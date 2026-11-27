#include "RedSquirrelCodeSearch.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <string_view>
#include <iterator>

#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelThreads.h"
#include "RedSquirrelTrigramIndex.h"
#include "RedSquirrelUtf8.h"

namespace redsquirrel::grep
{
	namespace
	{
		constexpr std::uintmax_t kMaxFileBytes = 4u * 1024u * 1024u;
		constexpr std::size_t kBinaryProbeBytes = 8192;
		constexpr std::size_t kLineTextBytes = 400;
		constexpr std::size_t kRegexLineBytes = 1500;    // std::regex is quadratic and recurses per character: a longer line is tested on its first 1500 bytes
		constexpr std::size_t kMaxRegexLength = 500;
		constexpr std::size_t kMaxGlobLength = 200;
		constexpr std::size_t kMinFilesPerChunk = 48;
		constexpr std::size_t kMaxChunks = 32;
		constexpr auto kFileListLifetime = std::chrono::seconds(2);
		constexpr auto kFreshFile = std::chrono::seconds(2);

		unsigned char Fold(unsigned char letter)
		{
			return ((letter >= 'A' && letter <= 'Z') ? static_cast<unsigned char>(letter + ('a' - 'A')) : letter);
		}

		bool IsWordCharacter(char letter)
		{
			const unsigned char value = static_cast<unsigned char>(letter);
			return (std::isalnum(value) != 0 || value == '_' || value >= 0x80);
		}

		bool IsWordBounded(std::string_view text, std::size_t from, std::size_t to)
		{
			const bool leftOk = (from == 0 || !IsWordCharacter(text[from - 1]));
			const bool rightOk = (to >= text.size() || !IsWordCharacter(text[to]));
			return (leftOk && rightOk);
		}

		// Cuts a long line to about kLineTextBytes around the match, on character boundaries.
		std::string CutLine(std::string_view line, std::size_t matchAt)
		{
			while (!line.empty() && line.back() == '\r')
				line.remove_suffix(1);
			if (line.size() <= kLineTextBytes)
				return std::string(line);
			std::size_t start = (matchAt > 150 ? matchAt - 150 : 0);
			if (start + kLineTextBytes > line.size())
				start = line.size() - kLineTextBytes;
			while (start > 0 && start < line.size() && (static_cast<unsigned char>(line[start]) & 0xC0) == 0x80)
				--start;
			std::size_t end = (std::min)(start + kLineTextBytes, line.size());
			while (end > start && end < line.size() && (static_cast<unsigned char>(line[end]) & 0xC0) == 0x80)
				--end;
			std::string cut(line.substr(start, end - start));
			if (start > 0)
				cut = "\xE2\x80\xA6" + cut;
			if (end < line.size())
				cut += "\xE2\x80\xA6";
			return cut;
		}

		// ---- globs ---------------------------------------------------------------------------------------------------

		bool GlobAt(const char* pattern, const char* patternEnd, const char* text, const char* textEnd)
		{
			while (pattern < patternEnd)
			{
				const char letter = *pattern;
				if (letter == '*')
				{
					if (pattern + 1 < patternEnd && pattern[1] == '*')
					{
						const char* rest = pattern + 2;
						const bool directoryAfter = (rest < patternEnd && *rest == '/');
						if (directoryAfter)
							++rest;
						for (const char* at = text;; ++at)
						{
							if ((!directoryAfter || at == text || at[-1] == '/') && GlobAt(rest, patternEnd, at, textEnd))
								return true;
							if (at >= textEnd)
								return false;
						}
					}
					for (const char* at = text;; ++at)
					{
						if (GlobAt(pattern + 1, patternEnd, at, textEnd))
							return true;
						if (at >= textEnd || *at == '/')
							return false;
					}
				}
				if (text >= textEnd)
					return false;
				if (letter == '?')
				{
					if (*text == '/')
						return false;
				}
				else if (letter == '[')
				{
					const char* close = pattern + 1;
					if (close < patternEnd && (*close == '!' || *close == '^'))
						++close;
					if (close < patternEnd && *close == ']')
						++close;
					while (close < patternEnd && *close != ']')
						++close;
					if (close >= patternEnd)
					{
						if (*text != '[')
							return false;
					}
					else
					{
						const char* set = pattern + 1;
						const bool negated = (*set == '!' || *set == '^');
						if (negated)
							++set;
						bool matched = false;
						for (const char* member = set; member < close; ++member)
						{
							if (member + 2 < close && member[1] == '-')
							{
								matched = (matched || (*text >= member[0] && *text <= member[2]));
								member += 2;
							}
							else
								matched = (matched || *member == *text);
						}
						if (matched == negated || *text == '/')
							return false;
						pattern = close;
					}
				}
				else
				{
					const char* literal = pattern;
					if (letter == '\\' && pattern + 1 < patternEnd)
						literal = ++pattern;
					if (*literal != *text)
						return false;
				}
				++pattern;
				++text;
			}
			return (text == textEnd);
		}

		std::string BaseName(const std::string& path)
		{
			const std::size_t slash = path.rfind('/');
			return (slash == std::string::npos ? path : path.substr(slash + 1));
		}

		std::vector<std::string> Components(const std::string& path)
		{
			std::vector<std::string> parts;
			std::size_t start = 0;
			while (start <= path.size())
			{
				const std::size_t end = (std::min)(path.find('/', start), path.size());
				if (end > start)
					parts.push_back(path.substr(start, end - start));
				start = end + 1;
			}
			return parts;
		}

		// A search glob: without "/" it matches the name of the file or of any folder above it; with "/" the path or a folder prefix of it.
		bool MatchesGlob(std::string glob, const std::string& path)
		{
			if (glob.rfind("./", 0) == 0)
				glob.erase(0, 2);
			if (glob.empty() || glob.size() > kMaxGlobLength)
				return false;
			if (glob.back() == '/')
				glob += "**";
			if (glob.find('/') == std::string::npos)
			{
				for (const std::string& part : Components(path))
					if (GlobMatch(glob, part))
						return true;
				return false;
			}
			return (GlobMatch(glob, path) || GlobMatch(glob + "/**", path));
		}

		bool MatchesAny(const std::vector<std::string>& globs, const std::string& path)
		{
			return std::any_of(globs.begin(), globs.end(), [&path](const std::string& glob) { return MatchesGlob(glob, path); });
		}

		bool InBuiltInExcludedFolder(const std::string& path)
		{
			static const std::set<std::string> names = { ".git", "build", "_build", "out", "obj", "CMakeFiles", "node_modules", ".vs" };
			const std::vector<std::string> parts = Components(path);
			for (std::size_t index = 0; index + 1 < parts.size(); ++index)
				if (names.count(parts[index]) != 0 || parts[index].rfind("cmake-build-", 0) == 0)
					return true;
			return false;
		}

		bool IsExcludedFolderName(const std::string& name)
		{
			static const std::set<std::string> names = { ".git", "build", "_build", "out", "obj", "CMakeFiles", "node_modules", ".vs" };
			return (names.count(name) != 0 || name.rfind("cmake-build-", 0) == 0);
		}

		// ---- .gitignore, for folders that are not a git work tree -------------------------------------------------------

		struct IgnoreRule
		{
			std::string pattern;
			bool negated = false;
			bool directoryOnly = false;
			bool anchored = false;
			std::string baseDirectory;   // relative to the root, "" for the root's file
		};

		void ParseIgnoreFile(const std::string& text, const std::string& baseDirectory, std::vector<IgnoreRule>& rules)
		{
			std::size_t start = 0;
			while (start <= text.size())
			{
				const std::size_t end = (std::min)(text.find('\n', start), text.size());
				std::string line = text.substr(start, end - start);
				start = end + 1;
				while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
					line.pop_back();
				if (line.empty() || line[0] == '#')
					continue;
				IgnoreRule rule;
				rule.baseDirectory = baseDirectory;
				if (line[0] == '!')
				{
					rule.negated = true;
					line.erase(0, 1);
				}
				if (!line.empty() && line.back() == '/')
				{
					rule.directoryOnly = true;
					line.pop_back();
				}
				rule.anchored = (line.find('/') != std::string::npos);
				if (!line.empty() && line[0] == '/')
					line.erase(0, 1);
				if (line.empty() || line.size() > kMaxGlobLength)
					continue;
				rule.pattern = line;
				rules.push_back(std::move(rule));
			}
		}

		bool IsIgnoredByRules(const std::vector<IgnoreRule>& rules, const std::string& path, bool isDirectory)
		{
			bool ignored = false;
			for (const IgnoreRule& rule : rules)
			{
				if (rule.directoryOnly && !isDirectory)
					continue;
				std::string sub = path;
				if (!rule.baseDirectory.empty())
				{
					if (path.size() <= rule.baseDirectory.size() + 1 || path.compare(0, rule.baseDirectory.size(), rule.baseDirectory) != 0 ||
						path[rule.baseDirectory.size()] != '/')
						continue;
					sub = path.substr(rule.baseDirectory.size() + 1);
				}
				const bool matches = (rule.anchored ? GlobMatch(rule.pattern, sub) : GlobMatch(rule.pattern, BaseName(sub)));
				if (matches)
					ignored = !rule.negated;
			}
			return ignored;
		}

		bool ReadSmallFile(const std::filesystem::path& path, std::string& text)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in)
				return false;
			text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
			return true;
		}

		void WalkFolder(const std::filesystem::path& root, const std::string& relative, std::vector<IgnoreRule> rules, const std::atomic<bool>* cancel,
			std::vector<std::string>& files)
		{
			if (cancel != nullptr && cancel->load())
				return;
			std::error_code error;
			const std::filesystem::path folder = (relative.empty() ? root : root / FromUtf8(relative));
			std::string ignoreText;
			if (ReadSmallFile(folder / ".gitignore", ignoreText))
				ParseIgnoreFile(ignoreText, relative, rules);
			std::vector<std::filesystem::directory_entry> entries;
			for (std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, error), end; !error && it != end; it.increment(error))
				entries.push_back(*it);
			std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) { return left.path() < right.path(); });
			for (const std::filesystem::directory_entry& entry : entries)
			{
				const std::string name = ToUtf8(entry.path().filename());
				const std::string path = (relative.empty() ? name : relative + "/" + name);
				std::error_code statusError;
				const std::filesystem::file_status status = entry.symlink_status(statusError);
				if (statusError || std::filesystem::is_symlink(status))
					continue;
				if (std::filesystem::is_directory(status))
				{
					if (IsExcludedFolderName(name) || IsIgnoredByRules(rules, path, true))
						continue;
					WalkFolder(root, path, rules, cancel, files);
				}
				else if (std::filesystem::is_regular_file(status) && !IsIgnoredByRules(rules, path, false))
					files.push_back(path);
			}
		}

		// ---- regular expressions ------------------------------------------------------------------------------------------

		// "" when the regex is acceptable. std::regex backtracks, so shapes that can take exponential time are refused.
		std::string CheckRegex(const std::string& pattern)
		{
			if (pattern.size() > kMaxRegexLength)
				return "the regular expression is too long (at most " + std::to_string(kMaxRegexLength) + " characters)";
			struct Group
			{
				bool quantified = false;   // holds a quantifier or an alternative
			};
			std::vector<Group> groups;
			bool previousClosedRisky = false;
			for (std::size_t at = 0; at < pattern.size(); ++at)
			{
				const char letter = pattern[at];
				const bool wasRisky = previousClosedRisky;
				previousClosedRisky = false;
				if (letter == '\\')
				{
					if (at + 1 < pattern.size() && pattern[at + 1] >= '1' && pattern[at + 1] <= '9')
						return "back references are not supported in code search";
					++at;
					continue;
				}
				if (letter == '[')
				{
					++at;
					if (at < pattern.size() && pattern[at] == '^')
						++at;
					if (at < pattern.size() && pattern[at] == ']')
						++at;
					while (at < pattern.size() && pattern[at] != ']')
					{
						if (pattern[at] == '\\')
							++at;
						++at;
					}
					continue;
				}
				if (letter == '(')
					groups.push_back({});
				else if (letter == ')')
				{
					if (groups.empty())
						continue;
					const bool risky = groups.back().quantified;
					groups.pop_back();
					if (risky && !groups.empty())
						groups.back().quantified = true;
					previousClosedRisky = risky;
				}
				else if (letter == '*' || letter == '+' || letter == '{')
				{
					if (wasRisky)
						return "this regular expression can take exponential time (a repeated group that repeats inside); simplify it";
					if (!groups.empty())
						groups.back().quantified = true;
				}
				else if (letter == '|' && !groups.empty())
					groups.back().quantified = true;
			}
			return std::string();
		}

		// The text of a regex with no operators ("foo\.bar" is foo.bar); false when it has any.
		bool LiteralOfRegex(const std::string& pattern, std::string& literal)
		{
			literal.clear();
			for (std::size_t at = 0; at < pattern.size(); ++at)
			{
				const char letter = pattern[at];
				if (letter == '\\')
				{
					if (at + 1 >= pattern.size() || std::isalnum(static_cast<unsigned char>(pattern[at + 1])) != 0)
						return false;
					literal += pattern[++at];
				}
				else if (std::strchr(".^$*+?()[]{}|", letter) != nullptr)
					return false;
				else
					literal += letter;
			}
			return !literal.empty();
		}

		// The longest run of plain characters that every match must contain; empty when the regex has groups, alternatives or counts.
		std::string RequiredRun(const std::string& pattern)
		{
			if (pattern.find_first_of("|({") != std::string::npos)
				return std::string();
			std::string best;
			std::string run;
			const auto close = [&]()
			{
				if (run.size() > best.size())
					best = run;
				run.clear();
			};
			for (std::size_t at = 0; at < pattern.size(); ++at)
			{
				char letter = pattern[at];
				if (letter == '\\')
				{
					if (at + 1 >= pattern.size() || std::isalnum(static_cast<unsigned char>(pattern[at + 1])) != 0)
					{
						close();
						++at;
						continue;
					}
					letter = pattern[++at];
				}
				else if (std::strchr(".^$*+?)[]", letter) != nullptr)
				{
					if (letter == '[')
					{
						close();
						while (at < pattern.size() && pattern[at] != ']')
							++at;
						continue;
					}
					close();
					continue;
				}
				const char next = (at + 1 < pattern.size() ? pattern[at + 1] : '\0');
				if (next == '*' || next == '?')
				{
					close();
					++at;
					continue;
				}
				run += letter;
				if (next == '+')
				{
					close();
					++at;
				}
			}
			close();
			return (best.size() >= 3 ? best : std::string());
		}

		// ---- the matcher -------------------------------------------------------------------------------------------------------

		struct Matcher
		{
			bool caseSensitive = false;
			bool wholeWord = false;
			bool pureLiteral = false;
			std::string literal;   // the text to find, as written
			std::string needle;    // the same, folded when case does not matter
			std::optional<std::regex> expression;
			std::unique_ptr<std::boyer_moore_horspool_searcher<const char*>> searcher;
			std::vector<std::uint32_t> sequences;

			bool HasNeedle() const { return !needle.empty(); }
		};

		std::unique_ptr<Matcher> MakeMatcher(const SearchQuery& query, std::string& error)
		{
			if (query.pattern.empty())
			{
				error = "the pattern is empty";
				return nullptr;
			}
			auto matcher = std::make_unique<Matcher>();
			matcher->caseSensitive = query.caseSensitive;
			matcher->wholeWord = query.wholeWord;
			std::string literal;
			if (!query.regex)
			{
				literal = query.pattern;
				matcher->pureLiteral = true;
			}
			else if (LiteralOfRegex(query.pattern, literal))
				matcher->pureLiteral = true;
			else
			{
				error = CheckRegex(query.pattern);
				if (!error.empty())
					return nullptr;
				try
				{
					auto flags = std::regex::ECMAScript | std::regex::optimize;
					if (!query.caseSensitive)
						flags |= std::regex::icase;
					const std::string source = (query.wholeWord ? "\\b(?:" + query.pattern + ")\\b" : query.pattern);
					matcher->expression.emplace(source, flags);
				}
				catch (const std::regex_error& problem)
				{
					error = std::string("invalid regular expression: ") + problem.what();
					return nullptr;
				}
				literal = RequiredRun(query.pattern);
			}
			matcher->literal = literal;
			matcher->needle = literal;
			if (!query.caseSensitive)
				for (char& letter : matcher->needle)
					letter = static_cast<char>(Fold(static_cast<unsigned char>(letter)));
			if (matcher->HasNeedle())
			{
				matcher->searcher = std::make_unique<std::boyer_moore_horspool_searcher<const char*>>(matcher->needle.data(), matcher->needle.data() + matcher->needle.size());
				matcher->sequences = TrigramIndex::SequencesOf(matcher->needle);
			}
			return matcher;
		}

		// ---- scanning ----------------------------------------------------------------------------------------------------------

		struct RawHit
		{
			int line = 0;
			int column = 0;
			std::string text;
			std::vector<std::string> before;
			std::vector<std::string> after;
			int rank = 0;
		};

		struct FileHits
		{
			std::string path;
			std::vector<RawHit> hits;
			std::size_t extra = 0;   // matching lines past the per-file cap: counted, not kept
		};

		RawHit MakeHit(std::string_view text, std::size_t lineStart, std::size_t lineEnd, int lineNumber, std::size_t matchAt, int rank, std::size_t contextLines)
		{
			RawHit hit;
			hit.line = lineNumber;
			hit.column = static_cast<int>(matchAt - lineStart) + 1;
			hit.rank = rank;
			hit.text = CutLine(text.substr(lineStart, lineEnd - lineStart), matchAt - lineStart);
			std::size_t cursor = lineStart;
			while (hit.before.size() < contextLines && cursor > 0)
			{
				const std::size_t end = cursor - 1;
				std::size_t start = (end == 0 ? std::string_view::npos : text.rfind('\n', end - 1));
				start = (start == std::string_view::npos ? 0 : start + 1);
				hit.before.insert(hit.before.begin(), CutLine(text.substr(start, end - start), 0));
				cursor = start;
			}
			cursor = lineEnd;
			while (hit.after.size() < contextLines && cursor < text.size())
			{
				const std::size_t start = cursor + 1;
				if (start >= text.size())
					break;
				const std::size_t end = (std::min)(text.find('\n', start), text.size());
				hit.after.push_back(CutLine(text.substr(start, end - start), 0));
				cursor = end;
			}
			return hit;
		}

		std::size_t HitBytes(const std::string& path, const RawHit& hit)
		{
			std::size_t bytes = path.size() + hit.text.size() + 16;
			for (const std::string& line : hit.before)
				bytes += (line.size() + 1);
			for (const std::string& line : hit.after)
				bytes += (line.size() + 1);
			return bytes;
		}
	}

	std::string RegexRefusal(const std::string& pattern)
	{
		return CheckRegex(pattern);
	}

	bool GlobMatch(const std::string& pattern, const std::string& path)
	{
		if (pattern.size() > kMaxGlobLength)
			return false;
		return GlobAt(pattern.data(), pattern.data() + pattern.size(), path.data(), path.data() + path.size());
	}

	// ---- the service ----------------------------------------------------------------------------------------------------------

	struct SearchShared
	{
		std::filesystem::path root;
		TaskHub* hub = nullptr;
		TrigramIndex trigrams;
		std::mutex mutex;   // guards resolver and the file list cache; never held across IO
		std::function<std::string(const std::string&, int)> resolver;
		std::shared_ptr<const std::vector<std::string>> cachedFiles;
		std::chrono::steady_clock::time_point cachedAt;
	};

	namespace
	{
		using SharedPointer = std::shared_ptr<SearchShared>;

		// Every file of the root, sorted: git's own list (tracked and untracked, ignore rules applied) when the root is a work
		// tree, else a walk with a small .gitignore matcher. Cached for two seconds.
		std::shared_ptr<const std::vector<std::string>> ListFiles(SearchShared& shared, const std::atomic<bool>* cancel)
		{
			{
				std::lock_guard<std::mutex> guard(shared.mutex);
				if (shared.cachedFiles && std::chrono::steady_clock::now() - shared.cachedAt < kFileListLifetime)
					return shared.cachedFiles;
			}
			AssertNotUiThread("file");
			auto files = std::make_shared<std::vector<std::string>>();
			const ProcessResult listed = RunProcess("git", { "ls-files", "-z", "--cached", "--others", "--exclude-standard" }, shared.root, std::string(),
				std::chrono::seconds(20), { { "LC_ALL", "C" } }, cancel);
			if (listed.Succeeded())
			{
				std::size_t start = 0;
				while (start < listed.output.size())
				{
					const std::size_t end = (std::min)(listed.output.find('\0', start), listed.output.size());
					if (end > start)
						files->push_back(listed.output.substr(start, end - start));
					start = end + 1;
				}
			}
			else
				WalkFolder(shared.root, std::string(), {}, cancel, *files);
			std::sort(files->begin(), files->end());
			files->erase(std::unique(files->begin(), files->end()), files->end());
			if (cancel != nullptr && cancel->load(std::memory_order_acquire))
				return files;   // a listing cut short by a cancel is partial: never kept for the next search
			std::lock_guard<std::mutex> guard(shared.mutex);
			shared.cachedFiles = files;
			shared.cachedAt = std::chrono::steady_clock::now();
			return files;
		}

		struct State
		{
			SharedPointer shared;
			SearchQuery query;
			const std::atomic<bool>* cancel = nullptr;
			std::unique_ptr<Matcher> matcher;
			std::chrono::steady_clock::time_point started;
			std::chrono::steady_clock::time_point deadline;
			std::promise<SearchResult> promise;
			std::vector<std::string> files;                  // selected, sorted
			std::vector<std::vector<FileHits>> chunkResults;
			std::vector<std::pair<std::size_t, std::size_t>> chunkRanges;
			std::atomic<std::size_t> remaining{ 0 };
			std::atomic<std::size_t> searched{ 0 };
			std::atomic<std::size_t> skipped{ 0 };
			std::atomic<std::size_t> trigramSkipped{ 0 };
			std::atomic<std::size_t> rawHits{ 0 };
			std::atomic<bool> timedOut{ false };
			std::atomic<bool> wasCancelled{ false };
			std::atomic<bool> rawCapReached{ false };
			std::atomic<bool> finished{ false };
			std::string error;
			std::size_t rawCap = 0;

			~State() { Finish(); }

			bool ShouldStop()
			{
				if (cancel != nullptr && cancel->load(std::memory_order_acquire))
				{
					wasCancelled = true;
					return true;
				}
				if (std::chrono::steady_clock::now() >= deadline)
				{
					timedOut = true;
					return true;
				}
				return (wasCancelled.load() || timedOut.load() || rawCapReached.load());
			}

			void ScanBuffer(const std::string& path, std::string_view text, std::string_view searchable, FileHits& out)
			{
				const Matcher& m = *matcher;
				const std::size_t perFileCap = query.maxHits;
				std::size_t counted = 0;
				int lineNumber = 1;
				unsigned tick = 0;
				const auto add = [&](RawHit hit)
				{
					out.hits.push_back(std::move(hit));
					if (rawHits.fetch_add(1) + 1 >= rawCap)
						rawCapReached = true;
				};
				const auto lineBoundsOf = [&](std::size_t at, std::size_t& start, std::size_t& end)
				{
					const std::size_t before = (at == 0 ? std::string_view::npos : text.rfind('\n', at - 1));
					start = (before == std::string_view::npos ? 0 : before + 1);
					end = (std::min)(text.find('\n', at), text.size());
				};
				const auto lineNumberAt = [&](std::size_t lineStart)
				{
					lineNumber += static_cast<int>(std::count(text.begin() + static_cast<std::ptrdiff_t>(counted), text.begin() + static_cast<std::ptrdiff_t>(lineStart), '\n'));
					counted = lineStart;
					return lineNumber;
				};
				if (m.HasNeedle())
				{
					const char* base = searchable.data();
					const char* limit = base + searchable.size();
					std::size_t position = 0;
					while (position + m.needle.size() <= searchable.size())
					{
						if ((++tick & 255u) == 0 && ShouldStop())
							return;
						const char* found = std::search(base + position, limit, *m.searcher);
						if (found == limit)
							break;
						const std::size_t at = static_cast<std::size_t>(found - base);
						const std::size_t matchEnd = at + m.needle.size();
						if (m.pureLiteral)
						{
							const bool word = IsWordBounded(text, at, matchEnd);
							if (m.wholeWord && !word)
							{
								position = at + 1;
								continue;
							}
							std::size_t lineStart = 0;
							std::size_t lineEnd = 0;
							lineBoundsOf(at, lineStart, lineEnd);
							if (out.hits.size() >= perFileCap)
							{
								++out.extra;
								position = (lineEnd < text.size() ? lineEnd + 1 : text.size());
								continue;
							}
							const bool exact = (m.caseSensitive || std::memcmp(text.data() + at, m.literal.data(), m.literal.size()) == 0);
							add(MakeHit(text, lineStart, lineEnd, lineNumberAt(lineStart), at, (exact ? 2 : 0) + (word ? 1 : 0), query.contextLines));
							position = (lineEnd < text.size() ? lineEnd + 1 : text.size());
							continue;
						}
						std::size_t lineStart = 0;
						std::size_t lineEnd = 0;
						lineBoundsOf(at, lineStart, lineEnd);
						const std::size_t testEnd = (std::min)(lineEnd, lineStart + kRegexLineBytes);
						std::cmatch match;
						if (ShouldStop())
							return;
						if (std::regex_search(text.data() + lineStart, text.data() + testEnd, match, *m.expression))
						{
							const std::size_t matchAt = lineStart + static_cast<std::size_t>(match.position(0));
							const bool word = IsWordBounded(text, matchAt, matchAt + static_cast<std::size_t>(match.length(0)));
							if (out.hits.size() >= perFileCap)
							{
								++out.extra;
								position = (lineEnd < text.size() ? lineEnd + 1 : text.size());
								continue;
							}
							add(MakeHit(text, lineStart, lineEnd, lineNumberAt(lineStart), matchAt, (m.caseSensitive ? 2 : 0) + (word ? 1 : 0), query.contextLines));
						}
						position = (lineEnd < text.size() ? lineEnd + 1 : text.size());
					}
					return;
				}
				std::size_t lineStart = 0;
				while (lineStart < text.size())
				{
					if (ShouldStop())
						return;
					const std::size_t lineEnd = (std::min)(text.find('\n', lineStart), text.size());
					const std::size_t testEnd = (std::min)(lineEnd, lineStart + kRegexLineBytes);
					std::cmatch match;
					if (std::regex_search(text.data() + lineStart, text.data() + testEnd, match, *m.expression))
					{
						const std::size_t matchAt = lineStart + static_cast<std::size_t>(match.position(0));
						const bool word = IsWordBounded(text, matchAt, matchAt + static_cast<std::size_t>(match.length(0)));
						if (out.hits.size() >= perFileCap)
						{
							++out.extra;
							lineStart = lineEnd + 1;
							continue;
						}
						add(MakeHit(text, lineStart, lineEnd, lineNumberAt(lineStart), matchAt, (m.caseSensitive ? 2 : 0) + (word ? 1 : 0), query.contextLines));
					}
					lineStart = lineEnd + 1;
				}
				(void)path;
			}

			void ScanFile(const std::string& path, std::vector<FileHits>& into)
			{
				const std::filesystem::path absolute = shared->root / FromUtf8(path);
				std::error_code error;
				const std::filesystem::file_status status = std::filesystem::symlink_status(absolute, error);
				if (error || status.type() == std::filesystem::file_type::not_found)
					return;
				if (status.type() != std::filesystem::file_type::regular)
				{
					++skipped;
					return;
				}
				const std::uintmax_t size = std::filesystem::file_size(absolute, error);
				if (error || size > kMaxFileBytes)
				{
					++skipped;
					return;
				}
				if (size == 0)
				{
					++searched;
					return;
				}
				const auto modified = std::filesystem::last_write_time(absolute, error);
				TrigramIndex::Stamp stamp;
				stamp.modified = static_cast<std::int64_t>(modified.time_since_epoch().count());
				stamp.size = size;
				const bool useTrigram = (query.useTrigram && !error);
				if (useTrigram && matcher->sequences.size() > 0 &&
					shared->trigrams.Check(path, stamp, matcher->sequences) == TrigramIndex::Verdict::No)
				{
					++searched;
					++trigramSkipped;
					return;
				}
				thread_local std::string buffer;
				thread_local std::string folded;
				{
					std::ifstream in(absolute, std::ios::binary);
					if (!in)
					{
						++skipped;
						return;
					}
					buffer.resize(static_cast<std::size_t>(size));
					in.read(buffer.data(), static_cast<std::streamsize>(size));
					buffer.resize(static_cast<std::size_t>(in.gcount()));
				}
				if (std::memchr(buffer.data(), 0, (std::min)(buffer.size(), kBinaryProbeBytes)) != nullptr)
				{
					++skipped;
					return;
				}
				++searched;
				if (useTrigram && (std::filesystem::file_time_type::clock::now() - modified) > kFreshFile)
					shared->trigrams.Record(path, stamp, buffer);
				std::string_view searchable = buffer;
				if (!matcher->caseSensitive && matcher->HasNeedle())
				{
					folded.resize(buffer.size());
					for (std::size_t at = 0; at < buffer.size(); ++at)
						folded[at] = static_cast<char>(Fold(static_cast<unsigned char>(buffer[at])));
					searchable = folded;
				}
				FileHits hits;
				hits.path = path;
				ScanBuffer(path, buffer, searchable, hits);
				if (!hits.hits.empty() || hits.extra > 0)
					into.push_back(std::move(hits));
			}

			void RunChunk(std::size_t index)
			{
				AssertNotUiThread("file");
				std::vector<FileHits>& mine = chunkResults[index];
				for (std::size_t at = chunkRanges[index].first; at < chunkRanges[index].second; ++at)
				{
					if (ShouldStop())
						break;
					ScanFile(files[at], mine);
				}
				if (remaining.fetch_sub(1) == 1)
					Finish();
			}

			void Finish();
		};

		bool SameSymbol(const std::string& symbol, const std::string& focus)
		{
			if (symbol.empty() || focus.empty())
				return false;
			const auto endsWith = [](const std::string& whole, const std::string& tail)
			{
				return (whole.size() > tail.size() + 2 && whole.compare(whole.size() - tail.size(), tail.size(), tail) == 0 &&
					whole.compare(whole.size() - tail.size() - 2, 2, "::") == 0);
			};
			return (symbol == focus || endsWith(symbol, focus) || endsWith(focus, symbol));
		}

		void State::Finish()
		{
			if (finished.exchange(true))
				return;
			SearchResult result;
			result.error = error;
			result.filesSearched = searched.load();
			result.filesSkipped = skipped.load();
			result.trigramSkipped = trigramSkipped.load();
			result.timedOut = timedOut.load();
			result.cancelled = wasCancelled.load();

			std::function<std::string(const std::string&, int)> resolver = query.resolveSymbol;
			if (!resolver)
			{
				std::lock_guard<std::mutex> guard(shared->mutex);
				resolver = shared->resolver;
			}
			struct Ranked
			{
				FileHits* file = nullptr;
				std::vector<std::string> symbols;
				bool anyFocus = false;
				int bestRank = 0;
			};
			std::vector<Ranked> ranked;
			std::set<std::string> omittedPaths;
			for (std::vector<FileHits>& chunk : chunkResults)
				for (FileHits& file : chunk)
				{
					Ranked entry;
					entry.file = &file;
					for (const RawHit& hit : file.hits)
						entry.bestRank = (std::max)(entry.bestRank, hit.rank);
					result.totalHits += (file.hits.size() + file.extra);
					result.omittedHits += file.extra;
					if (file.extra > 0)
						omittedPaths.insert(file.path);
					ranked.push_back(std::move(entry));
				}
			const bool needAllSymbols = (resolver && !query.focusSymbols.empty());
			std::vector<std::vector<char>> inFocus(ranked.size());
			if (needAllSymbols)
				for (std::size_t index = 0; index < ranked.size(); ++index)
				{
					Ranked& entry = ranked[index];
					for (const RawHit& hit : entry.file->hits)
					{
						std::string symbol = resolver(entry.file->path, hit.line);
						bool focused = false;
						for (const std::string& focus : query.focusSymbols)
							focused = (focused || SameSymbol(symbol, focus));
						inFocus[index].push_back(focused ? 1 : 0);
						entry.anyFocus = (entry.anyFocus || focused);
						entry.symbols.push_back(std::move(symbol));
					}
				}
			std::vector<std::size_t> order(ranked.size());
			for (std::size_t index = 0; index < order.size(); ++index)
				order[index] = index;
			std::stable_sort(order.begin(), order.end(), [&ranked](std::size_t left, std::size_t right)
				{
					if (ranked[left].anyFocus != ranked[right].anyFocus)
						return ranked[left].anyFocus;
					return (ranked[left].bestRank > ranked[right].bestRank);
				});
			std::size_t bytes = 0;
			for (const std::size_t index : order)
			{
				Ranked& entry = ranked[index];
				for (std::size_t at = 0; at < entry.file->hits.size(); ++at)
				{
					RawHit& raw = entry.file->hits[at];
					const std::size_t cost = HitBytes(entry.file->path, raw);
					if (result.hits.size() >= query.maxHits || (!result.hits.empty() && bytes + cost > query.maxBytes))
					{
						++result.omittedHits;
						omittedPaths.insert(entry.file->path);
						continue;
					}
					bytes += cost;
					SearchHit hit;
					hit.path = entry.file->path;
					hit.line = raw.line;
					hit.column = raw.column;
					hit.text = std::move(raw.text);
					hit.before = std::move(raw.before);
					hit.after = std::move(raw.after);
					hit.rank = raw.rank;
					if (needAllSymbols)
					{
						hit.enclosingSymbol = entry.symbols[at];
						hit.inFocus = (inFocus[index][at] != 0);
					}
					else if (resolver)
						hit.enclosingSymbol = resolver(hit.path, hit.line);
					result.hits.push_back(std::move(hit));
				}
			}
			result.omittedFiles = omittedPaths.size();
			result.truncated = (result.omittedHits > 0 || rawCapReached.load());
			result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
			promise.set_value(std::move(result));
		}

		void StartSearch(const std::shared_ptr<State>& state)
		{
			AssertNotUiThread("file");
			if (state->ShouldStop())
			{
				state->Finish();
				return;
			}
			const std::shared_ptr<const std::vector<std::string>> listed = ListFiles(*state->shared, state->cancel);
			if (state->ShouldStop())   // cancelled while the files were listed: the list may be partial
			{
				state->Finish();
				return;
			}
			for (const std::string& path : *listed)
			{
				if (InBuiltInExcludedFolder(path))
					continue;
				if (!state->query.includeGlobs.empty() && !MatchesAny(state->query.includeGlobs, path))
					continue;
				if (MatchesAny(state->query.excludeGlobs, path))
					continue;
				state->files.push_back(path);
			}
			const std::size_t count = state->files.size();
			if (count == 0)
			{
				state->Finish();
				return;
			}
			const std::size_t chunks = (state->query.parallel ? (std::min)((std::max)(count / kMinFilesPerChunk, static_cast<std::size_t>(1)), kMaxChunks) : 1);
			state->chunkResults.resize(chunks);
			for (std::size_t index = 0; index < chunks; ++index)
				state->chunkRanges.emplace_back(count * index / chunks, count * (index + 1) / chunks);
			state->remaining = chunks;
			SubmitOptions options;
			options.lane = TaskLane::Interactive;
			for (std::size_t index = 1; index < chunks; ++index)
				state->shared->hub->Submit("Code search", TaskKind::Checks, [state, index](TaskContext&) { state->RunChunk(index); }, options);
			state->RunChunk(0);
		}
	}

	CodeSearch::CodeSearch(std::filesystem::path root, TaskHub* hub) : shared(std::make_shared<SearchShared>())
	{
		shared->root = std::move(root);
		shared->hub = (hub != nullptr ? hub : &TaskHub::Instance());
	}

	std::future<SearchResult> CodeSearch::Search(SearchQuery query, const std::atomic<bool>* cancel)
	{
		auto state = std::make_shared<State>();
		state->shared = shared;
		state->query = std::move(query);
		state->cancel = cancel;
		state->started = std::chrono::steady_clock::now();
		state->deadline = state->started + state->query.timeout;
		state->rawCap = (std::max)(state->query.maxHits * 10, static_cast<std::size_t>(2000));
		std::future<SearchResult> future = state->promise.get_future();
		state->matcher = MakeMatcher(state->query, state->error);
		if (!state->matcher)
		{
			state->Finish();
			return future;
		}
		SubmitOptions options;
		options.lane = TaskLane::Interactive;
		shared->hub->Submit("Code search", TaskKind::Checks, [state](TaskContext&) { StartSearch(state); }, options);
		return future;
	}

	SearchResult CodeSearch::SearchAndWait(SearchQuery query, const std::atomic<bool>* cancel)
	{
		AssertNotUiThread("file");
		std::future<SearchResult> pending = Search(std::move(query), cancel);
		TaskHub::ParkScope parked(*shared->hub);
		return pending.get();
	}

	void CodeSearch::SetEnclosingResolver(std::function<std::string(const std::string&, int)> resolver)
	{
		std::lock_guard<std::mutex> guard(shared->mutex);
		shared->resolver = std::move(resolver);
	}

	void CodeSearch::InvalidateFileList()
	{
		std::lock_guard<std::mutex> guard(shared->mutex);
		shared->cachedFiles.reset();
	}

	TrigramIndex& CodeSearch::Trigrams()
	{
		return shared->trigrams;
	}

	const std::filesystem::path& CodeSearch::Root() const
	{
		return shared->root;
	}

	CodeSearch& CodeSearchFor(const std::filesystem::path& root)
	{
		static std::mutex mutex;
		static std::map<std::string, std::unique_ptr<CodeSearch>> byRoot;
		std::error_code error;
		std::filesystem::path normal = std::filesystem::weakly_canonical(root, error);
		if (error)
			normal = root.lexically_normal();
		std::string key = ToUtf8(normal);
#ifdef _WIN32
		std::transform(key.begin(), key.end(), key.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
#endif
		std::lock_guard<std::mutex> guard(mutex);
		std::unique_ptr<CodeSearch>& slot = byRoot[key];
		if (!slot)
			slot = std::make_unique<CodeSearch>(normal);
		return *slot;
	}

	std::string RenderSearchResult(const SearchResult& result, std::size_t maxBytes, bool withContext)
	{
		std::string text;
		std::size_t shown = 0;
		std::string lastPath;
		std::set<std::string> leftOutPaths;
		std::size_t leftOutHits = 0;
		for (const SearchHit& hit : result.hits)
		{
			std::string block;
			if (!lastPath.empty() && hit.path != lastPath)
				block += "\n";
			if (withContext)
			{
				int number = hit.line - static_cast<int>(hit.before.size());
				for (const std::string& line : hit.before)
					block += hit.path + "-" + std::to_string(number++) + "- " + line + "\n";
			}
			block += hit.path + ":" + std::to_string(hit.line) + ": " + hit.text + "\n";
			if (!hit.enclosingSymbol.empty())
				block += "  in " + hit.enclosingSymbol + "\n";
			if (withContext)
			{
				int number = hit.line + 1;
				for (const std::string& line : hit.after)
					block += hit.path + "-" + std::to_string(number++) + "- " + line + "\n";
			}
			if (shown > 0 && text.size() + block.size() > maxBytes)
			{
				++leftOutHits;
				leftOutPaths.insert(hit.path);
				continue;
			}
			if (leftOutHits > 0)
			{
				++leftOutHits;
				leftOutPaths.insert(hit.path);
				continue;
			}
			text += block;
			lastPath = hit.path;
			++shown;
		}
		const std::size_t moreHits = leftOutHits + result.omittedHits;
		const std::size_t moreFiles = (std::max)(leftOutPaths.size(), result.omittedFiles);
		if (moreHits > 0)
			text += "\xE2\x80\xA6 " + std::to_string(moreHits) + " more hits in " + std::to_string(moreFiles) + " files\n";
		if (result.timedOut)
			text += "(the search timed out; these hits are partial)\n";
		if (result.cancelled)
			text += "(the search was cancelled; these hits are partial)\n";
		return text;
	}
}
