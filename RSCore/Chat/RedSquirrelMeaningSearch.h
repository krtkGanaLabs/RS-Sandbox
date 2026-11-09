#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	class CommandRegistry;
	class Database;

	// Offline meaning search: the chat answered from the index alone, no model. A question is matched against the
	// phrasebook (question shapes, each with the command that answers it), its subject is looked up in the index,
	// the command runs, and the result comes back as cards. A question no shape fits goes to the meaning ranker:
	// the words of every name (split at case and underscores), their paths, synonyms and the words that keep
	// company in the code, so "where is homing reset" finds ResetHoming without the exact name.

	// One question shape. Patterns are lower case; {x} is the subject, [word] is optional, (a|b) is either.
	struct PhraseEntry
	{
		std::string id;
		std::vector<std::string> patterns;
		std::string slot = "none";     // symbol, class, file, branch, topic, text or none
		std::string command;           // a registry command, or "page", "meaning", "help", "stats"
		Json arguments = Json::object();   // "{x}" in a value is replaced by the subject
		std::string picture;           // an explain_view to draw beside: impact, call_flow, class_tree, ...
		std::string say;               // the answer's first line: {x} the subject, {n} how many, {first} the first card
		std::string none;              // what to say when nothing was found
		std::vector<std::string> next; // follow-up questions, {x} and {first} filled in
		std::string filter;            // keep only cards whose path contains this ("test")
		std::string source = "built-in";   // built-in, team or yours
	};

	struct MeaningCard
	{
		std::string kind;     // function, class, file, folder, doc, code, line, note, fact, branch
		std::string title;
		std::string detail;   // muted: where, why, how sure
		std::string relPath;
		int line = 0;
		std::string group;    // the heading it came under: Callers, Derived, Includes, ...
		std::string key;      // what opens it: "symbol:x", "file:y", "module:z"
	};

	struct MeaningAnswer
	{
		std::string question;
		std::string entry;          // the phrase entry that answered; "meaning" for the ranker, "" when not understood
		std::string subject;        // the subject as found in the index
		std::string summary;        // one or two sentences, Markdown
		std::vector<MeaningCard> cards;
		std::string picture;        // explain_view view for a picture card, "" for none
		std::string pictureTarget;
		std::vector<std::string> next;
		std::string text;           // the command's own text, for Copy and for a code card
		bool understood = true;     // false: nothing fit; the chat offers to teach the phrasebook
	};

	Json MeaningAnswerToJson(const MeaningAnswer& answer);
	MeaningAnswer MeaningAnswerFromJson(const Json& json);

	// The question shapes: built in, then the team's (.redsquirrel/phrasebook.json in the repository) and yours (in
	// the data folder); a later entry with the same id replaces an earlier one. Synonyms come the same way.
	class Phrasebook
	{
	public:
		Phrasebook();   // the built-in book
		void Merge(const Json& book, const std::string& source);
		bool MergeFile(const std::filesystem::path& file, const std::string& source);
		const std::vector<PhraseEntry>& Entries() const { return entries; }
		const std::map<std::string, std::vector<std::string>>& Synonyms() const { return synonyms; }

		struct Match
		{
			const PhraseEntry* entry = nullptr;
			std::string subject;   // as written in the question, cleaned
			int strength = 0;      // how much of the question the pattern's own words covered
		};
		std::optional<Match> Find(const std::string& question) const;

		// A taught shape: "who owns {x}" answered by command with the subject in argument. Saved to the file.
		static bool Teach(const std::filesystem::path& file, const std::string& pattern, const std::string& command, const std::string& argument,
			const std::string& slot);

	private:
		std::vector<PhraseEntry> entries;
		std::map<std::string, std::vector<std::string>> synonyms;
	};

	// The question's words in a normal form: lower case, plurals and -ing cut, so "homing", "homes" and "home" meet.
	std::string MeaningStem(const std::string& word);
	// A name's words: "ResetHoming" and "reset_homing" both give reset, homing.
	std::vector<std::string> NameWords(const std::string& name);

	class MeaningSearch
	{
	public:
		MeaningSearch(Database& database, const CommandRegistry& commands, std::string repositoryId, std::filesystem::path root);

		MeaningAnswer Answer(const std::string& question, const Phrasebook& book);
		// The ranker alone: the symbols, files and folders whose words mean what the words ask, best first.
		std::vector<MeaningCard> Rank(const std::string& words, const Phrasebook& book, std::size_t most = 12);

	private:
		struct Named
		{
			std::string name;
			std::string qualified;
			std::string kind;
			std::string relPath;
			int line = 0;
			std::vector<std::string> words;       // name words, stemmed
			std::vector<std::string> pathWords;   // folder and file words, stemmed
		};
		void Load();
		std::string ResolveSymbol(const std::string& subject, std::string* relPath, int* line);
		std::string ResolveFile(const std::string& subject);
		MeaningAnswer RunEntry(const PhraseEntry& entry, const std::string& subject, const std::string& question, const Phrasebook& book);

		Database& database;
		const CommandRegistry& commands;
		std::string repositoryId;
		std::filesystem::path root;
		std::mutex mutex;
		std::int64_t loadedCount = -1;
		std::vector<Named> named;
		std::map<std::string, double> weight;                          // word -> idf
		std::map<std::string, std::vector<std::string>> company;       // word -> the words it most often appears with
	};

	// The cards in a command's answer: its data when it has some, else its text ("name  path:line" lines under
	// "# Heading" lines). Both shapes come from the same commands, so the chat needs no per-command code.
	std::vector<MeaningCard> CardsFromCommand(const Json& data, const std::string& text, const std::string& defaultKind);

	// The built-in book with the team's (.redsquirrel/phrasebook.json) and yours (phrasebook.json in the data folder).
	Phrasebook LoadPhrasebook(const std::filesystem::path& root, const std::filesystem::path& dataFolder);

	// "ask": the same answers for the command line, rs mcp and agents. Read only; the registry runs its own commands.
	void AddAskCommand(CommandRegistry& registry, Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::filesystem::path& dataFolder);
}
