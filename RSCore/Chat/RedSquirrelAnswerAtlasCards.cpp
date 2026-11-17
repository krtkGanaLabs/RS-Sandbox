#include "RedSquirrelAnswerAtlasCards.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "RedSquirrelCommand.h"
#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	namespace
	{
		constexpr double kCardConfidence = 0.4;

		bool IsNameCharacter(char letter)
		{
			return (std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_' || letter == ':' || letter == '~');
		}

		bool LooksLikePath(const std::string& text)
		{
			if (text.find('/') != std::string::npos || text.find('\\') != std::string::npos)
				return true;
			const std::size_t dot = text.rfind('.');
			if (dot == std::string::npos || dot == 0 || dot + 1 >= text.size() || text.size() - dot > 5)
				return false;
			return std::all_of(text.begin() + static_cast<std::ptrdiff_t>(dot) + 1, text.end(), [](char letter) { return std::isalnum(static_cast<unsigned char>(letter)) != 0; });
		}

		std::string Trimmed(std::string text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			text = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
			return text;
		}

		std::string FirstSentence(const std::string& text)
		{
			std::string line = Trimmed(text.substr(0, text.find('\n')));
			const std::size_t period = line.find(". ");
			if (period != std::string::npos)
				line = line.substr(0, period + 1);
			if (line.size() > 160)
				line = line.substr(0, 157) + "...";
			return line;
		}

		int SectionCount(const AnswerCard& card, const char* id)
		{
			for (const AnswerCardSection& section : card.sections)
				if (section.id == id)
					return (static_cast<int>(section.rows.size()) + section.more);
			return 0;
		}
	}

	std::string NormalizeAnswerCardKey(const std::string& raw)
	{
		std::string text = Trimmed(raw);
		std::string prefix;
		for (const char* known : { "symbol:", "file:", "module:" })
		{
			const std::string name = known;
			if (text.compare(0, name.size(), name) == 0)
			{
				prefix = name;
				text = Trimmed(text.substr(name.size()));
				break;
			}
		}
		// A call written with its brackets: Axis::Home() names Axis::Home.
		const std::size_t bracket = text.find('(');
		if (bracket != std::string::npos && (prefix.empty() || prefix == "symbol:"))
			text = Trimmed(text.substr(0, bracket));
		std::replace(text.begin(), text.end(), '\\', '/');
		if (text.empty() || text.find(' ') != std::string::npos)
			return {};
		if (prefix.empty())
			prefix = LooksLikePath(text) ? "file:" : "symbol:";
		if (prefix == "symbol:" && !std::all_of(text.begin(), text.end(), IsNameCharacter))
			return {};
		return (prefix + text);
	}

	std::vector<std::string> AnswerCandidateKeys(const std::string& text, const std::vector<std::string>& citedFiles)
	{
		std::vector<std::string> keys;
		bool fenced = false;
		std::size_t at = 0;
		while (at < text.size())
		{
			if (text.compare(at, 3, "```") == 0)
			{
				fenced = !fenced;
				at += 3;
				continue;
			}
			if (text[at] == '`' && !fenced)
			{
				const std::size_t close = text.find('`', at + 1);
				if (close == std::string::npos)
					break;
				const std::string key = NormalizeAnswerCardKey(text.substr(at + 1, close - at - 1));
				if (!key.empty())
					keys.push_back(key);
				at = close + 1;
				continue;
			}
			++at;
		}
		for (const std::string& file : citedFiles)
			if (!file.empty())
				keys.push_back("file:" + file);
		return keys;
	}

	std::vector<std::string> MeaningCandidateKeys(const MeaningAnswer& answer)
	{
		std::vector<std::string> keys;
		for (const MeaningCard& card : answer.cards)
		{
			if (card.key.empty() || card.key.rfind("ask:", 0) == 0 || card.kind == "question" || card.key == answer.card.key)
				continue;
			keys.push_back(card.key);
		}
		return keys;
	}

	AtlasMiniCard MiniCardFrom(const AnswerCard& card)
	{
		AtlasMiniCard mini;
		mini.key = card.key;
		mini.title = card.title;
		mini.kind = card.kind.empty() ? card.layer : card.kind;
		mini.relPath = card.relPath;
		mini.line = card.line;
		mini.where = card.where.empty() && !card.relPath.empty() ? card.relPath + (card.line > 0 ? ":" + std::to_string(card.line) : std::string()) : card.where;
		mini.fact = FirstSentence(!card.purpose.empty() ? card.purpose : card.signature);
		const bool callable = (card.layer == "function" || card.layer == "line" || card.kind == "function" || card.kind == "method");
		if (callable)
		{
			mini.callers = SectionCount(card, "callers");
			mini.callees = SectionCount(card, "callees");
		}
		return mini;
	}

	std::vector<AtlasMiniCard> PickAnswerCards(const std::vector<std::string>& candidates, const std::function<AnswerCard(const std::string& key)>& build,
		std::size_t maxCards)
	{
		std::vector<AtlasMiniCard> cards;
		std::set<std::string> seen;
		for (const std::string& candidate : candidates)
		{
			if (cards.size() >= maxCards)
				break;
			const std::string key = NormalizeAnswerCardKey(candidate);
			if (key.empty() || !seen.insert(key).second)
				continue;
			const AnswerCard card = build(key);
			if (card.Empty() || card.layer == "choices")
				continue;   // the index does not know it, or says several names fit: no card is better than a wrong one
			AtlasMiniCard mini = MiniCardFrom(card);
			if (mini.key.empty())
				mini.key = key;
			// Two names can lead to one page (a name and its file:line): one card for it.
			if (!seen.insert("page:" + mini.key).second)
				continue;
			cards.push_back(std::move(mini));
		}
		return cards;
	}

	Json AtlasMiniCardsToJson(const std::vector<AtlasMiniCard>& cards)
	{
		Json list = Json::array();
		for (const AtlasMiniCard& card : cards)
			list.push_back({ { "key", card.key }, { "title", card.title }, { "kind", card.kind }, { "relPath", card.relPath }, { "line", card.line },
				{ "where", card.where }, { "fact", card.fact }, { "callers", card.callers }, { "callees", card.callees } });
		return list;
	}

	std::vector<AtlasMiniCard> AtlasMiniCardsFromJson(const Json& json)
	{
		std::vector<AtlasMiniCard> cards;
		if (!json.is_array())
			return cards;
		for (const Json& entry : json)
		{
			if (!entry.is_object())
				continue;
			AtlasMiniCard card;
			card.key = entry.value("key", "");
			card.title = entry.value("title", "");
			card.kind = entry.value("kind", "");
			card.relPath = entry.value("relPath", "");
			card.line = entry.value("line", 0);
			card.where = entry.value("where", "");
			card.fact = entry.value("fact", "");
			card.callers = entry.value("callers", -1);
			card.callees = entry.value("callees", -1);
			if (!card.key.empty())
				cards.push_back(std::move(card));
		}
		return cards;
	}

	void AddAnswerCardsCommand(CommandRegistry& registry, Database& database, const std::string& repositoryId, const std::filesystem::path& root)
	{
		Database* index = &database;
		registry.Add({ "code", "answer_cards", "The Atlas cards for the code an answer is about, from the index: name, kind, file:line, one fact, callers and callees. "
			"keys: symbol:x, file:y or module:z in the order to try; names the index does not know are skipped.",
			{ CommandParameter{ "keys", ParameterKind::List, "symbol:x, file:y or module:z", true, Json::array(), {}, {}, {} },
				CommandParameter{ "max", ParameterKind::Integer, "How many cards at most", false, static_cast<int>(kMaxAnswerAtlasCards), {}, 1.0, {} } },
			CommandTier::Navigate, [index, repositoryId, root](const Json& arguments)
			{
				std::vector<std::string> keys;
				for (const Json& key : arguments["keys"])
					if (key.is_string() && keys.size() < 40)
						keys.push_back(key.get<std::string>());
				const int most = (std::max)(1, (std::min)(12, arguments["max"].get<int>()));
				const std::vector<AtlasMiniCard> cards = PickAnswerCards(keys,
					[&](const std::string& key) { return BuildAnswerCard(*index, repositoryId, root, key, kCardConfidence); }, static_cast<std::size_t>(most));
				CommandResult result;
				result.data = AtlasMiniCardsToJson(cards);
				for (const AtlasMiniCard& card : cards)
					result.text += card.title + "  " + card.where + "\n";
				return result;
			} });
	}
}
