#pragma once

#include <chrono>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// Gather Context: for a pull request, everything a model would otherwise grep for, in one text. Built from the index
	// and the files without a model. The index is reached through small functions, so the unit tests need no database.
	struct ContextFunction
	{
		std::string name;
		std::string relPath;
		int start = 0;   // head side, 1-based
		int end = 0;
		bool signatureChanged = false;
		bool isNew = false;   // every line came with the change: no before
	};

	struct ContextChangedFile
	{
		std::string relPath;
		std::string patch;   // unified diff of the file
		int added = 0;
		int removed = 0;
		std::vector<ContextFunction> functions;
	};

	struct ContextRef
	{
		std::string name;
		std::string relPath;
		int line = 0;
		double confidence = 1.0;   // of the link, from the resolver
	};

	struct ContextSymbol
	{
		std::string name;
		std::string relPath;
		int line = 0;
		std::string kind;   // function, method, class, struct, enum, ...
	};

	// One symbol of a file's outline, in file order; depth 1 is a member of a class or struct.
	struct ContextOutlineEntry
	{
		std::string kind;        // class, struct, function, method, ...
		std::string name;        // qualified
		std::string signature;   // as the index has it; may be empty
		int line = 0;
		int depth = 0;
	};

	struct ContextIndex
	{
		std::function<std::string(const std::string&)> readFile;                        // a file of the head tree; empty when missing
		std::function<std::vector<ContextRef>(const std::string&)> callers;             // by function name
		std::function<std::vector<ContextRef>(const std::string&)> callees;
		std::function<std::optional<ContextSymbol>(const std::string&)> locate;         // a type, function or test by name
		std::function<std::vector<std::string>(const std::string&)> testsReaching;      // names of tests that reach the function
		std::function<std::vector<std::string>(const std::string&)> family;             // lines: "bases: A, B", "overrides: X::f at path:12"
		std::function<std::vector<std::string>(const std::string&)> recentCommits;      // by file: "abc1234 subject"
		std::function<std::vector<ContextOutlineEntry>(const std::string&)> outline;    // the classes, methods and functions of a file, from the index
		std::function<std::vector<std::string>(const std::string&)> includesOf;         // files a file includes, names only
		std::function<std::vector<std::string>(const std::string&)> includedBy;         // files that include a file, names only
		std::function<std::vector<std::string>()> listFiles;                            // every indexed source file, for name-only hits
		std::function<void(const std::vector<std::string>&)> prefetch;                  // optional: these files are read next, so read them together
		std::function<std::vector<std::string>()> referenceFiles;                       // every indexed source file, to find what still mentions a name the change removed
		std::function<std::vector<std::string>(const std::string&)> filesWithStem;      // every indexed file whose name without folders and extension is this stem, however big the repository: the paired header or source
		std::function<std::vector<std::string>()> testFiles;                            // every indexed file that looks like a test, however big the repository: the fallback test search
	};

	enum class ContextDepth { Small, Full };
	const char* ContextDepthName(ContextDepth depth);   // "small", "full"

	// The kinds of item, in the order they are cut when the budget is short (the first is cut first). Changed code,
	// caller and callee signatures and the used types' declarations are never cut. Pair (the other half of a changed header or source file)
	// is cut last of the cuttable ones; it comes after the others in this list only so the numbers of the older groups stay.
	enum class ContextGroup { CalleeBody, CallSite, Test, Commits, Family, TypeBody, WholeFile, Changed, Signature, TypeDeclaration, Pair };
	const char* ContextGroupName(ContextGroup group);

	struct ContextItem
	{
		std::string id;       // "C1"
		ContextGroup group = ContextGroup::Changed;
		std::string title;
		std::string relPath;
		int line = 0;
		std::string text;     // Markdown body of the item
		int tokens = 0;
		bool included = true;
		std::string confidence;   // callers: "resolved", "likely", "name only"
	};

	struct NameOnlyHit
	{
		std::string function;
		std::string relPath;
		int line = 0;
		std::string text;
	};

	struct PrContext
	{
		ContextDepth depth = ContextDepth::Small;
		int budgetTokens = 0;
		int tokens = 0;                      // of the included items
		std::vector<ContextItem> items;      // all, in reading order; included says which are in the text
		std::vector<NameOnlyHit> nameOnly;
		std::vector<std::string> leftOut;    // Small: what exists around the change but was not put in, one short phrase each (see GatherContext)
		bool partial = false;                // the time allowed ran out: only filesRead of filesTotal changed files were read
		int filesRead = 0;
		int filesTotal = 0;
	};

	constexpr int kSmallBudgetTokens = 6000;
	constexpr int kFullBudgetTokens = 24000;
	constexpr int kWholeFileLines = 300;
	constexpr int kCalleeBodyLines = 60;   // tests' code
	constexpr int kCalleeBodyMaxLines = 15;   // a callee's body is shown only when it is this short
	constexpr int kChangedFunctionLines = 300;   // a changed function is shown whole up to this many lines
	constexpr int kCallSiteLines = 5;
	constexpr int kPairBodyLines = 40;       // Small: a function of the other half of a changed file is shown up to this many lines
	constexpr int kSmallTestLines = 30;      // Small: the first test case that reaches a changed function is shown up to this many lines
	constexpr int kSmallTestsMost = 3;       // Small: at most this many test cases in all

	int EstimateTokens(const std::string& text);   // about four characters to a token

	// Reads changed files one after the other and stops when timeLimit has passed (a big change of 1500 files must not run
	// for ever): the result then has partial set and says how many files it got through.
	// Small also brings the neighbours of the change, within the budget: for a changed header its paired source and for a changed source its
	// paired header (only the matching functions, not the file) and the first test case that reaches each changed function (trimmed); what
	// exists but was left out is named in leftOut. `neighbours` false (the callers that pick their own groups) leaves them out.
	PrContext GatherContext(const std::vector<ContextChangedFile>& files, const ContextIndex& index, ContextDepth depth, int budgetTokens = 0,
		std::chrono::seconds timeLimit = std::chrono::seconds(25), bool neighbours = true);

	// Small's neighbours alone, with no budget and no ids: the Pair and Test items and leftOut (see GatherContext). The Copy to agent packet takes
	// them from here and fits them to its own budget.
	PrContext GatherNeighbours(const std::vector<ContextChangedFile>& files, const ContextIndex& index);

	// Leaves out items until the included ones fit the budget (cut order above, the last of a group first) and sets tokens.
	// Also used by the agent context, so every packet cuts the same way.
	void CutToBudget(PrContext& context);

	// "resolved" (0.85 and up), "likely" (0.6 and up), else "name only".
	const char* ConfidenceLabel(double confidence);

	// The Markdown: table of contents with path:line, the "Not included (budget)" list, then the included items.
	std::string PrContextMarkdown(const PrContext& context);
	// The same as data: contents, notIncluded, nameOnly and the items' text.
	nlohmann::json PrContextJson(const PrContext& context);

	// The old side of a file, made by undoing the diff on the new text.
	std::string OldSideText(const std::string& newText, const std::string& patch);
	// The declaration of a changed function as it was before the change (up to its '{' or ';'); empty when it is new, the patch does
	// not reach it or the old side cannot be made.
	std::string BaseSignature(const std::string& newText, const std::string& patch, const ContextFunction& function);

	// What a declaration says about the parameters of the function `shortName`: whether it declares a function of that name at all, the fewest
	// arguments a call needs (parameters without a default value) and the most it takes (-1: any number, or the list could not be read to its end).
	struct ParameterRange
	{
		bool callable = false;
		int fewest = 0;
		int most = 0;
	};
	ParameterRange ParametersOfDeclaration(const std::string& declaration, const std::string& shortName);
	// The number of arguments of each call of `shortName(` in `code`, in the order they stand; empty when the code has no such call.
	std::vector<int> CallArgumentCountsIn(const std::string& code, const std::string& shortName);
	// The declaration that starts at `line` (1-based) of a file's text, up to its '{' or ';' (at most three lines).
	std::string SignatureAt(const std::string& text, int line);

	// ---- The packet: the cards of a flow ----------------------------------------------------------------------------
	struct PacketCard
	{
		std::string id;      // header, story, pr, changes, context, checks, guidelines, extra
		std::string title;
		std::string text;
		bool on = true;
		int tokens = 0;
	};

	// A flow: the prompts around the cards and which cards it starts with.
	struct PrFlow
	{
		std::string name;
		std::string header;
		std::string footer;
		std::vector<std::string> cardsOn;   // card ids switched on; the others start off
		std::string extra;                  // extra prompt, after the cards and before the footer
		std::vector<std::string> guidelineTags;   // the tags whose guideline cards the Guidelines card takes; empty: every card
	};
	const std::vector<PrFlow>& BuiltInPrFlows();   // Review, Self-review, Describe, Test plan, Risk check
	const PrFlow* FindPrFlow(const std::string& name);
	std::string PrFlowToXml(const PrFlow& flow);
	std::optional<PrFlow> PrFlowFromXml(const std::string& xml, std::string& error);

	// The cards in packet order with the flow's switches applied (cardsOn). Texts the caller has become cards of their own.
	std::vector<PacketCard> OrderCards(const PrFlow& flow, const std::string& story, const std::string& pullRequest, const std::string& changes,
		const std::string& context, const std::string& checks, const std::string& guidelines);
	std::string PacketText(const PrFlow& flow, const std::vector<PacketCard>& cards);   // header, the cards that are on, extra, footer
	// The packet JSON (schema "packet"): sections are the cards that are on; depth and tokens are extra; guidelineTags when
	// the flow names some.
	nlohmann::json PacketJson(const PrFlow& flow, const std::vector<PacketCard>& cards, const std::string& branch, const std::string& base,
		const std::string& made, ContextDepth depth, const PrContext& context);

	// Where the deliveries go. The id is the pull request number, else the branch with "/" turned to "-".
	std::string PacketId(int pullRequestId, const std::string& branch);
	// <repo>/.github/prompts/rs-pr-<id>.prompt.md and <repo>/.redsquirrel/context/pr-<id>.md
	std::string PromptFileRelPath(const std::string& id);
	std::string ContextFileRelPath(const std::string& id);
	// Adds the path to <repo>/.git/info/exclude (never the tracked .gitignore); true when it is there afterwards.
	bool ExcludeLocally(const std::filesystem::path& repoRoot, const std::string& relPath, std::string& error);
	// Writes the packet to the files asked for (identical content); returns the paths written, or empty with the reason.
	std::vector<std::filesystem::path> DeliverFiles(const std::filesystem::path& repoRoot, const std::string& id, const std::string& packetText,
		bool promptFile, bool contextFile, std::string& error);
	// What the person is told after DeliverFiles: "Wrote <path>" per file, and for a prompt file that it was added to .git/info/exclude
	// or the problem that kept it from being hidden. Empty `written`: the problem, or "Nothing was written.".
	std::string DeliverNotice(const std::vector<std::filesystem::path>& written, const std::string& problem, bool promptFile);

	// The diff hunks of every file as Markdown, for the Changes card.
	std::string ChangesMarkdown(const std::vector<ContextChangedFile>& files);

	// ---- Flow files in a change ---------------------------------------------------------------------------------------
	// A node added or removed in a flow XML file (a flow is saved as <item><nodeType>NodeCommand</nodeType>...<name>..</name>).
	struct FlowNodeChange
	{
		std::string type;      // "NodeCommand"
		std::string name;      // the step's name, when the diff shows it
		bool added = true;     // false: removed
		bool risky = false;    // runs a command or a script, so a reviewer looks first
	};
	// True for a flow file: an .xml under a flows folder, or one whose diff touches nodes.
	bool IsFlowXml(const std::string& relPath, const std::string& patch);
	std::vector<FlowNodeChange> FlowNodeChanges(const std::string& patch);

	// <repo>/.redsquirrel/flows/pr/
	std::filesystem::path PrFlowsFolder(const std::filesystem::path& repoRoot);
	std::vector<PrFlow> LoadPrFlows(const std::filesystem::path& repoRoot);   // built-in first, then the folder's, a same name replaces
	bool SavePrFlow(const std::filesystem::path& repoRoot, const PrFlow& flow, std::string& error);
}
