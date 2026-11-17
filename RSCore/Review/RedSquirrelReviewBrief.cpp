#include "RedSquirrelReviewBrief.h"

#include <map>

namespace redsquirrel
{
	namespace
	{
		std::string Count(std::size_t number, const char* one, const char* many)
		{
			return (std::to_string(number) + " " + (number == 1 ? one : many));
		}

		std::string Header(const ReviewReport& report)
		{
			int added = 0;
			int removed = 0;
			for (const ReviewFile& file : report.files)
			{
				added += file.added;
				removed += file.removed;
			}
			if (report.commits.empty() && report.files.empty())
				return ("No commits of its own on this branch yet (compared with " + report.base + (report.baseSha.empty() ? std::string() : " @ " + report.baseSha) + ").");
			std::string text = "against " + report.base + " · " + Count(report.commits.size(), "commit", "commits") + " · " +
				Count(report.files.size(), "file", "files") + " · +" + std::to_string(added) + " −" + std::to_string(removed);
			if (report.mergesCleanly == 1)
				text += " · merges cleanly";
			else if (report.mergesCleanly == 0)
				text += " · does not merge cleanly";
			return text;
		}

		// A Mermaid node id from any name: letters and digits only.
		std::string NodeId(const std::string& name, std::map<std::string, std::string>& ids)
		{
			if (const auto found = ids.find(name); found != ids.end())
				return found->second;
			const std::string id = "n" + std::to_string(ids.size());
			ids[name] = id;
			return id;
		}

		std::string Label(const std::string& text)
		{
			std::string label;
			for (const char character : text)
				label += character == '"' ? '\'' : character;
			return label;
		}

		std::string Location(const std::string& relPath, int line)
		{
			return (relPath + (line > 0 ? ":" + std::to_string(line) : std::string()));
		}
	}

	std::string ReviewMermaid(const ReviewReport& report, std::size_t maxFunctions)
	{
		std::map<std::string, std::string> ids;
		std::string text = "```mermaid\nflowchart LR\n";
		std::size_t shown = 0;
		for (const ReviewFile& file : report.files)
			for (const ReviewFunction& function : file.functions)
			{
				if (shown++ >= maxFunctions)
					break;
				const std::string changed = NodeId(function.name, ids);
				text += "  " + changed + "[\"" + Label(function.name) + "\"]:::changed\n";
				std::size_t callers = 0;
				for (const ReviewCaller& caller : function.callers)
				{
					if (callers++ >= 3)
						break;
					text += "  " + NodeId(caller.name, ids) + "[\"" + Label(caller.name) + "\"] --> " + changed + "\n";
				}
			}
		text += "  classDef changed stroke:#E0643C,stroke-width:2px\n```\n";
		return text;
	}

	std::string AtlasFormattingGuide()
	{
		return "The Atlas draws: **bold**, *italic*, ~~strike~~, ==highlight==, `code names` (they open their page), "
			"<span style=\"color:green\">colour</span> (green, orange, red, blue, purple, teal, yellow, gray), <br> for a line break, "
			"tables, task lists (- [ ] / - [x]), callouts (> [!NOTE], [!TIP], [!IMPORTANT], [!WARNING], [!CAUTION]), Mermaid flowcharts, "
			"and pictures on their own line from the repository (![what it shows](docs/images/x.png)). Use colour and highlight sparingly, "
			"for status and for what must not be missed.";
	}

	std::string PageRequest(const std::string& subject, bool diagramAbove)
	{
		return "## What to send back\n\n"
			"Write one Markdown page about " + subject + ", for a person to read later and for RedSquirrel's Atlas to open as it is. "
			"Markdown only, no other HTML. " + AtlasFormattingGuide() + " Link code as `path/to/file.cpp#L12` or `path/to/file.cpp:12`. "
			"Use these headings, in this order:\n\n"
			"1. `# <a short title>`\n"
			"2. `## Summary`: three to five sentences on what the change does and whether it is ready.\n"
			"3. `## What changed and why`\n"
			"4. `## Diagrams`: Mermaid `flowchart` blocks for the call chain before and after; a `sequenceDiagram` when threads hand work over. "
			+ std::string(diagramAbove ? "Start from the diagram above and correct it.\n" : "Draw them from the facts above only; do not add a call that is not given.\n") +
			"5. `## Findings`: a table `| Severity | Where | Finding |` with severity high, medium or low, and `file:line` under Where.\n"
			"6. `## Risks`\n"
			"7. `## Tests to add`\n"
			"8. `## Open questions`\n"
			"9. `## Verdict`: Approve, Approve with changes, or Changes needed, with one sentence why.\n\n"
			"Answer with the page only, in one Markdown block.\n";
	}

