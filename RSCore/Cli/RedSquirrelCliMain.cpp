// rs: RedSquirrel on the command line, for people, scripts, CI and AI command lines (Claude Code,
// Copilot), and "rs mcp" as an MCP server for hosts that load one. Same commands as the app.
#include "RedSquirrelActionLog.h"
#include "RedSquirrelStaticChecks.h"
#include <fstream>
#include <iterator>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <shellapi.h>
#endif

#include "RSCore.h"
#include "RedSquirrelAdoCommands.h"
#include "RedSquirrelLibraryCommands.h"
#ifdef REDSQUIRREL_WITH_TESTBENCH
#include "RedSquirrelTestCommands.h"
#endif
#include "RedSquirrelCliArguments.h"
#include "RedSquirrelVersion.h"
#include "RedSquirrelBuildInfo.h"
#include "RedSquirrelCliChat.h"
#include "RedSquirrelCliFlows.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelContextSeed.h"
#include "RedSquirrelEval.h"
#include "RedSquirrelGitCommands.h"
#include "RedSquirrelReplayCommands.h"
#include "RedSquirrelHostSetup.h"
#include "RedSquirrelMemoryCommands.h"
#include "RedSquirrelSeal.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelSettingsCommands.h"
#include "RedSquirrelFlowCommands.h"
#include "RedSquirrelMeaningSearch.h"
#include "RedSquirrelAtlasCommands.h"
#include "RedSquirrelAgentCommands.h"
#include "RedSquirrelPrContextCommands.h"
#include "RedSquirrelStoryCommands.h"
#include "RedSquirrelReviewEvalCommands.h"
#include "RedSquirrelStaticCommands.h"
#include "RedSquirrelViewCommands.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelMcpServer.h"
#include "RedSquirrelAgentMcpServer.h"
#include "RedSquirrelAgentToolsIndex.h"
#include "RedSquirrelRemoteTools.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelAtlasWriter.h"
#include "RedSquirrelIndexPack.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	// The arguments as UTF-8; on Windows argv is in the ANSI code page, so read the wide command line.
	std::vector<std::string> Arguments(int argc, char** argv)
	{
#ifdef _WIN32
		(void)argc;
		(void)argv;
		int count = 0;
		wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
		std::vector<std::string> arguments;
		for (int index = 1; index < count; ++index)
			arguments.push_back(ToUtf8(std::filesystem::path(wide[index])));
		LocalFree(wide);
		return arguments;
#else
		return std::vector<std::string>(argv + 1, argv + argc);
#endif
	}

	void PrepareConsole(bool binaryStreams)
	{
#ifdef _WIN32
		SetConsoleOutputCP(CP_UTF8);
		if (binaryStreams)
		{
			_setmode(_fileno(stdin), _O_BINARY);    // MCP: exact lines, no CR added or removed
			_setmode(_fileno(stdout), _O_BINARY);
		}
#else
		(void)binaryStreams;
#endif
	}

	void PrintHelp(const CommandRegistry& registry)
	{
		std::cout << "rs [--repo <folder> | -C <folder>] [--data <folder>] [--json] [--no-index] <command> [value ...] [name=value ...]\n\n"
			"  help [command]   this list, or one command's parameters\n"
			"  index            update the index and say what changed\n"
			"  pack export [f]  write the index and Atlas texts of this repository to one file for the team\n"
			"  pack import <f>  check the pack is for this repository, take its Atlas texts and index from it\n"
			"  mcp              serve the commands to an MCP host over stdio\n"
			"  mcp-agent        serve the agent pipeline (packet, jobs, tools by class, result) to an MCP host over stdio; off until Settings > Agents turns mcp_enabled on\n"
			"  host <claude|copilot|copilot-cli> [write]   connect Claude Code, Copilot in VS Code or the Copilot CLI to rs mcp\n"
			"                   (shows the files; write saves them)\n"
			"  log [words] [days=N] [limit=N]   your activity log, newest last; log level [summary|full] shows or sets how much it keeps;\n"
			"                   log pack [days=30] merges older days into one file per month\n"
			"  eval <cases.json> [seed=off]   score questions with known answers against this repository\n"
			"  prcheck [base..head] [pr=N] [level=3] [format=md|html|sarif|junit|csv|json] [out=file]   the team's pull request rules\n"
			"                   on those commits (pr_check); exits with 1 when a finding is an error\n"
			"  about            the version and the build features (what this build can do, Allow scripts, listening ports); for IT checks\n"
			"  schema list | get <kind> | write <folder>   the schemas of RedSquirrel's files (index, one kind, or all into a folder)\n"
			"  flows list | catalog | dsl <file.xml|\"a>b\"> | import <file.json|.xml|.txt> [to=mine|team|<folder>] | lint [files|team]\n"
			"        | index <folder> | feedback [<id> rating=1..5 note=...]\n"
			"                   the flow library: one-line steps, import, and checks of every preset (offline dry run)\n"
			"  chat \"<question>\" [flow=Ask] [model=<name>] [timeout=300]   run a flow with its model steps, as the app does;\n"
			"                   prints the answer (--json: answer, steps, tokens per step, time); stops at an approval\n";
		std::string area;
		for (const Command* command : registry.List())
		{
			if (command->area != area)
			{
				area = command->area;
				std::cout << "\n" << area << ":\n";
			}
			std::cout << "  " << command->name << std::string(command->name.size() < 17 ? 17 - command->name.size() : 1, ' ') << command->summary << "\n";
		}
	}

	// pr_check for CI: the report to stdout or out=, exit 1 when a finding is an error, 2 when it could not run.
	int RunPrCheck(const CommandRegistry& registry, const CliOptions& options, const std::string& outFile)
	{
		const Command* command = registry.Find("pr_check");
		Json arguments;
		if (command == nullptr)
			return 2;
		if (const std::string problem = CliArguments(*command, options.values, arguments); !problem.empty())
		{
			std::cerr << problem << "\n\n" << CommandUsage(*command);
			return 2;
		}
		if (options.json && !arguments.contains("format"))
			arguments["format"] = "json";
		const CommandResult result = registry.Run("pr_check", arguments, { "cli", DefaultMaxTier("cli"), {}, {} });
		if (!result.error.empty())
		{
			std::cerr << result.error << "\n";
			return 2;
		}
		if (outFile.empty())
			std::cout << result.text << (result.text.empty() || result.text.back() == '\n' ? "" : "\n");
		else
		{
			std::ofstream file(FromUtf8(outFile), std::ios::binary | std::ios::trunc);
			if (file)
			{
				file << result.text;
				file.flush();
			}
			if (!file)
			{
				// A CI step must not pass because the report it uploads was never written.
				std::cerr << "Could not write " << outFile << "\n";
				return 2;
			}
			std::cerr << result.data.value("findings", Json::array()).size() << " findings, " << result.data.value("errors", 0) << " errors, " << outFile << "\n";
		}
		return result.data.value("errors", 0) > 0 ? 1 : 0;
	}

	int RunCommand(const CommandRegistry& registry, const CliOptions& options)
	{
		const Command* command = registry.Find(options.command);
		if (command == nullptr)
		{
			std::cerr << "Unknown command '" << options.command << "'; 'rs help' lists them\n";
			return 2;
		}
		Json arguments;
		if (const std::string problem = CliArguments(*command, options.values, arguments); !problem.empty())
		{
			std::cerr << problem << "\n\n" << CommandUsage(*command);
			return 2;
		}
		const CommandResult result = registry.Run(command->name, arguments, { "cli", DefaultMaxTier("cli"), {}, {} });
		if (options.json)
			std::cout << Json{ { "ok", result.error.empty() }, { "text", result.text }, { "data", result.data }, { "error", result.error } }.dump(2) << "\n";
		else if (result.error.empty())
			std::cout << result.text << (result.text.empty() || result.text.back() == '\n' ? "" : "\n");
		else
			std::cerr << result.error << "\n";
		return result.error.empty() ? 0 : 1;
	}
}

