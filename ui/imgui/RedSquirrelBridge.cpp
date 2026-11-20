#include "RedSquirrelBridge.h"
#include "RedSquirrelThreads.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

#include "RedSquirrelAppSettings.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelAtlasWriter.h"
#include "RedSquirrelDescriber.h"
#include "RedSquirrelFileMap.h"
#include "RedSquirrelFolderSummary.h"
#include "RedSquirrelSequence.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelFileRules.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProvider.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelProviderConfig.h"
#include "RedSquirrelAdoSync.h"
#include "RedSquirrelChangeSet.h"
#ifdef REDSQUIRREL_WITH_TESTBENCH
#include "RedSquirrelTestCommands.h"
#endif
#include "RedSquirrelReview.h"
#include "RedSquirrelReviewBrief.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelSolution.h"
#include "RedSquirrelSyntaxSpans.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel {

namespace {

constexpr std::uintmax_t kMaxViewBytes = 4'000'000;   // larger files open truncated
constexpr int kMaxViewLines = 50'000;

Event Answer(EventType type, Json payload, std::string ctxRepo = {}, std::string ctxStr = {}) {
    Event event;
    event.type = type;
    event.ok = true;
    event.payload = std::move(payload);
    event.ctxRepo = std::move(ctxRepo);
    event.ctxStr = std::move(ctxStr);
    return event;
}

Event Failure(EventType type, std::string error, std::string ctxRepo = {}, std::string ctxStr = {}) {
    Event event;
    event.type = type;
    event.ok = false;
    event.error = std::move(error);
    event.ctxRepo = std::move(ctxRepo);
    event.ctxStr = std::move(ctxStr);
    return event;
}

Json RepositoryRow(const RepositoryRecord& repository) {
    return { { "id", repository.id }, { "name", repository.name }, { "root_path", repository.rootPath },
        { "last_indexed_at", repository.lastIndexedAt },
        // The counts are kept on the row (counting 50 000 symbols made the first list take 12 s on a cold database).
        { "files", static_cast<int>(std::max<std::int64_t>(0, repository.fileCount)) },
        { "symbols", static_cast<int>(std::max<std::int64_t>(0, repository.symbolCount)) } };
}

Json IndexStateRow(const IndexState& state) {
    Json run = Json::object();
    if (state.running) {
        run = { { "files_parsed", state.progress.done }, { "files_total", state.progress.total },
            { "stage", state.progress.stage }, { "error", "" } };
    } else if (state.lastRun) {
        run = { { "files_parsed", state.lastRun->filesParsed }, { "files_total", state.lastRun->filesTotal },
            { "status", IndexStatusName(state.lastRun->status) }, { "error", state.lastRun->error } };
    }
    return { { "running", state.running }, { "run", run } };
}

Json AtlasRows(const std::vector<AtlasSymbol>& symbols, const char* countKey) {
    Json rows = Json::array();
    for (const AtlasSymbol& symbol : symbols)
        rows.push_back({ { "name", symbol.name }, { "rel_path", symbol.relPath }, { "line", symbol.line }, { countKey, symbol.count } });
    return rows;
}

Json AtlasJson(const Atlas& atlas) {
    Json modules = Json::array();
    for (const AtlasModule& module : atlas.modules) {
        Json includes = Json::object();
        for (const auto& [target, count] : module.includes)
            includes[target] = count;
        modules.push_back({ { "name", module.name }, { "files", module.files }, { "symbols", module.symbols },
            { "classes", module.classes }, { "includes", includes } });
    }
    return { { "modules", modules }, { "most_called", AtlasRows(atlas.mostCalled, "count") },
        { "most_calling", AtlasRows(atlas.mostCalling, "count") }, { "hierarchies", AtlasRows(atlas.hierarchies, "derived") },
        { "entry_points", AtlasRows(atlas.entryPoints, "count") } };
}

// The branch HEAD points at, read from .git; empty for a detached HEAD or no repository.
std::optional<RepositoryRecord> Repository(const std::string& repoId) {
    return RSCore::Instance().Repositories().Get(repoId);
}

// The repository a conversation belongs to.
std::string RepositoryOfConversation(const std::string& conversationId) {
    const std::optional<ConversationRecord> conversation = RSCore::Instance().Conversations().Get(conversationId);
    return conversation ? conversation->repositoryId : std::string();
}

Json PinRows(const std::string& conversationId) {
    Statement rows = RSCore::Instance().GetDatabase().ForThisThread().Prepare(
        "SELECT f.rel_path FROM pinned_context p JOIN files f ON f.id = p.file_id WHERE p.conversation_id = ? ORDER BY p.added_at");
    rows.Bind(1, conversationId);
    Json pins = Json::array();
    while (rows.Step())
        pins.push_back({ { "rel_path", rows.Text(0) } });
    return pins;
}

Json WorkingSetRows(const std::string& conversationId) {
    Json rows = Json::array();
    for (const WorkingSetEntry& entry : RSCore::Instance().WorkingSet().List(conversationId))
        rows.push_back({ { "rel_path", entry.relPath }, { "source", entry.use == FileUse::Edited ? "edited" : "read" } });
    return rows;
}

}  // namespace

RedSquirrelBridge::RedSquirrelBridge(const CoreSettings& settings, StartMode mode) {
    // Built on the UI thread: its database waits stay short, so a frame shows "busy" instead of hanging on a long write.
    SetBusyBudgetForThisThread(std::chrono::milliseconds(2000));
    // The UserData files (settings, sessions, marks) are read and their schemas written beside the core's start.
    if (!UserDataStore::Instance().IsOpen())
        user_data_open_ = std::async(std::launch::async, [] {
            SetThreadRoleName("user data open");
            UserDataStore::Instance().Open(UserDataFolder());
        });
    if (mode == StartMode::Background)
        core_start_ = std::async(std::launch::async, [this, settings] {
            SetThreadRoleName("core start");
            StartCore(settings);
        });
    else
        StartCore(settings);
    worker_ = std::jthread([this](std::stop_token stop) { WorkerLoop(stop, Lane::Main); });
    quick_worker_ = std::jthread([this](std::stop_token stop) { WorkerLoop(stop, Lane::Quick); });
    view_worker_ = std::jthread([this](std::stop_token stop) { WorkerLoop(stop, Lane::View); });
}

