#include "RedSquirrelBridge.h"

#include <utility>

#include <windows.h>
#include <pybind11/embed.h>

namespace py = pybind11;

namespace redsquirrel {

struct RedSquirrelBridge::PythonState {
    py::object module;
    py::object core;
    py::object toJson;
};

namespace {

Json ParseResult(const RedSquirrelBridge::PythonState& state, const py::object& value) {
    return Json::parse(py::str(state.toJson(value)).cast<std::string>());
}

py::object MakeDto(
    const RedSquirrelBridge::PythonState& state,
    const char* name,
    const std::string& body
) {
    py::dict values = py::module_::import("json").attr("loads")(body).cast<py::dict>();
    return state.module.attr(name)(**values);
}

// Python polls this token while it streams and between steps; it only reads the flag.
py::object MakeCancelToken(const RedSquirrelBridge::PythonState& state, std::shared_ptr<std::atomic<bool>> requested) {
    return state.module.attr("CancelToken")(
        py::cpp_function([requested]() { return requested->load(); })
    );
}

}  // namespace

RedSquirrelBridge::RedSquirrelBridge() {
    lanes_[static_cast<int>(Lane::Quick)].threads.emplace_back(&RedSquirrelBridge::WorkerLoop, this, Lane::Quick);
    for (int worker = 0; worker < kAgentWorkers; ++worker)
        lanes_[static_cast<int>(Lane::Agent)].threads.emplace_back(&RedSquirrelBridge::WorkerLoop, this, Lane::Agent);
    lanes_[static_cast<int>(Lane::Background)].threads.emplace_back(&RedSquirrelBridge::WorkerLoop, this, Lane::Background);
}

RedSquirrelBridge::~RedSquirrelBridge() {
    stop_ = true;
    {
        std::lock_guard<std::mutex> lock(cancel_mutex_);
        for (auto& [conversation, flag] : cancels_)
            flag->store(true);   // running asks stop at their next safe point
    }
    for (LaneQueue& queue : lanes_) {
        { std::lock_guard<std::mutex> lock(queue.mutex); }
        queue.cv.notify_all();
    }
    for (LaneQueue& queue : lanes_)
        for (std::thread& thread : queue.threads)
            if (thread.joinable()) thread.join();
    if (python_) {
        py::gil_scoped_acquire acquire;
        try {
            python_->core.attr("close")();
        } catch (const std::exception&) {
            // Teardown must still release Python objects under the GIL.
        }
        python_.reset();
    }
}

RedSquirrelBridge::Lane RedSquirrelBridge::LaneFor(const Job& job) {
    switch (job.type) {
        case EventType::Ask:
        case EventType::Resume:
            return Lane::Agent;
        case EventType::StartIndex:
        case EventType::Atlas:
            return Lane::Background;
        default:
            return Lane::Quick;
    }
}

bool RedSquirrelBridge::IsBuild(const Job& job) {
    // A Resume continues a plan or change, which only Build runs ask for.
    return job.type == EventType::Resume ||
        (job.type == EventType::Ask && Json::parse(job.body).value("mode", "") == "build");
}

void RedSquirrelBridge::Enqueue(Job job) {
    job.requestId = next_request_id_.fetch_add(1, std::memory_order_relaxed);
    in_flight_.fetch_add(1, std::memory_order_relaxed);
    LaneQueue& queue = lanes_[static_cast<int>(LaneFor(job))];
    {
        std::lock_guard<std::mutex> lock(queue.mutex);
        queue.jobs.push_back(std::move(job));
    }
    queue.cv.notify_all();
}

bool RedSquirrelBridge::TakeJob(LaneQueue& queue, Lane lane, Job& job) {
    std::unique_lock<std::mutex> lock(queue.mutex);
    for (;;) {
        if (stop_) return false;
        for (auto it = queue.jobs.begin(); it != queue.jobs.end(); ++it) {
            const bool build = lane == Lane::Agent && IsBuild(*it);
            if (build && building_) continue;   // waits for the running Build
            if (build) building_ = true;
            job = std::move(*it);
            queue.jobs.erase(it);
            return true;
        }
        queue.cv.wait(lock);
    }
}

std::shared_ptr<std::atomic<bool>> RedSquirrelBridge::CancelFlag(const std::string& conversationId, bool reset) {
    std::lock_guard<std::mutex> lock(cancel_mutex_);
    auto& flag = cancels_[conversationId];
    if (!flag || reset) flag = std::make_shared<std::atomic<bool>>(false);
    return flag;
}

void RedSquirrelBridge::PushEvent(Event event) {
    std::lock_guard<std::mutex> lock(event_mutex_);
    events_.push_back(std::move(event));
}

std::vector<Event> RedSquirrelBridge::PollEvents() {
    std::vector<Event> result;
    {
        std::lock_guard<std::mutex> lock(event_mutex_);
        result.swap(events_);
    }
    return result;
}

std::string RedSquirrelBridge::StartupError() const {
    std::lock_guard<std::mutex> lock(event_mutex_);
    for (const Event& event : events_) {
        if (event.error.find("redsquirrel.bindings") != std::string::npos ||
            event.error.find("CairnCore") != std::string::npos) {
            return event.error;
        }
    }
    return std::string();
}

void RedSquirrelBridge::HandleStreamEvent(
    const Job& job,
    const Json& value,
    Event& terminal
) {
    const std::string type = value.value("type", "");
    if (type == "token") {
        Event event;
        event.type = EventType::AskToken;
        event.ok = true;
        event.text = value.value("text", "");
        event.ctxStr = job.ctxStr;
        event.requestId = job.requestId;
        PushEvent(std::move(event));
    } else if (type == "stage") {
        Event event;
        event.type = EventType::AskStage;
        event.ok = true;
        event.text = value.value("label", "");
        event.payload = value;   // carries "node", so the UI can map it to a phase
        event.ctxStr = job.ctxStr;
        event.requestId = job.requestId;
        PushEvent(std::move(event));
    } else if (type == "context") {
        Event event;
        event.type = EventType::AskContext;
        event.ok = true;
        event.payload = value;   // files and tokens the question started with
        event.ctxStr = job.ctxStr;
        event.requestId = job.requestId;
        PushEvent(std::move(event));
    } else if (type == "done") {
        terminal.ok = true;
        terminal.payload = value;
    } else if (type == "error") {
        terminal.ok = false;
        terminal.error = value.value("message", "The embedded core reported an error.");
    }
}

Event RedSquirrelBridge::RunJob(const Job& job) {
    Event event;
    event.type = job.type;
    event.ctxStr = job.ctxStr;
    event.ctxRepo = job.ctxRepo;
    event.ctxInt = job.ctxInt;
    event.requestId = job.requestId;

    py::object result;
    switch (job.type) {
        case EventType::Health:
            result = python_->core.attr("health")();
            break;
        case EventType::OpenRepository:
            result = python_->core.attr("open_repository")(
                MakeDto(*python_, "OpenRepoRequest", job.body)
            );
            break;
        case EventType::ListRepositories:
            result = python_->core.attr("repositories")();
            break;
        case EventType::StartIndex:
            result = python_->core.attr("index")(
                job.ctxRepo,
                MakeDto(*python_, "IndexRequest", job.body)
            );
            break;
        case EventType::IndexStatus:
            result = python_->core.attr("index_status")(job.ctxRepo);
            break;
        case EventType::FileList:
            result = python_->core.attr("list_files")(
                job.ctxRepo, job.ctxStr, job.ctxInt
            );
            break;
        case EventType::FileContent: {
            Json options = Json::parse(job.body);
            py::object endLine = options["end_line"].is_null()
                ? py::none()
                : py::cast(options["end_line"].get<int>());
            result = python_->core.attr("read_file")(
                job.ctxRepo,
                job.ctxStr,
                options.value("start_line", 1),
                endLine
            );
            break;
        }
        case EventType::FileOutline:
            result = python_->core.attr("outline")(job.ctxRepo, job.ctxStr);
            break;
        case EventType::NewConversation:
            result = python_->core.attr("new_conversation")(
                MakeDto(*python_, "NewConversation", job.body)
            );
            break;
        case EventType::ListConversations:
            result = python_->core.attr("conversations")(job.ctxRepo);
            break;
        case EventType::Undo:
            result = python_->core.attr("undo")(job.ctxRepo);
            break;
        case EventType::Solution:
            result = python_->core.attr("solution")(job.ctxRepo);
            break;
        case EventType::GitStatus:
            result = python_->core.attr("git_status")(job.ctxRepo);
            break;
        case EventType::ViewFile:
            result = python_->core.attr("view_file")(job.ctxRepo, job.ctxStr);
            break;
        case EventType::Redo:
            result = python_->core.attr("redo")(job.ctxRepo);
            break;
        case EventType::Messages:
            result = python_->core.attr("messages")(job.ctxStr);
            break;
        case EventType::Ask: {
            py::object request = MakeDto(*python_, "AskRequest", job.body);
            py::object cancel = MakeCancelToken(*python_, CancelFlag(job.ctxStr, false));
            py::cpp_function callback([this, &job, &event](py::object value) {
                HandleStreamEvent(job, ParseResult(*python_, value), event);
            });
            python_->core.attr("ask_stream")(job.ctxStr, request, callback, cancel);
            if (event.payload.is_null() && event.error.empty()) {
                event.error = "The embedded core finished without a terminal event.";
            }
            return event;
        }
        case EventType::Resume:
            result = python_->core.attr("resume")(
                job.ctxStr,
                MakeDto(*python_, "ResumeRequest", job.body),
                MakeCancelToken(*python_, CancelFlag(job.ctxStr, false))
            );
            break;
        case EventType::Pending:
            result = python_->core.attr("pending")(job.ctxStr);
            break;
        case EventType::PinAdd:
            result = python_->core.attr("pin")(
                job.ctxStr,
                MakeDto(*python_, "PinRequest", job.body)
            );
            break;
        case EventType::PinRemove:
            result = python_->core.attr("unpin")(
                job.ctxStr, Json::parse(job.body).value("rel_path", "")
            );
            break;
        case EventType::PinList:
            result = python_->core.attr("pins")(job.ctxStr);
            break;
        case EventType::WorkingSet:
            result = python_->core.attr("working_set")(job.ctxStr);
            break;
        case EventType::WorkingSetExclude:
            result = python_->core.attr("exclude_from_working_set")(
                job.ctxStr, Json::parse(job.body).value("rel_path", "")
            );
            break;
        case EventType::Proposal:
            result = python_->core.attr("get_proposal")(job.ctxStr);
            break;
        case EventType::Trace:
            result = python_->core.attr("trace")(job.ctxStr);
            break;
        case EventType::GraphQueries:
            result = python_->core.attr("graph_queries")();
            break;
        case EventType::Models:
            result = python_->core.attr("models")();
            break;
        case EventType::CheckModel:
            result = python_->core.attr("check_model")(job.ctxStr);
            break;
        case EventType::Atlas:
            result = python_->core.attr("atlas")(job.ctxRepo);
            break;
        case EventType::Recall:
            result = python_->core.attr("recall")(job.ctxRepo, job.ctxStr);
            break;
        case EventType::Providers:
            result = python_->core.attr("providers")();
            break;
        case EventType::SetApiKey:
            result = python_->core.attr("set_api_key")(job.ctxStr, job.body);
            break;
        case EventType::GraphQuery:
            result = python_->core.attr("run_graph_query")(
                job.ctxRepo,
                MakeDto(*python_, "GraphQueryRequest", job.body)
            );
            break;
        case EventType::AskStage:
        case EventType::AskToken:
            event.error = "Progress events cannot be queued as jobs.";
            return event;
    }

    event.payload = ParseResult(*python_, result);
    event.ok = true;
    return event;
}

void RedSquirrelBridge::StartPython() {
    py::gil_scoped_acquire acquire;
    try {
        python_ = std::make_unique<PythonState>();
        python_->module = py::module_::import("redsquirrel.bindings");
        python_->core = python_->module.attr("CairnCore")();
        python_->toJson = python_->module.attr("to_json");
    } catch (const py::error_already_set& error) {
        ::OutputDebugStringA(error.what());
        ::OutputDebugStringA("\n");
        python_.reset();
        Event event;
        event.type = EventType::Health;
        event.error = error.what();
        PushEvent(std::move(event));
    }
}

void RedSquirrelBridge::WorkerLoop(Lane lane) {
    std::call_once(python_once_, &RedSquirrelBridge::StartPython, this);
    LaneQueue& queue = lanes_[static_cast<int>(lane)];
    Job job;
    while (TakeJob(queue, lane, job)) {
        Event event;
        if (!python_) {
            event.type = job.type;
            event.error = StartupError();
            if (event.error.empty()) {
                event.error = "The embedded Python core could not be initialized.";
            }
        } else {
            py::gil_scoped_acquire acquire;
            try {
                event = RunJob(job);
            } catch (const py::error_already_set& error) {
                event.type = job.type;
                event.error = error.what();
            } catch (const std::exception& error) {
                event.type = job.type;
                event.error = error.what();
            }
        }
        if (lane == Lane::Agent && IsBuild(job)) {
            {
                std::lock_guard<std::mutex> lock(queue.mutex);
                building_ = false;
            }
            queue.cv.notify_all();
        }
        event.ctxStr = job.ctxStr;
        event.ctxRepo = job.ctxRepo;
        event.ctxInt = job.ctxInt;
        event.requestId = job.requestId;
        in_flight_.fetch_sub(1, std::memory_order_relaxed);
        PushEvent(std::move(event));
    }
}

void RedSquirrelBridge::GetHealth() {
    Enqueue(Job{EventType::Health});
}

void RedSquirrelBridge::OpenRepository(
    const std::string& rootPath,
    const std::string& name
) {
    Json body = {{"root_path", rootPath}};
    if (!name.empty()) body["name"] = name;
    Job job;
    job.type = EventType::OpenRepository;
    job.body = body.dump();
    job.ctxStr = rootPath;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::ListRepositories() {
    Enqueue(Job{EventType::ListRepositories});
}

void RedSquirrelBridge::StartIndex(const std::string& repoId, bool full) {
    Job job;
    job.type = EventType::StartIndex;
    job.body = Json({{"full", full}}).dump();
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetIndexStatus(const std::string& repoId) {
    Job job;
    job.type = EventType::IndexStatus;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::ListFiles(
    const std::string& repoId,
    const std::string& prefix,
    int limit
) {
    Job job;
    job.type = EventType::FileList;
    job.ctxRepo = repoId;
    job.ctxStr = prefix;
    job.ctxInt = limit;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::ReadFile(
    const std::string& repoId,
    const std::string& relPath,
    int startLine,
    int endLine
) {
    Job job;
    job.type = EventType::FileContent;
    job.ctxRepo = repoId;
    job.ctxStr = relPath;
    job.body = Json({
        {"start_line", startLine > 0 ? startLine : 1},
        {"end_line", endLine > 0 ? Json(endLine) : Json(nullptr)},
    }).dump();
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetOutline(
    const std::string& repoId,
    const std::string& relPath
) {
    Job job;
    job.type = EventType::FileOutline;
    job.ctxRepo = repoId;
    job.ctxStr = relPath;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::NewConversation(
    const std::string& repoId,
    const std::string& title
) {
    Job job;
    job.type = EventType::NewConversation;
    job.body = Json({{"repo_id", repoId}, {"title", title}}).dump();
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::ListConversations(const std::string& repoId) {
    Job job;
    job.type = EventType::ListConversations;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetGitStatus(const std::string& repoId) {
    Job job;
    job.type = EventType::GitStatus;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetSolution(const std::string& repoId) {
    Job job;
    job.type = EventType::Solution;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::ViewFile(const std::string& repoId, const std::string& relPath) {
    Job job;
    job.type = EventType::ViewFile;
    job.ctxRepo = repoId;
    job.ctxStr = relPath;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::Undo(const std::string& repoId) {
    Job job;
    job.type = EventType::Undo;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::Redo(const std::string& repoId) {
    Job job;
    job.type = EventType::Redo;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetMessages(const std::string& conversationId) {
    Job job;
    job.type = EventType::Messages;
    job.ctxStr = conversationId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::Ask(
    const std::string& conversationId,
    const std::string& question,
    const std::string& mode,
    const std::string& model
) {
    Job job;
    job.type = EventType::Ask;
    job.body = Json({{"question", question}, {"mode", mode}, {"model", model}}).dump();
    job.ctxStr = conversationId;
    job.streaming = true;
    CancelFlag(conversationId, true);
    Enqueue(std::move(job));
}

void RedSquirrelBridge::Resume(
    const std::string& conversationId,
    const std::string& decision,
    const std::string& note
) {
    Job job;
    job.type = EventType::Resume;
    job.body = Json({{"decision", decision}, {"note", note}}).dump();
    job.ctxStr = conversationId;
    CancelFlag(conversationId, true);
    Enqueue(std::move(job));
}

void RedSquirrelBridge::Cancel(const std::string& conversationId) {
    CancelFlag(conversationId, false)->store(true);
}


void RedSquirrelBridge::GetPending(const std::string& conversationId) {
    Job job;
    job.type = EventType::Pending;
    job.ctxStr = conversationId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::AddPin(
    const std::string& conversationId,
    const std::string& relPath
) {
    Job job;
    job.type = EventType::PinAdd;
    job.body = Json({{"rel_path", relPath}}).dump();
    job.ctxStr = conversationId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::RemovePin(
    const std::string& conversationId,
    const std::string& relPath
) {
    Job job;
    job.type = EventType::PinRemove;
    job.body = Json({{"rel_path", relPath}}).dump();
    job.ctxStr = conversationId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::ListPins(const std::string& conversationId) {
    Job job;
    job.type = EventType::PinList;
    job.ctxStr = conversationId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetWorkingSet(const std::string& conversationId) {
    Job job;
    job.type = EventType::WorkingSet;
    job.ctxStr = conversationId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::ExcludeFromWorkingSet(
    const std::string& conversationId,
    const std::string& relPath
) {
    Job job;
    job.type = EventType::WorkingSetExclude;
    job.body = Json({{"rel_path", relPath}}).dump();
    job.ctxStr = conversationId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetProposal(const std::string& proposalId) {
    Job job;
    job.type = EventType::Proposal;
    job.ctxStr = proposalId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetTrace(const std::string& traceId) {
    Job job;
    job.type = EventType::Trace;
    job.ctxStr = traceId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetModels() {
    Job job;
    job.type = EventType::Models;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::CheckModel(const std::string& target) {
    Job job;
    job.type = EventType::CheckModel;
    job.ctxStr = target;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetAtlas(const std::string& repoId) {
    Job job;
    job.type = EventType::Atlas;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::Recall(const std::string& repoId, const std::string& query) {
    Job job;
    job.type = EventType::Recall;
    job.ctxRepo = repoId;
    job.ctxStr = query;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetProviders() {
    Job job;
    job.type = EventType::Providers;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::SetApiKey(const std::string& apiKeyEnv, const std::string& value) {
    Job job;
    job.type = EventType::SetApiKey;
    job.ctxStr = apiKeyEnv;
    job.body = value;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::GetGraphQueries(const std::string& repoId) {
    Job job;
    job.type = EventType::GraphQueries;
    job.ctxRepo = repoId;
    Enqueue(std::move(job));
}

void RedSquirrelBridge::RunGraphQuery(
    const std::string& repoId,
    const std::string& name,
    const Json& params
) {
    Job job;
    job.type = EventType::GraphQuery;
    job.body = Json({
        {"name", name},
        {"params", params.is_null() ? Json::object() : params},
    }).dump();
    job.ctxRepo = repoId;
    job.ctxStr = name;
    Enqueue(std::move(job));
}

}  // namespace redsquirrel
