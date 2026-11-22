#include "RedSquirrelMeaningSearch.h"
#include "RedSquirrelAnswerAtlasCards.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <regex>
#include <set>
#include <sstream>
#include <unordered_map>

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelLog.h"

namespace redsquirrel
{
	extern const char* const kBuiltInPhrasebook;

	namespace
	{
		// Calls an answer card lists: the same floor as the Atlas pages.
		constexpr double kCardConfidence = 0.4;

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		bool StartsWith(const std::string& text, const std::string& prefix)
		{
			return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
		}

		bool EndsWith(const std::string& text, const std::string& suffix)
		{
			return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
		}

		void ReplaceAll(std::string& text, const std::string& from, const std::string& to)
		{
			for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
				text.replace(at, from.size(), to);
		}

		// The question as the patterns expect it: lower case, single spaces, no closing mark, no "please".
		std::string NormalQuestion(const std::string& question)
		{
			std::string text;
			for (char letter : Lower(Trim(question)))
			{
				if (letter == '\t' || letter == '\n' || letter == ',' || letter == ';')
					letter = ' ';   // "please, who calls x" reads as "please who calls x"
				if (!(letter == ' ' && !text.empty() && text.back() == ' '))
					text.push_back(letter);
			}
			while (!text.empty() && (text.back() == '?' || text.back() == '!' || text.back() == '.' || text.back() == ' '))
				text.pop_back();
			// Closers that ask nothing either: "show me x please".
			for (const char* closer : { " please", " pls", " thanks", " thank you" })
				if (text.size() > std::strlen(closer) && text.compare(text.size() - std::strlen(closer), std::string::npos, closer) == 0)
					text.resize(text.size() - std::strlen(closer));
			// Openers that ask nothing themselves, as many as there are: "hey, can you tell me who calls x".
			static const char* const kOpeners[] = { "please ", "can you tell me ", "could you tell me ", "can you show me ", "tell me ",
				"i want to know ", "i would like to know ", "do you know ", "quick question ", "question ", "can you ", "could you ",
				"would you ", "hey ", "hi ", "ok ", "okay ", "so " };
			for (bool stripped = true; stripped;)
			{
				stripped = false;
				for (const char* opener : kOpeners)
					if (StartsWith(text, opener))
					{
						text = text.substr(std::string(opener).size());
						stripped = true;
					}
			}
			return text;
		}

		// The subject as written: no quotes or backticks, no "the function" around it, no "()".
		std::string CleanSubject(std::string subject)
		{
			subject.erase(std::remove_if(subject.begin(), subject.end(), [](char letter) { return letter == '`' || letter == '"' || letter == '\''; }),
				subject.end());
			subject = Trim(subject);
			for (bool changed = true; changed;)
			{
				changed = false;
				for (const char* lead : { "the ", "a ", "an ", "function ", "method ", "class ", "struct ", "file ", "folder ", "member ", "variable " })
					if (StartsWith(subject, lead))
					{
						subject = subject.substr(std::string(lead).size());
						changed = true;
					}
				for (const char* tail : { " function", " method", " class", " struct", " file", " folder", " member", " variable", "()" })
					if (EndsWith(subject, tail) && subject.size() > std::string(tail).size())
					{
						subject.resize(subject.size() - std::string(tail).size());
						changed = true;
					}
			}
			return Trim(subject);
		}

		// A pattern as a regular expression: {x} is the one capture, [a] optional, (a|b) a choice.
		std::regex PatternRegex(const std::string& pattern)
		{
			std::string text;
			for (std::size_t at = 0; at < pattern.size(); ++at)
			{
				const char letter = pattern[at];
				if (pattern.compare(at, 3, "{x}") == 0)
				{
					text += "(.+?)";
					at += 2;
				}
				else if (letter == '[')
				{
					const std::size_t close = pattern.find(']', at);
					const std::string inner = pattern.substr(at + 1, close - at - 1);
					const bool spaceAfter = close + 1 < pattern.size() && pattern[close + 1] == ' ';
					text += "(?:(?:" + inner + ")" + (spaceAfter ? " " : "") + ")?";
					at = close + (spaceAfter ? 1 : 0);
				}
				else if (letter == '(' && (at + 1 >= pattern.size() || pattern[at + 1] != '?'))
					text += "(?:";
				else if (letter == '.' || letter == '+' || letter == '^' || letter == '$' || letter == '{' || letter == '}' || letter == '\\')
					text += std::string("\\") + letter;
				else
					text.push_back(letter);
			}
			// A space before an optional group may go with it: "where is {x} called [from]".
			ReplaceAll(text, " (?:(?:", " ?(?:(?:");
			return std::regex("^" + text + "$", std::regex::ECMAScript | std::regex::optimize);
		}

		PhraseEntry EntryFromJson(const Json& json, const std::string& source)
		{
			PhraseEntry entry;
			entry.id = json.value("id", "");
			for (const Json& pattern : json.value("patterns", Json::array()))
				if (pattern.is_string())
					entry.patterns.push_back(Lower(pattern.get<std::string>()));
			entry.slot = json.value("slot", "none");
			entry.command = json.value("command", "");
			entry.arguments = json.value("arguments", Json::object());
			entry.picture = json.value("picture", "");
			entry.say = json.value("say", "");
			entry.none = json.value("none", "");
			for (const Json& next : json.value("next", Json::array()))
				if (next.is_string())
					entry.next.push_back(next.get<std::string>());
			entry.filter = json.value("filter", "");
			entry.source = source;
			return entry;
		}

		Json Filled(const Json& value, const std::string& subject)
		{
			if (value.is_string())
			{
				std::string text = value.get<std::string>();
				ReplaceAll(text, "{x}", subject);
				return text;
			}
			if (value.is_object())
			{
				Json filled = Json::object();
				for (auto item = value.begin(); item != value.end(); ++item)
					filled[item.key()] = Filled(item.value(), subject);
				return filled;
			}
			return value;
		}

		std::string KeyFor(const std::string& kind, const std::string& name, const std::string& relPath)
		{
			if (kind == "file")
				return ("file:" + relPath);
			if (kind == "folder")
				return ("module:" + name);
			if (name.empty())
				return relPath.empty() ? std::string() : "file:" + relPath;
			return ("symbol:" + name);
		}

		const std::set<std::string> kKinds = { "function", "method", "class", "struct", "field", "macro", "enum", "variable", "namespace",
			"typedef", "union", "constructor", "destructor", "file", "module" };

		const std::set<std::string> kStopWords = { "the", "a", "an", "is", "are", "where", "what", "how", "do", "does", "we", "our", "handle",
			"handled", "handles", "code", "for", "of", "in", "to", "and", "with", "about", "which", "who", "function",
			"functions", "class", "classes", "be", "it", "this", "that", "on", "by", "from", "logic", "implemented", "any", "anything", "i" };

		std::string Plural(std::size_t count, const char* one, const char* many)
		{
			return (count == 1 ? std::string(one) : std::string(many));
		}
	}

