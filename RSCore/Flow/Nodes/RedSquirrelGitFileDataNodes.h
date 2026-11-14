#pragma once

#include <string_view>

#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelFlowSpec.h"

namespace redsquirrel
{
	// Git, Files and Data nodes. Git and Files work in AgentServices::root (the repository); lists are one item per line.
	// Every setting named from/into/...To holds the context key the value is read from or written to (see the specs).

	// ---- Git (read-only) --------------------------------------------------------------------------------------
	class NodeGitStatus : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Reads the branch and the changed files of the repository (git status) and whether it is clean.";
		static constexpr std::string_view typeSummary = "Reads the git status";
		NodeGitStatus();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodeGitChangedFiles : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Lists the files added, copied, modified or renamed since the base (git diff --name-only base...HEAD), one per line.";
		static constexpr std::string_view typeSummary = "Lists the files changed since a base";
		NodeGitChangedFiles();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodeGitDiff : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Reads the diff of the listed files (all when none): against the base when one is set, else the working tree against HEAD.";
		static constexpr std::string_view typeSummary = "Reads the diff of files";
		NodeGitDiff();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodeGitLog : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Lists the latest commits as 'hash subject', one per line; a range like origin/master..HEAD may limit them.";
		static constexpr std::string_view typeSummary = "Lists the latest commits";
		NodeGitLog();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	// ---- Files ------------------------------------------------------------------------------------------------
	class NodeFileRead : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Reads a text file inside the repository (at most 1 MB). The path comes from a value, else from the Path setting.";
		static constexpr std::string_view typeSummary = "Reads a file";
		NodeFileRead();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodeFileGlob : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Lists the files of the repository that match a pattern like src/**/*.cpp, sorted, at most 2000.";
		static constexpr std::string_view typeSummary = "Lists files by a pattern";
		NodeFileGlob();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
	};

	class NodeFileWrite : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Writes a text to a file inside the repository, replacing it. Changes files, so an Approval must come before it.";
		static constexpr std::string_view typeSummary = "Writes a file";
		NodeFileWrite();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		bool Posts() const override { return true; }   // the lint then demands an Approval before it
	};

	// ---- Data -------------------------------------------------------------------------------------------------
	class NodeTemplate : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Fills a text: every {{name}} is replaced by that value. The result is written to a value.";
		static constexpr std::string_view typeSummary = "Fills a template with values";
		NodeTemplate();
		NodeResult Execute(FlowContext& context) override;
	};

	class NodeJsonPick : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Picks one value out of a JSON text by a path like a.b[0].c. Texts come out as they are, anything else as JSON.";
		static constexpr std::string_view typeSummary = "Picks a value out of JSON";
		NodeJsonPick();
		NodeResult Execute(FlowContext& context) override;
	};

	class NodeListMap : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Makes a new list from a list: the template is filled once per item, with {{item}} replaced by it.";
		static constexpr std::string_view typeSummary = "Applies a template to every item";
		NodeListMap();
		NodeResult Execute(FlowContext& context) override;
	};

	class NodeListFilter : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Keeps the items of a list that contain a text or match a regular expression; Not keeps the others.";
		static constexpr std::string_view typeSummary = "Keeps the matching items of a list";
		NodeListFilter();
		NodeResult Execute(FlowContext& context) override;
		std::vector<std::string> Problems() const override;
	};

	class NodeListJoin : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Joins the items of a list into one text with a separator (\\n and \\t are understood).";
		static constexpr std::string_view typeSummary = "Joins a list into a text";
		NodeListJoin();
		NodeResult Execute(FlowContext& context) override;
	};

	void RegisterGitFileDataNodes(FlowRegistry& registry);
	void RegisterGitFileDataSpecs(NodeSpecRegistry& specs);
}
