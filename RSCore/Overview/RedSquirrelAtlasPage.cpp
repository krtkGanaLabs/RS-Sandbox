#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelDescriber.h"
#include "RedSquirrelAtlasRules.h"
#include "RedSquirrelReadingOrder.h"
#include <tuple>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelUtf8.h"
#include <chrono>
#include <sstream>

namespace redsquirrel
{
	namespace
	{
		constexpr int kShownRows = 8;

		std::string LastPart(const std::string& name)
		{
			const std::size_t split = name.rfind("::");
			return split == std::string::npos ? name : name.substr(split + 2);
		}

		std::string OwnerOf(const std::string& name)
		{
			const std::size_t split = name.rfind("::");
			return split == std::string::npos ? std::string() : name.substr(0, split);
		}

		std::string FileName(const std::string& relPath)
		{
			const std::size_t slash = relPath.rfind('/');
			return slash == std::string::npos ? relPath : relPath.substr(slash + 1);
		}

		std::string Stem(const std::string& relPath)
		{
			const std::size_t dot = relPath.rfind('.');
			return dot == std::string::npos ? relPath : relPath.substr(0, dot);
		}

		// What a file is for, from where it lives: tests and programs are told apart from the code they use.
		std::string RoleOf(const std::string& relPath)
		{
			if (relPath.rfind("tests/", 0) == 0 || relPath.rfind("test/", 0) == 0 || relPath.find("/tests/") != std::string::npos
				|| FileName(relPath).rfind("test_", 0) == 0)
				return "test";
			if (relPath.rfind("apps/", 0) == 0 || relPath.rfind("examples/", 0) == 0 || relPath.rfind("tools/", 0) == 0)
				return "program";
			return std::string();
		}

		std::string Plural(int count, const char* one, const char* many)
		{
			return std::to_string(count) + " " + (count == 1 ? one : many);
		}

		// What a part is for, from its name: tests, program, tooling or library.
		std::string ModuleRoleName(const std::string& module)
		{
			const std::string role = RoleOf(module + "/");
			if (role == "test")
				return std::string("tests");
			if (role == "program")
				return std::string("program");
			for (const char* tool : { "scripts", "cmake", "ci", "tools/", "build", "docs" })
				if (module.rfind(tool, 0) == 0)
					return std::string("tooling");
			return std::string("library");
		}

		// "`A`, `B` and `C`": names for a sentence.
		std::string NameList(const std::vector<std::string>& names, std::size_t most = 3)
		{
			std::string text;
			const std::size_t shown = (std::min)(names.size(), most);
			for (std::size_t index = 0; index < shown; ++index)
			{
				if (index > 0)
					text += index + 1 == shown && names.size() <= most ? " and " : ", ";
				text += "`" + names[index] + "`";
			}
			if (names.size() > most)
				text += " and " + std::to_string(names.size() - most) + " more";
			return text;
		}

		std::vector<std::string> ReadLines(const std::filesystem::path& root, const std::string& relPath)
		{
			std::vector<std::string> lines;
			std::ifstream file(root / std::filesystem::path(relPath), std::ios::binary);
			std::string line;
			while (std::getline(file, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(std::move(line));
			}
			return lines;
		}

		struct Definition
		{
			std::string name;
			std::string kind;
			std::string relPath;
			int startLine = 0;
			int endLine = 0;
			std::string signature;
		};

		std::optional<Definition> FindDefinition(Connection& connection, const std::string& repositoryId, const std::string& name)
		{
			Statement row = connection.Prepare("SELECT s.qualified_name, s.kind, f.rel_path, s.start_line, s.end_line, COALESCE(s.signature, '') "
				"FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND s.qualified_name = ?2 "
				"ORDER BY s.is_definition DESC, s.end_line - s.start_line DESC LIMIT 1");
			row.Bind(1, repositoryId).Bind(2, name);
			if (!row.Step())
				return std::nullopt;
			return Definition{ row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)), static_cast<int>(row.Int(4)), row.Text(5) };
		}

		bool IsClassKind(const std::string& kind)
		{
			return kind == "class" || kind == "struct" || kind == "template";
		}

		// Module -> module it includes -> number of includes, from the stored include links.
		std::map<std::string, std::map<std::string, int>> ModuleDependencies(Connection& connection, const std::string& repositoryId)
		{
			std::map<std::string, std::map<std::string, int>> uses;
			Statement row = connection.Prepare("SELECT fs.rel_path, fd.rel_path FROM graph_edges e JOIN files fs ON fs.id = e.src_id "
				"JOIN files fd ON fd.id = e.dst_id WHERE e.repo_id = ? AND e.type = 'INCLUDES'");
			row.Bind(1, repositoryId);
			while (row.Step())
			{
				const std::string from = AtlasModuleOf(row.Text(0));
				const std::string to = AtlasModuleOf(row.Text(1));
				if (from != to)
					++uses[from][to];
			}
			return uses;
		}

		struct ModuleFacts
		{
			int files = 0;
			int classes = 0;
			int functions = 0;
		};

		std::map<std::string, ModuleFacts> ModulesOf(Connection& connection, const std::string& repositoryId)
		{
			std::map<std::string, ModuleFacts> modules;
			Statement row = connection.Prepare("SELECT f.rel_path, SUM(s.kind IN ('class', 'struct', 'template')), SUM(s.kind IN ('function', 'method')) "
				"FROM files f JOIN symbols s ON s.file_id = f.id AND s.is_definition = 1 WHERE f.repo_id = ? GROUP BY f.id");
			row.Bind(1, repositoryId);
			while (row.Step())
			{
				ModuleFacts& facts = modules[AtlasModuleOf(row.Text(0))];
				++facts.files;
				facts.classes += static_cast<int>(row.Int(1));
				facts.functions += static_cast<int>(row.Int(2));
			}
			return modules;
		}

		// The classes of each module that the rest of the code calls most: what a module is known for.
		std::map<std::string, std::vector<std::string>> KeyClasses(Connection& connection, const std::string& repositoryId, double minConfidence)
		{
			std::map<std::string, std::map<std::string, int>> callsByClass;   // module -> class -> calls into it
			Statement row = connection.Prepare("SELECT callee.qualified_name, f.rel_path, COUNT(*) FROM graph_edges e "
				"JOIN symbols callee ON callee.id = e.dst_id JOIN files f ON f.id = callee.file_id "
				"WHERE e.repo_id = ? AND e.type = 'CALLS' AND e.confidence >= ? AND callee.kind = 'method' GROUP BY callee.id");
			row.Bind(1, repositoryId).Bind(2, minConfidence);
			while (row.Step())
				callsByClass[AtlasModuleOf(row.Text(1))][OwnerOf(row.Text(0))] += static_cast<int>(row.Int(2));
			std::map<std::string, std::vector<std::string>> key;
			for (auto& [module, classes] : callsByClass)
			{
				std::vector<std::pair<int, std::string>> ranked;
				for (const auto& [name, calls] : classes)
					ranked.emplace_back(-calls, LastPart(name));
				std::sort(ranked.begin(), ranked.end());
				for (std::size_t index = 0; index < ranked.size() && index < 3; ++index)
					key[module].push_back(ranked[index].second);
			}
			return key;
		}

		// README's first paragraph of prose, and its title.
		std::pair<std::string, std::string> ReadMe(const std::filesystem::path& root)
		{
			for (const char* name : { "README.md", "Readme.md", "readme.md", "README.txt", "README" })
			{
				const std::vector<std::string> lines = ReadLines(root, name);
				if (lines.empty())
					continue;
				std::string title;
				std::string paragraph;
				bool inFence = false;
				for (const std::string& line : lines)
				{
					if (line.rfind("```", 0) == 0)
					{
						inFence = !inFence;
						continue;
					}
					if (inFence)
						continue;
					if (line.rfind("#", 0) == 0)
					{
						if (title.empty() && paragraph.empty())
							title = line.substr(line.find_first_not_of("# "));
						if (!paragraph.empty())
							break;
						continue;
					}
					// HTML around a sentence (<b>LLM inference</b>) keeps the sentence; badges, pictures and rows of
					// links ([ggml](...) / [ops](...)) are not a description.
					std::string text = line;
					if (text.rfind("<", 0) == 0)
					{
						std::string stripped;
						bool inTag = false;
						for (const char character : text)
						{
							if (character == '<')
								inTag = true;
							else if (character == '>')
								inTag = false;
							else if (!inTag)
								stripped += character;
						}
						text = stripped;
					}
					const std::size_t first = text.find_first_not_of(" \t");
					const bool blank = first == std::string::npos;
					if (blank || text.rfind("![", first) == first || text.rfind("[", first) == first)
					{
						if (!paragraph.empty())
							break;
						continue;
					}
					paragraph += (paragraph.empty() ? "" : " ") + text.substr(first);
				}
				if (paragraph.size() > 600)
					paragraph = paragraph.substr(0, paragraph.rfind(' ', 597)) + "...";
				return { title, paragraph };
			}
			return {};
		}

		AtlasRow ModuleRow(const std::string& module, const std::string& detail = std::string())
		{
			return { "module", module, module, detail, std::string(), std::string(), 0 };
		}

		AtlasRow FileRow(const std::string& relPath, const std::string& detail = std::string())
		{
			return { "file", relPath, relPath, detail, std::string(), relPath, 0 };
		}

		AtlasRow SymbolRow(const std::string& name, const std::string& label, const std::string& detail, const std::string& relPath = {}, int line = 0)
		{
			return { "symbol", name, label, detail, std::string(), relPath, line };
		}

		void Trim(AtlasSection& section, int shown = kShownRows)
		{
			if (static_cast<int>(section.rows.size()) > shown)
				section.shown = shown;   // every row kept; the screen shows the first ones
		}

		// The newest commits (of a folder, when given): how many lately, per week, the files changed most and the last few.
		// One git log pass: each commit's hash, time, subject and files. Paths come back unquoted (core.quotepath off),
		// so a folder with non-ASCII letters keeps its module.
		struct LoggedCommit
		{
			AtlasCommit commit;
			long long seconds = 0;
			std::vector<std::string> files;
		};
		std::vector<LoggedCommit> GitLog(const std::filesystem::path& root, const std::string& folder, std::vector<std::string> limits)
		{
			std::vector<std::string> arguments = { "-c", "core.quotepath=false", "log" };
			arguments.insert(arguments.end(), limits.begin(), limits.end());
			arguments.push_back("--name-only");
			arguments.push_back("--format=%x1e%h%x1f%ct%x1f%s");
			if (!folder.empty() && folder != ".")
			{
				arguments.push_back("--");
				arguments.push_back(folder);
			}
			std::vector<LoggedCommit> logged;
			const ProcessResult log = RunProcess("git", arguments, root, {}, std::chrono::seconds(10));
			if (!log.Succeeded())
				return logged;
			const auto now = std::chrono::system_clock::now();
			std::istringstream records(log.output);
			for (std::string record; std::getline(records, record, '\x1e');)
			{
				std::istringstream lines(record);
				std::string head;
				if (!std::getline(lines, head) || head.empty())
					continue;
				const std::size_t first = head.find('\x1f');
				const std::size_t second = first == std::string::npos ? std::string::npos : head.find('\x1f', first + 1);
				if (second == std::string::npos)
					continue;
				LoggedCommit entry;
				entry.commit.hash = head.substr(0, first);
				entry.seconds = std::atoll(head.substr(first + 1, second - first - 1).c_str());
				entry.commit.subject = ValidUtf8(head.substr(second + 1));
				if (!entry.commit.subject.empty() && entry.commit.subject.back() == '\r')
					entry.commit.subject.pop_back();
				entry.commit.when = Ago(std::chrono::system_clock::time_point(std::chrono::seconds(entry.seconds)), now);
				for (std::string line; std::getline(lines, line);)
				{
					if (!line.empty() && line.back() == '\r')
						line.pop_back();
					if (!line.empty())
						entry.files.push_back(ValidUtf8(line));
				}
				entry.commit.filesTotal = static_cast<int>(entry.files.size());
				entry.commit.files.assign(entry.files.begin(), entry.files.begin() + (std::min)(entry.files.size(), std::size_t(kAtlasCommitFiles)));
				logged.push_back(std::move(entry));
			}
			return logged;
		}