namespace
{
	std::filesystem::path ThisProgram(const char* fallback)
	{
#ifdef _WIN32
		wchar_t path[MAX_PATH] = {};
		if (GetModuleFileNameW(nullptr, path, MAX_PATH) > 0)
			return std::filesystem::path(path);
#else
		std::error_code error;
		if (const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error); !error)
			return self;
#endif
		std::error_code error2;
		return std::filesystem::absolute(fallback, error2);
	}

	int SetUpHost(const CliOptions& options, const char* programName)
	{
		const std::string host = options.values.empty() ? std::string() : options.values[0];
		const bool write = options.values.size() > 1 && options.values[1] == "write";
		std::error_code ignored;
		const std::filesystem::path root = std::filesystem::weakly_canonical(options.repository, ignored);
		std::string error;
		const std::vector<HostFile> files = HostSetupFiles(host, root, ThisProgram(programName), error);
		if (!error.empty())
		{
			std::cerr << error << "\n";
			return 2;
		}
		for (const HostFile& file : files)
		{
			if (!write)
			{
				std::cout << "== " << ToUtf8(file.relPath) << (file.exists ? " (updated)" : " (new)") << "\n" << file.content << "\n";
				continue;
			}
			std::filesystem::create_directories((root / file.relPath).parent_path(), ignored);
			std::ofstream stream(root / file.relPath, std::ios::binary);
			stream << file.content;
			if (!stream)
			{
				std::cerr << "Could not write " << ToUtf8(file.relPath) << "\n";
				return 1;
			}
			std::cout << "Wrote " << ToUtf8(file.relPath) << "\n";
		}
		if (!write)
			std::cout << "Nothing written yet; run again with 'write' to save these files.\n";
		return 0;
	}
}

