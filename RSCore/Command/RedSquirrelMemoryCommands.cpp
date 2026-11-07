#include "RedSquirrelMemoryCommands.h"

#include <cctype>
#include <fstream>
#include <memory>
#include <sstream>

#include "RedSquirrelHash.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelMemoryStore.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		CommandParameter Text(const char* name, const char* description, bool required = true, const char* value = "")
		{
			return { name, ParameterKind::Text, description, required, required ? Json() : Json(value), {}, {}, {} };
		}

		// The file's hash now: from the index when it has the file, else from disk; empty when it is gone.
		std::string CurrentHash(const MemorySources& sources, const std::string& relPath)
		{
			if (const std::optional<FileRecord> file = sources.files.GetByPath(sources.repositoryId, relPath); file && !file->sha256.empty())
				return file->sha256;
			const std::optional<std::filesystem::path> path = InsideRoot(sources.root, relPath);
			std::error_code error;
			return path && std::filesystem::is_regular_file(*path, error) ? Sha256OfFile(*path) : std::string();
		}

		std::string Freshness(const MemorySources& sources, const std::string& relPath, const std::string& hash)
		{
			if (relPath.empty())
				return {};
			const std::string now = CurrentHash(sources, relPath);
			if (now.empty())
				return " (" + relPath + " is gone)";
			return now == hash ? " (" + relPath + ")" : " (" + relPath + " changed since: stale)";
		}

		std::filesystem::path TeamFile(const MemorySources& sources)
		{
			return sources.root / ".redsquirrel" / "team-memory.jsonl";
		}

		std::vector<Json> TeamEntries(const MemorySources& sources)
		{
			std::vector<Json> entries;
			std::ifstream stream(TeamFile(sources), std::ios::binary);
			for (std::string line; std::getline(stream, line);)
			{
				const Json entry = Json::parse(line, nullptr, false);
				if (entry.is_object() && entry.contains("content"))
					entries.push_back(entry);
			}
			return entries;
		}

		bool Matches(const std::string& text, const std::string& query)
		{
			std::string haystack = text;
			std::string words = query;
			for (char& character : haystack)
				character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
			for (char& character : words)
				character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
			std::istringstream split(words);
			for (std::string word; split >> word;)
				if (haystack.find(word) == std::string::npos)
					return false;
			return true;
		}
	}

	void AddMemoryCommands(CommandRegistry& registry, const MemorySources& sources)
	{
		auto store = std::make_shared<MemoryStore>(sources.database);

		registry.Add({ "memory", "remember", "Remember a fact, decision, note or preference about this repository, optionally about one file.",
			{ Text("text", "What to remember, one or two sentences"),
			  { "kind", ParameterKind::Choice, "What it is", false, "fact", { "fact", "decision", "note", "preference" }, {}, {} },
			  Text("path", "The file it is about, repository-relative", false) },
			CommandTier::Change, [sources, store](const Json& arguments)
			{
				const std::string path = arguments["path"].get<std::string>();
				std::string hash;
				if (!path.empty())
				{
					hash = CurrentHash(sources, path);
					if (hash.empty())
						return CommandResult::Failed("No file " + path + " in the repository");
				}
				CommandResult result;
				const std::string id = store->Remember(sources.repositoryId, arguments["kind"].get<std::string>(), arguments["text"].get<std::string>(), path, hash);
				result.data = { { "id", id } };
				result.text = "Remembered as " + id.substr(0, 8);
				return result;
			} });

		registry.Add({ "memory", "recall", "Recall what was remembered about this repository (personal and team), newest first; stale entries are marked.",
			{ Text("query", "Words that must all appear; empty lists the newest", false),
			  { "limit", ParameterKind::Integer, "At most this many", false, 15, {}, 1.0, 100.0 } },
			CommandTier::Navigate, [sources, store](const Json& arguments)
			{
				const std::string query = arguments["query"].get<std::string>();
				CommandResult result;
				result.data = Json::array();
				for (const MemoryEntry& entry : store->Recall(sources.repositoryId, query, arguments["limit"].get<int>()))
				{
					const std::string freshness = Freshness(sources, entry.sourcePath, entry.sourceHash);
					result.text += "[" + entry.kind + "] " + entry.content + freshness + "  #" + entry.id.substr(0, 8) + "\n";
					result.data.push_back({ { "id", entry.id }, { "kind", entry.kind }, { "text", entry.content }, { "path", entry.sourcePath },
						{ "stale", freshness.find("stale") != std::string::npos }, { "team", false } });
				}
				for (const Json& entry : TeamEntries(sources))
				{
					const std::string text = entry.value("content", "");
					const std::string path = entry.value("path", "");
					if (!Matches(text + " " + path, query))
						continue;
					const std::string freshness = Freshness(sources, path, entry.value("sha256", ""));
					result.text += "[team " + entry.value("kind", "fact") + "] " + text + freshness + "\n";
					result.data.push_back({ { "kind", entry.value("kind", "fact") }, { "text", text }, { "path", path },
						{ "stale", freshness.find("stale") != std::string::npos }, { "team", true } });
				}
				if (result.text.empty())
					result.text = query.empty() ? "Nothing remembered yet" : "Nothing remembered about that";
				return result;
			} });

		registry.Add({ "memory", "forget", "Forget one personal memory entry by its id (as recall shows it).",
			{ Text("id", "The id, or its first 8 characters") },
			CommandTier::Change, [sources, store](const Json& arguments)
			{
				const std::string wanted = arguments["id"].get<std::string>();
				for (const MemoryEntry& entry : store->Recall(sources.repositoryId, "", 2000))
					if (entry.id.rfind(wanted, 0) == 0 && wanted.size() >= 8 && store->Forget(entry.id))
					{
						CommandResult result;
						result.text = "Forgotten: " + entry.content;
						return result;
					}
				return CommandResult::Failed("No memory entry " + wanted);
			} });

		registry.Add({ "memory", "share_memory", "Share a personal memory entry with the team: it is added to .redsquirrel/team-memory.jsonl to commit.",
			{ Text("id", "The id, or its first 8 characters") },
			CommandTier::Approve, [sources, store](const Json& arguments)
			{
				const std::string wanted = arguments["id"].get<std::string>();
				for (const MemoryEntry& entry : store->Recall(sources.repositoryId, "", 2000))
					if (entry.id.rfind(wanted, 0) == 0 && wanted.size() >= 8)
					{
						std::error_code ignored;
						std::filesystem::create_directories(TeamFile(sources).parent_path(), ignored);
						std::ofstream stream(TeamFile(sources), std::ios::binary | std::ios::app);
						stream << Json{ { "kind", entry.kind }, { "content", entry.content }, { "path", entry.sourcePath },
							{ "sha256", entry.sourceHash }, { "at", entry.createdAt } }.dump() << "\n";
						if (!stream)
							return CommandResult::Failed("Could not write the team file");
						CommandResult result;
						result.text = "Shared in .redsquirrel/team-memory.jsonl; commit it so the team gets it";
						return result;
					}
				return CommandResult::Failed("No memory entry " + wanted);
			} });

		registry.Add({ "memory", "handoff_save", "Leave work for the next session: what was done, what is open, and the files it was about.",
			{ Text("title", "A few words"), Text("text", "What was done, what is open, what to watch"),
			  { "files", ParameterKind::List, "Repository-relative files it was about", false, Json::array(), {}, {}, {} },
			  Text("from", "Who leaves it, e.g. claude, copilot, karthik", false) },
			CommandTier::Change, [sources, store](const Json& arguments)
			{
				Handoff handoff{ {}, arguments["title"].get<std::string>(), arguments["text"].get<std::string>(), {}, arguments["from"].get<std::string>(), {} };
				for (const Json& path : arguments["files"])
				{
					const std::string relPath = path.get<std::string>();
					const std::string hash = CurrentHash(sources, relPath);
					if (hash.empty())
						return CommandResult::Failed("No file " + relPath + " in the repository");
					handoff.files.push_back({ relPath, hash });
				}
				CommandResult result;
				const std::string id = store->SaveHandoff(sources.repositoryId, handoff);
				result.data = { { "id", id } };
				result.text = "Handoff saved as " + id.substr(0, 8) + "; handoff_load picks it up";
				return result;
			} });

		registry.Add({ "memory", "handoff_load", "Pick up a handoff (the newest when no id is given), with the files that changed since.",
			{ Text("id", "Its id or first 8 characters; empty is the newest", false) },
			CommandTier::Navigate, [sources, store](const Json& arguments)
			{
				std::string wanted = arguments["id"].get<std::string>();
				if (!wanted.empty() && wanted.size() < 32)
					for (const Handoff& candidate : store->Handoffs(sources.repositoryId, 200))
						if (candidate.id.rfind(wanted, 0) == 0)
							wanted = candidate.id;
				const std::optional<Handoff> handoff = store->LoadHandoff(sources.repositoryId, wanted);
				if (!handoff)
					return CommandResult::Failed(wanted.empty() ? "No handoffs yet" : "No handoff " + wanted);
				CommandResult result;
				result.text = "# " + handoff->title + "\n" + (handoff->author.empty() ? "" : "From " + handoff->author + ", ") + handoff->createdAt + "\n\n" +
					handoff->content + "\n";
				Json files = Json::array();
				if (!handoff->files.empty())
					result.text += "\nFiles:\n";
				for (const HandoffFile& file : handoff->files)
				{
					const std::string now = CurrentHash(sources, file.path);
					const char* state = now.empty() ? "gone" : now == file.sha256 ? "unchanged" : "changed since";
					result.text += "- " + file.path + " (" + state + ")\n";
					files.push_back({ { "path", file.path }, { "state", state } });
				}
				result.data = { { "id", handoff->id }, { "title", handoff->title }, { "files", files } };
				return result;
			} });

		registry.Add({ "memory", "handoffs", "List the handoffs left in this repository, newest first.", {},
			CommandTier::Navigate, [sources, store](const Json&)
			{
				CommandResult result;
				result.data = Json::array();
				for (const Handoff& handoff : store->Handoffs(sources.repositoryId, 20))
				{
					result.text += handoff.id.substr(0, 8) + "  " + handoff.createdAt + "  " + handoff.title + (handoff.author.empty() ? "" : "  (" + handoff.author + ")") + "\n";
					result.data.push_back({ { "id", handoff.id }, { "title", handoff.title }, { "from", handoff.author }, { "at", handoff.createdAt } });
				}
				if (result.text.empty())
					result.text = "No handoffs yet";
				return result;
			} });
	}
}
