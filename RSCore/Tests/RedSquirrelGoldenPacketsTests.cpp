#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>

#include "RSCore.h"
#include "RedSquirrelAdo.h"
#include "RedSquirrelAdoDemo.h"
#include "RedSquirrelAdoRecorded.h"
#include "RedSquirrelAdoStore.h"
#include "RedSquirrelAgentCommands.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelPrContextCommands.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelProvider.h"

using namespace redsquirrel;

// The golden packet set: builds the packets Copy to agent builds (the commands pr_context and agent_context, the same code path as the
// app's My PRs page, the MCP tools and the clipboard) for every branch of the golden repository and writes them as files, so a model can
// be asked about each packet alone. Nothing is sent anywhere and no model runs.
//
// It does nothing (the test is skipped) unless the golden repository exists. Where it looks:
//   REDSQUIRREL_GOLDEN_REPO   the repository made by tests/eval/golden/build_golden_repo.sh   (default: <source tree>/out/golden/repo)
//   REDSQUIRREL_GOLDEN_META   its meta folder (packets.json, ado/, expected/)                 (default: <repo>/../meta)
//   REDSQUIRREL_GOLDEN_OUT    where <case-id>.md and cases.json are written                   (default: <source tree>/out/golden/packets)
// Run it with the filter GoldenPackets.Generate; the defaults need no environment variable (the build queue passes none).
namespace
{
	const char* const kSecretValue = "gf_live_4f2a9c7d1e8b3a56";

	std::filesystem::path FromEnvironment(const char* name, const std::filesystem::path& fallback)
	{
		const std::string value = ReadEnvironment(name);
		return (value.empty() ? fallback : std::filesystem::path(value));
	}

	std::filesystem::path DefaultFolder(const char* leaf)
	{
		return (std::filesystem::path(REDSQUIRREL_SOURCE_TREE) / "out" / "golden" / leaf).lexically_normal();
	}

	std::string FlowName(const std::string& id)
	{
		static const std::map<std::string, std::string> names = { { "review", "Review" }, { "self-review", "Self-review" }, { "describe", "Describe" },
			{ "test-plan", "Test plan" }, { "risk-check", "Risk check" } };
		const auto found = names.find(id);
		return (found == names.end() ? std::string() : found->second);
	}

	// One fixed question per kind of agent packet, the same for every model. The pull request kinds carry theirs in the packet (the playbook's header).
	std::string AgentQuestion(const std::string& kind)
	{
		if (kind == "symbol")
			return "Explain what this symbol does, who calls it and what it calls. Name the files.";
		if (kind == "finding")
			return "Is this finding a real problem? Say why in one paragraph and give the fix.";
		return "Review this commit: what does it change and is anything wrong with it? Name the files and functions.";
	}

	std::string Trimmed(std::string text)
	{
		while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
			text.pop_back();
		return text;
	}

	void WriteText(const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	struct CoreGuard
	{
		~CoreGuard() { RSCore::Instance().Stop(); }
	};
}

TEST(GoldenPackets, Generate)
{
	const std::filesystem::path repo = FromEnvironment("REDSQUIRREL_GOLDEN_REPO", DefaultFolder("repo"));
	const std::filesystem::path meta = FromEnvironment("REDSQUIRREL_GOLDEN_META", repo.parent_path() / "meta");
	const std::filesystem::path out = FromEnvironment("REDSQUIRREL_GOLDEN_OUT", DefaultFolder("packets"));
	if (!std::filesystem::exists(repo / ".git") || !std::filesystem::exists(meta / "packets.json"))
		GTEST_SKIP() << "no golden repository at " << ToUtf8(repo) << " (build it with tests/eval/golden/build_golden_repo.sh, or set REDSQUIRREL_GOLDEN_REPO)";

	nlohmann::json plan;
	{
		std::ifstream file(meta / "packets.json", std::ios::binary);
		plan = nlohmann::json::parse(file);
	}
	std::filesystem::remove_all(out);
	std::filesystem::create_directories(out);
	RunProcess("git", { "checkout", "-q", "main" }, repo);   // the index is of main; every branch is read from git

	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_golden_db";
	std::filesystem::remove_all(folder);
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const CoreGuard guard;
	const RepositoryRecord repository = core.Repositories().Upsert("golden", ToUtf8(repo));
	const IndexRun run = IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);
	ASSERT_EQ(run.status, IndexStatus::Completed);