void RedSquirrelBridge::StartCore(const CoreSettings& settings) {
    try {
        if (!RSCore::Instance().IsRunning())
            RSCore::Instance().Start(settings);
        if (RSCore::Instance().IsRunning())
            ApplyScriptSettings(RSCore::Instance().AppConfig());   // Allow scripts is off unless a person turned it on
    } catch (const std::exception& problem) {
        startup_error_ = std::string("RedSquirrel's core could not start: ") + problem.what();
    }
    // The settings store reads a key from the database the first time it is asked, and the UI asks for dozens on its
    // first frames: read them here, on a thread of their own, so Draw finds them in memory.
    if (RSCore::Instance().IsRunning()) {
        settings_warmup_ = std::jthread([](std::stop_token stop) {
            SetThreadRoleName("settings warm-up");
            static const char* const keys[] = { "model_mode", "model_slot", "layout_built_for", "show_model_flows", "show_labs", "chat_layout", "companion",
                "ask_at_start", "ask_context_panel", "index_at_start", "git_auto_fetch", "local_model", "log_detail", "apply_mode", "providers",
                "quick_model", "strong_model", "mcp_enabled", "allow_scripts", "apace_program", "review_on_switch", "review_source", "screenshot_copy", "atlas_refresh",
                "ado_sync", "ado_team", "ado_organisation", "ado_project", "ado_replay_folder", "github_repository", "workspace_folder",
                "wiki_folder", "wiki_guidelines", "activity_history", "agent_api", "agent_build_timeout_seconds", "agent_task_mode_default",
                "agent_test_timeout_seconds", "brief_asks_page", "nightly_enabled", "nightly_repo", "nightly_time", "nightly_days",
                "nightly_steps", "nightly_tier", "nightly_since", "nightly_build_mode", "nightly_build_command", "nightly_gtest_filter" };
            for (const char* key : keys) {
                if (stop.stop_requested())
                    return;
                try {
                    RSCore::Instance().AppConfig().Get(key);
                } catch (const std::exception&) {
                }
            }
        });
    }
    {
        const std::scoped_lock lock(ready_mutex_);
        core_ready_.store(true, std::memory_order_release);
    }
    ready_changed_.notify_all();
}

void RedSquirrelBridge::WaitForCore(std::stop_token stop) {
    std::unique_lock<std::mutex> lock(ready_mutex_);
    ready_changed_.wait(lock, stop, [this] { return core_ready_.load(std::memory_order_acquire); });
}

void RedSquirrelBridge::WaitForUserData() {
    if (user_data_open_.valid())
        user_data_open_.get();
}

RedSquirrelBridge::~RedSquirrelBridge() {
    worker_.request_stop();
    quick_worker_.request_stop();
    view_worker_.request_stop();
    ready_changed_.notify_all();
    if (core_start_.valid())
        core_start_.wait();   // the core start cannot be cut short; it ends with the migrations it is in
    if (user_data_open_.valid())
        user_data_open_.wait();
    settings_warmup_.request_stop();
    if (settings_warmup_.joinable())
        settings_warmup_.join();
    worker_.request_stop();
    quick_worker_.request_stop();
    view_worker_.request_stop();
    job_ready_.notify_all();
    if (worker_.joinable())
        worker_.join();
    if (quick_worker_.joinable())
        quick_worker_.join();
    if (view_worker_.joinable())
        view_worker_.join();
    session_.Close();   // stops the chat's runs while the core still runs
    if (RSCore::Instance().IsRunning())
        RSCore::Instance().Stop();
}

std::vector<Event> RedSquirrelBridge::PollEvents() {
    std::vector<Event> taken;
    {
        const std::scoped_lock lock(event_mutex_);
        taken.swap(events_);
    }
    const std::scoped_lock lock(late_events_->mutex);
    for (Event& event : late_events_->events)
        taken.push_back(std::move(event));
    late_events_->events.clear();
    return taken;
}

void RedSquirrelBridge::PushEvent(Event event) {
    const std::scoped_lock lock(event_mutex_);
    events_.push_back(std::move(event));
}

void RedSquirrelBridge::Enqueue(Job job, Lane lane) {
    if (!StartupError().empty())
        return;   // nothing can answer; the window shows the startup error
    in_flight_.fetch_add(1, std::memory_order_relaxed);
    {
        const std::scoped_lock lock(job_mutex_);
        (lane == Lane::Quick ? quick_jobs_ : lane == Lane::View ? view_jobs_ : jobs_).push_back(std::move(job));
    }
    job_ready_.notify_all();   // both lanes wait on it; the other one goes back to sleep
}

void RedSquirrelBridge::WorkerLoop(std::stop_token stop, Lane lane) {
    std::deque<Job>& queue = lane == Lane::Quick ? quick_jobs_ : lane == Lane::View ? view_jobs_ : jobs_;
    WaitForCore(stop);   // requests made while the core starts wait here
    if (stop.stop_requested())
        return;
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(job_mutex_);
            if (!job_ready_.wait(lock, stop, [&queue] { return !queue.empty(); }))
                return;   // stopped
            job = std::move(queue.front());
            queue.pop_front();
        }
        if (!startup_error_.empty()) {
            in_flight_.fetch_sub(1, std::memory_order_relaxed);   // the core did not start: nothing can answer (as Enqueue refuses)
            continue;
        }
        Event event;
        const auto started = std::chrono::steady_clock::now();
        try {
            event = job();
        } catch (const std::exception& problem) {
            Log(LogLevel::Error, std::string("A request failed: ") + problem.what());
            event = Failure(EventType::Health, problem.what());
        }
        // A slow answer is named in the log: which request, for what, and how long it took.
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        if (seconds > 0.5)
            Log(LogLevel::Warning, "Slow request " + std::to_string(static_cast<int>(event.type)) + " (" + event.ctxStr + ") took "
                + std::to_string(seconds).substr(0, 5) + " s");
        PushEvent(std::move(event));
        in_flight_.fetch_sub(1, std::memory_order_relaxed);
    }
}

void RedSquirrelBridge::GetHealth() {
    Enqueue([] { return Answer(EventType::Health, { { "status", "ok" }, { "core", "RSCore" } }); });
}

void RedSquirrelBridge::OpenRepository(const std::string& rootPath, const std::string& name) {
    Enqueue([rootPath, name] {
        std::error_code error;
        const std::filesystem::path root = std::filesystem::weakly_canonical(FromUtf8(rootPath), error);
        if (error || !std::filesystem::is_directory(root, error))
            return Failure(EventType::OpenRepository, "Not a folder: " + rootPath);
        const RepositoryRecord repository = RSCore::Instance().Repositories().Upsert(
            name.empty() ? ToUtf8(root.filename()) : name, ToUtf8(root));
        return Answer(EventType::OpenRepository, RepositoryRow(repository), repository.id);
    }, Lane::Quick);
}

