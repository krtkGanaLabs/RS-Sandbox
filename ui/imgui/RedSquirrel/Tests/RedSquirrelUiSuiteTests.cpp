#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "RedSquirrelUiScript.h"

using namespace redsquirrel;

#ifndef REDSQUIRREL_UI_SCRIPTS_DIR
#error "REDSQUIRREL_UI_SCRIPTS_DIR must name the tests/ui folder"
#endif

// tests/ui/suite.json lists every click script with its maker (the fixture the build queue prepares), tier, time limit and
// whether it is frozen. These tests keep the manifest, the scripts and the script rules in step, so a script that nobody
// runs, or that acts before the app is ready, fails here and not weeks later on the PC.
namespace
{
	struct SuiteEntry
	{
		std::string name;
		std::string maker;
		std::string tier;
		double limit = 0.0;
		bool frozen = false;
		std::string purpose;
		std::set<std::string> lintAllow;
	};

	std::vector<SuiteEntry> ReadManifest(std::string& problem)
	{
		std::vector<SuiteEntry> entries;
		std::ifstream input(std::filesystem::path(REDSQUIRREL_UI_SCRIPTS_DIR) / "suite.json");
		if (!input)
		{
			problem = "cannot read tests/ui/suite.json";
			return entries;
		}
		const nlohmann::json manifest = nlohmann::json::parse(input, nullptr, false);
		if (manifest.is_discarded() || !manifest.contains("scripts") || !manifest["scripts"].is_array())
		{
			problem = "tests/ui/suite.json is not a JSON object with a \"scripts\" array";
			return entries;
		}
		for (const nlohmann::json& item : manifest["scripts"])
		{
			SuiteEntry entry;
			entry.name = item.value("name", "");
			entry.maker = item.value("maker", "");
			entry.tier = item.value("tier", "");
			entry.limit = item.value("limit", 0.0);
			entry.frozen = item.value("frozen", false);
			entry.purpose = item.value("purpose", "");
			if (item.contains("lint_allow"))
				for (const nlohmann::json& rule : item["lint_allow"])
					entry.lintAllow.insert(rule.get<std::string>());
			entries.push_back(entry);
		}
		return entries;
	}

	// The steps of one script as the player parses them, with the comment lines kept apart.
	struct ScriptText
	{
		std::vector<RedSquirrelUiScript::Step> steps;
		std::vector<std::string> comments;
		std::string error;
	};

	ScriptText ReadScript(const std::filesystem::path& file)
	{
		ScriptText script;
		std::ifstream input(file);
		std::string text;
		int line = 0;
		while (std::getline(input, text))
		{
			++line;
			if (!text.empty() && text.back() == '\r')
				text.pop_back();
			const std::size_t first = text.find_first_not_of(" \t");
			if (first == std::string::npos)
				continue;
			if (text[first] == '#')
			{
				script.comments.push_back(text);
				continue;
			}
			RedSquirrelUiScript::Step step;
			std::string problem;
			if (!RedSquirrelUiScript::ParseLine(text.substr(first), line, step, problem))
			{
				script.error = file.filename().string() + ":" + std::to_string(line) + ": " + problem;
				return script;
			}
			script.steps.push_back(step);
		}
		return script;
	}

	std::string ScriptDir() { return REDSQUIRREL_UI_SCRIPTS_DIR; }

	std::set<std::string> ScriptNames()
	{
		std::set<std::string> names;
		for (const auto& entry : std::filesystem::directory_iterator(ScriptDir()))
			if (entry.is_regular_file() && entry.path().extension() == ".rsui")
				names.insert(entry.path().stem().string());
		return names;
	}

	bool IsIndexReadiness(const RedSquirrelUiScript::Step& step)
	{
		return ((step.verb == "wait ready" && step.argument == "index") || (step.verb == "expect state" && !step.negated && step.argument.find("index_ready") != std::string::npos));
	}

	// A step that needs the app's data to be there: it clicks, looks or acts.
	bool NeedsData(const RedSquirrelUiScript::Step& step)
	{
		return (step.verb == "click" || step.verb == "hover" || step.verb.rfind("expect ", 0) == 0 || step.verb == "do" || step.verb == "refuse"
			|| step.verb == "place" || step.verb == "scene" || step.verb == "type" || step.verb == "press");
	}
}

TEST(RedSquirrelUiSuite, ManifestAndScriptsListTheSameNames)
{
	std::string problem;
	const std::vector<SuiteEntry> entries = ReadManifest(problem);
	ASSERT_TRUE(problem.empty()) << problem;
	std::set<std::string> listed;
	for (const SuiteEntry& entry : entries)
		EXPECT_TRUE(listed.insert(entry.name).second) << entry.name << " is listed twice in suite.json";
	const std::set<std::string> files = ScriptNames();
	for (const std::string& name : files)
		EXPECT_TRUE(listed.count(name) != 0) << name << ".rsui is not in tests/ui/suite.json: nobody would run it";
	for (const std::string& name : listed)
		EXPECT_TRUE(files.count(name) != 0) << "suite.json lists " << name << " but tests/ui/" << name << ".rsui does not exist";
}