		// Lines of a file on disk; 0 when it is gone or too big to be worth reading.
		int LinesOf(const std::filesystem::path& file)
		{
			std::error_code failure;
			if (!std::filesystem::is_regular_file(file, failure) || std::filesystem::file_size(file, failure) > 16u * 1024 * 1024)
				return 0;
			std::ifstream input(file, std::ios::binary);
			int lines = 0;
			char last = '\n';
			for (char letter; input.get(letter);)
			{
				if (letter == '\n')
					++lines;
				last = letter;
			}
			return (last == '\n' ? lines : lines + 1);
		}

		// The extension group of a file for the language mix.
		std::string LanguageGroupOf(const std::string& relPath)
		{
			const std::size_t dot = relPath.find_last_of('.');
			const std::size_t slash = relPath.find_last_of('/');
			if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
				return "other";
			std::string extension = relPath.substr(dot + 1);
			for (char& letter : extension)
				letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			if (extension == "cpp" || extension == "cc" || extension == "cxx")
				return "C++";
			if (extension == "h" || extension == "hpp")
				return "headers";
			if (extension == "c")
				return "C";
			if (extension == "cs")
				return "C#";
			if (extension == "py")
				return "Python";
			return "other";
		}

		// The last eight weeks (counts, the weekly line, the files and modules changed most) and the newest commits.
		AtlasHistory ReadHistory(const std::filesystem::path& root, const std::string& folder, std::map<std::string, int>* moduleChanges = nullptr)
		{
			AtlasHistory history;
			const long long nowSeconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
			constexpr long long kWeek = 7LL * 24 * 3600;
			history.weekly.assign(8, 0);
			const std::vector<LoggedCommit> weeks = GitLog(root, folder, { "--since=8.weeks", "-n", std::to_string(kAtlasHistoryCommits) });
			history.capped = static_cast<int>(weeks.size()) >= kAtlasHistoryCommits;
			std::map<std::string, int> changes;
			for (const LoggedCommit& entry : weeks)
			{
				std::set<std::string> touchedModules;
				for (const std::string& file : entry.files)
				{
					++changes[file];
					touchedModules.insert(AtlasModuleOf(file));
				}
				if (moduleChanges != nullptr)
					for (const std::string& module : touchedModules)
						++(*moduleChanges)[module];
				++history.commits;
				const long long age = nowSeconds - entry.seconds;
				if (age <= 30LL * 24 * 3600)
					++history.lastThirtyDays;
				if (age >= 0 && age < 8 * kWeek)
					++history.weekly[static_cast<std::size_t>(7 - age / kWeek)];
			}
			// The newest commits, however old: a quiet repository still shows what changed last.
			for (LoggedCommit& entry : GitLog(root, folder, { "-n", "6" }))
				history.recent.push_back(std::move(entry.commit));
			// Churn x size: a big file changed often ranks above a tiny one. The 40 most changed are weighed by their lines.
			std::vector<std::pair<int, std::string>> often;
			for (const auto& [path, count] : changes)
				often.emplace_back(-count, path);
			std::sort(often.begin(), often.end());
			if (often.size() > 40)
				often.resize(40);
			struct Weighed { double score; std::string path; int commits; int lines; };
			std::vector<Weighed> weighed;
			for (const auto& [negativeCount, path] : often)
			{
				const int lines = LinesOf(root / std::filesystem::path(path));
				weighed.push_back({ -negativeCount * std::log2(2.0 + lines), path, -negativeCount, lines });
			}
			std::stable_sort(weighed.begin(), weighed.end(), [](const Weighed& left, const Weighed& right) { return (left.score > right.score); });
			for (std::size_t index = 0; index < weighed.size() && index < 12; ++index)
			{
				history.hotFiles.emplace_back(weighed[index].path, weighed[index].commits);
				history.hotLines.push_back(weighed[index].lines);
			}
			return history;
		}

		class Builder
		{
		public:
			Builder(Database& database, const std::string& repositoryId, const std::filesystem::path& root, double minConfidence, bool withHistory)
				: database(database), connection(database.ForThisThread()), repositoryId(repositoryId), root(root),
				  minConfidence(minConfidence), withHistory(withHistory), graph(database, minConfidence) {}

			AtlasPage Read(const std::string& kind, const std::string& name)
			{
				page.kind = kind;
				page.name = name;
				if (kind == "overview")
					Overview();
				else if (kind == "module")
					Module(name);
				else if (kind == "file")
					File(name);
				else if (kind == "find")
					Find(name);
				else
					Symbol(name);
				if (page.location.size() >= 2)
					page.up = page.location[page.location.size() - 2];   // one step up the trail
				if (kind != "overview" && kind != "find")
					TidyPage(page, facts);   // no empty card, no sentence that says nothing
				return std::move(page);
			}

		private:
			void Overview()
			{
				page.location = { ModuleRow("", "") };
				page.location.front().kind = "overview";
				page.location.front().label = "Overview";
				const auto [title, summary] = ReadMe(root);
				page.title = title.empty() ? FileName(root.generic_string()) : title;
				if (!summary.empty())
					page.sentences.push_back(summary);
				const std::map<std::string, ModuleFacts> modules = ModulesOf(connection, repositoryId);
				int files = 0;
				int classes = 0;
				for (const auto& [module, facts] : modules)
				{
					files += facts.files;
					classes += facts.classes;
				}
				{
					Statement symbolRow = connection.Prepare("SELECT COUNT(*) FROM symbols WHERE repo_id = ? AND is_definition = 1");
					symbolRow.Bind(1, repositoryId);
					if (symbolRow.Step())
						page.symbols = static_cast<int>(symbolRow.Int(0));
					std::map<std::string, int> perGroup;
					Statement fileRow = connection.Prepare("SELECT rel_path FROM files WHERE repo_id = ?");
					fileRow.Bind(1, repositoryId);
					while (fileRow.Step())
						++perGroup[LanguageGroupOf(fileRow.Text(0))];
					for (const auto& [group, count] : perGroup)
						page.languageMix.emplace_back(group, count);
					// Biggest first, "other" always last.
					std::stable_sort(page.languageMix.begin(), page.languageMix.end(), [](const auto& left, const auto& right) {
						if ((left.first == "other") != (right.first == "other"))
							return (right.first == "other");
						return (left.second > right.second); });
				}
				page.subtitle = (summary.empty() ? std::string() : "From the README · ") + Plural(files, "file", "files") + " with code · "
					+ Plural(classes, "class", "classes") + " · " + Plural(static_cast<int>(modules.size()), "part", "parts");

				const std::map<std::string, std::vector<std::string>> key = KeyClasses(connection, repositoryId, minConfidence);
				AtlasSection parts{ "parts", "Main parts", "Libraries first, then programs and tooling; each says what it is and the classes the rest of the code calls most.", {}, 0, "" };
				// What each part is, without a model: its own README, else the opening comment of the header the rest of
				// the code includes most, else a sentence from who uses it and what it needs.
				const auto dependencies = ModuleDependencies(connection, repositoryId);
				std::map<std::string, std::pair<int, std::string>> mostIncluded;   // module -> (includers, header)
				{
					Statement includes = connection.Prepare("SELECT f.rel_path, COUNT(DISTINCT e.src_id) FROM graph_edges e JOIN files f ON f.id = e.dst_id "
						"WHERE e.repo_id = ? AND e.type = 'INCLUDES' GROUP BY e.dst_id");
					includes.Bind(1, repositoryId);
					while (includes.Step())
					{
						const std::string relPath = includes.Text(0);
						const int count = static_cast<int>(includes.Int(1));
						auto& best = mostIncluded[AtlasModuleOf(relPath)];
						if (count > best.first)
							best = { count, relPath };
					}
				}
				const auto roleName = [](const std::string& module) { return ModuleRoleName(module); };
				const auto describe = [&](const std::string& module) {
					if (const auto [readmeTitle, readme] = ReadMe(root / module); !readme.empty())
						return (readme.size() > 180 ? readme.substr(0, readme.rfind(' ', 177)) + "..." : readme);
					if (const auto found = mostIncluded.find(module); found != mostIncluded.end())
						if (std::string headline = FileHeadline(root, found->second.second); !headline.empty())
							return (headline.size() > 180 ? headline.substr(0, headline.rfind(' ', 177)) + "..." : headline);
					std::vector<std::string> users;
					for (const auto& [user, used] : dependencies)
						if (used.count(module) != 0 && user != module)
							users.push_back(user);
					std::vector<std::string> needs;
					if (const auto found = dependencies.find(module); found != dependencies.end())
						for (const auto& [used, count] : found->second)
							needs.push_back(used);
					std::string text = users.empty() ? "Nothing else includes it" : "Used by " + NameList(users);
					text += needs.empty() ? "; it needs no other part." : "; it builds on " + NameList(needs) + ".";
					return text;
				};
				const std::vector<std::string> ordered = OrderedModuleNames(modules);
				for (const std::string& module : ordered)
				{
					const ModuleFacts& facts = modules.at(module);
					AtlasRow card = ModuleRow(module, describe(module));
					card.meta = Plural(facts.files, "file", "files") + " · " + roleName(module);
					if (const auto found = key.find(module); found != key.end())
					{
						std::vector<std::string> named;
						for (const std::string& name : found->second)
							if (!name.empty() && std::find(named.begin(), named.end(), name) == named.end())
								named.push_back(name);
						for (std::size_t index = 0; index < named.size(); ++index)
							card.extra += (index > 0 ? ", " : "") + named[index];
					}
					parts.rows.push_back(std::move(card));
				}
				Trim(parts, 9);
				parts.hiddenNote = "smaller parts";
				// The module map: every part but the tests, sized by files and tinted by how often it changed lately.
				std::map<std::string, int> moduleChanges;
				if (withHistory)
					page.history = ReadHistory(root, std::string(), &moduleChanges);
				for (const std::string& module : ordered)
				{
					const ModuleFacts& facts = modules.at(module);
					AtlasModuleTile tile{ module, facts.files, facts.classes, moduleChanges[module], roleName(module), {} };
					if (const auto found = key.find(module); found != key.end())
						tile.keyClasses = found->second;
					page.moduleMap.push_back(std::move(tile));
				}
				page.sections.push_back(std::move(parts));
				// The first stop of the tour is where reading goes on from the overview.
				{
					std::vector<TourCandidate> candidates;
					for (const std::string& name : ordered)
						candidates.push_back({ name, TourMain(name, roleName(name)) });
					if (const std::vector<std::size_t> steps = SelectTourSteps(candidates); !steps.empty())
						page.next = ModuleRow(ordered[steps.front()]);
				}

				Layers(modules);

				AtlasSection start{ "start", "Where to start reading", "", {}, 0, "" };
				Statement entries = connection.Prepare("SELECT s.qualified_name, f.rel_path, s.start_line FROM symbols s JOIN files f ON f.id = s.file_id "
					"WHERE s.repo_id = ? AND s.is_definition = 1 AND s.name IN ('main', 'wmain', 'WinMain', 'wWinMain') ORDER BY f.rel_path");
				entries.Bind(1, repositoryId);
				while (entries.Step())
				{
					const std::string relPath = entries.Text(1);
					if (RoleOf(relPath) != "test")
						start.rows.push_back({ "file", relPath, relPath, "a program's main", std::string(), relPath, static_cast<int>(entries.Int(2)) });
				}
				// The functions that hold the most together: they call the most others. Getters are called often, not these.
				Statement orchestrators = connection.Prepare("SELECT caller.qualified_name, f.rel_path, caller.start_line, COUNT(DISTINCT e.dst_id) AS callees "
					"FROM graph_edges e JOIN symbols caller ON caller.id = e.src_id JOIN files f ON f.id = caller.file_id "
					"WHERE e.repo_id = ? AND e.type = 'CALLS' AND e.confidence >= ? AND caller.kind IN ('function', 'method') AND caller.name NOT IN ('main', 'wmain') "
					"GROUP BY caller.id ORDER BY callees DESC LIMIT 12");
				orchestrators.Bind(1, repositoryId).Bind(2, minConfidence);
				int picked = 0;
				while (orchestrators.Step() && picked < 3)
				{
					const std::string relPath = orchestrators.Text(1);
					if (!RoleOf(relPath).empty())
						continue;
					++picked;
					start.rows.push_back(SymbolRow(orchestrators.Text(0), orchestrators.Text(0), "brings " + Plural(static_cast<int>(orchestrators.Int(3)), "function", "functions") + " together",
						relPath, static_cast<int>(orchestrators.Int(2))));
				}
				Trim(start);
				if (!start.rows.empty())
					page.sections.push_back(std::move(start));

				GoodAndWatch(modules, key);
			}