void RedSquirrelBridge::ListRepositories() {
    Enqueue([this] {
        Json rows = Json::array();
        std::vector<std::string> uncounted;
        for (const RepositoryRecord& repository : RSCore::Instance().Repositories().List()) {
            rows.push_back(RepositoryRow(repository));
            if (repository.fileCount < 0 || repository.symbolCount < 0)
                uncounted.push_back(repository.id);
        }
        if (!uncounted.empty()) {
            // An older database has no counts yet: answer now with zeros, count in the other lane, answer again.
            Enqueue([uncounted] {
                // A repository that is being indexed is counted when its run ends (MarkIndexed): counting now would wait for the
                // run's write lock and hold up every other request of this lane (git, history, replay).
                for (const std::string& id : uncounted)
                    if (!RSCore::Instance().Indexing().Snapshot(id).running)
                        RSCore::Instance().Repositories().RefreshCounts(id);
                Json counted = Json::array();
                for (const RepositoryRecord& repository : RSCore::Instance().Repositories().List())
                    counted.push_back(RepositoryRow(repository));
                return Answer(EventType::ListRepositories, counted);
            }, Lane::Main);
        }
        // ctxStr "provisional": the counts are zeros for rows not counted yet, and the answer of the other lane may come first.
        return Answer(EventType::ListRepositories, rows, {}, uncounted.empty() ? std::string() : std::string("provisional"));
    }, Lane::Quick);
}

void RedSquirrelBridge::CancelIndex(const std::string& repoId) {
    RSCore::Instance().Indexing().Cancel(repoId);
}

void RedSquirrelBridge::RemoveRepository(const std::string& repoId) {
    Enqueue([repoId] {
        RSCore::Instance().Indexing().Cancel(repoId);
        RSCore::Instance().Repositories().Remove(repoId);
        Json rows = Json::array();
        for (const RepositoryRecord& repository : RSCore::Instance().Repositories().List())
            rows.push_back(RepositoryRow(repository));
        return Answer(EventType::ListRepositories, rows);
    }, Lane::Quick);
}

void RedSquirrelBridge::StartIndex(const std::string& repoId, bool full) {
    Enqueue([repoId, full] {
        RSCore::Instance().Indexing().Start(repoId, full);   // false when one already runs: that is fine
        return Answer(EventType::StartIndex, IndexStateRow(RSCore::Instance().Indexing().Snapshot(repoId)), repoId);
    }, Lane::Quick);
}

void RedSquirrelBridge::StartIndexAll(const std::vector<std::string>& repoIds) {
    if (repoIds.empty())
        return;
    Enqueue([repoIds] {
        RSCore::Instance().Indexing().StartAll(repoIds);
        return Answer(EventType::StartIndex, IndexStateRow(RSCore::Instance().Indexing().Snapshot(repoIds.front())), repoIds.front());
    }, Lane::Quick);
}

IndexState RedSquirrelBridge::IndexSnapshot(const std::string& repoId) const {
    if (repoId.empty() || !StartupError().empty() || !RSCore::Instance().IsRunning())
        return {};
    return RSCore::Instance().Indexing().Snapshot(repoId);
}

void RedSquirrelBridge::GetIndexStatus(const std::string& repoId) {
    Enqueue([repoId] { return Answer(EventType::IndexStatus, IndexStateRow(RSCore::Instance().Indexing().State(repoId)), repoId); }, Lane::Quick);
}

void RedSquirrelBridge::ListFiles(const std::string& repoId, const std::string& prefix, int limit) {
    Enqueue([repoId, prefix, limit] {
        Json rows = Json::array();
        for (const FileRecord& file : RSCore::Instance().Files().List(repoId, prefix, limit))
            rows.push_back({ { "rel_path", file.relPath } });
        return Answer(EventType::FileList, rows, repoId);
    }, Lane::Quick);
}

void RedSquirrelBridge::GetSolution(const std::string& repoId) {
    Enqueue([repoId] {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::Solution, "Unknown repository", repoId);
        std::set<std::string> indexed;
        for (const FileRecord& file : RSCore::Instance().Files().List(repoId, "", 1000000))
            indexed.insert(file.relPath);
        std::set<std::string> listed;
        Json solutions = Json::array();
        for (const Solution& solution : ReadSolutions(FromUtf8(repository->rootPath))) {
            Json projects = Json::array();
            for (const SolutionProject& project : solution.projects) {
                Json files = Json::array();
                for (const SolutionFile& file : project.files) {
                    files.push_back({ { "rel_path", file.relPath }, { "filter", file.filter }, { "indexed", indexed.count(file.relPath) > 0 } });
                    listed.insert(file.relPath);
                }
                projects.push_back({ { "name", project.name }, { "rel_path", project.relPath }, { "solution_folder", project.solutionFolder },
                    { "files", files }, { "error", project.error } });
            }
            solutions.push_back({ { "name", solution.name }, { "rel_path", solution.relPath }, { "projects", projects } });
        }
        Json loose = Json::array();   // indexed files no project lists
        for (const std::string& relPath : indexed)
            if (!listed.count(relPath))
                loose.push_back(relPath);
        return Answer(EventType::Solution, { { "solutions", solutions }, { "loose", loose } }, repoId);
    }, Lane::Quick);
}

void RedSquirrelBridge::GetGitStatus(const std::string& repoId) {
    Enqueue([repoId] {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::GitStatus, "Unknown repository", repoId);
        const GitWorkspace workspace(FromUtf8(repository->rootPath));
        if (!workspace.IsRepository())
            return Answer(EventType::GitStatus, { { "branch", "" }, { "uncommitted", 0 } }, repoId);
        return Answer(EventType::GitStatus,
            { { "branch", workspace.CurrentBranch() }, { "uncommitted", static_cast<int>(workspace.Uncommitted().size()) } }, repoId);
    }, Lane::Quick);
}

