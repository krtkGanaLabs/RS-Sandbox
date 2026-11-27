#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace redsquirrel
{
	// What decides which group of the Playbooks library a playbook is listed under. Plain strings, no ImGui: the library
	// page fills it from a card, a unit test from literals.
	struct PlaybookFacts
	{
		std::string key;          // "preset:<id>" or "flow:<name>"
		std::string section;      // as shown: "PR", "Ask & Atlas", "Flow pack", "Built in", "Mine & Team"
		std::string rawSection;   // as the preset names it: "Flow pack: Tests"; empty: the shown one
		std::string status;       // "ready", "beta", "future: ...", "mine", "team", "built in"
		std::string lastRun;      // "passed", "failed", "dry run done", "stopped"; empty: never run here
		std::vector<std::string> tags;
	};

	// The groups in the order the page lists them. Every playbook is in exactly one.
	inline const std::vector<std::string>& PlaybookGroupNames()
	{
		static const std::vector<std::string> names = { "Pinned", "Mine", "Verified", "PR", "Tests", "Git", "Code", "Agent jobs", "Hidden" };
		return names;
	}

	inline bool PlaybookHasTag(const PlaybookFacts& facts, const char* name)
	{
		return (std::find(facts.tags.begin(), facts.tags.end(), name) != facts.tags.end());
	}

	// Verified: tagged "verified", or ready with its last run passed.
	inline bool PlaybookIsVerified(const PlaybookFacts& facts)
	{
		return (PlaybookHasTag(facts, "verified") || (facts.status == "ready" && facts.lastRun == "passed"));
	}

	// Hidden before Pinned before Mine before Verified, then by the section and the tags: an agent job, a git playbook
	// (tagged git, commits or merge, or named for a bisect, a cherry-pick or a commit), a PR one, a test one, else Code
	// (explain, walkthrough, hotspots, the built-in playbooks).
	inline std::string PlaybookGroupOf(const PlaybookFacts& facts, bool pinned, bool hidden)
	{
		if (hidden)
			return "Hidden";
		if (pinned)
			return "Pinned";
		if (facts.section == "Mine & Team")
			return "Mine";
		if (PlaybookIsVerified(facts))
			return "Verified";
		const std::string& raw = facts.rawSection.empty() ? facts.section : facts.rawSection;
		if (raw == "Agent" || PlaybookHasTag(facts, "agent") || PlaybookHasTag(facts, "phase2"))
			return "Agent jobs";
		const bool processPr = (raw == "Process" && (facts.key.find("pr-") != std::string::npos || facts.key.find("story") != std::string::npos));
		const bool aboutGit = (PlaybookHasTag(facts, "git") || PlaybookHasTag(facts, "commits") || PlaybookHasTag(facts, "merge") || facts.key.find("bisect") != std::string::npos
			|| facts.key.find("cherry") != std::string::npos || facts.key.find("commit") != std::string::npos);
		if (aboutGit || (raw == "Process" && !processPr))
			return "Git";
		if (raw == "PR" || raw == "Flow pack: PR" || processPr)
			return "PR";
		if (raw == "Tests" || raw == "Flow pack: Tests" || raw == "Flow pack: Integration")
			return "Tests";
		return "Code";
	}
}