			// What is in good shape and what to keep an eye on, from the index and the recent history.
			void GoodAndWatch(const std::map<std::string, ModuleFacts>& modules, const std::map<std::string, std::vector<std::string>>& key)
			{
				AtlasSection good{ "good", "Good aspects", "", {}, 0, "" };
				AtlasSection watch{ "watch", "Watch", "", {}, 0, "" };
				int testFiles = 0;
				Statement tests = connection.Prepare("SELECT COUNT(*) FROM files WHERE repo_id = ? AND lower(rel_path) LIKE '%test%'");
				tests.Bind(1, repositoryId);
				if (tests.Step())
					testFiles = static_cast<int>(tests.Int(0));
				if (testFiles > 0)
					good.rows.push_back({ "note", "", Plural(testFiles, "test file", "test files") + " in the repository", "", "", "", 0 });
				std::string biggest;
				int biggestSize = 0;
				for (const auto& [module, facts] : modules)
					if (RoleOf(module + "/") != "test" && facts.classes * 4 + facts.functions > biggestSize)
					{
						biggestSize = facts.classes * 4 + facts.functions;
						biggest = module;
					}
				if (const auto found = key.find(biggest); found != key.end())
					for (const std::string& name : found->second)
						if (!name.empty())
						{
							good.rows.push_back(SymbolRow(name, name, "what the rest of " + biggest + " uses most: one place to read first"));
							break;
						}
				if (!page.layers.empty() && !page.layers.back().modules.empty())
					good.rows.push_back(ModuleRow(page.layers.back().modules.front(), "depends on nothing above it"));

				Statement big = connection.Prepare("SELECT s.qualified_name, f.rel_path, s.start_line, s.end_line - s.start_line AS span FROM symbols s "
					"JOIN files f ON f.id = s.file_id WHERE s.repo_id = ? AND s.is_definition = 1 AND s.kind IN ('function', 'method') "
					"AND lower(f.rel_path) NOT LIKE '%test%' ORDER BY span DESC LIMIT 2");
				big.Bind(1, repositoryId);
				while (big.Step())
				{
					const std::string name = big.Text(0);
					watch.rows.push_back(SymbolRow(name, name, std::to_string(big.Int(3) + 1) + " lines in one function", big.Text(1), static_cast<int>(big.Int(2))));
				}
				// The files changed most often lately: where the next bug is likeliest.
				const ProcessResult log = RunProcess("git", { "-c", "core.quotepath=false", "log", "-n", "40", "--name-only", "--format=" }, root, {}, std::chrono::seconds(10));
				if (log.Succeeded())
				{
					std::map<std::string, int> changes;
					std::istringstream lines(log.output);
					for (std::string line; std::getline(lines, line);)
					{
						if (!line.empty() && line.back() == '\r')
							line.pop_back();
						if (!line.empty())
							++changes[line];
					}
					std::vector<std::pair<int, std::string>> often;
					for (const auto& [path, count] : changes)
						if (count >= 3)
							often.emplace_back(-count, path);
					std::sort(often.begin(), often.end());
					for (std::size_t index = 0; index < often.size() && index < 2; ++index)
						watch.rows.push_back(FileRow(often[index].second, "changed in " + std::to_string(-often[index].first) + " of the last 40 commits"));
				}
				for (AtlasRow& row : watch.rows)
					row.tone = "watch";
				for (AtlasRow& row : good.rows)
					row.tone = "good";
				if (!good.rows.empty())
					page.sections.push_back(std::move(good));
				if (!watch.rows.empty())
					page.sections.push_back(std::move(watch));
			}

			// Rows of modules: each row uses only rows below it. Tests are left out; they use everything.
			void Layers(const std::map<std::string, ModuleFacts>& modules)
			{
				const auto dependencies = ModuleDependencies(connection, repositoryId);
				std::map<std::string, int> level;
				std::set<std::string> visiting;
				std::function<int(const std::string&)> levelOf = [&](const std::string& module) -> int
				{
					if (const auto known = level.find(module); known != level.end())
						return known->second;
					if (!visiting.insert(module).second)
						return 0;   // a cycle: stop climbing
					int highest = 0;
					if (const auto uses = dependencies.find(module); uses != dependencies.end())
						for (const auto& [used, count] : uses->second)
							if (modules.count(used) > 0 && RoleOf(used + "/") != "test")
								highest = (std::max)(highest, levelOf(used) + 1);
					visiting.erase(module);
					return level[module] = highest;
				};
				std::map<int, std::vector<std::string>> rows;
				std::vector<std::string> programs;
				for (const auto& [module, facts] : modules)
				{
					const std::string role = RoleOf(module + "/");
					if (role == "program" && dependencies.count(module) > 0)
						programs.push_back(module);
					else if (role.empty() && module != ".")
						rows[levelOf(module)].push_back(module);
				}
				if (rows.size() < 2)
					return;   // flat: nothing to draw
				if (!programs.empty())
					page.layers.push_back({ "Programs", programs });
				for (auto row = rows.rbegin(); row != rows.rend(); ++row)
					page.layers.push_back({ row->first == 0 ? "Base" : "", row->second });
				std::vector<std::string> standalone;
				for (const auto& [module, facts] : modules)
					if (level.count(module) > 0 && level[module] == 1 && dependencies.count(module) > 0 && dependencies.at(module).size() == 1)
						standalone.push_back(module);
				page.layersNote = "From the includes: each row uses only the rows below it.";
				if (!standalone.empty())
					page.layersNote += " " + NameList(standalone) + (standalone.size() == 1 ? " uses" : " use") + " just one other part.";
			}

			// The parts but the tests in reading order: programs and the parts holding a main first, then by how far the includes lead
			// from them, then the ones leaned on most, then the biggest. The overview's cards, the module map, the Walkthrough and the
			// Next / Previous of every module page all take this one list.
			std::vector<std::string> OrderedModuleNames(const std::map<std::string, ModuleFacts>& modules)
			{
				const std::map<std::string, std::map<std::string, int>> dependencies = ModuleDependencies(connection, repositoryId);
				std::set<std::string> holdsMain;
				{
					Statement mains = connection.Prepare("SELECT f.rel_path FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ? "
						"AND s.is_definition = 1 AND s.name IN ('main', 'wmain', 'WinMain', 'wWinMain')");
					mains.Bind(1, repositoryId);
					while (mains.Step())
						if (RoleOf(mains.Text(0)) != "test")
							holdsMain.insert(AtlasModuleOf(mains.Text(0)));
				}
				std::vector<std::string> names;   // by name: equal parts keep that order
				for (const auto& [module, facts] : modules)
					if (ModuleRoleName(module) != "tests")
						names.push_back(module);
				std::map<std::string, std::size_t> indexOf;
				for (std::size_t index = 0; index < names.size(); ++index)
					indexOf[names[index]] = index;
				std::vector<std::pair<std::size_t, std::size_t>> edges;   // user, used
				std::vector<int> users(names.size(), 0);
				for (const auto& [user, used] : dependencies)
				{
					const auto userAt = indexOf.find(user);
					if (userAt == indexOf.end())
						continue;
					for (const auto& [target, includes] : used)
					{
						const auto targetAt = indexOf.find(target);
						if (targetAt == indexOf.end() || targetAt->second == userAt->second)
							continue;
						edges.emplace_back(userAt->second, targetAt->second);
						++users[targetAt->second];
					}
				}
				std::vector<bool> isEntry(names.size(), false);
				std::vector<std::size_t> entries;
				for (std::size_t index = 0; index < names.size(); ++index)
					if (ModuleRoleName(names[index]) == "program" || holdsMain.count(names[index]) > 0)
					{
						isEntry[index] = true;
						entries.push_back(index);
					}
				const std::vector<int> depth = DepthsFrom(names.size(), edges, entries);
				std::vector<ReadingNode> nodes;
				for (std::size_t index = 0; index < names.size(); ++index)
				{
					const ModuleFacts& facts = modules.at(names[index]);
					nodes.push_back({ names[index], isEntry[index], depth[index], users[index], facts.classes * 4 + facts.functions });
				}
				std::vector<std::string> ordered;
				for (const std::size_t index : ReadingOrder(nodes))
					ordered.push_back(names[index]);
				return ordered;
			}

			struct ModuleFile
			{
				std::string relPath;
				std::string classes;
				int functions = 0;
				int includedBy = 0;
				bool entry = false;   // it defines a main
			};

			// A part's files in reading order: what the rest of the code leans on first. The module page lists them so, and the
			// Next / Previous links of a file page walk them so.
			std::vector<ModuleFile> ModuleFiles(const std::string& module)
			{
				Statement row = connection.Prepare("SELECT f.rel_path, GROUP_CONCAT(CASE WHEN s.kind IN ('class', 'struct') THEN s.name END), "
					"SUM(s.kind IN ('function', 'method')), SUM(s.kind = 'function' AND s.name IN ('main', 'wmain', 'WinMain', 'wWinMain')) FROM files f JOIN symbols s ON s.file_id = f.id AND s.is_definition = 1 "
					"WHERE f.repo_id = ?1 AND (?2 = '.' OR f.rel_path LIKE ?2 || '/%') GROUP BY f.id ORDER BY COUNT(s.id) DESC");
				row.Bind(1, repositoryId).Bind(2, module);
				// How many files include each file: what the rest of the code leans on comes first.
				std::map<std::string, int> includedBy;
				{
					Statement includes = connection.Prepare("SELECT f.rel_path, COUNT(DISTINCT e.src_id) FROM graph_edges e JOIN files f ON f.id = e.dst_id "
						"WHERE e.repo_id = ?1 AND e.type = 'INCLUDES' AND (?2 = '.' OR f.rel_path LIKE ?2 || '/%') GROUP BY e.dst_id");
					includes.Bind(1, repositoryId).Bind(2, module);
					while (includes.Step())
						includedBy[includes.Text(0)] = static_cast<int>(includes.Int(1));
				}
				std::vector<ModuleFile> found;
				while (row.Step())
				{
					const std::string relPath = row.Text(0);
					if (AtlasModuleOf(relPath) != module)
						continue;
					found.push_back({ relPath, row.IsNull(1) ? std::string() : row.Text(1), static_cast<int>(row.Int(2)), includedBy[relPath], row.Int(3) > 0 });
				}
				std::vector<ReadingNode> nodes;
				for (const ModuleFile& file : found)
					nodes.push_back({ file.relPath, file.entry, -1, file.includedBy, file.functions });
				std::vector<ModuleFile> ordered;
				for (const std::size_t index : ReadingOrder(nodes))
					ordered.push_back(found[index]);
				return ordered;
			}