	std::string ReviewBrief(const ReviewReport& report, const BriefOptions& options)
	{
		if (!report.error.empty())
			return report.error;
		std::string text = "# Review " + report.branch + "\n\n";
		text += "Review this change as a senior C++ reviewer. Look for bugs, broken callers, thread safety and missing tests. "
			"Everything below was read from git and the code index; trust it, and say when something needs the code itself.\n\n";
		text += "- Branch: `" + report.branch + "` at " + report.head + "\n- " + Header(report) + "\n\n";
		// For a reader who has never seen the code: what the repository is, and how to read what follows.
		if (!report.about.empty())
			text += "## The repository\n\n" + report.about + "\n\n";
		text += "How to read this: *Commits* are the branch's own commits, oldest first. *Found by checks* are problems the tools "
			"found without reading intent. Under *Changed functions*, each changed function has its file and line, and under it "
			"the places outside the change that call it: those are where a change can break something. *new* means the "
			"function came with this change, *signature changed* that its first line (name, parameters, return type) changed.\n\n";
		if (!report.commits.empty())
		{
			text += "## Commits\n\n";
			for (const std::string& subject : report.commits)
				text += "- " + subject + "\n";
			text += "\n";
		}
		if (!report.checks.empty())
		{
			text += "## Found by checks\n\n";
			for (const ReviewCheck& check : report.checks)
				text += "- " + check.text + (check.relPath.empty() ? "" : " (" + Location(check.relPath, check.line) + ")") + "\n";
			text += "\n";
		}
		text += "## Changed functions and their callers\n\n";
		for (const ReviewFile& file : report.files)
		{
			text += "- `" + file.relPath + "` " + file.status + ", +" + std::to_string(file.added) + " −" + std::to_string(file.removed) + "\n";
			for (const ReviewFunction& function : file.functions)
			{
				// "(anonymous)" is the compiler's word for a helper only its own file sees; say that instead.
				std::string name = function.name;
				const bool fileLocal = name.find("(anonymous)::") != std::string::npos;
				for (std::size_t at; (at = name.find("(anonymous)::")) != std::string::npos;)
					name.erase(at, 13);
				text += "  - `" + name + "` " + Location(file.relPath, function.startLine) + (function.isNew ? ", new" : function.signatureChanged ? ", signature changed" : "")
					+ (fileLocal ? ", used only in its file" : "") + "\n";
				const std::size_t limit = options.full ? function.callers.size() : (std::min)(function.callers.size(), std::size_t(3));
				for (std::size_t index = 0; index < limit; ++index)
					text += "    - called from `" + function.callers[index].name + "` " +
						Location(function.callers[index].relPath, function.callers[index].line) + "\n";
				if (limit < function.callers.size())
					text += "    - and " + std::to_string(function.callers.size() - limit) + " more callers\n";
			}
		}
		text += "\n## Call picture\n\n" + ReviewMermaid(report) + "\n";
		if (!report.changeSet.empty())
			text += report.changeSet + "\n";
		if (!report.pullRequest.empty())
			text += report.pullRequest + "\n";
		if (options.full)
		{
			text += "## The diff\n\n";
			for (const ReviewFile& file : report.files)
				if (!file.patch.empty())
					text += "```diff\n" + file.patch + (file.patch.size() >= kPatchLimit ? "… (cut)\n" : "") + "```\n\n";
		}
		if (!report.instructions.empty())
			text += "## Team review rules\n\n" + report.instructions + "\n\n";
		if (options.askForPage)
			text += PageRequest("this review of `" + report.branch + "`", text.find("```mermaid") != std::string::npos);
		else
			text += "## Answer with\n\nBugs with file:line and why, risks, tests to add, and a verdict.\n";
		return text;
	}

	std::string ReviewPage(const ReviewReport& report)
	{
		if (!report.error.empty())
			return report.error;
		std::string text = "---\nkind: review\nbranch: " + report.branch + "\nbase: " + report.base + "\nhead: " + report.head + "\n---\n\n";
		text += "# " + report.branch + "\n\n" + Header(report) + "\n\n";
		if (!report.checks.empty())
		{
			text += "## To look at\n\n";
			for (const ReviewCheck& check : report.checks)
				text += "- " + check.text + (check.relPath.empty() ? "" : " [" + Location(check.relPath, check.line) + "](" + check.relPath + "#L" + std::to_string(check.line) + ")") + "\n";
			text += "\n";
		}
		if (!report.commits.empty())
		{
			text += "## Commits\n\n";
			for (const std::string& subject : report.commits)
				text += "- " + subject + "\n";
			text += "\n";
		}
		text += "## Changed functions\n\n| Function | Where | + / − | Callers |\n|---|---|---|---|\n";
		for (const ReviewFile& file : report.files)
			for (const ReviewFunction& function : file.functions)
				text += "| `" + function.name + "` | [" + Location(file.relPath, function.startLine) + "](" + file.relPath + "#L" + std::to_string(function.startLine) +
					") | " + std::to_string(file.added) + " / " + std::to_string(file.removed) + " | " + std::to_string(function.callers.size()) + " |\n";
		text += "\n## Call picture\n\n" + ReviewMermaid(report);
		return text;
	}
}