	std::string MeaningStem(const std::string& word)
	{
		std::string stem = Lower(word);
		if (stem.size() > 5 && EndsWith(stem, "ing"))
			stem.resize(stem.size() - 3);
		else if (stem.size() > 4 && EndsWith(stem, "ies"))
			stem = stem.substr(0, stem.size() - 3) + "y";
		else if (stem.size() > 4 && EndsWith(stem, "es") && (EndsWith(stem, "ses") || EndsWith(stem, "xes") || EndsWith(stem, "ches")))
			stem.resize(stem.size() - 2);
		else if (stem.size() > 3 && EndsWith(stem, "s") && !EndsWith(stem, "ss"))
			stem.resize(stem.size() - 1);
		else if (stem.size() > 5 && EndsWith(stem, "ed"))
			stem.resize(stem.size() - 2);
		return stem;
	}

	std::vector<std::string> NameWords(const std::string& name)
	{
		std::vector<std::string> words;
		std::string current;
		const auto flush = [&]
		{
			if (current.size() > 1)
				words.push_back(MeaningStem(current));
			current.clear();
		};
		for (std::size_t at = 0; at < name.size(); ++at)
		{
			const char letter = name[at];
			if (!std::isalnum(static_cast<unsigned char>(letter)))
			{
				flush();
				continue;
			}
			// A new word at a capital after a small letter (resetHoming), or at the last capital of a run (HTTPServer).
			if (!current.empty() && std::isupper(static_cast<unsigned char>(letter)))
			{
				const bool afterSmall = std::islower(static_cast<unsigned char>(current.back())) || std::isdigit(static_cast<unsigned char>(current.back()));
				const bool runEnds = at + 1 < name.size() && std::islower(static_cast<unsigned char>(name[at + 1])) && std::isupper(static_cast<unsigned char>(current.back()));
				if (afterSmall || runEnds)
					flush();
			}
			current.push_back(letter);
		}
		flush();
		return words;
	}

	Json MeaningAnswerToJson(const MeaningAnswer& answer)
	{
		Json cards = Json::array();
		for (const MeaningCard& card : answer.cards)
		{
			Json item = { { "kind", card.kind }, { "title", card.title }, { "detail", card.detail }, { "path", card.relPath }, { "line", card.line },
				{ "group", card.group }, { "key", card.key } };
			if (!card.variants.empty())
				item["variants"] = card.variants;
			if (card.familySize > 1)
			{
				item["familySize"] = card.familySize;
				item["familyWords"] = card.familyWords;
			}
			cards.push_back(std::move(item));
		}
		Json json = { { "question", answer.question }, { "entry", answer.entry }, { "subject", answer.subject }, { "summary", answer.summary },
			{ "cards", cards }, { "picture", answer.picture }, { "pictureTarget", answer.pictureTarget }, { "next", answer.next },
			{ "text", answer.text }, { "understood", answer.understood } };
		if (!answer.card.Empty())
			json["card"] = AnswerCardToJson(answer.card);
		return json;
	}

	MeaningAnswer MeaningAnswerFromJson(const Json& json)
	{
		MeaningAnswer answer;
		answer.question = json.value("question", "");
		answer.entry = json.value("entry", "");
		answer.subject = json.value("subject", "");
		answer.summary = json.value("summary", "");
		for (const Json& card : json.value("cards", Json::array()))
			answer.cards.push_back({ card.value("kind", ""), card.value("title", ""), card.value("detail", ""), card.value("path", ""),
				card.value("line", 0), card.value("group", ""), card.value("key", ""), card.value("variants", std::vector<std::string>{}),
				card.value("familySize", std::size_t{ 0 }), card.value("familyWords", std::vector<std::string>{}) });
		answer.picture = json.value("picture", "");
		answer.pictureTarget = json.value("pictureTarget", "");
		for (const Json& next : json.value("next", Json::array()))
			if (next.is_string())
				answer.next.push_back(next.get<std::string>());
		answer.text = json.value("text", "");
		answer.understood = json.value("understood", true);
		answer.card = AnswerCardFromJson(json.value("card", Json()));
		return answer;
	}

	Phrasebook::Phrasebook()
	{
		const Json book = Json::parse(kBuiltInPhrasebook, nullptr, false);
		if (book.is_object())
			Merge(book, "built-in");
		else
			Log(LogLevel::Error, "The built-in phrasebook does not parse");
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// Only in a build with the APACE link: "run DemoRun" opens the run card, with no model involved.
		Merge(Json::parse(R"json({ "entries": [ { "id": "apace_run", "slot": "text", "command": "apace_run", "arguments": {},
			"patterns": ["(run|start|simulate) [the] process {x}", "(run|start|simulate) {x} in apace", "(run|start|simulate) {x}",
				"(run|start|simulate) (the|a) process"] } ] })json", nullptr, false), "built-in");