void RedSquirrelBridge::ViewFile(const std::string& repoId, const std::string& relPath) {
    // The opened file has a lane of its own and answers twice. First the code text, read from the disk with no database
    // (ctxInt 1), then the summary from the last saved index (ctxInt 2). A newer ViewFile makes the older one's second
    // answer a cheap "skipped": the person is already looking at another file. Whatever goes wrong, the answer is a
    // ViewFile event: the code panel never waits on "Loading..." for good.
    const std::uint64_t generation = view_generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
    Enqueue([this, repoId, relPath, generation]() -> Event {
      bool textSent = false;
      const auto answerLate = [&](Event event) {
        event.ctxInt = 2;
        return event;
      };
      try {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::ViewFile, "Unknown repository", repoId, relPath);
        const std::optional<std::filesystem::path> file = InsideRoot(FromUtf8(repository->rootPath), relPath);
        if (!file)
            return Failure(EventType::ViewFile, "That file is outside the repository", repoId, relPath);
        // A folder is not read: it gets its own summary (files, classes, sub-folders); the view adds the findings.
        if (IsRepositoryFolder(FromUtf8(repository->rootPath), relPath))
            return Answer(EventType::ViewFile, { { "folder", FolderSummaryToJson(ReadFolderSummary(RSCore::Instance().GetDatabase(), repoId,
                FromUtf8(repository->rootPath), relPath)) } }, repoId, relPath);
        std::ifstream stream(*file, std::ios::binary);
        if (!stream)
            return Failure(EventType::ViewFile, "Could not read " + relPath, repoId, relPath);
        std::string text(kMaxViewBytes + 1, '\0');
        stream.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(stream.gcount()));
        bool truncated = text.size() > kMaxViewBytes;
        if (truncated)
            text.resize(kMaxViewBytes);
        int lines = 0;
        for (std::size_t index = 0; index < text.size(); ++index) {
            if (text[index] == '\n' && ++lines == kMaxViewLines) {
                text.resize(index + 1);
                truncated = true;
                break;
            }
        }

        Json spans = Json::array();
        const Language language = LanguageFor(relPath);
        if (language == Language::Cpp || language == Language::C || language == Language::Header) {
            for (const std::vector<SyntaxSpan>& line : CppSyntaxSpans(text)) {
                Json row = Json::array();
                for (const SyntaxSpan& span : line)
                    row.push_back(Json::array({ span.begin, span.end, span.kind }));
                spans.push_back(std::move(row));
            }
        }
        // The first answer: the code, at once and without the database.
        Event codeAnswer = Answer(EventType::ViewFile, { { "text", text }, { "spans", spans }, { "truncated", truncated } }, repoId, relPath);
        codeAnswer.ctxInt = 1;
        PushEvent(std::move(codeAnswer));
        textSent = true;

        const auto superseded = [&] { return (view_generation_.load(std::memory_order_acquire) != generation); };
        const auto skipped = [&] { return answerLate(Answer(EventType::ViewFile, { { "skipped", true } }, repoId, relPath)); };
        if (superseded())
            return skipped();
        // Each class, function and data member with one line on what it does, made from the code alone (works offline).
        // A failure here still shows the file: the summary is left empty and the reason goes to the log. These reads each
        // run to their end and hold nothing between them, so the index writer never waits on this thread.
        Json outline = Json::array();
        RSCore& core = RSCore::Instance();
        const double minConfidence = core.Settings().retrieval.minEdgeConfidence;
        std::vector<SymbolDescription> described;
        try {
            described = DescribeFile(core.GetDatabase(), repoId, FromUtf8(repository->rootPath), relPath, minConfidence);
        } catch (const std::exception& problem) {
            Log(LogLevel::Warning, "Describing " + relPath + " failed: " + problem.what());
        }
        for (const SymbolDescription& symbol : described)
            outline.push_back({ { "name", symbol.qualifiedName }, { "kind", symbol.kind }, { "start_line", symbol.startLine },
                { "end_line", symbol.endLine }, { "description", symbol.text }, { "source", symbol.source },
                { "small", symbol.small } });
        if (superseded())
            return skipped();
        // The lines that hand work to another thread or wake one: worth a note next to the code.
        Json threads = Json::array();
        {
            Statement handOvers = core.GetDatabase().ForThisThread().Prepare("SELECT e.line, callee.qualified_name, e.resolution FROM files f "
                "CROSS JOIN graph_edges e ON e.file_id = f.id JOIN symbols callee ON callee.id = e.dst_id WHERE f.repo_id = ?1 AND f.rel_path = ?2 "
                "AND e.type = 'CALLS' AND e.resolution IN ('hands_over', 'wakes') GROUP BY e.line, callee.qualified_name ORDER BY e.line LIMIT 50");
            handOvers.Bind(1, repoId).Bind(2, relPath);
            while (handOvers.Step())
                threads.push_back({ { "line", handOvers.Int(0) }, { "target", handOvers.Text(1) }, { "kind", handOvers.Text(2) } });
        }
        if (superseded())
            return skipped();
        // The file read for a person: its functions by role, and (from its Atlas page) who uses it and what it uses.
        Json map = Json::object();
        Json page = Json::object();
        try {
            map = FileMapToJson(BuildFileMap(core.GetDatabase(), repoId, FromUtf8(repository->rootPath), relPath, minConfidence, described));
            if (!superseded())
                page = AtlasPageToJson(redsquirrel::ReadAtlasPage(core.GetDatabase(), repoId, FromUtf8(repository->rootPath), "file", relPath,
                    minConfidence));
        } catch (const std::exception& problem) {
            Log(LogLevel::Warning, "The summary of " + relPath + " failed: " + problem.what());
        }
        return answerLate(Answer(EventType::ViewFile, { { "outline", outline }, { "threads", threads }, { "map", map }, { "page", page } },
            repoId, relPath));
      } catch (const std::exception& problem) {
        Log(LogLevel::Error, "Opening " + relPath + " failed: " + problem.what());
        Event failure = Failure(EventType::ViewFile, std::string("Could not open it: ") + problem.what(), repoId, relPath);
        if (textSent)
            failure.ctxInt = 2;   // the code is shown; only its summary failed
        return failure;
      }
    }, Lane::View);
}

void RedSquirrelBridge::Undo(const std::string& repoId) {
    Enqueue([this, repoId] {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::Undo, "Unknown repository", repoId);
        GitWorkspace workspace(FromUtf8(repository->rootPath));
        const AppliedChange undone = workspace.Undo();
        if (!undone.error.empty())
            return Failure(EventType::Undo, undone.error, repoId);
        undone_[repoId].push_back(undone.commit);   // worker thread only
        return Answer(EventType::Undo, { { "summary", undone.message }, { "branch", undone.branch }, { "commit", undone.commit } }, repoId);
    });
}

void RedSquirrelBridge::Redo(const std::string& repoId) {
    Enqueue([this, repoId] {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::Redo, "Unknown repository", repoId);
        std::vector<std::string>& undone = undone_[repoId];
        if (undone.empty())
            return Failure(EventType::Redo, "Nothing undone to bring back", repoId);
        GitWorkspace workspace(FromUtf8(repository->rootPath));
        const AppliedChange redone = workspace.Redo(undone.back());
        if (!redone.error.empty())
        {
            undone.clear();   // the branch moved on; older undos no longer fit
            return Failure(EventType::Redo, redone.error, repoId);
        }
        undone.pop_back();
        return Answer(EventType::Redo, { { "summary", redone.message }, { "branch", redone.branch }, { "commit", redone.commit } }, repoId);
    });
}

