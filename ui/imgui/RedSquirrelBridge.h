// RedSquirrelBridge.h - non-blocking bridge to the embedded Python CairnCore.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel {

using Json = nlohmann::json;

enum class EventType {
    Health,
    OpenRepository,
    ListRepositories,
    StartIndex,
    IndexStatus,
    FileList,
    FileContent,
    FileOutline,
    NewConversation,
    ListConversations,
    Messages,
    Ask,
    AskStage,
    AskToken,
    AskContext,
    Resume,
    Pending,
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
    Trace,
    GraphQueries,
    GraphQuery,
    Models,
    CheckModel,
    Atlas,
    Recall,
    Providers,
    SetApiKey,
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

class RedSquirrelBridge {
public:
    struct PythonState;

    RedSquirrelBridge();
    ~RedSquirrelBridge();

    RedSquirrelBridge(const RedSquirrelBridge&) = delete;
    RedSquirrelBridge& operator=(const RedSquirrelBridge&) = delete;

    std::vector<Event> PollEvents();
    int InFlight() const { return in_flight_.load(std::memory_order_relaxed); }
    std::string BaseUrl() const { return "embedded Python"; }
    std::string StartupError() const;

    void GetHealth();
    void OpenRepository(const std::string& rootPath, const std::string& name);
    void ListRepositories();
    void StartIndex(const std::string& repoId, bool full);
    void GetIndexStatus(const std::string& repoId);
    void ListFiles(const std::string& repoId, const std::string& prefix, int limit);
    void ReadFile(
        const std::string& repoId,
        const std::string& relPath,
        int startLine,
        int endLine
    );
    void GetOutline(const std::string& repoId, const std::string& relPath);
    void NewConversation(const std::string& repoId, const std::string& title);
    void ListConversations(const std::string& repoId);
    // Move the generated branch back or forward by one approved step.
    // Solution Explorer view: solutions, projects, filters, files (indexed or not).
    void GetSolution(const std::string& repoId);
    // Branch and uncommitted file count.
    void GetGitStatus(const std::string& repoId);
    // A file for the code viewer: text, syntax spans and outline.
    void ViewFile(const std::string& repoId, const std::string& relPath);
    void Undo(const std::string& repoId);
    void Redo(const std::string& repoId);
    void GetMessages(const std::string& conversationId);
    // mode: "ask" or "build"; model: "provider:model", empty for the default profile.
    void Ask(const std::string& conversationId, const std::string& question,
             const std::string& mode = "ask", const std::string& model = "");
    void GetModels();
    void CheckModel(const std::string& target);
    void GetAtlas(const std::string& repoId);
    void Recall(const std::string& repoId, const std::string& query);
    void GetProviders();
    // Hands a key to the Python side of this process only. Never logged or written.
    void SetApiKey(const std::string& apiKeyEnv, const std::string& value);
    void Resume(
        const std::string& conversationId,
        const std::string& decision,
        const std::string& note
    );
    void GetPending(const std::string& conversationId);
    // Stops the running Ask or Resume at its next safe point. Any thread.
    void Cancel();
    void AddPin(const std::string& conversationId, const std::string& relPath);
    void RemovePin(const std::string& conversationId, const std::string& relPath);
    void ListPins(const std::string& conversationId);
    // Files this conversation already used; they seed the next question.
    void GetWorkingSet(const std::string& conversationId);
    // Keeps a file out of the working set until the person adds it again.
    void ExcludeFromWorkingSet(const std::string& conversationId, const std::string& relPath);
    void GetProposal(const std::string& proposalId);
    void GetTrace(const std::string& traceId);
    void GetGraphQueries(const std::string& repoId);
    void RunGraphQuery(
        const std::string& repoId,
        const std::string& name,
        const Json& params
    );

private:
    struct Job {
        EventType type = EventType::Health;
        std::string body = "{}";
        std::string ctxStr;
        std::string ctxRepo;
        long long ctxInt = 0;
        bool streaming = false;
        std::uint64_t requestId = 0;
    };
    void Enqueue(Job job);
    void WorkerLoop();
    Event RunJob(const Job& job);
    void HandleStreamEvent(const Job& job, const Json& value, Event& terminal);
    void PushEvent(Event event);

    std::thread worker_;
    std::mutex job_mutex_;
    std::condition_variable job_cv_;
    std::deque<Job> jobs_;
    bool stop_ = false;

    mutable std::mutex event_mutex_;
    std::vector<Event> events_;
    std::unique_ptr<PythonState> python_;
    std::atomic<int> in_flight_{0};
    std::atomic<bool> cancel_requested_{false};
    std::atomic<std::uint64_t> next_request_id_{1};
};

}  // namespace redsquirrel