			struct FileDefinition
			{
				std::string kind;
				std::string name;
				int start = 0;
				int lines = 0;
				int callers = 0;
			};

			// What a file defines, in line order, with how often each is called.
			std::vector<FileDefinition> DefinitionsOf(const std::string& relPath)
			{
				Statement defined = connection.Prepare("SELECT s.kind, s.qualified_name, s.start_line, s.end_line, "
					"(SELECT COUNT(DISTINCT e.src_id) FROM graph_edges e WHERE e.repo_id = s.repo_id AND e.type = 'CALLS' AND e.dst_id = s.id AND e.confidence >= ?3) "
					"FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND f.rel_path = ?2 AND s.is_definition = 1 "
					"AND s.kind IN ('class', 'struct', 'template', 'function', 'method') ORDER BY s.start_line");
				defined.Bind(1, repositoryId).Bind(2, relPath).Bind(3, minConfidence);
				std::vector<FileDefinition> definitions;
				while (defined.Step())
					definitions.push_back({ defined.Text(0), defined.Text(1), static_cast<int>(defined.Int(2)),
						static_cast<int>(defined.Int(3)) - static_cast<int>(defined.Int(2)) + 1, static_cast<int>(defined.Int(4)) });
				return definitions;
			}

			// The order a file's page lists its definitions: classes, then the functions called most (longer first), then the small ones.
			std::vector<const FileDefinition*> InReadingOrder(const std::vector<FileDefinition>& definitions)
			{
				std::vector<const FileDefinition*> classes;
				std::vector<const FileDefinition*> big;
				std::vector<const FileDefinition*> small;
				for (const FileDefinition& definition : definitions)
					(IsClassKind(definition.kind) ? classes : IsSmallFunction(definition.lines, definition.callers) ? small : big).push_back(&definition);
				std::vector<ReadingNode> nodes;
				for (const FileDefinition* definition : big)
					nodes.push_back({ definition->name, IsEntryPointName(definition->name), -1, definition->callers, definition->lines });
				std::vector<const FileDefinition*> sorted;
				for (const std::size_t index : ReadingOrder(nodes))
					sorted.push_back(big[index]);
				big = std::move(sorted);
				classes.insert(classes.end(), big.begin(), big.end());
				classes.insert(classes.end(), small.begin(), small.end());
				return classes;
			}

			// Next and Previous of a function or class: its neighbours in its file's reading order.
			void LinkDefinitionNeighbours(const Definition& definition)
			{
				const std::vector<FileDefinition> definitions = DefinitionsOf(definition.relPath);
				const std::vector<const FileDefinition*> ordered = InReadingOrder(definitions);
				std::vector<std::string> names;
				for (const FileDefinition* entry : ordered)
					names.push_back(entry->name);
				const ReadingNeighbours around = NeighboursOf(names, definition.name);
				const auto rowOf = [&](std::size_t index) {
					const FileDefinition& entry = *ordered[index];
					const std::string owner = LastPart(OwnerOf(entry.name));
					return SymbolRow(entry.name, owner.empty() ? LastPart(entry.name) : owner + "::" + LastPart(entry.name), "", definition.relPath, entry.start);
				};
				if (around.previous < names.size())
					page.previous = rowOf(around.previous);
				if (around.next < names.size())
					page.next = rowOf(around.next);
			}

			// Next and Previous of a part: the neighbours on the tour, the same list the Walkthrough reads.
			void LinkModuleNeighbours(const std::string& module)
			{
				const std::vector<std::string> ordered = OrderedModuleNames(ModulesOf(connection, repositoryId));
				std::vector<TourCandidate> candidates;
				for (const std::string& name : ordered)
					candidates.push_back({ name, TourMain(name, ModuleRoleName(name)) });
				std::vector<std::string> tour;
				for (const std::size_t step : SelectTourSteps(candidates))
					tour.push_back(ordered[step]);
				// Tests, tooling and the root are not on the tour: they walk the whole list of parts instead of having no neighbours.
				const bool onTour = std::find(tour.begin(), tour.end(), module) != tour.end();
				const std::vector<std::string>& line = onTour ? tour : ordered;
				const ReadingNeighbours around = NeighboursOf(line, module);
				if (around.previous < line.size())
					page.previous = ModuleRow(line[around.previous]);
				if (around.next < line.size())
					page.next = ModuleRow(line[around.next]);
			}

			// Next and Previous of a file: its neighbours among the files of its part, in the order the part's page lists them.
			void LinkFileNeighbours(const std::string& module, const std::string& relPath)
			{
				std::vector<std::string> names;
				for (const ModuleFile& file : ModuleFiles(module))
					names.push_back(file.relPath);
				const ReadingNeighbours around = NeighboursOf(names, relPath);
				// Where it sits among its siblings, so the previous/next links read as a walk through the part.
				if (const auto at = std::find(names.begin(), names.end(), relPath); names.size() > 1 && at != names.end())
					page.sentences.push_back("File " + std::to_string(at - names.begin() + 1) + " of " + std::to_string(names.size())
						+ (module == "." ? std::string(" at the top level.") : " in `" + module + "`."));
				if (around.previous < names.size())
					page.previous = FileRow(names[around.previous]);
				if (around.next < names.size())
					page.next = FileRow(names[around.next]);
			}

			void Module(const std::string& module)
			{
				page.title = module;
				page.location = { { "overview", "", "Overview", "", "", "", 0 }, ModuleRow(module) };
				const auto dependencies = ModuleDependencies(connection, repositoryId);
				AtlasSection files{ "files", "Files", "", {}, 0, "" };
				const std::vector<ModuleFile> found = ModuleFiles(module);
				const int count = static_cast<int>(found.size());
				for (std::size_t index = 0; index < found.size(); ++index)
				{
					const ModuleFile& file = found[index];
					// What the file says it is (its opening comment), then who leans on it and how big it is. Class
					// lists said little; the first class only when there is no comment.
					std::string detail = index < 40 ? FileHeadline(root, file.relPath) : std::string();
					if (detail.size() > 110)
						detail = detail.substr(0, detail.rfind(' ', 107)) + "...";
					if (detail.empty() && !file.classes.empty())
						detail = "defines " + file.classes.substr(0, file.classes.find(','));
					std::string facts;
					if (const int users = file.includedBy; users > 0)
						facts = "included by " + Plural(users, "file", "files");
					if (file.functions > 0)
						facts += (facts.empty() ? "" : " · ") + Plural(file.functions, "function", "functions");
					detail += (detail.empty() || facts.empty() ? "" : " · ") + facts;
					files.rows.push_back({ "file", file.relPath, file.relPath.substr(module == "." ? 0 : module.size() + 1), detail, "", file.relPath, 0 });
				}
				if (count == 0)
				{
					page.error = "Nothing of " + module + " is in the index yet: index the project, then open it again.";
					return;
				}
				page.subtitle = Plural(count, "file", "files") + " with code";
				// Its own tile and history, for the numbers on top of its page.
				{
					const std::map<std::string, ModuleFacts> modules = ModulesOf(connection, repositoryId);
					AtlasModuleTile tile{ module, count, 0, 0, std::string(), {} };
					if (const auto facts = modules.find(module); facts != modules.end())
						tile.classes = facts->second.classes;
					const std::map<std::string, std::vector<std::string>> key = KeyClasses(connection, repositoryId, minConfidence);
					if (const auto found = key.find(module); found != key.end())
						tile.keyClasses = found->second;
					if (withHistory)
						page.history = ReadHistory(root, module);
					tile.changes = page.history.commits;
					// What kind of part it is and how big, first: a part with one file or no neighbours still says what it is.
					if (module != ".")
					{
						const std::string role = ModuleRoleName(module);
						page.sentences.push_back((role == "tests" ? std::string("Test code") : "A " + role) + ": " + Plural(count, "file", "files")
							+ (tile.classes > 0 ? ", " + Plural(tile.classes, "class", "classes") : std::string()) + ".");
					}
					page.moduleMap.push_back(std::move(tile));
				}
				Trim(files, 15);
				files.hiddenNote = "smaller files";
				page.sections.push_back(std::move(files));

				AtlasSection uses{ "uses", "What it uses", "", {}, 0, "" };
				if (const auto found = dependencies.find(module); found != dependencies.end())
					for (const auto& [used, includes] : found->second)
						uses.rows.push_back(ModuleRow(used, Plural(includes, "include", "includes")));
				AtlasSection usedBy{ "used_by", "Who uses it", "", {}, 0, "" };
				for (const auto& [user, used] : dependencies)
					if (const auto found = used.find(module); found != used.end())
						usedBy.rows.push_back(ModuleRow(user, Plural(found->second, "include", "includes") + (RoleOf(user + "/").empty() ? "" : " · " + RoleOf(user + "/"))));
				std::vector<std::string> usedNames;
				for (const AtlasRow& used : uses.rows)
					usedNames.push_back(used.name);
				page.sentences.push_back(uses.rows.empty() ? "It uses no other part: it can be read on its own."
					: "It builds on " + NameList(usedNames) + ".");
				if (usedBy.rows.empty())
					page.sentences.push_back("No other part includes it.");
				{
					std::vector<std::string> testParts;
					for (const AtlasRow& user : usedBy.rows)
						if (ModuleRoleName(user.name) == "tests")
							testParts.push_back(user.name);
					if (!testParts.empty())
						page.sentences.push_back("Tested from " + NameList(testParts) + ".");
					else if (!usedBy.rows.empty() && ModuleRoleName(module) == "library")
						page.sentences.push_back("No test part includes it.");
				}
				// Where the work went lately (git, eight weeks), by file name; nothing when there is no history to read.
				if (!page.history.hotFiles.empty())
				{
					std::vector<std::string> hotNames;
					for (std::size_t index = 0; index < page.history.hotFiles.size() && index < 3; ++index)
						hotNames.push_back(FileName(page.history.hotFiles[index].first));
					page.sentences.push_back("Changed most lately: " + NameList(hotNames) + ".");
				}
				else if (withHistory && page.history.commits == 0 && !page.history.recent.empty())
					page.sentences.push_back("No commit touched it in the last eight weeks.");
				Trim(uses);
				Trim(usedBy);
				page.sections.push_back(std::move(usedBy));
				page.sections.push_back(std::move(uses));
				LinkModuleNeighbours(module);
				if (ModuleFoldsIntoFile(count))
				{
					// One file is the whole part: what its page says and what is inside it stand here, so there is no second page to open.
					AtlasPage inner = ReadAtlasPage(database, repositoryId, root, "file", found.front().relPath, minConfidence, withHistory);
					page.sentences.insert(page.sentences.begin(), inner.sentences.begin(), inner.sentences.end());
					for (AtlasSection& section : inner.sections)
						if (section.id == "inside")
						{
							section.title = "Inside " + FileName(found.front().relPath);
							page.sections.insert(page.sections.begin(), std::move(section));
							break;
						}
				}
			}

			// The last commit that touched a file, for the honest line; nothing without git or when the caller must be quick.
			void NoteLastChange(const std::string& relPath)
			{
				if (!withHistory)
					return;
				const std::vector<LoggedCommit> log = GitLog(root, relPath, { "-1" });
				if (log.empty())
					return;
				facts.changedSubject = log.front().commit.subject;
				facts.changedWhen = log.front().commit.when;
			}

			std::string FileId(const std::string& relPath)
			{
				Statement row = connection.Prepare("SELECT id FROM files WHERE repo_id = ? AND rel_path = ?");
				row.Bind(1, repositoryId).Bind(2, relPath);
				return row.Step() ? row.Text(0) : std::string();
			}

