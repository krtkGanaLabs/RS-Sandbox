#include "RedSquirrelAgentJobRun.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <thread>
#include <utility>

#include "RedSquirrelIds.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	namespace
	{
		long long RealMilliseconds()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		std::string Times(int count)
		{
			return (count == 1 ? std::string("once") : count == 2 ? std::string("twice") : std::to_string(count) + " times");
		}
	}

	// ---- the scripts ------------------------------------------------------------------------------------------------------------

	AgentJobScript AgentJobStubReview(int stepMillis)
	{
		AgentJobScript script;
		script.kind = "review";
		script.stepMillis = stepMillis;
		script.collectNode = true;
		script.steps = { { "Read the packet", "packet_get", "packet read: 2 files, 3 rules" },
			{ "Run the rules on the changes", "rule_check", "1 rule matched in src/Axis.cpp" },
			{ "Look up the changed symbols", "symbol_find", "1 symbol without a test: Axis::Move" } };
		script.findingsAfter.resize(3);
		script.findingsAfter[1].push_back({ "rule_check", "src/Axis.cpp", 12, "warning", "Stub finding 1: the new branch has no error path" });
		script.findingsAfter[2].push_back({ "symbol_find", "src/Axis.cpp", 40, "warning", "Stub finding 2: Axis::Move is not covered by a test" });
		return script;
	}

	AgentJobScript AgentJobStubTask(int commits, int failStep, int failTimes, int stepMillis, bool pauseAfterLast, AgentTaskMode mode)
	{
		AgentJobScript script;
		script.kind = "task";
		script.stepMillis = stepMillis;
		script.packetNode = true;
		script.pauseAfterStep = true;
		script.pauseAfterLast = pauseAfterLast && mode == AgentTaskMode::Step;
		script.failStep = failStep;
		script.failTimes = failTimes;
		for (int step = 1; step <= commits; ++step)
			script.steps.push_back({ "Change " + std::to_string(step), "file_write", "" });
		return script;
	}

	// ---- the model of the script --------------------------------------------------------------------------------------------------

	class AgentJobRun::ScriptedModel : public AgentLoopModel
	{
	public:
		ScriptedModel(AgentJobRun& run, std::string name) : run(run), name(std::move(name)) {}
		std::string Name() const override { return name; }
		bool UsesNetwork() const override { return false; }

		AgentModelReply Plan(const std::string&, const std::string&, int maxSteps) override
		{
			AgentModelReply reply;
			reply.tokens = run.setup.script.noTokens ? 0 : StubAgentModel::kPlanTokens;
			const int count = (std::min)(static_cast<int>(run.setup.script.steps.size()), (std::max)(maxSteps, 1));
			for (int index = 0; index < count; ++index)
				reply.text += (index == 0 ? "" : "\n") + run.setup.script.steps[static_cast<std::size_t>(index)].title;
			return reply;
		}

		AgentModelReply Work(const std::string&, const std::string&, int stepNumber, const std::string& stepText, int attempt, const std::string&) override
		{
			{
				std::lock_guard<std::mutex> guard(run.lock);
				run.attemptTime = NowUtc();
				run.attemptStartMs = RealMilliseconds();
			}
			run.Nap();
			AgentModelReply reply;
			reply.tokens = run.setup.script.noTokens ? 0 : StubAgentModel::kWorkTokens;
			reply.text = "Result of step " + std::to_string(stepNumber) + " (" + stepText + "), try " + std::to_string(attempt);
			return reply;
		}

		AgentCheckReply Check(const std::string&, int stepNumber, const std::string&, const std::string&) override
		{
			AgentCheckReply reply;
			reply.tokens = run.setup.script.noTokens ? 0 : StubAgentModel::kCheckTokens;
			reply.passed = true;
			std::lock_guard<std::mutex> guard(run.lock);
			if (stepNumber == run.setup.script.failStep && run.failuresDone < run.setup.script.failTimes)
			{
				++run.failuresDone;
				reply.passed = false;
				reply.note = "the stub fails this step on purpose";
			}
			return reply;
		}

	private:
		AgentJobRun& run;
		std::string name;
	};

	// ---- the run ----------------------------------------------------------------------------------------------------------------------

	AgentJobRun::AgentJobRun(AgentJobRunSetup initial) : setup(std::move(initial)), meta(setup.meta)
	{
		if (meta.started.empty())
			meta.started = NowUtc();
		meta.status = "Running";
		model = std::make_unique<ScriptedModel>(*this, setup.script.model);
		AgentLoopSettings settings;
		settings.plan = true;
		settings.maxSteps = (std::max)(static_cast<int>(setup.script.steps.size()), 1);
		settings.maxRetries = (std::max)(setup.maxRetries, 0);
		settings.budget = 1000000000;   // the job's own token budget stops the run, with its own words
		AgentLoopHooks hooks;
		hooks.beforeStep = [this](const AgentLoopState& current, int stepNumber) { return BeforeStep(current, stepNumber); };
		hooks.afterAttempt = [this](const AgentLoopState& current, const AgentJournalEntry& entry) { AfterAttempt(current, entry); };
		hooks.stepPassed = [this](AgentLoopState& current, int stepNumber) { return StepPassed(current, stepNumber); };
		loop = std::make_unique<AgentLoop>(settings, *model, hooks);
	}

	AgentJobRun::~AgentJobRun() = default;

	double AgentJobRun::Now() const
	{
		if (setup.clock)
			return setup.clock();
		return (static_cast<double>(RealMilliseconds()) / 1000.0);
	}

	void AgentJobRun::UpdateTime()
	{
		const double seconds = accumulated + (advancing && !waitingApproval ? (std::max)(Now() - segmentStart, 0.0) : 0.0);
		meta.budget.minutesUsed = seconds / 60.0;
	}

	void AgentJobRun::Nap()
	{
		const long long total = (std::max)(setup.stepMillisNow ? setup.stepMillisNow() : setup.script.stepMillis, 0);
		for (long long waited = 0; waited < total; waited += 20)
		{
			if (hubCancel != nullptr && hubCancel->load())
			{
				stopText = "Stopped (app closed)";
				stopRequested = true;
			}
			if (stopRequested.load() || aborted.load())
				return;
			std::this_thread::sleep_for(std::chrono::milliseconds((std::min)(20LL, total - waited)));
		}
	}

	void AgentJobRun::Save()
	{
		if (aborted.load())
			return;
		AgentJobMeta metaCopy;
		std::vector<AgentJobEntry> journalCopy;
		std::vector<AgentJobFinding> findingsCopy;
		bool writeJournal = false;
		bool writeFindings = false;
		std::string noteCopy;
		{
			std::lock_guard<std::mutex> guard(lock);
			UpdateTime();
			metaCopy = meta;
			journalCopy = journal;
			findingsCopy = findings;
			writeJournal = std::exchange(journalDirty, false);
			writeFindings = std::exchange(findingsDirty, false);
			noteCopy = resultNote;
		}
		if (setup.saveOnlyAtEnd && metaCopy.Active() && metaCopy.status != "Waiting for you")
		{
			// Not written yet: what is dirty stays dirty for the save at the end.
			std::lock_guard<std::mutex> guard(lock);
			journalDirty = journalDirty || writeJournal;
			findingsDirty = findingsDirty || writeFindings;
			return;
		}
		std::lock_guard<std::mutex> writing(ioLock);
		if (aborted.load())
			return;
		std::string error;
		AgentJobSaveMeta(setup.dataFolder, metaCopy, error);
		if (writeJournal && AgentJobSaveJournal(setup.dataFolder, metaCopy.id, journalCopy, error))
		{
			std::lock_guard<std::mutex> guard(lock);
			savedEntries = static_cast<int>(journalCopy.size());
		}
		if (writeFindings)
			AgentJobSaveFindings(setup.dataFolder, metaCopy.id, findingsCopy, error, noteCopy);
	}

	void AgentJobRun::End(const std::string& status, const std::string& reason)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			if (meta.Over() || aborted.load())
				return;
			UpdateTime();
			advancing = false;
			meta.status = status;
			meta.endReason = reason;
			meta.ended = NowUtc();
			asking = Escalation();
			journalDirty = true;
			findingsDirty = findingsDirty || !findings.empty();
		}
		Save();
		if (setup.onEnd && !aborted.load())
			setup.onEnd(Meta());
	}

	void AgentJobRun::FixedNode(const std::string& step, const std::string& tool, const std::string& inputs, const std::string& result, bool budgeted)
	{
		const long long started = RealMilliseconds();
		const std::string time = NowUtc();
		Nap();
		{
			std::lock_guard<std::mutex> guard(lock);
			AgentJobEntry entry;
			entry.n = static_cast<int>(journal.size()) + 1;
			entry.time = time;
			entry.step = step;
			entry.tool = tool;
			entry.inputs = AgentJobClip(inputs);
			entry.result = AgentJobClip(result);
			entry.model = (tool == "packet_get" || tool == "findings_collect") ? std::string("rules") : setup.script.model;
			entry.durationMs = RealMilliseconds() - started;
			journal.push_back(std::move(entry));
			if (budgeted)
				++meta.budget.stepsUsed;
			journalDirty = true;
		}
		Save();
	}

	std::string AgentJobRun::BeforeStep(const AgentLoopState& current, int)
	{
		std::lock_guard<std::mutex> guard(lock);
		UpdateTime();
		meta.budget.tokensUsed = current.tokensUsed + extraTokens;
		const std::string which = meta.budget.Exhausted();
		return (which.empty() ? std::string() : "Budget reached: " + which);
	}

	void AgentJobRun::AfterAttempt(const AgentLoopState& current, const AgentJournalEntry& attempt)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			const std::size_t index = static_cast<std::size_t>((std::max)(attempt.step, 1) - 1);
			const AgentJobStep fallback;
			const AgentJobStep& planned = (index < setup.script.steps.size() ? setup.script.steps[index] : fallback);
			AgentJobEntry entry;
			entry.n = static_cast<int>(journal.size()) + 1;
			entry.time = attemptTime.empty() ? NowUtc() : attemptTime;
			entry.step = (index < current.steps.size() ? current.steps[index] : planned.title);
			const bool passed = (attempt.state == AgentStepState::Done);
			entry.tool = setup.script.toolsJob ? std::string("step") : setup.script.kind == "task" ? (passed ? std::string("commit") : std::string("file_write")) : planned.tool;
			entry.inputs = AgentJobClip("step " + std::to_string(attempt.step) + " of " + std::to_string(current.steps.size()) + ": " + entry.step
				+ (attempt.attempt > 1 ? " (try " + std::to_string(attempt.attempt) + ")" : std::string()));
			entry.result = AgentJobClip(passed && !planned.result.empty() ? planned.result + "; " + attempt.note : attempt.note);
			entry.model = setup.script.model;
			entry.tokens = attempt.tokens;
			entry.durationMs = (std::max)(RealMilliseconds() - attemptStartMs, 0LL);
			entry.state = AgentStepStateName(attempt.state);
			journal.push_back(std::move(entry));
			meta.budget.tokensUsed = current.tokensUsed + extraTokens;
			journalDirty = true;
		}
		Save();
	}

	AgentStepGate AgentJobRun::StepPassed(AgentLoopState& current, int stepNumber)
	{
		const std::size_t index = static_cast<std::size_t>(stepNumber - 1);
		{
			std::lock_guard<std::mutex> guard(lock);
			++meta.budget.stepsUsed;
			if (index < setup.script.findingsAfter.size() && !setup.script.findingsAfter[index].empty())
			{
				for (const AgentJobFinding& finding : setup.script.findingsAfter[index])
					findings.push_back(finding);
				findingsDirty = true;
			}
		}
		if ((setup.script.kind == "task" || setup.script.toolsJob) && setup.doStep)
		{
			std::string summary;
			const std::string problem = setup.doStep(static_cast<int>(index), summary);   // the commit, or the step's tool calls; no lock held
			std::lock_guard<std::mutex> guard(lock);
			if (!problem.empty())
			{
				if (!journal.empty() && !setup.script.toolsJob)
				{
					journal.back().result = AgentJobClip("check passed, but the step failed: " + problem);
					journal.back().state = "escalated";
				}
				journalDirty = true;
				current.stopReason = "Failed: " + problem;
				return AgentStepGate::Stop;
			}
			if (!journal.empty() && !setup.script.toolsJob)
			{
				journal.back().result = AgentJobClip("check passed; " + summary);
				journal.back().durationMs = (std::max)(RealMilliseconds() - attemptStartMs, 0LL);
			}
			journalDirty = true;
		}
		Save();
		const bool last = (stepNumber >= static_cast<int>(current.steps.size()));
		std::lock_guard<std::mutex> guard(lock);
		const bool pauses = (setup.script.pauseAfterStep && !meta.IsAuto());   // auto mode: no confirm card between steps
		if (!pauses || (last && !setup.script.pauseAfterLast))
		{
			pauseRequested = false;
			return AgentStepGate::Next;
		}
		++meta.confirmsAsked;
		pauseRequested = false;
		journalDirty = true;
		return AgentStepGate::Pause;
	}

	void AgentJobRun::Advance(const std::atomic<bool>* cancel)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			if (meta.Over() || advancing || meta.status != "Running" || aborted.load())
				return;
			advancing = true;
			hubCancel = cancel;
			segmentStart = Now();
		}
		Save();
		if (setup.script.packetNode && !packetDone)
		{
			FixedNode("Build packet", "packet_get", "packet " + meta.packetId, "packet read", false);
			packetDone = true;
		}
		while (!stopRequested.load() && !aborted.load())
		{
			loop->Run(loopState, meta.title, std::string(), &stopRequested);
			if (!TakeQueuedContinue())
				break;
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			queuedContinue = false;
		}
		Settle();
	}

	bool AgentJobRun::TakeQueuedContinue()
	{
		std::lock_guard<std::mutex> guard(lock);
		if (!queuedContinue)
			return false;
		queuedContinue = false;
		if (stopRequested.load() || aborted.load() || loopState.status != AgentLoopStatus::WaitingForPerson || !loopState.confirming)
			return false;
		loop->Continue(loopState);
		return true;
	}

	void AgentJobRun::Settle()
	{
		if (aborted.load())
		{
			std::lock_guard<std::mutex> guard(lock);
			advancing = false;
			return;
		}
		AgentLoopStatus status = AgentLoopStatus::Idle;
		std::string reason;
		bool confirming = false;
		{
			std::lock_guard<std::mutex> guard(lock);
			status = loopState.status;
			reason = loopState.stopReason;
			confirming = loopState.confirming;
		}
		if (status == AgentLoopStatus::Done && setup.finish && !stopRequested.load())
		{
			std::string which;
			if (!BudgetLeft(which))
			{
				End("Stopped", "Budget reached: " + which);
				return;
			}
			AgentJobFinish done = setup.finish(*this);   // the Run flow node; may wait on a Confirm card; no lock held
			if (stopRequested.load() && done.status == "Done")
				done = { "Stopped", StopText() };
			End(done.status, done.reason);
			return;
		}
		if (status == AgentLoopStatus::Done)
		{
			if (setup.script.collectNode && !collected)
			{
				if (stopRequested.load())
				{
					End("Stopped", stopText);
					return;
				}
				std::string which;
				int count = 0;
				{
					std::lock_guard<std::mutex> guard(lock);
					UpdateTime();
					which = meta.budget.Exhausted();
					count = static_cast<int>(findings.size());
				}
				if (!which.empty())
				{
					End("Stopped", "Budget reached: " + which);
					return;
				}
				std::string rowResult = std::to_string(count) + (count == 1 ? " finding" : " findings");
				if (setup.collect)
				{
					std::vector<AgentJobFinding> collectedFindings;
					std::string note;
					rowResult = setup.collect(collectedFindings, note);   // no lock held
					std::lock_guard<std::mutex> guard(lock);
					count = static_cast<int>(collectedFindings.size());
					findings = std::move(collectedFindings);
					resultNote = note;
					findingsDirty = true;
				}
				FixedNode("Collect findings", "findings_collect", "findings of the steps", rowResult, true);
				collected = true;
			}
			End("Done", std::string());
			return;
		}
		if (stopRequested.load())
		{
			End("Stopped", stopText);
			return;
		}
		if (status == AgentLoopStatus::Stopped)
		{
			if (reason.rfind("Failed: ", 0) == 0)
				End("Failed", reason.substr(8));
			else
				End("Stopped", reason.empty() ? std::string("Stopped by you") : reason);
			return;
		}
		if (status == AgentLoopStatus::WaitingForPerson)
		{
			{
				std::lock_guard<std::mutex> guard(lock);
				UpdateTime();
				accumulated += (std::max)(Now() - segmentStart, 0.0);
				advancing = false;
				meta.status = "Waiting for you";
				meta.budget.tokensUsed = loopState.tokensUsed;
				asking = Escalation();
				if (!confirming)
				{
					const int step = loopState.currentStep + 1;
					asking.active = true;
					asking.text = "Step " + std::to_string(step) + " failed its check " + Times(loopState.attemptsOnStep);
					asking.note = journal.empty() ? std::string() : journal.back().result;
				}
				UpdateTime();
			}
			Save();
			return;
		}
		End("Stopped", stopText);
	}

	bool AgentJobRun::Continue()
	{
		std::lock_guard<std::mutex> guard(lock);
		if (aborted.load())
			return false;
		if (meta.status == "Running" && setup.script.pauseAfterStep && !meta.IsAuto() && !stopRequested.load() && !meta.Over())
		{
			queuedContinue = true;   // the card was one step behind: keep the click for the next confirm pause
			return false;
		}
		if (meta.status != "Waiting for you" || advancing)
			return false;
		loop->Continue(loopState);
		asking = Escalation();
		meta.status = "Running";
		return true;
	}

	std::string AgentJobRun::SetMode(AgentTaskMode newMode)
	{
		bool save = false;
		{
			std::lock_guard<std::mutex> guard(lock);
			if (aborted.load() || meta.Over())
				return "The job is over";
			if (!meta.IsTask())
				return "Review jobs have no steps to confirm";
			if (meta.mode == AgentTaskModeName(newMode))
				return std::string();
			if (newMode == AgentTaskMode::Auto && advancing)
				return "Switch to auto between steps, on the confirm card";
			pauseRequested = (newMode == AgentTaskMode::Step && advancing);
			meta.mode = AgentTaskModeName(newMode);
			queuedContinue = false;   // a click kept for a pause that auto mode would not have shown
			save = true;
		}
		if (save)
			Save();
		return std::string();
	}

	AgentTaskMode AgentJobRun::Mode() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return (meta.IsAuto() ? AgentTaskMode::Auto : AgentTaskMode::Step);
	}

	bool AgentJobRun::PauseRequested() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return (pauseRequested && advancing && !meta.Over());
	}

	int AgentJobRun::ConfirmsAsked() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return meta.confirmsAsked;
	}

	std::string AgentJobRun::WaitingReason() const
	{
		bool escalation = false;
		bool approval = false;
		bool confirmCard = false;
		std::lock_guard<std::mutex> guard(lock);
		escalation = asking.active;
		approval = approving.active;
		confirmCard = approving.confirmCard;
		return AgentWaitingReason(meta, escalation, approval, confirmCard);
	}

	void AgentJobRun::Stop()
	{
		bool endNow = false;
		{
			std::lock_guard<std::mutex> guard(lock);
			if (meta.Over() || aborted.load())
				return;
			stopRequested = true;
			stopText = "Stopped by you";
			if (!advancing)
			{
				if (loopState.status == AgentLoopStatus::WaitingForPerson)
					loop->Stop(loopState);
				endNow = true;
			}
		}
		if (endNow)
			End("Stopped", "Stopped by you");
	}

	void AgentJobRun::Abort()
	{
		aborted = true;
		stopRequested = true;
	}

	void AgentJobRun::AddToolEntry(const std::string& step, const std::string& tool, const std::string& cls, const std::string& outcome, const std::string& reason,
		const std::string& inputs, const std::string& result, long long durationMs)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			if (aborted.load())
				return;
			AgentJobEntry entry;
			entry.n = static_cast<int>(journal.size()) + 1;
			entry.time = NowUtc();
			entry.step = step;
			entry.tool = tool;
			entry.inputs = AgentJobClip(inputs);
			entry.result = AgentJobClip(result);
			entry.model = setup.script.model;
			entry.durationMs = durationMs;
			entry.cls = cls;
			entry.outcome = outcome;
			entry.reason = AgentJobClip(reason);
			journal.push_back(std::move(entry));
			UpdateTime();   // the time the call took is Running time like any other
			journalDirty = true;
		}
		Save();
	}

	bool AgentJobRun::AwaitApproval(const std::string& tool, const std::string& question, const std::string& accept)
	{
		{
			std::unique_lock<std::mutex> guard(lock);
			if (stopRequested.load() || aborted.load())
				return false;
			UpdateTime();
			accumulated += (std::max)(Now() - segmentStart, 0.0);   // the clock stops while the person decides
			waitingApproval = true;
			approvalAnswer = 0;
			approving = Approval();
			approving.active = true;
			approving.tool = tool;
			approving.question = question;
			approving.accept = accept;
			meta.status = "Waiting for you";
			UpdateTime();
		}
		Save();
		bool agreed = false;
		{
			// On a hub worker the wait frees a Background slot; the inline runner has no hub cancel flag and never parks.
			std::unique_ptr<TaskHub::ParkScope> parkWhileWaiting;
			if (hubCancel != nullptr)
				parkWhileWaiting = std::make_unique<TaskHub::ParkScope>(TaskHub::Instance());
			std::unique_lock<std::mutex> guard(lock);
			for (;;)
			{
				if (approvalAnswer != 0)
				{
					agreed = (approvalAnswer == 1);
					break;
				}
				if (stopRequested.load() || aborted.load() || (hubCancel != nullptr && hubCancel->load()))
				{
					if (hubCancel != nullptr && hubCancel->load())
					{
						stopText = "Stopped (app closed)";
						stopRequested = true;
					}
					break;
				}
				approvalChanged.wait_for(guard, std::chrono::milliseconds(50));
			}
			waitingApproval = false;
			approving = Approval();
			approvalAnswer = 0;
			segmentStart = Now();
			if (!meta.Over())
				meta.status = "Running";
		}
		Save();
		return agreed;
	}

	void AgentJobRun::AnswerApproval(bool accepted)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			if (!waitingApproval)
				return;
			approvalAnswer = (accepted ? 1 : 2);
		}
		approvalChanged.notify_all();
	}

	AgentJobRun::ConfirmAnswer AgentJobRun::AwaitConfirm(const std::string& tool, const std::string& question, const std::string& detail, const std::string& accept,
		const std::string& decline, const std::function<std::string()>& action)
	{
		{
			std::unique_lock<std::mutex> guard(lock);
			if (stopRequested.load() || aborted.load())
				return ConfirmAnswer::Stopped;
			UpdateTime();
			accumulated += (std::max)(Now() - segmentStart, 0.0);   // the clock stops while the person decides
			waitingApproval = true;
			approvalAnswer = 0;
			approving = Approval();
			approving.active = true;
			approving.tool = tool;
			approving.question = question;
			approving.accept = accept;
			approving.confirmCard = true;
			approving.detail = detail;
			approving.decline = decline;
			meta.status = "Waiting for you";
			UpdateTime();
		}
		Save();
		ConfirmAnswer answer = ConfirmAnswer::Stopped;
		for (;;)
		{
			bool clicked = false;
			{
				std::unique_ptr<TaskHub::ParkScope> parkWhileWaiting;
				if (hubCancel != nullptr)
					parkWhileWaiting = std::make_unique<TaskHub::ParkScope>(TaskHub::Instance());
				std::unique_lock<std::mutex> guard(lock);
				for (;;)
				{
					if (approvalAnswer != 0)
					{
						clicked = (approvalAnswer == 1);
						if (!clicked)
							answer = ConfirmAnswer::Declined;
						break;
					}
					if (stopRequested.load() || aborted.load() || (hubCancel != nullptr && hubCancel->load()))
					{
						if (hubCancel != nullptr && hubCancel->load())
						{
							stopText = "Stopped (app closed)";
							stopRequested = true;
						}
						answer = ConfirmAnswer::Stopped;
						break;
					}
					approvalChanged.wait_for(guard, std::chrono::milliseconds(50));
				}
			}
			if (!clicked)
				break;
			const std::string refusal = action ? action() : std::string();   // git work on this thread; no lock held
			std::lock_guard<std::mutex> guard(lock);
			if (refusal.empty())
			{
				answer = ConfirmAnswer::Confirmed;
				break;
			}
			approving.refusal = refusal;   // the card stays; the next click asks again
			approvalAnswer = 0;
		}
		{
			std::lock_guard<std::mutex> guard(lock);
			waitingApproval = false;
			approving = Approval();
			approvalAnswer = 0;
			segmentStart = Now();
			if (!meta.Over())
				meta.status = "Running";
		}
		Save();
		return answer;
	}

	int AgentJobRun::BeginNested(const std::string& flowName, const std::string& inputs)
	{
		int n = 0;
		{
			std::lock_guard<std::mutex> guard(lock);
			AgentJobEntry entry;
			entry.n = static_cast<int>(journal.size()) + 1;
			entry.time = NowUtc();
			entry.step = "Run playbook: " + flowName;
			entry.tool = "run_flow";
			entry.inputs = AgentJobClip(inputs);
			entry.result = "running";
			entry.model = "rules";
			n = entry.n;
			journal.push_back(std::move(entry));
			++meta.budget.stepsUsed;   // the call is one step of this job, however many steps the nested flow makes
			journalDirty = true;
		}
		Save();
		return n;
	}

	void AgentJobRun::AddNestedRow(int parent, int depth, const AgentNestedRow& row, bool save)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			if (aborted.load())
				return;
			AgentJobEntry entry;
			entry.n = static_cast<int>(journal.size()) + 1;
			entry.time = NowUtc();
			entry.step = row.step;
			entry.tool = row.tool;
			entry.inputs = AgentJobClip(row.inputs);
			entry.result = AgentJobClip(row.result);
			entry.model = row.model;
			entry.durationMs = row.durationMs;
			entry.state = row.state;
			entry.cls = row.cls;
			entry.outcome = row.outcome;
			entry.reason = AgentJobClip(row.reason);
			entry.parent = parent;
			entry.depth = (std::max)(depth, 1);
			journal.push_back(std::move(entry));
			UpdateTime();
			journalDirty = true;
		}
		if (save)
			Save();
	}

	void AgentJobRun::EndNested(int parent, const std::string& result, long long durationMs)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			for (AgentJobEntry& entry : journal)
				if (entry.n == parent)
				{
					entry.result = AgentJobClip(result);
					entry.durationMs = durationMs;
				}
			journalDirty = true;
		}
		Save();
	}

	void AgentJobRun::PollCancel()
	{
		if (hubCancel != nullptr && hubCancel->load())
		{
			std::lock_guard<std::mutex> guard(lock);
			stopText = "Stopped (app closed)";
			stopRequested = true;
		}
	}

	std::string AgentJobRun::StopText() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return stopText;
	}

	bool AgentJobRun::BudgetLeft(std::string& which)
	{
		std::lock_guard<std::mutex> guard(lock);
		UpdateTime();
		which = meta.budget.Exhausted();
		return which.empty();
	}

	AgentJobRun::Approval AgentJobRun::Approving() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return approving;
	}

	AgentJobMeta AgentJobRun::Meta() const
	{
		std::lock_guard<std::mutex> guard(lock);
		AgentJobMeta copy = meta;
		if (advancing)
		{
			const double seconds = accumulated + (waitingApproval ? 0.0 : (std::max)(Now() - segmentStart, 0.0));
			copy.budget.minutesUsed = seconds / 60.0;
		}
		return copy;
	}

	std::vector<AgentJobEntry> AgentJobRun::Journal() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return journal;
	}

	std::vector<AgentJobFinding> AgentJobRun::Findings() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return findings;
	}

	void AgentJobRun::AddTokens(int tokens)
	{
		std::lock_guard<std::mutex> guard(lock);
		extraTokens += (std::max)(tokens, 0);
		meta.budget.tokensUsed = loopState.tokensUsed + extraTokens;
	}

	std::string AgentJobRun::ResultNote() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return resultNote;
	}

	AgentJobRun::Escalation AgentJobRun::Asking() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return asking;
	}

	int AgentJobRun::Retries() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return static_cast<int>(std::count_if(journal.begin(), journal.end(), [](const AgentJobEntry& entry) { return (entry.state == "retried"); }));
	}

	int AgentJobRun::SavedEntries() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return savedEntries;
	}

	bool AgentJobRun::Working() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return advancing;
	}
}