#endif
	}

	void Phrasebook::Merge(const Json& book, const std::string& source)
	{
		const Json words = book.value("synonyms", Json::object());
		for (auto item = words.begin(); item != words.end(); ++item)
			for (const Json& word : item.value())
				if (word.is_string())
					synonyms[MeaningStem(item.key())].push_back(MeaningStem(word.get<std::string>()));
		const Json fetch = book.value("fetch", Json::object());
		for (const Json& word : fetch.value("ignore", Json::array()))
			if (word.is_string())
				ignored.insert(Lower(word.get<std::string>()));
		for (const Json& json : fetch.value("objects", Json::array()))
		{
			FetchObject object{ json.value("id", std::string()), {}, json.value("entry", std::string()), source };
			for (const Json& word : json.value("words", Json::array()))
				if (word.is_string())
					object.words.push_back(Lower(word.get<std::string>()));
			if (object.id.empty() || object.words.empty())
				continue;
			const auto same = std::find_if(fetchObjects.begin(), fetchObjects.end(), [&](const FetchObject& other) { return other.id == object.id; });
			if (same != fetchObjects.end())
				*same = std::move(object);
			else
				fetchObjects.push_back(std::move(object));
		}
		for (const Json& json : book.value("entries", Json::array()))
		{
			PhraseEntry entry = EntryFromJson(json, source);
			if (entry.id.empty() || entry.patterns.empty() || entry.command.empty())
				continue;
			const auto same = std::find_if(entries.begin(), entries.end(), [&](const PhraseEntry& other) { return other.id == entry.id; });
			if (same != entries.end())
				*same = std::move(entry);   // the team's or yours replaces the built-in one
			else
				entries.push_back(std::move(entry));
		}
	}

	std::optional<Phrasebook::Request> Phrasebook::FindRequest(const std::string& question) const
	{
		// Words only: "PR-1054," and "pr 1054" read the same. Slashes, dots and underscores stay, they are in names.
		std::string text;
		for (const char letter : question)
		{
			const unsigned char code = static_cast<unsigned char>(letter);
			text.push_back(std::isalnum(code) || letter == '/' || letter == '_' || letter == '.' || letter == ':' || letter == '-' ? static_cast<char>(std::tolower(code)) : ' ');
		}
		std::vector<std::string> words;
		std::istringstream stream(text);
		for (std::string word; stream >> word;)
		{
			while (!word.empty() && (word.back() == '.' || word.back() == ':' || word.back() == '-'))
				word.pop_back();
			// "PR-1054" and "US-1175" are a keyword and a number; "feature/backend-timing" stays one name.
			static const std::regex tagged(R"(^([a-z]+)-(\d+)$)");
			std::smatch parts;
			if (std::regex_match(word, parts, tagged))
			{
				if (parts[1].str() == "us")
				{
					words.push_back("user");   // US-1733: a user story, not the word "us"
					words.push_back("story");
				}
				else
					words.push_back(parts[1].str());
				words.push_back(parts[2].str());
			}
			else if (!word.empty())
				words.push_back(word);
		}
		// The longest keyword found wins: "user story" before "story", "pull request" before "request".
		const FetchObject* best = nullptr;
		std::size_t bestAt = 0;
		std::size_t bestLength = 0;
		for (const FetchObject& object : fetchObjects)
			for (const std::string& keyword : object.words)
			{
				std::vector<std::string> parts;
				std::istringstream keywordStream(keyword);
				for (std::string part; keywordStream >> part;)
					parts.push_back(part);
				for (std::size_t at = 0; !parts.empty() && at + parts.size() <= words.size(); ++at)
					if (std::equal(parts.begin(), parts.end(), words.begin() + static_cast<std::ptrdiff_t>(at)) && parts.size() > bestLength)
					{
						best = &object;
						bestAt = at;
						bestLength = parts.size();
					}
			}
		if (best == nullptr)
			return std::nullopt;
		Request request{ best, "" };
		for (std::size_t at = 0; at < words.size(); ++at)
		{
			if ((at >= bestAt && at < bestAt + bestLength) || ignored.count(words[at]) > 0)
				continue;
			request.subject += (request.subject.empty() ? "" : " ") + words[at];
		}
		return request;
	}

	bool Phrasebook::MergeFile(const std::filesystem::path& file, const std::string& source)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
			return false;
		std::stringstream text;
		text << stream.rdbuf();
		const Json book = Json::parse(text.str(), nullptr, false);
		if (!book.is_object())
		{
			Log(LogLevel::Warning, "The phrasebook " + file.string() + " is not valid JSON; it is left out");
			return false;
		}
		Merge(book, source);
		return true;
	}

	std::optional<Phrasebook::Match> Phrasebook::Find(const std::string& question) const
	{
		const std::string text = NormalQuestion(question);
		if (text.empty())
			return std::nullopt;
		std::optional<Match> best;
		for (const PhraseEntry& entry : entries)
			for (const std::string& pattern : entry.patterns)
			{
				std::smatch found;
				try
				{
					if (!std::regex_match(text, found, PatternRegex(pattern)))
						continue;
				}
				catch (const std::regex_error&)
				{
					continue;   // a pattern the team wrote badly is skipped, never fatal
				}
				const std::string subject = found.size() > 1 ? CleanSubject(found[1].str()) : std::string();
				if (pattern.find("{x}") != std::string::npos && subject.empty())
					continue;
				const int strength = static_cast<int>(text.size() - (found.size() > 1 ? found[1].length() : 0));
				if (!best || strength > best->strength)
					best = Match{ &entry, subject, found.size() > 1 ? Trim(found[1].str()) : std::string(), strength };
			}
		return best;
	}

	bool Phrasebook::Teach(const std::filesystem::path& file, const std::string& pattern, const std::string& command, const std::string& argument,
		const std::string& slot)
	{
		Json book = Json::object();
		{
			std::ifstream stream(file, std::ios::binary);
			std::stringstream text;
			text << stream.rdbuf();
			const Json saved = Json::parse(text.str(), nullptr, false);
			if (saved.is_object())
				book = saved;
		}
		if (!book.contains("entries") || !book["entries"].is_array())
			book["entries"] = Json::array();
		Json arguments = Json::object();
		if (!argument.empty())
			arguments[argument] = "{x}";
		book["entries"].push_back({ { "id", "taught-" + std::to_string(book["entries"].size() + 1) }, { "patterns", Json::array({ Lower(pattern) }) },
			{ "slot", slot }, { "command", command }, { "arguments", arguments } });
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		stream << book.dump(1);
		return static_cast<bool>(stream);
	}

	std::vector<MeaningCard> CardsFromCommand(const Json& data, const std::string& text, const std::string& defaultKind)
	{
		std::vector<MeaningCard> cards;
		// Data first: any object with a path is a card; the key it sat under is its group.
		const std::function<void(const Json&, const std::string&)> walk = [&](const Json& value, const std::string& group)
		{
			if (value.is_array())
			{
				for (const Json& item : value)
					walk(item, group);
				return;
			}
			if (!value.is_object())
				return;
			if (value.contains("path") && value["path"].is_string())
			{
				MeaningCard card;
				card.relPath = value["path"].get<std::string>();
				card.line = value.value("line", 0);
				card.kind = value.value("kind", defaultKind);
				card.title = value.value("name", value.value("qualified_name", value.value("heading", card.relPath)));
				if (card.title == card.relPath && !value.contains("kind"))
				{
					// Only a path: a file, titled by its name with the folder below.
					card.kind = "file";
					const std::size_t slash = card.relPath.find_last_of('/');
					card.title = slash == std::string::npos ? card.relPath : card.relPath.substr(slash + 1);
				}
				card.group = group;
				card.detail = card.relPath + (card.line > 0 ? ":" + std::to_string(card.line) : "");
				if (const double confidence = value.value("confidence", 1.0); confidence < 0.8)
					card.detail += "  ·  uncertain, " + std::to_string(static_cast<int>(confidence * 100.0)) + "%";
				card.key = KeyFor(card.kind, card.kind == "file" || card.title == card.relPath ? std::string() : card.title, card.relPath);
				cards.push_back(std::move(card));
				return;
			}
			for (auto item = value.begin(); item != value.end(); ++item)
				walk(item.value(), item.key());
		};
		if (!data.is_null())
			walk(data, "");
		if (!cards.empty())
			return cards;
		// Then the text: "# Heading" lines, "## path:line heading" document hits, "[kind] name  path:line  (extra)" lines.
		static const std::regex document(R"(^## ([^\s:]+):(\d{1,9})\s*(.*)$)");
		static const std::regex line(R"(^(.*?\S)\s{2,}([^\s:]+\.[A-Za-z0-9]+):(\d{1,9})\s*(.*)$)");
		std::istringstream lines(text);
		std::string row;
		std::string group;
		while (std::getline(lines, row))
		{
			if (StartsWith(row, "# "))
			{
				group = Trim(row.substr(2));
				continue;
			}
			std::smatch found;
			if (std::regex_match(row, found, document))
			{
				// find_text gives "## path:line" then the lines around it, the hit marked ">": a line card titled by it.
				const bool textHit = defaultKind == "line";
				const std::string heading = Trim(found[3].str());
				cards.push_back({ textHit ? "line" : "doc", heading.empty() ? found[1].str() : heading, found[1].str() + ":" + found[2].str(), found[1].str(),
					std::stoi(found[2].str()), textHit ? "Lines" : "Docs", "file:" + found[1].str() + (textHit ? "@code:" + found[2].str() : std::string()) });
				continue;
			}
			if (defaultKind == "line" && StartsWith(row, ">") && !cards.empty() && cards.back().kind == "line")
			{
				const std::size_t bar = row.find('|');
				if (bar != std::string::npos && !Trim(row.substr(bar + 1)).empty())
					cards.back().title = Trim(row.substr(bar + 1));
				continue;
			}
			if (!std::regex_match(row, found, line))
				continue;
			MeaningCard card;
			std::string name = Trim(found[1].str());
			card.kind = defaultKind;
			if (const std::size_t space = name.find(' '); space != std::string::npos && kKinds.count(name.substr(0, space)) > 0)
			{
				card.kind = name.substr(0, space);
				name = Trim(name.substr(space + 1));
			}
			card.title = name;
			card.relPath = found[2].str();
			card.line = std::stoi(found[3].str());
			card.group = group;
			card.detail = card.relPath + ":" + found[3].str() + (found[4].length() > 0 ? "  ·  " + Trim(found[4].str()) : "");
			card.key = KeyFor(card.kind, card.title, card.relPath);
			cards.push_back(std::move(card));
		}
		return cards;
	}

	MeaningSearch::MeaningSearch(Database& database, const CommandRegistry& commands, std::string repositoryId, std::filesystem::path root)
		: database(database), commands(commands), repositoryId(std::move(repositoryId)), root(std::move(root))
	{
	}

	// Every definition's words, once per index: what the ranker reads, plus how rare each word is and which words keep
	// company (the word map: "backend" with "device" and "registry"). Built again when the index changes size.
	void MeaningSearch::Load()
	{
		Connection& connection = database.ForThisThread();
		Statement counted = connection.Prepare("SELECT COUNT(*) FROM symbols WHERE repo_id = ?");
		counted.Bind(1, repositoryId);
		const std::int64_t count = counted.Step() ? counted.Int(0) : 0;
		if (count == loadedCount)
			return;
		loadedCount = count;
		named.clear();
		weight.clear();
		company.clear();
		Statement row = connection.Prepare("SELECT s.name, s.qualified_name, s.kind, f.rel_path, s.start_line FROM symbols s JOIN files f ON f.id = s.file_id "
			"WHERE s.repo_id = ? AND s.is_definition = 1");
		row.Bind(1, repositoryId);
		std::unordered_map<std::string, int> seen;
		std::unordered_map<std::string, std::unordered_map<std::string, int>> pairs;
		while (row.Step())
		{
			Named entry{ row.Text(0), row.Text(1), row.Text(2), row.Text(3), static_cast<int>(row.Int(4)), {}, {} };
			entry.words = NameWords(entry.qualified);
			entry.pathWords = NameWords(entry.relPath);
			std::set<std::string> distinct(entry.words.begin(), entry.words.end());
			for (const std::string& word : distinct)
				++seen[word];
			if (distinct.size() <= 6)
				for (const std::string& first : distinct)
					for (const std::string& second : distinct)
						if (first != second)
							++pairs[first][second];
			named.push_back(std::move(entry));
		}
		const double total = static_cast<double>((std::max)(std::size_t(1), named.size()));
		for (const auto& [word, times] : seen)
			weight[word] = std::log(total / (1.0 + times)) + 1.0;
		for (auto& [word, partners] : pairs)
		{
			std::vector<std::pair<int, std::string>> ranked;
			for (const auto& [partner, times] : partners)
				if (times >= 3 && seen[partner] < total / 20.0)
					ranked.push_back({ times, partner });
			std::sort(ranked.rbegin(), ranked.rend());
			for (std::size_t index = 0; index < ranked.size() && index < 3; ++index)
				company[word].push_back(ranked[index].second);
		}
	}

	std::vector<MeaningCard> MeaningSearch::Rank(const std::string& words, const Phrasebook& book, std::size_t most)
	{
		std::scoped_lock lock(mutex);
		Load();
		// The asked words (weight 1), their synonyms (0.6) and the words they keep company with (0.3).
		std::map<std::string, double> terms;
		std::vector<std::string> asked;
		for (const std::string& word : NameWords(words))
			if (kStopWords.count(word) == 0 && word.size() > 1)
			{
				asked.push_back(word);
				terms[word] = 1.0;
			}
		if (asked.empty())
			return {};
		for (const std::string& word : asked)
		{
			for (const auto& [head, list] : book.Synonyms())
			{
				const bool isHead = head == word;
				const bool inList = std::find(list.begin(), list.end(), word) != list.end();
				if (!isHead && !inList)
					continue;
				if (!isHead)
					terms.emplace(head, 0.6);
				for (const std::string& other : list)
					terms.emplace(other, 0.6);
			}
			if (const auto found = company.find(word); found != company.end())
				for (const std::string& partner : found->second)
					terms.emplace(partner, 0.3);
		}
		struct Scored { const Named* entry; double score; std::set<std::string> matched; };
		std::vector<Scored> scored;
		// Test code answers questions about tests; asked about anything else it ranks below the code it tests.
		const bool askedAboutTests = std::any_of(asked.begin(), asked.end(), [](const std::string& word) { return word.rfind("test", 0) == 0; });
		const auto isTestCode = [](const Named& entry)
		{
			std::string lower = entry.relPath + " " + entry.qualified;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return (lower.find("test") != std::string::npos);
		};
		for (const Named& entry : named)
		{
			double score = 0.0;
			std::set<std::string> matched;
			for (const auto& [term, termWeight] : terms)
			{
				double best = 0.0;
				for (const std::string& word : entry.words)
				{
					if (word == term)
						best = (std::max)(best, 1.0);
					else if (term.size() >= 4 && word.size() >= 4 && (StartsWith(word, term) || StartsWith(term, word)))
						best = (std::max)(best, 0.7);
				}
				for (const std::string& word : entry.pathWords)
					if (word == term)
						best = (std::max)(best, 0.4);
				if (best > 0.0)
				{
					const auto rare = weight.find(term);
					score += termWeight * best * (rare == weight.end() ? 2.0 : rare->second);
					if (termWeight >= 1.0)
						matched.insert(term);
				}
			}
			if (score <= 0.0)
				continue;
			if (matched.size() == asked.size() && asked.size() > 1)
				score *= 1.5;   // every asked word, not just one of them
			// How much of the name the question covers: a name made of the asked words beats one that only holds them.
			std::size_t covered = 0;
			for (const std::string& word : entry.words)
				for (const std::string& term : matched)
					if (word == term || (term.size() >= 4 && word.size() >= 4 && (StartsWith(word, term) || StartsWith(term, word))))
					{
						++covered;
						break;
					}
			if (!entry.words.empty())
				score *= 0.75 + 0.25 * static_cast<double>(covered) / static_cast<double>(entry.words.size());
			if (entry.kind == "function" || entry.kind == "method" || entry.kind == "class" || entry.kind == "struct")
				score *= 1.1;
			else if (entry.kind == "field" || entry.kind == "variable")
				continue;   // variables and objects are not cards; a function's page shows the ones it uses
			else if (entry.kind == "macro")
				score *= 0.8;
			if (!askedAboutTests && isTestCode(entry))
				score *= 0.5;
			scored.push_back({ &entry, score, std::move(matched) });
		}
		std::sort(scored.begin(), scored.end(), [](const Scored& left, const Scored& right) { return left.score > right.score; });

		// The best names, then the files and folders they gather in.
		std::vector<MeaningCard> cards;
		std::map<std::string, double> files;
		std::map<std::string, double> folders;
		// Names that share the asked words and differ only in the others (ggml_softplus, ggml_cl_softplus, ggml_vk_softplus)
		// are one family: the best of them is the card and the rest are its variants, so the first cards show different
		// families instead of one family many times. A question without the telling word cannot pick the variant anyway.
		const auto familyOf = [](const Scored& hit)
		{
			std::string family;
			for (const std::string& word : hit.entry->words)
				for (const std::string& term : hit.matched)
					if (word == term || (term.size() >= 4 && word.size() >= 4 && (StartsWith(word, term) || StartsWith(term, word))))
					{
						family += (family.empty() ? "" : " ") + term;
						break;
					}
			return (family.empty() ? "=" + hit.entry->qualified : family);   // no asked word in the name: a family of its own
		};
		constexpr std::size_t kMostVariants = 24;
		std::map<std::string, std::size_t> familyCard;
		std::vector<std::vector<const Scored*>> familyMembers;   // per card: the rest of its family, from every scored name
		for (std::size_t index = 0; index < scored.size(); ++index)
		{
			const Scored& hit = scored[index];
			if (index < 60)
			{
				files[hit.entry->relPath] += hit.score;
				const std::size_t slash = hit.entry->relPath.rfind('/');
				folders[slash == std::string::npos ? std::string(".") : hit.entry->relPath.substr(0, slash)] += hit.score;
			}
			const std::string family = familyOf(hit);
			if (const auto found = familyCard.find(family); found != familyCard.end())
			{
				if (cards[found->second].title != hit.entry->qualified)
					familyMembers[found->second].push_back(&hit);
				continue;
			}
			if (cards.size() >= most || index >= 200)
				continue;   // later names can still join a family already shown
			std::string why;
			for (const std::string& word : hit.matched)
				why += (why.empty() ? "" : ", ") + word;
			familyCard[family] = cards.size();
			familyMembers.emplace_back();
			cards.push_back({ hit.entry->kind, hit.entry->qualified, hit.entry->relPath + ":" + std::to_string(hit.entry->line)
				+ (why.empty() ? "  ·  related words" : "  ·  " + why), hit.entry->relPath, hit.entry->line, "Names", "symbol:" + hit.entry->qualified, {} });
			if (family.front() != '=')
			{
				std::istringstream familyWords(family);
				for (std::string word; familyWords >> word;)
					cards.back().familyWords.push_back(word);
			}
		}

		// A family can hold hundreds of names (ggml_compute_forward_*): the card lists the ones closest to the question,
		// by how many of its words (the small ones too: "draw functions" for DrawOpenedFunction) the name holds.
		std::vector<std::string> everyAskedWord;
		for (const std::string& word : NameWords(words))
			if (word.size() > 2)
				everyAskedWord.push_back(word);
		const auto closeness = [&](const Named& entry)
		{
			std::size_t held = 0;
			for (const std::string& term : everyAskedWord)
				for (const std::string& word : entry.words)
					if (word == term || (term.size() >= 4 && word.size() >= 4 && (StartsWith(word, term) || StartsWith(term, word))))
					{
						++held;
						break;
					}
			return held;
		};
		for (std::size_t index = 0; index < cards.size(); ++index)
		{
			std::vector<const Scored*>& members = familyMembers[index];
			std::stable_sort(members.begin(), members.end(), [&](const Scored* left, const Scored* right) {
				const std::size_t leftHeld = closeness(*left->entry);
				const std::size_t rightHeld = closeness(*right->entry);
				return (leftHeld != rightHeld ? leftHeld > rightHeld : left->score > right->score);
			});
			MeaningCard& card = cards[index];
			for (const Scored* member : members)
			{
				if (card.variants.size() >= kMostVariants)
					break;
				if (std::find(card.variants.begin(), card.variants.end(), member->entry->qualified) == card.variants.end())
					card.variants.push_back(member->entry->qualified);
			}
			std::set<std::string> distinct;
			for (const Scored* member : members)
				distinct.insert(member->entry->qualified);
			distinct.erase(card.title);
			card.familySize = distinct.size() + 1;
			if (!card.variants.empty())
			{
				std::string shown;
				for (std::size_t variant = 0; variant < card.variants.size() && variant < 3; ++variant)
					shown += (variant == 0 ? "" : ", ") + card.variants[variant];
				const std::size_t more = card.familySize - 1 - (std::min)(card.variants.size(), std::size_t{ 3 });
				card.detail += "  ·  also " + shown + (more > 0 ? " and " + std::to_string(more) + " more" : "");
			}
		}
		const auto top = [](const std::map<std::string, double>& scores, std::size_t count)
		{
			std::vector<std::pair<double, std::string>> ranked;
			for (const auto& [name, score] : scores)
				ranked.push_back({ score, name });
			std::sort(ranked.rbegin(), ranked.rend());
			ranked.resize((std::min)(ranked.size(), count));
			return ranked;
		};
		for (const auto& [score, path] : top(files, 4))
			cards.push_back({ "file", path.substr(path.rfind('/') == std::string::npos ? 0 : path.rfind('/') + 1), path, path, 0, "Files", "file:" + path });
		for (const auto& [score, folder] : top(folders, 2))
			cards.push_back({ "folder", folder, "where most of the matching names live", "", 0, "Folders", "module:" + folder });
		return cards;
	}

	std::string MeaningSearch::ResolveSymbol(const std::string& subject, std::string* relPath, int* line)
	{
		Connection& connection = database.ForThisThread();
		Statement row = connection.Prepare("SELECT s.qualified_name, f.rel_path, s.start_line FROM symbols s JOIN files f ON f.id = s.file_id "
			"WHERE s.repo_id = ? AND (s.qualified_name = ? COLLATE NOCASE OR s.name = ? COLLATE NOCASE) "
			// The name as written first (Providers before providers), then code before data, definitions, the shortest.
			"ORDER BY (s.name = ? OR s.qualified_name = ?) DESC, s.kind IN ('field', 'variable', 'macro', 'enumerator') ASC, "
			"s.is_definition DESC, length(s.qualified_name) LIMIT 1");
		row.Bind(1, repositoryId).Bind(2, subject).Bind(3, subject).Bind(4, subject).Bind(5, subject);
		if (row.Step())
		{
			if (relPath != nullptr)
				*relPath = row.Text(1);
			if (line != nullptr)
				*line = static_cast<int>(row.Int(2));
			return row.Text(0);
		}
		return {};
	}

	std::string MeaningSearch::ResolveFile(const std::string& subject)
	{
		Connection& connection = database.ForThisThread();
		Statement row = connection.Prepare("SELECT rel_path FROM files WHERE repo_id = ? AND (rel_path = ? OR rel_path LIKE ? OR rel_path LIKE ?) "
			"ORDER BY (rel_path = ?) DESC, length(rel_path) LIMIT 1");
		row.Bind(1, repositoryId).Bind(2, subject).Bind(3, "%/" + subject).Bind(4, "%" + subject + "%").Bind(5, subject);
		return (row.Step() ? row.Text(0) : std::string());
	}

	MeaningAnswer MeaningSearch::RunEntry(const PhraseEntry& entry, const std::string& subject, const std::string& question, const Phrasebook& book)
	{
		MeaningAnswer answer;
		answer.question = question;
		answer.entry = entry.id;
		if (entry.command == "apace_run")
		{
			// "run DemoRun": nothing is looked up or started here. The chat draws the run card under this answer, and the
			// card's Run button starts the checked chain.
			answer.subject = subject;
			answer.summary = subject.empty() ? "Pick the process on the card, then press Run. It starts in simulation only."
				: "Press Run on the card to start `" + subject + "` in APACE, in simulation only.";
			return answer;
		}
		std::string resolved = subject;
		if (entry.slot == "symbol" || entry.slot == "class")
		{
			resolved = ResolveSymbol(subject, nullptr, nullptr);
			if (resolved.empty())
			{
				// Not a name the index knows: the meaning ranker's best function or class, said plainly.
				for (const MeaningCard& card : Rank(subject, book, 6))
					if (card.group == "Names" && (card.kind != "field" && card.kind != "macro"))
					{
						resolved = card.title;
						answer.summary = "No name `" + subject + "`; the closest is `" + resolved + "`. ";
						break;
					}
			}
			if (resolved.empty())
			{
				answer.summary = "No name like `" + subject + "` in the index.";
				answer.cards = Rank(subject, book);
				answer.entry = "meaning";
				if (!answer.cards.empty())
					answer.summary += " These are the names that mean something close:";
				return answer;
			}
		}
		else if (entry.slot == "file")
		{
			resolved = ResolveFile(subject);
			if (resolved.empty())
			{
				answer.summary = "No file like `" + subject + "` in the index.";
				return answer;
			}
		}
		answer.subject = resolved;

		// Written as a name (capitals, underscores or ::), not as a plain word: "card" stays a topic.
		const bool writtenAsName = subject.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_:") != std::string::npos;
		if (entry.command == "meaning" && subject.find(' ') == std::string::npos && writtenAsName)
		{
			// "where is FileMapFromJson implemented": one word that is a name is not a topic but the thing itself.
			const std::string exact = ResolveSymbol(subject, nullptr, nullptr);
			if (!exact.empty())
				for (const PhraseEntry& code : book.Entries())
					if (code.id == "code")
					{
						MeaningAnswer direct = RunEntry(code, subject, question, book);
						direct.entry = "code";
						return direct;
					}
		}
		if (entry.command == "meaning")
			answer.cards = Rank(resolved.empty() ? question : resolved, book);
		else if (entry.command == "help")
		{
			answer.summary = "Ask in your own words; these are the shapes answered from the index, without a model:";
			for (const PhraseEntry& shape : book.Entries())
				if (!shape.patterns.empty() && shape.id != "help")
				{
					// A pattern read as a sentence: [optional] words kept, (a|b) as its first choice.
					std::string example;
					bool skipping = false;
					for (const char letter : shape.patterns.front())
					{
						if (letter == '[' || letter == ']' || letter == '(')
							continue;
						if (letter == '|')
							skipping = true;
						else if (letter == ')')
							skipping = false;
						else if (!skipping)
							example.push_back(letter);
					}
					ReplaceAll(example, "{x}", shape.slot == "file" ? "<file>" : shape.slot == "branch" ? "<branch>" : "<name>");
					answer.cards.push_back({ "question", example, shape.source, "", 0, "You can ask", "ask:" + example });
				}
		}
		else if (entry.command == "page" || entry.command == "stats")
		{
			const std::string kind = entry.command == "stats" ? "overview" : Filled(entry.arguments, resolved).value("kind", "overview");
			const AtlasPage page = ReadAtlasPage(database, repositoryId, root, kind, kind == "overview" ? std::string() : resolved, 0.5);
			if (!page.error.empty())
				answer.summary = page.error;
			else
			{
				answer.summary = "**" + page.title + "**" + (page.subtitle.empty() ? "" : " · " + page.subtitle);
				for (std::size_t index = 0; index < page.sentences.size() && index < 3 && entry.command != "stats"; ++index)
					answer.summary += "\n\n" + page.sentences[index];
				for (const AtlasSection& section : page.sections)
					for (std::size_t index = 0; index < section.rows.size() && index < 5 && entry.command != "stats"; ++index)
					{
						const AtlasRow& row = section.rows[index];
						const std::string rowKind = row.kind == "module" ? "folder" : row.kind;
						answer.cards.push_back({ rowKind, row.label, row.detail.empty() ? row.meta : row.detail, row.relPath, row.line, section.title,
							row.kind + ":" + row.name });
					}
			}
		}
		else
		{
			const CommandCaller caller{ "chat:offline", CommandTier::Navigate, {}, {} };
			const CommandResult result = commands.Run(entry.command, Filled(entry.arguments, resolved), caller);
			if (!result.error.empty())
			{
				answer.summary = result.error;
				return answer;
			}
			answer.text = result.text;
			const std::string defaultKind = entry.command == "find_text" ? "line" : entry.command == "search_docs" ? "doc" : "function";
			answer.cards = CardsFromCommand(result.data, result.text, defaultKind);
			if (entry.command == "read_symbol" && answer.cards.empty() && result.error.empty())
			{
				// The code itself is the answer; one card says where it is written, so it opens in the Atlas.
				std::string relPath;
				int line = 0;
				const std::string name = ResolveSymbol(resolved, &relPath, &line);
				if (!relPath.empty())
					answer.cards.push_back({ "function", name, relPath + ":" + std::to_string(line), relPath, line, "Code", "symbol:" + name });
			}
		}
		if (!entry.filter.empty())
			std::erase_if(answer.cards, [&](const MeaningCard& card) { return Lower(card.relPath).find(entry.filter) == std::string::npos; });
		if (answer.cards.size() > 40)
			answer.cards.resize(40);

		// The first line, from the entry's own words.
		const std::size_t count = answer.cards.size();
		std::string say = count == 0 && !entry.none.empty() ? entry.none : entry.say;
		const std::string first = answer.cards.empty() ? std::string() : answer.cards.front().title;
		ReplaceAll(say, "{x}", resolved);
		ReplaceAll(say, "{n}", std::to_string(count));
		ReplaceAll(say, "{first}", first);
		ReplaceAll(say, "{functions}", Plural(count, "function", "functions"));
		ReplaceAll(say, "{callers}", Plural(count, "caller", "callers"));
		ReplaceAll(say, "{places}", Plural(count, "place", "places"));
		ReplaceAll(say, "{lines}", Plural(count, "line", "lines"));
		ReplaceAll(say, "{tests}", Plural(count, "test", "tests"));
		if (!say.empty())
			answer.summary += (answer.summary.empty() || answer.summary.back() == ' ' ? "" : "\n\n") + say;
		if (entry.command == "meaning" && count > 0 && answer.summary.empty())
			answer.summary = "Answered from the index by meaning: the names whose words fit `" + resolved + "`, then the files and folders they gather in.";
		if (!entry.picture.empty())
		{
			answer.picture = entry.picture;
			answer.pictureTarget = entry.picture == "module_map" || entry.picture == "include_cycles" ? std::string() : resolved;
		}
		for (std::string next : entry.next)
		{
			if (next.find("{first}") != std::string::npos && first.empty())
				continue;
			ReplaceAll(next, "{x}", resolved);
			ReplaceAll(next, "{first}", first);
			answer.next.push_back(next);
		}
		return answer;
	}

	std::optional<MeaningAnswer> MeaningSearch::Fetch(const Phrasebook::Request& request, const std::string& question, const Phrasebook& book)
	{
		const FetchObject& object = *request.object;
		const auto entryById = [&](const std::string& id) -> const PhraseEntry*
		{
			for (const PhraseEntry& entry : book.Entries())
				if (entry.id == id)
					return &entry;
			return nullptr;
		};
		if (!object.entry.empty() && object.id != "pr" && object.id != "branch")
		{
			const PhraseEntry* entry = entryById(object.entry);
			if (entry == nullptr || (entry->slot != "none" && request.subject.empty()))
				return std::nullopt;
			MeaningAnswer answer = RunEntry(*entry, request.subject, question, book);
			answer.entry = "fetch:" + object.id;
			return answer;
		}

		// A PR, a branch or a work item: what this clone knows of it. The branches whose names hold every word of the
		// subject (or its number), and for a work item the lines that mention its number.
		MeaningAnswer answer;
		answer.question = question;
		answer.entry = "fetch:" + object.id;
		answer.subject = request.subject;
		std::vector<std::string> words;
		std::istringstream stream(request.subject);
		for (std::string word; stream >> word;)
			words.push_back(word);
		if (words.empty() && object.id != "story")
		{
			if (const PhraseEntry* here = entryById("review_here"))
			{
				answer = RunEntry(*here, "", question, book);
				answer.entry = "fetch:" + object.id;
				return answer;
			}
		}
		if (words.empty())
			return std::nullopt;
		const GitSnapshot snapshot = GitStatus(root).Read();
		const bool numbered = std::all_of(words.begin(), words.end(), [](const std::string& word)
			{ return std::all_of(word.begin(), word.end(), [](char letter) { return std::isdigit(static_cast<unsigned char>(letter)) != 0; }); });
		std::vector<const GitBranch*> branches;
		std::set<std::string> seen;
		for (const std::vector<GitBranch>* list : { &snapshot.local, &snapshot.remote })
			for (const GitBranch& branch : *list)
			{
				const std::string name = Lower(branch.name);
				const std::string shortName = branch.remote && name.find('/') != std::string::npos ? name.substr(name.find('/') + 1) : name;
				bool all = true;
				for (const std::string& word : words)
					all = all && name.find(word) != std::string::npos;
				if (all && seen.insert(shortName).second)
					branches.push_back(&branch);
			}
		// "branch" said in passing ("code about building a branch") is no request: nothing named so, so the question goes on
		// to the shapes and the ranker. A PR asked by number is answered even then: where to look for it.
		// Asked for outright ("fetch branch main", "show me the PR ..."), the answer says it is not here instead.
		std::string opener = Lower(Trim(question));
		opener = opener.substr(0, opener.find(' '));
		static const std::set<std::string> kAsking = { "get", "fetch", "give", "show", "open", "pull", "review", "load", "find", "list", "checkout",
			"bring", "display", "details" };
		if (branches.empty() && kAsking.count(opener) == 0 && (object.id == "branch" || (object.id == "pr" && !numbered)))
			return std::nullopt;
		if (branches.size() == 1 && object.id != "story")
		{
			if (const PhraseEntry* review = entryById("review"))
			{
				answer = RunEntry(*review, branches.front()->name, question, book);
				answer.entry = "fetch:" + object.id;
				return answer;
			}
		}
		for (const GitBranch* branch : branches)
			answer.cards.push_back({ "branch", branch->name, std::string(branch->current ? "checked out" : branch->remote ? "remote" : "local")
				+ (branch->when.empty() ? std::string() : "  ·  " + branch->when), "", 0, "Branches", "review:" + branch->name });
		const std::string label = object.id == "story" ? "work item" : object.id == "pr" ? "pull request" : "branch";
		if (object.id == "story")
		{
			// Its number in the code, the comments and the docs: where the work was done or noted.
			std::string number;
			for (const std::string& word : words)
				if (!word.empty() && std::all_of(word.begin(), word.end(), [](char letter) { return std::isdigit(static_cast<unsigned char>(letter)) != 0; }))
					number = word;
			if (const PhraseEntry* text = entryById("text"); text != nullptr && !number.empty())
			{
				MeaningAnswer lines = RunEntry(*text, number, question, book);
				for (MeaningCard& card : lines.cards)
				{
					card.group = "Mentions";
					answer.cards.push_back(std::move(card));
				}
			}
		}
		const std::string what = label + (object.id == "branch" ? " `" + request.subject + "`" : " **" + request.subject + "**");
		answer.summary = answer.cards.empty()
			? "Nothing in this clone names the " + what + ". Its details live in Azure DevOps, which offline search cannot reach; a branch shows here once it is fetched."
			: (object.id == "pr" || object.id == "story" ? "The " + label + " itself lives in Azure DevOps, out of reach offline. " : std::string())
				+ "What this clone has about the " + what + ": " + std::to_string(branches.size()) + (branches.size() == 1 ? " branch" : " branches")
				+ (answer.cards.size() > branches.size() ? " and the lines that mention it." : ".");
		if (!branches.empty())
			answer.next = { "review " + branches.front()->name };
		return answer;
	}

	MeaningAnswer MeaningSearch::Answer(const std::string& question, const Phrasebook& book)
	{
		MeaningAnswer answer = AnswerQuestion(question, book);
		if (answer.understood)
			answer.card = CardFor(answer);
		return answer;
	}

	AnswerCard MeaningSearch::CardFor(const MeaningAnswer& answer)
	{
		// The subject the shape resolved, when it names a symbol or a file of the index.
		const auto isKeyed = [](const MeaningCard& card) {
			return (card.key.rfind("symbol:", 0) == 0 || card.key.rfind("file:", 0) == 0 || card.key.rfind("module:", 0) == 0);
		};
		if (!answer.subject.empty() && answer.entry != "meaning")
		{
			const bool path = answer.subject.find('/') != std::string::npos || answer.subject.find('.') != std::string::npos;
			AnswerCard card = BuildAnswerCard(database, repositoryId, root, (path ? "file:" : "symbol:") + answer.subject, kCardConfidence);
			if (card.Empty() && path)
				card = BuildAnswerCard(database, repositoryId, root, "symbol:" + answer.subject, kCardConfidence);
			if (!card.Empty())
				return card;
		}
		// No subject: one card found is the answer; several are choices, the best first.
		std::vector<const MeaningCard*> keyed;
		std::set<std::string> seen;
		for (const MeaningCard& found : answer.cards)
			if (isKeyed(found) && seen.insert(found.key).second)
				keyed.push_back(&found);
		if (keyed.size() == 1)
			return (BuildAnswerCard(database, repositoryId, root, keyed.front()->key, kCardConfidence));
		// Choices only for one name found in several places (an ambiguous lookup); a list answer (callers, files,
		// a search) keeps its list and gets no card.
		const auto shortName = [](const std::string& title) {
			std::string last = title.substr(title.rfind("::") == std::string::npos ? 0 : title.rfind("::") + 2);
			last = last.substr(last.rfind('/') == std::string::npos ? 0 : last.rfind('/') + 1);
			return (Lower(last));
		};
		const bool oneName = keyed.size() > 1 && std::all_of(keyed.begin(), keyed.end(),
			[&](const MeaningCard* card) { return shortName(card->title) == shortName(keyed.front()->title); });
		if (oneName && answer.subject.empty())
		{
			std::vector<AnswerCardRow> choices;
			for (std::size_t index = 0; index < keyed.size() && index < 6; ++index)
				choices.push_back({ keyed[index]->title, keyed[index]->kind, keyed[index]->key, -1.0 });
			return (AnswerChoiceCard("Which one?", std::move(choices)));
		}
		return {};
	}

	MeaningAnswer MeaningSearch::AnswerQuestion(const std::string& question, const Phrasebook& book)
	{
		// A keyword request for a PR, a branch or a work item comes first: no question shape is about those.
		const std::optional<Phrasebook::Request> request = book.FindRequest(question);
		// So does a file named by its path: "show me the file motion/Axis.cpp".
		const bool aboutWork = request && (request->object->id == "pr" || request->object->id == "branch" || request->object->id == "story"
			|| (request->object->id == "file" && request->subject.find_first_of("./") != std::string::npos));
		if (aboutWork)
			if (std::optional<MeaningAnswer> fetched = Fetch(*request, question, book))
				return *fetched;
		const std::optional<Phrasebook::Match> match = book.Find(question);
		if (match)
		{
			// The subject as it was written: the shapes are matched in lower case, names are not.
			std::string subject = match->entry->slot == "topic" ? match->raw : match->subject;
			if (const std::size_t at = Lower(question).find(subject); at != std::string::npos && !subject.empty())
				subject = question.substr(at, subject.size());
			else if (!subject.empty())
			{
				// Commas were read as spaces: find the words again with whatever stood between them ("New York City, NY").
				std::string pattern;
				std::istringstream words(subject);
				for (std::string word; words >> word;)
				{
					std::string escaped;
					for (const char letter : word)
					{
						if (std::strchr(".^$|()[]{}*+?\\", letter) != nullptr)
							escaped.push_back('\\');
						escaped.push_back(letter);
					}
					pattern += (pattern.empty() ? "" : "[\\s,;]+") + escaped;
				}
				std::smatch original;
				try
				{
					if (std::regex_search(question, original, std::regex(pattern, std::regex::icase)))
						subject = original.str();
				}
				catch (const std::regex_error&)
				{
				}
			}
			return RunEntry(*match->entry, subject, question, book);
		}
		// No shape fits, but a keyword says what is wanted: "get me the file axis.cpp", "class details for Axis".
		if (request && !aboutWork)
			if (std::optional<MeaningAnswer> fetched = Fetch(*request, question, book))
				return *fetched;
		// No shape fits: the whole question by meaning. Nothing then: say so and offer to teach it.
		MeaningAnswer answer;
		answer.question = question;
		answer.entry = "meaning";
		answer.cards = Rank(question, book);
		if (answer.cards.empty())
		{
			answer.understood = false;
			answer.summary = "Nothing in the index fits that, and no question shape matches it. Teach it once and it is answered from now on.";
			answer.next = { "help" };
			return answer;
		}
		answer.summary = "No question shape fits exactly, so this is by meaning: the names whose words fit, then their files and folders.";
		answer.next = { "who calls " + answer.cards.front().title, "how does " + answer.cards.front().title + " work" };
		return answer;
	}

	Phrasebook LoadPhrasebook(const std::filesystem::path& root, const std::filesystem::path& dataFolder)
	{
		Phrasebook book;
		if (!root.empty())
			book.MergeFile(root / ".redsquirrel" / "phrasebook.json", "team");
		if (!dataFolder.empty())
			book.MergeFile(dataFolder / "phrasebook.json", "yours");
		return book;
	}

	void AddAskCommand(CommandRegistry& registry, Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::filesystem::path& dataFolder)
	{
		auto search = std::make_shared<MeaningSearch>(database, registry, repositoryId, root);
		AddAnswerCardsCommand(registry, database, repositoryId, root);   // the Atlas cards under an answer
		registry.Add({ "code", "ask", "Answer a question about the code from the index alone, without a model: who calls, where is, what breaks, "
			"where something is handled. Gives a short answer and the places it is about.",
			{ CommandParameter{ "question", ParameterKind::Text, "The question in your own words, e.g. 'who calls Axis::Home' or 'where is homing reset handled'",
				true, {}, {}, {}, {} } },
			CommandTier::Navigate, [search, root, dataFolder](const Json& arguments)
			{
				const Phrasebook book = LoadPhrasebook(root, dataFolder);
				const MeaningAnswer answer = search->Answer(arguments["question"].get<std::string>(), book);
				std::string text = answer.summary + "\n";
				std::string group;
				for (const MeaningCard& card : answer.cards)
				{
					if (card.group != group && !card.group.empty())
						text += "# " + card.group + "\n";
					group = card.group;
					text += (card.kind.empty() ? "" : card.kind + " ") + card.title + (card.detail.empty() ? "" : "  " + card.detail) + "\n";
				}
				if (!answer.next.empty())
				{
					text += "# Ask next\n";
					for (const std::string& next : answer.next)
						text += next + "\n";
				}
				CommandResult result;
				result.text = text;
				result.data = MeaningAnswerToJson(answer);
				return result;
			} });
	}
}
