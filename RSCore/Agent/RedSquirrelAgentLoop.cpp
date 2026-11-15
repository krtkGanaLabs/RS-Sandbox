#include "RedSquirrelAgentLoop.h"

#include <algorithm>
#include <cctype>

#include <nlohmann/json.hpp>

namespace redsquirrel
{
	namespace
	{
		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		// Whether the task asks for step `stepNumber` to fail its check: "stub:fail-step-2" (not "stub:fail-step-20").
		bool TaskFailsStep(const std::string& task, int stepNumber)
		{
			const std::string marker = "stub:fail-step-" + std::to_string(stepNumber);
			for (std::size_t at = task.find(marker); at != std::string::npos; at = task.find(marker, at + 1))
			{
				const std::size_t after = at + marker.size();
				if (after >= task.size() || !std::isdigit(static_cast<unsigned char>(task[after])))
					return true;
			}
			return false;
		}

		// The plan's lines without empty ones, numbering or bullets; at most `most`.
		std::vector<std::string> PlanSteps(const std::string& text, int most)
		{
			std::vector<std::string> steps;
			std::size_t position = 0;
			while (position <= text.size() && static_cast<int>(steps.size()) < most)
			{
				const std::size_t end = text.find('\n', position);
				std::string line = Trimmed(text.substr(position, end == std::string::npos ? std::string::npos : end - position));
				position = (end == std::string::npos ? text.size() + 1 : end + 1);
				std::size_t skip = 0;
				while (skip < line.size() && (std::isdigit(static_cast<unsigned char>(line[skip])) || line[skip] == '.' || line[skip] == ')' || line[skip] == '-' || line[skip] == '*'))
					++skip;
				line = Trimmed(line.substr(skip));
				if (!line.empty())
					steps.push_back(line);
			}
			return steps;
		}
	}

	// ---- the stub model -----------------------------------------------------------------------------------

	AgentModelReply StubAgentModel::Plan(const std::string&, const std::string&, int maxSteps)
	{
		static const char* const kSteps[] = { "Understand the task", "Work out the answer", "Write up the result" };
		AgentModelReply reply;
		reply.tokens = kPlanTokens;
		const int count = (std::min)((std::max)(maxSteps, 1), 3);
		for (int index = 0; index < count; ++index)
			reply.text += (index == 0 ? "" : "\n") + std::string(kSteps[index]);
		return reply;
	}

	AgentModelReply StubAgentModel::Work(const std::string&, const std::string&, int stepNumber, const std::string& stepText, int attempt, const std::string&)
	{
		AgentModelReply reply;
		reply.tokens = kWorkTokens;
		reply.text = "Result of step " + std::to_string(stepNumber) + " (" + stepText + "), try " + std::to_string(attempt);
		return reply;
	}

	AgentCheckReply StubAgentModel::Check(const std::string& task, int stepNumber, const std::string&, const std::string&)
	{
		AgentCheckReply reply;
		reply.tokens = kCheckTokens;
		reply.passed = !TaskFailsStep(task, stepNumber);
		if (!reply.passed)
			reply.note = "the stub fails this step on purpose";
		return reply;
	}

	// ---- names ---------------------------------------------------------------------------------------------

	const char* AgentStepStateName(AgentStepState state)
	{
		switch (state)
		{
		case AgentStepState::Done: return "done";
		case AgentStepState::Retried: return "retried";
		case AgentStepState::Escalated: return "escalated";
		}
		return "done";
	}

	const char* AgentLoopStatusName(AgentLoopStatus status)
	{
		switch (status)
		{
		case AgentLoopStatus::Idle: return "Idle";
		case AgentLoopStatus::Done: return "Done";
		case AgentLoopStatus::WaitingForPerson: return "Waiting for you";
		case AgentLoopStatus::Stopped: return "Stopped";
		}
		return "Idle";
	}

	// ---- the state -----------------------------------------------------------------------------------------

	std::string AgentLoopState::Result() const
	{
		std::string result;
		for (const std::string& output : outputs)
			result += (result.empty() ? "" : "\n") + output;
		return result;
	}

	std::string AgentLoopState::JournalText() const
	{
		std::string text;
		for (const AgentJournalEntry& entry : journal)
			text += (text.empty() ? "" : "\n") + std::string("Step ") + std::to_string(entry.step) + ", try " + std::to_string(entry.attempt) + ": "
				+ AgentStepStateName(entry.state) + ", " + std::to_string(entry.tokens) + " tokens" + (entry.note.empty() ? "" : ", " + entry.note);
		return text;
	}

