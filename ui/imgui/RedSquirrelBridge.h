// RedSquirrelBridge.h - the panels' non-blocking access to RSCore.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelCoreSession.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelSessionAtlas.h"
#include "RedSquirrelLocalModel.h"
#include "RedSquirrelLocalModelManager.h"
#include "nlohmann/json.hpp"

namespace redsquirrel {

using Json = nlohmann::json;

// What a request was; the event that answers it carries the same type.
enum class EventType {
    Health,
    OpenRepository,
    ListRepositories,
    StartIndex,
    IndexStatus,
    FileList,
    Ask,
    Resume,
    PinAdd,
    PinRemove,
    PinList,
    WorkingSet,
    WorkingSetExclude,
    Proposal,
    Undo,
    Redo,
    Solution,
    ViewFile,
    GitStatus,
    Models,
    CheckModel,
    Atlas,
    Recall,
    Providers,
    SetApiKey,
    SaveProviders,
    Explain,
    Review,
    LocalModel,
    AtlasPage,
    Sequence,
    CallerPaths,
    CommandRun,
    ReviewData,
    ModulePages,
    AtlasWrite,
    SessionAtlas,
};

struct Event {
    EventType type = EventType::Health;
    bool ok = false;
    std::string error;
    Json payload;
    std::string text;
    std::string ctxStr;
    std::string ctxRepo;
    long long ctxInt = 0;
    std::uint64_t requestId = 0;
};

// Requests from the panels run one after another on a worker thread against RSCore; each answer
// comes back as an Event the UI takes once per frame (PollEvents). The bridge starts RSCore and
// owns the session the chat uses. Requests and PollEvents from the UI thread only.
// Where the Atlas texts a model wrote for a repository are kept.
std::filesystem::path AtlasWrittenFile(const std::string& repoId);

class RedSquirrelBridge {
public:
    // The settings are used when the bridge starts RSCore (tests point them at a temporary folder).
    // Blocking: the constructor starts RSCore before it returns (tests, the CLI, a host). Background: it returns at once and
    // RSCore starts on a thread of its own (migrations and the first reads of the database take their time); the window shows
    // a splash until CoreReady(), requests made meanwhile wait for the core.
    enum class StartMode { Blocking, Background };
    explicit RedSquirrelBridge(const CoreSettings& settings = {}, StartMode mode = StartMode::Blocking);
    ~RedSquirrelBridge();

    RedSquirrelBridge(const RedSquirrelBridge&) = delete;
    RedSquirrelBridge& operator=(const RedSquirrelBridge&) = delete;

    std::vector<Event> PollEvents();
    int InFlight() const { return in_flight_.load(std::memory_order_relaxed); }
    std::string BaseUrl() const { return "RSCore"; }
    // True once the core start has finished, with or without an error (always true for Blocking).
    bool CoreReady() const { return core_ready_.load(std::memory_order_acquire); }
    std::string StartupError() const { return (CoreReady() ? startup_error_ : std::string()); }
    // The person's data files (UserData) are read on a thread of their own while the core starts; the window calls this
    // before it first reads them. A no-op once they are open.
    void WaitForUserData();
    RedSquirrelCoreSession& Session() { return session_; }

