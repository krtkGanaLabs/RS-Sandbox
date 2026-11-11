#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	class Database;

	// One line of an answer card: a name that opens its page, what is known of it, and how sure the index is.
	struct AnswerCardRow
	{
		std::string label;
		std::string detail;
		std::string key;            // symbol:x, file:y, module:z; empty when it opens nothing
		double confidence = -1.0;   // 0..1 for a call the index resolved; -1 when it has none
	};

	struct AnswerCardSection
	{
		std::string id;      // callers, callees, tests, findings, bases, overrides, members, users, inside, used_by, uses, files
		std::string title;
		std::vector<AnswerCardRow> rows;
		int more = 0;        // rows left out of the card
		bool open = true;    // unfolded when the card first shows
	};

	// A compact Atlas card for an offline answer: as much as the thing asked about needs, no more. The layer says how
	// much: "line" (a tiny function: its code and where), "function", "class", "file", "module", or "choices" (several
	// names fit: pick one). The chat draws it; packets and MCP can carry the same card as JSON or Markdown.
	struct AnswerCard
	{
		std::string layer;
		std::string title;
		std::string kind;          // function, method, class, struct, file, module
		std::string key;           // what Open in Atlas opens
		std::string relPath;
		int line = 0;
		std::string where;         // "motion/Axis.cpp:12 · 6 lines"
		std::string signature;
		std::string purpose;       // the author's comment, else what the index says it does; a sentence or two
		std::vector<std::string> code;   // a tiny function's lines
		std::vector<AnswerCardSection> sections;
		std::vector<AnswerCardRow> choices;

		bool Empty() const { return layer.empty(); }
	};

	// Functions of at most this many lines show as their code and where they are, nothing more.
	inline constexpr int kAnswerCardTinyLines = 8;

	// The card for one thing: "symbol:<name>", "file:<path>" or "module:<name>". Empty when the index does not know it.
	AnswerCard BuildAnswerCard(Database& database, const std::string& repositoryId, const std::filesystem::path& root, const std::string& key,
		double minConfidence);
	// Several names fit and none is clearly meant: a card of chips to pick from (each row's key opens it).
	AnswerCard AnswerChoiceCard(const std::string& title, std::vector<AnswerCardRow> choices);

	Json AnswerCardToJson(const AnswerCard& card);
	AnswerCard AnswerCardFromJson(const Json& json);
	// The card as Markdown, for a brief or a packet.
	std::string AnswerCardMarkdown(const AnswerCard& card);
}