	bool AgentLoopState::Escalated() const
	{
		return std::any_of(journal.begin(), journal.end(), [](const AgentJournalEntry& entry) { return (entry.state == AgentStepState::Escalated); });
	}

	std::string AgentLoopState::Encode() const
	{
		nlohmann::json document = { { "steps", steps }, { "planned", planned }, { "planTokens", planTokens }, { "tokensUsed", tokensUsed },
			{ "budgetLimit", budgetLimit }, { "currentStep", currentStep }, { "attemptsOnStep", attemptsOnStep }, { "attemptsAllowed", attemptsAllowed },
			{ "outputs", outputs }, { "status", AgentLoopStatusName(status) }, { "escalation", escalation }, { "stopReason", stopReason }, { "confirming", confirming } };
		nlohmann::json entries = nlohmann::json::array();
		for (const AgentJournalEntry& entry : journal)
			entries.push_back({ { "step", entry.step }, { "attempt", entry.attempt }, { "state", AgentStepStateName(entry.state) },
				{ "tokens", entry.tokens }, { "note", entry.note } });
		document["journal"] = entries;
		return document.dump();
	}

	std::optional<AgentLoopState> AgentLoopState::Decode(const std::string& text)
	{
		const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
		if (!document.is_object())
			return std::nullopt;
		AgentLoopState state;
		state.steps = document.value("steps", std::vector<std::string>{});
		state.planned = document.value("planned", false);
		state.planTokens = document.value("planTokens", 0);
		state.tokensUsed = document.value("tokensUsed", 0);
		state.budgetLimit = document.value("budgetLimit", 0);
		state.currentStep = document.value("currentStep", 0);
		state.attemptsOnStep = document.value("attemptsOnStep", 0);
		state.attemptsAllowed = document.value("attemptsAllowed", 0);
		state.outputs = document.value("outputs", std::vector<std::string>{});
		state.escalation = document.value("escalation", std::string());
		state.stopReason = document.value("stopReason", std::string());
		state.confirming = document.value("confirming", false);
		const std::string status = document.value("status", std::string("Idle"));
		for (const AgentLoopStatus candidate : { AgentLoopStatus::Idle, AgentLoopStatus::Done, AgentLoopStatus::WaitingForPerson, AgentLoopStatus::Stopped })
			if (status == AgentLoopStatusName(candidate))
				state.status = candidate;
		if (document.contains("journal") && document["journal"].is_array())
			for (const nlohmann::json& item : document["journal"])
			{
				AgentJournalEntry entry;
				entry.step = item.value("step", 0);
				entry.attempt = item.value("attempt", 0);
				entry.tokens = item.value("tokens", 0);
				entry.note = item.value("note", std::string());
				const std::string name = item.value("state", std::string("done"));
				entry.state = name == "retried" ? AgentStepState::Retried : name == "escalated" ? AgentStepState::Escalated : AgentStepState::Done;
				state.journal.push_back(std::move(entry));
			}
		return state;
	}

	// ---- the loop ------------------------------------------------------------------------------------------

	void AgentLoop::Escalate(AgentLoopState& state, int stepNumber, int tokens, const std::string& note, const std::string& reason) const
	{
		state.journal.push_back({ stepNumber, (std::max)(state.attemptsOnStep, 1), AgentStepState::Escalated, tokens, note });
		state.status = AgentLoopStatus::WaitingForPerson;
		state.escalation = "Step " + std::to_string(stepNumber) + ": " + reason;
		if (hooks.afterAttempt)
			hooks.afterAttempt(state, state.journal.back());
	}