TEST(RedSquirrelUiSuite, EveryEntryIsComplete)
{
	std::string problem;
	const std::vector<SuiteEntry> entries = ReadManifest(problem);
	ASSERT_TRUE(problem.empty()) << problem;
	const std::set<std::string> makers = { "focus", "replay", "git", "guidelines", "llama", "world", "self" };
	// "link": scripts that need a build with the APACE link. No tier of the queue includes it, so an OFF build never runs them.
	// "scale": scripts that need a big repository (the llama checkout, 80k folders). Also a tier of its own, run by its own queue request.
	const std::set<std::string> tiers = { "fast", "merge", "full", "nightly", "link", "scale" };
	double fastLimit = 0.0;
	for (const SuiteEntry& entry : entries)
	{
		EXPECT_TRUE(makers.count(entry.maker) != 0) << entry.name << ": unknown maker \"" << entry.maker << "\"";
		EXPECT_TRUE(tiers.count(entry.tier) != 0) << entry.name << ": unknown tier \"" << entry.tier << "\"";
		EXPECT_GT(entry.limit, 0.0) << entry.name << ": the limit in seconds is missing";
		EXPECT_FALSE(entry.purpose.empty()) << entry.name << ": the one-line purpose is missing";
		if (entry.tier == "fast")
			fastLimit += entry.limit;
		for (const std::string& rule : entry.lintAllow)
		{
			EXPECT_TRUE(rule == "index" || rule == "scroll" || rule == "wait") << entry.name << ": unknown lint_allow \"" << rule << "\"";
			if (rule != "index")
				EXPECT_TRUE(entry.frozen) << entry.name << ": only a frozen script (its steps may not change) is excused from the " << rule << " rule";
		}
	}
	EXPECT_LE(fastLimit, 300.0) << "the fast tier must stay within 5 minutes in total";
	EXPECT_GT(fastLimit, 0.0) << "the fast tier is empty";
}

TEST(RedSquirrelUiSuite, EveryScriptLoadsAndKeepsItsMakerAndFrozenMark)
{
	std::string problem;
	const std::vector<SuiteEntry> entries = ReadManifest(problem);
	ASSERT_TRUE(problem.empty()) << problem;
	for (const SuiteEntry& entry : entries)
	{
		const std::filesystem::path file = std::filesystem::path(ScriptDir()) / (entry.name + ".rsui");
		if (!std::filesystem::exists(file))
			continue;   // reported by ManifestAndScriptsListTheSameNames
		RedSquirrelUiScript player;
		std::string error;
		EXPECT_TRUE(player.Load(file, error)) << error;
		const ScriptText script = ReadScript(file);
		std::vector<std::string> makerLines;
		bool frozenMark = false;
		for (const std::string& comment : script.comments)
		{
			const std::size_t first = comment.find_first_not_of(" \t");
			const std::string body = comment.substr(first);
			if (body.rfind("# maker: ", 0) == 0)
				makerLines.push_back(body.substr(9));
			if (body.find("FROZEN") != std::string::npos)
				frozenMark = true;
		}
		ASSERT_EQ(makerLines.size(), 1u) << entry.name << ".rsui needs exactly one \"# maker: <name>\" header line";
		EXPECT_EQ(makerLines[0], entry.maker) << entry.name << ".rsui says maker " << makerLines[0] << ", suite.json says " << entry.maker;
		EXPECT_EQ(frozenMark, entry.frozen) << entry.name << ": suite.json frozen=" << entry.frozen << " but the script header " << (frozenMark ? "says FROZEN" : "does not say FROZEN");
	}
}

