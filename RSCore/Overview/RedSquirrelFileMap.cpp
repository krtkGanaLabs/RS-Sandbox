#include "RedSquirrelFileMap.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMostJobs = 8;
		constexpr std::size_t kMostColumns = 6;
		constexpr std::size_t kMostStacked = 4;
		constexpr std::size_t kCallersShown = 2;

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
			std::unordered_map<std::string, std::size_t> indexOf;
			std::vector<std::set<std::size_t>> callees;                 // inside the file
			std::vector<std::set<std::size_t>> callers;                 // inside the file
			std::vector<std::map<std::string, int>> callersOutside;     // short caller name -> calls
			std::vector<std::set<std::string>> callerFiles;
			std::vector<std::map<std::string, std::set<std::string>>> callsOut;   // file -> functions there
		};

		Graph ReadGraph(Connection& connection, const std::string& repositoryId, const std::string& relPath, double minConfidence)
		{
			Graph graph;
			{
				Statement row = connection.Prepare("SELECT s.qualified_name FROM symbols s JOIN files f ON f.id = s.file_id WHERE f.repo_id = ?1 "
					"AND f.rel_path = ?2 AND s.kind IN ('function', 'method') ORDER BY s.start_line");
				row.Bind(1, repositoryId).Bind(2, relPath);
				while (row.Step())
					if (graph.indexOf.emplace(row.Text(0), graph.functions.size()).second)
						graph.functions.push_back(row.Text(0));
			}
			const std::size_t count = graph.functions.size();
			graph.callees.resize(count);
			graph.callers.resize(count);
			graph.callersOutside.resize(count);
			graph.callerFiles.resize(count);
			graph.callsOut.resize(count);
			const std::string ofThisFile = "(SELECT s.qualified_name FROM symbols s JOIN files f ON f.id = s.file_id WHERE f.repo_id = ?1 "
				"AND f.rel_path = ?2 AND s.kind IN ('function', 'method'))";
			{
				// What the file's functions call: in the file, or elsewhere.
				Statement row = connection.Prepare("SELECT own.qualified_name, other.qualified_name, of.rel_path FROM symbols own "
					"CROSS JOIN graph_edges e ON e.src_id = own.id JOIN symbols other ON other.id = e.dst_id JOIN files of ON of.id = other.file_id "
					"WHERE own.repo_id = ?1 AND own.qualified_name IN " + ofThisFile + " AND e.repo_id = ?1 AND e.type = 'CALLS' AND e.confidence >= ?3");
				row.Bind(1, repositoryId).Bind(2, relPath).Bind(3, minConfidence);
				while (row.Step())
				{
					const std::size_t from = graph.indexOf.at(row.Text(0));
					const std::string callee = row.Text(1);
					if (const auto inside = graph.indexOf.find(callee); inside != graph.indexOf.end())
					{
						if (inside->second != from)
						{
							graph.callees[from].insert(inside->second);
							graph.callers[inside->second].insert(from);
						}
					}
					else
						graph.callsOut[from][row.Text(2)].insert(LastPart(callee));
				}
			}
			{
				// Who calls them from other files.
				Statement row = connection.Prepare("SELECT own.qualified_name, other.qualified_name, of.rel_path FROM symbols own "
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
				}
			}
			return graph;
		}

		// The word that names a job: in the function's name, not shared by most of the file ("ggml", "backend").
		std::string JobWord(const std::string& function, const std::set<std::string>& common)
		{
			static const std::set<std::string> kNotAJob = { "to", "of", "by", "the", "and", "from", "for", "with", "impl", "a", "an", "on", "in" };
			for (const std::string& word : Words(LastPart(function)))
				if (common.count(word) == 0 && kNotAJob.count(word) == 0 && word.size() > 1 && !std::isdigit(static_cast<unsigned char>(word[0])))
					return word;
			return "other";
		}

		std::string OutLabel(const std::map<std::string, std::set<std::string>>& byFile, const std::string& file)
		{
			const std::set<std::string>& names = byFile.at(file);
			return (FileName(file) + (names.size() == 1 ? " · " + *names.begin() : " · " + std::to_string(names.size()) + " functions"));
		}
	}

	FileMap BuildFileMap(Database& database, const std::string& repositoryId, const std::string& relPath, double minConfidence)
	{
		const Graph graph = ReadGraph(database.ForThisThread(), repositoryId, relPath, minConfidence);
		const std::size_t count = graph.functions.size();
		FileMap map;
		map.functions = static_cast<int>(count);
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
		if (count == 0)
			return map;

		// Words most of the file's names share say nothing about a job.
		std::map<std::string, int> wordCount;
		for (const std::string& function : graph.functions)
		{
			const std::vector<std::string> words = Words(LastPart(function));
			for (const std::string& word : std::set<std::string>(words.begin(), words.end()))
				++wordCount[word];
		}
		// So does a word many names start with, the library's prefix: "llama" in llama_get_logits.
		std::map<std::string, int> firstWordCount;
		for (const std::string& function : graph.functions)
			if (const std::vector<std::string> words = Words(LastPart(function)); words.size() > 1)
				++firstWordCount[words.front()];
		std::set<std::string> common;
		for (const auto& [word, uses] : wordCount)
			if (count >= 4 && uses * 2 > static_cast<int>(count))
				common.insert(word);
		for (const auto& [word, uses] : firstWordCount)
			if (count >= 4 && uses * 5 > static_cast<int>(count))
				common.insert(word);

		// A helper most of the file calls gets its own row instead of joining every job.
		const std::size_t sharedFrom = (std::max)(std::size_t(3), count / 4);
		std::vector<bool> shared(count, false);
		for (std::size_t index = 0; index < count; ++index)
			shared[index] = graph.callers[index].size() >= sharedFrom;

		// Where jobs start: called from other files, or by nothing in this one.
		std::map<std::string, std::vector<std::size_t>> startsByJob;
		std::map<std::string, int> outsideCallsByJob;
		for (std::size_t index = 0; index < count; ++index)
		{
			const bool calledFromOutside = !graph.callersOutside[index].empty();
			const bool calledInside = !graph.callers[index].empty();
			if (shared[index] || (!calledFromOutside && calledInside))
				continue;
			const std::string job = JobWord(graph.functions[index], common);
			startsByJob[job].push_back(index);
			for (const auto& [caller, calls] : graph.callersOutside[index])
				outsideCallsByJob[job] += calls;
		}
		std::vector<std::string> jobOrder;
		for (const auto& [job, starts] : startsByJob)
			jobOrder.push_back(job);
		std::stable_sort(jobOrder.begin(), jobOrder.end(), [&](const std::string& left, const std::string& right)
		{
			return outsideCallsByJob[left] > outsideCallsByJob[right];
		});

		std::vector<std::string> jobOf(count);
		const auto row = [&](const std::string& name, const std::vector<std::size_t>& starts, bool sharedRow)
		{
			FileMapJob job;
			job.name = name;
			job.shared = sharedRow;
			std::set<std::size_t> inRow(starts.begin(), starts.end());
			// The row's own starts: those no other start of the row calls.
			std::vector<std::size_t> level0;
			for (const std::size_t start : starts)
			{
				const bool calledInRow = std::any_of(graph.callers[start].begin(), graph.callers[start].end(),
					[&](std::size_t caller) { return inRow.count(caller) > 0; });
				if (!calledInRow || sharedRow)
					level0.push_back(start);
			}
			if (level0.empty())
				level0 = starts;
			std::map<std::size_t, std::size_t> depth;
			std::deque<std::size_t> queue;
			for (const std::size_t start : level0)
			{
				depth[start] = 0;
				queue.push_back(start);
			}
			std::map<std::string, std::set<std::string>> outByFile;
			std::map<std::string, int> callersIn;
			while (!queue.empty())
			{
				const std::size_t at = queue.front();
				queue.pop_front();
				const bool pointer = !jobOf[at].empty() && jobOf[at] != name;
				if (pointer)
					continue;   // drawn in its own row; this one only points at it
				for (const auto& [file, names] : graph.callsOut[at])
					outByFile[file].insert(names.begin(), names.end());
				for (const auto& [caller, calls] : graph.callersOutside[at])
					callersIn[caller] += calls;
				for (const std::size_t callee : graph.callees[at])
					if (depth.count(callee) == 0 && (sharedRow || !shared[callee]) && depth[at] + 1 < kMostColumns)
					{
						depth[callee] = depth[at] + 1;
						queue.push_back(callee);
					}
			}
			std::vector<std::vector<FileMapBox>> columns;
			for (const auto& [index, level] : depth)
			{
				if (columns.size() <= level)
					columns.resize(level + 1);
				FileMapBox box;
				box.name = graph.functions[index];
				box.label = LastPart(box.name);
				box.entry = !graph.callersOutside[index].empty();
				box.shownBefore = !jobOf[index].empty() && jobOf[index] != name;
				if (!box.shownBefore)
				{
					jobOf[index] = name;
					++job.functions;
				}
				const bool sameLabel = std::any_of(columns[level].begin(), columns[level].end(),
					[&](const FileMapBox& shown) { return shown.label == box.label; });   // overloads share one box
				if (!sameLabel)
					columns[level].push_back(box);
			}
			for (std::vector<FileMapBox>& column : columns)
			{
				std::stable_sort(column.begin(), column.end(), [](const FileMapBox& left, const FileMapBox& right) { return left.entry > right.entry; });
				if (column.size() > kMostStacked)
				{
					const std::size_t hidden = column.size() - (kMostStacked - 1);
					column.resize(kMostStacked - 1);
					column.push_back({ {}, "+ " + std::to_string(hidden) + " more", false, false, false });
				}
			}
			// Where the row leaves the file: the files it calls most.
			std::vector<std::pair<std::size_t, std::string>> outs;
			for (const auto& [file, names] : outByFile)
				outs.emplace_back(names.size(), file);
			std::sort(outs.begin(), outs.end(), [](const auto& left, const auto& right) { return left.first > right.first; });
			if (!outs.empty())
			{
				std::vector<FileMapBox> outColumn;
				for (std::size_t index = 0; index < outs.size() && index < 2; ++index)
					outColumn.push_back({ {}, OutLabel(outByFile, outs[index].second), false, false, true });
				columns.push_back(std::move(outColumn));
			}
			job.columns = std::move(columns);
			std::vector<std::pair<int, std::string>> busiest;
			for (const auto& [caller, calls] : callersIn)
				busiest.emplace_back(calls, caller);
			std::sort(busiest.begin(), busiest.end(), [](const auto& left, const auto& right) { return left.first > right.first; });
			for (std::size_t index = 0; index < busiest.size() && index < kCallersShown; ++index)
				job.callersIn.push_back(busiest[index].second);
			job.moreCallers = static_cast<int>(busiest.size() > kCallersShown ? busiest.size() - kCallersShown : 0);
			return job;
		};

		for (const std::string& name : jobOrder)
			if (map.jobs.size() < kMostJobs)
				map.jobs.push_back(row(name, startsByJob[name], false));
		std::vector<std::size_t> sharedStarts;
		for (std::size_t index = 0; index < count; ++index)
			if (shared[index])
				sharedStarts.push_back(index);
		if (!sharedStarts.empty())
			map.jobs.push_back(row("shared", sharedStarts, true));
		map.jobs.erase(std::remove_if(map.jobs.begin(), map.jobs.end(), [](const FileMapJob& job) { return job.functions == 0; }), map.jobs.end());

		for (const FileMapJob& job : map.jobs)
			for (std::size_t index = 0; index < count; ++index)
				if (jobOf[index] == job.name)
				{
					FileMapFunction function;
					function.name = graph.functions[index];
					function.job = job.name;
					function.callers = static_cast<int>(graph.callers[index].size() + graph.callersOutside[index].size());
					function.callersOutside = static_cast<int>(graph.callersOutside[index].size());
					function.calls = static_cast<int>(graph.callees[index].size());
					for (const auto& [file, names] : graph.callsOut[index])
						function.calls += static_cast<int>(names.size());
					map.byFunction.push_back(std::move(function));
				}
		for (std::size_t index = 0; index < count; ++index)
			if (jobOf[index].empty())
				map.byFunction.push_back({ graph.functions[index], "other",
					static_cast<int>(graph.callers[index].size() + graph.callersOutside[index].size()),
					static_cast<int>(graph.callersOutside[index].size()), static_cast<int>(graph.callees[index].size()) });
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
		Json jobs = Json::array();
		for (const FileMapJob& job : map.jobs)
		{
			Json columns = Json::array();
			for (const std::vector<FileMapBox>& column : job.columns)
			{
				Json boxes = Json::array();
				for (const FileMapBox& box : column)
					boxes.push_back({ { "name", box.name }, { "label", box.label }, { "entry", box.entry }, { "shown_before", box.shownBefore },
						{ "outside", box.outside } });
				columns.push_back(std::move(boxes));
			}
			jobs.push_back({ { "name", job.name }, { "functions", job.functions }, { "callers_in", job.callersIn }, { "more_callers", job.moreCallers },
				{ "columns", columns }, { "shared", job.shared } });
		}
		Json functions = Json::array();
		for (const FileMapFunction& function : map.byFunction)
			functions.push_back({ { "name", function.name }, { "job", function.job }, { "callers", function.callers },
				{ "callers_outside", function.callersOutside }, { "calls", function.calls } });
		return Json{ { "functions", map.functions }, { "calling_functions", map.callingFunctions }, { "calling_files", map.callingFiles },
			{ "jobs", jobs }, { "by_function", functions } };
	}

	FileMap FileMapFromJson(const Json& json)
	{
		FileMap map;
		map.functions = json.value("functions", 0);
		map.callingFunctions = json.value("calling_functions", 0);
		map.callingFiles = json.value("calling_files", 0);
		for (const Json& entry : json.value("jobs", Json::array()))
		{
			FileMapJob job;
			job.name = entry.value("name", "");
			job.functions = entry.value("functions", 0);
			job.callersIn = entry.value("callers_in", std::vector<std::string>());
			job.moreCallers = entry.value("more_callers", 0);
			job.shared = entry.value("shared", false);
			for (const Json& column : entry.value("columns", Json::array()))
			{
				std::vector<FileMapBox>& boxes = job.columns.emplace_back();
				for (const Json& box : column)
					boxes.push_back({ box.value("name", ""), box.value("label", ""), box.value("entry", false), box.value("shown_before", false),
						box.value("outside", false) });
			}
			map.jobs.push_back(std::move(job));
		}
		for (const Json& entry : json.value("by_function", Json::array()))
			map.byFunction.push_back({ entry.value("name", ""), entry.value("job", ""), entry.value("callers", 0), entry.value("callers_outside", 0),
				entry.value("calls", 0) });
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
}
