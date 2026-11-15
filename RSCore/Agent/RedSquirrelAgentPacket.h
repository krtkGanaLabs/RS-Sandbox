#pragma once

// The agent packet: the one versioned job input for every executor (local engine, API model, external agent over MCP), and
// the result intake that every executor answers with. The packet is built from what Copy to agent already builds (the same
// AgentContext), so the clipboard text and the sent packet carry the same content id. Pure data and text: no files, no
// network. Plan: docs/plans/agentpacket.md.

#include <functional>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

#include "RedSquirrelAgentContext.h"

namespace redsquirrel
{
	constexpr int kAgentPacketVersion = 1;

	struct AgentPacketStory
	{
		int id = 0;
		std::string title;
		std::string state;
		std::string description;
		std::string acceptance;
	};

	struct AgentPacketOrigin
	{
		std::string repository;
		std::string branch;
		std::string base;
		std::string commit;       // short
		std::string baseCommit;   // short
	};

	struct AgentPacketFile
	{
		std::string path;
		std::string status;
		int added = 0;
		int removed = 0;
		std::vector<std::string> functions;
		std::string patch;
	};

	struct AgentPacketFinding
	{
		std::string id;
		std::string check;
		std::string path;
		int line = 0;
		std::string severity;
		std::string text;
		std::string source;   // check, analyser, earlier agent
	};

	struct AgentPacketLimits
	{
		int maxSteps = 6;
		int maxRetries = 2;
		int tokenBudget = 20000;
		std::vector<std::string> allowedTools = { "read" };   // classes: read, change (approve is never offered to an agent)
	};

	enum class AgentJobKind { Review, Task };
	const char* AgentJobKindName(AgentJobKind kind);   // "review", "task"

	struct AgentPacket
	{
		int version = kAgentPacketVersion;
		std::string contentId;       // 12 hex; set by FinishAgentPacket, checked when a packet is read
		AgentJobKind jobKind = AgentJobKind::Review;
		std::string jobMode = "step";   // "step" or "auto" (auto is refused for now)
		std::string taskTitle;
		std::string taskText;        // what is asked: the person's notes
		AgentPacketStory story;
		AgentPacketOrigin origin;
		std::string contextMarkdown;
		std::string contextDepth = "small";
		int contextTokens = 0;
		std::vector<std::string> notIncluded;
		std::vector<AgentPacketFile> files;
		std::vector<std::string> commits;
		std::vector<AgentPacketFinding> findings;
		std::string rules;
		AgentPacketLimits limits;
		std::string worktreePath;     // task only
		std::string worktreeBranch;   // task only: agent/<job>-<id>
	};

	// The first 12 hex of the SHA-256 of the canonical text of task, context, files, findings and rules. The canonical text is
	// made from the fields, in a fixed order, never from a JSON text, so the order of keys in a file does not matter.
	std::string AgentPacketContentId(const AgentPacket& packet);
	// Cuts secrets from every text of the packet (RedactSecrets, like the clipboard path) and sets contentId.
	void FinishAgentPacket(AgentPacket& packet);

	// The packet that goes with a Copy to agent context: the same text, redacted, with its id. notes: the person's own notes.
	AgentPacket BuildAgentPacket(const AgentContext& context, AgentKind kind, AgentDepth depth, const AgentOrigin& origin, const std::string& notes,
		AgentJobKind jobKind = AgentJobKind::Review);

	// What the UI does with a copied clipboard text and the parts the context command answered with: splits off the id line and rebuilds
	// the packet, so it gets the id the clipboard carries. Pure and thread-safe (it redacts and hashes the whole text, so it belongs on
	// a lane, never in a frame). False when the text has no id line.
	bool RebuildAgentPacketFromCopy(const std::string& clipboardText, const std::string& title, const std::string& kindName, const std::string& depthName, int tokens,
		const std::vector<std::string>& notIncluded, const AgentOrigin& origin, const std::string& notes, AgentPacket& packet, std::string& contentId);

	// The clipboard text: the context Markdown, then a "Content id: <id>" line. A pure function of the packet.
	std::string RenderAgentPacketMarkdown(const AgentPacket& packet);
	// Splits a clipboard text made by RenderAgentPacketMarkdown into the body and the id; false when it has no id line.
	bool SplitContentIdLine(const std::string& text, std::string& body, std::string& contentId);

	// The text Copy to agent puts on the clipboard: the prompt contexts' headers and footers (wrap) around the context body, the page
	// request (when given) at the end of the body, and the "Content id:" line still last, untouched. Every byte is valid UTF-8, so what
	// the clipboard holds reads back equal. Pure.
	std::string AgentClipboardText(const std::string& markdown, const std::string& pageRequest, const std::function<std::string(const std::string&)>& wrap);
	// The text with every byte that is not valid UTF-8 (a cut inside a character, a Latin-1 comment in a source file) replaced by U+FFFD.
	std::string ToValidUtf8(const std::string& text);

	nlohmann::json AgentPacketToJson(const AgentPacket& packet);
	// A reader refuses a higher version with a clear message, ignores unknown fields of its own version and refuses a content_id
	// that does not match the content.
	bool AgentPacketFromJson(const std::string& text, AgentPacket& packet, std::string& error);

	// ---- Result intake (all executors) ------------------------------------------------------------------------------------

	struct AgentResultFinding
	{
		std::string check;
		std::string path;
		int line = 0;
		std::string severity;
		std::string text;
	};

	struct AgentResultCommit
	{
		std::string sha;
		std::string subject;
	};

	struct AgentResultStep
	{
		int step = 0;
		int attempt = 0;
		std::string state;   // done, retried, escalated
		int tokens = 0;
		std::string note;
	};

	struct AgentResult
	{
		int version = kAgentPacketVersion;
		std::string job;
		std::string packetContentId;
		std::string status;   // done, failed, stopped
		std::vector<AgentResultFinding> findings;
		std::vector<AgentResultCommit> commits;
		std::vector<AgentResultStep> journal;
		std::string error;
	};

	nlohmann::json AgentResultToJson(const AgentResult& result);
	// Checks: version, status, packet_content_id equals expectedContentId, a Review result has no commits, a commit has a sha and a
	// subject; findings, notes and the error are redacted again.
	bool ParseAgentResult(const std::string& text, const std::string& expectedContentId, AgentJobKind kind, AgentResult& result, std::string& error);
}
