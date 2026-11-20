#include "RedSquirrelFileMap.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "RedSquirrelDescriber.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	namespace
	{

		std::string LastPart(const std::string& name)
		{
			const std::size_t split = name.rfind("::");
			return split == std::string::npos ? name : name.substr(split + 2);
		}

		std::string FileName(const std::string& relPath)
		{
			const std::size_t slash = relPath.rfind('/');
			return slash == std::string::npos ? relPath : relPath.substr(slash + 1);
		}

		bool IsTestPath(const std::string& relPath)
		{
			return relPath.rfind("tests/", 0) == 0 || relPath.rfind("test/", 0) == 0 || relPath.find("/tests/") != std::string::npos
				|| relPath.find("/test/") != std::string::npos || FileName(relPath).rfind("test", 0) == 0;
		}

		// "ggml_backend_dev_by_type" and "DevByType" both give dev, by, type (lower case).
		std::vector<std::string> Words(const std::string& name)
		{
			std::vector<std::string> words;
			std::string word;
			for (std::size_t index = 0; index < name.size(); ++index)
			{
				const char letter = name[index];
				if (!std::isalnum(static_cast<unsigned char>(letter)))
				{
					if (!word.empty())
						words.push_back(word);
					word.clear();
					continue;
				}
				if (std::isupper(static_cast<unsigned char>(letter)) && !word.empty()
					&& std::islower(static_cast<unsigned char>(name[index - 1])))
				{
					words.push_back(word);
					word.clear();
				}
				word += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			}
			if (!word.empty())
				words.push_back(word);
			return words;
		}

		struct Graph
		{
			std::vector<std::string> functions;                         // in the order they are written
			std::vector<int> lines;
			std::vector<std::string> signatures;
			std::unordered_map<std::string, std::size_t> indexOf;
			std::vector<std::set<std::size_t>> callees;                 // inside the file
			std::vector<std::set<std::size_t>> callers;                 // inside the file
			std::vector<std::map<std::string, int>> callersOutside;     // short caller name -> calls
			std::vector<std::set<std::string>> callerFiles;
			std::vector<int> callsOutside;                              // distinct functions elsewhere
			std::vector<std::string> startedBy;                         // hands_over or wakes into it
			std::vector<bool> handsOver;                                // hands work to another thread
		};

		Graph ReadGraph(Connection& connection, const std::string& repositoryId, const std::string& relPath, double minConfidence)
		{
			Graph graph;
			{
				Statement row = connection.Prepare("SELECT s.qualified_name, s.end_line - s.start_line + 1, COALESCE(s.signature, '') FROM symbols s "
					"JOIN files f ON f.id = s.file_id WHERE f.repo_id = ?1 AND f.rel_path = ?2 AND s.kind IN ('function', 'method') "
					"ORDER BY s.start_line");
				row.Bind(1, repositoryId).Bind(2, relPath);
				while (row.Step())
				{
					const auto known = graph.indexOf.find(row.Text(0));
					if (known != graph.indexOf.end())
					{
						// A declaration and its definition in one file: the definition's size counts.
						graph.lines[known->second] = (std::max)(graph.lines[known->second], static_cast<int>(row.Int(1)));
						continue;
					}
					graph.indexOf.emplace(row.Text(0), graph.functions.size());
					graph.functions.push_back(row.Text(0));
					graph.lines.push_back(static_cast<int>(row.Int(1)));
					graph.signatures.push_back(row.Text(2));
				}
			}
			const std::size_t count = graph.functions.size();
			graph.callees.resize(count);
			graph.callers.resize(count);
			graph.callersOutside.resize(count);
			graph.callerFiles.resize(count);
			graph.callsOutside.resize(count, 0);
			graph.startedBy.resize(count);
			graph.handsOver.resize(count, false);
			const std::string ofThisFile = "(SELECT s.qualified_name FROM symbols s JOIN files f ON f.id = s.file_id WHERE f.repo_id = ?1 "
				"AND f.rel_path = ?2 AND s.kind IN ('function', 'method'))";
			{
				Statement row = connection.Prepare("SELECT own.qualified_name, other.qualified_name, COALESCE(e.resolution, '') FROM symbols own "
					"CROSS JOIN graph_edges e ON e.src_id = own.id JOIN symbols other ON other.id = e.dst_id "
					"WHERE own.repo_id = ?1 AND own.qualified_name IN " + ofThisFile + " AND e.repo_id = ?1 AND e.type = 'CALLS' AND e.confidence >= ?3");
				row.Bind(1, repositoryId).Bind(2, relPath).Bind(3, minConfidence);
				std::set<std::pair<std::size_t, std::string>> outside;
				while (row.Step())
				{
					const std::size_t from = graph.indexOf.at(row.Text(0));
					const std::string callee = row.Text(1);
					const std::string resolution = row.Text(2);
					if (resolution == "hands_over" || resolution == "wakes")
						graph.handsOver[from] = true;
					if (const auto inside = graph.indexOf.find(callee); inside != graph.indexOf.end())
					{
						if (inside->second == from)
							continue;
						graph.callees[from].insert(inside->second);
						graph.callers[inside->second].insert(from);
						if ((resolution == "hands_over" || resolution == "wakes") && graph.startedBy[inside->second].empty())
							graph.startedBy[inside->second] = LastPart(graph.functions[from]);
					}
					else if (outside.insert({ from, callee }).second)
						++graph.callsOutside[from];
				}
			}
			{
				Statement row = connection.Prepare("SELECT own.qualified_name, other.qualified_name, of.rel_path, COALESCE(e.resolution, '') FROM symbols own "
					"CROSS JOIN graph_edges e ON e.dst_id = own.id JOIN symbols other ON other.id = e.src_id JOIN files of ON of.id = other.file_id "
					"WHERE own.repo_id = ?1 AND own.qualified_name IN " + ofThisFile + " AND e.repo_id = ?1 AND e.type = 'CALLS' AND e.confidence >= ?3");
				row.Bind(1, repositoryId).Bind(2, relPath).Bind(3, minConfidence);
				while (row.Step())
				{
					const std::string caller = row.Text(1);
					if (graph.indexOf.count(caller) > 0)
						continue;
					const std::size_t to = graph.indexOf.at(row.Text(0));
					++graph.callersOutside[to][LastPart(caller)];
					graph.callerFiles[to].insert(row.Text(2));
					const std::string resolution = row.Text(3);
					if ((resolution == "hands_over" || resolution == "wakes") && graph.startedBy[to].empty())
						graph.startedBy[to] = LastPart(caller);
				}
			}
			return graph;
		}

		bool HasWord(const std::vector<std::string>& words, std::initializer_list<const char*> wanted)
		{
			for (const std::string& word : words)
				for (const char* each : wanted)
					if (word == each)
						return true;
			return false;
		}

		// "llama_context and 5 more"
		std::string Some(const std::vector<std::string>& names)
		{
			std::string text;
			for (std::size_t index = 0; index < names.size() && index < 2; ++index)
				text += (index == 0 ? "" : names.size() == 2 ? " and " : ", ") + names[index];
			if (names.size() > 2)
				text += " and " + std::to_string(names.size() - 2) + " more";
			return text;
		}

		std::string Shortened(std::string text, std::size_t most)
		{
			text.erase(std::remove(text.begin(), text.end(), '`'), text.end());
			if (text.size() > most)
			{
				std::size_t cut = most - 3;
				while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
					--cut;   // never in the middle of a UTF-8 character
				text = text.substr(0, cut) + "...";
			}
			return text;
		}
	}

	FileMap BuildFileMap(Database& database, const std::string& repositoryId, const std::filesystem::path& root, const std::string& relPath,
		double minConfidence, const std::vector<SymbolDescription>& described)
	{
		const Graph graph = ReadGraph(database.ForThisThread(), repositoryId, relPath, minConfidence);
		const std::size_t count = graph.functions.size();
		FileMap map;
		map.functions = static_cast<int>(count);
		map.headline = FileHeadline(root, relPath);
		{
			std::set<std::string> callingFunctions;
			std::set<std::string> callingFiles;
			for (std::size_t index = 0; index < count; ++index)
			{
				for (const auto& [caller, calls] : graph.callersOutside[index])
					callingFunctions.insert(caller);
				callingFiles.insert(graph.callerFiles[index].begin(), graph.callerFiles[index].end());
			}
			map.callingFunctions = static_cast<int>(callingFunctions.size());
			map.callingFiles = static_cast<int>(callingFiles.size());
		}
		std::unordered_map<std::string, std::string> comments;
		for (const SymbolDescription& description : described)
			if (description.source == "comment" && comments.count(description.qualifiedName) == 0)
				comments[description.qualifiedName] = description.text;

		// Each function's role, from its name and its place in the calls.
		std::vector<std::string> roleOf(count);
		for (std::size_t index = 0; index < count; ++index)
		{
			const std::string& name = graph.functions[index];
			const std::string shortName = LastPart(name);
			const std::string owner = LastPart(name.substr(0, name.size() - (std::min)(name.size(), shortName.size() + 2)));
			const std::vector<std::string> words = Words(shortName);
			const std::string& signature = graph.signatures[index];
			const bool returnsBool = signature.rfind("bool ", 0) == 0 || signature.find(" bool ") != std::string::npos
				|| signature.rfind("static bool", 0) == 0;
			const bool entry = !graph.callersOutside[index].empty();
			const bool few = graph.lines[index] <= kSmallFunctionLines;
			if (!graph.startedBy[index].empty())
				roleOf[index] = "thread";
			else if ((!owner.empty() && shortName == owner) || shortName.rfind('~', 0) == 0
				|| HasWord(words, { "init", "initialize", "setup", "create", "destroy", "free", "release", "load", "unload", "open", "close",
					"shutdown", "register", "unregister", "alloc", "allocate", "deinit", "cleanup", "reset", "construct", "teardown" }))
				roleOf[index] = "setup";
			else if (HasWord(words, { "print", "dump", "debug", "trace", "log", "describe" }))
				roleOf[index] = "debug";
			else if (HasWord(words, { "is", "has", "can", "check", "validate", "verify", "supports", "should", "needs", "valid", "equals" })
				|| (returnsBool && few && graph.callees[index].empty() && graph.callsOutside[index] == 0))
				roleOf[index] = "check";
			else if (few && graph.callees[index].empty() && graph.callsOutside[index] <= 1)
				roleOf[index] = "small";
			else if (entry || graph.callers[index].empty())
				roleOf[index] = "main";
			else
				roleOf[index] = "helper";
		}

		const auto rowFor = [&](std::size_t index, int depth)
		{
			FileMapRow row;
			row.name = graph.functions[index];
			row.depth = depth;
			row.thread = roleOf[index] == "thread" || graph.handsOver[index];
			row.callers = static_cast<int>(graph.callers[index].size() + graph.callersOutside[index].size());
			row.calls = static_cast<int>(graph.callees[index].size()) + graph.callsOutside[index];
			std::vector<std::string> outside;
			for (const auto& [caller, calls] : graph.callersOutside[index])
				outside.push_back(caller);
			std::sort(outside.begin(), outside.end(), [&](const std::string& left, const std::string& right)
				{ return graph.callersOutside[index].at(left) > graph.callersOutside[index].at(right); });
			std::vector<std::string> inside;
			for (const std::size_t caller : graph.callers[index])
				inside.push_back(LastPart(graph.functions[caller]));
			const std::string shortName = LastPart(row.name);
			for (std::size_t each = 0; each < outside.size() && each < 3; ++each)
				row.calledFrom.push_back(LastPart(outside[each]));
			for (const std::size_t callee : graph.callees[index])
				if (row.runs.size() < 4)
					row.runs.push_back(LastPart(graph.functions[callee]));
			if (const auto comment = comments.find(row.name); comment != comments.end())
				row.comment = Shortened(comment->second, 400);
			if (!row.comment.empty())
				row.detail = Shortened(row.comment, 110);
			else if (roleOf[index] == "thread")
				row.detail = "runs on another thread, started by " + graph.startedBy[index];
			else if (shortName.rfind('~', 0) == 0)
				row.detail = "cleans up the " + shortName.substr(1);
			else if (row.name.size() > shortName.size() + 2 && LastPart(row.name.substr(0, row.name.size() - shortName.size() - 2)) == shortName)
				row.detail = "sets up a " + shortName;
			else if (!outside.empty())
				row.detail = "called from " + Some(outside);
			else if (!inside.empty())
				row.detail = "used by " + Some(inside);
			else
				row.detail = "nothing in the index calls it";
			if (graph.handsOver[index] && roleOf[index] != "thread")
				row.detail += " · hands work to another thread";
			return row;
		};

		// Main work in reading order: what other files call, the busiest first, each with what it runs inside the file.
		std::vector<bool> placed(count, false);
		FileMapGroup main{ "main", "Main work", "What other files call, the busiest first; under each, what it runs in this file.", {}, false };
		std::vector<std::size_t> entries;
		for (std::size_t index = 0; index < count; ++index)
			if (roleOf[index] == "main")
				entries.push_back(index);
		const auto outsideCalls = [&](std::size_t index)
		{
			int calls = 0;
			for (const auto& [caller, each] : graph.callersOutside[index])
				calls += each;
			return calls;
		};
		std::stable_sort(entries.begin(), entries.end(), [&](std::size_t left, std::size_t right) { return outsideCalls(left) > outsideCalls(right); });
		const std::function<void(std::size_t, int)> place = [&](std::size_t index, int depth)
		{
			placed[index] = true;
			main.rows.push_back(rowFor(index, depth));
			if (depth >= 2)
				return;
			for (const std::size_t callee : graph.callees[index])
				if (!placed[callee] && roleOf[callee] == "helper")
					place(callee, depth + 1);
		};
		for (const std::size_t entry : entries)
			if (!placed[entry])
				place(entry, 0);

		const auto group = [&](const char* id, const char* title, const char* note, bool folded)
		{
			FileMapGroup each{ id, title, note, {}, folded };
			for (std::size_t index = 0; index < count; ++index)
				if (!placed[index] && roleOf[index] == id)
				{
					placed[index] = true;
					each.rows.push_back(rowFor(index, 0));
				}
			return each;
		};
		map.groups.push_back(std::move(main));
		map.groups.push_back(group("setup", "Setup and teardown", "Making, starting, loading and freeing.", false));
		map.groups.push_back(group("thread", "Runs on other threads", "Handed to a thread, a pool or a callback: it does not run where it is called.", false));
		map.groups.push_back(group("check", "Checks", "Questions with a yes or no answer, and validation.", false));
		map.groups.push_back(group("helper", "Helpers", "Used only inside this file.", false));
		map.groups.push_back(group("debug", "Debug output", "Printing and describing state.", false));
		map.groups.push_back(group("small", "Small functions", "Getters, setters and other few-line functions.", true));
		map.groups.erase(std::remove_if(map.groups.begin(), map.groups.end(), [](const FileMapGroup& each) { return each.rows.empty(); }),
			map.groups.end());
		return map;
	}

	CallerPaths FindCallerPaths(Database& database, const std::string& repositoryId, const std::string& qualifiedName, double minConfidence,
		std::size_t most, std::size_t deepest)
	{
		constexpr std::size_t kCallersPerStep = 4;
		constexpr std::size_t kMostFound = 40;
		GraphQueries graph(database, minConfidence);
		std::map<std::string, std::vector<GraphRow>> callersOf;   // asked once per function
		std::vector<CallerPath> found;
		std::vector<std::string> trail{ qualifiedName };
		std::vector<bool> trailTest{ false };
		std::function<void()> climb = [&]
		{
			if (found.size() >= kMostFound)
				return;
			const std::string at = trail.back();
			auto known = callersOf.find(at);
			if (known == callersOf.end())
				known = callersOf.emplace(at, graph.CallersOf(repositoryId, at, 12)).first;
			std::vector<const GraphRow*> next;
			for (const GraphRow& caller : known->second)
				if (std::find(trail.begin(), trail.end(), caller.name) == trail.end())
					next.push_back(&caller);
			std::stable_sort(next.begin(), next.end(), [](const GraphRow* left, const GraphRow* right) { return !IsTestPath(left->relPath) && IsTestPath(right->relPath); });
			if (next.empty() || trail.size() > deepest)
			{
				if (trail.size() == 1)
					return;   // nothing calls it
				CallerPath path;
				path.names.assign(trail.rbegin(), trail.rend());
				path.test = std::find(trailTest.begin(), trailTest.end(), true) != trailTest.end();
				path.cut = !next.empty();
				found.push_back(std::move(path));
				return;
			}
			for (std::size_t index = 0; index < next.size() && index < kCallersPerStep; ++index)
			{
				trail.push_back(next[index]->name);
				trailTest.push_back(IsTestPath(next[index]->relPath));
				climb();
				trail.pop_back();
				trailTest.pop_back();
			}
		};
		climb();
		std::stable_sort(found.begin(), found.end(), [](const CallerPath& left, const CallerPath& right)
		{
			if (left.test != right.test)
				return !left.test;
			if (left.cut != right.cut)
				return !left.cut;
			return left.names.size() < right.names.size();
		});
		CallerPaths paths;
		for (CallerPath& path : found)
			if (paths.paths.size() < most)
				paths.paths.push_back(std::move(path));
			else
				++paths.more;
		return paths;
	}

	Json FileMapToJson(const FileMap& map)
	{
		Json groups = Json::array();
		for (const FileMapGroup& group : map.groups)
		{
			Json rows = Json::array();
			for (const FileMapRow& row : group.rows)
				rows.push_back({ { "name", row.name }, { "depth", row.depth }, { "detail", row.detail }, { "thread", row.thread },
					{ "callers", row.callers }, { "calls", row.calls }, { "comment", row.comment }, { "called_from", row.calledFrom }, { "runs", row.runs } });
			groups.push_back({ { "id", group.id }, { "title", group.title }, { "note", group.note }, { "rows", rows }, { "folded", group.folded } });
		}
		return Json{ { "functions", map.functions }, { "calling_functions", map.callingFunctions }, { "calling_files", map.callingFiles },
			{ "headline", map.headline }, { "groups", groups } };
	}

	FileMap FileMapFromJson(const Json& json)
	{
		FileMap map;
		map.functions = json.value("functions", 0);
		map.callingFunctions = json.value("calling_functions", 0);
		map.callingFiles = json.value("calling_files", 0);
		map.headline = json.value("headline", "");
		for (const Json& entry : json.value("groups", Json::array()))
		{
			FileMapGroup group{ entry.value("id", ""), entry.value("title", ""), entry.value("note", ""), {}, entry.value("folded", false) };
			for (const Json& row : entry.value("rows", Json::array()))
				group.rows.push_back({ row.value("name", ""), row.value("depth", 0), row.value("detail", ""), row.value("thread", false),
					row.value("callers", 0), row.value("calls", 0), row.value("comment", ""),
					row.value("called_from", std::vector<std::string>{}), row.value("runs", std::vector<std::string>{}) });
			map.groups.push_back(std::move(group));
		}
		return map;
	}

	Json CallerPathsToJson(const CallerPaths& paths)
	{
		Json list = Json::array();
		for (const CallerPath& path : paths.paths)
			list.push_back({ { "names", path.names }, { "test", path.test }, { "cut", path.cut } });
		return Json{ { "paths", list }, { "more", paths.more } };
	}

	CallerPaths CallerPathsFromJson(const Json& json)
	{
		CallerPaths paths;
		paths.more = json.value("more", 0);
		for (const Json& entry : json.value("paths", Json::array()))
			paths.paths.push_back({ entry.value("names", std::vector<std::string>()), entry.value("test", false), entry.value("cut", false) });
		return paths;
	}

	std::string FileStoryMarkdown(const FileMap& map, const std::string& relPath)
	{
		const auto shortName = [](const std::string& name) {
			const std::size_t split = name.rfind("::");
			return (split == std::string::npos ? name : name.substr(split + 2));
		};
		const auto names = [](const std::vector<std::string>& list) {
			std::string text;
			for (std::size_t index = 0; index < list.size(); ++index)
				text += (index == 0 ? "" : index + 1 == list.size() ? " and " : ", ") + ("`" + list[index] + "`");
			return text;
		};
		std::string text = "## How " + relPath.substr(relPath.find_last_of('/') == std::string::npos ? 0 : relPath.find_last_of('/') + 1) + " works\n\n";
		if (!map.headline.empty())
			text += map.headline + "\n\n";
		std::string jobs;
		int shownGroups = 0;
		for (const FileMapGroup& group : map.groups)
			if (!group.rows.empty() && !group.folded)
			{
				++shownGroups;
				jobs += (jobs.empty() ? "" : ", ") + group.title;
			}
		if (shownGroups > 0)
			text += "It has " + std::to_string(map.functions) + " functions in " + std::to_string(shownGroups) + (shownGroups == 1 ? " job: " : " jobs: ") + jobs + ".\n\n";
		for (const FileMapGroup& group : map.groups)
		{
			if (group.rows.empty())
				continue;
			text += "### " + group.title + "\n\n";
			if (!group.note.empty())
				text += group.note + "\n\n";
			if (group.folded)
			{
				std::vector<std::string> small;
				for (const FileMapRow& row : group.rows)
					small.push_back(shortName(row.name));
				text += names(small) + ".\n\n";
				continue;
			}
			for (const FileMapRow& row : group.rows)
			{
				std::string line = std::string(static_cast<std::size_t>(row.depth) * 2, ' ') + "- **`" + shortName(row.name) + "`**";
				if (!row.comment.empty())
					line += ": " + row.comment + (row.comment.back() == '.' ? "" : ".");
				else
					line += ": " + row.detail + ".";
				if (!row.comment.empty() && !row.calledFrom.empty())
					line += " Called from " + names(row.calledFrom) + (row.callers > static_cast<int>(row.calledFrom.size()) ? " and others" : "") + ".";
				if (!row.runs.empty())
					line += " Runs " + names(row.runs) + " here.";
				if (row.thread && row.detail.find("thread") == std::string::npos)
					line += " Works across threads.";
				text += line + "\n";
			}
			text += "\n";
		}
		return text;
	}
	namespace
	{
		std::string Plural(std::size_t count, const char* one, const char* many)
		{
			return (std::to_string(count) + " " + (count == 1 ? one : many));
		}

		// The first sentence of some Markdown, plain and short.
		std::string FirstSentence(const std::string& text)
		{
			std::string plain;
			for (const char letter : text)
				if (letter != '`' && letter != '*' && letter != '#' && letter != '>')
					plain += (letter == '\n' || letter == '\r') ? ' ' : letter;
			const std::size_t start = plain.find_first_not_of(' ');
			if (start == std::string::npos)
				return {};
			plain.erase(0, start);
			std::size_t end = std::string::npos;
			for (std::size_t index = 0; index + 1 < plain.size(); ++index)
				if (plain[index] == '.' && plain[index + 1] == ' ')
				{
					end = index + 1;
					break;
				}
			if (end != std::string::npos)
				plain.resize(end);
			while (!plain.empty() && plain.back() == ' ')
				plain.pop_back();
			if (plain.size() > 160)
			{
				plain.resize(157);
				plain += "...";
			}
			return plain;
		}

		std::string NameList(const std::vector<std::string>& names, std::size_t total)
		{
			std::string text;
			for (std::size_t index = 0; index < names.size(); ++index)
				text += (index == 0 ? "" : ", ") + ("`" + names[index] + "`");
			if (total > names.size())
				text += " and " + std::to_string(total - names.size()) + " more";
			return text;
		}
	}

	FileDigest BuildFileDigest(const FileMap& map, const AtlasPage& page)
	{
		FileDigest digest;
		// What the page lists: the types the file defines, and the files that call into it.
		std::vector<std::string> types;
		std::vector<std::string> users;
		for (const AtlasSection& section : page.sections)
		{
			if (section.id == "inside")
			{
				for (const AtlasRow& row : section.rows)
					if (row.detail == "class" || row.detail == "struct" || row.detail == "template")
						types.push_back(LastPart(row.name));
				// Types the trimmed view left out are in `hidden`, not here; the rows themselves stay complete.
			}
			else if (section.id == "used_by")
				for (const AtlasRow& row : section.rows)
					users.push_back(FileName(row.name));
		}
		const std::size_t userCount = (std::max)(users.size(), static_cast<std::size_t>((std::max)(map.callingFiles, 0)));

		// The busiest functions other files call.
		std::vector<const FileMapRow*> busiest;
		std::vector<const FileMapRow*> threads;
		for (const FileMapGroup& group : map.groups)
			for (const FileMapRow& row : group.rows)
			{
				if (row.thread)
					threads.push_back(&row);
				if (row.depth == 0 && row.callers > 0 && !group.folded)
					busiest.push_back(&row);
			}
		std::stable_sort(busiest.begin(), busiest.end(), [](const FileMapRow* left, const FileMapRow* right) { return (left->callers > right->callers); });

		// The purpose: the author's words first, else the first sentence the page read, else what the file mainly holds.
		digest.purpose = FirstSentence(map.headline);
		if (digest.purpose.empty() && !page.sentences.empty())
			digest.purpose = FirstSentence(page.sentences.front());
		if (digest.purpose.empty())
		{
			const std::string by = userCount > 0 ? " used by " + Plural(userCount, "file", "files") : std::string();
			if (!types.empty())
				digest.purpose = "Declares " + Plural(types.size(), "type", "types") + by;
			else if (map.functions > 0)
				digest.purpose = "Defines " + Plural(static_cast<std::size_t>(map.functions), "function", "functions") + (userCount > 0 ? " called from " + Plural(userCount, "other file", "other files") : std::string());
		}

		if (!types.empty())
		{
			const std::vector<std::string> shown(types.begin(), types.begin() + (std::min)(types.size(), static_cast<std::size_t>(3)));
			digest.points.push_back("Main types: " + NameList(shown, types.size()));
		}
		for (std::size_t index = 0; index < busiest.size() && index < 2; ++index)
		{
			const FileMapRow& row = *busiest[index];
			std::string what = row.comment.empty() ? "called from " + Plural(static_cast<std::size_t>(row.callers), "function", "functions") : FirstSentence(row.comment);
			digest.points.push_back("`" + LastPart(row.name) + "`: " + what);
		}
		if (userCount > 0)
		{
			const std::vector<std::string> shown(users.begin(), users.begin() + (std::min)(users.size(), static_cast<std::size_t>(3)));
			digest.points.push_back("Used by " + Plural(userCount, "file", "files") + (shown.empty() ? std::string() : ": " + NameList(shown, userCount)));
		}
		else if (map.functions > 0 || !types.empty())
			digest.points.push_back("No other file calls into it.");
		// Risks: threads, and one function many places lean on.
		if (!threads.empty())
		{
			std::vector<std::string> names;
			for (std::size_t index = 0; index < threads.size() && index < 3; ++index)
				names.push_back(LastPart(threads[index]->name));
			digest.points.push_back("Threads: " + NameList(names, threads.size()) + " run or hand work to another thread.");
		}
		else if (!busiest.empty() && busiest.front()->callers >= 10)
			digest.points.push_back("Risk: `" + LastPart(busiest.front()->name) + "` is called from " + Plural(static_cast<std::size_t>(busiest.front()->callers), "function", "functions") + "; a change there reaches far.");
		if (digest.points.size() > kFileDigestPoints)
			digest.points.resize(kFileDigestPoints);
		return digest;
	}
}