	const ado::AdoSnapshot snapshot = ado::SyncOnce(ado::DemoTarget(), {}, ado::RecordedFetch(meta / "ado"), {});
	ASSERT_TRUE(snapshot.error.empty()) << snapshot.error;
	ado::AdoStore(core.GetDatabase()).Save(repository.id, snapshot);

	CommandRegistry commands(CommandScope{ repository.id, repo }, nullptr);
	const PrContextSources sources{ core.GetDatabase(), repository.id, repo, core.Settings().retrieval.minEdgeConfidence, nullptr, std::filesystem::path() };
	AddPrContextCommands(commands, sources);
	AddAgentCommands(commands, sources, folder / "userdata");
	const CommandCaller agent{ "mcp:claude", CommandTier::Navigate, {}, {} };

	nlohmann::json cases = nlohmann::json::array();
	nlohmann::json leaks = nlohmann::json::array();
	std::size_t written = 0;
	for (const nlohmann::json& entry : plan["packets"])
	{
		const std::string id = entry["id"].get<std::string>();
		const std::string type = entry["type"].get<std::string>();
		const std::string depth = entry["depth"].get<std::string>();
		nlohmann::json item = { { "id", id }, { "depth", depth }, { "expected", entry["expected"] }, { "file", id + ".md" } };
		CommandResult result;
		if (type == "pr")
		{
			const std::string flowId = entry["flow"].get<std::string>();
			const PrFlow* flow = FindPrFlow(FlowName(flowId));
			ASSERT_NE(flow, nullptr) << flowId;
			item["kind"] = flowId;
			item["branch"] = entry["branch"];
			item["question"] = flow->header;
			item["answer_format"] = flow->footer;
			result = commands.Run("pr_context", { { "branch", entry["branch"].get<std::string>() }, { "flow", flow->name }, { "depth", depth } }, agent);
		}
		else
		{
			const std::string kind = entry["kind"].get<std::string>();
			item["kind"] = kind;
			item["question"] = AgentQuestion(kind);
			item["answer_format"] = "";
			nlohmann::json arguments = { { "kind", kind }, { "depth", depth } };
			if (kind == "commit")
			{
				const ProcessResult head = RunProcess("git", { "rev-parse", entry["branch"].get<std::string>() }, repo);
				arguments["key"] = Trimmed(head.output);
				item["branch"] = entry["branch"];
			}
			else if (kind == "finding")
			{
				arguments["check"] = entry["check"];
				arguments["path"] = entry["path"];
				arguments["line"] = entry["line"];
				arguments["message"] = entry["message"];
			}
			if (kind == "symbol")
			{
				// The index may qualify the name with the library's namespace; the plain name is tried second.
				const std::string key = entry["key"].get<std::string>();
				for (const std::string& candidate : { "symbol:ruckig::" + key, "symbol:" + key })
				{
					arguments["key"] = candidate;
					result = commands.Run("agent_context", arguments, agent);
					if (result.error.empty())
						break;
				}
			}
			else
				result = commands.Run("agent_context", arguments, agent);
		}
		if (!result.error.empty())
		{
			item["error"] = result.error;
			ADD_FAILURE() << id << ": " << result.error;
			cases.push_back(item);
			continue;
		}
		WriteText(out / (id + ".md"), result.text);
		++written;
		item["chars"] = result.text.size();
		item["tokens_est"] = static_cast<int>((result.text.size() + 3) / 4);
		if (result.data.contains("gatherTokens"))
			item["gather_tokens"] = result.data["gatherTokens"];
		if (result.text.find(kSecretValue) != std::string::npos || result.text.find(ToUtf8(repo)) != std::string::npos)
			leaks.push_back(id);
		cases.push_back(item);
	}
	nlohmann::json document = { { "repository", ToUtf8(repo.filename()) }, { "version", plan["version"] }, { "count", written }, { "leaks", leaks }, { "cases", cases } };
	WriteText(out / "cases.json", document.dump(1) + "\n");
	EXPECT_TRUE(leaks.empty()) << "packets with the secret value or this PC's repository path: " << leaks.dump();
	EXPECT_GE(written, plan["packets"].size() * 9 / 10);
	std::error_code ignored;   // the core still holds the database here (CoreGuard stops it after); the next run clears the folder
	std::filesystem::remove_all(folder, ignored);
}
