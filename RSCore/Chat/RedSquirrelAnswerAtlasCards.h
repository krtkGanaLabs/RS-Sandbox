#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelAnswerCard.h"
#include "RedSquirrelMeaningSearch.h"

namespace redsquirrel
{
	class CommandRegistry;
	class Database;

	// Atlas cards inside an Ask answer: the code an answer is about (what the offline meaning search found, what the model cites in
	// backticks, the files it was based on) as compact cards: name, kind, file:line, one fact from the index and how many callers
	// and callees it has. Which keys get a card is decided here (pure, unit tested); the cards are built from the index on a worker by
	// the "answer_cards" command and drawn from the result.
	inline constexpr std::size_t kMaxAnswerAtlasCards = 4;

	struct AtlasMiniCard
	{
		std::string key;        // symbol:x, file:y or module:z: what opens the Atlas page and what Copy to agent asks for
		std::string title;
		std::string kind;       // function, method, class, struct, file, module
		std::string relPath;
		int line = 0;
		std::string where;      // "motion/Axis.cpp:12 · 6 lines"
		std::string fact;       // one line from the index: the purpose, else the signature
		int callers = -1;       // -1: the card has no such list (a file or a module)
		int callees = -1;
	};

	// "Axis::Home()" and "symbol:Axis::Home" and "file:a\\b.cpp" in one form ("symbol:Axis::Home", "file:a/b.cpp"); empty for text that is no key.
	std::string NormalizeAnswerCardKey(const std::string& raw);

	// The keys an answer's text names: backticked names and paths in the order they appear (a path with a slash or a file extension is
	// a file, anything else a symbol), then the cited files. Ask-only keys are not made here: unknown names are dropped later.
	std::vector<std::string> AnswerCandidateKeys(const std::string& text, const std::vector<std::string>& citedFiles);
	// The offline answer's keys in the order of its cards (questions and the answer card's own key left out: that card is drawn already).
	std::vector<std::string> MeaningCandidateKeys(const MeaningAnswer& answer);

	// Walks the candidates in order: normalizes each, skips repeats, builds it, skips what the index does not know (an empty card, or
	// several names that fit) and stops at maxCards. `build` returns the card of a key.
	std::vector<AtlasMiniCard> PickAnswerCards(const std::vector<std::string>& candidates, const std::function<AnswerCard(const std::string& key)>& build,
		std::size_t maxCards = kMaxAnswerAtlasCards);

	AtlasMiniCard MiniCardFrom(const AnswerCard& card);
	Json AtlasMiniCardsToJson(const std::vector<AtlasMiniCard>& cards);
	std::vector<AtlasMiniCard> AtlasMiniCardsFromJson(const Json& json);

	// The command answer_cards (keys, max): the cards for those keys from the index. Run on a worker, never on the UI thread.
	void AddAnswerCardsCommand(CommandRegistry& registry, Database& database, const std::string& repositoryId, const std::filesystem::path& root);
}
