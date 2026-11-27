#include "GUI_RedSquirrelTestsPlace.h"
#include "RedSquirrelStaticStartGate.h"
#include "RedSquirrelUiBackground.h"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <ctime>
#include <thread>
#include <fstream>
#include <map>
#include <sstream>
#include <utility>

#include "GUI_RedSquirrelAgentCard.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
#include "RSCore.h"
#include "RedSquirrelGuideMe.h"
#include "RedSquirrelAnalysisSetup.h"
#include "RedSquirrelAgentContext.h"
#include "GUI_RedSquirrelCitation.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelReviewEval.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelSecretStore.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelBaseline.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"
#include "imgui_internal.h"   // BringWindowToDisplayFront: the page stays over the docked panels

namespace redsquirrel
{
	namespace
	{
		// The arguments of Copy to agent for a finding: the report carries the findings of the same check, so the similar ones travel with it.
		Json FindingAgentArguments(const StaticRun& run, const StaticFinding& finding)
		{
			StaticRun same;
			same.scope = run.scope;
			same.findings.push_back(finding);
			for (const StaticFinding& other : run.findings)
				if (other.check == finding.check && !(other.path == finding.path && other.line == finding.line) && same.findings.size() < 60)
					same.findings.push_back(other);
			return Json{ { "kind", "finding" }, { "check", finding.check }, { "path", finding.path }, { "line", finding.line }, { "message", finding.message },
				{ "report", StaticReportJson(same) } };
		}
	}
}

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		// The "path:line" button that opens the file at the line. A long path keeps its file name (".../Name.cpp:12"); the tooltip has all of it.
		bool WhereButton(const std::string& path, int line)
		{
			const std::string suffix = ":" + std::to_string(line);
			const float room = ImGui::GetContentRegionAvail().x * 0.4f;
			std::string shown = path;
			if (ImGui::CalcTextSize((path + suffix).c_str()).x > room)
			{
				const std::size_t slash = path.find_last_of('/');
				const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
				shown = "\xE2\x80\xA6/" + name;
				if (ImGui::CalcTextSize((shown + suffix).c_str()).x > room)
					shown = FitToWidth(name, (std::max)(room - ImGui::CalcTextSize(suffix.c_str()).x, 20.0f));
			}
			const bool clicked = ImGui::SmallButton((shown + suffix + "##" + path).c_str());   // the full path is the id: two cut paths may read alike
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s%s\nOpen the file at this line", path.c_str(), suffix.c_str());
			return clicked;
		}

		// A check's severity as the run's rules rated it (its checkInfo), else the catalogue's; "note" when unknown.
		std::string CheckSeverity(const StaticRun& run, const std::string& id)
		{
			for (const StaticCheck& info : run.checkInfo)
				if (info.id == id)
					return info.severity;
			const StaticCheck* check = FindStaticCheck(id);
			return (check != nullptr ? check->severity : std::string("note"));
		}

		std::string CheckName(const StaticRun& run, const std::string& id)
		{
			for (const StaticCheck& info : run.checkInfo)
				if (info.id == id && !info.name.empty())
					return info.name;
			const StaticCheck* check = FindStaticCheck(id);
			return (check != nullptr ? check->name : id);
		}

		Token Tone(const std::string& severity)
		{
			return severity == "error" ? Token::Error : severity == "warning" ? Token::Warning : Token::Info;
		}

		std::string Stamp()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
			return text;
		}

		bool InputString(const char* id, std::string& text, const char* hint)
		{
			char buffer[512];
			const std::size_t length = (std::min)(text.size(), sizeof(buffer) - 1);
			std::copy_n(text.data(), length, buffer);
			buffer[length] = '\0';
			ImGui::SetNextItemWidth(-1.0f);
			if (!ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer)))
				return false;
			text = buffer;
			return true;
		}
	}

	// The Tools card's state, shared with its background tasks (they hold the pointer, so it outlives the place).
	struct GUI_RedSquirrelTestsPlace::AnalysisUi
	{
		std::mutex mutex;
		bool lookStarted = false;   // the tools were asked for (once per session)
		bool looking = false;       // a lookup task is going
		bool toolsKnown = false;
		std::vector<ToolInfo> tools;
		ProcessEnvironment msvcEnvironment;
		std::vector<std::unique_ptr<AnalysisProvider>> providers;   // one per tool found, built once
		AnalysisChoices choices;
		bool choicesRead = false;
		CompileDb db;
		bool dbKnown = false;
		std::string dbRoot;         // the root the compile database was looked for
		std::string dbSource;       // "compile_commands.json" | "CMake File API" | "" (guessed)
		std::string dbFolder;       // shown, relative to the root when it is under it
		bool hasCMake = false;
		bool preparing = false;
		std::string prepareMessage;
		std::unique_ptr<AnalysisCache> cache;
		std::vector<TaskId> runTasks;           // analysis tasks of the run, waited for on the way out
		std::atomic<bool> cancelAnalysis{ false };
	};

	namespace
	{
		const char* const kAnalyserIds[] = { "msvc", "clang-tidy", "cppcheck" };

		std::string AnalyserName(const std::string& id)
		{
			return (id == "msvc" ? std::string("MSVC Code Analysis") : id);
		}

		std::string AnalyserShort(const std::string& id)
		{
			return (id == "msvc" ? std::string("MSVC") : id);
		}

		// "msvc:C6001" -> msvc; no colon: the built-in checks.
		std::string ToolOfCheck(const std::string& check)
		{
			const std::size_t colon = check.find(':');
			return (colon == std::string::npos ? std::string() : check.substr(0, colon));
		}

		std::string RuleOfCheck(const std::string& check)
		{
			const std::size_t colon = check.find(':');
			return (colon == std::string::npos ? check : check.substr(colon + 1));
		}

		// Where a rule is explained, when the tool's naming gives it away.
		std::string RuleHelpUrl(const std::string& tool, const std::string& rule)
		{
			if (tool == "msvc" && rule.size() > 1)
			{
				std::string lower = rule;
				std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				return ("https://learn.microsoft.com/cpp/code-quality/" + lower);
			}
			const std::size_t dash = rule.find('-');
			if (tool == "clang-tidy" && dash != std::string::npos)
				return ("https://clang.llvm.org/extra/clang-tidy/checks/" + rule.substr(0, dash) + "/" + rule.substr(dash + 1) + ".html");
			return {};
		}

		// An icon in a tone, then text that wraps inside the card.
		void IconWrapped(const RedSquirrelTheme& theme, const char* icon, Token tone, const std::string& text)
		{
			ImGui::TextColored(ToVec4(theme.Get(tone)), "%s", icon);
			ImGui::SameLine();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(text.c_str());
			ImGui::PopTextWrapPos();
		}

		std::filesystem::path AnalysisDataFolder()
		{
			RSCore& core = RSCore::Instance();
			return (core.IsRunning() ? core.Settings().storage.databaseFile.parent_path() : DefaultDataFolder());
		}

		bool TaskStillActive(TaskId id)
		{
			TaskInfo info;
			return (id != 0 && TaskHub::Instance().Find(id, info) && !IsFinished(info.state));
		}
	}

	GUI_RedSquirrelTestsPlace::~GUI_RedSquirrelTestsPlace()
	{
		cancel = true;
		Join();
	}

	namespace
	{
		// Whether a hub task is still queued or running. One cancelled while queued never runs its job, so the place
		// cannot wait for the job's last step to say it is over: it asks the hub.
		bool TaskActive(TaskId id)
		{
			TaskInfo info;
			return (id != 0 && TaskHub::Instance().Find(id, info) && !IsFinished(info.state));
		}
	}

	bool GUI_RedSquirrelTestsPlace::Running() const
	{
		if (!running.load())
			return false;
		if (TaskActive(task))
			return true;
		if (!analysisUi)
			return false;
		std::lock_guard<std::mutex> lock(analysisUi->mutex);
		return std::any_of(analysisUi->runTasks.begin(), analysisUi->runTasks.end(), [](TaskId id) { return TaskStillActive(id); });
	}

	// The run on show stops counting: a newer run, another repository or the place going away. Its callback sees the
	// generation moved on and leaves everything as it is.
	void GUI_RedSquirrelTestsPlace::DropRun()
	{
		generation->fetch_add(1);
		cancel = true;
		if (analysisUi)
			analysisUi->cancelAnalysis = true;
		if (task != 0)
			TaskHub::Instance().Cancel(task);
		running = false;
		std::lock_guard<std::mutex> lock(mutex);
		result.reset();
	}

	void GUI_RedSquirrelTestsPlace::Cancel()
	{
		cancel = true;
		if (analysisUi)
			analysisUi->cancelAnalysis = true;
		if (task != 0)
			TaskHub::Instance().Cancel(task);
	}

	void GUI_RedSquirrelTestsPlace::Join()
	{
		// Every run started here is a hub task that may still touch this object: stop them and wait (briefly) until the
		// hub says each is over, queued ones included.
		DropRun();
		DropPrCheck();
		for (int waited = 0; waited < 1000 && std::any_of(launched.begin(), launched.end(), [](TaskId id) { return TaskActive(id); }); ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		launched.clear();
		if (analysisUi)
		{
			const auto active = [this]
			{
				std::lock_guard<std::mutex> lock(analysisUi->mutex);
				return std::any_of(analysisUi->runTasks.begin(), analysisUi->runTasks.end(), [](TaskId id) { return TaskStillActive(id); });
			};
			for (int waited = 0; waited < 1000 && active(); ++waited)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	}

	void GUI_RedSquirrelTestsPlace::SetRepository(const std::string& name, const std::filesystem::path& folder)
	{
		if (folder == root)
			return;
		if (running.load())
			DropRun();   // the old repository's run is not shown or saved against this one
		repoName = name;
		root = folder;
		// PR & commit starts empty for the new repository; an answer for the old one is dropped.
		DropPrCheck();
		prShown.reset();
		prRange.clear();
		prNotice.clear();
		prRulesWatch.Reset();
		testEditor.SetRepository(folder);
		ReloadRulesNow();
		enabled.clear();   // the level's checks come from this repository's rules
		shown.reset();
		reportsReadAt = -100.0;
	}

	void GUI_RedSquirrelTestsPlace::SetBranch(const std::string& name, std::function<std::vector<std::string>()> files)
	{
		branch = name;
		changedFiles = files;
		testEditor.SetBranch(name, std::move(files));
		if (!root.empty() && !branch.empty())
			BranchScopeFiles(nullptr);   // starts the git read now, so the Static page knows its default scope when it opens
	}

	std::filesystem::path GUI_RedSquirrelTestsPlace::ReportsFolder() const
	{
		return ReportsFolderFor(DefaultDataFolder(), repoId, repoName);
	}

	void GUI_RedSquirrelTestsPlace::SetReportsRepository(const std::string& id, const std::string& name)
	{
		if (id == repoId && name == repoName)
			return;
		repoId = id;
		repoName = name;
		// What was listed belongs to the other repository; a list still being read for it is dropped when it lands.
		reportsListing.clear();
		reportIndex = nlohmann::json::array();
		importPath.clear();
		importOffered.clear();
		reportsReadAt = -100.0;
		if (id.empty() || name.empty())
			return;
		// The reports kept under the old name-keyed folder are copied once for the first repository of that name: off the UI thread.
		const std::filesystem::path data = DefaultDataFolder();
		UiBackground::Instance().Post([data, id, name]
		{
			AdoptNameKeyedReports(data, id, name);
		});
	}

	void GUI_RedSquirrelTestsPlace::ShowStatic(bool run)
	{
		tab = 0;
		focusNext = true;
		if (!run)
			return;
		if (Running())
		{
			notice = "The checks are running already; this run was not started again";   // said, not dropped
			return;
		}
		scope = 0;
		scopeTouched = true;
		showAllNext = true;
		ReadGroups();
		if (enabled.empty())
			ApplyGroups();
		Start();
	}

	// The old level scale on the groups: L0 and L1 the team's checks, L2 adds My style, L3 adds Other checks.
	void GUI_RedSquirrelTestsPlace::SetLevel(int index)
	{
		level = index;
		ReadGroups();
		groupOn[0] = true;
		groupOn[1] = index >= 2;
		groupOn[2] = true;         // risky constructs, concurrency, test design: always part of a run
		groupOn[3] = index >= 3;   // size and complexity, hygiene: opt-in, so only "Everything" has them
		groupOn[4] = index >= 3;
		ApplyGroups();
	}

	void GUI_RedSquirrelTestsPlace::ReadGroups()
	{
		if (groupsRead)
			return;
		groupsRead = true;
		std::ifstream in(UserDataFolder() / "static-groups.json");
		if (!in)
			return;
		const Json document = Json::parse(in, nullptr, false);
		if (!document.is_object())
			return;
		static const char* const keys[] = { "team", "myStyle", "more", "size", "hygiene" };
		for (int index = 0; index < kRuleGroupCount; ++index)
			if (document.contains(keys[index]) && document[keys[index]].is_boolean())
				groupOn[index] = document[keys[index]].get<bool>();
	}

	void GUI_RedSquirrelTestsPlace::SaveGroups() const
	{
		const std::string text = Json{ { "team", groupOn[0] }, { "myStyle", groupOn[1] }, { "more", groupOn[2] }, { "size", groupOn[3] }, { "hygiene", groupOn[4] } }.dump(2);
		const std::filesystem::path file = UserDataFolder() / "static-groups.json";
		UiBackground::Instance().Post([file, text]   // written off the UI thread, in order
		{
			std::string problem;
			WriteFileAtomic(file, text, problem, false);
		});
	}

	void GUI_RedSquirrelTestsPlace::ApplyGroups()
	{
		enabled.clear();
		for (const std::string& id : rules.ChecksUpTo(3))
		{
			const Rule* rule = rules.Find(id);
			if (rule != nullptr && groupOn[static_cast<int>(RuleGroupOf(*rule))])
				enabled.insert(id);
		}
	}

	std::string GUI_RedSquirrelTestsPlace::RunStatic(int scopeIndex, int levelIndex)
	{
		if (Running())
			return "The checks are running already";
		if (root.empty())
			return "No repository is open";
		scope = scopeIndex;
		scopeTouched = true;
		showAllNext = true;   // a script or the command asked for this scope: it opens on All, as before
		if (scope == 2 && scopePath.empty())
			return "The Path scope needs a folder or file in the app first";
		tab = 0;
		focusNext = true;
		SetLevel(levelIndex);
		Start();
		return {};
	}

	std::string GUI_RedSquirrelTestsPlace::ExportShown(const std::string& format)
	{
		if (!shown)
			return "Run the static checks first: there is nothing to export";
		Export(shown, format);
		return notice;
	}

	// Names and sizes of the files in the reports folder, the key the list is read again by.
	std::string GUI_RedSquirrelTestsPlace::ReportsFolderListing(const std::filesystem::path& folder)
	{
		std::string listing;
		std::error_code error;
		for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
			if (it->is_regular_file(error) && it->path().filename() != "index.json")
				listing += ToUtf8(it->path().filename()) + ":" + std::to_string(it->file_size(error)) + ";";
		return listing;
	}

	std::string GUI_RedSquirrelTestsPlace::CleanImportPath() const
	{
		std::string path = importPath;
		if (path.size() > 1 && path.front() == '"' && path.back() == '"')
			path = path.substr(1, path.size() - 2);   // pasted from Explorer's Copy as path
		return path;
	}

	std::string GUI_RedSquirrelTestsPlace::ImportReport(const std::string& path)
	{
		importPath = path;
		importOffered.clear();   // the field now holds a chosen path: no offer replaces it
		reportsNotice.clear();
		const std::filesystem::path source = FromUtf8(path);
		std::error_code fileError;
		if (source.empty() || !std::filesystem::is_regular_file(source, fileError))
		{
			reportsNotice = "No file at " + path + ". Check the path and try again.";
			reportsNoticeWarns = true;
			return reportsNotice;
		}
		// Reading, checking and copying a big report, then listing the folder again, happen on a task; the page says so meanwhile.
		const std::filesystem::path folder = ReportsFolder();
		const std::string repository = repoName;
		const std::string stamp = Stamp();
		reportsNotice = "Importing " + ToUtf8(source.filename()) + " ...";
		reportsNoticeWarns = false;
		SubmitReportJob("Import report " + ToUtf8(source.filename()), [source, folder, repository, stamp](TaskContext& context) -> ReportDone
			{
				context.Progress(0, 2, "Reading and copying the report");
				std::error_code ignored;
				std::filesystem::create_directories(folder, ignored);
				std::string error;
				const std::filesystem::path imported = ImportReportFile(source, folder, repository, stamp, error);
				// The new list is read here too, so the notice and the "Open imported ..." button appear in the same frame.
				std::string listing;
				Json index = Json::array();
				if (!imported.empty())
				{
					listing = ReportsFolderListing(folder);
					index = ReportIndexDocument(folder, repository).value("reports", Json::array());
					WriteReportIndex(folder, repository);
				}
				context.Progress(2, 2);
				return [imported, source, error, listing, index = std::move(index)](GUI_RedSquirrelTestsPlace& place)
				{
					place.reportsNotice = imported.empty() ? error : "Imported " + ToUtf8(imported.filename()) + " from " + ToUtf8(source.filename()) + ": newest below.";
					place.reportsNoticeWarns = imported.empty();
					if (imported.empty())
						return;
					place.importOffered = place.importPath;   // the field stays as it was; a later offer may replace it again
					place.reportsListing = listing;
					place.reportsListingAsked = listing;
					place.reportIndex = index;
					place.reportsReadAt = -100.0;
				};
			});
		return "Importing " + ToUtf8(source.filename()) + " in the background";
	}

	std::uint64_t GUI_RedSquirrelTestsPlace::SubmitReportJob(const std::string& title, std::function<ReportDone(TaskContext&)> work, TaskLane lane)
	{
		const std::shared_ptr<ReportJobs> jobs = reportJobs;
		const TaskId id = TaskHub::Instance().Submit(title, TaskKind::Export,
			[jobs, work = std::move(work)](TaskContext& context)
			{
				if (context.Cancelled())
					return;
				ReportDone finish = work(context);
				if (finish)
				{
					std::lock_guard<std::mutex> lock(jobs->mutex);
					jobs->done.push_back(std::move(finish));
				}
			},
			SubmitOptions{ lane, std::string(), 0.0 });
		reportTasks.erase(std::remove_if(reportTasks.begin(), reportTasks.end(), [](TaskId old) { return !TaskStillActive(old); }), reportTasks.end());
		reportTasks.push_back(id);
		return id;
	}

	// UI thread, start of a frame: what finished tasks left to do.
	void GUI_RedSquirrelTestsPlace::DrainReportJobs()
	{
		std::vector<ReportDone> finished;
		{
			std::lock_guard<std::mutex> lock(reportJobs->mutex);
			finished.swap(reportJobs->done);
		}
		for (ReportDone& finish : finished)
			finish(*this);
	}

	bool GUI_RedSquirrelTestsPlace::ReportJobsBusy()
	{
		return std::any_of(reportTasks.begin(), reportTasks.end(), [](TaskId id) { return TaskStillActive(id); });
	}

	// Reports › Open: the file is read and parsed (50k findings take seconds) on a task, then shown.
	void GUI_RedSquirrelTestsPlace::OpenReport(const std::string& name, const std::string& kind)
	{
		const std::filesystem::path file = ReportsFolder() / FromUtf8(name);
		reportsNotice = "Opening " + name + " ...";
		reportsNoticeWarns = false;
		SubmitReportJob("Open report " + name, [file, name, kind](TaskContext& context) -> ReportDone
			{
				context.Progress(0, 2, "Reading " + name);
				std::ifstream stream(file, std::ios::binary);
				std::ostringstream text;
				text << stream.rdbuf();
				context.Progress(1, 2, "Parsing " + name);
				auto loaded = std::make_shared<StaticRun>();
				auto packet = std::make_shared<Json>();
				const bool isRun = kind == "static" && StaticRunFromJson(text.str(), *loaded);
				const bool isPacket = !isRun && kind == "packet" && PacketFromJson(text.str(), *packet);
				context.Progress(2, 2);
				return [loaded, packet, isRun, isPacket, name](GUI_RedSquirrelTestsPlace& place)
				{
					if (isRun)
					{
						place.shown = loaded;
						place.shownFiles = nullptr;
						place.compared = nullptr;
						place.filter.clear();
						place.notice = "Opened " + name;
						place.tab = 0;
					}
					else if (isPacket)
					{
						place.shownPacket = packet;
						place.shownPacketFile = name;
					}
					else
					{
						place.reportsNotice = "Could not open " + name + ". Check that the file still exists.";
						place.reportsNoticeWarns = true;
						return;
					}
					place.reportsNotice.clear();
				};
			});
	}

	std::string GUI_RedSquirrelTestsPlace::Progress() const
	{
		return "Static checks · " + std::to_string(done.load()) + " of " + std::to_string(total.load()) + " files";
	}

	void GUI_RedSquirrelTestsPlace::EnsureAnalysisUi()
	{
		if (!analysisUi)
			analysisUi = std::make_shared<AnalysisUi>();
		std::lock_guard<std::mutex> lock(analysisUi->mutex);
		if (!analysisUi->choicesRead)
		{
			analysisUi->choicesRead = true;
			if (RSCore::Instance().IsRunning())
				analysisUi->choices = ReadAnalysisChoices(RSCore::Instance().AppConfig());
		}
	}

	// Finds the tools (once per session) and the compile database of the repository, off the UI thread.
	void GUI_RedSquirrelTestsPlace::StartLookup(bool findTools)
	{
		EnsureAnalysisUi();
		if (root.empty())
			return;
		const std::shared_ptr<AnalysisUi> ui = analysisUi;
		std::map<std::string, std::string> overrides;
		{
			std::lock_guard<std::mutex> lock(ui->mutex);
			if (ui->looking)
				return;
			ui->looking = true;
			if (findTools)
				ui->lookStarted = true;
			overrides = ui->choices.overrides;
		}
		const std::string base = ToUtf8(root);
		const std::string localFolder = LocalCompileDbFolder(ToUtf8(AnalysisDataFolder()), repoName);
		TaskHub::Instance().Submit("Looking for analysis tools", TaskKind::Checks, [ui, findTools, overrides, base, localFolder](TaskContext& context)
		{
			std::vector<ToolInfo> tools;
			ProcessEnvironment environment;
			std::vector<std::unique_ptr<AnalysisProvider>> providers;
			if (findTools)
			{
				tools = FindAnalysisTools(overrides, context.CancelFlag());
				for (const ToolInfo& tool : tools)
					if (tool.id == "msvc" && tool.found && !context.Cancelled())
						environment = CaptureVcvarsEnvironment(tool, context.CancelFlag());
				providers = MakeAnalysisProviders(tools, environment);
			}
			if (context.Cancelled())
			{
				// Nothing half-found is kept; the next visit starts the lookup again.
				std::lock_guard<std::mutex> lock(ui->mutex);
				ui->looking = false;
				if (findTools)
					ui->lookStarted = false;
				return;
			}
			CompileDb db = FindCompileDb(base, { localFolder });
			std::string folder = db.location;
			std::replace(folder.begin(), folder.end(), '\\', '/');
			const std::string tail = "/compile_commands.json";
			if (folder.size() > tail.size() && folder.compare(folder.size() - tail.size(), tail.size(), tail) == 0)
				folder.resize(folder.size() - tail.size());
			std::string prefix = base;
			std::replace(prefix.begin(), prefix.end(), '\\', '/');
			if (!prefix.empty() && folder.size() > prefix.size() && folder.compare(0, prefix.size(), prefix) == 0)
				folder = folder.substr(prefix.size() + (folder[prefix.size()] == '/' ? 1 : 0));
			std::error_code error;
			const bool hasCMake = std::filesystem::exists(FromUtf8(base) / "CMakeLists.txt", error);
			std::lock_guard<std::mutex> lock(ui->mutex);
			if (findTools)
			{
				ui->tools = std::move(tools);
				ui->msvcEnvironment = std::move(environment);
				ui->providers = std::move(providers);
				ui->toolsKnown = true;
			}
			ui->dbSource = db.commands.empty() ? std::string() : db.source;
			ui->dbFolder = folder;
			ui->db = std::move(db);
			ui->dbRoot = base;
			ui->dbKnown = true;
			ui->hasCMake = hasCMake;
			ui->looking = false;
		},
		SubmitOptions{ TaskLane::Background, std::string(), 0.0 });
	}

	std::string GUI_RedSquirrelTestsPlace::SetTool(const std::string& id, bool on, const std::string& levelName)
	{
		if (std::find(std::begin(kAnalyserIds), std::end(kAnalyserIds), id) == std::end(kAnalyserIds))
			return "Unknown tool " + id + " (msvc, clang-tidy or cppcheck)";
		if (!levelName.empty() && levelName != "bugs" && levelName != "recommended" && levelName != "full")
			return "Unknown level " + levelName + " (bugs, recommended or full)";
		EnsureAnalysisUi();
		AnalysisChoices copy;
		{
			std::lock_guard<std::mutex> lock(analysisUi->mutex);
			if (on)
				for (const ToolInfo& tool : analysisUi->tools)
					if (tool.id == id && !tool.found)
						return (AnalyserName(id) + " is not installed");
			analysisUi->choices.enabled[id] = on;
			if (!levelName.empty())
				analysisUi->choices.levels[id] = AnalysisLevelFrom(levelName);
			copy = analysisUi->choices;
		}
		if (RSCore::Instance().IsRunning())
			WriteAnalysisChoices(RSCore::Instance().AppConfig(), copy);
		return {};
	}

	std::string GUI_RedSquirrelTestsPlace::PrepareCompileDbNow()
	{
		if (root.empty())
			return "No repository is open";
		EnsureAnalysisUi();
		const std::shared_ptr<AnalysisUi> ui = analysisUi;
		ToolInfo cmake, ninja, msvc;
		ProcessEnvironment environment;
		{
			std::lock_guard<std::mutex> lock(ui->mutex);
			if (ui->preparing)
				return "The compile database is being prepared already";
			for (const ToolInfo& tool : ui->tools)
			{
				if (tool.id == "cmake")
					cmake = tool;
				else if (tool.id == "ninja")
					ninja = tool;
				else if (tool.id == "msvc")
					msvc = tool;
			}
			if (!ui->hasCMake)
				return "The repository has no CMakeLists.txt at its root";
			if (!cmake.found || !ninja.found)
				return "CMake and Ninja are needed (they come with Visual Studio's C++ CMake tools)";
			environment = ui->msvcEnvironment;
			ui->preparing = true;
			ui->prepareMessage.clear();
		}
		const std::string base = ToUtf8(root);
		const std::string outFolder = LocalCompileDbFolder(ToUtf8(AnalysisDataFolder()), repoName);
		TaskHub::Instance().Submit("Prepare compile database", TaskKind::Checks, [ui, cmake, ninja, msvc, environment, base, outFolder](TaskContext& task)
		{
			const PrepareResult prepared = PrepareCompileDb(base, outFolder, cmake, ninja, msvc.found ? &msvc : nullptr, environment);
			if (!prepared.ok)
				task.Fail(prepared.message);
			std::lock_guard<std::mutex> lock(ui->mutex);
			ui->prepareMessage = prepared.message;
			ui->preparing = false;
			ui->dbRoot.clear();   // the card reads the compile database again
		},
		SubmitOptions{ TaskLane::Interactive, std::string(), 0.0 });
		return {};
	}

	std::string GUI_RedSquirrelTestsPlace::ToolsFound() const
	{
		std::string ids;
		if (!analysisUi)
			return ids;
		std::lock_guard<std::mutex> lock(analysisUi->mutex);
		for (const ToolInfo& tool : analysisUi->tools)
			if (tool.found && std::find(std::begin(kAnalyserIds), std::end(kAnalyserIds), tool.id) != std::end(kAnalyserIds))
				ids += (ids.empty() ? "" : ",") + tool.id;
		return ids;
	}

	std::string GUI_RedSquirrelTestsPlace::AnalysisState() const
	{
		const int phase = runPhase.load();
		return (phase == 1 ? "running" : phase == 2 ? "done" : "idle");
	}

	// Tools card: the analysers next to RedSquirrel's own checks, each with a switch and a level, and the compile database.
	void GUI_RedSquirrelTestsPlace::DrawTools(const RedSquirrelTheme& theme)
	{
		EnsureAnalysisUi();
		const std::string base = ToUtf8(root);
		bool lookTools = false;
		bool lookDb = false;
		{
			std::lock_guard<std::mutex> lock(analysisUi->mutex);
			lookTools = !analysisUi->lookStarted;
			lookDb = analysisUi->lookStarted && !analysisUi->looking && !analysisUi->preparing && (!analysisUi->dbKnown || analysisUi->dbRoot != base);
		}
		if (!root.empty() && (lookTools || lookDb))
			StartLookup(lookTools);
		std::vector<ToolInfo> tools;
		AnalysisChoices choices;
		bool looking = false, preparing = false, dbKnown = false, hasCMake = false;
		std::string dbSource, dbFolder, prepareMessage;
		{
			std::lock_guard<std::mutex> lock(analysisUi->mutex);
			tools = analysisUi->tools;
			choices = analysisUi->choices;
			looking = analysisUi->looking || !analysisUi->toolsKnown;
			preparing = analysisUi->preparing;
			dbKnown = analysisUi->dbKnown;
			hasCMake = analysisUi->hasCMake;
			dbSource = analysisUi->dbSource;
			dbFolder = analysisUi->dbFolder;
			prepareMessage = analysisUi->prepareMessage;
		}
		const bool busy = Running();
		if (BeginSectionCard(theme, "##staticTools", "Tools", {}, icons::Tool))
		{
			if (looking)
				IconLabel(theme, icons::Running, Token::TextMuted, "Looking for tools\xE2\x80\xA6");
			static const char* const levelLabels[] = { "Bugs", "Recommended", "Full" };
			bool cmakeFound = false, ninjaFound = false;
			for (const ToolInfo& tool : tools)
			{
				cmakeFound = cmakeFound || (tool.id == "cmake" && tool.found);
				ninjaFound = ninjaFound || (tool.id == "ninja" && tool.found);
			}
			for (const char* id : kAnalyserIds)
			{
				if (looking)
					break;
				const ToolInfo* info = nullptr;
				for (const ToolInfo& tool : tools)
					if (tool.id == id)
						info = &tool;
				const bool found = (info != nullptr && info->found);
				ImGui::PushID(id);
				IconLabel(theme, std::string(id) == "msvc" ? icons::Compiler : icons::Tool, Token::TextSecondary, AnalyserName(id).c_str());
				ImGui::SameLine();
				StateChip(theme, found ? ("found " + info->version).c_str() : "not installed", found ? ChipState::Ok : ChipState::Neutral);
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				{
					if (found)
						ImGui::SetTooltip("%s", info->path.c_str());
					else
						ImGui::SetTooltip("%s", info != nullptr && !info->why.empty() ? info->why.c_str() : "Not found on this PC.");
				}
				bool on = AnalyserOn(choices, id, found);
				int levelIndex = static_cast<int>(AnalyserLevel(choices, id));
				ImGui::BeginDisabled(busy);
				if (Switch(theme, "##toolOn", &on, found && !busy))
					ChooseVia(uiCall, "tests.tools.set", Json{ { "tool", id }, { "on", on ? "true" : "false" } }, [this, id = std::string(id), on] { SetTool(id, on, std::string()); });
				ImGui::SameLine();
				ImGui::BeginDisabled(!found || !on);
				if (SegmentedControl(theme, "##toolLevel", levelLabels, 3, &levelIndex, ImGui::GetContentRegionAvail().x))
				{
					const std::string name = AnalysisLevelName(static_cast<AnalysisLevel>(levelIndex));
					ChooseVia(uiCall, "tests.tools.set", Json{ { "tool", id }, { "on", on ? "true" : "false" }, { "level", name } },
						[this, id = std::string(id), on, name] { SetTool(id, on, name); });
				}
				ImGui::EndDisabled();
				ImGui::EndDisabled();
				ImGui::PopID();
				ImGui::Spacing();
			}
			if (!looking && dbKnown)
			{
				GroupSeparator(theme);
				if (!dbSource.empty())
					IconWrapped(theme, icons::Ok, Token::Success, "Compile database: " + (dbSource == "CMake File API" ? dbSource : std::string("compile_commands.json")) + " in " + dbFolder);
				else
				{
					IconWrapped(theme, icons::Warning, Token::Warning, "Compile database: guessed flags (less exact)");
					if (preparing)
						IconLabel(theme, icons::Running, Token::TextMuted, "Preparing the compile database\xE2\x80\xA6");
					else if (hasCMake && cmakeFound && ninjaFound && SecondaryButton(theme, "Prepare compile database"))
						ChooseVia(uiCall, "tests.compiledb.prepare", Json::object(), [this] { PrepareCompileDbNow(); });
				}
				if (!prepareMessage.empty() && !preparing)
					TextDisabledWrapped("%s", prepareMessage.c_str());
			}
		}
		EndSectionCard();
	}

	// `git diff --unified=0 <base>...HEAD` per changed file, as line ranges on the new side. Blocks on git: call off the UI thread.
	// Empty when the base or the diff cannot be read, so the analysers then keep every line.
	static std::map<std::string, std::vector<std::pair<int, int>>> BranchChangedLines(const std::string& base, const std::vector<std::string>& files)
	{
		std::map<std::string, std::vector<std::pair<int, int>>> changed;
		const GitSnapshot snapshot = GitStatus(base).Read();
		if (!snapshot.repository || snapshot.base.empty())
			return changed;
		const std::string baseRef = PreferRemoteBranch(base, snapshot.base);
		const ProcessResult diff = RunProcess("git", { "diff", "--unified=0", baseRef + "...HEAD" }, base, {}, std::chrono::seconds(60));
		if (!diff.Succeeded())
			return changed;
		for (const std::string& file : files)
		{
			std::vector<std::pair<int, int>> ranges = ChangedLines(diff.output, file);
			if (!ranges.empty())
				changed[file] = std::move(ranges);
		}
		return changed;
	}

	// The base the branch is compared with (origin/master, ...); empty when it cannot be read. Blocks on git.
	static std::string BranchBaseRef(const std::string& base)
	{
		const GitSnapshot snapshot = GitStatus(base).Read();
		if (!snapshot.repository || snapshot.base.empty())
			return {};
		return PreferRemoteBranch(base, snapshot.base);
	}

	// `git diff --name-only --diff-filter=ACMR <base>...HEAD`, C/C++ files only. Blocks on git: call off the UI thread.
	// baseRef gets the base compared with; the list is empty when the base or the diff cannot be read.
	static std::vector<std::string> BranchGitFiles(const std::string& base, std::string& baseRef)
	{
		std::vector<std::string> files;
		const GitSnapshot snapshot = GitStatus(base).Read();
		if (!snapshot.repository || snapshot.base.empty())
			return files;
		baseRef = PreferRemoteBranch(base, snapshot.base);
		const ProcessResult diff = RunProcess("git", { "diff", "--name-only", "--diff-filter=ACMR", baseRef + "...HEAD" }, base, {}, std::chrono::seconds(60));
		if (!diff.Succeeded())
			return files;
		static const std::set<std::string> extensions = { ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ixx" };
		std::istringstream lines(diff.output);
		std::string line;
		while (std::getline(lines, line))
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const std::size_t dot = line.find_last_of('.');
			if (dot == std::string::npos)
				continue;
			std::string extension = line.substr(dot);
			std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			if (extensions.count(extension) > 0)
				files.push_back(line);
		}
		return files;
	}

	// The PR review's changed files when there are any, else the git list (read once per branch, again after 20 s).
	std::vector<std::string> GUI_RedSquirrelTestsPlace::BranchScopeFiles(std::string* baseRef)
	{
		std::vector<std::string> reviewed = changedFiles ? changedFiles() : std::vector<std::string>();
		if (!reviewed.empty() || root.empty() || branch.empty())
			return reviewed;
		const std::string key = ToUtf8(root) + "|" + branch;
		const double now = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
		if (key != branchFilesKey || now - branchFilesAt > 20.0)
		{
			const bool changedKey = key != branchFilesKey;
			branchFilesKey = key;
			branchFilesAt = now;
			if (changedKey)
				branchFiles = std::make_shared<BranchFiles>();   // an older read lands in the old state and is ignored
			const std::shared_ptr<BranchFiles> state = branchFiles;
			const std::string folder = ToUtf8(root);
			SubmitOptions options;
			options.key = "tests.branchfiles:" + key;
			TaskHub::Instance().Submit("Branch files for tests", TaskKind::Git, [state, key, folder](TaskContext&)
			{
				std::string ref;
				std::vector<std::string> files = BranchGitFiles(folder, ref);
				std::lock_guard<std::mutex> lock(state->mutex);
				state->key = key;
				state->files = std::move(files);
				state->base = std::move(ref);
				state->done = true;
			}, options);
		}
		std::lock_guard<std::mutex> lock(branchFiles->mutex);
		if (baseRef != nullptr)
			*baseRef = branchFiles->base;
		return (branchFiles->done ? branchFiles->files : std::vector<std::string>());
	}

	bool GUI_RedSquirrelTestsPlace::BranchFilesRead()
	{
		if (changedFiles && !changedFiles().empty())
			return true;
		if (root.empty() || branch.empty())
			return false;
		std::lock_guard<std::mutex> lock(branchFiles->mutex);
		return (branchFiles->done && branchFiles->key == ToUtf8(root) + "|" + branch);
	}

	// Hides the analyser findings (check ids with a ':') the repository's suppressions match; read again for each new run or after a save.
	void GUI_RedSquirrelTestsPlace::ApplySuppressions(const StaticRun& run)
	{
		if (suppressionsFor == &run)
			return;
		suppressionsFor = &run;
		suppressedRows.clear();
		suppressedList.clear();
		suppressions = ReadAnalysisSuppressions(run.root.empty() ? ToUtf8(root) : run.root);
		for (const StaticFinding& finding : run.findings)
		{
			if (finding.check.find(':') == std::string::npos)
				continue;
			for (const AnalysisSuppression& entry : suppressions.entries)
				if (SuppressionMatches(entry, finding))
				{
					suppressedRows.insert(&finding);
					suppressedList.push_back({ &finding, entry.reason });
					break;
				}
		}
	}

	std::string GUI_RedSquirrelTestsPlace::SuppressFinding(int row, const std::string& reason, const std::string& scopeName)
	{
		if (row < 0 || static_cast<std::size_t>(row) >= shownRows.size() || shown == nullptr)
			return "No finding at that index.";
		const StaticFinding& finding = *shownRows[static_cast<std::size_t>(row)];
		if (finding.check.find(':') == std::string::npos)
			return "Only analyser findings can be suppressed.";
		if (reason.find_first_not_of(" \t") == std::string::npos)
			return "A reason is required.";
		AnalysisSuppression entry;
		entry.check = finding.check;
		entry.reason = reason;
		entry.by = gitUserName;
		const std::time_t nowTime = std::time(nullptr);
		char today[16] = {};
		std::tm local{};
#ifdef _WIN32
		localtime_s(&local, &nowTime);
#else
		localtime_r(&nowTime, &local);
#endif
		std::strftime(today, sizeof(today), "%Y-%m-%d", &local);
		entry.added = today;
		if (scopeName == "line")
		{
			entry.path = finding.path;
			entry.line = finding.line;
		}
		else if (scopeName == "file")
			entry.path = finding.path;
		else if (scopeName != "all")
			return "Scope is line, file or all.";
		std::string error;
		if (!AddAnalysisSuppression(shown->root.empty() ? ToUtf8(root) : shown->root, entry, error))
			return (error.empty() ? std::string("The suppressions file could not be written.") : error);
		suppressionsFor = nullptr;   // read again with the new entry
		suppressRow = -1;
		suppressReason.clear();
		return std::string();
	}

	void GUI_RedSquirrelTestsPlace::Start()
	{
		if (Running() || root.empty())
			return;
		// Git has not said yet which lines the branch changed: a run now would walk the whole repository. The button waits too.
		if (StaticStartMustWait(scope, scopeTouched, !branch.empty(), BranchFilesRead()))
			return;
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId id) { return !TaskActive(id); }), launched.end());
		cancel = false;
		done = 0;
		total = 0;
		running = true;
		std::vector<std::string> picked;
		std::string label;
		if (scope == 1)
		{
			picked = BranchScopeFiles(nullptr);
			label = "Branch " + branch + " · changed lines";
		}
		else if (scope == 2)
		{
			picked = { scopePath };
			label = "Path " + scopePath;
		}
		else
			label = "Repository " + repoName;
		const std::vector<std::string> checks(enabled.begin(), enabled.end());
		const std::string base = ToUtf8(root);
		const std::filesystem::path folder = ReportsFolder();
		const bool whole = scope == 0;
		// On the task hub's pool (its threads and priority come from Settings › Performance): the Activity drawer lists the
		// run with its progress, Stop and Pause. The files are listed in the task too: a whole-repository walk takes a while.
		auto listed = std::make_shared<std::vector<std::string>>();
		// The Branch scope: the lines the branch changed against its base (path -> ranges), read in the same task as the file list.
		auto changed = std::make_shared<std::map<std::string, std::vector<std::pair<int, int>>>>();
		const bool branchScope = scope == 1;
		const std::uint64_t mine = generation->fetch_add(1) + 1;
		std::shared_ptr<std::atomic<std::uint64_t>> current = generation;
		StaticOptions options;
		options.checks = checks;
		options.rules = &rules;   // copied into the task
		options.cancelled = [this] { return cancel.load(); };
		options.progress = [this](int count, int all) { done = count; total = all; };
		options.testChecksOnTestFiles = true;   // test design looks at test files only
		if (branchScope)
			options.changedLines = changed;     // filled by the listing step of the task, before the first file
		const bool openOnAll = showAllNext;
		showAllNext = false;
		// The checks again on the changed files as the base had them, to tell old findings from new ones (a saved baseline wins).
		const auto rulesCopy = std::make_shared<RuleSet>(rules);
		StaticOptions impliedOptions = options;
		impliedOptions.rules = rulesCopy.get();
		impliedOptions.changedLines.reset();
		const std::string branchName = branch;
		const std::string repositoryName = repoName;
		// The analysers that are on, with the compile database they will use (a copy: the task owns it).
		struct RunJoin
		{
			std::mutex mutex;
			std::shared_ptr<StaticRun> run;
			std::vector<const AnalysisProvider*> providers;
			std::vector<AnalysisLevel> levels;
			std::vector<AnalysisOutcome> outcomes;
			std::shared_ptr<Baseline> implied;
			bool impliedTried = false;
			CompileDb db;
			int pending = 0;
			bool guessed = false;
		};
		auto join = std::make_shared<RunJoin>();
		EnsureAnalysisUi();
		const std::shared_ptr<AnalysisUi> ui = analysisUi;
		std::string guessCompiler = "c++";
		bool guessMsvc = false;
		const std::filesystem::path dataFolder = AnalysisDataFolder();
		{
			std::lock_guard<std::mutex> lock(ui->mutex);
			for (const auto& provider : ui->providers)
				if (AnalyserOn(ui->choices, provider->Id(), true))
				{
					join->providers.push_back(provider.get());
					join->levels.push_back(AnalyserLevel(ui->choices, provider->Id()));
					if (provider->Id() == "msvc")
					{
						guessMsvc = true;
						guessCompiler = provider->Tool().path;
					}
				}
			if (!join->providers.empty())
				join->db = ui->db;
			ui->runTasks.clear();
			ui->cancelAnalysis = false;
			if (ui->cache == nullptr && RSCore::Instance().IsRunning())
				ui->cache = std::make_unique<AnalysisCache>(RSCore::Instance().GetDatabase());
		}
		runPhase = 1;
		const std::filesystem::path scratchBase = dataFolder / "Analysis" / ("run-" + Stamp());

		// Both parts done: merge the analysers' findings into the run, keep it, hand it to the page.
		const auto publish = [this, join, base, folder, listed, whole, mine, current, openOnAll](bool guessed)
		{
			if (current->load() != mine)
				return;   // dropped: a newer run or another repository
			auto run = join->run;
			std::vector<AnalysisToolSummary> tools;
			if (!join->outcomes.empty())
			{
				const bool keyed = run->findingKeys.size() == run->findings.size();
				for (const AnalysisOutcome& outcome : join->outcomes)
				{
					MergeAnalysisIntoRun(*run, outcome, join->providers);
					tools.insert(tools.end(), outcome.tools.begin(), outcome.tools.end());
				}
				if (keyed)
					run->findingKeys = FindingKeys(base, run->findings);   // so the baseline still compares
			}
			std::error_code error;
			std::filesystem::create_directories(folder, error);
			std::string problem;
			WriteFileAtomic(folder / ("static-" + Stamp() + ".json"), StaticReportJson(*run), problem, false);
			{
				std::lock_guard<std::mutex> lock(mutex);
				result = run;
				resultTools = std::move(tools);
				resultGuessed = guessed;
				resultImplied = join->implied;
				resultImpliedTried = join->impliedTried;
				resultShowAll = openOnAll;
				resultFiles = whole ? nullptr : std::shared_ptr<const std::vector<std::string>>(listed);   // what a partial run read, for the baseline
			}
			runPhase = 2;
			running = false;
			GuideEventBus::Instance().Emit("tests.static.ran", { { "findings", std::to_string(run->findings.size()) } });   // Guide me ticks its step
		};

		task = StartStaticChecksTask(TaskHub::Instance(), "Static checks · " + label, base,
			[base, picked, whole, listed, changed, branchScope]
			{
				*listed = whole || !picked.empty() ? StaticFilesUnder(base, picked) : std::vector<std::string>();
				if (branchScope && !picked.empty())
					*changed = BranchChangedLines(base, picked);
				return *listed;
			},
			std::move(options),
			[this, label, base, listed, changed, mine, current, join, ui, publish, scratchBase, guessMsvc, guessCompiler, branchScope, impliedOptions, rulesCopy, branchName, repositoryName](StaticRun finished)
			{
				if (current->load() != mine)
					return;   // dropped: a newer run or another repository
				join->run = std::make_shared<StaticRun>(std::move(finished));
				join->run->root = base;
				join->run->scope = label;
				if (branchScope && !join->run->cancelled && !listed->empty())
				{
					join->impliedTried = true;
					StaticOptions atBase = impliedOptions;
					atBase.checks = join->run->checks;
					if (auto made = BaselineFromRef(base, BranchBaseRef(base), *listed, atBase, std::filesystem::path(scratchBase.string() + "-base"), repositoryName, branchName))
						join->implied = std::make_shared<Baseline>(std::move(*made));
				}
				if (join->providers.empty() || join->run->cancelled || listed->empty())
				{
					publish(false);
					return;
				}
				// A repository without a compile database gets one guessed from the tree.
				if (join->db.commands.empty())
				{
					join->db = GuessCompileDb(base, *listed, guessMsvc, guessCompiler);
					join->guessed = true;
				}
				// One analysis task per level in use (the request carries one level); they run side by side.
				std::vector<AnalysisLevel> levelsUsed;
				for (AnalysisLevel wanted : join->levels)
					if (std::find(levelsUsed.begin(), levelsUsed.end(), wanted) == levelsUsed.end())
						levelsUsed.push_back(wanted);
				join->pending = static_cast<int>(levelsUsed.size());
				for (AnalysisLevel wanted : levelsUsed)
				{
					std::vector<const AnalysisProvider*> group;
					for (std::size_t index = 0; index < join->providers.size(); ++index)
						if (join->levels[index] == wanted)
							group.push_back(join->providers[index]);
					AnalysisRequest request;
					request.root = base;
					request.files = *listed;
					request.changedLines = *changed;   // empty (all lines) outside the Branch scope
					request.level = wanted;
					request.db = &join->db;
					request.scratchFolder = ToUtf8(scratchBase / AnalysisLevelName(wanted));
					request.cancelled = [ui] { return ui->cancelAnalysis.load(); };
					AnalysisCache* cache = nullptr;
					{
						std::lock_guard<std::mutex> lock(ui->mutex);
						cache = ui->cache.get();
					}
					std::lock_guard<std::mutex> lock(ui->mutex);   // the ids are kept before a quick task can report
					const TaskId started = StartAnalysisTask(TaskHub::Instance(), "Analysers · " + label, std::move(request), std::move(group), cache,
						[join, publish](AnalysisOutcome outcome)
						{
							bool last = false;
							{
								std::lock_guard<std::mutex> inner(join->mutex);
								join->outcomes.push_back(std::move(outcome));
								last = (--join->pending == 0);
							}
							if (last)
								publish(join->guessed);
						});
					ui->runTasks.push_back(started);
				}
			});
		launched.push_back(task);
	}

	void GUI_RedSquirrelTestsPlace::Export(std::shared_ptr<const StaticRun> run, const std::string& format)
	{
		const std::string extension = format == "junit" ? "xml" : format == "sarif" ? "sarif" : format;
		const std::filesystem::path file = ReportsFolder() / ("static-" + Stamp() + "." + extension);
		notice = "Saving " + ToUtf8(file.filename()) + " ...";
		// Serialising a run of tens of thousands of findings and writing it take seconds: a task, with the result on the page when done.
		SubmitReportJob("Save report " + ToUtf8(file.filename()), [run = std::move(run), format, file](TaskContext& context) -> ReportDone
			{
				context.Progress(0, 2, "Building " + ToUtf8(file.filename()));
				const std::string text = format == "html" ? StaticReportHtml(*run) : format == "md" ? StaticReportMarkdown(*run) : format == "sarif" ? StaticReportSarif(*run)
					: format == "junit" ? StaticReportJUnit(*run) : format == "json" ? StaticReportJson(*run) : StaticReportCsv(*run);
				context.Progress(1, 2, "Writing " + ToUtf8(file.filename()));
				std::error_code error;
				std::filesystem::create_directories(file.parent_path(), error);
				std::string problem;
				const bool written = WriteFileAtomic(file, text, problem, false);
				context.Progress(2, 2);
				return [written, problem, file, format](GUI_RedSquirrelTestsPlace& place)
				{
					place.notice = written ? "Saved " + ToUtf8(file) : problem;
					place.reportsReadAt = -100.0;
					place.reportsListing.clear();
					if (written && format == "html")
					{
						std::string failure;
						OpenWithSystem(file, failure);
					}
				};
			});
	}

	void GUI_RedSquirrelTestsPlace::Draw(const RedSquirrelTheme& theme, unsigned int dockTarget)
	{
		if (running.load() && !Running())
			running = false;   // stopped while queued: the job never ran, so nothing else would say so
		DrainReportJobs();
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (result)
			{
				shown = result;
				result.reset();
				shownTools = std::move(resultTools);
				resultTools.clear();
				shownGuessed = resultGuessed;
				shownFiles = resultFiles;
				shownImplied = std::move(resultImplied);
				resultImplied.reset();
				shownImpliedRun = shown.get();
				shownImpliedTried = resultImpliedTried;
				runShowAll = resultShowAll;
				showAllRows = false;
				compared = nullptr;
				reportsReadAt = -100.0;
			}
		}
		testEditor.Keep();   // edits are kept even when the Integration tab is left at once
		// Over the whole work area right of the rail, like the Flows canvas: a page of its own, not a tab in a dock node.
		(void)dockTarget;
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(20.0f), theme.metrics.Scaled(12.0f)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
		const bool shownNow = ImGui::Begin(ICON_FA_FLASK "  Tests###RedSquirrel/Tests", nullptr, flags);
		ImGui::PopStyleVar();
		if (std::exchange(focusNext, false) || !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
			ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		if (!shownNow)
		{
			ImGui::End();
			return;
		}
		{
		const StyleScope style(theme);   // popped before End: the window's style stack must match at End
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		// PR & commit lives under PR › Git now; its engine stays here.
		static const char* const tabs[] = { ICON_FA_MAGNIFYING_GLASS "  Static", ICON_FA_DIAGRAM_PROJECT "  Integration", ICON_FA_FILE_LINES "  Reports", ICON_FA_MOON "  Nightly", ICON_FA_LIST_CHECK "  Review eval", ICON_FA_GAUGE_HIGH "  Bench", ICON_FA_TIMELINE "  Log" };
		if (tab > 6)
			tab = 0;
		int pickedTab = tab;
		if (SegmentedControl(theme, "##testsTab", tabs, 7, &pickedTab, theme.metrics.Scaled(930.0f)) && pickedTab != tab)
		{
			static const char* const names[] = { "static", "integration", "reports", "nightly", "review_eval", "bench", "log" };
			ChooseVia(uiCall, "tests.tab", { { "tab", names[pickedTab] } }, [&] { tab = pickedTab; });
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(10.0f)));
		if (tab == 6)
		{
			if (drawLog)
				drawLog(theme);   // the action log needs no repository
		}
		else if (tab == 5)
		{
			if (drawBench)
				drawBench(theme);   // Bench needs no static run; it says if no repository is open
		}
		else if (tab == 4)
			ReviewEvalDraw(theme, root, uiCall);   // needs no static run; the button says why it cannot start
		else if (tab == 3)
		{
			if (drawNightly)
				drawNightly(theme);   // the Nightly check does not need a repository open
		}
		else if (root.empty())
			TextDisabledWrapped("Open a repository to run checks on it.");
		else if (tab == 0)
			DrawStatic(theme);
		else if (tab == 1)
			DrawIntegration(theme);
		else
			DrawReports(theme);
		}
		ImGui::End();
	}

	// The rules the checks follow: built-in, then the team's .redsquirrel/rules.json, then the person's UserData/rules.json.
	void GUI_RedSquirrelTestsPlace::ReloadRules()
	{
		// Read on a worker (the files are looked for on disk); the page keeps the rules it has until the new ones arrive.
		rulesReadAt = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
		rulesLoad.Request([folder = root, data = UserDataFolder()]
		{
			return std::make_shared<const RuleSet>(folder.empty() ? DefaultRules() : LoadRules(folder, data));
		});
	}

	void GUI_RedSquirrelTestsPlace::AdoptRules()
	{
		if (rulesLoad.Version() == rulesSeen)
			return;
		rulesSeen = rulesLoad.Version();
		if (const std::shared_ptr<const RuleSet> loaded = rulesLoad.Get())
			rules = *loaded;
	}

	void GUI_RedSquirrelTestsPlace::ReloadRulesNow()
	{
		ReloadRules();
		rulesLoad.Wait();
		AdoptRules();
	}

	void GUI_RedSquirrelTestsPlace::DrawStatic(const RedSquirrelTheme& theme)
	{
		AdoptRules();
		if (ImGui::GetTime() - rulesReadAt > 3.0 && !running.load())
			ReloadRules();   // a rules file edited by hand shows within a few seconds
		ReadGroups();
		if (enabledFromLevel && enabled.empty())
			ApplyGroups();
		// Changed lines of the branch are the default scope, as soon as the branch is known to have changes.
		if (!scopeTouched && scope == 0 && !shown && !running.load() && !root.empty() && !branch.empty() && !BranchScopeFiles(nullptr).empty())
			scope = 1;
		PageHeader(theme, ICON_FA_CHECK, "Static checks", "Pick a scope and the groups of checks, then run. Results export to Markdown, SARIF or CSV.");
		BeginSplitPane(theme, "##staticSplit", theme.metrics.Scaled(400.0f));
		const float sideWidth = theme.metrics.Scaled(360.0f);
		(void)sideWidth;
		{
			if (BeginSectionCard(theme, "##staticSetup", "Setup", {}, icons::Guard))
			{
				const float inner = ImGui::GetContentRegionAvail().x;
				SectionLabel(theme, "Scope");
				static const char* const scopes[] = { "Repository", "Branch", "Path" };
				const int scopeBefore = scope;
				SegmentedControl(theme, "##scope", scopes, 3, &scope, inner);
				scopeTouched = scopeTouched || scope != scopeBefore;
				ImGui::Spacing();
				const float hintTop = ImGui::GetCursorPosY();
				if (scope == 0)
				{
					TextDisabledWrapped("Every C and C++ file of %s, without build and third-party folders.", repoName.c_str());
					// Said only once git has answered: before that the page must not claim "none were found" and grow, which moved the Run button under a click.
					if (!scopeTouched && !branch.empty() && BranchFilesRead())
						TextDisabledWrapped("The changed lines of the branch are checked first; none were found, so this is the whole repository.");
				}
				else if (scope == 1)
				{
					const bool reviewed = changedFiles && !changedFiles().empty();
					std::string baseRef;
					const std::size_t count = BranchScopeFiles(&baseRef).size();
					if (branch.empty())
						TextDisabledWrapped("No branch checked out.");
					else if (count == 0)
						TextDisabledWrapped("%s: no changed C/C++ files found against the base.", branch.c_str());
					else if (reviewed || baseRef.empty())
						TextDisabledWrapped("%s: only the changed lines of %zu %s.", branch.c_str(), count, count == 1 ? "file" : "files");
					else
						TextDisabledWrapped("%s: only the changed lines of %zu %s against %s", branch.c_str(), count, count == 1 ? "file" : "files", baseRef.c_str());
				}
				else
					InputString("##scopePath", scopePath, "a folder or file, e.g. src/planner");
				{
					// The hint keeps the height of the tallest one seen, so the default flipping to Branch does not shift the buttons below it.
					const float used = ImGui::GetCursorPosY() - hintTop;
					scopeHintHeight = (std::max)(scopeHintHeight, used);
					if (used < scopeHintHeight)
						ImGui::Dummy(ImVec2(0.0f, scopeHintHeight - used));
				}
				ImGui::Spacing();
				SectionLabel(theme, "Checks");
				{
					int counts[kRuleGroupCount] = {};
					for (const Rule& rule : rules.rules)
						if (rule.kind != RuleKind::Pr && rule.enabled)
							++counts[static_cast<int>(RuleGroupOf(rule))];
					static const char* const details[] = { "APACE conventions: PascalCase files, classes and methods, camelCase members, CREATE_THREAD thread functions, the guidelines file.",
						"Your own taste: parentheses around computed returns, descriptive names. Kept for you only.", "Risky constructs (empty catch, float ==, goto, switch without default), concurrency (detached or unjoined threads) and test design on test files.",
						"Long functions, complexity, deep nesting, many parameters, large files. Off by default.", "TODO and commented-out code, header guards, using namespace in headers. Off by default." };
					for (int index = 0; index < kRuleGroupCount; ++index)
					{
						bool on = groupOn[index];
						const std::string title = std::string(RuleGroupName(static_cast<RuleGroup>(index))) + " · " + std::to_string(counts[index]);
						if (SwitchRow(theme, (std::string("##group") + std::to_string(index)).c_str(), title.c_str(), details[index], &on))
						{
							groupOn[index] = on;
							SaveGroups();
							ApplyGroups();
						}
					}
				}
				ImGui::Spacing();
				const bool busy = Running();
				if (busy)
				{
					const float fraction = total.load() > 0 ? static_cast<float>(done.load()) / static_cast<float>(total.load()) : -1.0f;
					ThinProgress(theme, fraction, "");
					TextDisabledWrapped("%s", Progress().c_str());
					if (SecondaryButton(theme, ICON_FA_STOP "  Stop"))
						Cancel();
				}
				else
				{
					const bool waitsForBranch = StaticStartMustWait(scope, scopeTouched, !branch.empty(), BranchFilesRead());
					if (waitsForBranch)
						BranchScopeFiles(nullptr);   // keeps the git read going; it is started here too, not only by the default
					if (PrimaryButton(theme, ICON_FA_PLAY "  Run the checks", !(enabled.empty() || (scope == 2 && scopePath.empty()) || waitsForBranch)))
						Start();
					ImGui::SameLine();
					StateChip(theme, (std::to_string(enabled.size()) + (enabled.size() == 1 ? " check" : " checks")).c_str(), ChipState::Neutral);
					if (waitsForBranch)
					{
						ImGui::SameLine();
						ImGui::TextDisabled("Reading the branch" "\xE2\x80\xA6");   // on the same line: the page does not move when git answers
					}
				}
				ImGui::Spacing();
				{
					// Where the rules come from, and what was not taken (a damaged file, a bad pattern, loosening a locked rule).
					int team = 0;
					int personal = 0;
					for (const Rule& rule : rules.rules)
					{
						team += rule.source == RuleSource::Team ? 1 : 0;
						personal += rule.source == RuleSource::Personal ? 1 : 0;
					}
					TextDisabledWrapped("Rules: built-in%s%s.", team > 0 ? (", " + std::to_string(team) + " from the team's .redsquirrel/rules.json").c_str() : "",
						personal > 0 ? (", " + std::to_string(personal) + " from your rules.json").c_str() : "");
					for (const std::string& note : rules.notes)
						TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", note.c_str());
				}
			}
			EndSectionCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			DrawTools(theme);
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			int prRules = 0;
			int shownRules = 0;
			for (const Rule& rule : rules.rules)
			{
				prRules += rule.kind == RuleKind::Pr ? 1 : 0;
				shownRules += rule.kind != RuleKind::Pr ? 1 : 0;
			}
			if (BeginSectionCard(theme, "##staticChecks", "Checks", { { std::to_string(enabled.size()) + " of " + std::to_string(shownRules) + " on", ChipState::Neutral } }, icons::Rules))
			{
				for (int groupIndex = 0; groupIndex < kRuleGroupCount; ++groupIndex)
				{
				if (groupIndex > 0)
					GroupSeparator(theme);
				int inGroup = 0;
				int onInGroup = 0;
				for (const Rule& rule : rules.rules)
					if (rule.kind != RuleKind::Pr && static_cast<int>(RuleGroupOf(rule)) == groupIndex)
					{
						++inGroup;
						onInGroup += enabled.count(rule.id) != 0 ? 1 : 0;
					}
				SectionLabel(theme, (std::string(RuleGroupName(static_cast<RuleGroup>(groupIndex))) + " · " + std::to_string(onInGroup) + " of " + std::to_string(inGroup) + " on").c_str());
				if (!groupOn[groupIndex])
				{
					TextDisabledWrapped("Switched off.");
					continue;
				}
				for (const Rule& rule : rules.rules)
				{
					if (rule.kind == RuleKind::Pr || static_cast<int>(RuleGroupOf(rule)) != groupIndex)
						continue;   // pr rules are checked under PR & commit, not in a static run
					const StaticCheck* check = FindStaticCheck(rule.kind == RuleKind::Static && !rule.check.empty() ? rule.check : rule.id);
					const std::string name = !rule.title.empty() ? rule.title : check != nullptr ? check->name : rule.id;
					ImGui::BeginDisabled(!rule.enabled);
					bool on = rule.enabled && enabled.count(rule.id) != 0;
					if (ImGui::Checkbox((name + "##" + rule.id).c_str(), &on))
					{
						if (on)
							enabled.insert(rule.id);
						else
							enabled.erase(rule.id);
					}
					ImGui::EndDisabled();
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("%s\n%s · L%d · %s · %s%s%s%s", check != nullptr ? check->why.c_str() : rule.message.c_str(), RuleKindName(rule.kind), rule.level,
							rule.severity.c_str(), RuleSourceName(rule.source), rule.locked ? " · locked by the team" : "", rule.enabled ? "" : " · off in the rules",
							rule.citation.Empty() ? "" : ("\nSource: " + rule.citation.Label()).c_str());
					if (rule.kind != RuleKind::Static)
					{
						ImGui::SameLine();
						ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", RuleKindName(rule.kind));
					}
					if (rule.source != RuleSource::Default)
					{
						ImGui::SameLine();
						ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", rule.source == RuleSource::Team ? "team" : "yours");
					}
					LevelPill(theme, rule.level, true);
				}
				}
				if (prRules > 0)
				{
					ImGui::Spacing();
					TextDisabledWrapped("%d pull request %s: PR & commit runs %s.", prRules, prRules == 1 ? "rule" : "rules", prRules == 1 ? "it" : "them");
				}
				if (!rules.guidelines.empty())
					TextDisabledWrapped("%zu guideline %s (built-in plus team) for the review checklist (PR place) and the packet.", rules.guidelines.size(),
						rules.guidelines.size() == 1 ? "card" : "cards");
			}
			EndSectionCard();
		}
		SplitPaneNext(theme);
		{
			if (shown)
			{
				if (view.run != shown.get() || view.findings != shown->findings.size() || !view.severityDone)
				{
					const SlowScope slow("static severity counts");   // once per run, not every frame
					view = ResultsView();
					view.run = shown.get();
					view.findings = shown->findings.size();
					for (const StaticFinding& finding : shown->findings)
					{
						const std::string severity = FindingSeverity(finding);
						view.errors += severity == "error";
						view.warnings += severity == "warning";
						view.notes += severity == "note";
					}
					view.severityDone = true;
				}
				const int errors = view.errors, warnings = view.warnings, notes = view.notes;
				std::vector<HeaderChip> chips = { { std::to_string(shown->findings.size()) + (shown->findings.size() == 1 ? " finding" : " findings"), ChipState::Neutral } };
				if (errors > 0)
					chips.push_back({ std::to_string(errors) + (errors == 1 ? " error" : " errors"), ChipState::Bad });
				if (warnings > 0)
					chips.push_back({ std::to_string(warnings) + (warnings == 1 ? " warning" : " warnings"), ChipState::Warn });
				if (notes > 0)
					chips.push_back({ std::to_string(notes) + (notes == 1 ? " note" : " notes"), ChipState::Info });
				for (const AnalysisToolSummary& tool : shownTools)
					chips.push_back({ AnalyserShort(tool.id) + " " + std::to_string(tool.findings), ChipState::Info });
				int fromCache = 0;
				for (const AnalysisToolSummary& tool : shownTools)
					fromCache += tool.cached;
				if (fromCache > 0)
					chips.push_back({ std::to_string(fromCache) + " from cache", ChipState::Neutral });
				if (shownGuessed && !shownTools.empty())
					chips.push_back({ "guessed flags", ChipState::Warn });
				{
					const SlowScope slow("static suppressions");
					ApplySuppressions(*shown);
				}
				if (!suppressedList.empty())
					chips.push_back({ std::to_string(suppressedList.size()) + " suppressed", ChipState::Neutral, icons::Note });
				if (BeginSectionCard(theme, "##staticResults", "Results", chips, icons::Checks))
				{
					const SlowScope slow("static results");
					DrawResults(theme, *shown);
				}
				EndSectionCard();
			}
			else if (BeginSectionCard(theme, "##staticResults", "Results", {}, icons::Checks))
			{
				EmptyState(theme, icons::Note, "No run yet. Pick a scope and the checks on the left, then press Run the checks.");
				ImGui::Spacing();
				TextDisabledWrapped("The checks read the syntax tree of each file: no build, no model, nothing leaves this PC. Each run is kept under Reports "
					"and can be exported as HTML, Markdown, SARIF (Visual Studio's Error List), JUnit or CSV.");
			}
			if (!shown)
				EndSectionCard();
		}
		EndSplitPane();
	}

	std::string GUI_RedSquirrelTestsPlace::BaselineBranch() const
	{
		return (branch.empty() ? std::string("default") : branch);
	}

	const Baseline* GUI_RedSquirrelTestsPlace::ActiveBaseline(const StaticRun& run)
	{
		if (const Baseline* saved = CurrentBaseline())
			return saved;   // a saved baseline wins
		return ((shownImplied && shownImpliedRun == &run) ? shownImplied.get() : nullptr);
	}

	// The baseline of the checked-out branch, read again when the branch changed or one was saved.
	const Baseline* GUI_RedSquirrelTestsPlace::CurrentBaseline()
	{
		const std::string wanted = repoName + "|" + BaselineBranch();
		if (baselineFor != wanted)
		{
			// Read on the background worker; the screen shows "no baseline" for the frame or two until it is in.
			baselineFor = wanted;
			baseline.reset();
			compared = nullptr;
			const std::filesystem::path file = BaselineFile(ReportsFolder(), BaselineBranch());
			UiBackground::Instance().Post([this, file, wanted]
			{
				std::optional<Baseline> loaded = LoadBaseline(file);
				UiBackground::Instance().ToUi([this, wanted, loaded = std::move(loaded)]() mutable
				{
					if (baselineFor != wanted)
						return;   // the branch changed again meanwhile: that read is on its way
					baseline = std::move(loaded);
					compared = nullptr;
					homeRun.reset();
				});
			});
		}
		return (baseline ? &*baseline : nullptr);
	}

	std::optional<BaselineComparison> GUI_RedSquirrelTestsPlace::LastRunAgainstBaseline()
	{
		const std::shared_ptr<const StaticRun> run = LastRun();
		const Baseline* against = CurrentBaseline();
		if (!run || against == nullptr)
			return std::nullopt;
		if (run != homeRun || homeBaselineFor != baselineFor)
		{
			homeRun = run;
			homeBaselineFor = baselineFor;
			homeComparison = CompareToBaseline(*against, *run);
		}
		return homeComparison;
	}

	std::string GUI_RedSquirrelTestsPlace::SaveAsBaseline()
	{
		if (!shown)
			return "Run the static checks first";
		const bool branchRun = shown->scope.rfind("Branch", 0) == 0;
		if ((shown->scope.rfind("Repository", 0) != 0 && !branchRun) || shown->cancelled)
			return "A baseline is a run of the repository or of the branch that finished: run the Repository or Branch scope first";
		if (shown->findingKeys.size() != shown->findings.size())
			return "A baseline is made from a run made here (an opened report has no keys of its lines): run the checks again";
		Baseline made = MakeBaseline(*shown, repoName, BaselineBranch());
		if (branchRun)
		{
			// A branch run saves what it scanned into the repository's baseline: the entries of other files stay, the scanned files
			// get what the base had (the implied baseline) plus this run's findings.
			const std::set<std::string> scanned = shownFiles ? std::set<std::string>(shownFiles->begin(), shownFiles->end()) : std::set<std::string>();
			std::set<std::string> keys;
			std::vector<BaselineEntry> merged;
			const auto take = [&](const BaselineEntry& entry)
			{
				if (keys.insert(entry.key).second)
					merged.push_back(entry);
			};
			if (const Baseline* existing = CurrentBaseline())
			{
				for (const BaselineEntry& entry : existing->entries)
					if (scanned.count(entry.path) == 0)
						take(entry);
				for (const std::string& id : existing->checks)
					if (std::find(made.checks.begin(), made.checks.end(), id) == made.checks.end())
						made.checks.push_back(id);
			}
			if (shownImpliedRun == shown.get() && shownImplied)
				for (const BaselineEntry& entry : shownImplied->entries)
					take(entry);
			for (const BaselineEntry& entry : made.entries)
				take(entry);
			made.entries = std::move(merged);
		}
		// Written off the UI thread; the page takes the baseline at once and says so if the write fails.
		UiBackground::Instance().Post([this, file = BaselineFile(ReportsFolder(), BaselineBranch()), made, branchName = BaselineBranch()]
		{
			std::string problem;
			if (!SaveBaseline(file, made, problem))
				UiBackground::Instance().ToUi([this, problem, branchName] { notice = "The baseline of " + branchName + " was not saved: " + problem + ". Run the checks again to retry."; });
		});
		baseline = made;
		homeRun.reset();   // Home compares again with the new baseline
		baselineFor = repoName + "|" + BaselineBranch();
		compared = nullptr;
		baselineFilter = 0;
		notice = "Saved as the baseline of " + BaselineBranch() + ": " + std::to_string(made.entries.size()) + (made.entries.size() == 1 ? " finding." : " findings.");
		return {};
	}

	// Findings new since the baseline of a whole-repository run made here; without one every finding counts as new.
	Json GUI_RedSquirrelTestsPlace::ReportAgentArguments(const StaticRun& run) const
	{
		const Baseline* kept = const_cast<GUI_RedSquirrelTestsPlace*>(this)->CurrentBaseline();
		const std::string cacheKey = std::to_string(reinterpret_cast<std::uintptr_t>(&run)) + "|" + run.scope + "|" + run.started + "|" + std::to_string(run.findings.size())
			+ "|" + (kept != nullptr ? kept->created : std::string());
		if (cacheKey == agentReportKey)
			return agentReportArguments;
		Json arguments = { { "kind", "tests_report" }, { "report", StaticReportJson(run, -1) } };
		if (kept != nullptr && run.findingKeys.size() == run.findings.size() && run.scope.rfind("Repository", 0) == 0)
		{
			Json keys = Json::array();
			for (const KeyedFinding& added : CompareToBaseline(*kept, run).added)
				keys.push_back(AgentFindingKey(added.finding));
			arguments["new_findings"] = keys;
			arguments["baseline"] = true;
		}
		agentReportKey = cacheKey;
		agentReportArguments = arguments;
		return arguments;
	}

	Json GUI_RedSquirrelTestsPlace::AgentReportArguments() const
	{
		return (shown ? ReportAgentArguments(*shown) : Json());
	}

	void GUI_RedSquirrelTestsPlace::DrawResults(const RedSquirrelTheme& theme, const StaticRun& run)
	{
		ImGui::TextUnformatted(run.scope.c_str());
		const std::string runCounts = std::to_string(run.files) + (run.files == 1 ? " file" : " files") + " · " + std::to_string(run.lines) + (run.lines == 1 ? " line" : " lines");
		TextDisabledWrapped("%s · %s · %.1f s%s", run.started.c_str(), runCounts.c_str(), run.seconds, run.cancelled ? " · stopped early" : "");
		if (run.scope.rfind("Branch", 0) == 0)
			IconLabel(theme, icons::Note, Token::TextMuted, "Analysers: only findings on changed lines");
		ImGui::Spacing();
		std::map<std::string, int> counts;
		ImGui::Spacing();
		ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "Export");
		ImGui::SameLine();
		const std::pair<const char*, const char*> formats[] = { { "HTML", "html" }, { "Markdown", "md" }, { "SARIF", "sarif" }, { "JUnit", "junit" }, { "CSV", "csv" }, { "JSON", "json" } };
		for (const auto& [label, format] : formats)
		{
			if (ChipButton(theme, label))
				Export(shown, format);
			ImGui::SameLine();
		}
		if (ChipButton(theme, ICON_FA_FOLDER_OPEN "  Reports folder"))
		{
			std::string failure;
			std::error_code error;
			std::filesystem::create_directories(ReportsFolder(), error);
			OpenWithSystem(ReportsFolder(), failure);
		}
		ImGui::SameLine();
		{
			const bool whole = (run.scope.rfind("Repository", 0) == 0 || run.scope.rfind("Branch", 0) == 0) && !run.cancelled && run.findingKeys.size() == run.findings.size();
			ImGui::BeginDisabled(!whole);
			if (ChipButton(theme, ICON_FA_BOOKMARK "  Save as baseline"))
			{
				const std::string problem = SaveAsBaseline();
				if (!problem.empty())
					notice = problem;
			}
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip(whole ? "Keep this run as the baseline of %s (a branch run adds the files it scanned): later runs say what is new, fixed or unchanged."
					: "Only a finished run of the repository or the branch can be the baseline (of %s).", BaselineBranch().c_str());
		}
		{
			// The Agent card of the report: Ask why it failed, Copy to agent, the parts and the route under its arrow. A report with thousands of
			// findings makes its arguments only once the mouse is on the card (the old button did the same).
			AgentCardOptions agentCard = AgentCardPage("tests", "report|" + run.scope + "|" + run.started + "|" + std::to_string(run.findings.size()), [this, &run] { return ReportAgentArguments(run); });
			agentCard.layout = AgentCardLayout::Row;
			agentCard.uiCall = uiCall;
			agentCard.eager = (run.findings.size() <= 2000);
			agentCard.saveName = "tests-report";
			AgentCard(theme, "##reportAgent", agentCard);
		}
		if (!notice.empty())
			TextDisabledWrapped("%s", notice.c_str());
		ImGui::Spacing();

		// Against the branch's baseline, when there is one: New, Fixed and Unchanged. Without one nothing changes here.
		const Baseline* kept = ActiveBaseline(run);
		// Only a run made here: its keys were taken when it read the files, so nothing is read from the working tree now.
		const bool keyed = run.findingKeys.size() == run.findings.size();
		const bool comparable = kept != nullptr && keyed && (run.scope.rfind("Repository", 0) == 0 || shownFiles != nullptr);
		if (comparable && compared != &run)
		{
			const SlowScope slow("static baseline compare");
			comparison = CompareToBaseline(*kept, run, run.scope.rfind("Repository", 0) == 0 ? nullptr : shownFiles.get());
			compared = &run;
			baselineFilter = runShowAll ? 0 : 1;   // old findings are hidden unless a script asked for All
			view.keptDone = false;
		}
		if (comparable)
		{
			static const char* const filters[] = { "All", "New", "Fixed", "Unchanged" };
			SegmentedControl(theme, "##baselineFilter", filters, 4, &baselineFilter, theme.metrics.Scaled(360.0f));
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			TextDisabledWrapped("%s (baseline of %s, %s)", comparison.Summary().c_str(), kept->branch.c_str(), kept->created.c_str());
			if (CurrentBaseline() == nullptr)
				TextDisabledWrapped("No baseline for %s yet: compared with the base instead. Save as baseline keeps this run for later.", BaselineBranch().c_str());
			ImGui::Spacing();
		}
		else
		{
			baselineFilter = 0;
			if (kept == nullptr && shownImpliedRun == &run && shownImpliedTried)
				TextDisabledWrapped("No baseline for %s yet, and the base could not be read, so old findings cannot be told from new ones: showing all.", BaselineBranch().c_str());
			else if (kept == nullptr)
				TextDisabledWrapped("No baseline for %s yet: Save as baseline after a whole-repository run to see what is new.", BaselineBranch().c_str());
			else if (!keyed)
				TextDisabledWrapped("An opened report is not compared with the baseline: run the checks here to see what is new.");
		}
		if (comparable && baselineFilter == 2)
		{
			SectionTitle(theme, ("Fixed since the baseline · " + std::to_string(comparison.fixed.size())).c_str());
			if (comparison.fixed.empty())
				EmptyState(theme, ICON_FA_CHECK, "Nothing fixed yet. Fix a finding, then run the checks again to see it here.");
			for (std::size_t index = 0; index < comparison.fixed.size() && index < 500; ++index)
			{
				const BaselineEntry& entry = comparison.fixed[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::TextColored(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK);
				ImGui::SameLine();
				if (WhereButton(entry.path, entry.line) && openFile)
					openFile(entry.path, entry.line);
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s · %s", CheckName(run, entry.check).c_str(), entry.message.c_str());
				ImGui::PopID();
			}
			return;
		}
		// The findings the filter keeps (all of them without a baseline or with All).
		ApplySuppressions(run);
		// Suppressed analyser findings are out of every list below; the rest stay.
		const auto hidden = [this](const StaticFinding& finding)
		{
			if (finding.check.find(':') == std::string::npos)
				return false;
			for (const AnalysisSuppression& entry : suppressions.entries)
				if (SuppressionMatches(entry, finding))
					return true;
			return false;
		};
		const void* comparisonKey = comparable ? static_cast<const void*>(&comparison) : nullptr;
		if (!view.keptDone || view.baselineFilter != baselineFilter || view.suppressed != suppressedList.size() || view.comparisonFor != comparisonKey || view.run != &run)
		{
			const SlowScope slow("static view model");   // the kept rows and the per-check counts of the run: once, not every frame
			std::vector<const StaticFinding*>& keptRows = view.kept;
			keptRows.clear();
			if (comparable && baselineFilter == 1)
			{
				for (const KeyedFinding& keyed : comparison.added)
					if (!hidden(keyed.finding))
						keptRows.push_back(&keyed.finding);
			}
			else if (comparable && baselineFilter == 3)
			{
				for (const KeyedFinding& keyed : comparison.unchanged)
					if (!hidden(keyed.finding))
						keptRows.push_back(&keyed.finding);
			}
			else
				for (const StaticFinding& finding : run.findings)
					if (!hidden(finding))
						keptRows.push_back(&finding);
			counts.clear();
			for (const StaticFinding* finding : keptRows)
				++counts[finding->check];
			view.order.assign(counts.begin(), counts.end());
			std::sort(view.order.begin(), view.order.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
			view.baselineFilter = baselineFilter;
			view.suppressed = suppressedList.size();
			view.comparisonFor = comparisonKey;
			view.run = &run;
			view.keptDone = true;
		}
		const std::vector<const StaticFinding*>& keptRows = view.kept;

		// By check: a bar each, longest first; a click shows that check alone. Off by default: the list below is by file.
		if (ChipButton(theme, byCheckView ? "Hide the check bars##byCheck" : "By check##byCheck"))
			byCheckView = !byCheckView;
		const std::vector<std::pair<std::string, int>>& order = view.order;
		const int most = order.empty() ? 1 : order.front().second;
		const float barSpace = (std::max)(theme.metrics.Scaled(120.0f), ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(330.0f));
		if (byCheckView)
			SectionTitle(theme, "By check");
		for (const auto& [id, count] : order)
		{
			if (!byCheckView)
				break;
			const std::string name = CheckName(run, id);
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
			if (ImGui::InvisibleButton((name + "##bar").c_str(), ImVec2(ImGui::GetContentRegionAvail().x, rowHeight)))
				filter = filter == id ? std::string() : id;
			ImDrawList* list = ImGui::GetWindowDrawList();
			if (filter == id || ImGui::IsItemHovered())
				list->AddRectFilled(at, ImVec2(at.x + ImGui::GetContentRegionAvail().x, at.y + rowHeight), ToU32(theme.Get(Token::Surface2)), theme.metrics.Scaled(4.0f));
			const float x = at.x + theme.metrics.Scaled(260.0f);
			DrawFittedText(list, ImVec2(at.x + 6.0f, at.y + 2.0f), ImVec2(x - 8.0f, at.y + rowHeight), name, ToU32(theme.Get(Token::Text)));
			const float width = barSpace * static_cast<float>(count) / static_cast<float>(most);
			list->AddRectFilled(ImVec2(x, at.y + rowHeight * 0.3f), ImVec2(x + (std::max)(2.0f, width), at.y + rowHeight * 0.75f),
				ToU32(theme.Get(Tone(CheckSeverity(run, id)))), 3.0f);
			const std::string number = std::to_string(count);
			DrawLoggedText(list, ImVec2(x + width + 8.0f, at.y + 2.0f), ToU32(theme.Get(Token::TextMuted)), number.c_str());
		}
		ImGui::Spacing();
		SectionTitle(theme, filter.empty() ? "Findings" : ("Findings · " + CheckName(run, filter)).c_str());
		std::vector<const StaticFinding*> rows;
		for (const StaticFinding* finding : keptRows)
			if (filter.empty() || finding->check == filter)
				rows.push_back(finding);
		if (rows.empty())
			EmptyState(theme, ICON_FA_CHECK, keptRows.empty() ? (baselineFilter == 1 ? "Nothing new since the baseline." : "Nothing found. Every selected check passed.") : "None for this check. Pick another check above or clear the filter.");
		// Skipped files of the analysers, under one collapsed line.
		{
			std::vector<std::string> skipped;
			for (const AnalysisToolSummary& tool : shownTools)
				for (const std::string& entry : tool.skipped)
					skipped.push_back(AnalyserShort(tool.id) + ": " + entry);
			if (!skipped.empty() && ImGui::CollapsingHeader(("Skipped (" + std::to_string(skipped.size()) + ")##skipped").c_str()))
				for (const std::string& entry : skipped)
					TextDisabledWrapped("%s", entry.c_str());
		}
		// Findings the team decided to live with, under one collapsed line.
		if (!suppressedList.empty() && ImGui::CollapsingHeader(("Suppressed (" + std::to_string(suppressedList.size()) + ")##suppressed").c_str()))
			for (const auto& [suppressed, reason] : suppressedList)
				TextDisabledWrapped("%s · %s:%d · %s", suppressed->check.c_str(), suppressed->path.c_str(), suppressed->line, reason.c_str());
		if (!suppressNotice.empty())
			TextDisabledWrapped("%s", suppressNotice.c_str());
		shownRows.assign(rows.begin(), rows.end());
		// Rows differ in height (long messages wrap), so no clipper: the first rows are drawn and the rest is said.
		// The default list: the ten worst findings grouped by file, one sentence each; "Show all" gives the full list below.
		const bool grouped = !showAllRows;
		if (grouped && !rows.empty())
		{
			const std::string key = std::to_string(rows.size()) + "|" + std::to_string(reinterpret_cast<std::uintptr_t>(&run)) + "|" + std::to_string(baselineFilter) + "|" + filter
				+ "|" + std::to_string(suppressedList.size());
			if (key != summaryKey)
			{
				summaryCache = SummarizeFindings(run, rows, 10);
				summaryKey = key;
			}
			for (const SummarizedFile& file : summaryCache.files)
			{
				FittedText(file.path + "  (" + std::to_string(file.total) + ")", ImGui::GetContentRegionAvail().x);   // a long path is cut with its tooltip
				for (const StaticFinding& finding : file.shown)
				{
					ImGui::PushID(&finding);
					SeverityMark(theme, FindingSeverity(finding).c_str());
					ImGui::SameLine();
					if (WhereButton(finding.path, finding.line) && openFile)
						openFile(finding.path, finding.line);
					ImGui::SameLine();
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextUnformatted(FindingSentence(run, finding).c_str());
					ImGui::PopTextWrapPos();
					if (!finding.citation.Empty())
					{
						ImGui::Indent(theme.metrics.Scaled(24.0f));
						CitationLink(theme, finding.citation, "top" + std::to_string(reinterpret_cast<std::uintptr_t>(&finding)));   // the team document the rule comes from
						ImGui::Unindent(theme.metrics.Scaled(24.0f));
					}
					ImGui::PopID();
				}
				GroupSeparator(theme, true);
			}
			if (static_cast<std::size_t>(summaryCache.shownCount) < rows.size() && ChipButton(theme, ("Show all " + std::to_string(rows.size()) + "##showAll").c_str()))
				showAllRows = true;
		}
		else if (!grouped && ChipButton(theme, "Top 10##topTen"))
			showAllRows = false;
		const std::size_t drawn = grouped ? 0 : (std::min<std::size_t>)(rows.size(), 600);
		const float indent = theme.metrics.Scaled(24.0f);
		for (std::size_t index = 0; index < drawn; ++index)
		{
			const StaticFinding& finding = *rows[index];
			const std::string tool = ToolOfCheck(finding.check);
			ImGui::PushID(static_cast<int>(index));
			const std::string severity = FindingSeverity(finding);
			SeverityMark(theme, severity.c_str());
			ImGui::SameLine();
			if (WhereButton(finding.path, finding.line) && openFile)
				openFile(finding.path, finding.line);
			ImGui::SameLine();
			StateChip(theme, tool.empty() ? "RedSquirrel" : AnalyserShort(tool).c_str(), tool.empty() ? ChipState::Neutral : ChipState::Info);
			if (!tool.empty() && shownGuessed)
			{
				ImGui::SameLine();
				StateChip(theme, "guessed flags", ChipState::Warn);
			}
			if (!tool.empty())
			{
				ImGui::SameLine();
				if (SecondaryButton(theme, ("Suppress##suppress" + std::to_string(index)).c_str()))
				{
					suppressRow = (suppressRow == static_cast<int>(index) ? -1 : static_cast<int>(index));
					suppressReason.clear();
					suppressScope = 0;
					suppressNotice.clear();
				}
			}
			ImGui::SameLine();
			CopyToAgentButton(theme, "##findingAgent", "finding|" + AgentFindingKey(finding) + "|" + run.started,
				[&run, &finding] { return FindingAgentArguments(run, finding); }, true);
			// The message under the head, wrapped inside the card.
			ImGui::Indent(indent);
			ImGui::PushTextWrapPos(0.0f);
			if (!finding.symbol.empty())
				ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", finding.symbol.c_str());
			ImGui::TextUnformatted(finding.message.c_str());
			ImGui::PopTextWrapPos();
			if (!tool.empty())
			{
				const std::string rule = RuleOfCheck(finding.check);
				const std::string url = RuleHelpUrl(tool, rule);
				ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", rule.c_str());
				if (!url.empty() && ImGui::IsItemHovered())
					ImGui::SetTooltip("%s\nClick to copy the link", url.c_str());
				if (!url.empty() && ImGui::IsItemClicked())
					ImGui::SetClipboardText(url.c_str());
			}
			if (!finding.citation.Empty())
				CitationLink(theme, finding.citation, std::to_string(index));
			// The inline Suppress row: a reason (required), how far it reaches, Save and Cancel.
			if (suppressRow == static_cast<int>(index))
			{
				ImGui::Spacing();
				InputString("##suppressReason", suppressReason, "Why the team lives with this (required)");
				ImGui::RadioButton("this line##suppressScope", &suppressScope, 0);
				ImGui::SameLine();
				ImGui::RadioButton("this file##suppressScope", &suppressScope, 1);
				ImGui::SameLine();
				ImGui::RadioButton("every file##suppressScope", &suppressScope, 2);
				const bool hasReason = suppressReason.find_first_not_of(" \t") != std::string::npos;
				ImGui::BeginDisabled(!hasReason);
				if (SecondaryButton(theme, "Save##suppressSave"))
				{
					static const char* const scopeNames[] = { "line", "file", "all" };
					const std::string problem = SuppressFinding(static_cast<int>(index), suppressReason, scopeNames[suppressScope]);
					suppressNotice = problem;
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (SecondaryButton(theme, "Cancel##suppressCancel"))
					suppressRow = -1;
			}
			ImGui::Unindent(indent);
			GroupSeparator(theme, true);
			ImGui::PopID();
		}
		if (!grouped && rows.size() > drawn)
			TextDisabledWrapped("Showing the first %zu of %zu findings: pick a check above to narrow them.", drawn, rows.size());
	}

	void GUI_RedSquirrelTestsPlace::DrawIntegration(const RedSquirrelTheme& theme)
	{
		// The suites as flows on stub data until the Test nodes and the hook's verb catalogue exist.
		InfoBanner(theme, ChipState::Info, "Demo data: Integration is not connected yet");
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		testEditor.Draw(theme);
	}

	void GUI_RedSquirrelTestsPlace::RefreshReports()
	{
		// The folder's list as index.json has it (newest first), read again only when the folder changed. Listing the folder (a slow
		// disk or a virus scanner can take hundreds of ms) and reading every report in it are a task; the page keeps the last list
		// meanwhile, and only one listing runs at a time.
		if (reportRefreshLanding || TaskStillActive(reportRefreshTask))
			return;
		reportRefreshLanding = true;
		const std::filesystem::path folder = ReportsFolder();
		const std::string repository = repoName;
		const std::string known = reportsListing;
		const std::shared_ptr<ReportJobs> jobs = reportJobs;
		reportRefreshTask = TaskHub::Instance().Submit("List reports", TaskKind::Export,
			[jobs, folder, repository, known](TaskContext& context)
			{
				// Every outcome lands on the UI thread, so "the list is being read" ends in the same frame the field is set (never before it).
				const auto settle = [jobs](ReportDone finish)
				{
					std::lock_guard<std::mutex> lock(jobs->mutex);
					jobs->done.push_back(std::move(finish));
				};
				const ReportDone unchanged = [](GUI_RedSquirrelTestsPlace& place)
				{
					place.reportRefreshLanding = false;
					if (place.importQueued)
					{
						place.importQueued = false;
						place.ImportReport(place.CleanImportPath());
					}
				};
				if (context.Cancelled())
				{
					settle(unchanged);
					return;
				}
				const std::string listing = ReportsFolderListing(folder);
				if (listing == known)
				{
					settle(unchanged);
					return;
				}
				Json index = ReportIndexDocument(folder, repository).value("reports", Json::array());
				if (!listing.empty())
					WriteReportIndex(folder, repository);
				ReportDone finish = [listing, index = std::move(index), folder, unchanged](GUI_RedSquirrelTestsPlace& place)
				{
					if (place.ReportsFolder() != folder)
					{
						unchanged(place);   // read for the repository shown before: not shown now
						return;
					}
					place.reportsListing = listing;
					place.reportIndex = index;
					// Until a path is typed, the import field offers the newest JSON exported here, so it can be read back at once.
					// Only a field still holding the last offer (or empty) is replaced: a path typed or set by a script is never overwritten.
					if (place.importPath.empty() || place.importPath == place.importOffered)
					{
						place.importPath.clear();
						for (const Json& entry : place.reportIndex)
						{
							const std::string file = entry.value("file", std::string());
							if (!entry.value("imported", false) && entry.value("kind", std::string()) != "export")
							{
								place.importPath = ToUtf8(folder / FromUtf8(file));
								break;
							}
						}
						place.importOffered = place.importPath;
					}
					unchanged(place);
				};
				settle(std::move(finish));
			},
			SubmitOptions{ TaskLane::Normal, std::string(), 0.0 });
	}

	void GUI_RedSquirrelTestsPlace::DrawPacket(const RedSquirrelTheme& theme)
	{
		// A packet opened from Reports, read-only: what was copied to Copilot or Claude, as it was.
		const Json& packet = *shownPacket;
		if (SecondaryButton(theme, ICON_FA_ARROW_LEFT "  All reports"))
		{
			shownPacket.reset();
			return;
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		PageHeader(theme, ICON_FA_BOX_OPEN, ("Packet \xC2\xB7 " + packet.value("flow", std::string()) + " \xC2\xB7 " + packet.value("branch", std::string())).c_str(),
			(packet.value("made", std::string()) + " \xC2\xB7 against " + packet.value("base", std::string("the base")) + " \xC2\xB7 read-only \xC2\xB7 " + shownPacketFile).c_str());
		if (SecondaryButton(theme, ICON_FA_COPY "  Copy the packet"))
			ImGui::SetClipboardText(PacketMarkdownText(packet).c_str());
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		if (ImGui::BeginChild("##packetView", ImVec2(0.0f, 0.0f)))
		{
			const auto block = [&](const char* id, const std::string& title, const std::string& text, Token tone, bool markdown = false)
			{
				(void)tone;
				if (BeginSectionCard(theme, id, title.c_str(), {}, icons::Note))
				{
					if (markdown)
						DrawMarkdown(theme, ParseMarkdown(text), ImGui::GetContentRegionAvail().x, nullptr);
					else
					{
						ImGui::PushTextWrapPos(0.0f);
						ImGui::TextUnformatted(text.c_str());
						ImGui::PopTextWrapPos();
					}
				}
				EndSectionCard();
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			};
			block("##packetHeaderView", ICON_FA_ARROW_UP "  Header prompt", packet.value("header", std::string()), Token::Accent);
			int index = 0;
			for (const Json& section : packet.value("sections", Json::array()))
			{
				ImGui::PushID(index++);
				block("##packetSectionView", section.value("title", std::string()), section.value("markdown", std::string()), Token::Text, true);
				ImGui::PopID();
			}
			block("##packetFooterView", ICON_FA_ARROW_DOWN "  Footer prompt", packet.value("footer", std::string()), Token::Accent);
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelTestsPlace::DrawReports(const RedSquirrelTheme& theme)
	{
		if (shownPacket)
		{
			DrawPacket(theme);
			return;
		}
		// Twice a second: only the folder's names and sizes are read; the files only when those changed.
		if (ImGui::GetTime() - reportsReadAt > 0.5)
		{
			reportsReadAt = ImGui::GetTime();
			RefreshReports();
		}
		PageHeader(theme, ICON_FA_FILE_LINES, "Reports", ("Every report made for " + repoName + ", newest first: the runs and packets to open again, and the files exported from them. "
			"index.json lists them (rs schema get report-index).").c_str());
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// The last run through the APACE link. Export writes its Markdown file, and only on that click.
		if (testEditor.DrawLinkReport(theme))
		{
			const std::filesystem::path file = ReportsFolder() / ("apace-link-" + Stamp() + ".md");
			reportsNotice = "Saving " + ToUtf8(file.filename()) + " ...";
			reportsNoticeWarns = false;
			SubmitReportJob("Save report " + ToUtf8(file.filename()), [text = testEditor.LinkReportMarkdown(), file](TaskContext&) -> ReportDone
				{
					std::error_code error;
					std::filesystem::create_directories(file.parent_path(), error);
					std::string problem;
					const bool written = WriteFileAtomic(file, text, problem, false);
					return [written, problem, file](GUI_RedSquirrelTestsPlace& place)
					{
						place.reportsNotice = written ? "Saved " + ToUtf8(file) : problem;
						place.reportsNoticeWarns = !written;
						place.reportsReadAt = -100.0;
						place.reportsListing.clear();
					};
				});
		}
#endif
		// Import a report: a static report or packet JSON from anywhere (another PC, a colleague, an agent).
		BeginSectionCard(theme, "##reportImport", "Import a report", {}, icons::File);
		const float buttonWidth = theme.metrics.Scaled(120.0f);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - buttonWidth);
		{
			char buffer[1024];
			const std::size_t length = (std::min)(importPath.size(), sizeof(buffer) - 1);
			std::copy_n(importPath.data(), length, buffer);
			buffer[length] = '\0';
			if (ImGui::InputTextWithHint("##importReport", "the full path of a static report or packet JSON", buffer, sizeof(buffer)))
			{
				importPath = buffer;
				importEdited = true;
			}
		}
		ImGui::PopItemWidth();
		ImGui::SameLine();
		// While the folder is read again the list may offer a newer report for the field: wait for it, so Import takes what the field ends up showing.
		// A click then is kept and runs the moment the list has set the field (a click on a disabled button would be lost).
		ImGui::BeginDisabled(importPath.empty() && !reportRefreshLanding);
		if (PrimaryButton(theme, ICON_FA_FILE_IMPORT "  Import", !importPath.empty() || reportRefreshLanding))
		{
			if (reportRefreshLanding)
			{
				importQueued = true;
				reportsNotice = "Importing ... (reading the folder first)";
				reportsNoticeWarns = false;
			}
			else
				ImportReport(CleanImportPath());
		}
		ImGui::EndDisabled();
		if (!reportsNotice.empty())
			TextColoredWrapped(ToVec4(theme.Get(reportsNoticeWarns ? Token::Warning : Token::Success)), "%s", reportsNotice.c_str());
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##reportList", "Reports", { HeaderChip{ std::to_string(reportIndex.size()), reportIndex.empty() ? ChipState::Neutral : ChipState::Info } }, icons::History);
		if (reportIndex.empty())
			EmptyState(theme, icons::File, "None yet. Run the static checks to make the first, or import one.");
		bool firstReport = true;
		for (const Json& entry : reportIndex)
		{
			if (!firstReport)
				GroupSeparator(theme, true);
			firstReport = false;
			const std::string name = entry.value("file", std::string());
			const std::filesystem::path file = ReportsFolder() / FromUtf8(name);
			const std::string kind = entry.value("kind", std::string());
			const bool imported = entry.value("imported", false);
			ImGui::PushID(name.c_str());
			{
				const std::string mark = imported ? "  ·  imported" : "";
				if (kind == "static" || kind == "packet")
				{
					const char* icon = kind == "static" ? ICON_FA_MAGNIFYING_GLASS : ICON_FA_BOX_OPEN;
					ImGui::AlignTextToFramePadding();
					FittedText(std::string(icon) + "  " + entry.value("title", name) + mark, ImGui::GetContentRegionAvail().x);
					if (kind == "static")
						TextDisabledWrapped("Static · %s · %d %s", entry.value("made", std::string()).c_str(), entry.value("findings", 0), entry.value("findings", 0) == 1 ? "finding" : "findings");
					else
						TextDisabledWrapped("Packet · %s · opens read-only", entry.value("made", std::string()).c_str());
					// Imported ones say so on the button too, so each can be told apart (and picked by a script).
					const std::string openLabel = std::string(imported ? "Open imported " : "Open ") + (kind == "static" ? "run" : "packet");
					if (SecondaryButton(theme, kind == "static" && !imported ? "Open" : openLabel.c_str()))
					{
						OpenReport(name, kind);
					}
				}
				else
				{
					ImGui::AlignTextToFramePadding();
					FittedText(ICON_FA_FILE_EXPORT "  " + name + mark, ImGui::GetContentRegionAvail().x);
					TextDisabledWrapped("Exported %s", ToUtf8(file.extension()).c_str() + (file.has_extension() ? 1 : 0));
					if (SecondaryButton(theme, "Open with the system"))
					{
						std::string failure;
						OpenWithSystem(file, failure);
					}
				}
			}
			ImGui::PopID();
		}
		EndSectionCard();
	}

	bool GUI_RedSquirrelTestsPlace::PrCheckRunning() const
	{
		return (prRunning.load() && TaskActive(prTask));
	}

	void GUI_RedSquirrelTestsPlace::DropPrCheck()
	{
		prGeneration->fetch_add(1);
		if (prTask != 0)
			TaskHub::Instance().Cancel(prTask);
		prRunning = false;
		std::lock_guard<std::mutex> lock(mutex);
		prResult.reset();
	}

	void GUI_RedSquirrelTestsPlace::CancelPrCheck()
	{
		DropPrCheck();
		prNotice = "Stopped.";
	}

	void GUI_RedSquirrelTestsPlace::ReadPrBases()
	{
		prBasesFor = ToUtf8(root) + "|" + branch;
		if (root.empty())
		{
			prBases.clear();
			prBase = PickBase(prBases);
			prBasesLoading = false;
			return;
		}
		prBasesLoading = true;
		const std::shared_ptr<PrBasesBox> box = prBasesBox;
		const std::string wanted = prBasesFor;
		{
			std::lock_guard<std::mutex> lock(box->mutex);
			box->ready = false;
			box->forKey = wanted;
		}
		SubmitOptions options;
		options.lane = TaskLane::Background;
		options.key = "pr.bases:" + wanted;
		TaskHub::Instance().Submit("PR bases", TaskKind::Git, [box, folder = root, wanted](TaskContext&)
		{
			std::vector<BaseCandidate> found = FindBaseCandidates(folder);   // several git commands
			std::lock_guard<std::mutex> lock(box->mutex);
			if (box->forKey != wanted)
				return;   // a newer read was asked
			box->bases = std::move(found);
			box->ready = true;
		}, options);
	}

	// On the UI thread: takes the bases a Background read has finished.
	void GUI_RedSquirrelTestsPlace::AdoptPrBases()
	{
		if (!prBasesLoading)
			return;
		std::vector<BaseCandidate> found;
		{
			std::lock_guard<std::mutex> lock(prBasesBox->mutex);
			if (!prBasesBox->ready || prBasesBox->forKey != prBasesFor)
				return;
			found = std::move(prBasesBox->bases);
			prBasesBox->ready = false;
		}
		const SlowScope slow("pr bases adopt");
		prBases = std::move(found);
		prBasesLoading = false;
		const bool stillThere = std::any_of(prBases.begin(), prBases.end(), [this](const BaseCandidate& candidate) { return candidate.name == prBase; });
		if (!stillThere)
			prBase = PickBase(prBases);
	}

	std::string GUI_RedSquirrelTestsPlace::RunPrCheck(const std::string& range, const std::string& base)
	{
		if (root.empty())
			return "Open a repository first";
		if (PrCheckRunning())
			return "The pull request checks are running";
		prRange = range;
		if (!base.empty())
			prBase = base;
		prNotice.clear();
		ReloadRulesNow();
		launched.erase(std::remove_if(launched.begin(), launched.end(), [](TaskId id) { return !TaskActive(id); }), launched.end());
		const std::uint64_t mine = prGeneration->fetch_add(1) + 1;
		std::shared_ptr<std::atomic<std::uint64_t>> current = prGeneration;
		prRunning = true;
		// git is asked on the shared pool: a big range must not stop the window, and Stop or a new repository drops it.
		prTask = TaskHub::Instance().Submit("PR checks · " + (range.empty() ? std::string("this branch") : range), TaskKind::Git,
			[this, folder = root, wanted = range, chosen = prBase, ruleSet = rules, mine, current](TaskContext& task)
		{
			const auto publish = [&](std::shared_ptr<const PrCheckOutcome> outcome)
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (current->load() != mine)
					return;   // dropped meanwhile: a late answer changes nothing
				prResult = std::move(outcome);
				prRunning = false;
			};
			auto outcome = std::make_shared<PrCheckOutcome>();
			std::string text = wanted;
			if (text.empty() && !chosen.empty())
				text = chosen + "..HEAD";   // the base picked in the dropdown; else ReadGitRange finds one
			if (task.Cancelled() || current->load() != mine)
				return;
			const PrGitRange read = ReadGitRange(folder, text);
			if (task.Cancelled() || current->load() != mine)
				return;
			if (!read.error.empty())
			{
				outcome->error = read.error;
				publish(outcome);
				return;
			}
			outcome->notes = ruleSet.notes;
			outcome->notes.insert(outcome->notes.end(), read.notes.begin(), read.notes.end());
			// No pull request data here (the PR place has the Azure DevOps copy): pr-description says it was not checked.
			const std::vector<StaticFinding> findings = CheckPullRequest({}, read.commits, read.diff, ruleSet, read.branch, 3, &outcome->notes, &read.paths);
			outcome->run = PrCheckRun("Pull request checks " + read.base + ".." + read.head, findings, ruleSet);
			outcome->run.root = ToUtf8(folder);
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char started[32];
			std::strftime(started, sizeof(started), "%Y-%m-%d %H:%M", &local);
			outcome->run.started = started;
			outcome->commits = static_cast<int>(read.commits.size());
			if (outcome->run.checks.empty())
				outcome->notes.push_back("No pull request rules yet: add rules of kind \"pr\" to .redsquirrel/rules.json (docs/rules/Guidelines.md).");
			publish(outcome);
		},
			SubmitOptions{ TaskLane::Interactive, std::string(), 60.0 });
		launched.push_back(prTask);
		return {};
	}

	std::string GUI_RedSquirrelTestsPlace::ExportPrCheck(const std::string& format)
	{
		if (!HasPrCheck())
			return "Check a range of commits first";
		const StaticRun& run = prShown->run;
		const std::string text = format == "sarif" ? StaticReportSarif(run) : format == "json" ? StaticReportJson(run) : StaticReportMarkdown(run);
		const std::string extension = format == "sarif" || format == "json" ? format : "md";
		std::error_code error;
		std::filesystem::create_directories(ReportsFolder(), error);
		// Two exports in the same second get -2, -3 ...: one never replaces the other.
		const std::string stamp = Stamp();
		std::filesystem::path file = ReportsFolder() / ("prcheck-" + stamp + "." + extension);
		for (int number = 2; std::filesystem::exists(file, error) && number < 1000; ++number)
			file = ReportsFolder() / ("prcheck-" + stamp + "-" + std::to_string(number) + "." + extension);
		// Written off the UI thread; the notice says "Saved" at once and turns into the reason if the write fails.
		UiBackground::Instance().Post([this, file, text]
		{
			std::string problem;
			if (!WriteFileAtomic(file, text, problem, false))
				UiBackground::Instance().ToUi([this, problem] { prNotice = "Could not save the report: " + problem + ". Check the reports folder and try again."; });
		});
		prNotice = "Saved " + ToUtf8(file);
		return prNotice;
	}

	void GUI_RedSquirrelTestsPlace::DrawPullRequest(const RedSquirrelTheme& theme)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (prResult)
				prShown = std::exchange(prResult, nullptr);
		}
		if (prRunning.load() && !TaskActive(prTask))
			prRunning = false;   // cancelled while queued: the job never ran
		AdoptRules();
		if (prRulesWatch.Changed(root) && !PrCheckRunning())
			ReloadRules();   // only when a rules file changed
		// The header sits on top of the page across the full width; the columns (base and rules, result) follow below it.
		if (prShown == nullptr)
			PageHeader(theme, ICON_FA_CODE_PULL_REQUEST, "PR & commit", "The team's pull request rules on a range of commits: commit subjects, a linked work item, tests next to source changes, "
				"the branch name and what the diff must not add. From git only: nothing is fetched and nothing leaves this PC.");
		else if (!prShown->error.empty())
			PageHeader(theme, ICON_FA_CODE_PULL_REQUEST, "PR & commit", "The team's pull request rules on a range of commits.");
		else
		{
			const StaticRun& shownRun = prShown->run;
			int shownErrors = 0;
			for (const StaticFinding& finding : shownRun.findings)
				shownErrors += FindingSeverity(finding) == "error" ? 1 : 0;
			const auto counted = [](std::size_t count, const char* one, const char* many) { return (std::to_string(count) + " " + (count == 1 ? one : many)); };
			const std::string summary = shownRun.started + " \xC2\xB7 " + counted(static_cast<std::size_t>(prShown->commits), "commit", "commits") + " \xC2\xB7 "
				+ counted(shownRun.checks.size(), "rule", "rules") + " \xC2\xB7 " + counted(shownRun.findings.size(), "finding", "findings") + " \xC2\xB7 "
				+ counted(static_cast<std::size_t>(shownErrors), "error", "errors");
			PageHeader(theme, ICON_FA_CODE_PULL_REQUEST, shownRun.scope.c_str(), summary.c_str());
		}
		const float sideWidth = theme.metrics.Scaled(360.0f);
		if (ImGui::BeginChild("##prCheckSide", ImVec2(sideWidth, 0.0f)))
		{
			// The base: found from the upstream, origin/HEAD and the main branch names; the dropdown changes it.
			if (prBasesFor != ToUtf8(root) + "|" + branch)
				ReadPrBases();
			AdoptPrBases();
			BeginSectionCard(theme, "##prBaseCard", "Base and range", {}, icons::Compare);
			SectionLabel(theme, "Base");
			const auto label = [](const BaseCandidate& candidate)
			{
				return (candidate.name + "  \xC2\xB7  " + candidate.why + ", " + std::to_string(candidate.commits) + (candidate.commits == 1 ? " commit" : " commits"));
			};
			std::string preview = prBasesLoading ? std::string("Reading the bases ...") : prBase.empty() ? std::string("No main branch found") : prBase;
			for (const BaseCandidate& candidate : prBases)
				if (candidate.name == prBase)
					preview = label(candidate);
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##prBase", preview.c_str()))
			{
				for (const BaseCandidate& candidate : prBases)
					if (MotionSelectable((label(candidate) + "##" + candidate.name).c_str(), candidate.name == prBase))
					{
						prBase = candidate.name;
						if (prBaseChanged)
							prBaseChanged(prBase);
					}
				if (prBases.empty() && !prBasesLoading)
					ImGui::TextDisabled("No upstream, origin/HEAD, main, master or develop here.");
				ImGui::EndCombo();
			}
			if (SecondaryButton(theme, ICON_FA_ROTATE "  Refresh##prBases"))
				ReadPrBases();
			if (prBases.empty() && !prBasesLoading)
				TextDisabledWrapped("No main branch to compare with: type the range below, e.g. trunk..HEAD.");
			GroupSeparator(theme);
			SectionLabel(theme, "Range");
			InputString("##prRange", prRange, "base..head");
			TextDisabledWrapped("Empty: this branch against the base above.");
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			if (PrCheckRunning())
			{
				TextDisabledWrapped(ICON_FA_SPINNER "  Reading the commits and the diff...");
				if (SecondaryButton(theme, ICON_FA_STOP "  Cancel##prCheckCancel"))
					CancelPrCheck();
			}
			else if (PrimaryButton(theme, ICON_FA_PLAY "  Check the commits##prCheckRun"))
				prNotice = RunPrCheck(prRange);
			EndSectionCard();
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
			const std::vector<std::string> ids = PrChecksUpTo(rules);
			BeginSectionCard(theme, "##prRulesCard", "Pull request rules", { HeaderChip{ std::to_string(ids.size()), ids.empty() ? ChipState::Neutral : ChipState::Info } }, icons::Rules);
			if (ids.empty())
				TextDisabledWrapped("None yet. Add rules of kind \"pr\" to the team's .redsquirrel/rules.json: commit format, a linked work item, tests "
					"with the sources, the branch name, what the diff must not add (docs/rules/Guidelines.md).");
			for (const std::string& id : ids)
			{
				const Rule* rule = rules.Find(id);
				if (rule == nullptr)
					continue;
				ImGui::PushID(id.c_str());
				ImGui::TextColored(ToVec4(theme.Get(Tone(rule->severity))), ICON_FA_CIRCLE);
				ImGui::SameLine();
				ImGui::PushTextWrapPos(0.0f);   // a long title wraps inside the card, under its first line
				ImGui::TextUnformatted(rule->title.c_str());
				ImGui::PopTextWrapPos();
				ImGui::Indent(theme.metrics.Scaled(20.0f));
				ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", (rule->check.empty() ? rule->id : rule->check).c_str());
				ImGui::Unindent(theme.metrics.Scaled(20.0f));
				if (!rule->citation.Empty())
				{
					ImGui::Indent(theme.metrics.Scaled(20.0f));
					CitationLink(theme, rule->citation, "rule");
					ImGui::Unindent(theme.metrics.Scaled(20.0f));
				}
				ImGui::PopID();
			}
			for (const std::string& note : rules.notes)
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", note.c_str());
			EndSectionCard();
		}
		ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
		ImGui::SameLine(0.0f, theme.metrics.Scaled(18.0f));
		if (!ImGui::BeginChild("##prCheckMain", ImVec2(0.0f, 0.0f)))
		{
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
			return;
		}
		if (prShown == nullptr)
		{
			if (!prNotice.empty())
				TextDisabledWrapped("%s", prNotice.c_str());
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
			return;
		}
		if (!prShown->error.empty())
		{
			InfoBanner(theme, ChipState::Bad, prShown->error.c_str());
			ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
			return;
		}
		const StaticRun& run = prShown->run;
		int errors = 0;
		for (const StaticFinding& finding : run.findings)
			errors += FindingSeverity(finding) == "error" ? 1 : 0;
		BeginSectionCard(theme, "##prExportCard", "Export", {}, icons::File);
		const std::pair<const char*, const char*> formats[] = { { "Markdown##prExportMd", "md" }, { "SARIF##prExportSarif", "sarif" }, { "JSON##prExportJson", "json" } };
		bool firstFormat = true;
		for (const auto& [label, format] : formats)
		{
			if (!firstFormat)
				ImGui::SameLine();
			firstFormat = false;
			if (SecondaryButton(theme, label))
				ExportPrCheck(format);
		}
		if (!prNotice.empty())
			TextDisabledWrapped("%s", prNotice.c_str());
		for (const std::string& note : prShown->notes)
			TextDisabledWrapped(ICON_FA_CIRCLE_INFO "  %s", note.c_str());
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##prFindingsCard", "Findings", { HeaderChip{ std::to_string(run.findings.size()), run.findings.empty() ? ChipState::Ok : errors > 0 ? ChipState::Bad : ChipState::Warn } }, icons::Bug);
		if (run.findings.empty())
			EmptyState(theme, icons::Ok, run.checks.empty() ? "No pull request rules ran." : "Nothing found: the commits follow the rules.");
		for (std::size_t index = 0; index < run.findings.size(); ++index)
		{
			const StaticFinding& finding = run.findings[index];
			ImGui::PushID(static_cast<int>(index));
			ImGui::TextColored(ToVec4(theme.Get(Tone(FindingSeverity(finding)))), ICON_FA_CIRCLE);
			ImGui::SameLine();
			if (!finding.path.empty())
			{
				if (WhereButton(finding.path, finding.line) && openFile)
					openFile(finding.path, finding.line);
				ImGui::SameLine();
			}
			else if (!finding.symbol.empty())
			{
				ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", finding.symbol.c_str());
				ImGui::SameLine();
			}
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", CheckName(run, finding.check).c_str());
			ImGui::SameLine();
			ImGui::TextUnformatted(finding.message.c_str());
			if (!finding.citation.Empty())
			{
				ImGui::SameLine();
				CitationLink(theme, finding.citation, std::to_string(index));
			}
			if (!finding.path.empty())
			{
				ImGui::SameLine();
				CopyToAgentButton(theme, "##prFindingAgent", "prfinding|" + AgentFindingKey(finding) + "|" + run.started,
					[&run, &finding] { return FindingAgentArguments(run, finding); }, true);
			}
			ImGui::PopID();
		}
		EndSectionCard();
		ImGui::Dummy(ImVec2(0.0f, 1.0f));
		ImGui::EndChild();
	}
}
