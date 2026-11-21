#pragma once

// The one-line flow format, for writing and sharing flows quickly:
//
//   git.diff>ts.parse>ts.query:perf|ts.query:hygiene>llm.prompt:review>human.approve>ado.pr_comment
//
//   a>b        a, then b (b reads what a wrote)
//   a|b        branches of one stage, run one after another by a Parallel and merged by a Join
//   (a>b)|c    a branch that is a sequence
//   name:param a step with its parameter; a parameter with spaces or > | ( ) goes in double quotes
//   each.file(a>b)   a loop step with its body: the body runs once per item
//
// A step name is looked up in the flow catalog, which maps it to a real node type with its settings and says what kind
// of value it reads and writes (diff, findings, packet, ...). A raw node type works too (Show, NodeShow). A name the
// catalog does not know becomes a Placeholder node: kept, never dropped, and flagged by the flow's Problems.

#include <functional>
#include <map>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	// ---- The parsed line ----------------------------------------------------------------------------------------------
	struct DslItem;
	struct DslStage
	{
		std::vector<DslItem> branches;   // one: a plain step; more: parallel branches
	};
	using DslSequence = std::vector<DslStage>;

	struct DslItem
	{
		std::string name;      // empty for a group "( ... )"
		std::string param;
		bool hasBody = false;  // name(...): a loop step and its body
		DslSequence body;      // the body, or the group's sequence
	};

	// The line read; empty with `error` (and where) when it cannot be read.
	DslSequence ParseFlowDsl(const std::string& text, std::string& error);
	// The canonical line: no spaces, parameters quoted only when they must be.
	std::string FlowDslText(const DslSequence& sequence);

	// ---- The catalog ----------------------------------------------------------------------------------------------------
	// One generic step name and how it becomes a node. In the settings, {{in}} is the value the step reads (what the step
	// before it wrote), {{in.name}} that value's name, {{out}} the value it writes, {{out.self}} a reference to it, {{param}}
	// the parameter, {{param.list}} its parts between + as a JSON list, {{param.1}} .. {{param.3}} its parts between /,
	// {{param.part}} the header part of that id (else the parameter) and {{param?x}} the parameter or else the value x.
	struct CatalogStep
	{
		std::string name;          // "git.diff"
		std::string nodeType;      // "NodeCommand"
		std::map<std::string, std::string> settings;
		std::string accepts;       // the kinds it reads, comma separated; "any"; empty: a source that reads nothing
		std::string writes;        // the kind of value it writes; empty: it hands on what it read
		std::string output;        // the name of the value it writes ("diff"); a second step of the name writes diff_2
		std::string paramDefault;
		std::string summary;       // one line
		std::string itemKind;      // loop steps: the kind of the item the body reads ("file", "finding", ...)
		std::string itemValue;     // loop steps: the value holding the item
		bool posts = false;        // sends something outside RedSquirrel: an approval must come first
		bool needsModel = false;
	};

	class FlowCatalog
	{
	public:
		FlowCatalog();   // the built-in steps

		const CatalogStep* Find(const std::string& name) const;
		const std::vector<CatalogStep>& Steps() const { return steps; }
		void Add(CatalogStep step);   // replaces a step of the same name
		// True when a step reading `accepts` may read a value of kind `kind`.
		static bool Accepts(const std::string& accepts, const std::string& kind);

		// The catalog as a Markdown table (name, node type, reads, writes, summary), for testers and the docs.
		std::string Table() const;

	private:
		std::vector<CatalogStep> steps;
	};

	const FlowCatalog& DefaultFlowCatalog();

	// How {{param.part}} turns a parameter into text: the prompt parts module gives a header part's text by its id.
	// Without a resolver, or for an id it does not know, the parameter is used as it is.
	void SetPromptPartResolver(std::function<std::optional<std::string>(const std::string& id)> resolver);

	// ---- To a flow and back ---------------------------------------------------------------------------------------------
	struct DslImport
	{
		std::unique_ptr<FlowGraph> flow;    // empty when the line could not be read
		std::vector<std::string> problems;  // unknown steps (placeholders), kinds that do not fit, settings a node lacks
	};

	// Builds the flow: Start -> the stages -> End, every output linked (a second output such as Failed or Rejected goes to
	// End, inside a loop body back to the loop), every step tagged with its line (FlowNode::dslStep) and laid out.
	DslImport FlowFromDsl(const FlowRegistry& registry, const std::string& text, const FlowCatalog& catalog = DefaultFlowCatalog());
	// The line of a flow made of a chain of steps, Parallel/Join stages and loops; empty with `error` when the flow has
	// other shapes (a step with two next steps that is not a Parallel, a loop without a way out).
	// An on-error link has no one-line form: that is an error. Settings the line would not bring back (a ForEach's onError,
	// a changed prompt) go to `warnings`, one per step, so nothing is lost without a word.
	std::string FlowToDsl(const FlowGraph& flow, std::string& error, const FlowCatalog& catalog = DefaultFlowCatalog(),
		std::vector<std::string>* warnings = nullptr);

	// The catalog step a node was made from, by its tag (or by its type and settings); null when none matches.
	const CatalogStep* CatalogStepOf(const FlowNode& node, const FlowCatalog& catalog = DefaultFlowCatalog());
	// "git.diff:param" -> name and param.
	void SplitDslStep(const std::string& tag, std::string& name, std::string& param);

	// A step the catalog does not know: kept with its name and parameter so it can be mapped later or replaced by hand.
	class NodePlaceholder : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Stands for a step an imported playbook named but RedSquirrel does not know. It never runs: map the name in the playbook "
			"catalog or replace this node.";
		static constexpr std::string_view typeSummary = "Holds the place of an unknown step";
		NodePlaceholder();
		NodeResult Execute(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};
}