			// The header of a .cpp or the .cpp of a header beside it: one unit for "who uses this".
			std::string Partner(const std::string& relPath)
			{
				for (const char* extension : { ".h", ".hpp", ".hh", ".cpp", ".cc", ".cxx", ".c" })
				{
					const std::string other = Stem(relPath) + extension;
					if (other != relPath && !FileId(other).empty())
						return other;
				}
				return std::string();
			}

			void File(const std::string& relPath)
			{
				if (FileId(relPath).empty())
				{
					page.error = "Not in the index: " + relPath;
					return;
				}
				const std::string module = AtlasModuleOf(relPath);
				page.title = FileName(relPath);
				page.relPath = relPath;
				page.location = { { "overview", "", "Overview", "", "", "", 0 }, ModuleRow(module), FileRow(relPath) };
				page.location.back().label = FileName(relPath);
				const std::string partner = Partner(relPath);
				const int lineCount = static_cast<int>(ReadLines(root, relPath).size());

				// Inside: what the file defines, the important first.
				std::vector<std::string> classNames;
				AtlasSection inside{ "inside", "Inside", "", {}, 0, "" };
				std::vector<AtlasRow> small;
				Statement defined = connection.Prepare("SELECT s.kind, s.qualified_name, s.start_line, s.end_line, "
					"(SELECT COUNT(DISTINCT e.src_id) FROM graph_edges e WHERE e.repo_id = s.repo_id AND e.type = 'CALLS' AND e.dst_id = s.id AND e.confidence >= ?3) "
					"FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND f.rel_path = ?2 AND s.is_definition = 1 "
					"AND s.kind IN ('class', 'struct', 'template', 'function', 'method') ORDER BY s.start_line");
				defined.Bind(1, repositoryId).Bind(2, relPath).Bind(3, minConfidence);
				std::vector<std::tuple<int, int, AtlasRow>> functions;
				std::vector<std::string> implemented;   // classes whose methods this file defines
				int functionCount = 0;
				while (defined.Step())
				{
					const std::string kind = defined.Text(0);
					const std::string name = defined.Text(1);
					const int start = static_cast<int>(defined.Int(2));
					const int lines = static_cast<int>(defined.Int(3)) - start + 1;
					const int callers = static_cast<int>(defined.Int(4));
					if (IsClassKind(kind))
					{
						classNames.push_back(LastPart(name));
						inside.rows.push_back(SymbolRow(name, name, kind, relPath, start));
						continue;
					}
					++functionCount;
					const std::string owner = OwnerOf(name);
					const bool method = kind == "method" && !owner.empty();
					if (method && std::find(implemented.begin(), implemented.end(), LastPart(owner)) == implemented.end())
						implemented.push_back(LastPart(owner));
					const bool special = method && (LastPart(name) == LastPart(owner) || LastPart(name).rfind('~', 0) == 0);
					const std::string use = special ? std::string(LastPart(name).rfind('~', 0) == 0 ? "destructor" : "constructor")
						: callers == 0 ? std::string("no calls found") : "called from " + Plural(callers, "place", "places");
					AtlasRow row = SymbolRow(name, method ? LastPart(name) : name, use + " · " + Plural(lines, "line", "lines"), relPath, start);
					if (method && implemented.size() > 1)
						row.label = LastPart(owner) + "::" + LastPart(name);
					if (IsSmallFunction(lines, callers))
						small.push_back(std::move(row));
					else
						functions.emplace_back(-callers, -lines, std::move(row));
				}
				{
					// The same order as the neighbours of a function page: entry points, then the most called, longer first.
					std::vector<ReadingNode> nodes;
					for (const auto& function : functions)
						nodes.push_back({ std::get<2>(function).name, IsEntryPointName(std::get<2>(function).name), -1, -std::get<0>(function), -std::get<1>(function) });
					for (const std::size_t index : ReadingOrder(nodes))
						inside.rows.push_back(std::move(std::get<2>(functions[index])));
				}
				// A file with no class says what it holds by its functions: the ones leaned on most first, the small ones last.
				std::vector<std::string> functionLabels;
				for (const AtlasRow& row : inside.rows)
					functionLabels.push_back(row.label);
				for (const AtlasRow& row : small)
					functionLabels.push_back(row.label);
				Trim(inside, 10);
				inside.hidden += static_cast<int>(small.size());
				if (!small.empty())
					inside.hiddenNote = "small functions";

				page.subtitle = (module == "." ? std::string() : module + " · ") + Plural(lineCount, "line", "lines")
					+ (classNames.empty() ? std::string() : " · " + Plural(static_cast<int>(classNames.size()), "class", "classes"))
					+ (functionCount == 0 ? std::string() : " · " + Plural(functionCount, "function", "functions"));

				// Who calls into this file (or its header) and what it calls, file by file.
				const std::string unit = "(?2, ?3)";
				// From the file's own symbols outwards, through the edge indexes: scanning every edge took seconds on llama.cpp.
				Statement callers = connection.Prepare("SELECT fs.rel_path, COUNT(*) FROM files fd CROSS JOIN symbols d ON d.file_id = fd.id "
					"CROSS JOIN graph_edges e ON e.dst_id = d.id JOIN symbols s ON s.id = e.src_id JOIN files fs ON fs.id = s.file_id "
					"WHERE fd.repo_id = ?1 AND fd.rel_path IN " + unit + " AND e.repo_id = ?1 AND e.type = 'CALLS' AND e.confidence >= ?4 "
					"AND fs.rel_path NOT IN " + unit + " GROUP BY fs.rel_path ORDER BY COUNT(*) DESC");
				callers.Bind(1, repositoryId).Bind(2, relPath).Bind(3, partner.empty() ? relPath : partner).Bind(4, minConfidence);
				AtlasSection usedBy{ "used_by", "Who uses this file", "", {}, 0, "" };
				std::vector<std::string> testers;   // test files that call into it, named in a sentence even when the card trims them
				while (callers.Step())
				{
					const std::string user = callers.Text(0);
					const std::string role = RoleOf(user);
					if (role == "test")
						testers.push_back(FileName(user));
					usedBy.rows.push_back(FileRow(user, Plural(static_cast<int>(callers.Int(1)), "call", "calls") + (role.empty() ? "" : " · " + role)));
				}
				// The code the file serves comes first: tests and programs after it.
				std::stable_sort(usedBy.rows.begin(), usedBy.rows.end(), [](const AtlasRow& left, const AtlasRow& right)
					{ return RoleOf(left.name).empty() && !RoleOf(right.name).empty(); });
				usedBy.note = usedBy.rows.empty() ? "Nothing outside it calls into it." : "Calls into it" + std::string(partner.empty() ? "" : " or " + FileName(partner)) + ", by file.";
				Trim(usedBy);

				Statement callees = connection.Prepare("SELECT fd.rel_path, COUNT(*), SUM(e.resolution IN ('hands_over', 'wakes')), GROUP_CONCAT(DISTINCT d.name) FROM files fs "
					"CROSS JOIN symbols s ON s.file_id = fs.id CROSS JOIN graph_edges e ON e.src_id = s.id JOIN symbols d ON d.id = e.dst_id "
					"JOIN files fd ON fd.id = d.file_id WHERE fs.repo_id = ?1 AND fs.rel_path IN " + unit + " AND e.repo_id = ?1 AND e.type = 'CALLS' "
					"AND e.confidence >= ?4 AND fd.rel_path NOT IN " + unit + " GROUP BY fd.rel_path ORDER BY COUNT(*) DESC");
				callees.Bind(1, repositoryId).Bind(2, relPath).Bind(3, partner.empty() ? relPath : partner).Bind(4, minConfidence);
				AtlasSection uses{ "uses", "What this file uses", "", {}, 0, "" };
				while (callees.Step())
				{
					// Why it is used: the functions it calls there, the first few by name.
					std::string what;
					std::size_t named = 0;
					const std::string names = callees.Text(3);
					for (std::size_t from = 0; from < names.size() && named < 3;)
					{
						const std::size_t comma = (std::min)(names.find(',', from), names.size());
						what += (what.empty() ? "for " : ", ") + names.substr(from, comma - from);
						++named;
						from = comma + 1;
					}
					const std::size_t allNames = names.empty() ? 0 : static_cast<std::size_t>(std::count(names.begin(), names.end(), ',')) + 1;
					if (allNames > named)
						what += " and " + std::to_string(allNames - named) + " more";
					AtlasRow row = FileRow(callees.Text(0), Plural(static_cast<int>(callees.Int(1)), "call", "calls") + (what.empty() ? "" : " · " + what));
					if (callees.Int(2) > 0)
					{
						row.tone = "thread";
						row.detail = "hands work to another thread · " + row.detail;
					}
					uses.rows.push_back(std::move(row));
				}
				uses.note = uses.rows.empty() ? "It calls nothing else in the index." : "Calls out of it, by file.";
				Trim(uses);

				// A header with no definitions still says what it declares: the functions named in it, in file order.
				std::vector<std::string> declaredNames;
				if (functionCount == 0 && classNames.empty())
				{
					Statement declared = connection.Prepare("SELECT s.name FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND f.rel_path = ?2 "
						"AND s.is_definition = 0 AND s.kind IN ('function', 'method') GROUP BY s.name ORDER BY MIN(s.start_line) LIMIT 40");
					declared.Bind(1, repositoryId).Bind(2, relPath);
					while (declared.Step())
						declaredNames.push_back(declared.Text(0));
				}
				if (!classNames.empty())
					page.sentences.push_back("Defines " + NameList(classNames) + ".");
				else if (!implemented.empty())
					page.sentences.push_back("Implements " + NameList(implemented) + (partner.empty() ? "." : ", declared in " + FileName(partner) + "."));
				else if (!functionLabels.empty())
					page.sentences.push_back("Defines " + NameList(functionLabels) + ".");
				else if (!declaredNames.empty())
					page.sentences.push_back("Declares " + NameList(declaredNames) + (partner.empty() ? "." : "; the code is in `" + FileName(partner) + "`."));
				else if (!partner.empty())
					page.sentences.push_back("Goes with `" + FileName(partner) + "`: the header and the source of one unit.");
				// What the file says it is, in its own opening comment, before anything counted.
				if (std::string headline = FileHeadline(root, relPath); !headline.empty())
				{
					if (headline.size() > 160)
						headline = headline.substr(0, headline.rfind(' ', 157)) + "...";
					page.sentences.insert(page.sentences.begin(), std::move(headline));
				}
				LinkFileNeighbours(module, relPath);
				facts.classes = static_cast<int>(classNames.size());
				facts.functions = functionCount;
				facts.lines = lineCount;
				for (std::size_t index = 0; index < usedBy.rows.size() && index < 3; ++index)
					facts.callers.push_back(FileName(usedBy.rows[index].name));
				NoteLastChange(relPath);
				int outside = 0;
				for (const AtlasRow& row : usedBy.rows)
					outside += RoleOf(row.name).empty() ? 1 : 0;
				if (!usedBy.rows.empty())
					page.sentences.push_back("Used by " + Plural(static_cast<int>(usedBy.rows.size()) + usedBy.hidden, "other file", "other files")
						+ (outside < static_cast<int>(usedBy.rows.size()) ? ", some of them tests or programs." : "."));
				if (!testers.empty())
					page.sentences.push_back("Exercised by " + NameList(testers) + ".");
				else if (RoleOf(relPath).empty() && ModuleRoleName(module) == "library" && functionCount > 0)
					page.sentences.push_back("No test file in the index calls into it.");
				page.sections.push_back(std::move(usedBy));
				page.sections.push_back(std::move(uses));
				page.sections.push_back(std::move(inside));
			}