namespace
{
	// rs log: reads the person's own log; it is not written to it.
	int ShowLog(const CliOptions& options, const std::filesystem::path& folder, AppConfigStore& config)
	{
		if (!options.values.empty() && options.values.front() == "level")
		{
			if (options.values.size() > 1)
			{
				if (const std::string problem = WriteSetting(config, "log_detail", options.values[1]); !problem.empty())
				{
					std::cerr << problem << "\n";
					return 2;
				}
			}
			const std::string level = ReadSetting(config, "log_detail");
			std::cout << "Activity log level: " << level << (level == "full" ? (CanSeal() ? " (answers sealed for you on this machine)" : " (owner-only files)") : "") << "\n";
			return 0;
		}
		if (!options.values.empty() && options.values.front() == "pack")
		{
			const int keepDays = options.values.size() > 1 && options.values[1].rfind("days=", 0) == 0 ? std::atoi(options.values[1].c_str() + 5) : 30;
			std::string error;
			const int packed = PackActivity(folder, keepDays, error);
			std::cout << "Packed " << packed << " day files older than " << keepDays << " days into monthly files\n";
			if (!error.empty())
				std::cerr << error << "\n";
			return error.empty() ? 0 : 1;
		}
		ActivityQuery query;
		for (const std::string& value : options.values)
		{
			const bool days = value.rfind("days=", 0) == 0;
			if (days || value.rfind("limit=", 0) == 0)
			{
				const std::string number = value.substr(days ? 5 : 6);
				if (number.empty() || number.size() > 6 || !std::all_of(number.begin(), number.end(), [](unsigned char digit) { return std::isdigit(digit) != 0; }))
				{
					std::cerr << (days ? "days" : "limit") << " must be a whole number, e.g. " << (days ? "days=7" : "limit=50") << "\n";
					return 2;
				}
				(days ? query.days : query.limit) = std::stoi(number);
			}
			else
				query.words += (query.words.empty() ? "" : " ") + value;
		}
		const std::vector<Json> entries = ReadActivity(folder, query);
		if (options.json)
			std::cout << Json(entries).dump(1) << "\n";
		else
			std::cout << ActivityToText(entries);
		return 0;
	}
}

namespace
{
	// rs static [folder or file ...] [level=0..3] [format=md|html|sarif|junit|csv|json] [out=file]: the static checks on the
	// repository (-C), or on the folders and files named under it. No index, no model; the report goes to stdout or out=.
	// rs schema list | get <kind> | write <folder>: no database, no index; the schemas are built in.
	int RunSchema(const CliOptions& options)
	{
		const std::string action = options.values.empty() ? "list" : options.values.front();
		if (action == "list")
		{
			std::cout << SchemaIndexJson() << "\n";
			return 0;
		}
		if (action == "get" && options.values.size() == 2)
		{
			const std::optional<std::string> text = SchemaText(options.values[1]);
			if (!text)
			{
				std::cerr << "No schema " << options.values[1] << "; rs schema list names them\n";
				return 2;
			}
			std::cout << *text << (text->empty() || text->back() == '\n' ? "" : "\n");
			return 0;
		}
		if (action == "write" && options.values.size() == 2)
		{
			const std::vector<std::filesystem::path> written = WriteSchemaFolder(FromUtf8(options.values[1]), true);
			std::cerr << written.size() << " files written to " << options.values[1] << "\n";
			return written.empty() ? 1 : 0;
		}
		std::cerr << "rs schema list | rs schema get <kind> | rs schema write <folder>\n";
		return 2;
	}