void RedSquirrelBridge::Explain(const std::string& repoId, const std::string& kind, const std::string& target, int depth,
    const std::string& requester) {
    Enqueue([repoId, kind, target, depth, requester] {
        RSCore& core = RSCore::Instance();
        const double minConfidence = core.Settings().retrieval.minEdgeConfidence;
        GraphQueries graph(core.GetDatabase(), minConfidence);
        ExplainLimits limits;
        limits.depth = depth;
        const ExplainView view = MakeExplainView(core.GetDatabase(), graph, repoId, kind, target, limits, minConfidence);
        Event answer = view.error.empty() ? Answer(EventType::Explain, ExplainToJson(view), repoId, kind)
                                          : Failure(EventType::Explain, view.error, repoId, kind);
        if (view.error.empty())
            answer.payload["mermaid"] = ExplainToMermaid(view);
        answer.text = requester;
        return answer;
    });
}

void RedSquirrelBridge::ReadAtlasPage(const std::string& repoId, const std::string& kind, const std::string& name, const std::string& sessionId) {
    std::shared_ptr<const SessionOverlay> overlay = sessionId.empty() ? nullptr : session_atlases_->Get(sessionId);
    Enqueue([repoId, kind, name, sessionId, overlay] {
        RSCore& core = RSCore::Instance();
        const std::optional<RepositoryRecord> repository = core.Repositories().Get(repoId);
        if (!repository)
            return Failure(EventType::AtlasPage, "Unknown repository", repoId, kind + "\n" + name);
        AtlasPage page = redsquirrel::ReadAtlasPage(core.GetDatabase(), repoId, FromUtf8(repository->rootPath), kind, name,
            core.Settings().retrieval.minEdgeConfidence);
        const bool own = overlay && overlay->repositoryId == repoId && overlay->Owns(kind, name);
        if (own)
            page = SessionPage(page, *overlay, kind, name);   // the global page's frame with the session's facts on top
        Event answer = Answer(EventType::AtlasPage, AtlasPageToJson(page), repoId, kind + "\n" + name);
        answer.text = own ? sessionId : std::string();
        if (own)
            answer.payload["session_head"] = overlay->headCommit;   // the UI drops it when the session moved on meanwhile
        return answer;
    });
}

void RedSquirrelBridge::PrepareSessionAtlas(const std::string& repoId, const std::string& sessionId, const std::string& base,
    const std::string& head) {
    if (!StartupError().empty() || sessionId.empty() || head.empty())
        return;
    const std::weak_ptr<LateEvents> sink = late_events_;
    const std::shared_ptr<SessionAtlasCache> cache = session_atlases_;
    TaskHub::Instance().Submit("Session Atlas " + head, TaskKind::Atlas, [repoId, sessionId, base, head, sink, cache](TaskContext& context) {
        Event answer;
        answer.type = EventType::SessionAtlas;
        answer.ctxRepo = repoId;
        answer.ctxStr = sessionId;
        // Held while the job reads the stores: RSCore::Stop waits for it, and once Stop began none is given.
        const CoreUse hold = RSCore::Instance().Use();
        const std::optional<RepositoryRecord> repository = hold ? Repository(repoId) : std::nullopt;
        if (!repository) {
            answer.error = hold ? "Unknown repository" : "Stopping";
        } else {
            context.Message("Reading the files " + head + " changed");
            const std::shared_ptr<const SessionOverlay> previous = cache->Get(sessionId);
            auto overlay = std::make_shared<SessionOverlay>(BuildSessionOverlay(FromUtf8(repository->rootPath), sessionId, repoId, base, head,
                previous && previous->repositoryId == repoId ? previous.get() : nullptr, hold.StopFlag()));
            answer.ok = overlay->error.empty();
            answer.error = overlay->error;
            Json files = Json::array();
            Json rebuilt = Json::array();
            for (const auto& [path, file] : overlay->files) {
                files.push_back(path);
                if (!previous || !previous->files.count(path) || previous->files.at(path).headBlob != file.headBlob)
                    rebuilt.push_back(path);
            }
            answer.payload = { { "files", files }, { "symbols", overlay->symbols }, { "rebuilt", rebuilt }, { "read", overlay->rebuilt },
                { "reused", overlay->reused }, { "head", overlay->head }, { "head_commit", overlay->headCommit },
                { "merge_base", overlay->mergeBase }, { "warning", overlay->warning } };
            if (!overlay->warning.empty())
                Log(LogLevel::Warning, "Session Atlas " + head + ": " + overlay->warning);
            context.Progress(static_cast<int>(overlay->files.size()), static_cast<int>(overlay->files.size()),
                std::to_string(overlay->rebuilt) + " read, " + std::to_string(overlay->reused) + " carried over");
            if (answer.ok)
                cache->Put(std::move(overlay));
        }
        if (const std::shared_ptr<LateEvents> open = sink.lock()) {
            const std::scoped_lock lock(open->mutex);
            open->events.push_back(std::move(answer));
        }
    },
    SubmitOptions{ TaskLane::Background, std::string(), 0.0 });
}

void RedSquirrelBridge::WriteAtlas(const std::string& repoId, const std::string& scope) {
    const std::shared_ptr<const ChatProvider> provider = session_.WriterProvider();   // read on the UI thread
    Enqueue([repoId, scope, provider] {
        RSCore& core = RSCore::Instance();
        const std::optional<RepositoryRecord> repository = core.Repositories().Get(repoId);
        if (!repository)
            return Failure(EventType::AtlasWrite, "Unknown repository", repoId, scope);
        AtlasWrittenStore store;
        store.Load(AtlasWrittenFile(repoId));
        const bool whole = scope == "repository";
        const AtlasPage page = redsquirrel::ReadAtlasPage(core.GetDatabase(), repoId, FromUtf8(repository->rootPath),
            whole ? "overview" : "file", whole ? std::string() : scope, core.Settings().retrieval.minEdgeConfidence);
        const std::vector<AtlasSlot> slots = whole ? AtlasRepositorySlots(page) : AtlasFileSlots(page);
        auto modelError = std::make_shared<std::string>();
        AtlasCompleter complete;
        if (provider)
            complete = [provider, modelError](const std::string& system, const std::string& request, int maxTokens) -> std::optional<std::string> {
                ChatRequest chatRequest;
                chatRequest.system = system;
                chatRequest.messages.push_back({ ChatRole::User, request, {}, {}, false });
                chatRequest.maxTokens = maxTokens;
                chatRequest.temperature = 0.2;
                const ModelTurn turn = provider->Complete(chatRequest);
                if (!turn.error.empty() || turn.text.empty()) {
                    *modelError = turn.error;
                    return std::nullopt;
                }
                return turn.text;
            };
        const std::int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        AtlasWriteResult result = provider ? WriteAtlasSlots(slots, complete, provider->Settings().name, store, now) : AtlasWriteResult{};
        if (!modelError->empty())
            result.error = *modelError;   // the provider's own reason reads better than "no answer"
        if (whole)
            store.SetAsked(true);
        if (result.written > 0 || whole)
            store.Save();
        if (!result.error.empty())
            Log(LogLevel::Warning, "Writing the Atlas (" + scope + ") failed: " + result.error);
        Json payload = store.ToJson();
        payload["written"] = result.written;
        payload["askedModel"] = result.asked;
        payload["error"] = result.error;
        return Answer(EventType::AtlasWrite, payload, repoId, scope);
    });
}

