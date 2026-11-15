#include "RedSquirrelAgentPacket.h"

#include <algorithm>
#include <cctype>

#include "RedSquirrelHash.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		// name, length and value, so no value can pose as the next field.
		void Field(std::string& canonical, const char* name, const std::string& value)
		{
			canonical += name;
			canonical += '=';
			canonical += std::to_string(value.size());
			canonical += ':';
			canonical += value;
			canonical += '\n';
		}

		void Number(std::string& canonical, const char* name, long long value)
		{
			Field(canonical, name, std::to_string(value));
		}

		void List(std::string& canonical, const char* name, const std::vector<std::string>& values)
		{
			Number(canonical, name, static_cast<long long>(values.size()));
			for (const std::string& value : values)
				Field(canonical, name, value);
		}

		std::string Redacted(const std::string& text)
		{
			return RedactSecrets(text);
		}

		void RedactAll(std::vector<std::string>& values)
		{
			for (std::string& value : values)
				value = Redacted(value);
		}

		std::string Text(const Json& object, const char* key)
		{
			const auto found = object.find(key);
			return ((found != object.end() && found->is_string()) ? found->get<std::string>() : std::string());
		}

		int Integer(const Json& object, const char* key, int fallback = 0)
		{
			const auto found = object.find(key);
			return ((found != object.end() && found->is_number_integer()) ? found->get<int>() : fallback);
		}

		std::vector<std::string> Strings(const Json& object, const char* key)
		{
			std::vector<std::string> values;
			const auto found = object.find(key);
			if (found != object.end() && found->is_array())
				for (const Json& item : *found)
					if (item.is_string())
						values.push_back(item.get<std::string>());
			return values;
		}

		bool LooksLikeSha(const std::string& sha)
		{
			if (sha.size() < 4 || sha.size() > 64)
				return false;
			return std::all_of(sha.begin(), sha.end(), [](char letter) { return std::isxdigit(static_cast<unsigned char>(letter)) != 0; });
		}
	}

	const char* AgentJobKindName(AgentJobKind kind)
	{
		return (kind == AgentJobKind::Task ? "task" : "review");
	}

	std::string AgentPacketContentId(const AgentPacket& packet)
	{
		std::string canonical;
		Field(canonical, "task.title", packet.taskTitle);
		Field(canonical, "task.text", packet.taskText);
		Field(canonical, "context.markdown", packet.contextMarkdown);
		Field(canonical, "context.depth", packet.contextDepth);
		List(canonical, "context.not_included", packet.notIncluded);
		Number(canonical, "files", static_cast<long long>(packet.files.size()));
		for (const AgentPacketFile& file : packet.files)
		{
			Field(canonical, "file.path", file.path);
			Field(canonical, "file.status", file.status);
			Number(canonical, "file.added", file.added);
			Number(canonical, "file.removed", file.removed);
			List(canonical, "file.functions", file.functions);
			Field(canonical, "file.patch", file.patch);
		}
		Number(canonical, "findings", static_cast<long long>(packet.findings.size()));
		for (const AgentPacketFinding& finding : packet.findings)
		{
			Field(canonical, "finding.id", finding.id);
			Field(canonical, "finding.check", finding.check);
			Field(canonical, "finding.path", finding.path);
			Number(canonical, "finding.line", finding.line);
			Field(canonical, "finding.severity", finding.severity);
			Field(canonical, "finding.text", finding.text);
			Field(canonical, "finding.source", finding.source);
		}
		Field(canonical, "rules", packet.rules);
		Sha256 hash;
		hash.Update(canonical);
		return hash.HexDigest().substr(0, 12);
	}

	void FinishAgentPacket(AgentPacket& packet)
	{
		packet.taskTitle = Redacted(packet.taskTitle);
		packet.taskText = Redacted(packet.taskText);
		packet.story.title = Redacted(packet.story.title);
		packet.story.description = Redacted(packet.story.description);
		packet.story.acceptance = Redacted(packet.story.acceptance);
		packet.contextMarkdown = Redacted(packet.contextMarkdown);
		while (!packet.contextMarkdown.empty() && (packet.contextMarkdown.back() == '\n' || packet.contextMarkdown.back() == '\r'))
			packet.contextMarkdown.pop_back();   // the clipboard text ends with the id line, so the body carries no trailing newline
		RedactAll(packet.notIncluded);
		for (AgentPacketFile& file : packet.files)
			file.patch = Redacted(file.patch);
		RedactAll(packet.commits);
		for (AgentPacketFinding& finding : packet.findings)
			finding.text = Redacted(finding.text);
		packet.rules = Redacted(packet.rules);
		packet.contentId = AgentPacketContentId(packet);
	}

	AgentPacket BuildAgentPacket(const AgentContext& context, AgentKind kind, AgentDepth depth, const AgentOrigin& origin, const std::string& notes,
		AgentJobKind jobKind)
	{
		AgentPacket packet;
		packet.jobKind = jobKind;
		packet.taskTitle = context.title;
		packet.taskText = notes;
		packet.origin = { origin.repository, origin.branch, origin.base, origin.commit, origin.baseSha };
		packet.contextMarkdown = context.markdown;
		packet.contextDepth = AgentDepthName(depth);
		packet.contextTokens = context.tokens;
		packet.notIncluded = context.notIncluded;
		(void)kind;   // the kind decides the context's text, which is already built
		FinishAgentPacket(packet);
		return packet;
	}

	std::string RenderAgentPacketMarkdown(const AgentPacket& packet)
	{
		return (packet.contextMarkdown + "\n\nContent id: " + packet.contentId + "\n");
	}

	bool SplitContentIdLine(const std::string& text, std::string& body, std::string& contentId)
	{
		static const std::string marker = "\n\nContent id: ";
		const std::size_t at = text.rfind(marker);
		if (at == std::string::npos)
			return false;
		std::string id = text.substr(at + marker.size());
		while (!id.empty() && (id.back() == '\n' || id.back() == '\r'))
			id.pop_back();
		if (id.empty() || id.find('\n') != std::string::npos)
			return false;
		body = text.substr(0, at);
		contentId = id;
		return true;
	}

	std::string ToValidUtf8(const std::string& text)
	{
		std::string clean;
		clean.reserve(text.size());
		const auto isTail = [&](std::size_t at) { return (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80); };
		for (std::size_t at = 0; at < text.size();)
		{
			const unsigned char lead = static_cast<unsigned char>(text[at]);
			std::size_t length = 0;
			if (lead < 0x80)
				length = 1;
			else if (lead >= 0xC2 && lead <= 0xDF)
				length = 2;
			else if (lead >= 0xE0 && lead <= 0xEF)
				length = 3;
			else if (lead >= 0xF0 && lead <= 0xF4)
				length = 4;
			bool good = length != 0;
			for (std::size_t part = 1; good && part < length; ++part)
				good = isTail(at + part);
			if (good && length == 3)
			{
				const unsigned char second = static_cast<unsigned char>(text[at + 1]);
				good = !(lead == 0xE0 && second < 0xA0) && !(lead == 0xED && second > 0x9F);   // overlong, surrogates
			}
			if (good && length == 4)
			{
				const unsigned char second = static_cast<unsigned char>(text[at + 1]);
				good = !(lead == 0xF0 && second < 0x90) && !(lead == 0xF4 && second > 0x8F);
			}
			if (good)
			{
				clean.append(text, at, length);
				at += length;
			}
			else
			{
				clean += "\xEF\xBF\xBD";
				++at;
			}
		}
		return clean;
	}

	std::string AgentClipboardText(const std::string& markdown, const std::string& pageRequest, const std::function<std::string(const std::string&)>& wrap)
	{
		static const std::string marker = "\n\nContent id: ";
		const std::size_t at = markdown.rfind(marker);
		std::string body = at == std::string::npos ? markdown : markdown.substr(0, at);
		const std::string tail = at == std::string::npos ? std::string() : markdown.substr(at);
		if (!pageRequest.empty())
			body += "\n\n" + pageRequest;
		return ToValidUtf8((wrap ? wrap(body) : body) + tail);
	}

	bool RebuildAgentPacketFromCopy(const std::string& clipboardText, const std::string& title, const std::string& kindName, const std::string& depthName, int tokens,
		const std::vector<std::string>& notIncluded, const AgentOrigin& origin, const std::string& notes, AgentPacket& packet, std::string& contentId)
	{
		std::string body;
		std::string id;
		if (!SplitContentIdLine(clipboardText, body, id))
			return false;
		AgentContext context;
		context.title = title;
		context.markdown = body;
		context.tokens = tokens;
		context.notIncluded = notIncluded;
		AgentKind kind = AgentKind::Pr;
		AgentKindFromName(kindName, kind);
		packet = BuildAgentPacket(context, kind, depthName == "large" ? AgentDepth::Large : AgentDepth::Small, origin, notes);
		contentId = id;
		return true;
	}

	Json AgentPacketToJson(const AgentPacket& packet)
	{
		Json files = Json::array();
		for (const AgentPacketFile& file : packet.files)
			files.push_back({ { "path", file.path }, { "status", file.status }, { "added", file.added }, { "removed", file.removed },
				{ "functions", file.functions }, { "patch", file.patch } });
		Json findings = Json::array();
		for (const AgentPacketFinding& finding : packet.findings)
			findings.push_back({ { "id", finding.id }, { "check", finding.check }, { "path", finding.path }, { "line", finding.line },
				{ "severity", finding.severity }, { "text", finding.text }, { "source", finding.source } });
		return { { "version", packet.version }, { "content_id", packet.contentId },
			{ "job", { { "kind", AgentJobKindName(packet.jobKind) }, { "mode", packet.jobMode } } },
			{ "task", { { "title", packet.taskTitle }, { "text", packet.taskText } } },
			{ "story", { { "id", packet.story.id }, { "title", packet.story.title }, { "state", packet.story.state },
				{ "description", packet.story.description }, { "acceptance", packet.story.acceptance } } },
			{ "origin", { { "repository", packet.origin.repository }, { "branch", packet.origin.branch }, { "base", packet.origin.base },
				{ "commit", packet.origin.commit }, { "base_commit", packet.origin.baseCommit } } },
			{ "context", { { "markdown", packet.contextMarkdown }, { "depth", packet.contextDepth }, { "tokens", packet.contextTokens },
				{ "not_included", packet.notIncluded } } },
			{ "files", files }, { "commits", packet.commits }, { "findings", findings }, { "rules", packet.rules },
			{ "limits", { { "max_steps", packet.limits.maxSteps }, { "max_retries", packet.limits.maxRetries },
				{ "token_budget", packet.limits.tokenBudget }, { "allowed_tools", packet.limits.allowedTools } } },
			{ "worktree", { { "path", packet.worktreePath }, { "branch", packet.worktreeBranch } } } };
	}

	bool AgentPacketFromJson(const std::string& text, AgentPacket& packet, std::string& error)
	{
		const Json root = Json::parse(text, nullptr, false);
		if (!root.is_object())
		{
			error = "The packet is not a JSON object";
			return false;
		}
		const auto versionField = root.find("version");
		if (versionField == root.end() || !versionField->is_number_integer())
		{
			error = "The packet has no version";
			return false;
		}
		const int version = versionField->get<int>();
		if (version > kAgentPacketVersion)
		{
			error = "This packet is version " + std::to_string(version) + "; this RedSquirrel reads up to version " + std::to_string(kAgentPacketVersion) + ". Update RedSquirrel to read it.";
			return false;
		}
		if (version < 1)
		{
			error = "The packet's version is not valid";
			return false;
		}
		AgentPacket read;
		read.version = version;
		read.contentId = Text(root, "content_id");
		if (root.contains("job") && root["job"].is_object())
		{
			const std::string kind = Text(root["job"], "kind");
			if (kind == "task")
				read.jobKind = AgentJobKind::Task;
			else if (!kind.empty() && kind != "review")
			{
				error = "Unknown job kind: " + kind;
				return false;
			}
			const std::string mode = Text(root["job"], "mode");
			if (!mode.empty())
				read.jobMode = mode;
		}
		if (root.contains("task") && root["task"].is_object())
		{
			read.taskTitle = Text(root["task"], "title");
			read.taskText = Text(root["task"], "text");
		}
		if (root.contains("story") && root["story"].is_object())
		{
			const Json& story = root["story"];
			read.story = { Integer(story, "id"), Text(story, "title"), Text(story, "state"), Text(story, "description"), Text(story, "acceptance") };
		}
		if (root.contains("origin") && root["origin"].is_object())
		{
			const Json& origin = root["origin"];
			read.origin = { Text(origin, "repository"), Text(origin, "branch"), Text(origin, "base"), Text(origin, "commit"), Text(origin, "base_commit") };
		}
		if (root.contains("context") && root["context"].is_object())
		{
			const Json& context = root["context"];
			read.contextMarkdown = Text(context, "markdown");
			const std::string depth = Text(context, "depth");
			if (!depth.empty())
				read.contextDepth = depth;
			read.contextTokens = Integer(context, "tokens");
			read.notIncluded = Strings(context, "not_included");
		}
		if (root.contains("files") && root["files"].is_array())
			for (const Json& file : root["files"])
				if (file.is_object())
					read.files.push_back({ Text(file, "path"), Text(file, "status"), Integer(file, "added"), Integer(file, "removed"), Strings(file, "functions"), Text(file, "patch") });
		read.commits = Strings(root, "commits");
		if (root.contains("findings") && root["findings"].is_array())
			for (const Json& finding : root["findings"])
				if (finding.is_object())
					read.findings.push_back({ Text(finding, "id"), Text(finding, "check"), Text(finding, "path"), Integer(finding, "line"), Text(finding, "severity"),
						Text(finding, "text"), Text(finding, "source") });
		read.rules = Text(root, "rules");
		if (root.contains("limits") && root["limits"].is_object())
		{
			const Json& limits = root["limits"];
			read.limits.maxSteps = Integer(limits, "max_steps", read.limits.maxSteps);
			read.limits.maxRetries = Integer(limits, "max_retries", read.limits.maxRetries);
			read.limits.tokenBudget = Integer(limits, "token_budget", read.limits.tokenBudget);
			if (limits.contains("allowed_tools"))
				read.limits.allowedTools = Strings(limits, "allowed_tools");
		}
		if (root.contains("worktree") && root["worktree"].is_object())
		{
			read.worktreePath = Text(root["worktree"], "path");
			read.worktreeBranch = Text(root["worktree"], "branch");
		}
		const std::string expected = AgentPacketContentId(read);
		if (!read.contentId.empty() && read.contentId != expected)
		{
			error = "The packet's content id " + read.contentId + " does not match its content (" + expected + ")";
			return false;
		}
		read.contentId = expected;
		packet = read;
		return true;
	}

	Json AgentResultToJson(const AgentResult& result)
	{
		Json findings = Json::array();
		for (const AgentResultFinding& finding : result.findings)
			findings.push_back({ { "check", finding.check }, { "path", finding.path }, { "line", finding.line }, { "severity", finding.severity }, { "text", finding.text } });
		Json commits = Json::array();
		for (const AgentResultCommit& commit : result.commits)
			commits.push_back({ { "sha", commit.sha }, { "subject", commit.subject } });
		Json journal = Json::array();
		for (const AgentResultStep& step : result.journal)
			journal.push_back({ { "step", step.step }, { "attempt", step.attempt }, { "state", step.state }, { "tokens", step.tokens }, { "note", step.note } });
		return { { "version", result.version }, { "job", result.job }, { "packet_content_id", result.packetContentId }, { "status", result.status },
			{ "findings", findings }, { "commits", commits }, { "journal", journal }, { "error", result.error } };
	}

	bool ParseAgentResult(const std::string& text, const std::string& expectedContentId, AgentJobKind kind, AgentResult& result, std::string& error)
	{
		const Json root = Json::parse(text, nullptr, false);
		if (!root.is_object())
		{
			error = "The result is not a JSON object";
			return false;
		}
		const int version = Integer(root, "version");
		if (version < 1)
		{
			error = "The result has no version";
			return false;
		}
		if (version > kAgentPacketVersion)
		{
			error = "This result is version " + std::to_string(version) + "; this RedSquirrel reads up to version " + std::to_string(kAgentPacketVersion);
			return false;
		}
		AgentResult read;
		read.version = version;
		read.job = Text(root, "job");
		read.packetContentId = Text(root, "packet_content_id");
		if (read.packetContentId != expectedContentId)
		{
			error = "The result answers packet " + (read.packetContentId.empty() ? std::string("(none)") : read.packetContentId) + ", not packet " + expectedContentId;
			return false;
		}
		read.status = Text(root, "status");
		if (read.status != "done" && read.status != "failed" && read.status != "stopped")
		{
			error = "The result's status must be done, failed or stopped";
			return false;
		}
		if (root.contains("findings") && root["findings"].is_array())
			for (const Json& finding : root["findings"])
				if (finding.is_object())
					read.findings.push_back({ Text(finding, "check"), Text(finding, "path"), Integer(finding, "line"), Text(finding, "severity"), Redacted(Text(finding, "text")) });
		if (root.contains("commits") && root["commits"].is_array())
			for (const Json& commit : root["commits"])
			{
				if (!commit.is_object() || !LooksLikeSha(Text(commit, "sha")) || Text(commit, "subject").empty())
				{
					error = "A commit of the result needs a sha and a subject";
					return false;
				}
				read.commits.push_back({ Text(commit, "sha"), Redacted(Text(commit, "subject")) });
			}
		if (kind == AgentJobKind::Review && !read.commits.empty())
		{
			error = "A review job makes no commits; the result has " + std::to_string(read.commits.size());
			return false;
		}
		if (root.contains("journal") && root["journal"].is_array())
			for (const Json& step : root["journal"])
				if (step.is_object())
					read.journal.push_back({ Integer(step, "step"), Integer(step, "attempt"), Text(step, "state"), Integer(step, "tokens"), Redacted(Text(step, "note")) });
		read.error = Redacted(Text(root, "error"));
		result = read;
		return true;
	}
}