    void GetHealth();
    void OpenRepository(const std::string& rootPath, const std::string& name);
    void ListRepositories();
    // Queues an index run on the TaskHub (one repository at a time); answers at once with the state.
    void StartIndex(const std::string& repoId, bool full);
    // "Update all": every one of them in turn, behind what already runs.
    void StartIndexAll(const std::vector<std::string>& repoIds);
    // The index state from memory: what runs, its phase and done/total. Never waits on the database or on the
    // request queue, so the UI reads it every frame. UI thread.
    IndexState IndexSnapshot(const std::string& repoId) const;
    // Asks the running index of a repository to stop; the next status says when it has. Not queued: the queue may be busy.
    void CancelIndex(const std::string& repoId);
    // Forgets a repository and its index; the folder on disk is not touched. Answers with the new list.
    void RemoveRepository(const std::string& repoId);
    void GetIndexStatus(const std::string& repoId);
    void ListFiles(const std::string& repoId, const std::string& prefix, int limit);
    // Solution Explorer view: solutions, solution folders, projects, filters, files, and the
    // indexed files no project lists.
    void GetSolution(const std::string& repoId);
    // Branch and count of uncommitted files.
    void GetGitStatus(const std::string& repoId);
    // A file for the code viewer: text, syntax spans and outline.
    void ViewFile(const std::string& repoId, const std::string& relPath);
    // Moves the generated llmgen/ branch back by one approved change, or forward again.
    void Undo(const std::string& repoId);
    void Redo(const std::string& repoId);
    void GetAtlas(const std::string& repoId);
    // One Atlas page: overview, module (name), file (path) or symbol (qualified or short name).
    // With a session: a page the session changed is its own (event.text is the session id); any other is the global one.
    void ReadAtlasPage(const std::string& repoId, const std::string& kind, const std::string& name, const std::string& sessionId = {});
    // A session's overlay of the Atlas (its changed files and symbols against base, empty: main or master), built on
    // the TaskHub from the last one, so only files whose blobs moved are read again. EventType::SessionAtlas, ctxStr the
    // session; the payload lists what it owns.
    void PrepareSessionAtlas(const std::string& repoId, const std::string& sessionId, const std::string& base, const std::string& head);
    // Writes the Atlas texts a model fills: scope "repository" (overview, where to start, each main part) or a file's
    // path. Only missing or stale texts go to the model, in one call; the payload is the whole store after it.
    // Connected only; without a model it answers with the store as it is.
    void WriteAtlas(const std::string& repoId, const std::string& scope);
    // A function's calls in order, lane by class and thread, depth steps deep; the payload carries its Mermaid text.
    void ReadSequence(const std::string& repoId, const std::string& function, int depth);
    // The chains of callers that reach a function, from one nothing calls; ctxStr is the function.
    void ReadCallerPaths(const std::string& repoId, const std::string& function);
    // A picture of the code from the index (module_map, call_flow, impact, class_tree, include_cycles,
    // file_impact); the payload is the view as JSON plus its Mermaid text.
    // A picture of the code; the answer carries the requester in text ("atlas", or the chat's own tag).
    // Writes the review of head against base (empty: main, then master) as a .rsreview.md in the share
    // folder; the answer carries its path.
    void PrepareReview(const std::string& repoId, const std::string& base, const std::string& head);
    // The review for the PR panel: the report with its checks, commits and patches, the four briefs
    // (small or full, with or without the page request) and the review page. EventType::ReviewData.
    // With the tips of a review already built (cachedBaseTip, cachedHeadTip), the job first compares them with the branch and
    // base now and answers {"unchanged":true} without building when both are the same.
    void BuildReviewData(const std::string& repoId, const std::string& base, const std::string& head, const std::string& cachedBaseTip = {},
                         const std::string& cachedHeadTip = {});
    // A command from the console or the notebook line, run through the registry as the person.
    // EventType::CommandRun with the text; ctxStr is the tag the caller gave.
    // quick: on the Quick lane, which never waits behind a slow request of the Main lane (the Copy to agent context).
    void RunCommand(const std::string& name, const Json& arguments, const std::string& tag, bool quick = false);
    // The same for a button a person clicked: up to the Approve tier (approving a test suite, running it).
    // Never called for agents or hosts; they go through their own callers.
    void RunPersonCommand(const std::string& name, const Json& arguments, const std::string& tag);
    // Every module's page as Markdown, for the "Everything" export. EventType::ModulePages, payload a list of {title, markdown}.
    void ReadModulePages(const std::string& repoId, const std::vector<std::string>& modules);
    // Branches and fetch for the open repository; started when a repository opens.
    GitWatcher& Git() { return git_; }
    // The repository's notes: imported agent pages, saved notebook results, reviews. Kept until removed.
    NoteStore Notes(const std::string& repoId) const;
    // The local model server (llama-server): its saved settings, starting it on the worker (it can take a
    // while to load), stopping it, and where it is. The answer to Start carries status and address.
    Json LocalModelSettingsJson() const;
    void SaveLocalModelSettings(const Json& settings);
    void StartLocalModel();
    void StopLocalModel();
    LocalModelManager::Status LocalModelState() const { return LocalModelManager::Shared().State(); }
    // The model for quick tasks (titles, commit messages, the Auto flow); empty is none. UI thread.
    std::string QuickModelName() const { return session_.QuickModelName(); }
    void SetQuickModel(const std::string& providerName) { session_.SetQuickModel(providerName); }
    std::string StrongModelName() const { return session_.StrongModelName(); }
    void ApplyModelMode() { session_.ApplyModelMode(); }
    void SetStrongModel(const std::string& providerName) { session_.SetStrongModel(providerName); }
    std::string LocalModelAddress() const { return LocalModelManager::Shared().Address(); }
    // Where an approved change goes: "commit" (a commit on an llmgen/ branch) or "working_tree"
    // (uncommitted on the current branch, for Visual Studio's Git Changes). UI thread, immediate.
    std::string ApplyMode() const;
    void SetApplyMode(const std::string& mode);
    // How much the activity log keeps: "summary" (default) or "full" (answers too, sealed for this person). UI thread.
    std::string LogDetail() const;
    void SetLogDetail(const std::string& detail) { session_.SetLogDetail(ActivityDetailFrom(detail)); }
    void Explain(const std::string& repoId, const std::string& kind, const std::string& target, int depth,
        const std::string& requester = "atlas");
    void Recall(const std::string& repoId, const std::string& query);
    void GetProviders();
    void GetModels();
    void CheckModel(const std::string& target);
    // Checks, saves and applies the model list; answers with the providers.
    void SaveProviders(const Json& rows);
    // Hands a key to this process's environment only. Never logged or written.
    void SetApiKey(const std::string& apiKeyEnv, const std::string& value);
    void AddPin(const std::string& conversationId, const std::string& relPath);
    void RemovePin(const std::string& conversationId, const std::string& relPath);
    void ListPins(const std::string& conversationId);
    // Files this conversation already used; they seed the next question.
    void GetWorkingSet(const std::string& conversationId);
    // Keeps a file out of the working set until the person adds it again.
    void ExcludeFromWorkingSet(const std::string& conversationId, const std::string& relPath);

private:
    using Job = std::function<Event()>;
    // Two lanes, each in order: the quick one (repositories, file lists, the tree, a file, index state) never waits
    // behind a slow request of the other (an Atlas page, a review, a command, a model).
    enum class Lane { Main, Quick, View };   // View: only the file the person opened (own worker, latest wins)
    void Enqueue(Job job, Lane lane = Lane::Main);
    void WorkerLoop(std::stop_token stop, Lane lane);
    void PushEvent(Event event);