	int RunStatic(const CliOptions& options)
	{
		std::error_code error;
		const std::filesystem::path root = std::filesystem::weakly_canonical(options.repository, error);
		std::vector<std::string> paths;
		int level = 1;
		std::string format = options.json ? "json" : "md";
		std::string out;
		for (const std::string& value : options.values)
		{
			if (value.rfind("level=", 0) == 0)
				level = std::clamp(std::atoi(value.c_str() + 6), 0, 3);
			else if (value.rfind("format=", 0) == 0)
				format = value.substr(7);
			else if (value.rfind("out=", 0) == 0)
				out = value.substr(4);
			else
				paths.push_back(value);
		}
		const std::string rootText = ToUtf8(root);
		const std::vector<std::string> files = StaticFilesUnder(rootText, paths);
		StaticOptions checks;
		checks.checks = StaticChecksUpTo(level);
		StaticRun run = RunStaticChecks(rootText, files, checks);
		run.scope = paths.empty() ? "Repository " + ToUtf8(root.filename()) : (paths.size() == 1 ? "Path " + paths.front() : std::to_string(paths.size()) + " paths");
		const std::string report = format == "html" ? StaticReportHtml(run) : format == "sarif" ? StaticReportSarif(run) : format == "junit" ? StaticReportJUnit(run)
			: format == "csv" ? StaticReportCsv(run) : format == "json" ? StaticReportJson(run) : StaticReportMarkdown(run);
		if (out.empty())
			std::cout << report;
		else
		{
			std::ofstream file(out, std::ios::binary);
			file << report;
			std::cerr << run.findings.size() << " findings in " << run.files << " files, " << out << "\n";
		}
		return run.findings.empty() ? 0 : 1;
	}
}

namespace
{
	// rs pack export [file] | rs pack import <file>: the team's prebuilt index and Atlas texts.
	int RunPack(const CliOptions& options, RSCore& core, const RepositoryRecord& repository, const std::filesystem::path& dataFolder)
	{
		const std::string action = options.values.empty() ? std::string() : options.values.front();
		const std::filesystem::path atlas = AtlasWrittenFileIn(dataFolder, repository.id);
		if (action == "export")
		{
			const std::filesystem::path file = options.values.size() > 1 ? FromUtf8(options.values[1])
				: dataFolder / "Exports" / (repository.name + ".rspack");
			if (options.refreshIndex)
				IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
			const IndexPackExport written = ExportIndexPack(core.GetDatabase(), repository, atlas, file);   // its hash is in the line below
			if (!written.ok)
			{
				std::cerr << written.error << "\n";
				return 1;
			}
			std::cout << "Wrote " << ToUtf8(file) << ": " << DescribeIndexPack(written.info) << "\n";
			return 0;
		}
		if (action == "import" && options.values.size() > 1)
		{
			const IndexPackImport prepared = PrepareIndexPackImport(FromUtf8(options.values[1]), FromUtf8(repository.rootPath), atlas);
			if (!prepared.ok)
			{
				std::cerr << prepared.error << "\n";
				return 1;
			}
			IndexOptions indexOptions;
			indexOptions.seed = prepared.seed;
			const IndexRun run = IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, indexOptions, nullptr);
			if (run.status == IndexStatus::Completed)
				RecordImportedPack(core.GetDatabase(), repository.id, prepared.info);
			// Packs are trusted input: say where it came from, so the person can tell it is a colleague's.
			std::cout << "Pack from " << (prepared.info.remote.empty() ? std::string("an unnamed remote") : prepared.info.remote)
				<< " (import packs only from colleagues): " << DescribeIndexPack(prepared.info) << "\n" << IndexStatusName(run.status) << ": " << run.filesReused
				<< " files taken from the pack, " << (run.filesParsed - run.filesReused) << " parsed (they differ from the pack), "
				<< prepared.atlasTextsAdded << " Atlas texts added\n";
			if (!run.error.empty())
				std::cerr << run.error << "\n";
			return run.status == IndexStatus::Completed ? 0 : 1;
		}
		std::cerr << "rs pack export [file] | rs pack import <file>\n";
		return 2;
	}
}