			void Locate(const Definition& definition)
			{
				const std::string module = AtlasModuleOf(definition.relPath);
				page.location = { { "overview", "", "Overview", "", "", "", 0 }, ModuleRow(module), FileRow(definition.relPath) };
				page.location.back().label = FileName(definition.relPath);
				const std::string owner = OwnerOf(definition.name);
				if (!owner.empty() && !IsClassKind(definition.kind))
					if (const std::optional<Definition> ownerClass = FindDefinition(connection, repositoryId, owner); ownerClass && IsClassKind(ownerClass->kind))
						page.location.push_back(SymbolRow(owner, LastPart(owner), ""));
				page.location.push_back(SymbolRow(definition.name, LastPart(definition.name), ""));
			}

			// Every class, function and file whose name holds the words, as a list to pick from (the Atlas search):
			// exact names first, then names that start with them, then the rest; fields only on an exact name.
			void Find(const std::string& text)
			{
				std::string wanted = text;
				while (!wanted.empty() && std::isspace(static_cast<unsigned char>(wanted.back())))
					wanted.pop_back();
				page.title = "\"" + wanted + "\"";
				page.location = { ModuleRow("", "") };
				page.location.front().kind = "overview";
				page.location.front().label = "Overview";
				page.location.push_back({ "find", wanted, "Search", std::string(), std::string(), std::string(), 0 });
				if (wanted.empty())
				{
					page.error = "Type a name to search for";
					return;
				}
				std::string lower = wanted;
				std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				AtlasSection classes{ "find-classes", "Classes and structs", "", {}, 0, "" };
				AtlasSection functions{ "find-functions", "Functions and methods", "", {}, 0, "" };
				AtlasSection files{ "find-files", "Files", "", {}, 0, "" };
				AtlasSection others{ "find-other", "Fields and other names", "Only names that match exactly.", {}, 0, "" };
				constexpr int kLimit = 200;   // per kind; the page says when there were more
				Statement row = connection.Prepare("SELECT s.qualified_name, s.name, s.kind, f.rel_path, s.start_line, "
					"CASE WHEN lower(s.name) = ?2 THEN 0 WHEN lower(s.name) LIKE ?2 || '%' THEN 1 ELSE 2 END AS rank "
					"FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND instr(lower(s.name), ?2) > 0 "
					"GROUP BY s.qualified_name ORDER BY rank, length(s.name), s.qualified_name LIMIT 2000");
				row.Bind(1, repositoryId).Bind(2, lower);
				int more = 0;
				while (row.Step())
				{
					const std::string qualified = row.Text(0);
					const std::string kindOf = row.Text(2);
					const bool exact = row.Int(5) == 0;
					const int line = static_cast<int>(row.Int(4));
					AtlasSection& into = IsClassKind(kindOf) ? classes
						: kindOf == "function" || kindOf == "method" ? functions : others;
					if (&into == &others && !exact)
						continue;
					if (static_cast<int>(into.rows.size()) >= kLimit)
					{
						++more;
						continue;
					}
					into.rows.push_back(SymbolRow(qualified, qualified, kindOf + " · " + row.Text(3) + ":" + std::to_string(line), row.Text(3), line));
				}
				Statement file = connection.Prepare("SELECT rel_path FROM files WHERE repo_id = ?1 AND instr(lower(rel_path), ?2) > 0 ORDER BY length(rel_path) LIMIT ?3");
				file.Bind(1, repositoryId).Bind(2, lower).Bind(3, kLimit);
				while (file.Step())
					files.rows.push_back(FileRow(file.Text(0)));
				const int total = static_cast<int>(classes.rows.size() + functions.rows.size() + files.rows.size() + others.rows.size());
				page.subtitle = total == 0 ? "Nothing in the index has these letters in its name."
					: std::to_string(total) + (total == 1 ? " match" : " matches") + (more > 0 ? " (" + std::to_string(more) + " more: type more of the name)" : "")
						+ ". Exact names first.";
				for (AtlasSection* section : { &classes, &functions, &files, &others })
					if (!section->rows.empty())
					{
						section->title += " (" + std::to_string(section->rows.size()) + ")";
						Trim(*section, 12);
						page.sections.push_back(std::move(*section));
					}
			}

			void Symbol(const std::string& requested)
			{
				std::optional<Definition> definition = FindDefinition(connection, repositoryId, requested);
				if (!definition)
					if (const std::optional<GraphRow> located = graph.Locate(repositoryId, requested))
						definition = FindDefinition(connection, repositoryId, located->name);
				if (!definition)
				{
					page.error = "Not in the index: " + requested;
					return;
				}
				page.name = definition->name;
				page.title = definition->name;
				page.relPath = definition->relPath;
				page.line = definition->startLine;
				Locate(*definition);
				if (IsClassKind(definition->kind))
					Class(*definition);
				else if (definition->kind == "field")
					Field(*definition);
				else
					Function(*definition);
				if (definition->kind != "field")
					LinkDefinitionNeighbours(*definition);
			}

			std::vector<std::string> Related(const std::string& name, bool bases)
			{
				std::vector<std::string> found;
				Statement row = connection.Prepare(bases
					? "SELECT DISTINCT s.qualified_name FROM graph_edges e JOIN symbols s ON s.id = e.dst_id WHERE e.repo_id = ?1 AND e.type = 'INHERITS' "
					  "AND e.src_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) ORDER BY s.qualified_name"
					: "SELECT DISTINCT s.qualified_name FROM graph_edges e JOIN symbols s ON s.id = e.src_id WHERE e.repo_id = ?1 AND e.type = 'INHERITS' "
					  "AND e.dst_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) ORDER BY s.qualified_name");
				row.Bind(1, repositoryId).Bind(2, name);
				while (row.Step())
					if (row.Text(0) != name)
						found.push_back(row.Text(0));
				return found;
			}

			// Members by their qualified names, Class::x (a range on the index; ';' follows ':').
			std::vector<Definition> Members(const std::string& className)
			{
				std::vector<Definition> members;
				std::set<std::string> seen;
				Statement row = connection.Prepare("SELECT m.qualified_name, m.kind, f.rel_path, m.start_line, m.end_line, COALESCE(m.signature, ''), m.is_definition "
					"FROM symbols m JOIN files f ON f.id = m.file_id WHERE m.repo_id = ?1 AND m.qualified_name >= ?2 || '::' AND m.qualified_name < ?2 || ':;' "
					"ORDER BY m.is_definition, m.start_line");
				row.Bind(1, repositoryId).Bind(2, className);
				while (row.Step())
				{
					const std::string name = row.Text(0);
					if (name.find("::", className.size() + 2) != std::string::npos || !seen.insert(name).second)
						continue;
					members.push_back({ name, row.Text(1), row.Text(2), static_cast<int>(row.Int(3)), static_cast<int>(row.Int(4)), row.Text(5) });
				}
				return members;
			}

			bool HasDefinition(const std::string& name)
			{
				Statement row = connection.Prepare("SELECT 1 FROM symbols WHERE repo_id = ? AND qualified_name = ? AND is_definition = 1 LIMIT 1");
				row.Bind(1, repositoryId).Bind(2, name);
				return row.Step();
			}

			bool Exists(const std::string& name)
			{
				Statement row = connection.Prepare("SELECT 1 FROM symbols WHERE repo_id = ? AND qualified_name = ? LIMIT 1");
				row.Bind(1, repositoryId).Bind(2, name);
				return row.Step();
			}