    GitWatcher git_;
    RedSquirrelCoreSession session_;   // UI thread; jobs use RSCore's stores, which every thread may use
    void StartCore(const CoreSettings& settings);   // the core start and what follows it; the constructor or the starter thread
    void WaitForCore(std::stop_token stop);         // a worker lane: until the core start has finished
    std::string startup_error_;                     // written before core_ready_ is set, read only after
    std::atomic<bool> core_ready_{ false };
    std::mutex ready_mutex_;
    std::condition_variable_any ready_changed_;
    std::future<void> core_start_;                  // Background mode: the starter thread
    std::mutex job_mutex_;
    std::condition_variable_any job_ready_;
    std::deque<Job> jobs_;
    std::deque<Job> quick_jobs_;
    std::deque<Job> view_jobs_;
    std::atomic<std::uint64_t> view_generation_{ 0 };   // grows with every ViewFile; an older request ends early
    mutable std::mutex event_mutex_;
    std::vector<Event> events_;
    // Answers from TaskHub jobs, which may finish after the bridge is gone: they hold this weakly.
    struct LateEvents {
        std::mutex mutex;
        std::vector<Event> events;
    };
    std::shared_ptr<LateEvents> late_events_ = std::make_shared<LateEvents>();
    std::shared_ptr<SessionAtlasCache> session_atlases_ = std::make_shared<SessionAtlasCache>();
    std::atomic<int> in_flight_{0};
    std::map<std::string, std::vector<std::string>> undone_;   // per repository, newest last; worker thread only
    std::jthread worker_;              // last: stop before what the jobs use goes away
    std::jthread quick_worker_;
    std::jthread view_worker_;
    std::future<void> user_data_open_;  // UserDataStore::Open, started by the constructor
    std::jthread settings_warmup_;     // reads the settings the UI asks for every frame into the cache, off the UI thread
};

}  // namespace redsquirrel