// (a) The app waits for app_ready before the first step of every script; a script on an indexed repository also waits for its index.
// (b) A scroll without a hover goes to the middle of the screen: it needs a hover just before, or an explicit step count.
// (c) A fixed wait over 10 s hides a missing readiness check; wait for what the step needs instead.
TEST(RedSquirrelUiSuite, ScriptRulesHold)
{
	std::string problem;
	const std::vector<SuiteEntry> entries = ReadManifest(problem);
	ASSERT_TRUE(problem.empty()) << problem;
	for (const SuiteEntry& entry : entries)
	{
		const std::filesystem::path file = std::filesystem::path(ScriptDir()) / (entry.name + ".rsui");
		if (!std::filesystem::exists(file))
			continue;
		const ScriptText script = ReadScript(file);
		ASSERT_TRUE(script.error.empty()) << script.error;
		const std::vector<RedSquirrelUiScript::Step>& steps = script.steps;

		// The app waits for app_ready before every script's first step. A script on an indexed repository (llama, guidelines)
		// also waits for its index before it acts: `wait ready index`, or an expect state on index_ready.
		if ((entry.maker == "llama" || entry.maker == "guidelines") && entry.lintAllow.count("index") == 0)
		{
			std::size_t ready = steps.size();
			std::size_t acts = steps.size();
			for (std::size_t at = 0; at < steps.size(); ++at)
			{
				if (ready == steps.size() && IsIndexReadiness(steps[at]))
					ready = at;
				if (acts == steps.size() && NeedsData(steps[at]) && !IsIndexReadiness(steps[at]))
					acts = at;
			}
			EXPECT_LT(ready, steps.size()) << entry.name << ".rsui never waits for the index (wait ready index, or expect state index_ready=yes)";
			if (ready < steps.size() && acts < steps.size())
				EXPECT_LT(ready, acts) << entry.name << ".rsui line " << steps[acts].line << " acts before the wait for the index (line " << steps[ready].line << ")";
		}
		if (entry.lintAllow.count("scroll") == 0)
		{
			for (std::size_t at = 0; at < steps.size(); ++at)
			{
				if (steps[at].verb != "scroll" || steps[at].seconds > 0.0)
					continue;
				bool hovered = false;
				for (std::size_t back = (at >= 3 ? at - 3 : 0); back < at; ++back)
					hovered = (hovered || steps[back].verb == "hover");
				EXPECT_TRUE(hovered) << entry.name << ".rsui line " << steps[at].line << ": scroll without a hover in the 3 steps before it or a step count";
			}
		}
		if (entry.lintAllow.count("wait") == 0)
			for (const RedSquirrelUiScript::Step& step : steps)
				if (step.verb == "wait")
					EXPECT_LE(step.seconds, 10.0) << entry.name << ".rsui line " << step.line << ": wait " << step.seconds << " is over 10 s";
	}
}

// The new verb, parsed: wait ready, wait ready index, and nothing else after it.
TEST(RedSquirrelUiSuite, WaitReadyParses)
{
	RedSquirrelUiScript::Step step;
	std::string error;
	ASSERT_TRUE(RedSquirrelUiScript::ParseLine("wait ready", 1, step, error)) << error;
	EXPECT_EQ(step.verb, "wait ready");
	EXPECT_TRUE(step.argument.empty());
	ASSERT_TRUE(RedSquirrelUiScript::ParseLine("wait ready index", 2, step, error)) << error;
	EXPECT_EQ(step.argument, "index");
	EXPECT_FALSE(RedSquirrelUiScript::ParseLine("wait ready soon", 3, step, error));
	error.clear();
	EXPECT_TRUE(RedSquirrelUiScript::ParseLine("wait 1.5", 4, step, error));
	EXPECT_EQ(step.verb, "wait");
}

// Text that was UTF-8, read as Latin-1 and saved as UTF-8 again (a middle dot turns into "A-circumflex, middle dot") shows as junk on screen.
// The bytes C3 82..B4 followed by C2 80..BF are that pattern; no real text in this code base needs them.
TEST(RedSquirrelUiSuite, NoSourceFileHoldsDoubleEncodedText)
{
	const std::filesystem::path root = std::filesystem::path(REDSQUIRREL_UI_SCRIPTS_DIR) / ".." / "..";
	std::vector<std::string> problems;
	for (const char* folder : { "RSCore", "ui/imgui/RedSquirrel", "tests/ui" })
	{
		std::error_code ignored;
		for (std::filesystem::recursive_directory_iterator walk(root / folder, ignored), end; walk != end; walk.increment(ignored))
		{
			const std::string extension = walk->path().extension().string();
			if (extension != ".cpp" && extension != ".h" && extension != ".rsui" && extension != ".json")
				continue;
			std::ifstream file(walk->path(), std::ios::binary);
			const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			int line = 1;
			for (std::size_t at = 0; at + 3 < bytes.size(); ++at)
			{
				if (bytes[at] == '\n')
					++line;
				const auto byte = [&](std::size_t offset) { return static_cast<unsigned char>(bytes[at + offset]); };
				if (byte(0) == 0xC3 && byte(1) >= 0x82 && byte(1) <= 0xB4 && byte(2) == 0xC2 && byte(3) >= 0x80 && byte(3) <= 0xBF)
				{
					problems.push_back(std::filesystem::relative(walk->path(), root, ignored).generic_string() + ":" + std::to_string(line));
					break;
				}
			}
		}
	}
	EXPECT_TRUE(problems.empty()) << "double-encoded text in: " << ::testing::PrintToString(problems);
}