	void AgentLoop::Run(AgentLoopState& state, const std::string& task, const std::string& background, const std::atomic<bool>* cancel) const
	{
		const int allowedPerStep = 1 + (std::max)(settings.maxRetries, 0);
		if (!state.planned)
		{
			state.budgetLimit = settings.budget;
			if (settings.plan)
			{
				const AgentModelReply plan = model.Plan(task, background, (std::max)(settings.maxSteps, 1));
				state.planTokens = plan.tokens;
				state.tokensUsed += plan.tokens;
				if (plan.error.empty())
					state.steps = PlanSteps(plan.text, (std::max)(settings.maxSteps, 1));
			}
			if (state.steps.empty())
				state.steps = { task };   // no plan, or none that can be read: the task is the one step
			state.planned = true;
			state.attemptsAllowed = allowedPerStep;
		}
		state.status = AgentLoopStatus::Idle;
		while (state.currentStep < static_cast<int>(state.steps.size()))
		{
			if (cancel != nullptr && cancel->load(std::memory_order_acquire))
				return;
			const int stepNumber = state.currentStep + 1;
			const std::string& stepText = state.steps[static_cast<std::size_t>(state.currentStep)];
			if (state.attemptsOnStep == 0 && hooks.beforeStep)
			{
				const std::string reason = hooks.beforeStep(state, stepNumber);
				if (!reason.empty())
				{
					state.stopReason = reason;
					state.status = AgentLoopStatus::Stopped;
					return;
				}
			}
			if (state.tokensUsed >= state.budgetLimit)
			{
				const std::string used = std::to_string(state.tokensUsed) + " of " + std::to_string(state.budgetLimit) + " tokens";
				Escalate(state, stepNumber, 0, "budget used up (" + used + ")", "the budget is used up (" + used + ")");
				return;
			}
			++state.attemptsOnStep;
			const AgentModelReply work = model.Work(task, background, stepNumber, stepText, state.attemptsOnStep, state.Result());
			AgentCheckReply check;
			if (work.error.empty())
				check = model.Check(task, stepNumber, stepText, work.text);
			else
				check.note = "the model failed: " + work.error;
			const int tokens = work.tokens + check.tokens;
			state.tokensUsed += tokens;
			if (work.error.empty() && check.passed)
			{
				state.journal.push_back({ stepNumber, state.attemptsOnStep, AgentStepState::Done, tokens,
					check.note.empty() ? std::string("check passed") : "check passed: " + check.note });
				state.outputs.push_back(work.text);
				++state.currentStep;
				state.attemptsOnStep = 0;
				state.attemptsAllowed = allowedPerStep;
				if (hooks.afterAttempt)
					hooks.afterAttempt(state, state.journal.back());
				if (hooks.stepPassed)
				{
					const AgentStepGate gate = hooks.stepPassed(state, stepNumber);
					if (gate == AgentStepGate::Stop)
					{
						state.status = AgentLoopStatus::Stopped;
						return;
					}
					if (gate == AgentStepGate::Pause)
					{
						state.confirming = true;
						state.escalation.clear();
						state.status = AgentLoopStatus::WaitingForPerson;
						return;
					}
				}
				continue;
			}
			const std::string failed = "check failed" + (check.note.empty() ? std::string() : ": " + check.note);
			const bool retriesLeft = state.attemptsOnStep < state.attemptsAllowed;
			if (retriesLeft && state.tokensUsed < state.budgetLimit)
			{
				state.journal.push_back({ stepNumber, state.attemptsOnStep, AgentStepState::Retried, tokens, failed });
				if (hooks.afterAttempt)
					hooks.afterAttempt(state, state.journal.back());
				continue;
			}
			if (retriesLeft)
				Escalate(state, stepNumber, tokens, failed + "; budget used up", "the budget is used up (" + std::to_string(state.tokensUsed) + " of "
					+ std::to_string(state.budgetLimit) + " tokens) and the check failed");
			else
				Escalate(state, stepNumber, tokens, failed + "; no retries left", "the check failed " + std::to_string(state.attemptsOnStep) + " times, no retries left");
			return;
		}
		state.status = AgentLoopStatus::Done;
		state.escalation.clear();
	}

	void AgentLoop::Continue(AgentLoopState& state) const
	{
		if (state.status != AgentLoopStatus::WaitingForPerson)
			return;
		if (state.confirming)
		{
			state.confirming = false;   // a finished step was only waiting to be confirmed: no extra try, no new budget
			state.status = AgentLoopStatus::Idle;
			return;
		}
		state.attemptsAllowed = (std::max)(state.attemptsAllowed, state.attemptsOnStep + 1);
		if (state.tokensUsed >= state.budgetLimit)
			state.budgetLimit = state.tokensUsed + (std::max)(settings.budget, 1);
		state.escalation.clear();
		state.status = AgentLoopStatus::Idle;
	}

	void AgentLoop::Stop(AgentLoopState& state) const
	{
		if (state.status != AgentLoopStatus::WaitingForPerson)
			return;
		if (!state.journal.empty() && !state.confirming)
			state.journal.back().note += (state.journal.back().note.empty() ? "" : "; ") + std::string("Stopped by you");
		state.confirming = false;
		state.escalation.clear();
		state.status = AgentLoopStatus::Stopped;
	}
}