			void Class(const Definition& definition)
			{
				const std::string& name = definition.name;
				page.kind = "class";
				page.subtitle = definition.kind + " · " + definition.relPath + ":" + std::to_string(definition.startLine);
				// The author's words come first; the family and the grid below already say what the structure would.
				if (const SymbolDescription described = DescribeSymbol(database, repositoryId, root, name, minConfidence); described.source == "comment")
					page.sentences.push_back(described.text);
				// A thread note from the author's own words: the class's comment, or a method's, that speaks of threads or locks.
				// Used when the index itself finds no thread hand-over below.
				std::string commentThreadNote;
				{
					const auto threadSentence = [](const std::string& text)
					{
						static const char* const kWords[] = { "thread", "mutex", "atomic", "lock", "concurrent", "race" };
						std::string lower = text;
						std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
						for (const char* word : kWords)
							if (const std::size_t at = lower.find(word); at != std::string::npos)
							{
								const std::size_t begin = text.rfind('.', at) == std::string::npos ? 0 : text.rfind('.', at) + 1;
								const std::size_t end = (std::min)(text.find('.', at), text.size());
								std::string sentence = text.substr(begin, end - begin);
								while (!sentence.empty() && sentence.front() == ' ')
									sentence.erase(sentence.begin());
								return sentence;
							}
						return std::string();
					};
					std::string found;
					std::string where;
					if (const SymbolDescription own = DescribeSymbol(database, repositoryId, root, name, minConfidence); own.source == "comment")
						found = threadSentence(own.text);
					const std::vector<Definition> threadMembers = Members(name);
					for (std::size_t index = 0; found.empty() && index < threadMembers.size() && index < 20; ++index)
						if (const SymbolDescription member = DescribeSymbol(database, repositoryId, root, threadMembers[index].name, minConfidence); member.source == "comment")
						{
							found = threadSentence(member.text);
							where = LastPart(threadMembers[index].name);
						}
					if (!found.empty())
						commentThreadNote = found + (where.empty() ? "" : " (comment on " + where + ")") + ".";
				}

				// The family: bases above, derived classes below, a few steps each way.
				std::vector<std::string> ancestors;
				for (std::string current = name; ancestors.size() < 4;)
				{
					const std::vector<std::string> bases = Related(current, true);
					if (bases.empty())
						break;
					ancestors.push_back(bases.front());
					current = bases.front();
				}
				for (std::size_t index = ancestors.size(); index-- > 0;)
					page.family.push_back({ ancestors[index], -static_cast<int>(index) - 1 });
				page.family.push_back({ name, 0 });
				std::vector<std::pair<std::string, std::string>> descendants;   // class, its parent
				std::set<std::string> seenInFamily = { name };   // a class declared in two places, or reached twice, shows once
				std::function<void(const std::string&, int)> down = [&](const std::string& parent, int depth)
				{
					if (depth > 3 || descendants.size() >= 24)
						return;
					for (const std::string& child : Related(parent, false))
					{
						if (!seenInFamily.insert(child).second)
							continue;
						descendants.emplace_back(child, parent);
						page.family.push_back({ child, depth });
						down(child, depth + 1);
					}
				};
				down(name, 1);
				if (page.family.size() == 1)
					page.family.clear();   // no family: nothing to draw

				const std::vector<std::string> directBases = Related(name, true);
				std::vector<std::string> direct;
				std::vector<std::string> further;
				for (const auto& [child, parent] : descendants)
					(parent == name ? direct : further).push_back(child);
				std::vector<std::string> everyone;
				for (const AtlasFamilyEntry& entry : page.family)
					everyone.push_back(entry.name);
				const auto shortNames = [&everyone](std::vector<std::string> names)
				{
					for (std::string& each : names)
						each = DistinctShortName(each, everyone);
					return names;
				};
				std::string story = directBases.empty() ? "It has no base class." : "Derived from " + NameList(shortNames(directBases)) + ".";
				if (!direct.empty())
					story += " " + NameList(shortNames(direct)) + (direct.size() == 1 ? " builds" : " build") + " on it directly";
				if (!further.empty())
					story += ", and " + Plural(static_cast<int>(further.size()), "more class builds", "more classes build") + " on those";
				if (!direct.empty())
					story += ".";
				page.sentences.push_back(story);

				// What each derived class does differently: the base's methods that a derived class defines again.
				const std::vector<Definition> members = Members(name);
				if (!descendants.empty())
				{
					page.grid.columns.push_back("Method");
					page.grid.columns.push_back(LastPart(name));
					const std::size_t shownColumns = (std::min)(descendants.size(), std::size_t(6));
					for (std::size_t index = 0; index < shownColumns; ++index)
						page.grid.columns.push_back(DistinctShortName(descendants[index].first, everyone));
					for (const Definition& member : members)
					{
						const std::string method = LastPart(member.name);
						if ((member.kind != "method" && member.kind != "function") || method == LastPart(name) || method.rfind('~', 0) == 0)
							continue;
						std::vector<std::string> cells = { method, HasDefinition(member.name) ? "default" : "must override" };
						bool anyOwn = false;
						for (std::size_t index = 0; index < shownColumns; ++index)
						{
							const bool own = Exists(descendants[index].first + "::" + method);
							anyOwn = anyOwn || own;
							cells.push_back(own ? "own" : "-");
						}
						if (anyOwn || cells[1] == "must override")
							page.grid.rows.push_back(std::move(cells));
					}
					page.grid.note = "own: the class defines it again; -: it uses the one above it.";
					if (page.grid.rows.empty())
						page.grid = {};
				}

				// Who uses it: callers of its methods outside the family, grouped by their class.
				std::set<std::string> family = { name };
				for (const auto& [child, parent] : descendants)
					family.insert(child);
				std::map<std::string, std::pair<std::set<std::string>, bool>> users;   // user -> methods called, on another thread
				std::set<std::string> tests;
				Statement row = connection.Prepare("SELECT caller.qualified_name, callee.qualified_name, COALESCE(e.resolution, ''), f.rel_path FROM graph_edges e "
					"JOIN symbols callee ON callee.id = e.dst_id JOIN symbols caller ON caller.id = e.src_id JOIN files f ON f.id = caller.file_id "
					"WHERE e.repo_id = ?1 AND e.type = 'CALLS' "
					"AND e.confidence >= ?3 AND callee.qualified_name >= ?2 || '::' AND callee.qualified_name < ?2 || ':;'");
				row.Bind(1, repositoryId).Bind(2, name).Bind(3, minConfidence);
				std::set<std::string> handedOver;
				std::set<std::string> woken;
				while (row.Step())
				{
					const std::string caller = row.Text(0);
					const std::string callerOwner = OwnerOf(caller);
					const std::string resolution = row.Text(2);
					const bool thread = resolution == "hands_over" || resolution == "wakes";
					if (resolution == "hands_over")
						handedOver.insert(LastPart(row.Text(1)));
					else if (resolution == "wakes")
						woken.insert(LastPart(row.Text(1)));
					if (family.count(callerOwner) > 0 || caller == name)
						continue;
					if (RoleOf(row.Text(3)) == "test")
					{
						tests.insert(caller);
						continue;
					}
					auto& entry = users[callerOwner.empty() ? caller : callerOwner];
					entry.first.insert(LastPart(row.Text(1)));
					entry.second = entry.second || thread;
				}
				AtlasSection usedBy{ "used_by", "Who uses it", "", {}, 0, "" };
				std::vector<std::pair<int, std::string>> ranked;
				for (const auto& [user, methods] : users)
					ranked.emplace_back(-static_cast<int>(methods.first.size()), user);
				std::sort(ranked.begin(), ranked.end());
				for (const auto& [count, user] : ranked)
				{
					std::vector<std::string> methods(users[user].first.begin(), users[user].first.end());
					std::string detail = "calls ";
					for (std::size_t index = 0; index < methods.size() && index < 3; ++index)
						detail += (index > 0 ? ", " : "") + methods[index];
					if (methods.size() > 3)
						detail += " and " + std::to_string(methods.size() - 3) + " more";
					AtlasRow entry = SymbolRow(user, user, detail);
					if (users[user].second)
						entry.tone = "thread";
					usedBy.rows.push_back(std::move(entry));
				}
				usedBy.note = usedBy.rows.empty() && tests.empty() ? "Nothing outside its family calls it." : "";
				Trim(usedBy);
				if (!tests.empty())
					usedBy.rows.push_back({ "", "", "Tests", Plural(static_cast<int>(tests.size()), "test uses", "tests use") + " it", "", "", 0 });
				page.sections.push_back(std::move(usedBy));
				if (!handedOver.empty() || !woken.empty())
				{
					std::string text;
					if (!handedOver.empty())
						text += NameList(std::vector<std::string>(handedOver.begin(), handedOver.end())) + (handedOver.size() == 1 ? " runs" : " run") + " on its own thread";
					if (!woken.empty())
						text += (text.empty() ? "" : "; ") + NameList(std::vector<std::string>(woken.begin(), woken.end())) + (woken.size() == 1 ? " waits" : " wait") + " until another thread wakes it";
					page.banners.push_back({ "thread", "Thread", text + ". Data they share with the calling thread needs a lock or an atomic." });
				}
				else if (!commentThreadNote.empty())
					page.banners.push_back({ "thread", "Thread", commentThreadNote });

				// Methods only: variables and objects show on the page of a function that uses them, not as lists elsewhere.
				AtlasSection methods{ "methods", "Methods", "", {}, 0, "" };
				for (const Definition& member : members)
				{
					if (member.kind == "method" || member.kind == "function")
						methods.rows.push_back(SymbolRow(member.name, LastPart(member.name), member.signature, member.relPath, member.startLine));
				}
				Trim(methods, 12);
				if (!methods.rows.empty())
					page.sections.push_back(std::move(methods));
				else
				{
					// No methods in the index: say what it holds instead of leaving the page at "no base class".
					std::vector<std::string> dataNames;
					for (const Definition& member : members)
						if (member.kind != "method" && member.kind != "function")
							dataNames.push_back(LastPart(member.name));
					page.sentences.push_back(dataNames.empty() ? std::string("No methods or members in the index: it may be only a declaration or an alias.")
						: "No methods in the index; it holds the data " + NameList(dataNames) + ".");
				}
			}

			void Function(const Definition& definition)
			{
				page.kind = "function";
				const int lines = definition.endLine - definition.startLine + 1;
				page.subtitle = definition.relPath + ":" + std::to_string(definition.startLine) + " · " + Plural(lines, "line", "lines")
					+ (definition.signature.empty() ? "" : " · " + definition.signature);
				const std::vector<std::string> fileLines = ReadLines(root, definition.relPath);
				const int last = (std::min)(definition.endLine, definition.startLine + 399);
				page.codeFirstLine = definition.startLine;
				for (int line = definition.startLine; line <= last && line <= static_cast<int>(fileLines.size()); ++line)
					page.code.push_back(fileLines[static_cast<std::size_t>(line) - 1]);
				page.codeCut = last < definition.endLine;

				// What it does first, in one line: the author's comment, or what it calls and changes.
				if (const SymbolDescription described = DescribeSymbol(database, repositoryId, root, definition.name, minConfidence); !described.text.empty() && !SentenceRepeatsName(described.text, definition.name))
					page.sentences.push_back(described.text);
				// Who calls it, and whether any of them starts it on another thread.
				const std::vector<GraphRow> callers = graph.CallersOf(repositoryId, definition.name, 30);
				std::vector<std::string> callerNames;
				std::vector<std::string> starters;
				for (const GraphRow& caller : callers)
				{
					callerNames.push_back(LastPart(OwnerOf(caller.name)).empty() ? caller.name : LastPart(OwnerOf(caller.name)) + "::" + LastPart(caller.name));
					if (caller.detail == "hands_over" || caller.detail == "wakes")
						starters.push_back(callerNames.back() + (caller.detail == "wakes" ? " wakes it" : " starts it"));
				}
				facts.lines = lines;
				for (std::size_t index = 0; index < callerNames.size() && index < 3; ++index)
					facts.callers.push_back(callerNames[index]);
				NoteLastChange(definition.relPath);
				if (callers.empty())
				{
					page.sentences.push_back("Nothing in the index calls it.");
					facts.callers.clear();
					if (const std::string known = HonestLine(facts); !known.empty())
						page.sentences.push_back(known);   // its size and last change, so the page says more than that
				}
				else
					page.sentences.push_back("Called by " + NameList(callerNames) + ".");
				if (!starters.empty())
				{
					std::string text = "It runs on its own thread: ";
					for (std::size_t index = 0; index < starters.size() && index < 3; ++index)
						text += (index > 0 ? "; " : "") + starters[index];
					page.banners.push_back({ "thread", "Thread", text + "." });
				}

				// What it can run, in the order the code calls it; the overrides of one call share a row.
				AtlasSection runs{ "runs", "What it can run", "", {}, 0, "" };
				Statement row = connection.Prepare("SELECT callee.qualified_name, f.rel_path, callee.start_line, COALESCE(e.resolution, ''), e.line FROM graph_edges e "
					"JOIN symbols callee ON callee.id = e.dst_id JOIN files f ON f.id = callee.file_id WHERE e.repo_id = ?1 AND e.type = 'CALLS' AND e.confidence >= ?3 "
					"AND e.src_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) GROUP BY callee.id, e.line ORDER BY e.line, e.resolution = 'virtual_override'");
				row.Bind(1, repositoryId).Bind(2, definition.name).Bind(3, minConfidence);
				std::map<std::string, std::size_t> rowOf;   // short name -> its row
				std::map<std::size_t, std::vector<std::string>> variants;
				while (row.Step())
				{
					const std::string callee = row.Text(0);
					const std::string shortName = LastPart(callee);
					const std::string resolution = row.Text(3);
					if (const auto known = rowOf.find(shortName); known != rowOf.end())
					{
						if (resolution == "virtual_override")
							variants[known->second].push_back(LastPart(OwnerOf(callee)));
						continue;
					}
					std::string label = LastPart(OwnerOf(callee)).empty() ? callee : LastPart(OwnerOf(callee)) + "::" + shortName;
					AtlasRow entry = SymbolRow(callee, label, LinkLabel(resolution), row.Text(1), static_cast<int>(row.Int(2)));
					if (resolution == "hands_over" || resolution == "wakes")
					{
						entry.tone = "thread";
						entry.detail = resolution == "wakes" ? "wakes another thread" : "runs it on another thread";
					}
					rowOf[shortName] = runs.rows.size();
					runs.rows.push_back(std::move(entry));
				}
				for (const auto& [index, owners] : variants)
				{
					std::string detail = "or the version of ";
					for (std::size_t variant = 0; variant < owners.size() && variant < 3; ++variant)
						detail += (variant > 0 ? ", " : "") + owners[variant];
					if (owners.size() > 3)
						detail += " and " + std::to_string(owners.size() - 3) + " more";
					runs.rows[index].detail = detail + ", by object";
				}
				// Each call says what it does in a few words: the author's comment, else what the index knows of it.
				for (std::size_t index = 0; index < runs.rows.size() && index < 12; ++index)
				{
					AtlasRow& entry = runs.rows[index];
					if (entry.tone == "thread" || entry.detail.rfind("or the version of ", 0) == 0)
						continue;
					std::string said = DescribeSymbol(database, repositoryId, root, entry.name, minConfidence).text;
					said = said.substr(0, said.find_first_of(".\n"));
					std::erase(said, '`');
					// "Path str" for path_str says nothing: a sentence that is only the name again is left out.
					std::string sayLetters;
					std::string nameLetters;
					for (const char ch : said)
						if (std::isalnum(static_cast<unsigned char>(ch)))
							sayLetters += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
					for (const char ch : LastPart(entry.name))
						if (std::isalnum(static_cast<unsigned char>(ch)))
							nameLetters += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
					if (sayLetters == nameLetters)
						said.clear();
					if (said.size() > 90)
						said = said.substr(0, 87) + "...";
					if (!said.empty())
						entry.detail = entry.detail.empty() ? said : entry.detail + " · " + said;
				}
				runs.note = runs.rows.empty() ? "It calls nothing in the index." : "";
				Trim(runs, 12);
				page.sections.push_back(std::move(runs));

				AtlasSection data{ "data", "Data it touches", "", {}, 0, "" };
				for (const GraphRow& member : graph.MembersUsedBy(repositoryId, definition.name, 50))
					data.rows.push_back(SymbolRow(member.name, LastPart(OwnerOf(member.name)) + "::" + LastPart(member.name), member.detail, member.relPath, member.line));
				Trim(data);
				if (!data.rows.empty())
					page.sections.push_back(std::move(data));

				Uses(callers, fileLines, definition.relPath);
			}