std::filesystem::path AtlasWrittenFile(const std::string& repoId) {
    return AtlasWrittenFileIn(DefaultDataFolder(), repoId);
}

void RedSquirrelBridge::BuildReviewData(const std::string& repoId, const std::string& base, const std::string& head, const std::string& cachedBaseTip,
                                        const std::string& cachedHeadTip) {
    // The Azure DevOps copy as it is now (a shared, read-only snapshot), so the worker never touches the sync.
    ado::AdoSync* adoSync = session_.Ado();
    std::shared_ptr<const ado::AdoSnapshot> adoCopy = adoSync != nullptr ? adoSync->Snapshot() : nullptr;
    Enqueue([repoId, base, head, adoCopy, cachedBaseTip, cachedHeadTip] {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::ReviewData, "Unknown repository", repoId, head);
        if (!cachedBaseTip.empty() || !cachedHeadTip.empty()) {
            const ReviewTips tips = CurrentReviewTips(FromUtf8(repository->rootPath), base, head.empty() ? "HEAD" : head);
            if (tips.baseTip == cachedBaseTip && tips.headTip == cachedHeadTip)
                return Answer(EventType::ReviewData, { { "unchanged", true } }, repoId, head);
        }
        GraphQueries graph(RSCore::Instance().GetDatabase(), RSCore::Instance().Settings().retrieval.minEdgeConfidence);
        ReviewReport report = BuildReview(graph, repoId, FromUtf8(repository->rootPath), base, 8, head.empty() ? "HEAD" : head);
        report.about = RepositoryAbout(RSCore::Instance().GetDatabase(), repoId, FromUtf8(repository->rootPath));
        if (!report.error.empty())
            return Failure(EventType::ReviewData, report.error, repoId, head);
        ChangeSetOptions changeOptions;
        changeOptions.minConfidence = RSCore::Instance().Settings().retrieval.minEdgeConfidence;
        const ChangeSet changeSet = BuildChangeSet(RSCore::Instance().GetDatabase(), repoId, FromUtf8(repository->rootPath), report.base,
                                                   head.empty() ? "HEAD" : head, changeOptions);
        report.changeSet = ChangeSetSection(changeSet, 24000);
        if (adoCopy)
            if (const ado::MergeView* pullRequest = adoCopy->ForBranch(head.empty() ? report.branch : head))
                report.pullRequest = ado::MergeViewToMarkdown(*pullRequest).substr(0, 16000);   // checks, threads as data, stories
        Json payload = ReviewToJson(report);
        payload["changeSet"] = ChangeSetToJson(changeSet);
#ifdef REDSQUIRREL_WITH_TESTBENCH
        // The latest Windows check for this commit, from TestBench's history (read only).
        payload["windowsCheck"] = LatestTestRun(TestDataFolder(RSCore::Instance().Settings().storage.databaseFile.parent_path()), "windows-check",
                                                report.head);
#endif
        payload["commits"] = report.commits;
        payload["merges"] = report.mergesCleanly;
        Json checks = Json::array();
        for (const ReviewCheck& check : report.checks)
            checks.push_back({ { "tone", check.tone }, { "text", check.text }, { "path", check.relPath }, { "line", check.line } });
        payload["checks"] = checks;
        for (std::size_t index = 0; index < report.files.size(); ++index) {
            payload["files"][index]["patch"] = report.files[index].patch;
            for (std::size_t function = 0; function < report.files[index].functions.size(); ++function)
                payload["files"][index]["functions"][function]["signature_changed"] = report.files[index].functions[function].signatureChanged;
        }
        payload["brief_small_page"] = ReviewBrief(report, { false, true });
        payload["brief_full_page"] = ReviewBrief(report, { true, true });
        payload["brief_small"] = ReviewBrief(report, { false, false });
        payload["brief_full"] = ReviewBrief(report, { true, false });
        payload["page"] = ReviewPage(report);
        return Answer(EventType::ReviewData, std::move(payload), repoId, head);
    });
}

void RedSquirrelBridge::RunPersonCommand(const std::string& name, const Json& arguments, const std::string& tag) {
    if (!session_.IsOpen()) {
        PushEvent(Failure(EventType::CommandRun, "Open a repository first", {}, tag));
        return;
    }
    const CommandRegistry* registry = &session_.Commands();
    const std::string repoId = session_.RepositoryId();
    Enqueue([registry, name, arguments, tag, repoId] {
        CommandCaller caller;
        caller.client = "person";
        caller.maxTier = CommandTier::Approve;   // a person's own click in the app
        const CommandResult result = registry->Run(name, arguments, caller);
        if (!result.error.empty())
            return Failure(EventType::CommandRun, result.error, repoId, tag);
        Event answer = Answer(EventType::CommandRun, result.data, repoId, tag);
        answer.text = result.text;
        return answer;
    });
}

void RedSquirrelBridge::RunCommand(const std::string& name, const Json& arguments, const std::string& tag, bool quick) {
    if (!session_.IsOpen()) {
        PushEvent(Failure(EventType::CommandRun, "Open a repository first", {}, tag));
        return;
    }
    const CommandRegistry* registry = &session_.Commands();
    const std::string repoId = session_.RepositoryId();
    Enqueue([registry, name, arguments, tag, repoId] {
        CommandCaller caller;
        caller.client = "ui";
        caller.maxTier = CommandTier::Navigate;   // the console reads; changes go through their own buttons
        try {
            const CommandResult result = registry->Run(name, arguments, caller);
            if (!result.error.empty())
                return Failure(EventType::CommandRun, result.error, repoId, tag);
            Event answer = Answer(EventType::CommandRun, result.data, repoId, tag);
            answer.text = result.text;
            return answer;
        } catch (const std::exception& problem) {
            // Keep the tag: an untagged failure is a Health event no caller waits for, and the caller would wait for ever.
            return Failure(EventType::CommandRun, std::string(name) + " threw: " + problem.what(), repoId, tag);
        }
    }, quick ? Lane::Quick : Lane::Main);
}