int main(int argc, char** argv)
{
	CliOptions options = ParseCommandLine(Arguments(argc, argv));
	// rs prcheck [base..head] [out=file]: pr_check with the range as a plain value; out= is written here, not by the command.
	std::string prCheckOut;
	if (options.command == "review-eval")
	{
		options.command = "review_eval";   // the command is review_eval; the hyphen is how it is typed
		options.refreshIndex = false;      // it reads git and the tree of each case's checkout, not the index
		for (std::string& value : options.values)
			if (value == "--verbose" || value == "-v")
				value = "verbose=true";   // the time of every step of every case
	}
	if (options.command == "prcheck")
	{
		options.command = "pr_check";
		options.refreshIndex = false;   // git and the Azure DevOps copy only: the index is not used
		std::vector<std::string> values;
		for (const std::string& value : options.values)
		{
			if (value.rfind("out=", 0) == 0)
				prCheckOut = value.substr(4);
			else if (value.find('=') == std::string::npos && value != "help")
				values.push_back("range=" + value);
			else
				values.push_back(value);
		}
		options.values = values;
	}
	if (IsMcpCommand(options.command))
	{
		const std::string refusal = McpBuildRefusal(McpServerInThisBuild());
		if (!refusal.empty())
		{
			std::cerr << refusal << "\n";
			return 1;
		}
	}
	PrepareConsole(options.command == "mcp" || options.command == "mcp-agent");
	if (options.command == "version")
	{
		std::cout << "rs " << kRedSquirrelVersion << "\n";
		return 0;
	}
	if (!options.error.empty())
	{
		std::cerr << options.error << "; 'rs help' shows the options\n";
		return 2;
	}
	if (options.command == "host")
		return SetUpHost(options, argc > 0 ? argv[0] : "rs");
	if (options.command == "static")
		return RunStatic(options);
	if (options.command == "schema")
		return RunSchema(options);
	if (options.command == "flows")
	{
		std::error_code error;
		const std::filesystem::path root = std::filesystem::weakly_canonical(options.repository, error);
		const std::filesystem::path dataFolder = options.dataFolder.empty() ? DefaultDataFolder() : options.dataFolder;
		const FlowsCliPlaces places{ root, root / CoreSettings().index.sharedIndexFolder / "flows", dataFolder / "Flows", PresetFolders(root),
			dataFolder / "UserData" };
		return RunFlowsCli(options.values, places, options.json, std::cout, std::cerr);
	}

	// Only problems go to stderr; stdout is the answer (and the MCP channel).
	SetLogSink([](LogLevel level, std::string_view message)
	{
		if (level >= LogLevel::Warning)
			std::cerr << "[RedSquirrel] " << message << "\n";
	});

	CoreSettings settings;
	const std::filesystem::path dataFolder = options.dataFolder.empty() ? DefaultDataFolder() : options.dataFolder;
	settings.storage.databaseFile = dataFolder / "redsquirrel.db";
	{
		ActionLogSettings actionLog;   // everything this command starts or writes goes to the action log, on this PC only
		actionLog.folder = dataFolder / "actions";
		ActionLogConfigure(actionLog);
	}
	if (options.command == "mcp-agent")
		LogToFile(dataFolder / "redsquirrel-mcp.log");   // stdout is the protocol: the log goes to a file only
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	ApplyScriptSettings(core.AppConfig());   // Allow scripts is off unless a person turned it on

	if (options.command == "about")
	{
		std::cout << "rs " << kRedSquirrelVersion << "\n" << BuildFeaturesText("Offline", ScriptsAllowed()) << "\n";   // the CLI never connects to a model
		return 0;
	}
	if (options.command == "log")
		return ShowLog(options, dataFolder / "Activity", core.AppConfig());

	std::error_code error;
	const std::filesystem::path root = std::filesystem::weakly_canonical(options.repository, error);
	const RepositoryRecord repository = core.Repositories().Upsert(ToUtf8(root.filename()), ToUtf8(root));
	const auto refresh = [&core, &repository]
	{
		return IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
	};

	if (options.command == "pack")
		return RunPack(options, core, repository, dataFolder);

	int exitCode = 0;
	if (options.command == "index")
	{
		const IndexRun run = refresh();
		// The symbols are those of the files parsed now; the links are the whole graph, which is resolved again.
		const bool unchanged = run.filesParsed == 0 && run.filesFailed == 0;
		std::cout << IndexStatusName(run.status) << ": " << run.filesTotal << " files, " << run.filesParsed << " parsed";
		if (!unchanged)
			std::cout << " (" << run.symbolsWritten << " symbols)";
		std::cout << ", " << run.filesFailed << " failed; the index holds " << core.Symbols().Count(repository.id) << " symbols and "
			<< run.edgesWritten << " links" << (unchanged ? " (nothing changed)" : "") << "\n";
		if (!run.error.empty())
			std::cerr << run.error << "\n";
		exitCode = run.status == IndexStatus::Completed ? 0 : 1;
	}
	else
	{
		if (options.refreshIndex && options.command != "help")
			refresh();
		CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
		GraphQueries graph(core.GetDatabase(), core.Settings().retrieval.minEdgeConfidence);
		auto activity = std::make_shared<ActivityLog>(dataFolder / "Activity");
		activity->SetDetail(ActivityDetailFrom(ReadSetting(core.AppConfig(), "log_detail")));
		CommandRegistry registry({ repository.id, root }, activity);
		AddCodeCommands(registry, { search, graph, core.Files(), core.Symbols(), repository.id, root, core.Settings().retrieval.chunkContextLines });
		AddGitCommands(registry, root);
		AddReplayCommands(registry, root, dataFolder / "UserData");   // the branch replay; the terminal runs its reading steps
		AddAskCommand(registry, core.GetDatabase(), repository.id, root, dataFolder);   // offline meaning search
		AddViewCommands(registry, { core.GetDatabase(), graph, repository.id, core.Settings().retrieval.minEdgeConfidence, root });
		AddStoryCommands(registry, { core.GetDatabase(), repository.id, root, core.Settings().retrieval.minEdgeConfidence });   // a branch against its story
		AddStaticCommands(registry, root, dataFolder / "Reports" / ToUtf8(root.filename()));   // the static checks, for flows
		AddReviewEvalCommands(registry, root, dataFolder);   // rs review-eval: the PR review evaluation set
		AddAtlasCommands(registry, { core.GetDatabase(), graph, repository.id, core.Settings().retrieval.minEdgeConfidence, root });
		AddMemoryCommands(registry, { core.GetDatabase(), core.Files(), repository.id, root, dataFolder });
		AddSettingsCommands(registry, core.AppConfig());
		AddSchemaCommands(registry);   // what an agent should return for each kind of file
		AddPrContextCommands(registry, { core.GetDatabase(), repository.id, root, core.Settings().retrieval.minEdgeConfidence, GuidelinesReader(core.AppConfig(), root), dataFolder / "Reports" / ToUtf8(root.filename()) });   // the packet of a pull request
		AddAgentCommands(registry, { core.GetDatabase(), repository.id, root, core.Settings().retrieval.minEdgeConfidence, GuidelinesReader(core.AppConfig(), root), dataFolder / "Reports" / ToUtf8(root.filename()) }, dataFolder / "UserData");   // Copy to agent
		AddAdoCommands(registry, { core.GetDatabase(), repository.id, root });   // the copy the app synced; rs never reaches ADO itself
		AddLibraryCommands(registry, { core.GetDatabase(), core.AppConfig(), repository.id });   // specs from document libraries
#ifdef REDSQUIRREL_WITH_TESTBENCH
		// MCP hosts may list, read statistics and draft suites; approving and running stay with a person.
		AddTestCommands(registry, { root, TestDataFolder(dataFolder), dataFolder / "Flows" }, options.command == "mcp");
#endif
		// flow_draft asks a model when one is connected (rs flow_draft); `rs mcp` hands the palette to the host's own model instead.
		FlowDraftModel flowDrafter;
		if (options.command == "flow_draft")
		{
			const std::vector<std::shared_ptr<const ChatProvider>> draftProviders = CliProviders(core, std::shared_ptr<HttpTransport>(MakeSystemTransport()));
			if (!draftProviders.empty())
				flowDrafter = [provider = draftProviders.front()](const std::string& system, const std::string& prompt, std::string& error)
				{
					ChatRequest request;
					request.system = system;
					request.maxTokens = 8192;
					request.messages.push_back({ ChatRole::User, prompt, {}, {}, false });
					const ModelTurn turn = provider->Complete(request);
					error = turn.error;
					return turn.text;
				};
		}
		AddFlowCommands(registry, root / core.Settings().index.sharedIndexFolder / "flows", dataFolder / "Flows", flowDrafter, &core.FlowRuns());   // every flow is a command too
		// Other MCP servers of this repository (.redsquirrel/mcp-servers.json), behind their tiers, for a person at
		// the command line. Started only when they may be needed, so a plain code question stays quick. Never for
		// `rs mcp`: a host that wants another server connects to it itself, under its own trust settings, instead
		// of reaching it through RedSquirrel.
		std::vector<std::shared_ptr<McpClient>> remoteClients;
		if (options.command == "help" || (options.command != "mcp" && options.command != "mcp-agent" && options.command != "chat" && registry.Find(options.command) == nullptr))
		{
			std::string remoteError;
			std::vector<std::string> problems;
			remoteClients = AddRemoteServerCommands(registry, ReadRemoteServers(root, remoteError), problems);
			if (!remoteError.empty())
				problems.push_back(remoteError);
			for (const std::string& problem : problems)
				std::cerr << "[RedSquirrel] " << problem << "\n";
		}

		if (options.command == "help" && options.values.empty())
			PrintHelp(registry);
		else if (options.command == "help")
		{
			const Command* command = registry.Find(options.values.front());
			std::cout << (command != nullptr ? CommandUsage(*command) : "Unknown command '" + options.values.front() + "'\n");
		}
		else if (options.command == "eval")
		{
			// rs eval <cases.json> [seed=off]: questions with known answers, scored against this repository.
			std::string error;
			const std::vector<EvalCase> cases = options.values.empty() ? std::vector<EvalCase>() : ReadEvalCases(options.values.front(), error);
			if (options.values.empty() || !error.empty())
			{
				std::cerr << (options.values.empty() ? "Give the cases file: rs eval <cases.json>" : error) << "\n";
				exitCode = 2;
			}
			else
			{
				const bool withSeed = std::find(options.values.begin(), options.values.end(), "seed=off") == options.values.end();
				std::string branch = RunProcess("git", { "rev-parse", "--abbrev-ref", "HEAD" }, root).output;
				while (!branch.empty() && std::isspace(static_cast<unsigned char>(branch.back())))
					branch.pop_back();
				const SeedSources seedSources{ search, graph, core.Files(), core.Symbols(), core.Settings().retrieval, nullptr };
				const auto seedFor = [&](const std::string& question)
				{
					return BuildContextSeed(seedSources, { repository.id, root, question, {}, {} }).text;
				};
				std::vector<EvalOutcome> outcomes;
				for (const EvalCase& evalCase : cases)
					outcomes.push_back(RunEvalCase(evalCase, registry, withSeed ? std::function<std::string(const std::string&)>(seedFor) : nullptr, branch));
				std::cout << EvalReport(cases, outcomes, branch);
			}
		}
		else if (options.command == "chat")
		{
			const CliChatOptions chatOptions = ParseChatValues(options.values);
			std::vector<std::shared_ptr<const ChatProvider>> providers = CliProviders(core, std::shared_ptr<HttpTransport>(MakeSystemTransport()));
			if (!chatOptions.error.empty())
			{
				std::cerr << chatOptions.error << "\n";
				exitCode = 2;
			}
			else if (providers.empty())
			{
				std::cerr << "No model can run: RedSquirrel is offline or has no model. Set model_mode to connected "
					"(rs set_setting model_mode connected) and add a model in Settings > Models. "
					"Offline, run_flow runs a flow's command steps.\n";
				exitCode = 2;
			}
			else
			{
				const ChatOnceResult result = RunCliChat({ core, repository, root, dataFolder, registry, search, graph, activity },
					std::move(providers), chatOptions);
				if (options.json)
					std::cout << ChatOnceToJson(result).dump(2) << "\n";
				else
				{
					std::cout << result.answer << "\n";
					std::cerr << "\n" << ChatOnceUsageText(result);
					if (result.status == "waiting")
						std::cerr << "The run waits for an approval: decide in the app (the conversation is there).\n";
				}
				exitCode = result.status == "finished" ? 0 : result.status == "waiting" ? 3 : 1;
			}
		}
		else if (options.command == "mcp")
		{
			McpServer server(registry, [&refresh] { refresh(); });
			server.Serve(std::cin, std::cout);
		}
		else if (options.command == "mcp-agent")
		{
			AgentMcpConfig agent;
			agent.enabled = (ReadSetting(core.AppConfig(), "mcp_enabled") == "on");
			agent.dataFolder = dataFolder;
			agent.repoRoot = root;
			// packet_get is Copy to agent: the agent_context command, then the same rebuild the app does, so the content id is the clipboard's.
			agent.packetSource = [&registry, &refresh, root](const Json& arguments, AgentPacket& packet, std::string& problem)
			{
				const Command* command = registry.Find("agent_context");
				if (command == nullptr)
				{
					problem = "The agent_context command is not available";
					return false;
				}
				Json asked = Json::object();
				for (const char* key : { "kind", "depth", "key", "path", "first_line", "last_line", "notes", "check", "line", "message" })
					if (arguments.contains(key))
						asked[key] = arguments[key];
				if (!asked.contains("kind"))
					asked["kind"] = "pr";
				if (asked["kind"] == "pr" && !asked.contains("key"))
				{
					std::string branch = RunProcess("git", { "rev-parse", "--abbrev-ref", "HEAD" }, root).output;
					while (!branch.empty() && std::isspace(static_cast<unsigned char>(branch.back())))
						branch.pop_back();
					asked["key"] = branch;
				}
				Json checked;
				problem = CheckArguments(*command, asked, checked);
				if (!problem.empty())
					return false;
				refresh();
				const CommandResult result = command->run(checked);
				if (!result.error.empty())
				{
					problem = result.error;
					return false;
				}
				AgentOrigin origin;
				const Json& from = result.data.value("origin", Json::object());
				origin.repository = from.value("repository", std::string());
				origin.branch = from.value("branch", std::string());
				origin.commit = from.value("commit", std::string());
				origin.base = from.value("base", std::string());
				origin.baseSha = from.value("baseSha", std::string());
				std::string contentId;
				if (!RebuildAgentPacketFromCopy(result.text, result.data.value("title", std::string()), result.data.value("kind", std::string()), result.data.value("depth", std::string()),
					result.data.value("tokens", 0), result.data.value("notIncluded", std::vector<std::string>()), origin, result.data.value("notes", std::string()), packet, contentId))
				{
					problem = "The packet could not be rebuilt from the context";
					return false;
				}
				return true;
			};
			// The tools that need the index: the same registry commands the app's jobs use.
			agent.backendFactory = [&registry, &core, &repository]
			{
				AgentToolBackend backend;
				const CommandCaller caller{ "mcp-agent", CommandTier::Navigate, {}, {} };
				const auto viaCommand = [&registry, caller](const char* name, const char* argument, const char* from)
				{
					return [&registry, caller, name, argument, from](const AgentToolCall& call) -> ToolResult
					{
						const std::string value = (call.arguments.contains(from) && call.arguments[from].is_string() ? call.arguments[from].get<std::string>() : std::string());
						const CommandResult result = registry.Run(name, { { argument, value } }, caller);
						return { result.error.empty() ? result.text : result.error, !result.error.empty() };
					};
				};
				backend.bodies["index.search"] = viaCommand("search_symbols", "query", "query");
				backend.bodies["symbol.callers"] = viaCommand("callers", "symbol", "symbol");
				backend.tests = AgentGraphTestImpact(core.GetDatabase(), repository.id, core.Settings().retrieval.minEdgeConfidence);
				return backend;
			};
			AgentMcpServer server(agent);
			server.Serve(std::cin, std::cout);
		}
		else if (options.command == "pr_check" && !(options.values.size() == 1 && options.values.front() == "help"))
			exitCode = RunPrCheck(registry, options, prCheckOut);
		else
			exitCode = RunCommand(registry, options);
	}
	core.Stop();
	return exitCode;
}