			void Field(const Definition& definition)
			{
				page.kind = "field";
				page.subtitle = "data member · " + definition.relPath + ":" + std::to_string(definition.startLine)
					+ (definition.signature.empty() ? "" : " · " + definition.signature);
				const std::vector<GraphRow> users = graph.UsersOf(repositoryId, definition.name, 30);
				std::vector<std::string> writers;
				std::vector<std::string> readers;
				for (const GraphRow& user : users)
					(user.detail == "writes" ? writers : readers).push_back(LastPart(OwnerOf(user.name)) + "::" + LastPart(user.name));
				if (users.empty())
					page.sentences.push_back("No reads or writes found in the index. Uses through a lock, an atomic or a pointer may not show.");
				else
					page.sentences.push_back((writers.empty() ? std::string("Nothing writes it") : "Written by " + NameList(writers))
						+ (readers.empty() ? "." : "; read by " + NameList(readers) + "."));
				Uses(users, {}, std::string());
			}

			// Each caller or user with the lines around the call.
			void Uses(const std::vector<GraphRow>& rows, const std::vector<std::string>&, const std::string&)
			{
				std::map<std::string, std::vector<std::string>> files;
				for (const GraphRow& row : rows)
				{
					auto found = files.find(row.relPath);
					if (found == files.end())
						found = files.emplace(row.relPath, ReadLines(root, row.relPath)).first;
					AtlasUse use{ row.name, row.relPath, row.line, LinkLabel(row.detail), (std::max)(row.line - 2, 1), {} };
					for (int line = use.firstLine; line <= row.line + 2 && line <= static_cast<int>(found->second.size()); ++line)
						use.lines.push_back(found->second[static_cast<std::size_t>(line) - 1]);
					page.uses.push_back(std::move(use));
				}
			}

			Database& database;
			Connection& connection;
			const std::string& repositoryId;
			std::filesystem::path root;
			double minConfidence;
			bool withHistory = true;
			GraphQueries graph;
			AtlasHonestFacts facts;   // what the index knows of the page's subject, for the honest line
			AtlasPage page;
		};

		Json RowToJson(const AtlasRow& row)
		{
			return { { "kind", row.kind }, { "name", row.name }, { "label", row.label }, { "detail", row.detail }, { "tone", row.tone },
				{ "rel_path", row.relPath }, { "line", row.line }, { "meta", row.meta }, { "extra", row.extra } };
		}

		AtlasRow RowFromJson(const Json& json)
		{
			return { json.value("kind", ""), json.value("name", ""), json.value("label", ""), json.value("detail", ""), json.value("tone", ""),
				json.value("rel_path", ""), json.value("line", 0), json.value("meta", ""), json.value("extra", "") };
		}
	}

	AtlasPage ReadAtlasPage(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& kind, const std::string& name, double minConfidence, bool withHistory)
	{
		Builder builder(database, repositoryId, root, minConfidence, withHistory);
		return builder.Read(kind, name);
	}

	std::string DistinctShortName(const std::string& name, const std::vector<std::string>& among)
	{
		const std::string last = LastPart(name);
		const bool shared = std::any_of(among.begin(), among.end(), [&](const std::string& other) { return other != name && LastPart(other) == last; });
		if (!shared)
			return last;
		const std::string owner = LastPart(OwnerOf(name));
		return (owner.empty() ? name : owner + "::" + last);
	}

	Json AtlasPageToJson(const AtlasPage& page)
	{
		Json location = Json::array();
		for (const AtlasRow& row : page.location)
			location.push_back(RowToJson(row));
		Json banners = Json::array();
		for (const AtlasBanner& banner : page.banners)
			banners.push_back({ { "tone", banner.tone }, { "label", banner.label }, { "text", banner.text } });
		Json layers = Json::array();
		for (const AtlasLayer& layer : page.layers)
			layers.push_back({ { "label", layer.label }, { "modules", layer.modules } });
		Json family = Json::array();
		for (const AtlasFamilyEntry& entry : page.family)
			family.push_back({ { "name", entry.name }, { "depth", entry.depth } });
		Json sections = Json::array();
		for (const AtlasSection& section : page.sections)
		{
			Json rows = Json::array();
			for (const AtlasRow& row : section.rows)
				rows.push_back(RowToJson(row));
			sections.push_back({ { "id", section.id }, { "title", section.title }, { "note", section.note }, { "rows", rows },
				{ "hidden", section.hidden }, { "hidden_note", section.hiddenNote }, { "shown", section.shown } });
		}
		Json uses = Json::array();
		for (const AtlasUse& use : page.uses)
			uses.push_back({ { "user", use.user }, { "rel_path", use.relPath }, { "line", use.line }, { "how", use.how },
				{ "first_line", use.firstLine }, { "lines", use.lines } });
		Json json = { { "kind", page.kind }, { "name", page.name }, { "title", page.title }, { "subtitle", page.subtitle }, { "location", location },
			{ "sentences", page.sentences }, { "banners", banners }, { "layers", layers }, { "layers_note", page.layersNote }, { "family", family },
			{ "grid", { { "columns", page.grid.columns }, { "rows", page.grid.rows }, { "note", page.grid.note } } }, { "sections", sections },
			{ "rel_path", page.relPath }, { "line", page.line }, { "code_first_line", page.codeFirstLine }, { "code", page.code },
			{ "code_cut", page.codeCut }, { "uses", uses }, { "quiet", page.quiet }, { "error", page.error } };
		const std::pair<const char*, const AtlasRow*> trail[] = { { "up", &page.up }, { "previous", &page.previous }, { "next", &page.next } };
		for (const auto& [key, row] : trail)
			if (!row->kind.empty())
				json[key] = RowToJson(*row);
		if (!page.moduleMap.empty())
		{
			Json tiles = Json::array();
			for (const AtlasModuleTile& tile : page.moduleMap)
				tiles.push_back({ { "module", tile.module }, { "files", tile.files }, { "classes", tile.classes }, { "changes", tile.changes },
					{ "role", tile.role }, { "key_classes", tile.keyClasses } });
			json["module_map"] = std::move(tiles);
		}
		if (page.symbols > 0 || !page.languageMix.empty())
		{
			Json mix = Json::array();
			for (const auto& [group, files] : page.languageMix)
				mix.push_back({ { "group", group }, { "files", files } });
			json["symbols"] = page.symbols;
			json["language_mix"] = std::move(mix);
		}
		if (page.history.commits > 0 || !page.history.recent.empty())
		{
			Json recent = Json::array();
			for (const AtlasCommit& commit : page.history.recent)
				recent.push_back({ { "hash", commit.hash }, { "subject", commit.subject }, { "when", commit.when }, { "files", commit.files },
					{ "files_total", commit.filesTotal } });
			Json hot = Json::array();
			for (std::size_t index = 0; index < page.history.hotFiles.size(); ++index)
				hot.push_back({ { "path", page.history.hotFiles[index].first }, { "changes", page.history.hotFiles[index].second },
					{ "lines", index < page.history.hotLines.size() ? page.history.hotLines[index] : 0 } });
			json["history"] = { { "commits", page.history.commits }, { "capped", page.history.capped }, { "last_30_days", page.history.lastThirtyDays }, { "weekly", page.history.weekly },
				{ "hot_files", hot }, { "recent", recent } };
		}
		return json;
	}

	AtlasPage AtlasPageFromJson(const Json& json)
	{
		AtlasPage page;
		page.kind = json.value("kind", "");
		page.name = json.value("name", "");
		page.title = json.value("title", "");
		page.subtitle = json.value("subtitle", "");
		for (const Json& row : json.value("location", Json::array()))
			page.location.push_back(RowFromJson(row));
		page.sentences = json.value("sentences", std::vector<std::string>());
		for (const Json& banner : json.value("banners", Json::array()))
			page.banners.push_back({ banner.value("tone", ""), banner.value("label", ""), banner.value("text", "") });
		for (const Json& layer : json.value("layers", Json::array()))
			page.layers.push_back({ layer.value("label", ""), layer.value("modules", std::vector<std::string>()) });
		page.layersNote = json.value("layers_note", "");
		for (const Json& entry : json.value("family", Json::array()))
			page.family.push_back({ entry.value("name", ""), entry.value("depth", 0) });
		const Json grid = json.value("grid", Json::object());
		page.grid.columns = grid.value("columns", std::vector<std::string>());
		page.grid.rows = grid.value("rows", std::vector<std::vector<std::string>>());
		page.grid.note = grid.value("note", "");
		for (const Json& section : json.value("sections", Json::array()))
		{
			AtlasSection read{ section.value("id", ""), section.value("title", ""), section.value("note", ""), {}, section.value("hidden", 0),
				section.value("hidden_note", ""), section.value("shown", -1) };
			for (const Json& row : section.value("rows", Json::array()))
				read.rows.push_back(RowFromJson(row));
			page.sections.push_back(std::move(read));
		}
		page.relPath = json.value("rel_path", "");
		page.line = json.value("line", 0);
		page.codeFirstLine = json.value("code_first_line", 0);
		page.code = json.value("code", std::vector<std::string>());
		page.codeCut = json.value("code_cut", false);
		for (const Json& use : json.value("uses", Json::array()))
			page.uses.push_back({ use.value("user", ""), use.value("rel_path", ""), use.value("line", 0), use.value("how", ""),
				use.value("first_line", 0), use.value("lines", std::vector<std::string>()) });
		page.error = json.value("error", "");
		page.quiet = json.value("quiet", std::vector<std::string>());
		const std::pair<const char*, AtlasRow*> trail[] = { { "up", &page.up }, { "previous", &page.previous }, { "next", &page.next } };
		for (const auto& [key, row] : trail)
			if (json.contains(key))
				*row = RowFromJson(json[key]);
		page.symbols = json.value("symbols", 0);
		for (const Json& entry : json.value("language_mix", Json::array()))
			page.languageMix.emplace_back(entry.value("group", ""), entry.value("files", 0));
		for (const Json& tile : json.value("module_map", Json::array()))
			page.moduleMap.push_back({ tile.value("module", ""), tile.value("files", 0), tile.value("classes", 0), tile.value("changes", 0),
				tile.value("role", ""), tile.value("key_classes", std::vector<std::string>()) });
		if (const Json history = json.value("history", Json::object()); history.is_object() && !history.empty())
		{
			page.history.commits = history.value("commits", 0);
			page.history.capped = history.value("capped", false);
			page.history.lastThirtyDays = history.value("last_30_days", 0);
			page.history.weekly = history.value("weekly", std::vector<int>());
			for (const Json& hot : history.value("hot_files", Json::array()))
			{
				page.history.hotFiles.emplace_back(hot.value("path", ""), hot.value("changes", 0));
				page.history.hotLines.push_back(hot.value("lines", 0));
			}
			for (const Json& commit : history.value("recent", Json::array()))
				page.history.recent.push_back({ commit.value("hash", ""), commit.value("subject", ""), commit.value("when", ""),
					commit.value("files", std::vector<std::string>()), commit.value("files_total", 0) });
		}
		return page;
	}

	std::string RepositoryAbout(Database& database, const std::string& repositoryId, const std::filesystem::path& root)
	{
		const AtlasPage overview = ReadAtlasPage(database, repositoryId, root, "overview", "", 0.5);
		if (!overview.error.empty())
			return {};
		std::string about = "**" + overview.title + "**" + (overview.subtitle.empty() ? std::string() : " (" + overview.subtitle + ")");
		for (std::size_t index = 0; index < overview.sentences.size() && index < 4; ++index)
			about += (index == 0 ? "\n\n" : " ") + overview.sentences[index];
		return about;
	}
}