void RedSquirrelBridge::ReadModulePages(const std::string& repoId, const std::vector<std::string>& modules) {
    Enqueue([repoId, modules] {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::ModulePages, "Unknown repository", repoId);
        RSCore& core = RSCore::Instance();
        Json pages = Json::array();
        for (const std::string& module : modules) {
            const AtlasPage page = redsquirrel::ReadAtlasPage(core.GetDatabase(), repoId, FromUtf8(repository->rootPath), "module", module,
                core.Settings().retrieval.minEdgeConfidence);
            if (page.error.empty())
                pages.push_back({ { "title", module }, { "markdown", AtlasPageToMarkdown(page) } });
        }
        return Answer(EventType::ModulePages, std::move(pages), repoId);
    });
}

NoteStore RedSquirrelBridge::Notes(const std::string& repoId) const {
    const std::filesystem::path data = RSCore::Instance().IsRunning() ? RSCore::Instance().Settings().storage.databaseFile.parent_path() : DefaultDataFolder();
    return NoteStore(data / "Notes" / FileNamePart(repoId.empty() ? std::string("none") : repoId));
}

void RedSquirrelBridge::ReadCallerPaths(const std::string& repoId, const std::string& function) {
    Enqueue([repoId, function] {
        RSCore& core = RSCore::Instance();
        return Answer(EventType::CallerPaths, CallerPathsToJson(FindCallerPaths(core.GetDatabase(), repoId, function,
            core.Settings().retrieval.minEdgeConfidence)), repoId, function);
    });
}

void RedSquirrelBridge::ReadSequence(const std::string& repoId, const std::string& function, int depth) {
    Enqueue([repoId, function, depth] {
        RSCore& core = RSCore::Instance();
        const Sequence sequence = BuildSequence(core.GetDatabase(), repoId, function, depth, core.Settings().retrieval.minEdgeConfidence);
        if (!sequence.error.empty())
            return Failure(EventType::Sequence, sequence.error, repoId, function);
        Event answer = Answer(EventType::Sequence, SequenceToJson(sequence), repoId, function);
        answer.payload["mermaid"] = SequenceToMermaid(sequence);
        return answer;
    });
}

void RedSquirrelBridge::GetAtlas(const std::string& repoId) {
    Enqueue([repoId] {
        std::shared_ptr<const Atlas> atlas = RSCore::Instance().Indexing().AtlasOf(repoId);
        if (!atlas)
            atlas = std::make_shared<const Atlas>(BuildAtlas(RSCore::Instance().GetDatabase().ForThisThread(), repoId,
                RSCore::Instance().Settings().retrieval.minEdgeConfidence));
        return Answer(EventType::Atlas, AtlasJson(*atlas), repoId);
    });
}

void RedSquirrelBridge::Recall(const std::string& repoId, const std::string& query) {
    Enqueue([repoId, query] {
        // Entries about a file are stale once the file's content changed since they were written.
        Statement rows = RSCore::Instance().GetDatabase().ForThisThread().Prepare(
            "SELECT m.content, m.scope, m.kind, m.source_hash, f.sha256 FROM memory m "
            "LEFT JOIN files f ON f.repo_id = m.repo_id AND f.rel_path = m.source_path "
            "WHERE (m.repo_id = ?1 OR m.scope = 'user') AND m.content LIKE ?2 ORDER BY m.created_at DESC LIMIT 200");
        rows.Bind(1, repoId).Bind(2, "%" + query + "%");
        Json entries = Json::array();
        while (rows.Step()) {
            const bool stale = !rows.IsNull(3) && rows.Text(3) != rows.Text(4);
            entries.push_back({ { "content", rows.Text(0) }, { "scope", rows.Text(1) }, { "kind", rows.Text(2) }, { "stale", stale } });
        }
        return Answer(EventType::Recall, entries, repoId);
    });
}

void RedSquirrelBridge::GetProviders() {
    // The model list lives in the session, on this thread; it is a small read.
    Json rows = Json::array();
    for (const ProviderSettings& provider : session_.Providers())
        rows.push_back({ { "name", provider.name }, { "kind", ProviderKindName(provider.kind) }, { "base_url", provider.baseUrl },
            { "model", provider.model }, { "api_key_env", provider.apiKeyEnv },
            { "has_key", provider.apiKeyEnv.empty() || !ReadEnvironment(provider.apiKeyEnv).empty() } });
    PushEvent(Answer(EventType::Providers, rows));
}

void RedSquirrelBridge::GetModels() {
    Json rows = Json::array();
    for (const ProviderSettings& provider : session_.Providers())
        rows.push_back({ { "profile", provider.model }, { "target", provider.name } });
    PushEvent(Answer(EventType::Models, rows));
}

void RedSquirrelBridge::SaveProviders(const Json& rows) {
    const std::string problem = session_.SaveProviders(rows);
    if (!problem.empty()) {
        PushEvent(Failure(EventType::SaveProviders, problem));
        return;
    }
    PushEvent(Answer(EventType::SaveProviders, Json::object()));
    GetProviders();
    GetModels();
}

void RedSquirrelBridge::CheckModel(const std::string& target) {
    const std::vector<ProviderSettings> providers = session_.Providers();
    const auto found = std::find_if(providers.begin(), providers.end(), [&](const ProviderSettings& provider) { return provider.name == target; });
    if (found == providers.end()) {
        PushEvent(Failure(EventType::CheckModel, "No model called " + target, {}, target));
        return;
    }
    ProviderSettings settings = *found;
    settings.stream = false;
    settings.maxRetries = 0;
    Enqueue([settings, target] {
        // A tiny real request: a few tokens prove the address, the key and the model name.
        const ChatProvider provider(settings, std::shared_ptr<HttpTransport>(MakeSystemTransport()));
        ChatRequest request;
        request.maxTokens = 5;
        request.messages.push_back({ ChatRole::User, "Reply with OK.", {}, {}, false });
        const ModelTurn turn = provider.Complete(request);
        Event event = Answer(EventType::CheckModel, { { "target", target }, { "ok", turn.error.empty() }, { "error", turn.error } }, {}, target);
        return event;
    });
}

