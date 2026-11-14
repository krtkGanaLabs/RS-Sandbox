#pragma once

// The agent loop, without flows or models of its own: plan a task in a few steps, do each step, check it, try a failed
// step again a few times, and ask a person when the retries or the token budget are used up. The model sits behind
// AgentLoopModel, so the loop is tested with the deterministic StubAgentModel and never needs a network.
//
// The state of a run is one AgentLoopState. Run() works until the task is done or a person is needed; Continue() and
// Stop() answer that question, and the state can be saved as text (Encode/Decode) while a person thinks about it.

#include <atomic>
#include <optional>
#include <string>
#include <vector>

namespace redsquirrel
{
	struct AgentLoopSettings
	{
		bool plan = true;      // off: the task is the only step
		int maxSteps = 6;
		int maxRetries = 2;    // more tries of one step after a failed check
		int budget = 20000;    // tokens for the whole run
	};

	struct AgentModelReply
	{
		std::string text;
		int tokens = 0;
		std::string error;   // empty when it answered
	};

	struct AgentCheckReply
	{
		bool passed = false;
		std::string note;    // why it failed, or a remark
		int tokens = 0;
	};

	class AgentLoopModel
	{
	public:
		virtual ~AgentLoopModel() = default;
		virtual std::string Name() const = 0;     // the slot: "stub", "small", ...
		virtual bool UsesNetwork() const = 0;
		// The plan as steps, one per line.
		virtual AgentModelReply Plan(const std::string& task, const std::string& background, int maxSteps) = 0;
		// One try at one step. earlier: what the finished steps wrote.
		virtual AgentModelReply Work(const std::string& task, const std::string& background, int stepNumber, const std::string& stepText,
			int attempt, const std::string& earlier) = 0;
		virtual AgentCheckReply Check(const std::string& task, int stepNumber, const std::string& stepText, const std::string& output) = 0;
	};

	// Plans the same three steps (fewer when maxSteps is lower), writes a fixed text for each and passes every check. A task
	// that holds "stub:fail-step-N" makes the check of step N fail every time.
	class StubAgentModel : public AgentLoopModel
	{
	public:
		static constexpr int kPlanTokens = 40;
		static constexpr int kWorkTokens = 120;
		static constexpr int kCheckTokens = 30;
		std::string Name() const override { return "stub"; }
		bool UsesNetwork() const override { return false; }
		AgentModelReply Plan(const std::string& task, const std::string& background, int maxSteps) override;
		AgentModelReply Work(const std::string& task, const std::string& background, int stepNumber, const std::string& stepText,
			int attempt, const std::string& earlier) override;
		AgentCheckReply Check(const std::string& task, int stepNumber, const std::string& stepText, const std::string& output) override;
	};

	enum class AgentStepState { Done, Retried, Escalated };
	const char* AgentStepStateName(AgentStepState state);   // "done", "retried", "escalated"

	// One attempt at one step.
	struct AgentJournalEntry
	{
		int step = 0;       // 1, 2, ...
		int attempt = 0;    // 1, 2, ... for this step
		AgentStepState state = AgentStepState::Done;
		int tokens = 0;
		std::string note;   // "check passed", "check failed: ..."
	};

	enum class AgentLoopStatus { Idle, Done, WaitingForPerson, Stopped };
	const char* AgentLoopStatusName(AgentLoopStatus status);   // "Idle", "Done", "Waiting for you", "Stopped"

	struct AgentLoopState
	{
		std::vector<std::string> steps;
		bool planned = false;
		int planTokens = 0;
		int tokensUsed = 0;         // the plan and every attempt
		int budgetLimit = 0;        // the budget, raised by a Continue that was asked for tokens
		int currentStep = 0;        // index of the step being worked
		int attemptsOnStep = 0;
		int attemptsAllowed = 0;    // for the current step
		std::vector<AgentJournalEntry> journal;
		std::vector<std::string> outputs;   // what each finished step wrote
		AgentLoopStatus status = AgentLoopStatus::Idle;
		std::string escalation;     // why a person is asked

		std::string Result() const;         // the outputs of the finished steps
		std::string JournalText() const;    // one line per attempt
		bool Escalated() const;             // a person was asked at some point
		std::string Encode() const;
		static std::optional<AgentLoopState> Decode(const std::string& text);
	};

	class AgentLoop
	{
	public:
		AgentLoop(AgentLoopSettings settings, AgentLoopModel& model) : settings(settings), model(model) {}

		// Works until the task is done or a person is needed (status Done or WaitingForPerson). A cancelled run returns with
		// the status it had. Starts the plan when the state has none.
		void Run(AgentLoopState& state, const std::string& task, const std::string& background, const std::atomic<bool>* cancel = nullptr) const;
		// A waiting state gets one more try of its step, and a fresh budget when the tokens ran out; then Run carries on.
		void Continue(AgentLoopState& state) const;
		// A waiting state ends as Stopped; the journal keeps the escalation and says who stopped it.
		void Stop(AgentLoopState& state) const;

	private:
		void Escalate(AgentLoopState& state, int stepNumber, int tokens, const std::string& note, const std::string& reason) const;

		AgentLoopSettings settings;
		AgentLoopModel& model;
	};
}
