#include "RedSquirrelSequence.h"

#include <map>
#include <set>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelExplainView.h"

namespace redsquirrel
{
	namespace
	{
		struct Call
		{
			std::string target;
			std::string targetPath;
			std::string resolution;
			int line = 0;
		};

		std::string OwnerOf(const std::string& qualifiedName, const std::string& relPath)
		{
			const std::size_t split = qualifiedName.rfind("::");
			return split == std::string::npos ? AtlasModuleOf(relPath) + " (free functions)" : qualifiedName.substr(0, split);
		}

		class Builder
		{
		public:
			Builder(Connection& connection, const std::string& repositoryId, double minConfidence, int maxMessages)
				: connection(connection), repositoryId(repositoryId), minConfidence(minConfidence), maxMessages(maxMessages) {}

			Sequence Build(const std::string& function, int depth)
			{
				Statement found = connection.Prepare("SELECT s.qualified_name, f.rel_path FROM symbols s JOIN files f ON f.id = s.file_id "
					"WHERE s.repo_id = ?1 AND (s.qualified_name = ?2 OR s.qualified_name LIKE '%::' || ?2) "
					"AND s.kind IN ('function', 'method') ORDER BY s.qualified_name = ?2 DESC, s.is_definition DESC LIMIT 1");
				found.Bind(1, repositoryId).Bind(2, function);
				if (!found.Step())
				{
					sequence.error = "Not in the index: " + function;
					return std::move(sequence);
				}
				const std::string name = found.Text(0);
				const std::string relPath = found.Text(1);
				Walk(name, Lane(OwnerOf(name, relPath), false), relPath, 1, depth, false);
				return std::move(sequence);
			}

		private:
			int Lane(const std::string& name, bool thread)
			{
				const std::string key = (thread ? "thread:" : "") + name;
				if (const auto known = laneOf.find(key); known != laneOf.end())
					return known->second;
				sequence.lanes.push_back({ thread ? name + " (thread)" : name, thread });
				return laneOf[key] = static_cast<int>(sequence.lanes.size()) - 1;
			}

			std::vector<Call> CallsOf(const std::string& function)
			{
				Statement row = connection.Prepare("SELECT callee.qualified_name, f.rel_path, e.resolution, e.line FROM graph_edges e "
					"JOIN symbols callee ON callee.id = e.dst_id JOIN files f ON f.id = callee.file_id "
					"WHERE e.type = 'CALLS' AND e.repo_id = ?1 AND e.src_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) "
					"AND e.confidence >= ?3 GROUP BY callee.id, e.line ORDER BY e.line, callee.qualified_name");
				row.Bind(1, repositoryId).Bind(2, function).Bind(3, minConfidence);
				std::vector<Call> calls;
				while (row.Step())
					calls.push_back({ row.Text(0), row.Text(1), row.IsNull(2) ? std::string() : row.Text(2), static_cast<int>(row.Int(3)) });
				return calls;
			}

			void Walk(const std::string& function, int lane, const std::string& relPath, int level, int depth, bool onThread)
			{
				opened.insert(function);
				for (const Call& call : CallsOf(function))
				{
					if (static_cast<int>(sequence.messages.size()) >= maxMessages)
					{
						sequence.cut = true;
						return;
					}
					// A hand-over or a wake-up runs the target on another thread, and so does everything it calls:
					// those calls go to the classes' thread lanes, so the picture says what runs where.
					const bool thread = onThread || call.resolution == "hands_over" || call.resolution == "wakes";
					const int to = Lane(OwnerOf(call.target, call.targetPath), thread);
					sequence.messages.push_back({ lane, to, call.target, LinkLabel(call.resolution), relPath, call.line, level, false });
					const std::size_t index = sequence.messages.size() - 1;
					// "may run" lists every override; opening each one would repeat the same story.
					if (level < depth && opened.count(call.target) == 0 && call.resolution != "virtual_override")
					{
						sequence.messages[index].expanded = true;
						Walk(call.target, to, call.targetPath, level + 1, depth, thread);
					}
				}
			}

			Connection& connection;
			const std::string& repositoryId;
			double minConfidence;
			int maxMessages;
			Sequence sequence;
			std::map<std::string, int> laneOf;
			std::set<std::string> opened;
		};

		std::string MermaidName(const std::string& name)
		{
			std::string text;
			for (const char character : name)
				text += (std::isalnum(static_cast<unsigned char>(character)) || character == '_') ? character : '_';
			return text;
		}
	}

	Sequence BuildSequence(Database& database, const std::string& repositoryId, const std::string& function, int depth,
		double minConfidence, int maxMessages)
	{
		Builder builder(database.ForThisThread(), repositoryId, minConfidence, maxMessages);
		return builder.Build(function, depth);
	}

	std::string SequenceToMermaid(const Sequence& sequence)
	{
		std::string text = "sequenceDiagram\n";
		for (const SequenceLane& lane : sequence.lanes)
			text += "    participant " + MermaidName(lane.name) + " as " + lane.name + "\n";
		for (const SequenceMessage& message : sequence.messages)
		{
			const std::size_t split = message.target.rfind("::");
			const std::string shortName = split == std::string::npos ? message.target : message.target.substr(split + 2);
			text += "    " + MermaidName(sequence.lanes[static_cast<std::size_t>(message.from)].name) + (message.how.empty() ? "->>" : "-->>")
				+ MermaidName(sequence.lanes[static_cast<std::size_t>(message.to)].name) + ": " + shortName
				+ (message.how.empty() ? "" : " (" + message.how + ")") + "\n";
		}
		return text;
	}

	Json SequenceToJson(const Sequence& sequence)
	{
		Json lanes = Json::array();
		for (const SequenceLane& lane : sequence.lanes)
			lanes.push_back({ { "name", lane.name }, { "thread", lane.thread } });
		Json messages = Json::array();
		for (const SequenceMessage& message : sequence.messages)
			messages.push_back({ { "from", message.from }, { "to", message.to }, { "target", message.target }, { "how", message.how },
				{ "rel_path", message.relPath }, { "line", message.line }, { "depth", message.depth }, { "expanded", message.expanded } });
		return { { "lanes", lanes }, { "messages", messages }, { "cut", sequence.cut }, { "error", sequence.error } };
	}

	Sequence SequenceFromJson(const Json& json)
	{
		Sequence sequence;
		for (const Json& lane : json.value("lanes", Json::array()))
			sequence.lanes.push_back({ lane.value("name", ""), lane.value("thread", false) });
		for (const Json& message : json.value("messages", Json::array()))
			sequence.messages.push_back({ message.value("from", 0), message.value("to", 0), message.value("target", ""), message.value("how", ""),
				message.value("rel_path", ""), message.value("line", 0), message.value("depth", 1), message.value("expanded", false) });
		sequence.cut = json.value("cut", false);
		sequence.error = json.value("error", "");
		return sequence;
	}
}