void RedSquirrelBridge::SetApiKey(const std::string& apiKeyEnv, const std::string& value) {
    if (apiKeyEnv.empty()) {
        PushEvent(Failure(EventType::SetApiKey, "No variable name for the key"));
        return;
    }
#ifdef _WIN32
    const bool set = _putenv_s(apiKeyEnv.c_str(), value.c_str()) == 0;   // an empty value removes it
#else
    const bool set = value.empty() ? unsetenv(apiKeyEnv.c_str()) == 0 : setenv(apiKeyEnv.c_str(), value.c_str(), 1) == 0;
#endif
    PushEvent(Answer(EventType::SetApiKey, { { "ok", set }, { "error", set ? "" : "Could not set " + apiKeyEnv } }));
}

void RedSquirrelBridge::AddPin(const std::string& conversationId, const std::string& relPath) {
    Enqueue([conversationId, relPath] {
        const std::string repoId = RepositoryOfConversation(conversationId);
        const std::optional<FileRecord> file = RSCore::Instance().Files().GetByPath(repoId, relPath);
        if (!file)
            return Failure(EventType::PinAdd, relPath + " is not in the index", {}, conversationId);
        RSCore::Instance().GetDatabase().ForThisThread()
            .Prepare("INSERT OR IGNORE INTO pinned_context(conversation_id, file_id, added_at) VALUES (?, ?, ?)")
            .Bind(1, conversationId).Bind(2, file->id).Bind(3, NowUtc()).Run();
        return Answer(EventType::PinAdd, Json::object(), repoId, conversationId);
    });
}

void RedSquirrelBridge::RemovePin(const std::string& conversationId, const std::string& relPath) {
    Enqueue([conversationId, relPath] {
        const std::string repoId = RepositoryOfConversation(conversationId);
        if (const std::optional<FileRecord> file = RSCore::Instance().Files().GetByPath(repoId, relPath))
            RSCore::Instance().GetDatabase().ForThisThread()
                .Prepare("DELETE FROM pinned_context WHERE conversation_id = ? AND file_id = ?")
                .Bind(1, conversationId).Bind(2, file->id).Run();
        return Answer(EventType::PinRemove, Json::object(), repoId, conversationId);
    });
}

void RedSquirrelBridge::ListPins(const std::string& conversationId) {
    Enqueue([conversationId] { return Answer(EventType::PinList, PinRows(conversationId), {}, conversationId); });
}

void RedSquirrelBridge::GetWorkingSet(const std::string& conversationId) {
    Enqueue([conversationId] { return Answer(EventType::WorkingSet, WorkingSetRows(conversationId), {}, conversationId); });
}

void RedSquirrelBridge::ExcludeFromWorkingSet(const std::string& conversationId, const std::string& relPath) {
    Enqueue([conversationId, relPath] {
        RSCore::Instance().WorkingSet().Exclude(conversationId, relPath);
        return Answer(EventType::WorkingSetExclude, Json::object(), {}, conversationId);
    });
}

}  // namespace redsquirrel

namespace redsquirrel {

std::string RedSquirrelBridge::ApplyMode() const {
    if (!RSCore::Instance().IsRunning())
        return "commit";
    return ReadSetting(RSCore::Instance().AppConfig(), "apply_mode");
}

std::string RedSquirrelBridge::LogDetail() const {
    if (!RSCore::Instance().IsRunning())
        return "summary";
    return ReadSetting(RSCore::Instance().AppConfig(), "log_detail");
}

void RedSquirrelBridge::SetApplyMode(const std::string& mode) {
    if (RSCore::Instance().IsRunning())
        WriteSetting(RSCore::Instance().AppConfig(), "apply_mode", mode);
}

}  // namespace redsquirrel

namespace redsquirrel {

void RedSquirrelBridge::PrepareReview(const std::string& repoId, const std::string& base, const std::string& head) {
    Enqueue([repoId, base, head] {
        const std::optional<RepositoryRecord> repository = Repository(repoId);
        if (!repository)
            return Failure(EventType::Review, "Unknown repository", repoId);
        GraphQueries graph(RSCore::Instance().GetDatabase(), RSCore::Instance().Settings().retrieval.minEdgeConfidence);
        ReviewReport report = BuildReview(graph, repoId, FromUtf8(repository->rootPath), base, 8, head.empty() ? "HEAD" : head);
        report.about = RepositoryAbout(RSCore::Instance().GetDatabase(), repoId, FromUtf8(repository->rootPath));
        if (!report.error.empty())
            return Failure(EventType::Review, report.error, repoId);
        const std::filesystem::path file = ShareFolder() / (FileNamePart(report.branch + "-" + report.head) + ".rsreview.md");
        std::ofstream stream(file, std::ios::binary | std::ios::trunc);
        stream << ReviewToMarkdown(report);
        if (!stream)
            return Failure(EventType::Review, "Could not write " + ToUtf8(file), repoId);
        int functions = 0;
        for (const ReviewFile& changed : report.files)
            functions += static_cast<int>(changed.functions.size());
        return Answer(EventType::Review, { { "path", ToUtf8(file) }, { "folder", ToUtf8(file.parent_path()) },
            { "summary", std::to_string(report.files.size()) + " files, " + std::to_string(functions) + " functions touched on " + report.branch } }, repoId);
    });
}

}  // namespace redsquirrel

namespace redsquirrel {

Json RedSquirrelBridge::LocalModelSettingsJson() const {
    Json settings = Json::object();
    if (RSCore::Instance().IsRunning())
        if (const std::optional<std::string> saved = RSCore::Instance().AppConfig().Get("local_model"))
            settings = Json::parse(*saved, nullptr, false);
    return settings.is_object() ? settings : Json::object();
}

void RedSquirrelBridge::SaveLocalModelSettings(const Json& settings) {
    if (RSCore::Instance().IsRunning() && settings.is_object())
        RSCore::Instance().AppConfig().Set("local_model", settings.dump());
}

void RedSquirrelBridge::StartLocalModel() {
    const Json saved = LocalModelSettingsJson();
    LocalModelSettings settings;
    settings.program = FromUtf8(saved.value("program", ""));
    settings.model = FromUtf8(saved.value("model", ""));
    settings.useGpu = saved.value("use_gpu", true);
    settings.contextTokens = saved.value("context", 8192);
    settings.threads = saved.value("threads", 0);
    settings.port = saved.value("port", 8080);
    settings.sha256 = saved.value("sha256", "");
    settings.host = saved.value("host", "127.0.0.1");   // not in Settings; a hand-edited config with another host is refused
    // The manager loads the model on the Background lane and watches it; Settings reads its status and message.
    LocalModelManager::Shared().Start(settings);
}

void RedSquirrelBridge::StopLocalModel() {
    LocalModelManager::Shared().Stop();
}

}  // namespace redsquirrel
